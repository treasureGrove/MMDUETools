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
	// 原版默认重力 98 PMX 单位/s²，工程每单位 8 cm。
	static constexpr float DefaultGravity = 7.84f;
	static constexpr bool DefaultFloor = true;

	UPROPERTY() TObjectPtr<USkeletalMesh> Mesh;
	UPROPERTY() EMMDPhysicsMode Mode = EMMDPhysicsMode::Playback;
	// 旧包可能省略与类默认对象相同的值，保留原序列化基线。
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

	// 只在首次创建时填入新环境。UE 复制和加载旧对象时可能省略与类默认对象相同的字段。
	static UMMDPhysicsProfile* Create(UObject* Outer, EObjectFlags Flags = RF_NoFlags)
	{
		auto* Profile = NewObject<UMMDPhysicsProfile>(Outer, NAME_None, Flags);
		Profile->Gravity = DefaultGravity;
		Profile->bFloor = DefaultFloor;
		return Profile;
	}

	virtual void PostLoad() override
	{
		Super::PostLoad();
		// 旧配置可能没有修订号。让试播副本和动画节点也能区分它与无配置状态。
		if (!Revision.IsValid() && (Gravity != DefaultGravity || bFloor != DefaultFloor))
			Revision = FGuid::NewDeterministicGuid(GetPathName());
	}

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
