#include "MMDPhysicsSimulator.h"
#include <btBulletDynamicsCommon.h>
#include "Animation/AnimInstanceProxy.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Physics/MMDPhysicsProfile.h"


// Internal config (previously console vars). Adjust defaults here instead of console commands.
#pragma region  工具函数
static constexpr float MMD_SCALE = 0.08f; // PMX->真实米缩放 (1 PMX unit -> 0.08 m)
static constexpr float UE_CM_PER_M = 100.f;
static constexpr float UNIT_SCALE = MMD_SCALE * UE_CM_PER_M;
static FORCEINLINE FTransform BulletToUE(const btTransform& Bt, float UnitScale = UNIT_SCALE)
{
    const btVector3 P = Bt.getOrigin();
    // Bullet: (Xb, Yb, Zb)  -> UE: (Xu, Yu, Zu)
    // 我们用映射： Bullet(x, y, z) -> UE( x, -z, y ) * UnitScale (cm)
    FVector UEPos(P.x() * UnitScale, -P.z() * UnitScale, P.y() * UnitScale);

    const btQuaternion Q = Bt.getRotation();
    // 对应的四元数分量映射（axes map X->X, Y->Z, Z->-Y）
    FQuat UEQuat(Q.x(), -Q.z(), Q.y(), Q.w());
    if (!UEQuat.IsNormalized()) UEQuat.Normalize();

    return FTransform(UEQuat, UEPos, FVector(1.f));
}
static FORCEINLINE btTransform UEToBullet(const FTransform& UE, float UnitScale = UNIT_SCALE)
{
    const FVector P = UE.GetLocation();
    // 逆变换： UE(X, Y, Z) -> Bullet( X, Z, -Y ) / UnitScale (because Bullet units = PMX units)
    btVector3 BtPos(P.X / UnitScale, P.Z / UnitScale, -P.Y / UnitScale);

    const FQuat Q = UE.GetRotation();
    btQuaternion BtQuat(Q.X, Q.Z, -Q.Y, Q.W);

    btTransform Out;
    Out.setOrigin(BtPos);
    Out.setRotation(BtQuat);
    return Out;
}
FTransform FMMDPhysicsSimulator::ModelTransform(const FVector& Position, const FVector& Rotation)
{
    // PMX 弧度按 Ry * Rx * Rz 合成后再换轴，和导入的骨骼四元数一致。
    btQuaternion Q;
    Q.setEuler(Rotation.Y, Rotation.X, Rotation.Z);
    const FQuat Orientation(Q.x(), -Q.z(), Q.y(), Q.w());
    return FTransform(Orientation.GetNormalized(), FVector(Position.X, -Position.Z, Position.Y) * UNIT_SCALE);
}
static btCollisionShape* CreateCollisionShape(const FMMDPhysicsRigidBodyData& Rigid)
{
    switch (Rigid.ShapeType)
    {
    case 0: // Sphere
    {
        const float Radius = Rigid.ShapeSize.X* MMD_SCALE;
        return new btSphereShape(Radius);
    }

    case 1: // Box
    {
        // PMX 盒体保存三轴半长，btBoxShape 也接收半长。
        return new btBoxShape(btVector3(Rigid.ShapeSize.X * MMD_SCALE,
            Rigid.ShapeSize.Y * MMD_SCALE, Rigid.ShapeSize.Z * MMD_SCALE));
    }

    case 2: // Capsule
    {
        const float Radius = Rigid.ShapeSize.X* MMD_SCALE;
        const float Height = Rigid.ShapeSize.Y* MMD_SCALE;

        // 在 MMD/Bullet 中：胶囊默认沿 Y 轴
        // 在 UE 中：胶囊沿 Z 轴，但这里我们是创建 Bullet 碰撞体，使用 Bullet 规范即可。

        return new btCapsuleShape(Radius, Height);
    }

    default:
        // 如果 PMX 数据非法，给个默认球体避免崩溃
        UE_LOG(LogTemp, Error, TEXT("CreateCollisionShape: Unknown shape type %d, using default sphere"), Rigid.ShapeType);
        return new btSphereShape(1.0f);
    }
}
#pragma endregion

bool FMMDPhysicsSimulator::InitializeFromPMX(const TArray<FMMDPhysicsRigidBodyData>& SaveRigid, const TArray<FMMDPhysicsJointData>& SaveJoint,USkeletalMeshComponent* InSkelComp)
{
    if(!InSkelComp){ UE_LOG(LogTemp, Error, TEXT("InitializeFromPMX failed: SkeletalMeshComponent null")); return false; }
    Shutdown();
    for (const FMMDPhysicsRigidBodyData& Rigid : SaveRigid)
    {
        if (Rigid.PhysicsMode < 0 || Rigid.PhysicsMode > 2)
        {
            UE_LOG(LogTemp, Error, TEXT("InitializeFromPMX failed: invalid PhysicsMode %d"), Rigid.PhysicsMode);
            return false;
        }
    }
    OwnerSkelComp=InSkelComp;
    // 无刚体是合法模型，不需要创建 Bullet 世界。
    if (SaveRigid.IsEmpty())
    {
        bInitialized = true;
        return true;
    }
    InitializeBulletWorld(SaveRigid.Num());
    InitializeRigidBody(SaveRigid);
    InitializeJoints(SaveJoint);
    bInitialized=true;
    bFirstSyncDone=false;
    return true;
}

void FMMDPhysicsSimulator::ConfigureSimulation(float InFixedTimeStep, int32 InMaxSubSteps)
{
    FixedTimeStep = FMath::Max(1.e-4f, InFixedTimeStep);
    MaxSubSteps = FMath::Clamp(InMaxSubSteps, 1, 16);
    MaxDeltaSeconds = FMath::Max(1.f / 15.f, FixedTimeStep * MaxSubSteps);
}

void FMMDPhysicsSimulator::ConfigureEnvironment(float Gravity, bool bFloor)
{
    if (!DynamicsWorld) return;
    DynamicsWorld->setGravity(btVector3(0.f, -Gravity, 0.f));
    if (bFloor && !FloorBody)
    {
        // 工作台可选地面位于世界 Z=0，使用第 16 碰撞组。
        FloorShape = new btStaticPlaneShape(btVector3(0, 1, 0), 0.f);
        FloorBody = new btRigidBody(0.f, nullptr, FloorShape);
        DynamicsWorld->addRigidBody(FloorBody, 1 << 15, 0xffff);
    }
    else if (!bFloor && FloorBody)
    {
        DynamicsWorld->removeRigidBody(FloorBody);
        delete FloorBody;
        FloorBody = nullptr;
        delete FloorShape;
        FloorShape = nullptr;
    }
}

#if WITH_EDITOR || WITH_DEV_AUTOMATION_TESTS
TAtomic<uint64> FMMDPhysicsSimulator::WorldCreations(0);
TAtomic<uint64> FMMDPhysicsSimulator::SimulationCalls(0);
#endif

void FMMDPhysicsSimulator::InitializeBulletWorld(int32 BodyCount)
{
#if WITH_EDITOR || WITH_DEV_AUTOMATION_TESTS
    ++WorldCreations;
#endif
    // 默认两池各预分配 4096 项。按角色规模预留，密集接触仍由 Bullet 动态分配。
    btDefaultCollisionConstructionInfo Info;
    const int32 Reserve = 4 * FMath::Clamp(BodyCount, 16, 1024);
    Info.m_defaultMaxPersistentManifoldPoolSize = Reserve;
    Info.m_defaultMaxCollisionAlgorithmPoolSize = Reserve;
    CollisionConfiguration = new btDefaultCollisionConfiguration(Info);
    Dispatcher = new btCollisionDispatcher(CollisionConfiguration);
    Broadphase = new btDbvtBroadphase();
    Solver = new btSequentialImpulseConstraintSolver();

    DynamicsWorld = new btDiscreteDynamicsWorld(
        Dispatcher,
        Broadphase,
        Solver,
        CollisionConfiguration
    );

    ConfigureEnvironment(UMMDPhysicsProfile::DefaultGravity, UMMDPhysicsProfile::DefaultFloor);
}
void FMMDPhysicsSimulator::InitializeRigidBody(const TArray<FMMDPhysicsRigidBodyData>& SaveRigid)
{
    if(!DynamicsWorld) return;
    if (SaveRigid.Num() <= 0)
    {
        return;
    }
    if(BulletRigidsRuntime.Num()>0)
    {
        UE_LOG(LogTemp, Warning, TEXT("InitializeRigidBody: Rigid bodies already initialized, skipping"));
		checkf(false, TEXT("BulletRigidBodies is not empty!"));
        return;
	}

    const FTransform C2W = OwnerSkelComp ? OwnerSkelComp->GetComponentTransform() : FTransform::Identity;
    // Build ref-pose component space transforms once to avoid using a transient pose.
    TArray<FTransform> RefCS;
    if (OwnerSkelComp)
    {
        if (const USkeletalMesh* Mesh = OwnerSkelComp->GetSkeletalMeshAsset())
        {
            const FReferenceSkeleton& RefSkel = Mesh->GetRefSkeleton();
            const TArray<FTransform>& RefLocal = RefSkel.GetRefBonePose();
            RefCS.SetNum(RefLocal.Num());
            for (int32 i = 0; i < RefLocal.Num(); ++i)
            {
                const int32 Parent = RefSkel.GetParentIndex(i);
                RefCS[i] = (Parent >= 0) ? (RefLocal[i] * RefCS[Parent]) : RefLocal[i];
            }
        }
    }

    BulletRigidsRuntime.Reserve(SaveRigid.Num());
    for (const FMMDPhysicsRigidBodyData& Rigid : SaveRigid)
    {
        BulletMMDRigidRuntime NewRigidBody;
        NewRigidBody.Shape = CreateCollisionShape(Rigid);
        NewRigidBody.MeshBoneIndex = Rigid.RelatedBoneIndex >= 0 && Rigid.RelatedBoneIndex < MAX_int32
            ? Rigid.RelatedBoneIndex + 1 : INDEX_NONE;
        // 1) 刚体世界 Transform（UE，cm）——PMX 刚体位置是模型空间（不是骨骼局部）
        const FTransform RigidCS = ModelTransform(Rigid.ShapePosition, Rigid.ShapeRotation);
        const FTransform RigidWS = RigidCS * C2W;

        // 2) 骨骼世界 Transform（UE，cm）
        FTransform BoneWS = C2W; // 默认 Root
        if (NewRigidBody.MeshBoneIndex != INDEX_NONE)
        {
            const int32 SkelBoneIndex = NewRigidBody.MeshBoneIndex; // 导入时增加了根骨骼
            if (RefCS.IsValidIndex(SkelBoneIndex))
            {
                BoneWS = RefCS[SkelBoneIndex] * C2W;
            }
            else if (OwnerSkelComp && OwnerSkelComp->GetNumBones() > SkelBoneIndex)
            {
                BoneWS = OwnerSkelComp->GetBoneTransform(SkelBoneIndex) * C2W;
            }
        }

        // 3) UE -> Bullet
        const btTransform BoneWorldBT = UEToBullet(BoneWS, UE_CM_PER_M);
        const btTransform RigidWorldBT = UEToBullet(RigidWS, UE_CM_PER_M);

        // 4) ShapeOffset = Bone -> Rigid 的局部偏移（Bullet）
        NewRigidBody.ShapeOffset = BoneWorldBT.inverse() * RigidWorldBT;

        NewRigidBody.InverseShapeOffset = NewRigidBody.ShapeOffset.getBasis().determinant() != 0
            ? NewRigidBody.ShapeOffset.inverse() : btTransform::getIdentity();
        NewRigidBody.PhysicsMode = Rigid.PhysicsMode;
        const bool bKinematic = Rigid.PhysicsMode == 0;
        const btScalar Mass = bKinematic ? 0.f : Rigid.Mass;
        btVector3 Inertia(0,0,0);
        if (!bKinematic) NewRigidBody.Shape->calculateLocalInertia(Mass, Inertia);
        // 只有运动学刚体需要 Bullet 从运动状态读回骨骼。动态刚体直接读世界变换，省去插值回调。
        if (bKinematic) NewRigidBody.MotionState = new FMMDMotionState(RigidWS);
        btRigidBody::btRigidBodyConstructionInfo CI(Mass, NewRigidBody.MotionState, NewRigidBody.Shape, Inertia);
        if (!bKinematic) FMMDMotionState(RigidWS).getWorldTransform(CI.m_startWorldTransform);
        CI.m_friction = Rigid.Friction;
        CI.m_restitution = Rigid.Restitution;
        CI.m_linearDamping = FMath::Clamp(Rigid.LinearDamping, 0.f, 1.f);
        CI.m_angularDamping = FMath::Clamp(Rigid.AngularDamping, 0.f, 1.f);
        NewRigidBody.Body = new btRigidBody(CI);
        if (bKinematic)
            NewRigidBody.Body->setCollisionFlags(NewRigidBody.Body->getCollisionFlags() | btCollisionObject::CF_KINEMATIC_OBJECT);
        NewRigidBody.Body->setActivationState(DISABLE_DEACTIVATION);
        DynamicsWorld->addRigidBody(NewRigidBody.Body, 1 << Rigid.CollisionGroup, Rigid.CollisionMask);
        const int32 Index = BulletRigidsRuntime.Add(NewRigidBody);
        if (NewRigidBody.MeshBoneIndex == INDEX_NONE) continue;
        if (Rigid.PhysicsMode != 1) DrivenByBones.Add(Index);
        if (!bKinematic) DrivingBones.Add(Index);
        if (Rigid.PhysicsMode == 2) AlignedBodies.Add(Index);
    }
    if (DrivingBones.IsEmpty()) return;
    if (!AlignedBodies.IsEmpty()) SolvedBones.SetNum(BulletRigidsRuntime.Num());
    // 刚体顺序与骨架层级无关。初始化时查找最近的物理祖先，按父到子校正。
    if (const USkeletalMesh* Mesh = OwnerSkelComp ? OwnerSkelComp->GetSkeletalMeshAsset() : nullptr)
    {
        const auto& Skeleton = Mesh->GetRefSkeleton();
        TArray<int32> Closest;
        Closest.Init(INDEX_NONE, RefCS.Num());
        for (int32 Index : DrivingBones)
        {
            const int32 Bone = BulletRigidsRuntime[Index].MeshBoneIndex;
            if (Closest.IsValidIndex(Bone)) Closest[Bone] = Index;
        }
        for (int32 Bone = 1; Bone < Closest.Num(); ++Bone)
        {
            const int32 Parent = Skeleton.GetParentIndex(Bone);
            if (Closest[Bone] != INDEX_NONE || !Closest.IsValidIndex(Parent) || Closest[Parent] == INDEX_NONE) continue;
            Closest[Bone] = Closest[Parent];
            InheritedBones.Add({Bone, Parent, FTransform::Identity});
        }
        for (int32 Index : AlignedBodies)
        {
            auto& RB = BulletRigidsRuntime[Index];
            if (!Closest.IsValidIndex(RB.MeshBoneIndex)) continue;
            const int32 Parent = Skeleton.GetParentIndex(RB.MeshBoneIndex);
            if (Closest.IsValidIndex(Parent)) RB.DrivenAncestor = Closest[Parent];
        }
        AlignedBodies.Sort([this](int32 A, int32 B)
        {
            return BulletRigidsRuntime[A].MeshBoneIndex < BulletRigidsRuntime[B].MeshBoneIndex;
        });
    }
}

void FMMDPhysicsSimulator::InitializeJoints(const TArray<FMMDPhysicsJointData>& SaveJoint)
{
    if (SaveJoint.Num() <= 0)
    {
        return;
    }
    BulletJoints.Reserve(SaveJoint.Num());
    for (const FMMDPhysicsJointData& Joint : SaveJoint) {

        if (Joint.RigidBodyIndexA < 0 || Joint.RigidBodyIndexA >= BulletRigidsRuntime.Num() ||
            Joint.RigidBodyIndexB < 0 || Joint.RigidBodyIndexB >= BulletRigidsRuntime.Num()) {
            checkf(false, TEXT("InitializeJoints: Invalid rigid body index for joint (RigidA=%d, RigidB=%d), skipping"),
				Joint.RigidBodyIndexA, Joint.RigidBodyIndexB);
            continue;
        }

        auto* BodyA = BulletRigidsRuntime[Joint.RigidBodyIndexA].Body;
        auto* BodyB = BulletRigidsRuntime[Joint.RigidBodyIndexB].Body;
        if (!BodyA || !BodyB) {
			checkf(false, TEXT("InitializeJoints: Null rigid body for joint (RigidA=%d, RigidB=%d), skipping"), BodyA, BodyB);
            continue;
        }
        const FTransform C2W = OwnerSkelComp ? OwnerSkelComp->GetComponentTransform() : FTransform::Identity;
        const FTransform JointUE = ModelTransform(Joint.Position, Joint.Rotation) * C2W;

        const btTransform JointTr = UEToBullet(JointUE, UE_CM_PER_M);

        btTransform FrameA = BodyA->getWorldTransform().inverse() * JointTr;
        btTransform FrameB = BodyB->getWorldTransform().inverse() * JointTr;

        btGeneric6DofSpringConstraint* Constraint = new btGeneric6DofSpringConstraint(*BodyA, *BodyB, FrameA, FrameB, true);
        Constraint->setLinearLowerLimit(btVector3(
            Joint.LimitPositionMin.X * MMD_SCALE,
            Joint.LimitPositionMin.Y * MMD_SCALE,
            Joint.LimitPositionMin.Z * MMD_SCALE
        ));
        Constraint->setLinearUpperLimit(btVector3(
            Joint.LimitPositionMax.X * MMD_SCALE,
            Joint.LimitPositionMax.Y * MMD_SCALE,
            Joint.LimitPositionMax.Z * MMD_SCALE
        ));
        Constraint->setAngularLowerLimit(btVector3(Joint.LimitRotationMin.X, Joint.LimitRotationMin.Y, Joint.LimitRotationMin.Z));
        Constraint->setAngularUpperLimit(btVector3(Joint.LimitRotationMax.X, Joint.LimitRotationMax.Y, Joint.LimitRotationMax.Z));
        for (int i = 0; i < 3; i++) {
            if (Joint.SpringPosition[i] > 0) {
                Constraint->enableSpring(i, true);
                Constraint->setStiffness(i, Joint.SpringPosition[i]);
            }
            if (Joint.SpringRotation[i] > 0) {          
                int rotIndex = i + 3;
                Constraint->enableSpring(rotIndex, true);
                Constraint->setStiffness(rotIndex, Joint.SpringRotation[i]); 
            }
        }
		DynamicsWorld->addConstraint(Constraint, true);
		BulletJoints.Add(Constraint);

    }
}

template<typename ReadBone, typename WriteBone>
void FMMDPhysicsSimulator::TickPose(const FTransform& ComponentToWorld, float DeltaSeconds, ReadBone Read, WriteBone Write)
{
    if (!DynamicsWorld) return;
    const bool bFirst = !bFirstSyncDone;
    // 首帧一次性同步所有绑定骨骼的刚体，后续只更新跟随动画的模式 0 和 2。
    const int32 Count = bFirst ? BulletRigidsRuntime.Num() : DrivenByBones.Num();
    for (int32 I = 0; I < Count; ++I)
    {
        const auto& RB = BulletRigidsRuntime[bFirst ? I : DrivenByBones[I]];
        FTransform BoneCS;
        if (RB.MeshBoneIndex == INDEX_NONE || !Read(RB.MeshBoneIndex, BoneCS)) continue;
        const btTransform BoneWorld = UEToBullet(BoneCS * ComponentToWorld, UE_CM_PER_M);
        btTransform Target = BoneWorld * RB.ShapeOffset;
        if (!bFirst && RB.PhysicsMode == 2)
        {
            // 模式 2 只锁平移，旋转由物理决定。
            Target.setBasis(RB.Body->getWorldTransform().getBasis());
            RB.Body->setLinearVelocity(btVector3(0, 0, 0));
        }
        RB.Body->setWorldTransform(Target);
        if (RB.MotionState) RB.MotionState->setWorldTransform(Target);
        if (bFirst)
        {
            RB.Body->setLinearVelocity(btVector3(0, 0, 0));
            RB.Body->setAngularVelocity(btVector3(0, 0, 0));
            RB.Body->clearForces();
            RB.Body->activate(true);
        }
    }
    bFirstSyncDone = true;
    StepSimulationMMD(DeltaSeconds);
    const FTransform ToComponent = ComponentToWorld.Inverse();
    for (const int32 Index : DrivingBones)
    {
        const auto& RB = BulletRigidsRuntime[Index];
        const btTransform BoneWorld = RB.Body->getWorldTransform() * RB.InverseShapeOffset;
        const FTransform Solved = BulletToUE(BoneWorld, UE_CM_PER_M) * ToComponent;
        if (AlignedBodies.IsEmpty()) Write(RB.MeshBoneIndex, Solved);
        else SolvedBones[Index] = Solved;
    }
    if (AlignedBodies.IsEmpty()) return;
    for (const int32 Index : AlignedBodies)
    {
        const auto& RB = BulletRigidsRuntime[Index];
        FTransform Animated;
        if (!Read(RB.MeshBoneIndex, Animated)) continue;
        // 相对父骨保留动画位移，旋转取求解结果。偏心刚体的中心与骨骼原点可能不同。
        FVector Origin = Animated.GetLocation();
        FTransform Parent;
        if (RB.DrivenAncestor != INDEX_NONE && Read(BulletRigidsRuntime[RB.DrivenAncestor].MeshBoneIndex, Parent))
            Origin = SolvedBones[RB.DrivenAncestor].TransformPosition(Parent.InverseTransformPosition(Origin));
        SolvedBones[Index].SetLocation(Origin);
    }
    for (const int32 Index : DrivingBones) Write(BulletRigidsRuntime[Index].MeshBoneIndex, SolvedBones[Index]);
}

void FMMDPhysicsSimulator::TickMMDPhysics(FComponentSpacePoseContext& InPose, TArray<FBoneTransform>& OutBoneTransforms)
{
    if (!DynamicsWorld) return;
    const auto* Proxy = InPose.AnimInstanceProxy;
    const FBoneContainer& Bones = Proxy->GetRequiredBones();
    OutBoneTransforms.Reserve(DrivingBones.Num());
    TickPose(Proxy->GetComponentTransform(), Proxy->GetDeltaSeconds(),
        [&](int32 Index, FTransform& Bone)
        {
            const auto Compact = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(Index));
            if (!Compact.IsValid()) return false;
            Bone = InPose.Pose.GetComponentSpaceTransform(Compact);
            return true;
        },
        [&](int32 Index, const FTransform& Bone)
        {
            const auto Compact = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(Index));
            if (Compact.IsValid()) OutBoneTransforms.Emplace(Compact, Bone);
        });
}

void FMMDPhysicsSimulator::TickMMDPhysicsOnComponentTransforms(TArray<FTransform>& Pose, const FTransform& ComponentToWorld, float DeltaSeconds)
{
    // 烘焙直接操作组件空间数组，需像 UE 实时姿态一样让未被刚体驱动的后代继承父骨结果。
    for (auto& Entry : InheritedBones)
        if (Pose.IsValidIndex(Entry.Bone)) Entry.Local = Pose[Entry.Bone].GetRelativeTransform(Pose[Entry.Parent]);
    TickPose(ComponentToWorld, DeltaSeconds,
        [&](int32 Index, FTransform& Bone)
        {
            if (!Pose.IsValidIndex(Index)) return false;
            Bone = Pose[Index];
            return true;
        },
        [&](int32 Index, const FTransform& Bone)
        {
            if (Pose.IsValidIndex(Index)) Pose[Index] = Bone;
        });
    for (const auto& Entry : InheritedBones)
        if (Pose.IsValidIndex(Entry.Bone)) Pose[Entry.Bone] = Entry.Local * Pose[Entry.Parent];
}

void FMMDPhysicsSimulator::StepSimulationMMD(float DeltaSeconds)
{
    if (!DynamicsWorld) return;
    if (DeltaSeconds <= 0.f) return;
#if WITH_EDITOR || WITH_DEV_AUTOMATION_TESTS
    ++SimulationCalls;
#endif
    const float ClampedDelta = (MaxDeltaSeconds > 0.f) ? FMath::Min(DeltaSeconds, MaxDeltaSeconds) : DeltaSeconds;
    DynamicsWorld->stepSimulation(ClampedDelta, MaxSubSteps, FixedTimeStep);
}

void FMMDPhysicsSimulator::Shutdown()
{
    if (FloorBody) ConfigureEnvironment(0.f, false);
    if (DynamicsWorld)
    {
        for (btGeneric6DofSpringConstraint* C : BulletJoints)
        {
            if (C)
            {
                DynamicsWorld->removeConstraint(C);
                delete C;
            }
        }
    }
    BulletJoints.Empty();

    if (DynamicsWorld)
    {
        for (BulletMMDRigidRuntime& RB : BulletRigidsRuntime)
        {
            if (RB.Body)
            {
                DynamicsWorld->removeRigidBody(RB.Body);
                delete RB.Body;
                RB.Body = nullptr;
            }
            if (RB.MotionState)
            {
                delete RB.MotionState;
                RB.MotionState = nullptr;
            }
            if (RB.Shape)
            {
                delete RB.Shape;
                RB.Shape = nullptr;
            }
        }
    }
    BulletRigidsRuntime.Empty();
    DrivenByBones.Empty();
    DrivingBones.Empty();
    AlignedBodies.Empty();
    SolvedBones.Empty();
    InheritedBones.Empty();

    if (DynamicsWorld)
    {
        delete DynamicsWorld;
        DynamicsWorld = nullptr;
    }
    if (Solver)
    {
        delete Solver;
        Solver = nullptr;
    }
    if (Broadphase)
    {
        delete Broadphase;
        Broadphase = nullptr;
    }
    if (Dispatcher)
    {
        delete Dispatcher;
        Dispatcher = nullptr;
    }
    if (CollisionConfiguration)
    {
        delete CollisionConfiguration;
        CollisionConfiguration = nullptr;
    }

    bInitialized = false;
    bFirstSyncDone = false;
    OwnerSkelComp = nullptr;
}
