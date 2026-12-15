#include "AGN_MMDSkeletalControl.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/AnimInstanceProxy.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Physics/MMDPhysicsProfile.h"
#include "Physics/MMDPhysicsSimulator.h"

FAGN_MMDSkeletalControl::FAGN_MMDSkeletalControl() = default;

bool FAGN_MMDSkeletalControl::IsValidToEvaluate(const USkeleton*, const FBoneContainer&)
{
	return bEnablePhysics && bProfileActive && bIsInitialized;
}

void FAGN_MMDSkeletalControl::EvaluateSkeletalControl_AnyThread(
	FComponentSpacePoseContext& Output, TArray<FBoneTransform>& OutBoneTransforms)
{
	if (!bEnablePhysics || !bProfileActive || !bIsInitialized) return;
	SimulatorPtr->ConfigureSimulation(FixedTimeStep, MaxSubSteps);
    SimulatorPtr->TickMMDPhysics(Output, OutBoneTransforms, Output.AnimInstanceProxy->GetDeltaSeconds());
	OutBoneTransforms.Sort(FCompareBoneTransformIndex());
}

void FAGN_MMDSkeletalControl::PrimeMotionPose(FComponentSpacePoseContext& StartPose)
{
    if (!bEnablePhysics || !bProfileActive || !bIsInitialized) return;
    SimulatorPtr->ConfigureSimulation(FixedTimeStep, MaxSubSteps);
    TArray<FBoneTransform> Ignored;
    SimulatorPtr->TickMMDPhysics(StartPose, Ignored, 0.f);
}

void FAGN_MMDSkeletalControl::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	FAnimNode_SkeletalControlBase::Initialize_AnyThread(Context);
	SimulatorPtr.Reset();
	AppliedProfileRevision.Invalidate();
	bIsInitialized = false;
	bProfileActive = false;
}

void FAGN_MMDSkeletalControl::PreUpdate(const UAnimInstance* Instance)
{
	USkeletalMeshComponent* Component = Instance ? Instance->GetSkelMeshComponent() : nullptr;
	const auto* Profile = Component ? Component->GetAssetUserData<UMMDPhysicsProfile>() : nullptr;
	if (Profile && Profile->Mesh != Component->GetSkeletalMeshAsset()) Profile = nullptr;
	const auto* Single = Cast<UAnimSingleNodeInstance>(Instance);
	const bool bPlaying = Single ? Single->IsPlaying() : (Component && Component->GetWorld() && Component->GetWorld()->IsGameWorld());
	PreparePhysics(Component, Profile, RigidBodySaveDataArray, JointSaveDataArray,
		!Profile || Profile->ShouldSimulate(bPlaying), Single && Profile && Profile->Mode == EMMDPhysicsMode::Playback);
}

void FAGN_MMDSkeletalControl::PreparePhysics(USkeletalMeshComponent* Component, const UMMDPhysicsProfile* Profile,
	const TArray<FMMDPhysicsRigidBodyData>& Bodies, const TArray<FMMDPhysicsJointData>& Joints,
	bool bActive, bool bHoldPose, bool bHasMotion)
{
	// 仅在游戏线程读取组件和覆盖数据。暂停保留上一次的世界，关闭或修改参数则作废。
	const FGuid Revision = Profile ? Profile->Revision : FGuid();
	const bool bEnabled = bEnablePhysics && Component && !Bodies.IsEmpty();
	bProfileActive = bEnabled && bActive;
	if (!bEnabled || (!bActive && !bHoldPose) || AppliedProfileRevision != Revision)
	{
		SimulatorPtr.Reset();
		bIsInitialized = false;
		AppliedProfileRevision = Revision;
	}
	if (!bProfileActive || SimulatorPtr.IsValid()) return;

	// 先合并实例参数再创建一次世界。没有覆盖的数组直接借用，模拟器不保存引用。
	TArray<FMMDPhysicsRigidBodyData> EditedBodies;
	TArray<FMMDPhysicsJointData> EditedJoints;
	if (Profile)
	{
		if (!Profile->RigidOverrides.IsEmpty()) EditedBodies = Bodies;
		if (!Profile->JointOverrides.IsEmpty()) EditedJoints = Joints;
		Profile->Apply(EditedBodies, EditedJoints);
	}
	SimulatorPtr = MakeShared<FMMDPhysicsSimulator, ESPMode::ThreadSafe>();
	bIsInitialized = SimulatorPtr->InitializeFromPMX(EditedBodies.IsEmpty() ? Bodies : EditedBodies,
		EditedJoints.IsEmpty() ? Joints : EditedJoints, Component, bHasMotion ? EMMDPhysicsStart::Motion : EMMDPhysicsStart::Model);
	if (bIsInitialized && Profile) SimulatorPtr->ConfigureEnvironment(Profile->Gravity, Profile->bFloor);
}

void FAGN_MMDSkeletalControl::InitializeBoneReferences(const FBoneContainer&)
{
}
