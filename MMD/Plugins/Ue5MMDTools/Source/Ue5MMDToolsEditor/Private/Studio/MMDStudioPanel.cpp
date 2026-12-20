#include "Studio/MMDStudioService.h"
#include "Studio/MMDStudioViewport.h"
#include "Studio/MMDStudioFileDrop.h"
#include "Studio/MMDStudioMaterials.h"
#include "Studio/MMDStudioLooks.h"
#include "Studio/MMDStudioPhysics.h"
#include "Studio/MMDStudioProduction.h"
#include "Camera/CameraActor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/Selection.h"
#include "Import/TMMDMeshBuilder.h"
#include "LevelSequence.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "MovieScene.h"
#include "MovieSceneTrack.h"
#include "Styling/AppStyle.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Layout/SExpandableArea.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Text/STextBlock.h"

namespace MMDStudio
{
// 关卡视口按前台工作页响应鼠标，未打开工作台时继续使用原拾取行为。
static TWeakPtr<SWidgetSwitcher> ActivePages;
static TWeakPtr<SDockTab> OwnerTab;

EPage VisiblePage()
{
	const auto Pages = ActivePages.Pin();
	const auto Tab = OwnerTab.Pin();
	if (!Pages || (Tab && !Tab->IsForeground())) return EPage::Hidden;
	return static_cast<EPage>(Pages->GetActiveWidgetIndex());
}

class SStudioPanel final : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SStudioPanel) {}
		SLATE_ARGUMENT(TSharedPtr<SDockTab>, Owner)
	SLATE_END_ARGS()
	void Construct(const FArguments& Args)
	{
		const auto Tabs = SNew(SHorizontalBox);
		const auto Pages = SNew(SWidgetSwitcher);
		if (Args._Owner || !OwnerTab.IsValid())
		{
			OwnerTab = Args._Owner;
			ActivePages = Pages;
		}
		const auto AddPage = [&](const FText& Title, TSharedRef<SWidget> Page)
		{
			const int32 Index = Pages->GetNumWidgets();
			Pages->AddSlot()[Page];
			Tabs->AddSlot().FillWidth(1).Padding(1)[SNew(SCheckBox).Style(FAppStyle::Get(), "ToggleButtonCheckbox")
				.IsChecked_Lambda([Pages,Index](){ return Pages->GetActiveWidgetIndex() == Index ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
				.OnCheckStateChanged_Lambda([Pages,Index](ECheckBoxState){ Pages->SetActiveWidgetIndex(Index); })
				[SNew(STextBlock).Text(Title).Justification(ETextJustify::Center).Margin(FMargin(3,5))]];
		};
		AddPage(NSLOCTEXT("MMDStudio","Scene","场景"), MakeScene());
		AddPage(NSLOCTEXT("MMDStudio","Materials","材质"), MMDStudioMaterials::MakePanel());
		AddPage(NSLOCTEXT("MMDStudio","Physics","物理"), MMDStudioPhysics::MakePanel());
		AddPage(NSLOCTEXT("MMDStudio","Sequence","输出"), MMDStudioProduction::MakePanel(
			TAttribute<ACameraActor*>::CreateSP(this, &SStudioPanel::StudioCamera)));
		ChildSlot[SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(9,9,9,12)[Tabs]
			+ SVerticalBox::Slot().FillHeight(1)[Pages]
			+ SVerticalBox::Slot().AutoHeight().Padding(10,6)
			[SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
				[SNew(SCheckBox).IsChecked_Lambda([]{return IsListening() ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;})
					.OnCheckStateChanged_Lambda([this](ECheckBoxState State){ if (!Listen(State == ECheckBoxState::Checked)) SetStatus(TEXT("无法在 Saved 下创建会话。")); })
					.ToolTipText(FText::FromString(TEXT("允许能写入此工程 Saved 的本机 CLI / MCP 修改关卡和制作资产。关闭开关或退出编辑器后停止。")))
					[SNew(STextBlock).AutoWrapText(true).Text(NSLOCTEXT("MMDStudio","EnableLive","允许本机 AI 编辑  ·  CLI / MCP"))]]
				+ SHorizontalBox::Slot().AutoWidth().Padding(6,0,0,0)
				[SNew(SButton).Tag(TEXT("MMDStudio.Measure"))
					.Visibility_Lambda([] {return VisiblePage() == EPage::Output ? EVisibility::Collapsed : EVisibility::Visible;})
					.IsEnabled_Lambda([this]{ return !Measurement; })
					.ToolTipText(FText::FromString(TEXT("点击后持续转动光照透视视口 10 秒，可同时换材质。95% 的帧间隔在所示时间以内，越低越好。详见输出日志 [MMDPerf]。")))
					.Text_Lambda([this]{ return FText::FromString(MeasureLabel); })
					.OnClicked_Lambda([this]{
						Measurement = FSceneViewExtensions::NewExtension<FStudioViewportMeasurement>();
						MeasureLabel = TEXT("采样中…");
						RegisterActiveTimer(FStudioViewportMeasurement::Duration, FWidgetActiveTimerDelegate::CreateSP(this, &SStudioPanel::FinishMeasurement));
						return FReply::Handled();
					})]]];
	}

private:
	TSharedPtr<FStudioViewportMeasurement> Measurement;
	FString MeasureLabel = TEXT("测帧耗时");
	EActiveTimerReturnType FinishMeasurement(double, float)
	{
		MeasureLabel = Measurement->Report();
		Measurement.Reset();
		return EActiveTimerReturnType::Stop;
	}

	TSharedPtr<STextBlock> Status;
	TWeakObjectPtr<AActor> Camera;
	TArray<TWeakObjectPtr<AActor>> Lights;

	static AActor* Selected()
	{
		return GEditor && GEditor->GetSelectedActorCount() == 1 ? GEditor->GetSelectedActors()->GetTop<AActor>() : nullptr;
	}
	static bool HasSubject()
	{
		AActor* Actor = Selected();
		return IsValid(Actor) && Actor->FindComponentByClass<USkeletalMeshComponent>() != nullptr;
	}
	static bool InLevel(TWeakObjectPtr<AActor> Actor)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		return Actor.IsValid() && World && Actor->GetLevel() == World->GetCurrentLevel();
	}
	ACameraActor* StudioCamera() const { return InLevel(Camera) ? Cast<ACameraActor>(Camera.Get()) : nullptr; }
	void SetStatus(const FString& Message) { Status->SetText(FText::FromString(Message)); }

	void Run(const FString& Action, const FString& Key, const FString& Value)
	{
		FJsonObject Args, Result;
		FString Message;
		const bool bStudio = Action == TEXT("scene.studio");
		const bool bFrame = Action == TEXT("camera.frame");
		const bool bRig = Action == TEXT("light.rig");
		if (!Key.IsEmpty()) Args.SetStringField(Key, Value);
		if (bFrame || bRig) Args.SetBoolField(TEXT("reuse_level"), true);
		if (bFrame || bStudio)
		{
			Args.SetBoolField(TEXT("keep_selection"), true);
			if (InLevel(Camera)) Args.SetStringField(TEXT("camera"), Camera->GetPathName());
		}
		if ((bRig || bStudio) && Lights.Num() == 3)
		{
			TArray<TSharedPtr<FJsonValue>> Paths;
			for (auto Light : Lights) if (InLevel(Light)) Paths.Add(MakeShared<FJsonValueString>(Light->GetPathName()));
			if (Paths.Num() == 3) Args.SetArrayField(TEXT("reuse"), Paths);
			else if (!Paths.IsEmpty()) { SetStatus(TEXT("原灯组不完整，请先还原或移除其余灯光。")); return; }
		}
		AActor* Subject = HasSubject() ? Selected() : nullptr;
		if (!Execute(Action, Args, Result, Message)) { SetStatus(Message); return; }
		if (bRig || bStudio)
		{
			Lights.Reset();
			for (const auto& Item : Result.GetArrayField(TEXT("lights")))
				Lights.Add(FindObject<AActor>(nullptr, *Item->AsObject()->GetStringField(TEXT("actor"))));
		}
		if (bFrame || bStudio)
		{
			const FString Path = Result.GetStringField(TEXT("actor"));
			Camera = FindObject<AActor>(nullptr, *Path);
			FJsonObject View, Feedback;
			View.SetStringField(TEXT("actor"), Path);
			FString Note;
			if (!Execute(TEXT("viewport.look"), View, Feedback, Note)) Message = Note;
			else if (bStudio)
			{
				Message = Result.GetBoolField(TEXT("styled")) ? TEXT("已布置棚拍和赛璐璐材质。") : TEXT("已布置棚拍，保留角色材质。");
				if (Result.HasField(TEXT("binding"))) Message += TEXT("已绑定当前序列。");
				Message += TEXT("Ctrl+Z 撤销。");
			}
			else Message = TEXT("镜头已对准角色。");
			if (const auto* Sequence = ULevelSequenceEditorBlueprintLibrary::GetCurrentLevelSequence(); !bStudio && Sequence)
			{
				const auto* Track = Sequence->GetMovieScene()->GetCameraCutTrack();
				if (!Track || Track->GetAllSections().IsEmpty())
					Message += Execute(TEXT("sequence.camera"), View, Feedback, Note) ? TEXT("已绑定当前序列。") : Note;
				else Message += TEXT("保留原有切镜。");
			}
		}
		else if (bRig)
		{
			Message = Value == TEXT("studio") ? TEXT("已布置棚拍灯与无缝纸。切换灯组会收起背景。")
				: TEXT("灯光已更新。在大纲的 MMD 文件夹中可单独调整。");
		}
		else if (Action == TEXT("actor.spawn"))
		{
			Message = TEXT("已添加舞台 · ") + Result.GetStringField(TEXT("label"));
			if (IsValid(Subject)) { GEditor->SelectNone(false,true); GEditor->SelectActor(Subject,true,true); }
		}
		else if (Action == TEXT("viewport.capture")) Message = Result.GetStringField(TEXT("image"));
		else Message = TEXT("已对齐选中相机。");
		SetStatus(Message);
	}

	TSharedRef<SWidget> MakeScene()
	{
		const auto Box = SNew(SVerticalBox);
		Box->AddSlot().AutoHeight()[MMDStudioFileDrop::MakePanel()];
		Box->AddSlot().AutoHeight().Padding(0,6,0,0)[SNew(SExpandableArea).InitiallyCollapsed(true)
			.HeaderContent()[SNew(STextBlock).Text(NSLOCTEXT("MMDStudio", "ImportOptions", "PMX 导入设置"))]
			.BodyContent()[SNew(SCheckBox).Tag(TEXT("MMDStudio.ClassicImport"))
				.IsChecked_Lambda([]{ return TMMDMeshBuilder::IsUseStandardMaterials() ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
				.OnCheckStateChanged_Lambda([](ECheckBoxState State){ TMMDMeshBuilder::SetUseStandardMaterials(State == ECheckBoxState::Checked); })
				.ToolTipText(NSLOCTEXT("MMDStudio", "ClassicImportTip", "取消后使用旧版分部位材质。仅影响本次编辑器会话中新导入的模型。"))
				[SNew(STextBlock).Text(NSLOCTEXT("MMDStudio", "ClassicImport", "导入时使用 MMD 经典材质"))]]];
		Box->AddSlot().AutoHeight().Padding(0,12,0,4)[SNew(STextBlock).AutoWrapText(true).Text_Lambda([]{
			const AActor* Actor = Selected();
			if (!IsValid(Actor)) return FText::FromString(TEXT("也可以在关卡中选中已有角色。"));
			return FText::FromString((HasSubject() ? TEXT("当前角色   ") : TEXT("已选中   ")) + Actor->GetActorLabel());
		})];
		const auto Row = [](TSharedRef<SVerticalBox> Parent, const TCHAR* Label)
		{
			const auto Options = SNew(SWrapBox).UseAllottedSize(true);
			Parent->AddSlot().AutoHeight().Padding(0,6)[SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().Padding(0,7,12,0)[SNew(STextBlock).Text(FText::FromString(Label))]
				+ SHorizontalBox::Slot().FillWidth(1)[Options]];
			return Options;
		};
		const auto Button = [this](TSharedRef<SWrapBox> Buttons, const FString& Label, const FString& Action, const FString& Key, const FString& Value, const TCHAR* Tip)
		{
			Buttons->AddSlot().Padding(0,2,6,2)[SNew(SButton).Tag(FName(*(Action + TEXT(".") + Value))).ContentPadding(FMargin(10,5)).Text(FText::FromString(Label))
				.ToolTipText(FText::FromString(Tip)).OnClicked_Lambda([this,Action,Key,Value](){ Run(Action,Key,Value); return FReply::Handled(); })];
		};
		const auto Main = SNew(SVerticalBox).Visibility_Lambda([]{return HasSubject() ? EVisibility::Visible : EVisibility::Collapsed;});
		Box->AddSlot().AutoHeight()[Main];
		Main->AddSlot().AutoHeight().Padding(0,4,0,3)
			[SNew(SButton).Tag(TEXT("scene.studio")).HAlign(HAlign_Center).ContentPadding(FMargin(4,8))
				.ButtonColorAndOpacity(FLinearColor(.08f,2.5f,7.f))
				.Text(NSLOCTEXT("MMDStudio","StudioShot","一键试拍   ·   全身镜头 + 棚拍灯光"))
				.ToolTipText(NSLOCTEXT("MMDStudio","StudioShotHint","自动构图并放置三点灯、无缝纸。首次默认赛璐璐、清昼和 Lumen。保留已有角色材质覆盖、工作台调色、光照档位及序列切镜。Ctrl+Z 整体撤销。"))
				.OnClicked_Lambda([this](){ Run(TEXT("scene.studio"), {}, {}); return FReply::Handled(); })];
		const auto Cameras = Row(Main, TEXT("镜头"));
		for (bool bPortrait : {false,true})
			Button(Cameras,bPortrait ? TEXT("半身") : TEXT("全身"),TEXT("camera.frame"),TEXT("shot"),bPortrait ? TEXT("portrait") : TEXT("full"),TEXT("创建或调整本次工作台相机。序列无切镜时自动绑定。"));
		const auto LightsRow = Row(Main, TEXT("灯光"));
		Button(LightsRow,TEXT("棚拍"),TEXT("light.rig"),TEXT("preset"),TEXT("studio"),TEXT("为角色布置三点灯与无缝背景纸。兼容已有灯光，切回柔光或夕阳时收起背景。"));
		for (bool bWarm : {false,true})
			Button(LightsRow,bWarm ? TEXT("夕阳") : TEXT("柔光"),TEXT("light.rig"),TEXT("preset"),bWarm ? TEXT("sunset") : TEXT("portrait"),TEXT("创建或更新本次工作台三点灯组，保留关卡原有灯光。"));
		Box->AddSlot().AutoHeight().Padding(0,10,0,0)[MMDStudioLooks::MakePanel()];
		const auto Extras = SNew(SVerticalBox);
		const auto Stages = Row(Extras, TEXT("舞台"));
		const auto Stage = [&](const TCHAR* Label, const FString& Id){ Button(Stages, Label, TEXT("actor.spawn"), TEXT("asset"), TEXT("/Ue5MMDTools/Stages/Presets/DA_Render_") + Id + TEXT(".DA_Render_") + Id, TEXT("在场景原点添加舞台")); };
		Stage(TEXT("霓虹"), TEXT("NeonConcert")); Stage(TEXT("镜庭"), TEXT("MoonMirror")); Stage(TEXT("樱庭"), TEXT("SakuraTheater"));
		const auto View = Row(Extras, TEXT("视口"));
		Button(View,TEXT("对齐相机"),TEXT("viewport.look"),TEXT(""),TEXT(""),TEXT("先在关卡中选择相机"));
		Button(View,TEXT("截图"),TEXT("viewport.capture"),TEXT(""),TEXT(""),TEXT("保存关卡视口为 PNG"));
		Box->AddSlot().AutoHeight().Padding(0,12)[SNew(SExpandableArea).InitiallyCollapsed(true)
			.HeaderContent()[SNew(STextBlock).Text(FText::FromString(TEXT("舞台与截图")))]
			.BodyContent()[Extras]];
		Box->AddSlot().AutoHeight()[SAssignNew(Status,STextBlock).AutoWrapText(true)];
		return SNew(SScrollBox) + SScrollBox::Slot().Padding(12,0)[Box];
	}
};
TSharedRef<SWidget> MakePanel(const TSharedPtr<SDockTab>& Owner) { return SNew(SStudioPanel).Owner(Owner); }
}
