#include "MMDPhysicsSimulator.h"
#include <btBulletDynamicsCommon.h>
#include "Animation/AnimInstanceProxy.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDModelDataAsset.h"
#include "Physics/MMDPhysicsProfile.h"
#include <limits>


// 弹簧刚度和惯量使用 PMX 单位，只有 UE 输入输出与面板重力需要换算。
static constexpr double UnitScale = 8.;
static constexpr double UnitsPerMeter = 100. / UnitScale;
static FORCEINLINE FTransform BulletToUE(const btTransform& Bt)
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
static FORCEINLINE btTransform UEToBullet(const FTransform& UE)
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
    return FTransform(Orientation.GetNormalized(), FVector(Position.X, -Position.Z, Position.Y) * UnitScale);
}
static btCollisionShape* CreateCollisionShape(const FMMDPhysicsRigidBodyData& Rigid)
{
    switch (Rigid.ShapeType)
    {
    case 0: // Sphere
    {
        const float Radius = Rigid.ShapeSize.X;
        return new btSphereShape(Radius);
    }

    case 1: // Box
    {
        // PMX 盒体保存三轴半长，btBoxShape 也接收半长。
        return new btBoxShape(btVector3(Rigid.ShapeSize.X,
            Rigid.ShapeSize.Y, Rigid.ShapeSize.Z));
    }

    case 2: // Capsule
    {
        const float Radius = Rigid.ShapeSize.X;
        const float Height = Rigid.ShapeSize.Y;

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

bool FMMDPhysicsSimulator::InitializeFromPMX(const TArray<FMMDPhysicsRigidBodyData>& SaveRigid, const TArray<FMMDPhysicsJointData>& SaveJoint,
    USkeletalMeshComponent* InSkelComp, EMMDPhysicsStart Start)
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
    bInitializeMotion = Start == EMMDPhysicsStart::Motion;
    // 无刚体是合法模型，不需要创建 Bullet 世界。
    if (SaveRigid.IsEmpty())
    {
        bInitialized = true;
        return true;
    }
    InitializeBulletWorld(SaveRigid.Num());
    InitializeRigidBody(SaveRigid);
    InitializeJoints(SaveJoint, SaveRigid);
    bInitialized=true;
    bFirstSyncDone=false;
    return true;
}

void FMMDPhysicsSimulator::ConfigureSimulation(float InFixedTimeStep, int32 InMaxSubSteps)
{
    const float PreviousStep = FixedTimeStep;
    FixedTimeStep = FMath::Max(1.e-4f, InFixedTimeStep);
    if (FixedTimeStep != PreviousStep && DynamicsWorld) ApplyDampedGravity();
    MaxSubSteps = FMath::Clamp(InMaxSubSteps, 1, 16);
    MaxDeltaSeconds = FMath::Max(1.f / 15.f, FixedTimeStep * MaxSubSteps);
}

void FMMDPhysicsSimulator::ApplyDampedGravity()
{
    // 原版先加重力再阻尼。当前 Bullet 先阻尼旧速度，重力增量需乘相同的单步衰减。
    const btVector3 Gravity = DynamicsWorld->getGravity();
    for (auto& RB : BulletRigidsRuntime)
        if (!RB.Body->isStaticOrKinematicObject())
            RB.Body->setGravity(Gravity * btPow(1. - RB.Body->getLinearDamping(), FixedTimeStep));
}

void FMMDPhysicsSimulator::ConfigureEnvironment(float Gravity, bool bFloor)
{
    if (!DynamicsWorld) return;
    DynamicsWorld->setGravity(btVector3(0., -Gravity * UnitsPerMeter, 0.));
    ApplyDampedGravity();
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

    USkeletalMesh* SourceMesh = OwnerSkelComp ? OwnerSkelComp->GetSkeletalMeshAsset() : nullptr;
    const auto* UserData = SourceMesh ? SourceMesh->GetAssetUserData<UMMDSkeletalMeshUserData>() : nullptr;
    const auto* Model = UserData ? UserData->ModelDataAsset.Get() : nullptr;
    BulletRigidsRuntime.Reserve(SaveRigid.Num());
    for (const FMMDPhysicsRigidBodyData& Rigid : SaveRigid)
    {
        BulletMMDRigidRuntime NewRigidBody;
        NewRigidBody.Shape = CreateCollisionShape(Rigid);
        if (Model && !Model->Bones.IsEmpty())
        {
            // 导入时可能重排骨骼。优先按保存的映射绑定，避免驱动另一根骨骼。
            if (Model->Bones.IsValidIndex(Rigid.RelatedBoneIndex))
            {
                const auto& Bone = Model->Bones[Rigid.RelatedBoneIndex];
                const auto& Skeleton = SourceMesh->GetRefSkeleton();
                NewRigidBody.MeshBoneIndex = RefCS.IsValidIndex(Bone.UEBoneIndex)
                    && Skeleton.GetBoneName(Bone.UEBoneIndex) == Bone.UEBoneName
                    ? Bone.UEBoneIndex : Skeleton.FindBoneIndex(Bone.UEBoneName);
            }
        }
        else if (Rigid.RelatedBoneIndex >= 0 && Rigid.RelatedBoneIndex < MAX_int32)
        {
            // 旧模型只在 PMX 骨架前增加了一根导入根骨。
            NewRigidBody.MeshBoneIndex = Rigid.RelatedBoneIndex + 1;
        }
        // 1) 刚体世界 Transform（UE，cm）——PMX 刚体位置是模型空间（不是骨骼局部）
        const FTransform RigidCS = ModelTransform(Rigid.ShapePosition, Rigid.ShapeRotation);
        const FTransform RigidWS = RigidCS * C2W;

        // 2) 骨骼世界 Transform（UE，cm）
        FTransform BoneWS = C2W; // 默认 Root
        if (NewRigidBody.MeshBoneIndex != INDEX_NONE)
        {
            const int32 SkelBoneIndex = NewRigidBody.MeshBoneIndex;
            if (RefCS.IsValidIndex(SkelBoneIndex))
            {
                BoneWS = RefCS[SkelBoneIndex] * C2W;
            }
            else if (OwnerSkelComp && OwnerSkelComp->GetNumBones() > SkelBoneIndex)
            {
                BoneWS = OwnerSkelComp->GetBoneTransform(SkelBoneIndex);
            }
        }

        // 3) UE -> Bullet
        const btTransform BoneWorldBT = UEToBullet(BoneWS);
        const btTransform RigidWorldBT = UEToBullet(RigidWS);

        // 4) ShapeOffset = Bone -> Rigid 的局部偏移（Bullet）
        NewRigidBody.ShapeOffset = BoneWorldBT.inverse() * RigidWorldBT;

        NewRigidBody.InverseShapeOffset = NewRigidBody.ShapeOffset.getBasis().determinant() != 0
            ? NewRigidBody.ShapeOffset.inverse() : btTransform::getIdentity();
        NewRigidBody.PhysicsMode = Rigid.PhysicsMode;
        const bool bKinematic = Rigid.PhysicsMode == 0;
        const btScalar Mass = bKinematic ? 0.f : Rigid.Mass;
        btVector3 Inertia(0,0,0);
        if (!bKinematic && Rigid.ShapeType == 2)
        {
            // Bullet 2.82 的胶囊惯量按含边距的包围盒计算。只改变惯量，不扩大碰撞几何。
            const auto* Capsule = static_cast<const btCapsuleShape*>(NewRigidBody.Shape);
            const btScalar Width = 2. * (Capsule->getRadius() + CONVEX_DISTANCE_MARGIN);
            const btScalar Height = Width + 2. * Capsule->getHalfHeight();
            const btScalar Transverse = Width * Width + Height * Height;
            Inertia = btVector3(Transverse, 2. * Width * Width, Transverse) * (Mass * .08333333);
        }
        else if (!bKinematic) NewRigidBody.Shape->calculateLocalInertia(Mass, Inertia);
        // 只有运动学刚体需要 Bullet 从运动状态读回骨骼。动态刚体直接读世界变换，省去插值回调。
        if (bKinematic) NewRigidBody.MotionState = new btDefaultMotionState(RigidWorldBT);
        btRigidBody::btRigidBodyConstructionInfo CI(Mass, NewRigidBody.MotionState, NewRigidBody.Shape, Inertia);
        if (!bKinematic) CI.m_startWorldTransform = RigidWorldBT;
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
        if (bKinematic) DrivenByBones.Add(Index);
        if (!bKinematic) DrivingBones.Add(Index);
        if (Rigid.PhysicsMode == 2) AlignedBodies.Add(Index);
    }
    ApplyDampedGravity();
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

namespace
{
    // PMX 的刚体和关节是模型空间单精度数据。先按原精度算逆变换的平移，再叠加关节位置。
    // 合并成 Rᵀ(J-P) 会改变本来正好落在零限位上的轴。
    FVector3f InitialPivot(const FMMDPhysicsRigidBodyData& Body, const FVector3f& Joint)
    {
        // 直接在 PMX 坐标系展开 Ry * Rx * Rz，避免半角四元数归一化改变末位。
        const FVector3f R(Body.ShapeRotation);
        const float Sx = FMath::Sin(R.X), Cx = FMath::Cos(R.X);
        const float Sy = FMath::Sin(R.Y), Cy = FMath::Cos(R.Y);
        const float Sz = FMath::Sin(R.Z), Cz = FMath::Cos(R.Z);
        const FVector3f Rows[] = {
            {Cy*Cz + Sx*Sy*Sz, -Cy*Sz + Sx*Sy*Cz, Cx*Sy},
            {Cx*Sz, Cx*Cz, -Sx},
            {-Sy*Cz + Sx*Cy*Sz, Sy*Sz + Sx*Cy*Cz, Cx*Cy}
        };
        const FVector3f P(Body.ShapePosition);
        FVector3f Local;
        for (int32 Axis = 0; Axis < 3; ++Axis)
        {
            const FVector3f Column(Rows[0][Axis], Rows[1][Axis], Rows[2][Axis]);
            Local[Axis] = FVector3f::DotProduct(Column, Joint) - FVector3f::DotProduct(Column, P);
        }
        return P + FVector3f(FVector3f::DotProduct(Rows[0], Local), FVector3f::DotProduct(Rows[1], Local),
            FVector3f::DotProduct(Rows[2], Local));
    }

    class FMMDMotionJoint final : public btGeneric6DofSpringConstraint
    {
    public:
        FMMDMotionJoint(btRigidBody& A, btRigidBody& B, const btTransform& FrameA, const btTransform& FrameB,
            const FVector3f& Offset, const FVector& Position)
            : btGeneric6DofSpringConstraint(A, B, FrameA, FrameB, true), InitialOffset(Offset),
              ModelExtent(FMath::Max(1., Position.GetAbsMax())) {}

        void getInfo1(btConstraintInfo1* Info) override
        {
            btGeneric6DofSpringConstraint::getInfo1(Info);
            if (!bFirst) return;
            bFirst = false;
            // 只消除同一运动经过双精度变换链后引入的舍入残差。真实分离和非零限位保持 Bullet 原判定。
            const btVector3 Origin = m_calculatedTransformA.getOrigin().absolute();
            const double Extent = FMath::Max(ModelExtent, Origin[Origin.maxAxis()]);
            const double Roundoff = 64. * std::numeric_limits<double>::epsilon() * Extent;
            if (m_calculatedLinearDiff.length2() > Roundoff * Roundoff) return;
            for (int32 Axis = 0; Axis < 3; ++Axis)
            {
                if (m_linearLimits.m_lowerLimit[Axis] != 0. || m_linearLimits.m_upperLimit[Axis] != 0.) continue;
                const bool bWasActive = m_linearLimits.needApplyForce(Axis);
                // 弹簧读位移，限位读越界状态。两者必须使用同一个初始值，马达行始终保留。
                m_calculatedLinearDiff[Axis] = m_linearLimits.m_currentLinearDiff[Axis] = InitialOffset[Axis];
                m_linearLimits.testLimitValue(Axis, InitialOffset[Axis]);
                const int32 Change = int32(m_linearLimits.needApplyForce(Axis)) - int32(bWasActive);
                Info->m_numConstraintRows += Change;
                Info->nub -= Change;
            }
        }
    private:
        FVector3f InitialOffset;
        double ModelExtent;
        bool bFirst = true;
    };
}

void FMMDPhysicsSimulator::InitializeJoints(const TArray<FMMDPhysicsJointData>& SaveJoint, TConstArrayView<FMMDPhysicsRigidBodyData> Bodies)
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

        const btTransform JointTr = UEToBullet(JointUE);

        btTransform FrameA = BodyA->getWorldTransform().inverse() * JointTr;
        btTransform FrameB = BodyB->getWorldTransform().inverse() * JointTr;

        btGeneric6DofSpringConstraint* Constraint;
        // 只重建跟骨刚体与动态刚体之间的起始锚点，动态链的内部约束按求解器姿态计算。
        const bool bBoneAnchor = (BodyA->isKinematicObject() && !BodyB->isStaticOrKinematicObject())
            || (BodyB->isKinematicObject() && !BodyA->isStaticOrKinematicObject());
        if (bInitializeMotion && bBoneAnchor && Joint.JointType == 0 && Bodies.Num() == BulletRigidsRuntime.Num()
            && C2W.GetScale3D().Equals(FVector::OneVector))
        {
            const FVector3f Point(Joint.Position);
            const FVector3f Delta = InitialPivot(Bodies[Joint.RigidBodyIndexB], Point) - InitialPivot(Bodies[Joint.RigidBodyIndexA], Point);
            const FQuat4f Basis = FQuat4f(ModelTransform(FVector::ZeroVector, Joint.Rotation).GetRotation());
            const FVector3f Local = Basis.UnrotateVector(FVector3f(Delta.X, -Delta.Z, Delta.Y));
            Constraint = new FMMDMotionJoint(*BodyA, *BodyB, FrameA, FrameB, FVector3f(Local.X, Local.Z, -Local.Y), Joint.Position);
        }
        else Constraint = new btGeneric6DofSpringConstraint(*BodyA, *BodyB, FrameA, FrameB, true);
        // 9.32 限位与摆锤实测。使用旧版关节力臂，仅调整关节回正，保留接触参数。
        Constraint->setUseFrameOffset(false);
        for (int Axis = 0; Axis < 6; ++Axis) Constraint->setParam(BT_CONSTRAINT_STOP_ERP, .5, Axis);
        Constraint->setLinearLowerLimit(btVector3(
            Joint.LimitPositionMin.X,
            Joint.LimitPositionMin.Y,
            Joint.LimitPositionMin.Z
        ));
        Constraint->setLinearUpperLimit(btVector3(
            Joint.LimitPositionMax.X,
            Joint.LimitPositionMax.Y,
            Joint.LimitPositionMax.Z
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
    // 模式 2 仅校正输出骨骼。持续重置刚体中心会拉扯相连的动态刚体。
    const int32 Count = bFirst ? BulletRigidsRuntime.Num() : DrivenByBones.Num();
    for (int32 I = 0; I < Count; ++I)
    {
        const auto& RB = BulletRigidsRuntime[bFirst ? I : DrivenByBones[I]];
        FTransform BoneCS;
        if (RB.MeshBoneIndex == INDEX_NONE || !Read(RB.MeshBoneIndex, BoneCS)) continue;
        const btTransform BoneWorld = UEToBullet(BoneCS * ComponentToWorld);
        const btTransform Target = BoneWorld * RB.ShapeOffset;
        RB.Body->setWorldTransform(Target);
        if (RB.MotionState) RB.MotionState->setWorldTransform(Target);
        if (bFirst)
        {
            RB.Body->setInterpolationWorldTransform(Target);
            if (!RB.Body->isStaticOrKinematicObject()) RB.Body->updateInertiaTensor();
            RB.Body->setLinearVelocity(btVector3(0, 0, 0));
            RB.Body->setAngularVelocity(btVector3(0, 0, 0));
            RB.Body->clearForces();
            RB.Body->activate(true);
        }
    }
    bFirstSyncDone = true;
    // 9.32 追踪模式加载动作时，第 0 帧已求解一个固定步。只放模型时从静止开始。
    if (bFirst && bInitializeMotion) StepSimulationMMD(FixedTimeStep);
    StepSimulationMMD(DeltaSeconds);
    const FTransform ToComponent = ComponentToWorld.Inverse();
    for (const int32 Index : DrivingBones)
    {
        const auto& RB = BulletRigidsRuntime[Index];
        const btTransform BoneWorld = RB.Body->getWorldTransform() * RB.InverseShapeOffset;
        const FTransform Solved = BulletToUE(BoneWorld) * ToComponent;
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

void FMMDPhysicsSimulator::TickMMDPhysics(FComponentSpacePoseContext& InPose, TArray<FBoneTransform>& OutBoneTransforms, float DeltaSeconds)
{
    if (!DynamicsWorld) return;
    const auto* Proxy = InPose.AnimInstanceProxy;
    const FBoneContainer& Bones = Proxy->GetRequiredBones();
    OutBoneTransforms.Reserve(DrivingBones.Num());
    TickPose(Proxy->GetComponentTransform(), DeltaSeconds,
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
    // 合并子步时 Bullet 会把跟随骨速度均摊到整帧。原版追踪在首步跟随新姿势，后续步保持。
    AccumulatedTime += ClampedDelta;
    const int32 PendingSteps = FMath::FloorToInt(AccumulatedTime / FixedTimeStep);
    AccumulatedTime -= PendingSteps * static_cast<double>(FixedTimeStep);
    const int32 Steps = FMath::Min(PendingSteps, MaxSubSteps);
    for (int32 Step = 0; Step < Steps; ++Step)
        DynamicsWorld->stepSimulation(FixedTimeStep, 1, FixedTimeStep);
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
    AccumulatedTime = 0.;
    bFirstSyncDone = false;
    OwnerSkelComp = nullptr;
}
