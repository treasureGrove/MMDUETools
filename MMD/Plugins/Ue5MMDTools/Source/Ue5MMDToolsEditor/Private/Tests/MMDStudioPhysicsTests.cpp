#include "Physics/MMDPhysicsProfile.h"
#include "Studio/MMDStudioPhysicsInternal.h"
#include "Physics/MMDPhysicsSimulator.h"
#include "Components/SkeletalMeshComponent.h"
#include "Animation/MMDPhysicsPlaybackAnimInstance.h"
#include "Animation/AnimSequence.h"
#include "Editor.h"
#include "Engine/SkeletalMesh.h"
#include "Misc/Crc.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioPhysicsProfileTest, "Ue5MMDTools.Studio.Physics.Profile",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioPhysicsProfileTest::RunTest(const FString& Parameters)
{
	auto* Profile = NewObject<UMMDPhysicsProfile>();
	TestTrue(TEXT("首次调整重力等设置时保持界面默认的仅播放模式"), Profile->Mode == EMMDPhysicsMode::Playback);
	Profile->Mode = EMMDPhysicsMode::Always;
	TestTrue(TEXT("始终模式在编辑时启用"), Profile->ShouldSimulate(false));
	Profile->Mode = EMMDPhysicsMode::Playback;
	TestFalse(TEXT("仅播放模式在编辑时关闭"), Profile->ShouldSimulate(false));
	TestTrue(TEXT("仅播放模式在播放时启用"), Profile->ShouldSimulate(true));
	Profile->Mode = EMMDPhysicsMode::Off;
	TestFalse(TEXT("关闭时不演算"), Profile->ShouldSimulate(true));
	FMMDPhysicsRigidBodyData Body;
	Body.Name = TEXT("发梢");
	Body.Mass = 1.f;
	FMMDPhysicsJointData Joint;
	Joint.Name = TEXT("发梢关节");
	Profile->RigidOverrides.Add(0, Body).Mass = 2.f;
	Profile->JointOverrides.Add(0, Joint).SpringRotation.X = 5.;
	TArray<FMMDPhysicsRigidBodyData> Bodies{Body};
	TArray<FMMDPhysicsJointData> Joints{Joint};
	Profile->Apply(Bodies, Joints);
	TestEqual(TEXT("覆盖刚体质量"), Bodies[0].Mass, 2.f);
	TestEqual(TEXT("覆盖关节弹簧"), Joints[0].SpringRotation.X, 5.);
	TestEqual(TEXT("原始质量未改写"), Body.Mass, 1.f);
	Bodies[0].Mass = 3.f;
	Bodies[0].Name = TEXT("发根");
	Profile->Apply(Bodies, Joints);
	TestEqual(TEXT("同下标异名数据不复用"), Bodies[0].Mass, 3.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioPhysicsCacheTest, "Ue5MMDTools.Studio.Physics.Cache",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioPhysicsCacheTest::RunTest(const FString& Parameters)
{
	USkeletalMeshComponent* Component = NewObject<USkeletalMeshComponent>();
	UMMDModelDataAsset* Data = NewObject<UMMDModelDataAsset>();
	Data->Rigids.AddDefaulted_GetRef().Name = TEXT("发梢");
	Data->Joints.AddDefaulted_GetRef().Name = TEXT("发根");
	MMDStudioPhysics::FTarget Target{Component, Data, nullptr};
	MMDStudioPhysics::FBakeSettings Settings;
	Settings.Capture(Target, 30, 10);
	TestTrue(TEXT("原始参数有效"), Settings.Matches(Target, 30, 10));
	TestFalse(TEXT("帧率变化"), Settings.Matches(Target, 60, 10));
	TestFalse(TEXT("预热变化"), Settings.Matches(Target, 30, 20));
	Target.Mesh = NewObject<USkeletalMeshComponent>();
	TestFalse(TEXT("切换角色"), Settings.Matches(Target, 30, 10));
	Target.Mesh = Component;
	Target.Profile = NewObject<UMMDPhysicsProfile>();
	Target.Profile->Mode = EMMDPhysicsMode::Off;
	Target.Profile->bShowBodies = true;
	TestTrue(TEXT("实时开关和显示开关不影响烘焙"), Settings.Matches(Target, 30, 10));
	Target.Profile->bFloor = true;
	TestFalse(TEXT("开启地面"), Settings.Matches(Target, 30, 10));
	Target.Profile->bFloor = false;
	Target.Profile->RigidOverrides.Add(0, Data->Rigids[0]).Mass = 3.f;
	TestFalse(TEXT("修改刚体质量"), Settings.Matches(Target, 30, 10));
	Target.Profile->RigidOverrides.Reset();
	Data->Joints[0].SpringRotation.Z = 2.;
	TestFalse(TEXT("修改源关节"), Settings.Matches(Target, 30, 10));
	Data->Joints[0].SpringRotation.Z = 0.;
	TestTrue(TEXT("恢复参数可复用"), Settings.Matches(Target, 30, 10));
	Component->SetWorldLocation(FVector(1,2,3));
	TestFalse(TEXT("移动角色"), Settings.Matches(Target, 30, 10));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioPhysicsFloorTest, "Ue5MMDTools.Studio.Physics.Floor",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioPhysicsFloorTest::RunTest(const FString& Parameters)
{
	auto* Mesh = NewObject<USkeletalMeshComponent>();
	FMMDPhysicsRigidBodyData Body;
	Body.ShapeSize.X = 1.;
	Body.Mass = 1.f;
	Body.RelatedBoneIndex = 0;
	Body.PhysicsMode = 1;
	FMMDPhysicsSimulator Sim;
	if (!TestTrue(TEXT("初始化球体"), Sim.InitializeFromPMX({Body}, {}, Mesh))) return false;
	TArray<FTransform> Pose{FTransform::Identity, FTransform(FVector(0,0,100))};
	auto Advance = [&]()
	{
		for (int32 Frame = 0; Frame < 120; ++Frame)
			Sim.TickMMDPhysicsOnComponentTransforms(Pose, FTransform::Identity, 1.f / 60.f);
		return Pose[1].GetLocation().Z;
	};
	Sim.ConfigureEnvironment(0.f, true);
	TestTrue(TEXT("零重力保持高度"), FMath::IsNearlyEqual(Advance(), 100., 0.01));
	Sim.ConfigureEnvironment(9.8f, true);
	TestTrue(TEXT("半径 8cm 的球落在地面"), FMath::IsNearlyEqual(Advance(), 8., 0.1));
	Sim.ConfigureEnvironment(9.8f, false);
	TestTrue(TEXT("关闭地面后继续下落"), Advance() < 0.);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioPhysicsAxesTest, "Ue5MMDTools.Studio.Physics.PMXAxes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioPhysicsAxesTest::RunTest(const FString&)
{
	// 用独立的轴向样例检查刚体和关节共用的模型空间变换。PMX 的 X、Y、Z 对应 UE 的 X、Z、-Y。
	const FVector X(1,0,0), Y(0,0,1), Z(0,-1,0);
	const auto Transform = [](const FVector& Angles)
	{
		return FMMDPhysicsSimulator::ModelTransform(FVector(1,2,3), Angles * UE_HALF_PI);
	};
	TestTrue(TEXT("位置按每单位 8 cm 换轴"), Transform(FVector::ZeroVector).GetLocation().Equals(FVector(8,-24,16), 1.e-5));
	TestTrue(TEXT("绕 PMX X 正转 90 度将 Y 转向 Z"), Transform({1,0,0}).TransformVector(Y).Equals(Z, 1.e-5));
	TestTrue(TEXT("绕 PMX Y 正转 90 度将 Z 转向 X"), Transform({0,1,0}).TransformVector(Z).Equals(X, 1.e-5));
	TestTrue(TEXT("绕 PMX Z 正转 90 度将 X 转向 Y"), Transform({0,0,1}).TransformVector(X).Equals(Y, 1.e-5));
	TestTrue(TEXT("先绕 Z 再绕 X 和 Y"), Transform({1,1,1}).TransformVector(X).Equals(X, 1.e-5));
	// MMD 9.32 随包 PMD 的斜向胶囊，比较局部 -Y 和骨骼首尾方向，不依赖引擎欧拉转换。
	const FTransform Capsule = FMMDPhysicsSimulator::ModelTransform(FVector::ZeroVector, FVector(0.6571392, -0.3224339, -0.5004801));
	const FVector BoneDirection = FVector(-0.3423074484, 0.7923342213, -0.8334503174).GetSafeNormal();
	TestTrue(TEXT("随包胶囊与骨段同向"), Capsule.TransformVector(-Y).Equals(BoneDirection, 1.e-5));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioPhysicsContactsTest, "Ue5MMDTools.Studio.Physics.PMXContacts",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioPhysicsContactsTest::RunTest(const FString&)
{
	// 模式 0 支撑体固定在原点。模式 1 小球落稳后的球心高度等于支撑面高度加半径。
	auto* Component = NewObject<USkeletalMeshComponent>();
	FMMDPhysicsRigidBodyData Support;
	Support.ShapeType = 1;
	Support.ShapeSize = FVector(4,2,3);
	Support.RelatedBoneIndex = 0;
	Support.CollisionGroup = 15;
	Support.CollisionMask = 1 << 3;
	FMMDPhysicsRigidBodyData Ball;
	Ball.ShapeSize.X = 1.;
	Ball.Mass = 1.f;
	Ball.RelatedBoneIndex = 1;
	Ball.PhysicsMode = 1;
	Ball.CollisionGroup = 3;
	Ball.CollisionMask = 1 << 15;
	auto Drop = [&]()
	{
		FMMDPhysicsSimulator Simulator;
		if (!TestTrue(TEXT("初始化支撑体和小球"), Simulator.InitializeFromPMX({Support, Ball}, {}, Component))) return 0.;
		Simulator.ConfigureEnvironment(9.8f, false);
		TArray<FTransform> Pose{FTransform::Identity, FTransform::Identity, FTransform(FVector(0,0,100))};
		for (int32 I = 0; I < 120; ++I)
			Simulator.TickMMDPhysicsOnComponentTransforms(Pose, FTransform::Identity, 1.f / 60.f);
		TestTrue(TEXT("跟随骨骼的支撑体不写回"), Pose[1].Equals(FTransform::Identity));
		return Pose[2].GetLocation().Z;
	};
	TestEqual(TEXT("盒体半高 2 加球半径 1"), Drop(), 24., 0.1);
	Support.ShapeRotation.X = UE_HALF_PI;
	TestEqual(TEXT("绕 X 转 90 度后取盒体 Z 半长"), Drop(), 32., 0.1);
	Support.ShapeRotation = FVector(0,0,UE_HALF_PI);
	TestEqual(TEXT("绕 Z 转 90 度后取盒体 X 半长"), Drop(), 40., 0.1);
	Ball.CollisionMask = 0;
	TestTrue(TEXT("小球排除支撑体时穿过"), Drop() < 0.);
	Ball.CollisionMask = 1 << 15;
	Support.CollisionMask = 0;
	TestTrue(TEXT("支撑体排除小球时也穿过"), Drop() < 0.);
	Support.CollisionMask = 1 << 3;
	Support.ShapeType = 2;
	Support.ShapeRotation = FVector::ZeroVector;
	Support.ShapeSize = FVector(1,4,0);
	TestEqual(TEXT("胶囊柱高 4 两端半径 1"), Drop(), 32., 0.1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioPhysicsJointAxisTest, "Ue5MMDTools.Studio.Physics.PMXJointAxis",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioPhysicsJointAxisTest::RunTest(const FString&)
{
	auto* Component = NewObject<USkeletalMeshComponent>();
	FMMDPhysicsRigidBodyData Anchor;
	Anchor.CollisionMask = 0;
	Anchor.ShapeSize.X = 1.;
	Anchor.RelatedBoneIndex = 0;
	FMMDPhysicsRigidBodyData Slider = Anchor;
	Slider.Mass = 1.f;
	Slider.PhysicsMode = 1;
	Slider.RelatedBoneIndex = 1;
	FMMDPhysicsJointData Joint;
	Joint.RigidBodyIndexA = 0;
	Joint.RigidBodyIndexB = 1;
	Joint.LimitPositionMin.X = -10.;
	Joint.LimitPositionMax.X = 10.;
	// 只允许关节局部 X 平移。旋转前锁住重力方向，绕 Z 转 90 度后沿重力方向滑动。
	auto Drop = [&](double RotationZ)
	{
		Joint.Rotation.Z = RotationZ;
		FMMDPhysicsSimulator Simulator;
		if (!TestTrue(TEXT("初始化滑动关节"), Simulator.InitializeFromPMX({Anchor, Slider}, {Joint}, Component))) return 0.;
		Simulator.ConfigureEnvironment(9.8f, false);
		TArray<FTransform> Pose{FTransform::Identity, FTransform::Identity, FTransform::Identity};
		// 留出约束误差收敛时间，再检查自由轴行程和锁定轴残差。
		for (int32 I = 0; I < 60; ++I)
			Simulator.TickMMDPhysicsOnComponentTransforms(Pose, FTransform::Identity, 1.f / 60.f);
		return Pose[2].GetLocation().Z;
	};
	TestEqual(TEXT("未旋转的关节限制竖直位移"), Drop(0.), 0., 0.01);
	TestEqual(TEXT("绕 Z 旋转的关节在竖直方向移动至下限"), Drop(UE_HALF_PI), -80., 0.1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioPhysicsAdvanceTest, "Ue5MMDTools.Studio.Physics.PMXAdvance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioPhysicsAdvanceTest::RunTest(const FString&)
{
	auto* Component = NewObject<USkeletalMeshComponent>();
	FMMDPhysicsRigidBodyData Body;
	Body.ShapeSize.X = 1.;
	Body.Mass = 1.f;
	Body.RelatedBoneIndex = 0;
	Body.PhysicsMode = 1;
	auto Positions = [&](float Damping, float Step, int32 StepsPerFrame, int32 PausedTicks)
	{
		Body.LinearDamping = Damping;
		FMMDPhysicsSimulator Simulator;
		if (!TestTrue(TEXT("初始化自由落体"), Simulator.InitializeFromPMX({Body}, {}, Component))) return FVector::ZeroVector;
		TArray<FTransform> Pose{FTransform::Identity, FTransform(FVector(0,0,100))};
		auto Tick = [&](float Delta){ Simulator.TickMMDPhysicsOnComponentTransforms(Pose, FTransform::Identity, Delta); };
		for (int32 I = 0; I < StepsPerFrame; ++I) Tick(Step);
		const double First = Pose[1].GetLocation().Z;
		for (int32 I = 0; I < PausedTicks; ++I) Tick(0.f);
		const double Held = Pose[1].GetLocation().Z;
		for (int32 I = 0; I < StepsPerFrame; ++I) Tick(Step);
		return FVector(First, Held, Pose[1].GetLocation().Z);
	};
	const FVector Frames = Positions(0.f, 1.f / 30.f, 1, 120);
	TestTrue(TEXT("前进一帧后静止求值保持姿态"), Frames.X < 100. && Frames.X == Frames.Y);
	TestTrue(TEXT("匀重力无动画输入时相同时间的位置与继续播放一致"), Frames.Equals(Positions(0.f, 1.f / 60.f, 2, 0), 1.e-4));
	const FVector Damped = Positions(1.f, 1.f / 60.f, 1, 0);
	TestEqual(TEXT("线性阻尼为 1 时下一步不继承前一步速度"), 100. - Damped.X, Damped.Y - Damped.Z, 1.e-4);
	// 小球擦过有摩擦的固定球，分离后不再受外力矩。对照组应继续自转。
	FMMDPhysicsRigidBodyData Fixed;
	Fixed.ShapeSize.X = 1.;
	Fixed.Friction = 1.f;
	Fixed.RelatedBoneIndex = 1;
	Body.Friction = 1.f;
	Body.LinearDamping = 0.f;
	auto SpinsAfterContact = [&](float AngularDamping)
	{
		Body.AngularDamping = AngularDamping;
		FMMDPhysicsSimulator Simulator;
		if (!TestTrue(TEXT("初始化擦碰样例"), Simulator.InitializeFromPMX({Body, Fixed}, {}, Component))) return false;
		Simulator.ConfigureEnvironment(9.8f, false);
		TArray<FTransform> Pose{FTransform::Identity, FTransform(FVector(12,0,40)), FTransform::Identity};
		for (int32 I = 0; I < 45; ++I)
			Simulator.TickMMDPhysicsOnComponentTransforms(Pose, FTransform::Identity, 1.f / 60.f);
		TestTrue(TEXT("小球已离开支撑体"), Pose[1].GetLocation().Z < -16.);
		const FQuat Before = Pose[1].GetRotation();
		TestFalse(TEXT("摩擦产生旋转"), Before.Equals(FQuat::Identity, 1.e-4));
		Simulator.TickMMDPhysicsOnComponentTransforms(Pose, FTransform::Identity, 1.f / 60.f);
		return !Before.Equals(Pose[1].GetRotation(), 1.e-4);
	};
	TestTrue(TEXT("角阻尼 0.99 时仍有残余转速"), SpinsAfterContact(0.99f));
	TestFalse(TEXT("角阻尼 1 时消除残余转速"), SpinsAfterContact(1.f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioPhysicsWorkTest, "Ue5MMDTools.Studio.Physics.Work",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioPhysicsWorkTest::RunTest(const FString&)
{
	FString MeshPath, AnimPath;
	if (!FParse::Value(FCommandLine::Get(), TEXT("MMDStudioPhysicsPerf="), MeshPath)) return true;
	if (!FParse::Value(FCommandLine::Get(), TEXT("MMDStudioPhysicsAnim="), AnimPath)) return false;
	auto* Mesh = LoadObject<USkeletalMesh>(nullptr, *MeshPath);
	auto* Animation = LoadObject<UAnimSequence>(nullptr, *AnimPath);
	const auto* Meta = Mesh ? Mesh->GetAssetUserData<UMMDSkeletalMeshUserData>() : nullptr;
	if (!TestTrue(TEXT("物理测速需要同骨架动作与刚体"), Meta && Meta->ModelDataAsset && !Meta->ModelDataAsset->Rigids.IsEmpty()
		&& Animation && Animation->GetSkeleton() == Mesh->GetSkeleton())) return false;
	TStrongObjectPtr<USkeletalMeshComponent> Component(NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient));
	Component->SetDisablePostProcessBlueprint(true);
	Component->SetSkeletalMesh(Mesh);
	Component->RegisterComponentWithWorld(GEditor->GetEditorWorldContext().World());
	Component->SetComponentTickEnabled(false);
	const auto* Data = Meta->ModelDataAsset.Get();
	const FTransform World(FRotator(0., 18., 0.), FVector(2., -4., 12.));
	Component->SetWorldTransform(World);
	const auto& Ref = Mesh->GetRefSkeleton();
	TArray<FTransform> Rest = Ref.GetRefBonePose();
	for (int32 I = 1; I < Rest.Num(); ++I) Rest[I] *= Rest[Ref.GetParentIndex(I)];
	AddInfo(FString::Printf(TEXT("[MMDPerf] physics bones=%d bodies=%d joints=%d"), Rest.Num(), Data->Rigids.Num(), Data->Joints.Num()));
	// 哈希各帧全部骨骼的位移和旋转，避免仅对照最后一帧。校验与复制不计入求解耗时。
	uint32 Digest = 0;
	bool bFinitePoses = true;
	auto HashPose = [&](const TArray<FTransform>& Pose)
	{
		for (const FTransform& Bone : Pose)
		{
			bFinitePoses &= !Bone.ContainsNaN();
			const FVector T = Bone.GetTranslation();
			const FQuat Q = Bone.GetRotation();
			Digest = FCrc::MemCrc32(&T, sizeof(T), Digest);
			Digest = FCrc::MemCrc32(&Q, sizeof(Q), Digest);
		}
	};
	auto LogTimes = [&](const TCHAR* Name, TArray<double>& Times)
	{
		Times.Sort();
		AddInfo(FString::Printf(TEXT("[MMDPerf] physics %s n=%d median=%.4f p95=%.4f ms pose=%08x"),
			Name, Times.Num(), Times[(Times.Num()-1)/2], Times[FMath::CeilToInt(Times.Num()*.95)-1], Digest));
		Digest = 0;
		Times.Reset();
	};
	TArray<double> Times;
	FMMDPhysicsSimulator Sim;
	TArray<FTransform> Pose;
	if (!Sim.InitializeFromPMX(Data->Rigids, Data->Joints, Component.Get())) { Component->DestroyComponent(); return false; }
	for (int32 Frame = 0; Frame < 360; ++Frame)
	{
		Pose = Rest;
		const FVector Offset(0., FMath::Sin(Frame * .03) * 2., 0.);
		for (auto& Bone : Pose) Bone.AddToTranslation(Offset);
		const double Begin = FPlatformTime::Seconds();
		Sim.TickMMDPhysicsOnComponentTransforms(Pose, World, 1.f / 60.f);
		if (Frame >= 60) Times.Add(1000. * (FPlatformTime::Seconds() - Begin));
		HashPose(Pose);
	}
	LogTimes(TEXT("component"), Times);
	auto* Profile = NewObject<UMMDPhysicsProfile>(Component.Get());
	Profile->Mesh = Mesh;
	Profile->Revision = FGuid::NewGuid();
	Component->AddAssetUserData(Profile);
	auto* Player = UMMDPhysicsPlaybackAnimInstance::PlayMMDAnimation(Component.Get(), Animation, true, true);
	if (!TestNotNull(TEXT("创建临时物理播放器"), Player)) { Component->DestroyComponent(); return false; }
	auto Advance = [&](){ Component->TickAnimation(1.f / 60.f, false); Component->RefreshBoneTransforms(); };
	const uint64 InitialWorlds = FMMDPhysicsSimulator::WorldCreations.Load();
	for (int32 Frame = 0; Frame < 360; ++Frame)
	{
		const double Begin = FPlatformTime::Seconds();
		Advance();
		if (Frame >= 60) Times.Add(1000. * (FPlatformTime::Seconds() - Begin));
		HashPose(Component->GetComponentSpaceTransforms());
	}
	LogTimes(TEXT("playback"), Times);
	TestTrue(TEXT("物理已启动"), Player->IsPhysicsInitialized());
	const uint64 PlayingWorlds = FMMDPhysicsSimulator::WorldCreations.Load() - InitialWorlds;
	const TArray<FTransform> LastPose = Component->GetComponentSpaceTransforms();
	Player->SetPlaying(false);
	const uint64 Steps = FMMDPhysicsSimulator::SimulationCalls.Load();
	for (int32 I = 0; I < 120; ++I) Advance();
	TestEqual(TEXT("暂停不再推进模拟"), FMMDPhysicsSimulator::SimulationCalls.Load(), Steps);
	const auto& PausedPose = Component->GetComponentSpaceTransforms();
	bool bPoseHeld = LastPose.Num() == PausedPose.Num();
	for (int32 I = 0; bPoseHeld && I < LastPose.Num(); ++I)
		bPoseHeld = LastPose[I].Equals(PausedPose[I], 1.e-4);
	TestTrue(TEXT("暂停后所有骨骼保持最后一次播放姿态"), bPoseHeld);
	Player->SetPlaying(true);
	Advance();
	TestEqual(TEXT("恢复推进一次"), FMMDPhysicsSimulator::SimulationCalls.Load(), Steps + 1);
	TestEqual(TEXT("暂停和恢复均复用原物理世界"), FMMDPhysicsSimulator::WorldCreations.Load(), InitialWorlds + PlayingWorlds);
	const uint64 BeforeReset = FMMDPhysicsSimulator::WorldCreations.Load();
	for (int32 I = 0; I < 20; ++I)
	{
		Player->SeekMMDAnimation(0.f);
		const double Begin = FPlatformTime::Seconds();
		Advance();
		Times.Add(1000. * (FPlatformTime::Seconds() - Begin));
		HashPose(Component->GetComponentSpaceTransforms());
	}
	LogTimes(TEXT("seek"), Times);
	TestTrue(TEXT("组件、播放器与跳转姿态均为有限数值"), bFinitePoses);
	const uint64 SeekWorlds = FMMDPhysicsSimulator::WorldCreations.Load() - BeforeReset;
	const uint64 BeforeOffSteps = FMMDPhysicsSimulator::SimulationCalls.Load();
	const uint64 BeforeOff = FMMDPhysicsSimulator::WorldCreations.Load();
	Profile->Mode = EMMDPhysicsMode::Off;
	Profile->Revision = FGuid::NewGuid();
	Player->ResetPhysics();
	Advance();
	AddInfo(FString::Printf(TEXT("[MMDPerf] physics builds play=%llu seek=%llu off=%llu"), PlayingWorlds, SeekWorlds, FMMDPhysicsSimulator::WorldCreations.Load() - BeforeOff));
	TestEqual(TEXT("启播只创建一次"), PlayingWorlds, uint64(1));
	TestEqual(TEXT("每次跳转只创建一次"), SeekWorlds, uint64(20));
	TestEqual(TEXT("关闭时不创建世界"), FMMDPhysicsSimulator::WorldCreations.Load(), BeforeOff);
	TestEqual(TEXT("关闭时不推进"), FMMDPhysicsSimulator::SimulationCalls.Load(), BeforeOffSteps);
	TestFalse(TEXT("关闭后清除初始化标记"), Player->IsPhysicsInitialized());
	Profile->Mode = EMMDPhysicsMode::Playback;
	Profile->Revision = FGuid::NewGuid();
	Player->SetPlaying(false);
	Advance();
	TestEqual(TEXT("未播放时延迟创建"), FMMDPhysicsSimulator::WorldCreations.Load(), BeforeOff);
	Player->SetPlaying(true);
	Advance();
	TestEqual(TEXT("恢复时创建一次"), FMMDPhysicsSimulator::WorldCreations.Load(), BeforeOff + 1);
	Profile->bShowBodies = true;
	Advance();
	TestEqual(TEXT("显示辅助线不重建"), FMMDPhysicsSimulator::WorldCreations.Load(), BeforeOff + 1);
	Profile->RigidOverrides.Add(0, Data->Rigids[0]);
	Profile->Revision = FGuid::NewGuid();
	Advance();
	Advance();
	TestEqual(TEXT("单独覆盖刚体只重建一次"), FMMDPhysicsSimulator::WorldCreations.Load(), BeforeOff + 2);
	Component->RemoveUserDataOfClass(UMMDPhysicsProfile::StaticClass());
	Advance();
	TestEqual(TEXT("恢复源物理只重建一次"), FMMDPhysicsSimulator::WorldCreations.Load(), BeforeOff + 3);
	Player->SetPhysicsEnabled(false);
	Advance();
	TestFalse(TEXT("播放器禁用清除状态"), Player->IsPhysicsInitialized());
	TestEqual(TEXT("播放器禁用不重建"), FMMDPhysicsSimulator::WorldCreations.Load(), BeforeOff + 3);
	Component->DestroyComponent();
	return true;
}

#endif
