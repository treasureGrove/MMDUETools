#include "Studio/MMDStudioMaterialPortrait.h"
#include "Studio/MMDStudioToonLibrary.h"
#include "Studio/MMDStudioMaterials.h"
#include "AssetThumbnail.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/AssetManager.h"
#include "Engine/StaticMesh.h"
#include "Engine/StreamableManager.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "Materials/Material.h"
#include "MaterialShared.h"
#include "LevelEditorViewport.h"
#include "RenderingThread.h"
#include "SceneManagement.h"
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
// 由 Slate 的实际提示框开关触发，快速划过、拖拽以及离开后都不继续拍摄。
class SMaterialTip final : public SToolTip
{
public:
	virtual void OnOpening() override { bOpen = true; }
	virtual void OnClosed() override { bOpen = false; }
	bool bOpen = false;
};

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

static UTextureRenderTarget2D* Photograph(UPrimitiveComponent* Subject, const FMaterialFrame& Camera, float Exposure = 1.f)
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
	Capture->PostProcessSettings.AutoExposureBias = FMath::Log2(Exposure);
	Capture->FOVAngle = Camera.FOV;
	Capture->SetWorldLocationAndRotation(Camera.Location, Camera.Rotation);
	Capture->RegisterComponentWithWorld(Subject->GetWorld());
	Capture->CaptureScene();
#if WITH_DEV_AUTOMATION_TESTS
	if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioPerf"))) UE_LOG(LogTemp, Display, TEXT("[MMDShot] %s"), *Subject->GetClass()->GetName());
#endif
	Capture->DestroyComponent();
	return Target;
}

void SMaterialPortrait::Construct(const FArguments&, const FAssetData& Asset, const FText& Name, bool bFaceMaterial)
{
	bFacial = bFaceMaterial;
	Material = Asset;
	Label = Name;
	Reset();
}

bool SMaterialPortrait::IsPending(bool bHasSlot) const
{
	if (!bPending || FPlatformTime::Seconds() < NextCheck) return false;
	return !Swatch.IsValid() || (bHasSlot && Tip && Tip->bOpen);
}

void SMaterialPortrait::ReuseSphere(UTextureRenderTarget2D* Image)
{
	if (Image && !bFacial) ShowSwatch(Image, true);
}

bool SMaterialPortrait::PrepareMaterial(TSharedPtr<FStreamableHandle>& PendingLoad)
{
	if (MaterialLoad)
	{
		if (!MaterialLoad->HasLoadCompleted() && !MaterialLoad->WasCanceled()) return false;
		if (Material.IsAssetLoaded()) return true;
	}
	else
	{
		if (Material.IsAssetLoaded()) return true;
		// 全面板仅发起一个未完成的预览加载。切换分类或关闭页面无需回调控件。
		if (PendingLoad && !PendingLoad->HasLoadCompleted() && !PendingLoad->WasCanceled()) return false;
		PendingLoad = MaterialLoad = UAssetManager::GetStreamableManager().RequestAsyncLoad(Material.GetSoftObjectPath());
		if (MaterialLoad) return false;
	}
	UseAssetThumbnail(TEXT("无法加载预览材质。"));
	return false;
}

void SMaterialPortrait::SelectPart(int32 Slot)
{
	if (!Swatch.IsValid()) return;
	CompileStarted = NextCheck = 0;
	const bool bUseFace = FaceComparison.IsValid() && (Slot == FaceSlot || Slot == INDEX_NONE);
	if (bUseFace)
	{
		if (Tip->GetContentWidget() != FaceComparison.ToSharedRef()) Tip->SetContentWidget(FaceComparison.ToSharedRef());
	}
	else if (bComparison || !bPending) ShowSwatch(Swatch.Get(), bSphere);
	bComparison = bUseFace;
	bPending = !bComparison;
}

void SMaterialPortrait::Reset(bool bRefreshSphere)
{
	if (bRefreshSphere) MaterialLoad.Reset();
	FaceComparison.Reset();
	FaceSlot = INDEX_NONE;
	Tip.Reset();
	bPending = true;
	bComparison = bTryingFace = bFaceFailed = false;
	CompileStarted = NextCheck = 0;
	if (!bRefreshSphere && bSphere && Swatch.IsValid() && !bFacial)
	{
		ShowSwatch(Swatch.Get(), true);
		return;
	}
	bSphere = false;
	Swatch.Reset();
	SetToolTipText(FText::FromName(Material.PackageName));
	ChildSlot[SNew(SBox).HAlign(HAlign_Center).VAlign(VAlign_Center)
		[SNew(STextBlock).Text(LOCTEXT("Pending", "预览中…"))]];
}

void SMaterialPortrait::UseAssetThumbnail(const FString& Reason)
{
	MaterialLoad.Reset();
	if (bTryingFace)
	{
		bTryingFace = false;
		bFaceFailed = true;
		CompileStarted = NextCheck = 0;
		return;
	}
	bPending = false;
	const FText Message = FText::FromString(Reason + TEXT("\n") + Material.GetSoftObjectPath().ToString());
	if (Swatch.IsValid() && Tip)
	{
		// 保留正在显示的提示框，切回脸部时仍可恢复缓存的对照。
		Tip->SetContentWidget(SNew(STextBlock).Text(Message).WrapTextAt(456.f));
		return;
	}
	const auto Thumb = MakeShared<FAssetThumbnail>(Material, 88u, 88u, UThumbnailManager::Get().GetSharedThumbnailPool());
	FAssetThumbnailConfig Config;
	Config.ThumbnailLabel = EThumbnailLabel::NoLabel;
	Config.bAllowHintText = false;
	ChildSlot[Thumb->MakeThumbnailWidget(Config)];
	SetToolTipText(Message);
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
		if (!Swatch.IsValid()) ChildSlot[SNew(SBox).HAlign(HAlign_Center).VAlign(VAlign_Center)[SNew(STextBlock).Text(LOCTEXT("Compiling", "编译中…"))]];
	}
	// UE 可能仍在加载着色器缓存，待资源就绪后才接受编译请求。相同优先级由引擎去重。
	Resource->SubmitCompileJobs_GameThread(EShaderCompileJobPriority::Normal);
	NextCheck = Now + .2;
	if (Now - CompileStarted > 90) UseAssetThumbnail(TEXT("材质编译尚未完成，请稍后刷新预览。"));
	return true;
}

// 仅内置父材质用统一底色比较明暗。透明和遮罩用同一条半透明带展示混合方式。
static UMaterialInterface* SphereMaterial(UMaterialInterface* Parent, UStaticMeshComponent* Sphere)
{
	if (const auto* Recipe = Toon::Find(Parent->GetPathName()))
	{
		auto* Sample = UMaterialInstanceDynamic::Create(Parent, Sphere);
		if (!Sample) return Parent;
		Sample->SetFlags(RF_Transient);
		Sample->SetVectorParameterValue(TEXT("DiffuseColor"), FLinearColor::FromSRGBColor(Recipe->Swatch));
		return Sample;
	}
	if (!Parent->IsA<UMaterial>() || !Parent->GetPathName().StartsWith(TEXT("/Ue5MMDTools/Resources/MaterialInstance/M_MMD"))) return Parent;
	const FName Base = BaseTextureParameter(Parent);
	if (Base.IsNone()) return Parent;
	auto* Sample = UMaterialInstanceDynamic::Create(Parent, Sphere);
	if (!Sample) return Parent;
	Sample->SetFlags(RF_Transient);
	const bool bAlpha = Parent->GetFName() == TEXT("M_MMDStandard_Translucent") || Parent->GetFName() == TEXT("M_MMD_Base_Masked");
	const int32 Size = bAlpha ? 128 : 1;
	TArray64<uint8> Pixels;
	Pixels.SetNumUninitialized(Size * Size * sizeof(FColor));
	FColor* Data = reinterpret_cast<FColor*>(Pixels.GetData());
	for (int32 Y = 0; Y < Size; ++Y)
	{
		const uint8 Alpha = bAlpha && Y > 54 && Y < 70 ? 64 : 255;
		for (int32 X = 0; X < Size; ++X) Data[Y * Size + X] = FColor(108, 149, 196, Alpha);
	}
	auto* Texture = UTexture2D::CreateTransient(Size, Size, PF_B8G8R8A8, NAME_None, Pixels);
	if (!Texture) return Parent;
	Texture->SRGB = true;
	Texture->UpdateResource();
	Sample->SetTextureParameterValue(Base, Texture);
	return Sample;
}

void SMaterialPortrait::ShowSwatch(UTextureRenderTarget2D* Target, bool bAsSphere)
{
	MaterialLoad.Reset();
	if (Target != Swatch.Get()) Swatch.Reset(Target);
	bSphere = bAsSphere;
	ChildSlot[SNew(SMaterialPhoto, Target)];
	SetToolTip(SAssignNew(Tip, SMaterialTip)[SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0,0,0,6)[SNew(STextBlock).Text(Label).WrapTextAt(224.f)]
		+ SVerticalBox::Slot().AutoHeight()[SNew(SBox).WidthOverride(224).HeightOverride(224)[SNew(SMaterialPhoto, Target)]]
		+ SVerticalBox::Slot().AutoHeight().Padding(0,6,0,0)[SNew(STextBlock).Text(FText::FromName(Material.PackageName)).WrapTextAt(224.f).ColorAndOpacity(FSlateColor::UseSubduedForeground())]]);
}

void SMaterialPortrait::ShowSphere(UWorld* World)
{
	auto* Parent = Cast<UMaterialInterface>(Material.FastGetAsset());
	if (!World || !Parent || !Parent->GetMaterial() || Parent->GetMaterial()->MaterialDomain != MD_Surface)
	{
		UseAssetThumbnail(TEXT("当前资产无法在球体上预览。"));
		return;
	}
	if (WaitForShaders(Parent, World)) return;
	auto* Shape = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	if (!Shape) { UseAssetThumbnail(TEXT("找不到 UE 基础球体。")); return; }
	if (Shape->IsCompiling()) { NextCheck = FPlatformTime::Seconds() + .2; return; }
	auto* Sphere = NewObject<UStaticMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
	Sphere->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Sphere->SetCanEverAffectNavigation(false);
	Sphere->SetVisibleInSceneCaptureOnly(true);
	Sphere->SetVisibleInRayTracing(false);
	Sphere->SetCastShadow(false);
	Sphere->SetStaticMesh(Shape);
	Sphere->SetMaterial(0, SphereMaterial(Parent, Sphere));
	const FVector Center(0, 0, 160);
	Sphere->SetWorldLocation(Center);
	Sphere->RegisterComponentWithWorld(World);
	ON_SCOPE_EXIT { Sphere->DestroyComponent(); };
	if (!Sphere->IsRegistered()) { UseAssetThumbnail(TEXT("球体无法注册到当前场景。")); return; }
	const FRotator View(-13, -58, -22);
	ShowSwatch(Photograph(Sphere, { Center - View.Vector() * 230., View, 28.f }), true);
}

void SMaterialPortrait::Render(UWorld* SwatchWorld, USkeletalMeshComponent* Source, int32 Selected, TMap<int32, FPortrait>& Frames, const FJsonObject& Request)
{
	USkeletalMesh* Mesh = Source ? Source->GetSkeletalMeshAsset() : nullptr;
	const int32 Face = !Swatch.IsValid() && !bFaceFailed && bFacial ? FindFaceSlot(Source) : INDEX_NONE;
	bTryingFace = Face != INDEX_NONE;
	if (!Swatch.IsValid() && !bTryingFace)
	{
		ShowSphere(SwatchWorld);
		if (bSphere)
		{
			CompileStarted = NextCheck = 0;
			bPending = true;
		}
		return;
	}
	const int32 Slot = bTryingFace ? Face : Selected;
	if (Slot == INDEX_NONE) { bPending = false; return; }
	FPortrait& Portrait = Frames.FindOrAdd(Slot);
	if (!Mesh || !Source->IsRegistered() || !Mesh->GetMaterials().IsValidIndex(Slot))
	{
		UseAssetThumbnail(LOCTEXT("NoPart", "选择角色和部位后可对比上身效果。").ToString());
		return;
	}
	UWorld* World = Source->GetWorld();
	if (!Portrait.Exposure)
	{
		// 在渲染线程取一次曝光，前后两张共用。切换部位或关面板不阻塞视口。
		Portrait.Exposure = MakeShared<TAtomic<float>, ESPMode::ThreadSafe>(1.f);
		auto* Viewport = GCurrentLevelEditingViewportClient;
		auto* View = Viewport && Viewport->GetWorld() == World && Viewport->IsPerspective() ? Viewport->ViewState.GetReference() : nullptr;
		if (View)
		{
			Portrait.Exposure->Store(0.f);
			ENQUEUE_RENDER_COMMAND(MMDStudioPortraitExposure)([View, Value = Portrait.Exposure](FRHICommandListImmediate&)
			{
				float Exposure = View->GetLastEyeAdaptationExposure();
				if (!(Exposure > 0)) Exposure = View->GetPreExposure();
				Value->Store(FMath::IsFinite(Exposure) && Exposure > 0 ? FMath::Clamp(Exposure, 1.f / 65536.f, 16.f) : 1.f);
			});
		}
	}
	const float Exposure = Portrait.Exposure->Load();
	if (!(Exposure > 0)) return;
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
		auto* Parent = Cast<UMaterialInterface>(Material.FastGetAsset());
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
	// 同一网格已提供默认材质，只复制实际覆盖，避免每个槽都触发 UE 的渲染状态更新。
	for (int32 Index = 0; Index < Source->GetNumMaterials(); ++Index)
	{
		UMaterialInterface* Bound = Source->GetMaterial(Index);
		if (Bound != Copy->GetMaterial(Index)) Copy->SetMaterial(Index, Bound);
	}

	const auto& Outlines = Source->GetComponentMaterialSlotsOverlayMaterial();
	for (int32 I = 0; I < Outlines.Num(); ++I)
		if (Outlines[I]) Copy->SetOverlayMaterial(Outlines[I], true, I);
	FString Error;
	FJsonObject Trial = Request;
	if (bTryingFace && Selected != Slot)
	{
		Trial.SetNumberField(TEXT("slot"), Slot);
		Trial.SetBoolField(TEXT("same_role"), false);
	}
	if (!bOriginal && !PreparePreview(Source, Copy.Get(), Trial, Error))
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
	// 近景占满画面，给白发与高光留一档余量，避免暗背景把面部冲白。
	auto* Result = Photograph(Copy.Get(), Portrait.Camera, FMath::Min(Exposure * .5f, .36f));
	if (bOriginal)
	{
		Portrait.Original.Reset(Result);
		return;
	}
	MaterialLoad.Reset();
	if (bTryingFace)
	{
		ShowSwatch(Result, false);
		bTryingFace = false;
		FaceSlot = Slot;
	}
	const auto Photo = [](UTextureRenderTarget2D* Target, FText Title)
	{
		return SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)[SNew(STextBlock).Text(Title)]
			+ SVerticalBox::Slot().AutoHeight()[SNew(SBox).WidthOverride(224).HeightOverride(224)[SNew(SMaterialPhoto, Target)]];
	};
	const FName Part = Source->GetSkeletalMeshAsset()->GetMaterials()[Slot].MaterialSlotName;
	const auto Comparison = SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().Padding(0,0,8,0)[Photo(Portrait.Original.Get(), FText::Format(LOCTEXT("Original", "当前 · {0}"), FText::FromName(Part)))]
				+ SHorizontalBox::Slot().AutoWidth()[Photo(Result, Label)]]
			+ SVerticalBox::Slot().AutoHeight().Padding(0,6,0,0)
			[SNew(STextBlock).Text(FText::FromName(Material.PackageName)).WrapTextAt(456.f).ColorAndOpacity(FSlateColor::UseSubduedForeground())];
	if (Slot == FaceSlot)
	{
		FaceComparison = Comparison;
		if (Selected != INDEX_NONE && Selected != Slot) return;
	}
	bPending = false;
	bComparison = true;
	Tip->SetContentWidget(Comparison);
}
}
#undef LOCTEXT_NAMESPACE
