#if WITH_DEV_AUTOMATION_TESTS
#include "Studio/MMDStudioService.h"
#include "Studio/MMDStudioFrameStats.h"
#include "Studio/MMDStudioPhysicsInternal.h"
#include "Animation/AnimSequence.h"
#include "Engine/SkeletalMesh.h"
#include "Physics/MMDPhysicsSimulator.h"
#include "Slate/SceneViewport.h"
#include "Studio/MMDStudioMaterialPortrait.h"
#include "CineCameraActor.h"
#include "LevelEditorViewport.h"
#include "Rendering/UMMDHeadBoneSubsystem.h"
#include "Rendering/UMMDShadowMapSubsystem.h"
#include "Rendering/UMMDAnimeLightDataSubsystem.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Components/SkeletalMeshComponent.h"
#include "Stage/MMDStageLibrary.h"
#include "Stage/MMDStageMaterialState.h"
#include "Stage/MMDStudioStyleState.h"
#include "Stage/MMDStageRenderPreset.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/IToolTip.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/DirectionalLight.h"
#include "Engine/Selection.h"
#include "EngineUtils.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/PlatformProcess.h"
#include "ImageUtils.h"
#include "LevelSequence.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "Materials/MaterialInterface.h"
#include "MovieScene.h"
#include "MovieSceneTrack.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/SWindow.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioSceneTest, "Ue5MMDTools.Studio.Scene",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioSceneTest::RunTest(const FString&)
{
	FJsonObject Args, Result;
	FString Error;
	auto Run = [&](const TCHAR* Action){ return MMDStudio::Execute(Action, Args, Result, Error); };
	TestTrue(TEXT("读取当前关卡"), Run(TEXT("scene.inspect")) && Result.HasField(TEXT("level")));
	TestFalse(TEXT("不支持未注册命令"), Run(TEXT("other")));
	Args.SetStringField(TEXT("asset"), TEXT("../asset"));
	TestFalse(TEXT("拒绝磁盘路径"), Run(TEXT("actor.spawn")));
	Args = FJsonObject();
	Args.SetStringField(TEXT("preset"), TEXT("other"));
	TestFalse(TEXT("拒绝未知灯组"), Run(TEXT("light.rig")));
	Args.SetStringField(TEXT("preset"), TEXT("portrait"));
	Args.SetArrayField(TEXT("location"), {MakeShared<FJsonValueNumber>(0)});
	TestFalse(TEXT("拒绝不完整坐标"), Run(TEXT("light.rig")));
	// 只有专门启动的离屏会话才修改场景及撤销栈。
	if (!FParse::Param(FCommandLine::Get(), TEXT("MMDStudioSceneTest"))) return true;
	Args = FJsonObject();
	if (!TestTrue(TEXT("创建灯组"), Run(TEXT("light.rig")))) return false;
	const auto& Lights = Result.GetArrayField(TEXT("lights"));
	if (!TestEqual(TEXT("三盏灯"), Lights.Num(), 3)) return false;
	TestTrue(TEXT("柔光主灯俯角与预设一致"), FMath::IsNearlyEqual(Lights[0]->AsObject()->GetArrayField(TEXT("rotation"))[0]->AsNumber(), -84., .01));
	const FString Path = Lights[0]->AsObject()->GetStringField(TEXT("actor"));
	Args.SetStringField(TEXT("actor"), Path);
	Args.SetNumberField(TEXT("temperature"), 99999);
	TestFalse(TEXT("拒绝越界色温"), Run(TEXT("light.set")));
	Args.SetNumberField(TEXT("temperature"), 4900);
	TestTrue(TEXT("按路径调整灯"), Run(TEXT("light.set")) && Result.GetNumberField(TEXT("temperature")) == 4900);
	GEditor->UndoTransaction();
	Args = FJsonObject();
	Args.SetStringField(TEXT("filter"), TEXT("MMD Key"));
	if (!Run(TEXT("scene.inspect"))) return false;
	bool bReverted = false;
	for (const auto& Item : Result.GetArrayField(TEXT("actors")))
		if (Item->AsObject()->GetStringField(TEXT("actor")) == Path)
			bReverted = Item->AsObject()->GetNumberField(TEXT("temperature")) == 5600;
	TestTrue(TEXT("还原主灯色温"), bReverted);
	GEditor->UndoTransaction();
	Args.SetStringField(TEXT("actor"), Path);
	TestFalse(TEXT("整组撤回后路径不再可用"), Run(TEXT("actor.select")));
	return true;
}

namespace
{
	TSharedPtr<SButton> FindStudioButton(TSharedRef<SWidget> Parent, FName Tag)
	{
		if (Parent->GetTag() == Tag && Parent->GetType() == TEXT("SButton")) return StaticCastSharedRef<SButton>(Parent);
		auto* Children = Parent->GetChildren();
		for (int32 Index = 0; Index < Children->Num(); ++Index)
			if (auto Found = FindStudioButton(Children->GetChildAt(Index), Tag)) return Found;
		return nullptr;
	}

	TSharedPtr<SWidgetSwitcher> FindStudioSwitcher(TSharedRef<SWidget> Parent)
	{
		if (Parent->GetType() == TEXT("SWidgetSwitcher")) return StaticCastSharedRef<SWidgetSwitcher>(Parent);
		auto* Children = Parent->GetChildren();
		for (int32 Index = 0; Index < Children->Num(); ++Index)
			if (auto Found = FindStudioSwitcher(Children->GetChildAt(Index))) return Found;
		return nullptr;
	}

	struct FStudioPhysicsCounts
	{
		uint64 Worlds = FMMDPhysicsSimulator::WorldCreations.Load();
		uint64 Calls = FMMDPhysicsSimulator::SimulationCalls.Load();

		void CheckIdle(FAutomationTestBase& Test, const TCHAR* Phase) const
		{
			const uint64 Builds = FMMDPhysicsSimulator::WorldCreations.Load() - Worlds;
			const uint64 Steps = FMMDPhysicsSimulator::SimulationCalls.Load() - Calls;
			Test.AddInfo(FString::Printf(TEXT("[MMDPerf] physics %s WorldCreations=%llu SimulationCalls=%llu"), Phase, Builds, Steps));
			Test.TestEqual(FString::Printf(TEXT("%s 不创建物理世界"), Phase), Builds, uint64(0));
			Test.TestEqual(FString::Printf(TEXT("%s 不推进模拟"), Phase), Steps, uint64(0));
		}
	};

	struct FStudioPreviewProbe
	{
		MMDStudioPhysics::FPreview Preview;
		TWeakObjectPtr<USkeletalMeshComponent> Original, Copy;
		TStrongObjectPtr<UMMDPhysicsProfile> Saved, Temporary;
		FDelegateHandle FinalizedHandle;
		FStudioPhysicsCounts Counts;
		int32 Frame = 0, Finalized = 0;
		float PausedTime = 0.f;

		~FStudioPreviewProbe() { Stop(); }

		void Stop()
		{
			if (Copy.IsValid()) Copy->UnregisterOnBoneTransformsFinalizedDelegate(FinalizedHandle);
			Copy.Reset();
			Preview.Stop();
			if (Original.IsValid() && Temporary.IsValid() && Original->GetAssetUserData<UMMDPhysicsProfile>() == Temporary.Get())
			{
				Original->RemoveUserDataOfClass(UMMDPhysicsProfile::StaticClass());
				if (Saved.IsValid()) Original->AddAssetUserData(Saved.Get());
			}
			Temporary.Reset();
		}

		bool Start(FAutomationTestBase& Test, const FString& Path)
		{
			MMDStudioPhysics::FTarget Target;
			if (!Test.TestTrue(TEXT("试播测速需要选中带物理的角色"), Target.Resolve())) return false;
			auto* Animation = LoadObject<UAnimSequence>(nullptr, *Path);
			if (!Test.TestNotNull(TEXT("加载试播动作"), Animation)) return false;
			Original = Target.Mesh;
			Saved.Reset(Target.Mesh->GetAssetUserData<UMMDPhysicsProfile>());
			if (!Saved.IsValid() && !Target.Mesh->GetAnimInstance())
			{
				const bool bOriginal = Target.Mesh->GetUpdateAnimationInEditor();
				for (bool bTick : { false, true })
				{
					Target.Mesh->SetUpdateAnimationInEditor(bTick);
					auto Apply = [&](const TCHAR* Mode, bool bExpected)
					{
						FJsonObject Args, Result;
						FString Error;
						if (!Mode) Args.SetBoolField(TEXT("show_bodies"), true);
						else if (*Mode) Args.SetStringField(TEXT("mode"), Mode);
						const TCHAR* Action = Mode && !*Mode ? TEXT("physics.restore") : TEXT("physics.configure");
						Test.TestTrue(TEXT("修改工作台物理模式"), MMDStudio::Execute(Action, Args, Result, Error));
						Test.TestEqual(TEXT("只有始终模拟额外开启编辑器更新"), Target.Mesh->GetUpdateAnimationInEditor(), bExpected);
					};
					Apply(nullptr, bTick);
					const auto* Display = Target.Mesh->GetAssetUserData<UMMDPhysicsProfile>();
					Test.TestTrue(TEXT("仅显示刚体不生成物理修订"), Display && !Display->Revision.IsValid());
					Apply(TEXT("off"), bTick);
					Apply(TEXT("always"), true);
					Apply(TEXT("playback"), bTick);
					Apply(TEXT("always"), true);
					Apply(TEXT(""), bTick);
				}
				Target.Mesh->SetUpdateAnimationInEditor(bOriginal);
				Test.AddInfo(TEXT("[MMDPerf] verified editor tick ownership"));
			}
			Temporary.Reset(UMMDPhysicsProfile::Create(Target.Mesh, RF_Transient));
			Temporary->Mesh = Target.Mesh->GetSkeletalMeshAsset();
			Temporary->Mode = EMMDPhysicsMode::Playback;
			Temporary->Revision = FGuid::NewGuid();
			Target.Mesh->AddAssetUserData(Temporary.Get());
			FString Error;
			if (!Preview.Start(Animation, Error)) { Test.AddError(Error); return false; }
			Copy = MMDStudioPhysics::DisplayMesh(Target.Mesh);
			if (!Test.TestTrue(TEXT("试播创建独立副本"), Copy.IsValid() && Copy.Get() != Target.Mesh)) return false;
			FinalizedHandle = Copy->RegisterOnBoneTransformsFinalizedDelegate(
				FOnBoneTransformsFinalizedMultiCast::FDelegate::CreateLambda([this]() { ++Finalized; }));
			Counts = FStudioPhysicsCounts();
			return true;
		}

		void CheckRunning(FAutomationTestBase& Test, const TCHAR* Phase, bool bPlaying)
		{
			const uint64 Calls = FMMDPhysicsSimulator::SimulationCalls.Load() - Counts.Calls;
			Test.AddInfo(FString::Printf(TEXT("[MMDPerf] preview %s finalized=%d SimulationCalls=%llu"), Phase, Finalized, Calls));
			Test.TestTrue(FString::Printf(TEXT("%s 持续刷新姿势并推进模拟"), Phase), Preview.IsPlaying() == bPlaying && Finalized > 1 && Calls > 1);
		}
	};

	struct FStudioPortraits
	{
		int32 Count = 0;
		TSet<FName> Photos, Spheres, Comparisons;
		TSharedPtr<IToolTip> Base;
		TSharedPtr<SComboButton> Picker;

		void Find(TSharedRef<SWidget> Widget)
		{
			if (Widget->GetType() == TEXT("SComboButton") && Widget->GetTag() == TEXT("MMDStudio.PartPicker"))
				Picker = StaticCastSharedRef<SComboButton>(Widget);
			auto* Children = Widget->GetChildren();
			if (Widget->GetType() == TEXT("SMaterialPortrait"))
			{
				++Count;
				// 仅统计实拍，排除编译提示和资产缩略图。
				if (Children->Num() == 1 && Children->GetChildAt(0)->GetType() == TEXT("SMaterialPhoto"))
				{
					const auto Tile = StaticCastSharedRef<MMDStudioMaterials::SMaterialPortrait>(Widget);
					const FName Name = Tile->GetAsset().AssetName;
					Photos.Add(Name);
					if (Tile->IsSphere()) Spheres.Add(Name);
					if (Tile->HasComparison()) Comparisons.Add(Name);
					if (Name == TEXT("M_MMD_Base_Opaque")) Base = Tile->GetToolTip();
				}
				return;
			}
			for (int32 Index = 0; Index < Children->Num(); ++Index) Find(Children->GetChildAt(Index));
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioPanelTest, "Ue5MMDTools.Studio.Panel",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioPanelTest::RunTest(const FString&)
{
	const TSharedRef<SWidget> Panel = MMDStudio::MakePanel();
	auto Pages = FindStudioSwitcher(Panel);
	if (!TestTrue(TEXT("场景、材质、物理、序列四页"), Pages && Pages->GetNumWidgets() == 4)) return false;
	const FString Dir = FPaths::ProjectSavedDir() / TEXT("MMDStudio/Automation") / FString::FromInt(FPlatformProcess::GetCurrentProcessId());
	if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioClientTest")))
	{
		if (!TestTrue(TEXT("已开启实时会话"), MMDStudio::IsListening())) return false;
		IFileManager::Get().MakeDirectory(*Dir, true);
		FFileHelper::SaveStringToFile(TEXT("ready"), *(Dir / TEXT("ready")));
		ADD_LATENT_AUTOMATION_COMMAND(FUntilCommand([Dir](){ return FPaths::FileExists(Dir / TEXT("done")); },
			[this](){ AddError(TEXT("外部客户端未完成")); return true; }, 150.f));
	}
	const bool bSphereTest = FParse::Param(FCommandLine::Get(), TEXT("MMDStudioSphereTest"));
	if (!bSphereTest && !FParse::Param(FCommandLine::Get(), TEXT("MMDStudioCapture"))) return true;
	if (bSphereTest && !TestEqual(TEXT("材质球测试需取消角色选择"), GEditor->GetSelectedActorCount(), 0)) return false;
	IFileManager::Get().MakeDirectory(*Dir, true);
	const float PanelHeight = bSphereTest || FParse::Param(FCommandLine::Get(), TEXT("MMDStudioPortraitTest")) ? 1230.f : 680.f;
	const auto Window = SNew(SWindow).Title(FText::FromString(TEXT("MMD Studio"))).AutoCenter(EAutoCenter::None)
		.ScreenPosition(FVector2D(12,12)).ClientSize(FVector2D(420, PanelHeight)).MinHeight(PanelHeight)[Panel];
	ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([Window](){ FSlateApplication::Get().AddWindow(Window); }));
	const bool bStyleClicks = FParse::Param(FCommandLine::Get(), TEXT("MMDStudioStyleClicks"));
	if (bStyleClicks)
	{
		if (!TestTrue(TEXT("只在独立离屏试拍会话中测试按钮"), FApp::IsUnattended()
			&& (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioLookFrames"))
				|| FParse::Param(FCommandLine::Get(), TEXT("MMDStudioTrialShot"))) && !bSphereTest)) return false;
		ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel]()
		{
			AActor* Target = GEditor->GetSelectedActors()->GetTop<AActor>();
			if (!TestNotNull(TEXT("试拍当前选中角色"), Target)) return;
			for (const auto* Tag : {TEXT("scene.studio"),TEXT("camera.frame.portrait"),TEXT("light.rig.portrait"),
				TEXT("light.rig.studio"),TEXT("look.quality.draft"),TEXT("look.quality.cinematic"),
				TEXT("look.preset.neon"),TEXT("look.preset.sakura")})
			{
				const auto Button = FindStudioButton(Panel, Tag);
				if (!TestTrue(Tag, Button && Button->IsEnabled() && !Button->GetCachedGeometry().GetLocalSize().IsNearlyZero())) return;
				Button->SimulateClick();
			}
			UWorld* World = GEditor->GetEditorWorldContext().World();
			int32 Lights = 0, Cameras = 0;
			for (TActorIterator<ADirectionalLight> It(World); It; ++It) ++Lights;
			for (TActorIterator<ACineCameraActor> It(World); It; ++It) ++Cameras;
			TestTrue(TEXT("工作台重新打开后复用原灯组与相机"), Lights == 3 && Cameras == 1 && Target->IsSelected());
			FJsonObject Args, Result;
			FString Error;
			TestTrue(TEXT("面板切换调色与光照档位"), MMDStudio::Execute(TEXT("look.status"), Args, Result, Error)
				&& Result.GetStringField(TEXT("quality")) == TEXT("cinematic") && Result.GetStringField(TEXT("preset")) == TEXT("sakura"));
		}, .5f));
	}
	FString PhysicsPath;
	const bool bVerifyPhysics = FParse::Param(FCommandLine::Get(), TEXT("MMDStudioPerf"))
		&& FParse::Value(FCommandLine::Get(), TEXT("MMDStudioPhysicsAnim="), PhysicsPath) && !PhysicsPath.IsEmpty();
	if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioPerf")))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel]()
		{
			const auto Shot = FindStudioButton(Panel, TEXT("camera.frame.portrait"));
			if (TestTrue(TEXT("半身取景"), Shot.IsValid())) Shot->SimulateClick();
		}, .5f));
		struct FSample
		{
			FLevelEditorViewportClient* Client = nullptr;
			int32 Frame = 0;
			double Last = 0;
			FRotator Rotation;
			MMDStudio::FFrameStats Times;
			FStudioPhysicsCounts Physics;
			TSharedPtr<SButton> Measure;
			bool bFixed = false;
			void Restore()
			{
				if (!Client || !GEditor || !GEditor->GetLevelViewportClients().Contains(Client)) return;
				Client->SetViewRotation(Rotation);
				if (bFixed && Client->Viewport && Client->Viewport->AsSceneViewport()) Client->Viewport->AsSceneViewport()->SetFixedViewportSize(0, 0);
				Client->Invalidate(false, false);
			}
		};
		const bool b1080 = FParse::Param(FCommandLine::Get(), TEXT("MMDStudio1080"));
		const auto Sample = MakeShared<FSample>();
		// 静止检查在原有转动预热之前完成，不计入视口帧间隔。
		if (bVerifyPhysics) Sample->Frame = -60;
		ADD_LATENT_AUTOMATION_COMMAND(FUntilCommand([this, Panel, Sample, b1080, bVerifyPhysics]()
		{
			auto* Client = GCurrentLevelEditingViewportClient;
			if (!Client || !Client->Viewport || !Client->IsPerspective() || (Sample->Client && Sample->Client != Client))
			{ AddError(TEXT("关卡视口不可用或已切换")); Sample->Restore(); return true; }
			const int32 Frame = Sample->Frame++;
			if (!Sample->Client)
			{
				Sample->Client = Client;
				Sample->Physics = FStudioPhysicsCounts();
				Sample->Rotation = Client->GetViewRotation();
				auto* Scene = Client->Viewport->AsSceneViewport();
				if (b1080 && Scene && !Scene->HasFixedSize())
				{
					Scene->SetFixedViewportSize(1920, 1080);
					Sample->bFixed = true;
				}
			}
			if (Frame < 0) return false;
			if (Frame == 0 && bVerifyPhysics)
			{
				Sample->Physics.CheckIdle(*this, TEXT("idle"));
				Sample->Physics = FStudioPhysicsCounts();
			}
			if (Frame == 119 && b1080)
			{
				Sample->Measure = FindStudioButton(Panel, TEXT("MMDStudio.Measure"));
				if (TestTrue(TEXT("从工作台启动十秒采样"), Sample->Measure.IsValid())) Sample->Measure->SimulateClick();
			}
			const double Now = FPlatformTime::Seconds();
			if (Frame >= 120 && Frame < 300) Sample->Times.Record(Now - Sample->Last);
			Sample->Last = Now;
			FRotator View = Sample->Rotation;
			View.Yaw += 6.0 * FMath::Sin(Frame * UE_DOUBLE_PI / 60.0);
			Client->SetViewRotation(View);
			Client->Invalidate(false, false);
			// 持续转动至两组采样都结束，避免把读回和截图的等待计入面板结果。
			if (Frame < 299 || (Sample->Measure && !Sample->Measure->IsEnabled())) return false;
			if (bVerifyPhysics) Sample->Physics.CheckIdle(*this, TEXT("orbit"));
			Client->SetViewRotation(Sample->Rotation);
			if (b1080) TestEqual(TEXT("1080p 关卡视口"), Client->Viewport->GetSizeXY(), FIntPoint(1920,1080));
			if (const auto* Shadows = UMMDShadowMapSubsystem::Get()) AddInfo(FString::Printf(TEXT("[MMDPerf] cascades=%d"), Shadows->GetLastFrameActiveCascadePasses()));
			const float Fraction = Client->IsPreviewingScreenPercentage() ? Client->GetPreviewScreenPercentage() * .01f : Client->GetDefaultPrimaryResolutionFractionTarget();
			AddInfo(FString::Printf(TEXT("[MMDPerf] viewport=%s fraction=%.3f %s"), *Client->Viewport->GetSizeXY().ToString(), Fraction, *Sample->Times.Report()));
			if (b1080 && FParse::Param(FCommandLine::Get(), TEXT("MMDStudioClassicTest")))
			{
				const auto* Lights = UMMDAnimeLightDataSubsystem::Get();
				auto* Target = Lights ? Lights->GetLightDataRenderTarget() : nullptr;
				auto* Resource = Target ? Target->GameThread_GetRenderTargetResource() : nullptr;
				TArray<FLinearColor> Metadata;
				if (TestTrue(TEXT("读回经典材质光照元数据"), Resource && Resource->ReadLinearColorPixels(
					Metadata, FReadSurfaceDataFlags(RCM_MinMax, CubeFace_MAX), FIntRect(18, 1, 19, 2)) && Metadata.Num() == 1))
				{
					TestEqual(TEXT("元数据有效"), Metadata[0].A, 1.f);
					TestEqual(TEXT("工作台保留正常 PCF 质量"), Metadata[0].G, 0.f);
					TestTrue(TEXT("不更改全局阴影设置"), Lights->GetShadowFilterQuality() == EMMDShadowFilterQuality::High);
					AddInfo(FString::Printf(TEXT("[MMDPerf] lightData=%s"), *Metadata[0].ToString()));
				}
			}
			AActor* Actor = GEditor->GetSelectedActors()->GetTop<AActor>();
			auto* Mesh = Actor ? Actor->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
			if (TestNotNull(TEXT("测速角色"), Mesh))
			{
				const double Begin = FPlatformTime::Seconds();
				for (int32 Index = 0; Index < 200; ++Index) UMMDHeadBoneSubsystem::UpdateComponentHeadFrame(Mesh);
				AddInfo(FString::Printf(TEXT("[MMDPerf] head=%.4f ms/update"), 5.0 * (FPlatformTime::Seconds() - Begin)));
			}
			FJsonObject Args, Result;
			FString Error;
			if (MMDStudio::Execute(TEXT("viewport.capture"), Args, Result, Error)) AddInfo(TEXT("[MMDPerf] ") + Result.GetStringField(TEXT("image")));
			else AddError(Error);
			Sample->Restore();
			return true;
		}, [this, Sample](){ Sample->Restore(); AddError(TEXT("视口采样超时")); return true; }, 90.f));
		if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioCascadeTest")))
		{
			const auto Near = MakeShared<FVector>(FVector::ZeroVector);
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Near]()
			{
				auto* Client = GCurrentLevelEditingViewportClient;
				auto* Shadows = UMMDShadowMapSubsystem::Get();
				if (!Client || !TestNotNull(TEXT("阴影子系统"), Shadows)) return;
				TestEqual(TEXT("经典角色近景只需第一级"), Shadows->GetLastFrameActiveCascadePasses(), 1);
				*Near = Client->GetViewLocation();
				Client->SetViewLocation(*Near - Client->GetViewRotation().Vector() * 3000.);
				Client->Invalidate(false, false);
			}, .2f));
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Near]()
			{
				auto* Client = GCurrentLevelEditingViewportClient;
				auto* Shadows = UMMDShadowMapSubsystem::Get();
				if (!Client || !Shadows) return;
				TestEqual(TEXT("拉远镜头后恢复四级"), Shadows->GetLastFrameActiveCascadePasses(), 4);
				Client->SetViewLocation(*Near);
				Client->Invalidate(false, false);
			}, .3f));
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this]()
			{
				if (const auto* Shadows = UMMDShadowMapSubsystem::Get())
					TestEqual(TEXT("切回近景立即重新裁剪"), Shadows->GetLastFrameActiveCascadePasses(), 1);
			}, .3f));
		}
	}
	if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioClickTest")))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel]()
		{
			auto Counts = []()
			{
				FIntPoint N(0,0);
				UWorld* World = GEditor->GetEditorWorldContext().World();
				for (TActorIterator<ADirectionalLight> It(World); It; ++It) ++N.X;
				for (TActorIterator<ACineCameraActor> It(World); It; ++It) ++N.Y;
				return N;
			};
			const FIntPoint Before = Counts();
			AActor* Target = GEditor->GetSelectedActors()->GetTop<AActor>();
			if (!TestNotNull(TEXT("真实交互测试需要选中角色"), Target)) return;
			for (const TCHAR* Tag : {TEXT("camera.frame.portrait"),TEXT("camera.frame.full"),TEXT("light.rig.sunset"),TEXT("light.rig.portrait")})
			{
				const auto Button = FindStudioButton(Panel, Tag);
				if (!TestTrue(Tag, Button.IsValid() && !Button->GetCachedGeometry().GetLocalSize().IsNearlyZero())) return;
				Button->SimulateClick();
			}
			TestEqual(TEXT("连续切换灯组与景别只新增三灯一机"), Counts() - Before, FIntPoint(3,1));
			TestTrue(TEXT("保持选中角色"), Target->IsSelected() && GEditor->GetSelectedActorCount() == 1);
		}, .5f));
	}
	const auto Capture = [this, Dir](TSharedRef<SWidget> Widget, const FString& Name)
	{
		TArray<FColor> Pixels;
		FIntVector Size;
		if (!TestTrue(TEXT("读取面板"), FSlateApplication::Get().TakeScreenshot(Widget, Pixels, Size))) return;
		for (auto& Pixel : Pixels) Pixel.A = 255;
		TArray64<uint8> Data;
		FImageUtils::PNGCompressImageArray(Size.X, Size.Y, Pixels, Data);
		TestTrue(TEXT("保存实拍"), FFileHelper::SaveArrayToFile(Data, *(Dir / Name)));
	};
	const auto WaitForPhotos = [this, Panel, bSphereTest](bool bHovered, bool bToon = false)
	{
		ADD_LATENT_AUTOMATION_COMMAND(FUntilCommand([this, Panel, bSphereTest, bHovered, bToon]()
		{
			if (HasAnyErrors()) return true;
			FStudioPortraits Tiles;
			Tiles.Find(Panel);
			const int32 Expected = bToon ? 5 : 24;
			if (Tiles.Count != Expected || Tiles.Photos.Num() != Expected) return false;
			const int32 Faces = bSphereTest || bToon ? 0 : 3;
			// 脸部卡片自带近景对照。其他卡片仅在悬停时生成对照。
			const FName Base(TEXT("M_MMD_Base_Opaque"));
			if (bHovered && !Tiles.Comparisons.Contains(Base)) return false;
			if (!bHovered) TestFalse(TEXT("未悬停的基础材质不生成对照"), Tiles.Comparisons.Contains(Base));
			TestTrue(TEXT("只生成脸部与悬停卡片的对照"), Tiles.Comparisons.Num() <= Faces + (bHovered ? 1 : 0));
			TestEqual(TEXT("材质球实拍数量"), Tiles.Spheres.Num(), Expected - Faces);
			if (bToon)
			{
				TestTrue(TEXT("卡通分类保留旧材质并含新原生材质"), Tiles.Photos.Contains(TEXT("MI_Studio_Cel_Opaque")) && Tiles.Photos.Contains(TEXT("M_MMD_ReferenceToon"))
					&& Tiles.Photos.Contains(TEXT("M_MMD_UniversalAnimeToon")));
			}
			else if (!bSphereTest)
			{
				TestTrue(TEXT("脸部材质用角色实拍且有悬停对照"), !Tiles.Spheres.Contains(TEXT("M_MMD_Face"))
					&& Tiles.Photos.Contains(TEXT("M_MMD_Face")));
			}
			return true;
		}, [this, Panel]()
		{
			FStudioPortraits Tiles;
			Tiles.Find(Panel);
			AddError(FString::Printf(TEXT("等待材质预览超时，条目 %d，实拍 %d，球体 %d，角色对照 %d"),
				Tiles.Count, Tiles.Photos.Num(), Tiles.Spheres.Num(), Tiles.Comparisons.Num()));
			return true;
		}, 120.f));
	};
	for (int32 Index = 0; Index < 4; ++Index)
	{
		if (bSphereTest && Index != 1) continue;
		ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([Pages, Index](){ Pages->SetActiveWidgetIndex(Index); }));
		const bool bPortraitTest = Index == 1 && !bSphereTest && FParse::Param(FCommandLine::Get(), TEXT("MMDStudioPortraitTest"));
		if (Index == 1 && bStyleClicks)
		{
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel]()
			{
				const auto Button = FindStudioButton(Panel, TEXT("material.style.pastel"));
				if (!TestTrue(TEXT("材质页可整角换装"), Button && Button->IsEnabled())) return;
				Button->SimulateClick();
				auto* Actor = GEditor->GetSelectedActors()->GetTop<AActor>();
				auto* Mesh = Actor ? Actor->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
				auto* State = Mesh ? Mesh->GetAssetUserData<UMMDStudioStyleState>() : nullptr;
				TestTrue(TEXT("选中角色已换为柔彩"), State && State->Preset == TEXT("pastel"));
				if (State && !State->Outline.IsNone())
				{
					for (const auto* Tag : {TEXT("material.outline.ink"), TEXT("material.outline.soft")})
					{
						const auto Outline = FindStudioButton(Panel, Tag);
						if (!TestTrue(Tag, Outline && Outline->IsEnabled() && Outline->GetVisibility().IsVisible())) return;
						Outline->SimulateClick();
					}
					TestTrue(TEXT("面板已切回柔线"), State->Outline == TEXT("soft"));
				}
			}, .25f));
		}
		if (bPortraitTest || bSphereTest) WaitForPhotos(false);
		if (Index == 2 && FParse::Param(FCommandLine::Get(), TEXT("MMDStudioClickTest")))
		{
			for (FName Tag : {FName("MMDStudio.Preview"), FName("MMDStudio.Stop"), FName("MMDStudio.Bake"), FName("MMDStudio.Replay"), FName("MMDStudio.Stop")})
			{
				ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel, Tag]()
				{
					AActor* Target = GEditor->GetSelectedActors()->GetTop<AActor>();
					const auto Button = FindStudioButton(Panel, Tag);
					if (!TestTrue(Tag.ToString(), Target && Button.IsValid() && Button->IsEnabled() && Button->GetVisibility().IsVisible()
						&& !Button->GetCachedGeometry().GetLocalSize().IsNearlyZero())) return;
					if (Tag == TEXT("MMDStudio.Stop")) TestTrue(TEXT("试播中使用独立副本"), Target->IsTemporarilyHiddenInEditor());
					Button->SimulateClick();
					TestEqual(TEXT("停止后角色可见"), Target->IsTemporarilyHiddenInEditor(), Tag == TEXT("MMDStudio.Preview") || Tag == TEXT("MMDStudio.Replay"));
				}, .6f));
			}
		}
		ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel, Index, Capture]()
		{
			TestEqual(TEXT("工作台已切换视口交互"), static_cast<int32>(MMDStudio::VisiblePage()), Index);
			if (Index == 3 && FParse::Param(FCommandLine::Get(), TEXT("MMDStudioClickTest")))
			{
				const AActor* Target = GEditor->GetSelectedActors()->GetTop<AActor>();
				TestTrue(TEXT("离开物理页时自动结束试播并恢复角色"), Target && !Target->IsTemporarilyHiddenInEditor());
			}
			Capture(Panel, FString::Printf(TEXT("page%d.png"), Index));
		}, Index == 1 && !bPortraitTest && !bSphereTest ? 4.f : 1.f));
		if (Index == 2 && bVerifyPhysics)
		{
			// 在物理页截图之后使用工作台的真实 ticker，暂停和模式切换各留三帧完成首次刷新。
			const auto Probe = MakeShared<FStudioPreviewProbe>();
			ADD_LATENT_AUTOMATION_COMMAND(FUntilCommand([this, Probe, PhysicsPath]()
			{
				const int32 Frame = Probe->Frame++;
				if (Frame == 0)
				{
					if (Probe->Start(*this, PhysicsPath)) return false;
					Probe->Stop();
					return true;
				}
				if (!Probe->Preview.IsActive() || !Probe->Copy.IsValid() || !Probe->Original.IsValid())
				{
					AddError(TEXT("试播意外中止"));
					Probe->Stop();
					return true;
				}
				if (Frame == 12)
				{
					Probe->CheckRunning(*this, TEXT("play"), true);
					Probe->Preview.TogglePause();
				}
				if (Frame == 15 || Frame == 42)
				{
					Probe->PausedTime = Probe->Preview.Time();
					Probe->Counts = FStudioPhysicsCounts();
					Probe->Finalized = 0;
				}
				if (Frame == 27)
				{
					TestFalse(TEXT("试播已暂停"), Probe->Preview.IsPlaying());
					TestEqual(TEXT("暂停时动作时间保持"), Probe->Preview.Time(), Probe->PausedTime);
					TestEqual(TEXT("暂停后不重复刷新骨骼"), Probe->Finalized, 0);
					Probe->Counts.CheckIdle(*this, TEXT("preview-paused"));
					Probe->Preview.TogglePause();
					Probe->Counts = FStudioPhysicsCounts();
					Probe->Finalized = 0;
				}
				if (Frame == 39)
				{
					Probe->CheckRunning(*this, TEXT("resume"), true);
					Probe->Preview.TogglePause();
					Probe->Temporary->Mode = EMMDPhysicsMode::Always;
					Probe->Temporary->Revision = FGuid::NewGuid();
				}
				if (Frame < 54) return false;
				Probe->CheckRunning(*this, TEXT("always-paused"), false);
				TestEqual(TEXT("始终模拟时动作仍暂停"), Probe->Preview.Time(), Probe->PausedTime);
				Probe->Stop();
				const auto* Owner = Probe->Original->GetOwner();
				TestTrue(TEXT("试播结束恢复选中角色可见"), Owner && Owner->IsSelected() && !Owner->IsTemporarilyHiddenInEditor());
				TestTrue(TEXT("试播结束恢复原物理配置"), Probe->Original->GetAssetUserData<UMMDPhysicsProfile>() == Probe->Saved.Get());
				return true;
			}, [this, Probe](){ Probe->Stop(); AddError(TEXT("物理试播超时")); return true; }, 30.f));
		}
		if (bPortraitTest)
		{
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel]()
			{
				FStudioPortraits Tiles;
				Tiles.Find(Panel);
				if (!TestTrue(TEXT("可打开部位下拉框"), Tiles.Picker.IsValid())) return;
				Tiles.Picker->SetIsOpen(true);
				const auto Menu = Tiles.Picker->GetMenuWindow();
				const auto Slot = Menu ? FindStudioButton(Menu.ToSharedRef(), TEXT("MMDStudio.Slot.0")) : nullptr;
				if (!TestTrue(TEXT("可以选取第一个材质槽"), Slot.IsValid())) return;
				Slot->SimulateClick();
			}, .2f));
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel, Capture]()
			{
				Capture(Panel, TEXT("selected.png"));
				FStudioPortraits Tiles;
				Tiles.Find(Panel);
				TestTrue(TEXT("选槽不批量拍摄对照"), Tiles.Comparisons.Num() <= 3 && !Tiles.Comparisons.Contains(TEXT("M_MMD_Base_Opaque")));
				if (!TestTrue(TEXT("可触发材质提示框"), Tiles.Base.IsValid())) return;
				Tiles.Base->OnOpening();
				Tiles.Base->OnClosed();
			}, .3f));
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel]()
			{
				FStudioPortraits Tiles;
				Tiles.Find(Panel);
				TestTrue(TEXT("划过后取消未渲染的对照"), Tiles.Comparisons.Num() <= 3 && !Tiles.Comparisons.Contains(TEXT("M_MMD_Base_Opaque")));
				if (Tiles.Base) Tiles.Base->OnOpening();
			}, .2f));
			WaitForPhotos(true);
			const auto Compare = SNew(SWindow).SizingRule(ESizingRule::Autosized).CreateTitleBar(false);
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel, Compare]()
			{
				FStudioPortraits Tiles;
				Tiles.Find(Panel);
				if (!TestTrue(TEXT("悬停后基础不透明材质有放大对照"), Tiles.Base.IsValid() && Tiles.Comparisons.Contains(TEXT("M_MMD_Base_Opaque")))) return;
				Tiles.Base->OnClosed();
				Compare->SetContent(Tiles.Base->AsWidget());
				FSlateApplication::Get().AddWindow(Compare);
			}));
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([Compare, Capture]()
			{
				if (!Compare->GetNativeWindow()) return;
				Capture(Compare->GetContent(), TEXT("compare.png"));
				Compare->RequestDestroyWindow();
			}, .3f));
			// 仅显式指定的离屏测试会在项目中保存独立实例。撤销后验证原绑定。
			if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioSaveTest")))
			{
				for (const FString Mode : {FString(TEXT("direct")), FString(TEXT("parent"))})
				{
					const auto Original = MakeShared<TWeakObjectPtr<UMaterialInterface>>();
					ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Mode, Original]()
					{
						AActor* Actor = GEditor->GetSelectedActors()->GetTop<AActor>();
						auto* Component = Actor ? Actor->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
						if (!TestNotNull(TEXT("换材质角色"), Component)) return;
						FJsonObject Args, Result;
						Args.SetNumberField(TEXT("slot"), 0);
						Args.SetStringField(TEXT("mode"), Mode);
						Args.SetStringField(TEXT("material"), TEXT("/Ue5MMDTools/Resources/MaterialInstance/M_MMD_Base_Opaque.M_MMD_Base_Opaque"));
						FString Error;
						auto* Before = Component->GetMaterial(0);
						const double Begin = FPlatformTime::Seconds();
						if (!MMDStudio::Execute(TEXT("material.apply"), Args, Result, Error)) { AddError(Error); return; }
						const double Ms = (FPlatformTime::Seconds() - Begin) * 1000.;
						auto* Bound = Component->GetMaterial(0);
						*Original = Before;
						TestTrue(TEXT("替换已生效"), Bound && Bound != Before);
						AddInfo(FString::Printf(TEXT("[MMDPerf] material.apply %s %.3f ms %s"), *Mode, Ms, *GetPathNameSafe(Bound)));
						TestEqual(TEXT("仅保留贴图模式创建实例"), Result.GetArrayField(TEXT("created")).Num(), Mode == TEXT("parent") ? 1 : 0);
					}, .45f));
					ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Original]()
					{
						if (!Original->IsValid()) return;
						AActor* Actor = GEditor->GetSelectedActors()->GetTop<AActor>();
						auto* Component = Actor ? Actor->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
						if (!TestNotNull(TEXT("撤销前角色仍选中"), Component)) return;
						TestTrue(TEXT("换材质后保持新绑定"), Component->GetMaterial(0) != Original->Get());
						GEditor->UndoTransaction();
						TestTrue(TEXT("撤销恢复槽位"), Component->GetMaterial(0) == Original->Get());
					}, .55f));
				}
			}
			for (const bool bToon : {true, false})
			{
				ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel, bToon]()
				{
					const FName Tag = bToon ? TEXT("MMDStudio.Filter.Toon") : TEXT("MMDStudio.Filter.All");
					const auto Filter = FindStudioButton(Panel, Tag);
					if (TestTrue(Tag.ToString(), Filter && Filter->IsEnabled() && Filter->GetVisibility().IsVisible())) Filter->SimulateClick();
				}, .2f));
				WaitForPhotos(false, bToon);
				if (bToon)
				{
					ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([Panel, Capture]() { Capture(Panel, TEXT("toon.png")); }, .3f));
				}
			}
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel]()
			{
				const auto Restore = FindStudioButton(Panel, TEXT("MMDStudio.Restore"));
				TestTrue(TEXT("普通角色隐藏预设恢复按钮"), Restore && !Restore->GetVisibility().IsVisible());
				AActor* Actor = GEditor->GetSelectedActors()->GetTop<AActor>();
				auto* Component = Actor ? Actor->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
				auto* Preset = LoadObject<UMMDStageRenderPreset>(nullptr, TEXT("/Ue5MMDTools/Stages/Presets/DA_Render_CinematicAnime.DA_Render_CinematicAnime"));
				TestTrue(TEXT("应用角色临时风格"), UMMDStageLibrary::ApplyCharacterRenderPreset(Component, Preset));
			}, .1f));
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel]()
			{
				const auto Restore = FindStudioButton(Panel, TEXT("MMDStudio.Restore"));
				AActor* Actor = GEditor->GetSelectedActors()->GetTop<AActor>();
				auto* Component = Actor ? Actor->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
				auto* State = Component ? Component->GetAssetUserData<UMMDStageMaterialState>() : nullptr;
				if (!TestTrue(TEXT("有快照时提供恢复按钮"), State && State->bHasMaterialSnapshot && Restore && Restore->GetVisibility().IsVisible())) return;
				if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioCascadeTest")))
					TestEqual(TEXT("兼容风格保留完整四级"), UMMDShadowMapSubsystem::Get()->GetLastFrameActiveCascadePasses(), 4);
				const auto Original = State->SourceOverrides;
				Restore->SimulateClick();
				TestTrue(TEXT("恢复预设前的全部材质覆盖"), Component->OverrideMaterials == Original && !Component->GetAssetUserData<UMMDStageMaterialState>());
				FJsonObject Args, Result;
				FString Error;
				TestFalse(TEXT("没有快照时拒绝重复恢复"), MMDStudio::Execute(TEXT("material.restore"), Args, Result, Error));
				// 模拟原网格已卸载，第二个槽已被用户单独修改。
				if (!TestTrue(TEXT("测试角色至少有两个槽"), Component->GetNumMaterials() >= 2)) return;
				auto* Old = NewObject<UMMDStageMaterialState>(Component, NAME_None, RF_Transient);
				Old->bHasMaterialSnapshot = true;
				Old->AppliedMaterials.Add(Component->GetMaterial(1));
				auto* Manual = Component->GetMaterial(0);
				Component->AddAssetUserData(Old);
				Component->SetMaterial(0, Old->AppliedMaterials[0]);
				Component->SetMaterial(1, Manual);
				TestTrue(TEXT("异网格清理成功"), MMDStudio::Execute(TEXT("material.restore"), Args, Result, Error) && Result.GetBoolField(TEXT("cleared_stale_preset")));
				TestTrue(TEXT("只清理旧预设占用的槽"), Component->OverrideMaterials.Num() >= 2 && !Component->OverrideMaterials[0]
					&& Component->OverrideMaterials[1] == Manual && !Component->GetAssetUserData<UMMDStageMaterialState>());
				Component->OverrideMaterials = Original;
				Component->MarkRenderStateDirty();
			}, .65f));
		}
		if (Index == 2 && FParse::Param(FCommandLine::Get(), TEXT("MMDStudioClickTest")))
		{
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel]()
			{
				if (const auto Button = FindStudioButton(Panel, TEXT("MMDStudio.Preview"))) Button->SimulateClick();
				const AActor* Target = GEditor->GetSelectedActors()->GetTop<AActor>();
				TestTrue(TEXT("切页前处于试播状态"), Target && Target->IsTemporarilyHiddenInEditor());
			}, .2f));
		}
	}
	if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioClickTest")))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this]()
		{
			FJsonObject Args, Result;
			FString Error;
			TestTrue(TEXT("先取景后新建序列"), MMDStudio::Execute(TEXT("sequence.create"), Args, Result, Error));
		}, .3f));
		ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel]()
		{
			auto* Sequence = ULevelSequenceEditorBlueprintLibrary::GetCurrentLevelSequence();
			const auto Button = FindStudioButton(Panel, TEXT("MMDStudio.BindCamera"));
			if (!TestTrue(TEXT("输出页提供工作台相机"), Sequence && Button && Button->GetVisibility().IsVisible()
				&& !Button->GetCachedGeometry().GetLocalSize().IsNearlyZero())) return;
			AActor* Target = GEditor->GetSelectedActors()->GetTop<AActor>();
			Button->SimulateClick();
			const auto* Track = Sequence->GetMovieScene()->GetCameraCutTrack();
			TestTrue(TEXT("不切换角色选择也能绑定工作台相机"), Target && Target->IsSelected() && !Target->IsA<ACameraActor>() && Track && Track->GetAllSections().Num() == 1);
		}, .8f));
	}
	ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([Window](){ Window->RequestDestroyWindow(); }));
	return true;
}
#endif
