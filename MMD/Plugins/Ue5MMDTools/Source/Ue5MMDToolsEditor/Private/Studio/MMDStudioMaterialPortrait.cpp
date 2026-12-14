#include "Studio/MMDStudioMaterialPortrait.h"
#include "Studio/MMDStudioMaterials.h"
#include "AssetThumbnail.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "Materials/Material.h"
#include "MaterialShared.h"
#include "Misc/ScopeExit.h"
#include "Rendering/DrawElements.h"
#include "ThumbnailRendering/ThumbnailManager.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/SToolTip.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "MMDStudioMaterialPortrait"
namespace MMDStudioMaterials
{
// 最终颜色的 Alpha 可能是反向遮罩。直接展示 GPU 颜色，避免回读或导入临时图片。
class SMaterialPhoto final : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SMaterialPhoto) {}
	SLATE_END_ARGS()
	void Construct(const FArguments&, UTextureRenderTarget2D* Target)
	{
		Image.Reset(Target);
		Brush.SetResourceObject(Target);
		Brush.DrawAs = ESlateBrushDrawType::Image;
		Brush.ImageSize = FVector2D(Target->SizeX, Target->SizeY);
	}
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(88,88); }
	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&, FSlateWindowElementList& Elements,
		int32 Layer, const FWidgetStyle&, bool) const override
	{
		FSlateDrawElement::MakeBox(Elements, Layer, Geometry.ToPaintGeometry(), &Brush, ESlateDrawEffect::IgnoreTextureAlpha);
		return Layer;
	}
private:
	TStrongObjectPtr<UTextureRenderTarget2D> Image;
	FSlateBrush Brush;
};

static UTextureRenderTarget2D* Photograph(USkinnedMeshComponent* Subject, const FMaterialFrame& Camera)
{
	auto* Target = NewObject<UTextureRenderTarget2D>(GetTransientPackage(), NAME_None, RF_Transient);
	Target->ClearColor = FLinearColor::Black;
	Target->InitCustomFormat(256, 256, PF_B8G8R8A8, false);
	auto* Capture = NewObject<USceneCaptureComponent2D>(GetTransientPackage(), NAME_None, RF_Transient);
	Capture->bCaptureEveryFrame = false;
	Capture->bCaptureOnMovement = false;
	Capture->CaptureSource = SCS_FinalColorLDR;
	Capture->TextureTarget = Target;
	Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
	Capture->ShowOnlyComponent(Subject);
	Capture->ShowFlags.SetMotionBlur(false);
	Capture->ShowFlags.SetAtmosphere(false);
	Capture->ShowFlags.SetFog(false);
	Capture->ShowFlags.SetDepthOfField(false);
	Capture->ShowFlags.SetBloom(false);
	Capture->PostProcessSettings.bOverride_AutoExposureMethod = true;
	Capture->PostProcessSettings.AutoExposureMethod = AEM_Manual;
	Capture->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	Capture->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure = false;
	Capture->PostProcessSettings.bOverride_AutoExposureBias = true;
	Capture->PostProcessSettings.AutoExposureBias = 0.f;
	Capture->FOVAngle = Camera.FOV;
	Capture->SetWorldLocationAndRotation(Camera.Location, Camera.Rotation);
	Capture->RegisterComponentWithWorld(Subject->GetWorld());
	Capture->CaptureScene();
	Capture->DestroyComponent();
	return Target;
}

void SMaterialPortrait::Construct(const FArguments&, const FAssetData& Asset, const FText& Name)
{
	Material = Asset;
	Label = Name;
	Reset();
}

void SMaterialPortrait::Reset()
{
	bPending = true;
	CompileStarted = NextCheck = 0;
	SetToolTipText(FText::FromName(Material.PackageName));
	ChildSlot[SNew(SBox).HAlign(HAlign_Center).VAlign(VAlign_Center)
		[SNew(STextBlock).Text(LOCTEXT("Pending", "取景中…"))]];
}

void SMaterialPortrait::UseAssetThumbnail(const FString& Reason)
{
	bPending = false;
	const auto Thumb = MakeShared<FAssetThumbnail>(Material, 88u, 88u, UThumbnailManager::Get().GetSharedThumbnailPool());
	FAssetThumbnailConfig Config;
	Config.ThumbnailLabel = EThumbnailLabel::NoLabel;
	Config.bAllowHintText = false;
	ChildSlot[Thumb->MakeThumbnailWidget(Config)];
	SetToolTipText(FText::FromString(Reason + TEXT("\n") + Material.GetSoftObjectPath().ToString()));
}

bool SMaterialPortrait::WaitForShaders(UMaterialInterface* Parent, UWorld* World)
{
	const auto Platform = GetFeatureLevelShaderPlatform_Checked(World->GetFeatureLevel());
	auto* Resource = Parent->GetMaterialResource(Platform);
	if (Resource && Resource->IsGameThreadShaderMapComplete()) return false;
	if (!Resource || !Resource->GetCompileErrors().IsEmpty())
	{
		UseAssetThumbnail(TEXT("当前平台无法编译此材质。"));
		return true;
	}
	const double Now = FPlatformTime::Seconds();
	if (CompileStarted == 0)
	{
		CompileStarted = Now;
		ChildSlot[SNew(SBox).HAlign(HAlign_Center).VAlign(VAlign_Center)[SNew(STextBlock).Text(LOCTEXT("Compiling", "编译中…"))]];
	}
	// UE 可能仍在加载着色器缓存，待资源就绪后才接受编译请求。相同优先级由引擎去重。
	Resource->SubmitCompileJobs_GameThread(EShaderCompileJobPriority::Normal);
	NextCheck = Now + .2;
	if (Now - CompileStarted > 90) UseAssetThumbnail(TEXT("材质编译尚未完成，请稍后刷新预览。"));
	return true;
}

void SMaterialPortrait::Render(USkeletalMeshComponent* Source, int32 Slot, FPortrait& Portrait, const FJsonObject& Request)
{
	USkeletalMesh* Mesh = Source ? Source->GetSkeletalMeshAsset() : nullptr;
	if (!Mesh || !Source->IsRegistered() || !Mesh->GetMaterials().IsValidIndex(Slot))
	{
		UseAssetThumbnail(LOCTEXT("NoPart", "选择角色和部位后可对比上身效果。").ToString());
		return;
	}
	UWorld* World = Source->GetWorld();
	const bool bOriginal = !Portrait.Original.IsValid();
	if (bOriginal)
	{
		// 同一部位只记录一次骨骼与相机，防止分帧拍摄时角色移动。
		for (int32 Index = 0; Index < Source->GetNumMaterials(); ++Index)
		{
			auto* Current = Source->GetMaterial(Index);
			if (Current && WaitForShaders(Current, World)) return;
		}
		Portrait.Bones = Source->GetBoneSpaceTransforms();
		Portrait.Transform = Source->GetComponentTransform();
		Portrait.Camera = FramePart(Source, Slot);
	}
	else
	{
		auto* Parent = Cast<UMaterialInterface>(Material.GetAsset());
		const auto* Base = Parent ? Parent->GetMaterial() : nullptr;
		if (!Base || Base->MaterialDomain != MD_Surface || !Base->GetUsageByFlag(MATUSAGE_SkeletalMesh))
		{
			UseAssetThumbnail(TEXT("此材质不支持骨骼网格预览。"));
			return;
		}
		if (WaitForShaders(Parent, World)) return;
	}
	// 两张图均用临时组件，避免把选区描边或角色的额外渲染层混入其中一张。
	TStrongObjectPtr<UPoseableMeshComponent> Copy(NewObject<UPoseableMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient));
	Copy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Copy->SetCanEverAffectNavigation(false);
	Copy->SetVisibleInSceneCaptureOnly(true);
	Copy->SetVisibleInRayTracing(false);
	Copy->SetCastShadow(false);
	Copy->SetSkinnedAssetAndUpdate(Mesh);
	Copy->SetWorldTransform(Portrait.Transform);
	for (int32 Index = 0; Index < Source->GetNumMaterials(); ++Index) Copy->SetMaterial(Index, Source->GetMaterial(Index));
	FString Error;
	if (!bOriginal && !PreparePreview(Source, Copy.Get(), Request, Error))
	{
		UseAssetThumbnail(Error);
		return;
	}
	Copy->RegisterComponentWithWorld(World);
	ON_SCOPE_EXIT { Copy->DestroyComponent(); };
	if (!Copy->IsRegistered() || Copy->BoneSpaceTransforms.Num() != Portrait.Bones.Num() || Portrait.Bones.IsEmpty())
	{
		UseAssetThumbnail(LOCTEXT("Unavailable", "当前姿势无法预览。").ToString());
		return;
	}
	Copy->BoneSpaceTransforms = Portrait.Bones;
	Copy->RefreshBoneTransforms();
	auto* Result = Photograph(Copy.Get(), Portrait.Camera);
	if (bOriginal)
	{
		Portrait.Original.Reset(Result);
		return;
	}
	bPending = false;
	ChildSlot[SNew(SMaterialPhoto, Result)];
	const auto Photo = [](UTextureRenderTarget2D* Target, FText Title)
	{
		return SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)[SNew(STextBlock).Text(Title)]
			+ SVerticalBox::Slot().AutoHeight()[SNew(SBox).WidthOverride(224).HeightOverride(224)[SNew(SMaterialPhoto, Target)]];
	};
	const FName Part = Source->GetSkeletalMeshAsset()->GetMaterials()[Slot].MaterialSlotName;
	SetToolTip(SNew(SToolTip)
		[SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().Padding(0,0,8,0)[Photo(Portrait.Original.Get(), FText::Format(LOCTEXT("Original", "当前 · {0}"), FText::FromName(Part)))]
				+ SHorizontalBox::Slot().AutoWidth()[Photo(Result, Label)]]
			+ SVerticalBox::Slot().AutoHeight().Padding(0,6,0,0)
			[SNew(STextBlock).Text(FText::FromName(Material.PackageName)).WrapTextAt(456.f).ColorAndOpacity(FSlateColor::UseSubduedForeground())]]);
}
}
#undef LOCTEXT_NAMESPACE
