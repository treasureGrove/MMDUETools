#if WITH_DEV_AUTOMATION_TESTS
#include "Studio/MMDStudioService.h"
#include "Studio/MMDStudioMaterialPortrait.h"
#include "CineCameraActor.h"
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
		int32 Photos = 0;
		TSharedPtr<IToolTip> Eye;
		TSharedPtr<SComboButton> Picker;

		void Find(TSharedRef<SWidget> Widget)
		{
			if (Widget->GetType() == TEXT("SComboButton") && Widget->GetTag() == TEXT("MMDStudio.PartPicker"))
				Picker = StaticCastSharedRef<SComboButton>(Widget);
			auto* Children = Widget->GetChildren();
			if (Widget->GetType() == TEXT("SMaterialPortrait"))
			{
				// 只有真实角色照片才算完成，排除编译提示和资产缩略图。
				if (Children->Num() == 1 && Children->GetChildAt(0)->GetType() == TEXT("SMaterialPhoto"))
				{
					++Photos;
					if (StaticCastSharedRef<MMDStudioMaterials::SMaterialPortrait>(Widget)->GetAsset().AssetName == TEXT("M_MMD_Eye"))
						Eye = Widget->GetToolTip();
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
	if (!FParse::Param(FCommandLine::Get(), TEXT("MMDStudioCapture"))) return true;
	IFileManager::Get().MakeDirectory(*Dir, true);
	const auto Window = SNew(SWindow).Title(FText::FromString(TEXT("MMD Studio"))).AutoCenter(EAutoCenter::None)
		.ScreenPosition(FVector2D(12,12)).ClientSize(FVector2D(420, 680)).MinHeight(680.f)[Panel];
	ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([Window](){ FSlateApplication::Get().AddWindow(Window); }));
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
	const auto WaitForPhotos = [this, Panel]()
	{
		ADD_LATENT_AUTOMATION_COMMAND(FUntilCommand([Panel]()
		{
			FStudioPortraits Tiles;
			Tiles.Find(Panel);
			return Tiles.Photos == 8;
		}, [this](){ AddError(TEXT("等待 8 张常用材质角色实拍超时")); return true; }, 120.f));
	};
	for (int32 Index = 0; Index < 4; ++Index)
	{
		ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([Pages, Index](){ Pages->SetActiveWidgetIndex(Index); }));
		const bool bPortraitTest = Index == 1 && FParse::Param(FCommandLine::Get(), TEXT("MMDStudioPortraitTest"));
		if (bPortraitTest) WaitForPhotos();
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
		}, Index == 1 && !bPortraitTest ? 4.f : 1.f));
		if (bPortraitTest)
		{
			const auto Compare = SNew(SWindow).SizingRule(ESizingRule::Autosized).CreateTitleBar(false);
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Panel, Compare]()
			{
				FStudioPortraits Tiles;
				Tiles.Find(Panel);
				if (!TestTrue(TEXT("眼睛预览有放大对照"), Tiles.Eye.IsValid())) return;
				Compare->SetContent(Tiles.Eye->AsWidget());
				FSlateApplication::Get().AddWindow(Compare);
			}));
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([Compare, Capture]()
			{
				if (!Compare->GetNativeWindow()) return;
				Capture(Compare->GetContent(), TEXT("compare.png"));
				Compare->RequestDestroyWindow();
			}, .3f));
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
				FStudioPortraits Reset;
				Reset.Find(Panel);
				TestEqual(TEXT("选槽后重新取景"), Reset.Photos, 0);
			}, .2f));
			WaitForPhotos();
			ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([Panel, Capture]() { Capture(Panel, TEXT("selected.png")); }, .3f));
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
