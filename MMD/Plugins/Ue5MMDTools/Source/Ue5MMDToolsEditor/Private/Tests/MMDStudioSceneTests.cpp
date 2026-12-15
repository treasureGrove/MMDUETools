#if WITH_DEV_AUTOMATION_TESTS
#include "Studio/MMDStudioService.h"
#include "Studio/MMDStudioFrameStats.h"
#include "Studio/MMDStudioViewport.h"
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
	const auto Window = SNew(SWindow).Title(FText::FromString(TEXT("MMD Studio"))).AutoCenter(EAutoCenter::None)
		.ScreenPosition(FVector2D(12,12)).ClientSize(FVector2D(420, 680)).MinHeight(680.f)[Panel];
	ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([Window](){ FSlateApplication::Get().AddWindow(Window); }));
	if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioPerf")))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel]()
		{
			const auto Shot = FindStudioButton(Panel, TEXT("camera.frame.portrait"));
			if (TestTrue(TEXT("半身取景"), Shot.IsValid())) Shot->SimulateClick();
		}, .5f));
		struct FSample
		{
			int32 Frame = 0;
			double Last = 0;
			FRotator Rotation;
			MMDStudio::FFrameStats Times;
			bool bFixed = false, bOriginal = false;
			void Restore()
			{
				if (!Frame) return;
				if (auto Preview = MMDStudio::CurrentViewportPreview()) Preview->bLightweight = bOriginal;
				if (auto* Client = GCurrentLevelEditingViewportClient)
				{
					Client->SetViewRotation(Rotation);
					if (bFixed && Client->Viewport && Client->Viewport->AsSceneViewport()) Client->Viewport->AsSceneViewport()->SetFixedViewportSize(0, 0);
					Client->Invalidate(false, false);
				}
			}
		};
		const bool bCompare = FParse::Param(FCommandLine::Get(), TEXT("MMDStudio1080"));
		if (bCompare)
		{
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel]()
			{
				const auto Measure = FindStudioButton(Panel, TEXT("MMDStudio.Measure"));
				if (TestTrue(TEXT("从工作台启动十秒采样"), Measure.IsValid())) Measure->SimulateClick();
			}));
		}
		for (int32 Pass = 0; Pass < (bCompare ? 3 : 1); ++Pass)
		{
			const auto Sample = MakeShared<FSample>();
			ADD_LATENT_AUTOMATION_COMMAND(FUntilCommand([this, Sample, Pass, bCompare]()
			{
				auto* Client = GCurrentLevelEditingViewportClient;
				auto Preview = MMDStudio::CurrentViewportPreview();
				if (!Client || !Client->Viewport || !Client->IsPerspective() || !Preview)
				{ AddError(TEXT("无可用视口")); Sample->Restore(); return true; }
				const bool bLight = Pass == 1;
				const int32 Frame = Sample->Frame++;
				if (Frame == 0)
				{
					Sample->Rotation = Client->GetViewRotation();
					Sample->bOriginal = Preview->bLightweight;
					Preview->bLightweight = bLight;
					auto* Scene = Client->Viewport->AsSceneViewport();
					if (bCompare && Scene && !Scene->HasFixedSize())
					{
						Scene->SetFixedViewportSize(1920, 1080);
						Sample->bFixed = true;
					}
				}
				const double Now = FPlatformTime::Seconds();
				if (Frame >= 120) Sample->Times.Record(Now - Sample->Last);
				Sample->Last = Now;
				FRotator View = Sample->Rotation;
				View.Yaw += 6.0 * FMath::Sin(Frame * UE_DOUBLE_PI / 60.0);
				Client->SetViewRotation(View);
				Client->Invalidate(false, false);
				if (Frame < 299) return false;
				Client->SetViewRotation(Sample->Rotation);
				TestEqual(TEXT("只在轻量档改动当前帧"), Preview->LastPreviewFrame + 1 >= GFrameCounter, bLight);
				if (bLight) TestTrue(TEXT("轻量档限制内部像素数"), Preview->LastFraction > 0.f && Preview->LastFraction <= .667f);
				if (bCompare) TestEqual(TEXT("1080p 关卡视口"), Client->Viewport->GetSizeXY(), FIntPoint(1920,1080));
				if (const auto* Shadows = UMMDShadowMapSubsystem::Get()) AddInfo(FString::Printf(TEXT("[MMDPerf] cascades=%d"), Shadows->GetLastFrameActiveCascadePasses()));
				const float Fraction = bLight ? Preview->LastFraction : (Client->IsPreviewingScreenPercentage() ? Client->GetPreviewScreenPercentage() * .01f : Client->GetDefaultPrimaryResolutionFractionTarget());
				AddInfo(FString::Printf(TEXT("[MMDPerf] pass=%d viewport=%s fraction=%.3f %s"), Pass, *Client->Viewport->GetSizeXY().ToString(), Fraction, *Sample->Times.Report()));
				if (bCompare && FParse::Param(FCommandLine::Get(), TEXT("MMDStudioClassicTest")))
				{
					// 读回仅限离屏测试且在采样结束后进行，工作台测速不等待 GPU。
					const auto* Lights = UMMDAnimeLightDataSubsystem::Get();
					auto* Target = Lights ? Lights->GetLightDataRenderTarget() : nullptr;
					auto* Resource = Target ? Target->GameThread_GetRenderTargetResource() : nullptr;
					TArray<FLinearColor> Metadata;
					if (TestTrue(TEXT("读回经典材质光照元数据"), Resource && Resource->ReadLinearColorPixels(
						Metadata, FReadSurfaceDataFlags(RCM_MinMax, CubeFace_MAX), FIntRect(18, 1, 19, 2)) && Metadata.Num() == 1))
					{
						TestEqual(TEXT("元数据有效"), Metadata[0].A, 1.f);
						TestEqual(TEXT("仅轻量预览切换到低档 PCF"), Metadata[0].G, bLight ? 1.f : 0.f);
						TestTrue(TEXT("不更改全局阴影设置"), Lights->GetShadowFilterQuality() == EMMDShadowFilterQuality::High);
						AddInfo(FString::Printf(TEXT("[MMDPerf] lightData=%s"), *Metadata[0].ToString()));
					}
				}
				if (Pass == 0)
				{
					AActor* Actor = GEditor->GetSelectedActors()->GetTop<AActor>();
					auto* Mesh = Actor ? Actor->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
					if (TestNotNull(TEXT("测速角色"), Mesh))
					{
						const double Begin = FPlatformTime::Seconds();
						for (int32 Index = 0; Index < 200; ++Index) UMMDHeadBoneSubsystem::UpdateComponentHeadFrame(Mesh);
						AddInfo(FString::Printf(TEXT("[MMDPerf] head=%.4f ms/update"), 5.0 * (FPlatformTime::Seconds() - Begin)));
					}
				}
				FJsonObject Args, Result;
				FString Error;
				if (MMDStudio::Execute(TEXT("viewport.capture"), Args, Result, Error)) AddInfo(TEXT("[MMDPerf] ") + Result.GetStringField(TEXT("image")));
				else AddError(Error);
				Sample->Restore();
				return true;
			}, [this, Sample](){ Sample->Restore(); AddError(TEXT("视口采样超时")); return true; }, 90.f));
		}
		if (bCompare)
		{
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([Pages]() { Pages->SetActiveWidgetIndex(3); }));
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Pages]()
			{
				if (const auto Preview = MMDStudio::CurrentViewportPreview())
				{
					TGuardValue<bool> Light(Preview->bLightweight, true);
					if (auto* Client = GCurrentLevelEditingViewportClient)
						TestFalse(TEXT("输出页跳过轻量预览"), Preview->IsActiveThisFrame_Internal(FSceneViewExtensionContext(Client->Viewport)));
				}
				Pages->SetActiveWidgetIndex(0);
			}, .2f));
		}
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
			const int32 Expected = bToon ? 2 : 8;
			if (Tiles.Count != Expected || Tiles.Photos.Num() != Expected) return false;
			const int32 ExpectedComparisons = bSphereTest || bToon ? 0 : (bHovered ? 2 : 1);
			if (Tiles.Comparisons.Num() < ExpectedComparisons) return false;
			TestEqual(TEXT("悬停角色对照数量"), Tiles.Comparisons.Num(), ExpectedComparisons);
			TestEqual(TEXT("材质球实拍数量"), Tiles.Spheres.Num(), bSphereTest || bToon ? Expected : Expected - 1);
			if (bToon)
			{
				TestTrue(TEXT("卡通分类只含柔和卡通和通用动画"), Tiles.Photos.Contains(TEXT("M_MMD_ReferenceToon"))
					&& Tiles.Photos.Contains(TEXT("M_MMD_UniversalAnimeToon")));
			}
			else if (!bSphereTest)
			{
				TestTrue(TEXT("脸部材质用角色实拍且有悬停对照"), !Tiles.Spheres.Contains(TEXT("M_MMD_Face"))
					&& Tiles.Comparisons.Contains(TEXT("M_MMD_Face")));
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
				TestEqual(TEXT("选槽不批量拍摄对照"), Tiles.Comparisons.Num(), 1);
				if (!TestTrue(TEXT("可触发材质提示框"), Tiles.Base.IsValid())) return;
				Tiles.Base->OnOpening();
				Tiles.Base->OnClosed();
			}, .3f));
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel]()
			{
				FStudioPortraits Tiles;
				Tiles.Find(Panel);
				TestEqual(TEXT("划过后取消未渲染的对照"), Tiles.Comparisons.Num(), 1);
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
