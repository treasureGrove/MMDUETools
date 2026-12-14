#pragma once

#include "CoreMinimal.h"
#include "Engine/AssetUserData.h"
#include "Animation/AGN_MMDSkeletalControl.h"
#include "MMDPhysicsProfile.generated.h"

class USkeletalMesh;

UENUM()
enum class EMMDPhysicsMode : uint8
{
	Always,
	Playback,
	Off
};

/** 仅覆盖当前组件，换网格后不复用旧模型的刚体下标。 */
UCLASS()
class UE5MMDTOOLS_API UMMDPhysicsProfile : public UAssetUserData
{
	GENERATED_BODY()
public:
	UPROPERTY() TObjectPtr<USkeletalMesh> Mesh;
	UPROPERTY() EMMDPhysicsMode Mode = EMMDPhysicsMode::Playback;
	UPROPERTY() float Gravity = 9.8f;
	UPROPERTY() bool bFloor = false;
	UPROPERTY() bool bOriginalEditorTick = false;
	UPROPERTY() TMap<int32, FMMDPhysicsRigidBodyData> RigidOverrides;
	UPROPERTY() TMap<int32, FMMDPhysicsJointData> JointOverrides;
	UPROPERTY() FGuid Revision;
	UPROPERTY(Transient) bool bShowBodies = false;
	UPROPERTY(Transient) bool bShowJoints = false;
	UPROPERTY(Transient) int32 SelectedBody = 0;
	UPROPERTY(Transient) int32 SelectedJoint = 0;

	bool ShouldSimulate(bool bPlaying) const
	{
		return Mode == EMMDPhysicsMode::Always || (Mode == EMMDPhysicsMode::Playback && bPlaying);
	}

	void Apply(TArray<FMMDPhysicsRigidBodyData>& Bodies, TArray<FMMDPhysicsJointData>& Joints) const
	{
		for (const auto& Pair : RigidOverrides)
			if (Bodies.IsValidIndex(Pair.Key) && Bodies[Pair.Key].Name == Pair.Value.Name) Bodies[Pair.Key] = Pair.Value;
		for (const auto& Pair : JointOverrides)
			if (Joints.IsValidIndex(Pair.Key) && Joints[Pair.Key].Name == Pair.Value.Name) Joints[Pair.Key] = Pair.Value;
	}
};
