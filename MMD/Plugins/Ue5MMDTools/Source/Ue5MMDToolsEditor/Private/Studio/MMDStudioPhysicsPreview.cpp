#include "Studio/MMDStudioPhysicsInternal.h"
#include "Studio/MMDStudioService.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/MMDPhysicsPlaybackAnimInstance.h"
#include "Editor.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "Materials/MaterialInterface.h"

namespace MMDStudioPhysics
{
void FBakeSettings::Capture(const FTarget& Target, int32 InRate, int32 InWarmup)
{
	Component = Target.Mesh;
	Mesh = Target.Mesh->GetSkeletalMeshAsset();
	ToWorld = Target.Mesh->GetComponentTransform();
	Gravity = Target.Profile ? Target.Profile->Gravity : 9.8f;
	bFloor = Target.Profile && Target.Profile->bFloor;
	Rate = InRate;
	Warmup = InWarmup;
	Bodies = Target.Data->Rigids;
	Joints = Target.Data->Joints;
	if (Target.Profile) Target.Profile->Apply(Bodies, Joints);
}

bool FBakeSettings::Matches(const FTarget& Target, int32 InRate, int32 InWarmup) const
{
	if (!Target.Mesh || !Target.Data || Component.Get() != Target.Mesh || Mesh.Get() != Target.Mesh->GetSkeletalMeshAsset()
		|| !ToWorld.Equals(Target.Mesh->GetComponentTransform()) || Rate != InRate || Warmup != InWarmup
		|| Gravity != (Target.Profile ? Target.Profile->Gravity : 9.8f) || bFloor != (Target.Profile && Target.Profile->bFloor)
		|| Bodies.Num() != Target.Data->Rigids.Num() || Joints.Num() != Target.Data->Joints.Num()) return false;
	for (int32 I = 0; I < Bodies.Num(); ++I)
		if (!FMMDPhysicsRigidBodyData::StaticStruct()->CompareScriptStruct(&Bodies[I], &Target.Body(I), 0)) return false;
	for (int32 I = 0; I < Joints.Num(); ++I)
		if (!FMMDPhysicsJointData::StaticStruct()->CompareScriptStruct(&Joints[I], &Target.Joint(I), 0)) return false;
	return true;
}

static TWeakObjectPtr<USkeletalMeshComponent> PreviewOriginal;
static TWeakObjectPtr<USkeletalMeshComponent> PreviewCopy;

USkeletalMeshComponent* DisplayMesh(USkeletalMeshComponent* Source)
{
	return PreviewOriginal.Get() == Source && PreviewCopy.IsValid() ? PreviewCopy.Get() : Source;
}

FPreview::~FPreview() { Stop(); }

bool FPreview::Start(UAnimSequence* Animation, FString& Error, bool bUseCache)
{
	Stop();
	FTarget Target;
	if (!Target.Resolve() || !Animation || !Animation->GetSkeleton() || Target.Mesh->GetSkeletalMeshAsset()->GetSkeleton() != Animation->GetSkeleton())
	{
		Error = TEXT("请选择带物理的角色及同骨架的动画。");
		return false;
	}
	if (PreviewCopy.IsValid() || Target.Mesh->GetOwner()->IsHiddenEd() || ULevelSequenceEditorBlueprintLibrary::IsPlaying())
	{
		Error = TEXT("请先暂停 Sequencer、结束其他试播并显示选中的角色。");
		return false;
	}
	// 副本不属于角色，不改变原组件的动画蓝图、材质或序列绑定。
	Copy.Reset(NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient));
	Copy->bSelectable = false;
	Copy->SetDisablePostProcessBlueprint(true);
	Copy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Copy->SetSkeletalMesh(Target.Mesh->GetSkeletalMeshAsset());
	Copy->SetWorldTransform(Target.Mesh->GetComponentTransform());
	for (int32 I = 0; I < Target.Mesh->GetNumMaterials(); ++I) Copy->SetMaterial(I,Target.Mesh->GetMaterial(I));
	Copy->SetOverlayMaterial(Target.Mesh->GetOverlayMaterial());
	Copy->RegisterComponentWithWorld(Target.Mesh->GetWorld());
	if (!UMMDPhysicsPlaybackAnimInstance::PlayMMDAnimation(Copy.Get(),Animation,true,!bUseCache))
	{
		Error = TEXT("无法创建临时物理播放器。");
		Stop();
		return false;
	}
	Copy->SetComponentTickEnabled(false);
	bCached = bUseCache;
	Original = Target.Mesh;
	PreviewOriginal = Original;
	PreviewCopy = Copy.Get();
	bPoseDirty = true;
	SyncProfile(Target.Profile);
	Target.Mesh->GetOwner()->SetIsTemporarilyHiddenInEditor(true);
	WorldCleanup = FWorldDelegates::OnWorldCleanup.AddLambda([this](UWorld* World,bool,bool){ if (Copy.IsValid() && Copy->GetWorld()==World) Stop(); });
	BeginPlay = FEditorDelegates::PreBeginPIE.AddLambda([this](bool){ Stop(); });
	TickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this,&FPreview::Tick));
	return true;
}

void FPreview::SyncProfile(const UMMDPhysicsProfile* Profile)
{
	if (bCached) return;
	const FGuid Current = Profile ? Profile->Revision : FGuid();
	if (Revision == Current) return;
	Revision = Current;
	bPoseDirty = true;
	Copy->RemoveUserDataOfClass(UMMDPhysicsProfile::StaticClass());
	if (Current.IsValid())
	{
		const FName Name = MakeUniqueObjectName(Copy.Get(), UMMDPhysicsProfile::StaticClass());
		Copy->AddAssetUserData(DuplicateObject<UMMDPhysicsProfile>(Profile, Copy.Get(), Name));
	}
	if (auto* Player = Cast<UMMDPhysicsPlaybackAnimInstance>(Copy->GetAnimInstance())) Player->ResetPhysics();
}

void FPreview::ObserveAnimation(UAnimSequence* Animation)
{
	// 暂停期间修改关键帧或替换数据模型时，重新求值一次。
	UObject* Model = Animation ? Animation->GetDataModelInterface().GetObject() : nullptr;
	if (AnimationModel.Get() == Model && !AnimationModel.IsStale()) return;
	if (auto* Old = Cast<IAnimationDataModel>(AnimationModel.Get())) Old->GetModifiedEvent().Remove(ModelChanged);
	ModelChanged.Reset();
	AnimationModel = Model;
	bPoseDirty = true;
	if (auto* Data = Cast<IAnimationDataModel>(Model))
		ModelChanged = Data->GetModifiedEvent().AddLambda([this](const auto&, auto*, const auto&){ bPoseDirty = true; });
}

bool FPreview::Tick(float Delta)
{
	FTarget Target;
	if (MMDStudio::VisiblePage() != MMDStudio::EPage::Physics || !Copy.IsValid() || !Target.Resolve()
		|| Original.Get()!=Target.Mesh || Copy->GetSkeletalMeshAsset()!=Target.Mesh->GetSkeletalMeshAsset()
		|| ULevelSequenceEditorBlueprintLibrary::IsPlaying() || !Target.Mesh->GetOwner()->IsTemporarilyHiddenInEditor())
	{
		TickHandle.Reset();
		Stop();
		return false;
	}
	SyncProfile(Target.Profile);
	const FTransform& ToWorld = Target.Mesh->GetComponentTransform();
	if (!Copy->GetComponentTransform().Equals(ToWorld, 0.))
	{
		Copy->SetWorldTransform(ToWorld);
		bPoseDirty = true;
	}
	const bool bAlways = !bCached && Target.Profile && Target.Profile->Mode == EMMDPhysicsMode::Always;
	if (!bAlways && !IsPlaying())
	{
		auto* Player = Cast<UMMDPhysicsPlaybackAnimInstance>(Copy->GetAnimInstance());
		ObserveAnimation(Player ? Cast<UAnimSequence>(Player->GetCurrentAsset()) : nullptr);
		if (!bPoseDirty && Copy->bRequiredBonesUpToDate) return true;
	}
	bPoseDirty = false;
	Copy->TickAnimation(FMath::Min(Delta,1.f/15.f),false);
	Copy->RefreshBoneTransforms();
	return true;
}

bool FPreview::IsPlaying() const
{
	const auto* Player = Copy.IsValid() ? Cast<UMMDPhysicsPlaybackAnimInstance>(Copy->GetAnimInstance()) : nullptr;
	return Player && Player->IsPlaying();
}

void FPreview::TogglePause()
{
	if (Copy.IsValid())
		if (auto* Player = Cast<UMMDPhysicsPlaybackAnimInstance>(Copy->GetAnimInstance())) Player->SetPlaying(!Player->IsPlaying());
}

float FPreview::Time() const
{
	if (IsActive())
		if (auto* Player = Cast<UMMDPhysicsPlaybackAnimInstance>(Copy->GetAnimInstance())) return Player->GetCurrentTime();
	return 0.f;
}

float FPreview::Duration() const
{
	if (IsActive())
		if (auto* Player = Cast<UMMDPhysicsPlaybackAnimInstance>(Copy->GetAnimInstance())) return Player->GetLength();
	return 0.f;
}

void FPreview::SeekCache(float Seconds)
{
	if (!IsCache()) return;
	if (auto* Player = Cast<UMMDPhysicsPlaybackAnimInstance>(Copy->GetAnimInstance()))
	{
		Player->SetPlaying(false);
		Player->SeekMMDAnimation(Seconds, false);
		bPoseDirty = true;
	}
}

void FPreview::Stop()
{
	ObserveAnimation(nullptr);
	if (TickHandle.IsValid()) FTSTicker::GetCoreTicker().RemoveTicker(TickHandle);
	TickHandle.Reset();
	FWorldDelegates::OnWorldCleanup.Remove(WorldCleanup);
	FEditorDelegates::PreBeginPIE.Remove(BeginPlay);
	WorldCleanup.Reset();
	BeginPlay.Reset();
	if (Original.IsValid() && IsValid(Original->GetOwner())) Original->GetOwner()->SetIsTemporarilyHiddenInEditor(false);
	if (PreviewCopy.Get() == Copy.Get()) { PreviewCopy.Reset(); PreviewOriginal.Reset(); }
	Original.Reset();
	bCached = false;
	Revision.Invalidate();
	if (Copy.IsValid()) Copy->DestroyComponent();
	Copy.Reset();
}
}
