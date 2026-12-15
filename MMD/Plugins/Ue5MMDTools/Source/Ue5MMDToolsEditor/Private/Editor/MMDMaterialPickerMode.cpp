#include "MMDMaterialPickerMode.h"
#include "Studio/MMDStudioPhysics.h"
#include "Studio/MMDStudioService.h"

#include "Actors/AMMDActor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "EditorViewportClient.h"
#include "EngineUtils.h"
#include "Engine/SkeletalMesh.h"
#include "Rendering/SkinWeightVertexBuffer.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Editor.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#endif
#include "HitProxies.h"
#include "EditorModeManager.h"
#include "Engine/Selection.h"
#include "Engine/World.h"
#include "MaterialDomain.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialInterface.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/MultiSizeIndexContainer.h"
#include "RawIndexBuffer.h"
#include "PrimitiveSceneProxy.h"
#include "UObject/Package.h"
#include "ContentBrowserModule.h"
#include "IContentBrowserSingleton.h"
#include "AssetRegistry/AssetData.h"
#include "Framework/Notifications/NotificationManager.h"
#include "Widgets/Notifications/SNotificationList.h"

const FEditorModeID FMMDMaterialPickerMode::EM_MaterialPicker = TEXT("EM_MMDMaterialPicker");

FMMDMaterialPickerMode::FMMDMaterialPickerMode()
{
}

FMMDMaterialPickerMode::~FMMDMaterialPickerMode()
{
	// 兜底：如果 Exit 没被调用（编辑器关闭等极端情况），尽力恢复描边色
	if (GEngine && bColorOverridden)
	{
		GEngine->SetSelectionOutlineColor(SavedOutlineColor);
		bColorOverridden = false;
	}
}

bool FMMDMaterialPickerMode::IsCompatibleWith(FEditorModeID OtherModeID) const
{
	return OtherModeID != EM_MaterialPicker;
}

// ---------------- 材质 ----------------

// 全裁剪材质（非选中 section）：Masked Mask=0，base pass 和 EditorSelection pass 都被裁剪
static UMaterial* GetClipMaterial()
{
	static UMaterial* Mat = nullptr;
	if (!Mat)
	{
		Mat = NewObject<UMaterial>(GetTransientPackage(), TEXT("MMD_OverlayClip"));
		// RF_Standalone：编辑器中即使没有 UObject 引用也不被 GC（static C++ 变量 GC 不识别，
		// 不加此 flag 第一次 GC 后 Mat 就成悬空指针，下次 SetMaterial 触发崩溃）
		Mat->SetFlags(RF_Transient | RF_Standalone);
		Mat->SetShadingModel(EMaterialShadingModel::MSM_Unlit);
		Mat->BlendMode = BLEND_Masked;
		Mat->bUsedWithSkeletalMesh = true;

		UMaterialExpressionConstant* Mask = NewObject<UMaterialExpressionConstant>(Mat);
		Mask->R = 0.0f;
		Mat->GetExpressionCollection().Expressions.Add(Mask);
		Mat->GetEditorOnlyData()->OpacityMask.Expression = Mask;

		Mat->PostEditChange();
	}
	return Mat;
}

// 选中 section 的材质：Translucent + Opacity=0 → base pass 不可见（不挡原网格），
// 但 EditorSelection pass 不会对半透明做 mask 裁剪，会完整渲染 → 引擎原生描边出蓝色轮廓
static UMaterial* GetInvisibleTranslucentMaterial()
{
	static UMaterial* Mat = nullptr;
	if (!Mat)
	{
		Mat = NewObject<UMaterial>(GetTransientPackage(), TEXT("MMD_OverlayInvisible"));
		Mat->SetFlags(RF_Transient | RF_Standalone); // 同上，防 GC 回收
		Mat->SetShadingModel(EMaterialShadingModel::MSM_Unlit);
		Mat->BlendMode = BLEND_Translucent;
		Mat->bUsedWithSkeletalMesh = true;

		// Opacity = 0（base pass 不输出颜色，但 EditorSelection pass 仍处理几何）
		UMaterialExpressionConstant* Op = NewObject<UMaterialExpressionConstant>(Mat);
		Op->R = 0.0f;
		Mat->GetExpressionCollection().Expressions.Add(Op);
		Mat->GetEditorOnlyData()->Opacity.Expression = Op;

		Mat->PostEditChange();
	}
	return Mat;
}

// ---------------- overlay ----------------

bool FMMDMaterialPickerMode::HasOverlayFor(const USkeletalMeshComponent* Component) const
{
	return IsValid(Component) && Component == SourceMesh.Get() && Component->IsRegistered()
		&& IsValid(OverlayMesh.Get()) && OverlayMesh->IsRegistered()
		&& OverlayMesh->GetAttachParent() == Component && OverlayMesh->GetBaseComponent() == Component->GetBaseComponent()
		&& OverlayMesh->GetSkinnedAsset() == Component->GetSkeletalMeshAsset();
}

void FMMDMaterialPickerMode::ApplyHighlight(USkeletalMeshComponent* SkelMesh, int32 MaterialSlot)
{
	if (!HasOverlayFor(SkelMesh))
	{
		ClearOverlay();
		SourceMesh = SkelMesh;
		OverlayMesh = NewObject<UPoseableMeshComponent>(SkelMesh->GetOwner(), NAME_None, RF_Transient);
		OverlayMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		OverlayMesh->SetCastShadow(false);
		OverlayMesh->SetHiddenInGame(true);
		OverlayMesh->bSelectable = false;
		OverlayMesh->bRenderCustomDepth = false;

		// UE 在姿势提交时更新跟随组件，静止和多视口下都无需复制骨骼或手动写变换。
		OverlayMesh->SetupAttachment(SkelMesh);
		OverlayMesh->SetLeaderPoseComponent(SkelMesh);
		OverlayMesh->SetSkinnedAssetAndUpdate(SkelMesh->GetSkeletalMeshAsset(), true);
		// 仅覆盖临时组件的选区，换槽重建代理后仍能沿用。
		OverlayMesh->SelectionOverrideDelegate.BindLambda([](const UPrimitiveComponent*) { return true; });
		const int32 NumSlots = SkelMesh->GetNumMaterials();
		for (int32 Slot = 0; Slot < NumSlots; ++Slot)
		{
			OverlayMesh->SetMaterial(Slot, Slot == MaterialSlot ? GetInvisibleTranslucentMaterial() : GetClipMaterial());
		}
		OverlayMesh->RegisterComponent();
		if (GEngine)
		{
			SavedOutlineColor = GEngine->GetSelectionOutlineColor();
			GEngine->SetSelectionOutlineColor(FLinearColor(1.0f, 0.12f, 1.0f, 1.0f));
			bColorOverridden = true;
		}
	}
	else if (PickedMaterialSlot != MaterialSlot)
	{
		OverlayMesh->SetMaterial(PickedMaterialSlot, GetClipMaterial());
		OverlayMesh->SetMaterial(MaterialSlot, GetInvisibleTranslucentMaterial());
	}
	PickedMaterialSlot = MaterialSlot;
	SuppressSourceOutline();
}

void FMMDMaterialPickerMode::SuppressSourceOutline()
{
	// 编辑器会重新推送角色选区，保留一次抑制，不从游戏线程读取代理的渲染线程状态。
	if (LastSelectionFrame != GFrameCounter && SourceMesh->SceneProxy)
	{
		SourceMesh->SceneProxy->SetSelection_GameThread(false, false);
		LastSelectionFrame = GFrameCounter;
	}
}

void FMMDMaterialPickerMode::ClearOverlay()
{
	if (IsValid(SourceMesh.Get())) SourceMesh->PushSelectionToProxy();
	if (IsValid(OverlayMesh.Get())) OverlayMesh->DestroyComponent();
	OverlayMesh = nullptr;
	SourceMesh = nullptr;
	if (GEngine && bColorOverridden) GEngine->SetSelectionOutlineColor(SavedOutlineColor);
	bColorOverridden = false;
	PickedMaterialSlot = INDEX_NONE;
	bStudioPick = false;
	LastSelectionFrame = MAX_uint64;
}

void FMMDMaterialPickerMode::Tick(FEditorViewportClient* ViewportClient, float DeltaTime)
{
	if (PickedMaterialSlot != INDEX_NONE)
	{
		if (!HasOverlayFor(SourceMesh.Get()) || !IsValid(SourceMesh->GetOwner()) || !SourceMesh->GetOwner()->IsSelected()
			|| (bStudioPick && MMDStudio::VisiblePage() != MMDStudio::EPage::Materials))
		{
			ClearOverlay();
		}
		else
		{
			SuppressSourceOutline();
		}
	}
	FEdMode::Tick(ViewportClient, DeltaTime);
}

void FMMDMaterialPickerMode::Exit()
{
	ClearOverlay();
	FEdMode::Exit();
}

void FMMDMaterialPickerMode::AddReferencedObjects(FReferenceCollector& Collector)
{
	Collector.AddReferencedObject(OverlayMesh);
	Collector.AddReferencedObject(SourceMesh);
	FEdMode::AddReferencedObjects(Collector);
}

int32 FMMDMaterialPickerMode::GetPickedSlot(const USkeletalMeshComponent* Component) const
{
	return HasOverlayFor(Component) ? PickedMaterialSlot : INDEX_NONE;
}

void FMMDMaterialPickerMode::Render(const FSceneView* View, FViewport* Viewport, FPrimitiveDrawInterface* PDI)
{
	FEdMode::Render(View, Viewport, PDI);
	const auto Page = MMDStudio::VisiblePage();
	if (Page == MMDStudio::EPage::Physics || Page == MMDStudio::EPage::Hidden) MMDStudioPhysics::Draw(PDI);
}

namespace MMDMaterialPicker
{
struct FSlotHit
{
	int32 Slot;
	double DistanceSq;
};

static void OrderedSlots(TArray<FSlotHit>& Hits, TArray<int32>& OutSlots)
{
	Hits.StableSort([](const FSlotHit& A, const FSlotHit& B) { return A.DistanceSq < B.DistanceSq; });
	for (const FSlotHit& Hit : Hits) OutSlots.AddUnique(Hit.Slot);
}

static int32 NextSlot(const TArray<int32>& Slots, int32 PreviousSlot, int32 FallbackSlot)
{
	if (Slots.IsEmpty()) return FallbackSlot;
	// 鼠标轻微移动时，只要上次选中的槽仍命中，就从它继续循环。
	return Slots[(Slots.IndexOfByKey(PreviousSlot) + 1) % Slots.Num()];
}

static const FSkeletalMeshLODRenderData* SkinLOD0(USkeletalMeshComponent* Component, TArray<FVector3f>& OutPositions)
{
	USkeletalMesh* Mesh = Component->GetSkeletalMeshAsset();
	if (!IsValid(Mesh) || Mesh->IsCompiling() || Component->GetBaseComponent() != Component) return nullptr;
	const FSkeletalMeshRenderData* Data = Mesh->GetResourceForRendering();
	if (!Data || Data->LODRenderData.Num() == 0) return nullptr;
	const FSkeletalMeshLODRenderData& LOD = Data->LODRenderData[0];
	const auto& Positions = LOD.StaticVertexBuffers.PositionVertexBuffer;
	const uint32 VertexCount = Positions.GetNumVertices();
	const FSkinWeightVertexBuffer* Weights = Component->GetSkinWeightBuffer(0);
	if (!VertexCount || !Positions.GetAllowCPUAccess() || !Positions.GetVertexData()
		|| !Weights || !Weights->GetNeedsCPUAccess() || Weights->GetNumVertices() != VertexCount
		|| !Weights->GetDataVertexBuffer()->GetWeightData()
		|| (Weights->GetVariableBonesPerVertex() && !Weights->GetLookupVertexBuffer()->GetLookupData())
		|| !LOD.MultiSizeIndexContainer.IsIndexBufferValid()) return nullptr;
	const auto* Indices = LOD.MultiSizeIndexContainer.GetIndexBuffer();
	if (!Indices->GetNeedsCPUAccess() || Indices->Num() <= 0
		|| Indices->GetResourceDataSize() < int64(Indices->Num()) * LOD.MultiSizeIndexContainer.GetDataTypeSize()) return nullptr;

	// 撤销、重新导入或 LOD 流送期间，数据未就绪时交给视口的 HitProxy。
	const int32 NumBones = Mesh->GetRefBasesInvMatrix().Num();
	if (NumBones == 0 || Component->GetComponentSpaceTransforms().Num() < NumBones) return nullptr;
	for (const FSkelMeshRenderSection& Section : LOD.RenderSections)
	{
		if (uint64(Section.BaseVertexIndex) + Section.NumVertices > VertexCount
			|| int64(Section.BaseIndex) + int64(Section.NumTriangles) * 3 > Indices->Num()) return nullptr;
	}

	// 引擎按 section 连续写入全局顶点数组，骨骼矩阵只算一遍。
	TArray<FMatrix44f> Matrices;
	Component->CacheRefToLocalMatrices(Matrices);
	USkinnedMeshComponent::ComputeSkinnedPositions(Component, OutPositions, Matrices, LOD, *Weights);
	return uint32(OutPositions.Num()) == VertexCount ? &LOD : nullptr;
}

static void TraceSlots(USkeletalMeshComponent* Component, const FVector& Origin, const FVector& Direction, TArray<int32>& OutSlots)
{
	const FTransform& Transform = Component->GetComponentTransform();
	if (Transform.GetScale3D().GetAbsMin() <= UE_SMALL_NUMBER) return;
	TArray<FVector3f> Positions;
	const FSkeletalMeshLODRenderData* LOD = SkinLOD0(Component, Positions);
	if (!LOD) return;

	// 同一射线上远近顺序不受非均匀缩放影响，只需把射线转换一次。
	const FVector Start = Transform.InverseTransformPosition(Origin);
	const FVector Delta = Transform.InverseTransformVector(Direction * 100000.0);
	const FVector End = Start + Delta;
	const auto* Indices = LOD->MultiSizeIndexContainer.GetIndexBuffer();
	TArray<FSlotHit> Hits;
	const int32 NumSlots = Component->GetNumMaterials();
	for (const FSkelMeshRenderSection& Section : LOD->RenderSections)
	{
		if (!Section.NumTriangles || !Section.NumVertices || Section.MaterialIndex >= NumSlots) continue;
		const uint32 Base = Section.BaseVertexIndex;
		const FBox Bounds(FBox3f(Positions.GetData() + Base, Section.NumVertices));
		if (!FMath::LineBoxIntersection(Bounds, Start, End, Delta)) continue;

		double ClosestSq = TNumericLimits<double>::Max();
		const uint32 EndIndex = Section.BaseIndex + Section.NumTriangles * 3;
		for (uint32 I = Section.BaseIndex; I < EndIndex; I += 3)
		{
			// 索引已经是 LOD 全局索引，不能再加 BaseVertexIndex。
			const uint32 A = Indices->Get(I), B = Indices->Get(I + 1), C = Indices->Get(I + 2);
			if (A - Base >= Section.NumVertices || B - Base >= Section.NumVertices || C - Base >= Section.NumVertices) continue;
			FVector Point, Normal;
			if (FMath::SegmentTriangleIntersection(Start, End, FVector(Positions[A]), FVector(Positions[B]), FVector(Positions[C]), Point, Normal))
			{
				ClosestSq = FMath::Min(ClosestSq, FVector::DistSquared(Point, Start));
			}
		}
		if (ClosestSq < TNumericLimits<double>::Max()) Hits.Add({Section.MaterialIndex, ClosestSq});
	}
	OrderedSlots(Hits, OutSlots);
}
}

bool FMMDMaterialPickerMode::HandleClick(FEditorViewportClient* InViewportClient, HHitProxy* HitProxy, const FViewportClick& Click)
{
	const auto Page = MMDStudio::VisiblePage();
	if ((Page == MMDStudio::EPage::Physics || Page == MMDStudio::EPage::Hidden) && MMDStudioPhysics::Pick(HitProxy, Click)) return true;
	if (Page != MMDStudio::EPage::Hidden && Page != MMDStudio::EPage::Materials) return false;
	if (Click.GetKey() != EKeys::LeftMouseButton || Click.IsControlDown() || Click.IsShiftDown() || Click.IsAltDown()) return false;
	if (!InViewportClient || !InViewportClient->GetWorld())
	{
		return true;
	}

	// 确认点到的是 MMD 角色的骨骼网格
	HActor* ActorProxy = HitProxyCast<HActor>(HitProxy);
	USkeletalMeshComponent* SkelMesh = ActorProxy
		? const_cast<USkeletalMeshComponent*>(Cast<USkeletalMeshComponent>(ActorProxy->PrimComponent))
		: nullptr;
	// overlay（PoseableMeshComponent）若被点到（bSelectable=false 之外的兜底）→ 改回源网格，避免误清高亮
	if (!SkelMesh && ActorProxy && OverlayMesh && ActorProxy->PrimComponent == OverlayMesh)
	{
		SkelMesh = SourceMesh;
	}
	if (!IsValid(SkelMesh) || !SkelMesh->IsRegistered() || !IsValid(SkelMesh->GetOwner())
		|| !SkelMesh->GetOwner()->IsA<AMMDActor>() || !SkelMesh->GetOwner()->IsSelected()
		|| !IsValid(SkelMesh->GetSkeletalMeshAsset()) || SkelMesh->GetSkeletalMeshAsset()->IsCompiling())
	{
		ClearOverlay();
		return false;
	}

	// 透明眼睛等部位可能不写入 HitProxy，优先检测 LOD0 上的所有重叠层。
	TArray<int32> HitSlots;
	MMDMaterialPicker::TraceSlots(SkelMesh, Click.GetOrigin(), Click.GetDirection(), HitSlots);
	const int32 MaterialSlot = MMDMaterialPicker::NextSlot(HitSlots, GetPickedSlot(SkelMesh), ActorProxy->MaterialIndex);
	if (MaterialSlot < 0 || MaterialSlot >= SkelMesh->GetNumMaterials())
	{
		ClearOverlay();
		return false;
	}

	// 材质页保留当前焦点，隐藏工作台时仍定位到内容浏览器。
	if (Page == MMDStudio::EPage::Materials)
	{
		ApplyHighlight(SkelMesh, MaterialSlot);
		bStudioPick = true;
		return true;
	}
	bStudioPick = false;

	// 1. 原材质（替换前取）
	UMaterialInterface* RealMat = SkelMesh->GetMaterial(MaterialSlot);
	const FString MatName = RealMat ? RealMat->GetName() : TEXT("None");

	// 2. 先 Content Browser 自动定位材质资产
	if (RealMat)
	{
		FContentBrowserModule& CBModule = FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser");
		TArray<FAssetData> Assets;
		Assets.Add(FAssetData(RealMat));
		CBModule.Get().SyncBrowserToAssets(Assets, true);
	}

	// 3. overlay 描边高亮（不替换原材质）
	ApplyHighlight(SkelMesh, MaterialSlot);

	// 4. 右上角提示（重叠时提示可再点切换）
	UE_LOG(LogTemp, Warning, TEXT("[MMDPick] Actor=%s 材质槽=%d 材质=%s (重叠=%d)"),
		*SkelMesh->GetOwner()->GetName(), MaterialSlot, *MatName, HitSlots.Num());

	FString NotifText = FString::Printf(TEXT("材质槽 %d\n%s"), MaterialSlot, *MatName);
	if (HitSlots.Num() > 1)
	{
		NotifText += FString::Printf(TEXT("\n（再点同位置切换 %d 个重叠）"), HitSlots.Num());
	}
	FNotificationInfo NotifInfo(FText::FromString(NotifText));
	NotifInfo.bUseLargeFont = true;
	NotifInfo.FadeInDuration = 0.1f;
	NotifInfo.ExpireDuration = 3.0f;
	FSlateNotificationManager::Get().AddNotification(NotifInfo);

	return true;
}

// ---------------- FFactory ----------------

FMMDMaterialPickerMode::FFactory::FFactory()
	: ModeInfo(FMMDMaterialPickerMode::EM_MaterialPicker, FText::FromString(TEXT("MMD Material Picker")))
{
}

void FMMDMaterialPickerMode::FFactory::OnSelectionChanged(FEditorModeTools& ModeTools, UObject* ItemUndergoingChange) const
{
	// 选中了 AMMDActor 就进入拾取模式，否则退出
	AActor* SelectedActor = nullptr;
	if (USelection* Sel = ModeTools.GetSelectedActors())
	{
		SelectedActor = Sel->Num() == 1 ? Sel->GetTop<AActor>() : nullptr;
	}

	const bool bShouldEnter = Cast<AMMDActor>(SelectedActor) != nullptr;
	if (bShouldEnter && !ModeTools.IsModeActive(FMMDMaterialPickerMode::EM_MaterialPicker))
	{
		ModeTools.ActivateMode(FMMDMaterialPickerMode::EM_MaterialPicker);
	}
	else if (!bShouldEnter && ModeTools.IsModeActive(FMMDMaterialPickerMode::EM_MaterialPicker))
	{
		ModeTools.DeactivateMode(FMMDMaterialPickerMode::EM_MaterialPicker);
	}
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioPickerTest, "Ue5MMDTools.Studio.Picker",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioPickerTest::RunTest(const FString& Parameters)
{
	using namespace MMDMaterialPicker;
	TArray<FSlotHit> Hits = {{3, 10.0}, {2, 5.0}, {1, 5.0}, {3, 1.0}};
	TArray<int32> Slots;
	TestEqual(TEXT("无 CPU 命中时退回视口材质槽"), NextSlot(Slots, INDEX_NONE, 7), 7);
	OrderedSlots(Hits, Slots);
	TestTrue(TEXT("最近命中优先、同槽去重、等距时保持顺序"), Slots == TArray<int32>({3, 2, 1}));
	TestEqual(TEXT("新区域取最近槽"), NextSlot(Slots, 7, 0), 3);
	TestEqual(TEXT("连续点击切换重叠层"), NextSlot(Slots, 3, 0), 2);
	TestEqual(TEXT("末层回到首层"), NextSlot(Slots, 1, 0), 3);
	if (!FParse::Param(FCommandLine::Get(), TEXT("MMDStudioPortraitTest"))) return true;

	AMMDActor* Actor = GEditor && GEditor->GetSelectedActorCount() == 1 ? GEditor->GetSelectedActors()->GetTop<AMMDActor>() : nullptr;
	USkeletalMeshComponent* Component = Actor ? Actor->GetMeshComponent() : nullptr;
	if (!TestTrue(TEXT("FileDrop 已选中测试角色"), IsValid(Component) && Component->IsRegistered())) return false;
	TArray<FVector3f> Positions;
	const auto* LOD = SkinLOD0(Component, Positions);
	if (!TestNotNull(TEXT("LOD0 支持批量 CPU 蒙皮"), LOD)) return false;

	// 选面积最大的三角面，沿法线穿过其重心，避免依赖角色朝向和材质命名。
	const auto* Indices = LOD->MultiSizeIndexContainer.GetIndexBuffer();
	const FTransform& Transform = Component->GetComponentTransform();
	int32 ExpectedSlot = INDEX_NONE;
	FVector Center = FVector::ZeroVector, Direction = FVector::ZeroVector;
	double BestAreaSq = 0.0;
	for (const FSkelMeshRenderSection& Section : LOD->RenderSections)
	{
		for (uint32 I = Section.BaseIndex; I < Section.BaseIndex + Section.NumTriangles * 3; I += 3)
		{
			const uint32 A = Indices->Get(I), B = Indices->Get(I + 1), C = Indices->Get(I + 2);
			if (!Positions.IsValidIndex(A) || !Positions.IsValidIndex(B) || !Positions.IsValidIndex(C)) continue;
			const FVector P = Transform.TransformPosition(FVector(Positions[A]));
			const FVector Q = Transform.TransformPosition(FVector(Positions[B]));
			const FVector R = Transform.TransformPosition(FVector(Positions[C]));
			const FVector Normal = FVector::CrossProduct(Q - P, R - P);
			if (Normal.SizeSquared() <= BestAreaSq) continue;
			BestAreaSq = Normal.SizeSquared();
			Center = (P + Q + R) / 3.0;
			Direction = Normal.GetSafeNormal();
			ExpectedSlot = Section.MaterialIndex;
		}
	}
	if (!TestTrue(TEXT("测试角色有可拾取的三角面"), ExpectedSlot >= 0 && ExpectedSlot < Component->GetNumMaterials())) return false;
	Slots.Reset();
	const double StartTime = FPlatformTime::Seconds();
	TraceSlots(Component, Center - Direction * 100.0, Direction, Slots);
	const double TraceMs = (FPlatformTime::Seconds() - StartTime) * 1000.0;
	AddInfo(FString::Printf(TEXT("[MMDStudio.Picker] Vertices=%d Sections=%d Hits=%d TraceMs=%.3f"),
		Positions.Num(), LOD->RenderSections.Num(), Slots.Num(), TraceMs));
	if (!TestTrue(TEXT("批量射线命中预期材质槽"), Slots.Contains(ExpectedSlot))) return false;

	const FLinearColor OldColor = GEngine->GetSelectionOutlineColor();
	UMaterialInterface* Original = Component->GetMaterial(ExpectedSlot);
	FMMDMaterialPickerMode Mode;
	Mode.ApplyHighlight(Component, ExpectedSlot);
	UPoseableMeshComponent* Overlay = Mode.OverlayMesh.Get();
	TestTrue(TEXT("描边组件跟随角色并独立选中"), Mode.HasOverlayFor(Component) && Overlay->IsComponentIndividuallySelected());
	const int32 Next = (ExpectedSlot + 1) % Component->GetNumMaterials();
	Mode.ApplyHighlight(Component, Next);
	Mode.ApplyHighlight(Component, Next);
	TestTrue(TEXT("换槽和重复点击复用描边组件"), Mode.OverlayMesh.Get() == Overlay && Mode.GetPickedSlot(Component) == Next
		&& Overlay->GetMaterial(Next) == GetInvisibleTranslucentMaterial()
		&& (Next == ExpectedSlot || Overlay->GetMaterial(ExpectedSlot) == GetClipMaterial()));
	Mode.ClearOverlay();
	TestTrue(TEXT("清理后原材质、选区和描边色恢复"), Mode.GetPickedSlot(Component) == INDEX_NONE
		&& Component->GetMaterial(ExpectedSlot) == Original && Actor->IsSelected() && GEngine->GetSelectionOutlineColor() == OldColor);
	return true;
}
#endif
