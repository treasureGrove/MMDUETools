#include "Physics/MMDPhysicsProfile.h"
#include "Studio/MMDStudioPhysicsInternal.h"
#include "Physics/MMDPhysicsSimulator.h"
#include "Components/SkeletalMeshComponent.h"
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
#endif
