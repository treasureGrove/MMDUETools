#pragma once
#include "CoreMinimal.h"
#include "btBulletDynamicsCommon.h"    
#include "TPMXParser.h"
#include "AGN_MMDSkeletalControl.h"

class FMMDMotionState : public btMotionState
{
public:
    FTransform UEWorldTransform;

    static constexpr float UEToBullet = 0.01f;   
    static constexpr float BulletToUE = 100.0f;  

    FMMDMotionState(const FTransform& InUETransform)
        : UEWorldTransform(InUETransform)
    {
    }

    virtual void getWorldTransform(btTransform& worldTrans) const override
    {
		FVector UEPos = UEWorldTransform.GetLocation(); // cm
		btVector3 BtPos = btVector3(UEPos.X * UEToBullet, UEPos.Z * UEToBullet, -UEPos.Y * UEToBullet); // m

		worldTrans.setOrigin(BtPos);

		FQuat UEQuat = UEWorldTransform.GetRotation();
        worldTrans.setRotation(btQuaternion(UEQuat.X, UEQuat.Z, -UEQuat.Y, UEQuat.W));
    }

    virtual void setWorldTransform(const btTransform& worldTrans) override
    {
		btVector3 BtPos = worldTrans.getOrigin(); // m
		FVector UEPos(BtPos.x() * BulletToUE, -BtPos.z() * BulletToUE, BtPos.y() * BulletToUE); // cm
		UEWorldTransform.SetLocation(UEPos);
        
        btQuaternion BulletQuat = worldTrans.getRotation();
        FQuat UEQuat(BulletQuat.x(), -BulletQuat.z(), BulletQuat.y(), BulletQuat.w());
        UEQuat.Normalize();
        UEWorldTransform.SetRotation(UEQuat);
    }
};
struct BulletMMDRigidRuntime
{
    btCollisionShape* Shape = nullptr;
    btRigidBody* Body = nullptr;
    FMMDMotionState* MotionState = nullptr;
    int32 MeshBoneIndex = INDEX_NONE;
    int32 DrivenAncestor = INDEX_NONE;
    btTransform ShapeOffset;
    btTransform InverseShapeOffset;
    int32 PhysicsMode = 0; // 0=Kinematic, 1=Dynamic, 2=BoneTracked
};

class UE5MMDTOOLS_API FMMDPhysicsSimulator
{
public:
    FMMDPhysicsSimulator() = default;
    ~FMMDPhysicsSimulator() { Shutdown(); }

	bool InitializeFromPMX(const TArray<FMMDPhysicsRigidBodyData>& SaveRigid, const TArray<FMMDPhysicsJointData>& SaveJoint,
        USkeletalMeshComponent* InSkelComp);

    void ConfigureSimulation(float InFixedTimeStep, int32 InMaxSubSteps);
    void ConfigureEnvironment(float Gravity, bool bFloor);
    static FTransform ModelTransform(const FVector& Position, const FVector& Rotation);
    void InitializeBulletWorld(int32 BodyCount = 1024);
    void InitializeRigidBody(const TArray<FMMDPhysicsRigidBodyData>& SaveRigid);
    void InitializeJoints(const TArray<FMMDPhysicsJointData>& SaveJoint);
    void StepSimulationMMD(float DeltaSeconds);
    void Shutdown();

    void TickMMDPhysics(FComponentSpacePoseContext& InPose, TArray<FBoneTransform>& OutBoneTransforms);
    void TickMMDPhysicsOnComponentTransforms(TArray<FTransform>& InOutComponentTransforms, const FTransform& ComponentToWorld, float DeltaSeconds);

    bool IsInitialized() const { return bInitialized; }
#if WITH_EDITOR || WITH_DEV_AUTOMATION_TESTS
    static TAtomic<uint64> WorldCreations;
    static TAtomic<uint64> SimulationCalls;
#endif

private:
    template<typename ReadBone, typename WriteBone>
    void TickPose(const FTransform& ComponentToWorld, float DeltaSeconds, ReadBone Read, WriteBone Write);
    btDefaultCollisionConfiguration* CollisionConfiguration = nullptr;
    btCollisionDispatcher* Dispatcher = nullptr;
    btDbvtBroadphase* Broadphase = nullptr;
    btSequentialImpulseConstraintSolver* Solver = nullptr;
    btDiscreteDynamicsWorld* DynamicsWorld = nullptr;

    TArray<btGeneric6DofSpringConstraint*> BulletJoints;
    
    bool bInitialized = false;
    int32 MaxSubSteps = 4;
    float FixedTimeStep = 1.f / 60.f;
    float MaxDeltaSeconds = 1.f / 15.f;

    bool bFirstSyncDone = false;
    btStaticPlaneShape* FloorShape = nullptr;
    btRigidBody* FloorBody = nullptr;

	TArray<BulletMMDRigidRuntime> BulletRigidsRuntime;
    // 下标保留 PMX 原顺序，同骨多刚体按原顺序写回。
    TArray<int32> DrivenByBones;
    TArray<int32> DrivingBones;
    // 模式 2 需要使用本帧物理父骨的位置和朝向，写回前保留输入姿态。
    TArray<int32> AlignedBodies;
    TArray<FTransform> SolvedBones;
    struct FInheritedBone
    {
        int32 Bone;
        int32 Parent;
        FTransform Local;
    };
    TArray<FInheritedBone> InheritedBones;
	USkeletalMeshComponent* OwnerSkelComp = nullptr;
};
