#include "Rendering/UMMDHeadBoneSubsystem.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Rendering/MMDEndfieldFaceData.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Animation/Skeleton.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/AutomationTest.h"
#endif

void UMMDHeadBoneSubsystem::Deinitialize()
{
	HeadFrames.Reset();
	Super::Deinitialize();
}

void UMMDHeadBoneSubsystem::BuildReferenceFrame(USkeletalMesh* Mesh, FHeadFrameCache& Frame)
{
	Frame = FHeadFrameCache();
	Frame.Mesh = Mesh;
	Frame.bInitialized = true;
	const UMMDEndfieldFaceData* Data = Mesh ? Mesh->GetAssetUserData<UMMDEndfieldFaceData>() : nullptr;
	Frame.FaceData = const_cast<UMMDEndfieldFaceData*>(Data);
	if (Data)
	{
		Frame.DataVersion = Data->Version;
		Frame.BindingSignature = Data->ComputeBindingSignature();
		Frame.SkeletonSignature = Data->HeadSkeletonSignature;
		Frame.BoneName = Data->HeadBoneName;
		Frame.CenterHeadLocal = Data->HeadCenterHeadLocal;
		Frame.ReferenceRotation = Data->HeadReferenceRotation;
		Frame.Radius = Data->HeadRadius;
		Frame.FrameVersion = Data->FrameVersion;
	}
	FString Message;
	MMDEndfieldHeadFrame::BuildReferenceFrame(Mesh, NAME_None, Frame.Reference, Message);
	Frame.LiveSkeletonSignature = MMDEndfieldHeadFrame::ComputeSkeletonSignature(Mesh, Frame.Reference.BoneName);
}

bool UMMDHeadBoneSubsystem::ApplyHeadFrame(USkeletalMeshComponent* Component, FHeadFrameCache& Frame)
{
	// 每次按当前槽位检查，换材质或原位编辑父材质后立即生效。无头部参数时跳过参考骨架与签名计算。
	struct FHeadSlot
	{
		UMaterialInterface* Material;
		int32 Index;
		bool bForward;
		bool bRight;
		bool bPosition;
	};
	static const FHashedMaterialParameterInfo ForwardParam(ParamHeadForward);
	static const FHashedMaterialParameterInfo RightParam(ParamHeadRight);
	static const FHashedMaterialParameterInfo PositionParam(ParamHeadPositionRadius);
	TArray<FHeadSlot, TInlineAllocator<16>> HeadSlots;
	const int32 SlotCount = Component->GetNumMaterials();
	for (int32 Slot = 0; Slot < SlotCount; ++Slot)
	{
		UMaterialInterface* Material = Component->GetMaterial(Slot);
		if (!Material) continue;
		FLinearColor Value;
		const bool bForward = Material->GetVectorParameterValue(ForwardParam, Value);
		const bool bRight = Material->GetVectorParameterValue(RightParam, Value);
		const bool bPosition = Material->GetVectorParameterValue(PositionParam, Value);
		if (bForward || bRight || bPosition)
			HeadSlots.Add({Material, Slot, bForward, bRight, bPosition});
	}
	if (HeadSlots.IsEmpty()) return false;

	TRACE_CPUPROFILER_EVENT_SCOPE(MMD_UpdateHeadFrame);
	USkeletalMesh* Mesh = Component->GetSkeletalMeshAsset();
	const UMMDEndfieldFaceData* Data = Mesh ? Mesh->GetAssetUserData<UMMDEndfieldFaceData>() : nullptr;
	const bool bFrameChanged = Data && (Frame.DataVersion != Data->Version || Frame.BindingSignature != Data->ComputeBindingSignature()
		|| Frame.FrameVersion != Data->FrameVersion
		|| Frame.SkeletonSignature != Data->HeadSkeletonSignature || Frame.BoneName != Data->HeadBoneName
		|| Frame.CenterHeadLocal != Data->HeadCenterHeadLocal || Frame.Radius != Data->HeadRadius
		|| Frame.ReferenceRotation != Data->HeadReferenceRotation);
	bool bSkeletonChanged = Mesh && Frame.Reference.HeadIndex != INDEX_NONE
		&& (Frame.Reference.HeadIndex >= Mesh->GetRefSkeleton().GetNum()
			|| Mesh->GetRefSkeleton().GetBoneName(Frame.Reference.HeadIndex) != Frame.Reference.BoneName);
#if WITH_EDITOR
	// 编辑器可能原位重导同一个 Mesh；不依赖 FaceData 自己更新签名，也不订阅编辑器模块事件。
	if (Mesh && Frame.bInitialized && !bSkeletonChanged)
		bSkeletonChanged = Frame.LiveSkeletonSignature != MMDEndfieldHeadFrame::ComputeSkeletonSignature(Mesh, Frame.Reference.BoneName);
#endif
	const bool bCacheRebuilt = !Frame.bInitialized || Frame.Mesh.Get() != Mesh || Frame.FaceData.IsStale()
		|| Frame.FaceData.Get() != Data || bFrameChanged || bSkeletonChanged;
	if (bCacheRebuilt)
		BuildReferenceFrame(Mesh, Frame);
	FLinearColor Forward = FLinearColor::Transparent;
	FLinearColor Right = FLinearColor::Transparent;
	FLinearColor PositionRadius = FLinearColor::Transparent;
	const FMMDReferenceHeadFrame& Reference = Frame.Reference;
	bool bValid = Mesh && Reference.bValid && Reference.HeadIndex != INDEX_NONE
		&& Component->GetComponentSpaceTransforms().IsValidIndex(Reference.HeadIndex);
	if (bValid)
	{
		const FTransform HeadTransform = Component->GetBoneTransform(Reference.HeadIndex);
		const FQuat Rotation = (HeadTransform.GetRotation() * Reference.ReferenceHeadRotation.Inverse()).GetNormalized();
		const FVector F = Rotation.RotateVector(Reference.ForwardRef).GetSafeNormal();
		const FVector U = Rotation.RotateVector(Reference.UpRef).GetSafeNormal();
		const FVector R = FVector::CrossProduct(F, U).GetSafeNormal();
		// 头骨世界变换已包含组件及骨骼缩放；半径取相对参考的最大轴，避免重复乘组件缩放。
		const FVector Scale = HeadTransform.GetScale3D().GetAbs() / Reference.ReferenceHeadScale.GetAbs();
		const float Radius = Reference.Radius * FMath::Max3(Scale.X, Scale.Y, Scale.Z);
		const FVector Center = HeadTransform.TransformPosition(Reference.CenterHeadLocal);
		bValid = !F.ContainsNaN() && !R.ContainsNaN() && !Center.ContainsNaN()
			&& FMath::IsFinite(Radius) && Radius > UE_SMALL_NUMBER && !F.IsNearlyZero() && !R.IsNearlyZero();
		if (bValid)
		{
			Forward = FLinearColor(F.X, F.Y, F.Z, 0.0f);
			Right = FLinearColor(R.X, R.Y, R.Z, 0.0f);
			PositionRadius = FLinearColor(Center.X, Center.Y, Center.Z, Radius);
		}
	}
	bool bWritten = false;
	for (const FHeadSlot& HeadSlot : HeadSlots)
	{
		const int32 Slot = HeadSlot.Index;
		UMaterialInstanceDynamic* Dynamic = Cast<UMaterialInstanceDynamic>(HeadSlot.Material);
		if (!Dynamic) Dynamic = Component->CreateDynamicMaterialInstance(Slot, HeadSlot.Material);
		if (!Dynamic) continue;
		if (bCacheRebuilt || Frame.BoundMaterials.FindRef(Slot).Get() != Dynamic)
		{
			Frame.BoundMaterials.Add(Slot, Dynamic);
			float PayloadEnabled = 0.0f, FaceSkinEnabled = 0.0f, DirectionEnabled = 0.0f, DirectionVersion = 0.0f;
			UTexture* PreviousTexture = nullptr;
			const bool bHasPayload = Dynamic->GetScalarParameterValue(FMaterialParameterInfo(TEXT("ToonNativePayloadEnabled")), PayloadEnabled);
			const bool bHasDirection = Dynamic->GetScalarParameterValue(
				FMaterialParameterInfo(UMMDEndfieldFaceData::DirectionEnabledParameter), DirectionEnabled)
				&& Dynamic->GetTextureParameterValue(FMaterialParameterInfo(UMMDEndfieldFaceData::DirectionTextureParameter), PreviousTexture);
			Dynamic->GetScalarParameterValue(FMaterialParameterInfo(UMMDEndfieldFaceData::DirectionVersionParameter), DirectionVersion);
			Dynamic->GetScalarParameterValue(FMaterialParameterInfo(TEXT("ToonFaceSkinEnabled")), FaceSkinEnabled);
			const bool bSyncPayload = bHasPayload && PayloadEnabled > 0.0f;
			// 肤色独立读取 V5 覆盖，同样必须校验缓存；手动 V4 与普通无脸部路径保持原样。
			if ((bSyncPayload || FaceSkinEnabled > 0.0f) && bHasDirection && DirectionVersion != 4.0f)
			{
				// 首帧骨骼未就绪只令头参数为零；可靠参考图仍可绑定，后续姿态就绪即自动生效。
				UTexture2D* Texture = Reference.bValid && Reference.bFromFaceData && Data && Mesh->GetMaterials().IsValidIndex(Slot)
					? Data->FindDirectionTexture(Slot, Mesh->GetMaterials()[Slot].MaterialSlotName) : nullptr;
				if (Texture)
				{
					Dynamic->SetTextureParameterValue(UMMDEndfieldFaceData::DirectionTextureParameter, Texture);
					Dynamic->SetScalarParameterValue(UMMDEndfieldFaceData::DirectionVersionParameter,
						static_cast<float>(UMMDEndfieldFaceData::CurrentVersion));
				}
				else Dynamic->SetScalarParameterValue(UMMDEndfieldFaceData::DirectionVersionParameter, 0.0f);
				// 真失效同时关闭阈值；仅同步肤色时不重新打开用户关闭的明暗开关。
				if (bSyncPayload || !Texture)
					Dynamic->SetScalarParameterValue(UMMDEndfieldFaceData::DirectionEnabledParameter, Texture ? 1.0f : 0.0f);
			}
		}
		if (HeadSlot.bForward) Dynamic->SetVectorParameterValue(ParamHeadForward, Forward);
		if (HeadSlot.bRight) Dynamic->SetVectorParameterValue(ParamHeadRight, Right);
		if (HeadSlot.bPosition) Dynamic->SetVectorParameterValue(ParamHeadPositionRadius, PositionRadius);
		bWritten = true;
	}
	return bValid && bWritten;
}

bool UMMDHeadBoneSubsystem::UpdateComponentHeadFrame(USkeletalMeshComponent* Component)
{
	if (!Component) return false;
	if (UWorld* World = Component->GetWorld())
	{
		if (UMMDHeadBoneSubsystem* Subsystem = World->GetSubsystem<UMMDHeadBoneSubsystem>())
		{
			FHeadFrameCache& Frame = Subsystem->HeadFrames.FindOrAdd(Component);
			return ApplyHeadFrame(Component, Frame);
		}
	}
	FHeadFrameCache Frame;
	return ApplyHeadFrame(Component, Frame);
}

void UMMDHeadBoneSubsystem::Tick(float DeltaTime)
{
	if (!GetWorld()) return;
	for (auto It = HeadFrames.CreateIterator(); It; ++It)
	{
		if (!It.Key().IsValid()) It.RemoveCurrent();
	}
	for (TActorIterator<AActor> Actor(GetWorld()); Actor; ++Actor)
	{
		TInlineComponentArray<USkeletalMeshComponent*> Components(*Actor);
		for (USkeletalMeshComponent* Component : Components) UpdateComponentHeadFrame(Component);
	}
}

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDHeadMaterialFilterTest, "Ue5MMDTools.Rendering.HeadMaterialFilter",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)

bool FMMDHeadMaterialFilterTest::RunTest(const FString& Parameters)
{
	UMaterialInterface* Standard = LoadObject<UMaterialInterface>(nullptr,
		TEXT("/Ue5MMDTools/Resources/MaterialInstance/M_MMDStandard_Opaque.M_MMDStandard_Opaque"));
	UMaterialInterface* Face = LoadObject<UMaterialInterface>(nullptr,
		TEXT("/Ue5MMDTools/Stages/Materials/EndfieldV2/M_MMD_EndfieldV2_Face_Opaque.M_MMD_EndfieldV2_Face_Opaque"));
	if (!TestNotNull(TEXT("MMD 经典材质"), Standard) || !TestNotNull(TEXT("头部材质"), Face)) return false;

	USkeletalMesh* Mesh = NewObject<USkeletalMesh>(GetTransientPackage());
	const auto SetHeadHeight = [](USkeletalMesh* Target, double Height)
	{
		FReferenceSkeleton Reference;
		{
			FReferenceSkeletonModifier Modifier(Reference, nullptr);
			Modifier.Add(FMeshBoneInfo(TEXT("Root"), TEXT("Root"), INDEX_NONE), FTransform::Identity);
			Modifier.Add(FMeshBoneInfo(TEXT("Head"), TEXT("Head"), 0), FTransform(FVector(0, 0, Height)));
		}
		Target->SetRefSkeleton(Reference);
		if (!Target->GetSkeleton()) Target->SetSkeleton(NewObject<USkeleton>(GetTransientPackage()));
	};
	SetHeadHeight(Mesh, 10.0);
	Mesh->GetMaterials().SetNum(2);
	USkeletalMeshComponent* Component = NewObject<USkeletalMeshComponent>(GetTransientPackage());
	Component->SetSkeletalMesh(Mesh);
	Component->SetMaterial(0, Standard);
	UMaterialInstanceConstant* Editable = NewObject<UMaterialInstanceConstant>(GetTransientPackage(), NAME_None, RF_Transient);
	Editable->SetParentEditorOnly(Standard, false);
	Component->SetMaterial(1, Editable);
	UMMDHeadBoneSubsystem::FHeadFrameCache Frame;
	UMMDHeadBoneSubsystem::ApplyHeadFrame(Component, Frame);
	TestFalse(TEXT("经典材质跳过参考骨架计算"), Frame.bInitialized);
	Editable->SetParentEditorOnly(Face, false);
	UMMDHeadBoneSubsystem::ApplyHeadFrame(Component, Frame);
	if (!TestTrue(TEXT("原位更改父材质后仅绑定头部槽"), Frame.Reference.bValid && Frame.BoundMaterials.Num() == 1
		&& Frame.BoundMaterials.FindRef(1).IsValid() && Component->GetMaterial(0) == Standard)) return false;
	const FString OldSignature = Frame.LiveSkeletonSignature;
	Component->SetMaterial(1, Standard);
	SetHeadHeight(Mesh, 20.0);
	UMMDHeadBoneSubsystem::ApplyHeadFrame(Component, Frame);
	TestEqual(TEXT("没有头部材质时跳过原位重导签名检查"), Frame.LiveSkeletonSignature, OldSignature);
	Component->SetMaterial(1, Face);
	UMMDHeadBoneSubsystem::ApplyHeadFrame(Component, Frame);
	TestTrue(TEXT("切回头部材质立即识别原位重导"), Frame.LiveSkeletonSignature != OldSignature
		&& Frame.Reference.bValid && FMath::IsNearlyEqual(Frame.Reference.Radius, 24.0f));
	USkeletalMesh* Replacement = NewObject<USkeletalMesh>(GetTransientPackage());
	SetHeadHeight(Replacement, 30.0);
	Replacement->GetMaterials().SetNum(1);
	Component->SetSkeletalMesh(Replacement);
	Component->SetMaterial(0, Face);
	UMMDHeadBoneSubsystem::ApplyHeadFrame(Component, Frame);
	TestTrue(TEXT("换网格后重建头部框架并移除旧槽绑定"), Frame.Mesh.Get() == Replacement
		&& Frame.Reference.bValid && FMath::IsNearlyEqual(Frame.Reference.Radius, 36.0f)
		&& Frame.BoundMaterials.Num() == 1 && Frame.BoundMaterials.FindRef(0).IsValid());
	return true;
}
#endif
