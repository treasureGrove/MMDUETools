#include "Animation/MMDPhysicsPlaybackAnimInstance.h"

#include "Actors/AMMDActor.h"
#include "Animation/AnimSingleNodeInstanceProxy.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimationPoseData.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDModelDataAsset.h"
#include "Import/MMDPhysicsDataUtils.h"
#include "Physics/MMDPhysicsProfile.h"
#include "Misc/Paths.h"
#include "UObject/UnrealType.h"

struct FMMDPhysicsPlaybackProxy : public FAnimSingleNodeInstanceProxy
{
	explicit FMMDPhysicsPlaybackProxy(UAnimInstance* Instance) : FAnimSingleNodeInstanceProxy(Instance) {}

	virtual void Initialize(UAnimInstance* Instance) override
	{
		FAnimSingleNodeInstanceProxy::Initialize(Instance);
		ResetNode();
		Revision = 0;
	}

	virtual void PreUpdate(UAnimInstance* Instance, float DeltaSeconds) override
	{
		USkeletalMeshComponent* Component = Instance->GetSkelMeshComponent();
		const auto* Settings = Component ? Component->GetAssetUserData<UMMDPhysicsProfile>() : nullptr;
		if (Settings && Settings->Mesh != Component->GetSkeletalMeshAsset()) Settings = nullptr;
		const bool bSimulatePaused = Settings && Settings->Mode == EMMDPhysicsMode::Always;
		const bool bHoldPausedPose = !IsPlaying() && (!Settings || Settings->Mode == EMMDPhysicsMode::Playback);
		FAnimSingleNodeInstanceProxy::PreUpdate(Instance, IsPlaying() || bSimulatePaused ? DeltaSeconds : 0.0f);
		UMMDPhysicsPlaybackAnimInstance* Playback = CastChecked<UMMDPhysicsPlaybackAnimInstance>(Instance);
		AnimationLength = Playback->GetLength();
		if (Component && Playback->PhysicsSourceMesh != Component->GetSkeletalMeshAsset())
		{
			// 更换网格后不得继续套用旧骨架的刚体，下一次播放从新模型重新取配置。
			Playback->Rigids.Reset();
			Playback->Joints.Reset();
			Playback->PhysicsSourceMesh = Component->GetSkeletalMeshAsset();
			Playback->ResetPhysics();
		}
		if (Revision != Playback->PhysicsRevision || bPendingReset)
		{
			ResetNode();
			Revision = Playback->PhysicsRevision;
		}
		// 只在 PreUpdate 借用播放器数据，工作线程仅访问模拟器及已缓存的姿态。
		if (!Playback->bEnablePhysics || Playback->Rigids.IsEmpty()) return;
		const bool bWasInitialized = PhysicsNode.bIsInitialized;
		PhysicsNode.PreparePhysics(Component, Settings, Playback->Rigids, Playback->Joints,
			Settings ? Settings->ShouldSimulate(IsPlaying()) : IsPlaying(), bHoldPausedPose, Playback->GetCurrentAsset() != nullptr);
		if (PhysicsNode.bIsInitialized && !bWasInitialized) StartTime = GetCurrentTime();
		if (!PhysicsNode.bIsInitialized)
		{
			LastPhysicsTransforms.Reset();
			bHasPreviousTime = false;
		}
	}

	virtual bool Evaluate(FPoseContext& Output) override
	{
		const bool bEvaluated = FAnimSingleNodeInstanceProxy::Evaluate(Output);
		if (!bEvaluated || !PhysicsNode.bIsInitialized
			|| Output.Pose.GetNumBones() == 0)
		{
			return bEvaluated;
		}
		const float PlaybackTime = GetCurrentTime();
		const float ExpectedAdvance = FMath::Abs(GetDeltaSeconds() * GetPlayRate());
		// 工作线程发现时间跳转时透传本帧，下次 PreUpdate 在游戏线程重建刚体。
		float TimeDistance = FMath::Abs(PlaybackTime - PreviousTime);
		// 连续循环跨过片尾不是跳帧，不应每次循环重建物理世界。
		if (IsLooping() && AnimationLength > 0.0f)
			TimeDistance = FMath::Min(TimeDistance, FMath::Abs(TimeDistance - AnimationLength));
		if (bHasPreviousTime && TimeDistance > ExpectedAdvance + 0.002f)
		{
			bPendingReset = true;
			LastPhysicsTransforms.Reset();
			return bEvaluated;
		}
		PreviousTime = PlaybackTime;
		bHasPreviousTime = true;
		if (!PhysicsNode.ShouldEvaluateProfile() && LastPhysicsTransforms.IsEmpty())
		{
			return bEvaluated;
		}
		if (CachedBoneCount != Output.Pose.GetNumBones())
		{
			LastPhysicsTransforms.Reset();
			CachedBoneCount = Output.Pose.GetNumBones();
		}
		FComponentSpacePoseContext ComponentPose(this);
		ComponentPose.Pose.InitPose(Output.Pose);
		// 暂停保留最后的物理姿态，避免每帧继续推进 Bullet 或突然回到参考姿态。
		if (PhysicsNode.ShouldEvaluateProfile())
		{
			// 单节点播放器先走时再求值。首次更新已有时间增量时，用走时前的动作姿态启动物理。
			if (StartTime.IsSet() && PlaybackTime != StartTime.GetValue())
			{
				if (auto* Sequence = Cast<UAnimSequence>(CurrentAsset); Sequence && !Sequence->IsValidAdditive())
				{
					FPoseContext Initial(this);
					FAnimationPoseData InitialData(Initial);
					Sequence->GetAnimationPose(InitialData, FAnimExtractContext(double(StartTime.GetValue()), Sequence->bEnableRootMotion));
					FComponentSpacePoseContext InitialCS(this);
					InitialCS.Pose.InitPose(Initial.Pose);
					PhysicsNode.PrimeMotionPose(InitialCS);
				}
			}
			StartTime.Reset();
			LastPhysicsTransforms.Reset();
			PhysicsNode.EvaluateSkeletalControl_AnyThread(ComponentPose, LastPhysicsTransforms);
		}
		if (!LastPhysicsTransforms.IsEmpty())
		{
			ComponentPose.Pose.SafeSetCSBoneTransforms(LastPhysicsTransforms);
		}
		FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(ComponentPose.Pose), Output.Pose);
		return bEvaluated;
	}

	void ResetNode()
	{
		PhysicsNode = FAGN_MMDSkeletalControl();
		StartTime.Reset();
		bPendingReset = false;
		LastPhysicsTransforms.Reset();
		bHasPreviousTime = false;
		CachedBoneCount = 0;
	}

	FAGN_MMDSkeletalControl PhysicsNode;
	TOptional<float> StartTime;
	TArray<FBoneTransform> LastPhysicsTransforms;
	uint32 Revision = 0;
	bool bPendingReset = false;
	bool bHasPreviousTime = false;
	float PreviousTime = 0.0f;
	float AnimationLength = 0.0f;
	int32 CachedBoneCount = 0;
};

namespace
{
	bool ReadOriginalAnimNodeData(USkeletalMeshComponent* Component,
		TArray<FMMDPhysicsRigidBodyData>& Rigids, TArray<FMMDPhysicsJointData>& Joints)
	{
		UAnimInstance* Source = Component->GetAnimInstance();
		if (!Source && Component->GetAnimClass())
		{
			Source = Cast<UAnimInstance>(Component->GetAnimClass()->GetDefaultObject());
		}
		if (!Source)
		{
			return false;
		}
		for (TFieldIterator<FStructProperty> It(Source->GetClass()); It; ++It)
		{
			if (It->Struct == FAGN_MMDSkeletalControl::StaticStruct())
			{
				const FAGN_MMDSkeletalControl* Node = It->ContainerPtrToValuePtr<FAGN_MMDSkeletalControl>(Source);
				if (Node && !Node->RigidBodySaveDataArray.IsEmpty())
				{
					Rigids = Node->RigidBodySaveDataArray;
					Joints = Node->JointSaveDataArray;
					return true;
				}
			}
		}
		return false;
	}
}

UMMDPhysicsPlaybackAnimInstance* UMMDPhysicsPlaybackAnimInstance::PlayMMDAnimation(
	USkeletalMeshComponent* Component, UAnimationAsset* Animation, bool bLoop, bool bInEnablePhysics)
{
	if (!IsInGameThread() || !IsValid(Component) || !Component->IsRegistered()
		|| !Component->GetSkeletalMeshAsset() || !IsValid(Animation))
	{
		return nullptr;
	}
	TArray<FMMDPhysicsRigidBodyData> SourceRigids;
	TArray<FMMDPhysicsJointData> SourceJoints;
	if (const UMMDSkeletalMeshUserData* UserData = Component->GetSkeletalMeshAsset()->GetAssetUserData<UMMDSkeletalMeshUserData>())
	{
		if (UserData->ModelDataAsset)
		{
			SourceRigids = UserData->ModelDataAsset->Rigids;
			SourceJoints = UserData->ModelDataAsset->Joints;
		}
	}
	UMMDPhysicsPlaybackAnimInstance* Playback = Cast<UMMDPhysicsPlaybackAnimInstance>(Component->GetAnimInstance());
	if (SourceRigids.IsEmpty() && Playback && Playback->PhysicsSourceMesh == Component->GetSkeletalMeshAsset())
	{
		SourceRigids = Playback->Rigids;
		SourceJoints = Playback->Joints;
	}
	if (SourceRigids.IsEmpty())
	{
		ReadOriginalAnimNodeData(Component, SourceRigids, SourceJoints);
	}
#if WITH_EDITOR
	// 旧资产尚未保存物理数据时，只读取已有来源配置运行态，不改写旧模型资产。
	if (SourceRigids.IsEmpty())
	{
		FString SourcePath;
		if (const AMMDActor* Actor = Cast<AMMDActor>(Component->GetOwner()))
		{
			SourcePath = Actor->SourcePMXFilePath;
		}
		if (SourcePath.IsEmpty())
		{
			const UMMDSkeletalMeshUserData* UserData = Component->GetSkeletalMeshAsset()->GetAssetUserData<UMMDSkeletalMeshUserData>();
			if (UserData && UserData->ModelDataAsset) SourcePath = UserData->ModelDataAsset->SourcePMXFilePath;
		}
		if (!SourcePath.IsEmpty() && FPaths::FileExists(SourcePath))
		{
			TPMXParser Parser;
			if (Parser.ParsePMXFile(SourcePath)) BuildMMDPhysicsData(Parser.PMXInfo, SourceRigids, SourceJoints);
		}
	}
#endif
	if (!Playback)
	{
		Component->SetAnimInstanceClass(StaticClass());
		Playback = Cast<UMMDPhysicsPlaybackAnimInstance>(Component->GetAnimInstance());
	}
	if (!Playback)
	{
		return nullptr;
	}
	Playback->SetPhysicsData(SourceRigids, SourceJoints);
	Playback->SetPhysicsEnabled(bInEnablePhysics);
	Playback->SetAnimationAsset(Animation, bLoop);
	if (Playback->GetCurrentAsset() != Animation)
	{
		return nullptr;
	}
	Playback->SetPlaying(true);
#if WITH_EDITOR
	Component->SetUpdateAnimationInEditor(true);
#endif
	return Playback;
}

void UMMDPhysicsPlaybackAnimInstance::SetPhysicsData(const TArray<FMMDPhysicsRigidBodyData>& InRigids,
	const TArray<FMMDPhysicsJointData>& InJoints)
{
	Rigids = InRigids;
	Joints = InJoints;
	PhysicsSourceMesh = GetSkelMeshComponent() ? GetSkelMeshComponent()->GetSkeletalMeshAsset() : nullptr;
	ResetPhysics();
}

void UMMDPhysicsPlaybackAnimInstance::ConfigurePhysicsFromPMX(const PMXDatas& PMXData)
{
	BuildMMDPhysicsData(PMXData, Rigids, Joints);
	PhysicsSourceMesh = GetSkelMeshComponent() ? GetSkelMeshComponent()->GetSkeletalMeshAsset() : nullptr;
	ResetPhysics();
}

void UMMDPhysicsPlaybackAnimInstance::SetPhysicsEnabled(bool bEnabled)
{
	if (bEnablePhysics != bEnabled)
	{
		bEnablePhysics = bEnabled;
		ResetPhysics();
	}
}

void UMMDPhysicsPlaybackAnimInstance::ResetPhysics()
{
	++PhysicsRevision;
	bPhysicsInitialized = false;
}

void UMMDPhysicsPlaybackAnimInstance::SeekMMDAnimation(float TimeSeconds, bool bFireNotifies)
{
	if (!FMath::IsFinite(TimeSeconds)) return;
	SetPosition(FMath::Clamp(TimeSeconds, 0.0f, GetLength()), bFireNotifies);
	ResetPhysics();
}

void UMMDPhysicsPlaybackAnimInstance::SetAnimationAsset(UAnimationAsset* NewAsset, bool bIsLooping, float InPlayRate)
{
	Super::SetAnimationAsset(NewAsset, bIsLooping, InPlayRate);
	ResetPhysics();
}

FAnimInstanceProxy* UMMDPhysicsPlaybackAnimInstance::CreateAnimInstanceProxy()
{
	return new FMMDPhysicsPlaybackProxy(this);
}

void UMMDPhysicsPlaybackAnimInstance::DestroyAnimInstanceProxy(FAnimInstanceProxy* Proxy)
{
	delete static_cast<FMMDPhysicsPlaybackProxy*>(Proxy);
}

void UMMDPhysicsPlaybackAnimInstance::NativePostEvaluateAnimation()
{
	Super::NativePostEvaluateAnimation();
	const FMMDPhysicsPlaybackProxy& Proxy = GetProxyOnGameThread<FMMDPhysicsPlaybackProxy>();
	bPhysicsInitialized = Proxy.PhysicsNode.bIsInitialized && !Proxy.bPendingReset;
}
