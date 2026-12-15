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
	auto HashPose = [&](const TArray<FTransform>& Pose)
	{
		for (const FTransform& Bone : Pose)
		{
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
	Player->SetPlaying(false);
	const uint64 Steps = FMMDPhysicsSimulator::SimulationCalls.Load();
	for (int32 I = 0; I < 120; ++I) Advance();
	TestEqual(TEXT("暂停不再推进模拟"), FMMDPhysicsSimulator::SimulationCalls.Load(), Steps);
	const uint64 BeforeReset = FMMDPhysicsSimulator::WorldCreations.Load();
	Player->SetPlaying(true);
	for (int32 I = 0; I < 20; ++I)
	{
		Player->SeekMMDAnimation(0.f);
		const double Begin = FPlatformTime::Seconds();
		Advance();
		Times.Add(1000. * (FPlatformTime::Seconds() - Begin));
		HashPose(Component->GetComponentSpaceTransforms());
	}
	LogTimes(TEXT("seek"), Times);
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
