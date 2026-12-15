#include "Studio/MMDStudioService.h"
#include "Studio/MMDStudioViewport.h"
#include "LevelEditorViewport.h"
#include "Studio/MMDStudioFileDrop.h"
#include "Studio/MMDStudioMaterials.h"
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
static TWeakPtr<FStudioViewport> ActivePreview;

TSharedPtr<FStudioViewport> CurrentViewportPreview() { return ActivePreview.Pin(); }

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
			Preview = FSceneViewExtensions::NewExtension<FStudioViewport>();
			ActivePreview = Preview;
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
			+ SVerticalBox::Slot().AutoHeight().Padding(10,4)
			[SNew(SHorizontalBox)
				.Visibility_Lambda([] {return VisiblePage() == EPage::Output ? EVisibility::Collapsed : EVisibility::Visible;})
				+ SHorizontalBox::Slot().FillWidth(1)
				[SNew(SCheckBox).Tag(TEXT("MMDStudio.Lightweight"))
					.IsChecked_Lambda([this]{ return Preview && Preview->bLightweight ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
					.OnCheckStateChanged_Lambda([this](ECheckBoxState State){
						if (Preview) Preview->bLightweight = State == ECheckBoxState::Checked;
						if (GCurrentLevelEditingViewportClient) GCurrentLevelEditingViewportClient->Invalidate(false, false);
					})
					.ToolTipText(FText::FromString(TEXT("仅当前关卡的光照透视视口。降低大视口内部分辨率和经典阴影采样，暂停 Lumen、光追、体积雾、景深和运动模糊。切到输出页恢复。")))
					[SNew(STextBlock).Text(NSLOCTEXT("MMDStudio","Lightweight","轻量预览"))]]
				+ SHorizontalBox::Slot().AutoWidth()
				[SNew(SButton).Tag(TEXT("MMDStudio.Measure"))
					.ToolTipText(FText::FromString(TEXT("点击后持续转动光照透视视口 10 秒，可同时换材质。95% 的帧间隔在所示时间以内，越低越好。详见输出日志 [MMDPerf]。")))
					.Text_Lambda([this]{ return FText::FromString(MeasureLabel); })
					.OnClicked_Lambda([this]{
						if (Preview) Preview->StartMeasurement();
						MeasureLabel = TEXT("采样中…");
						return FReply::Handled();
					})]]
			+ SVerticalBox::Slot().AutoHeight().Padding(10,6)
			[SNew(SCheckBox).IsChecked_Lambda([]{return IsListening() ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;})
				.OnCheckStateChanged_Lambda([this](ECheckBoxState State){ if (!Listen(State == ECheckBoxState::Checked)) SetStatus(TEXT("无法在 Saved 下创建会话。")); })
				.ToolTipText(FText::FromString(TEXT("允许能写入此工程 Saved 的本机 CLI / MCP 修改关卡和制作资产。关闭开关或退出编辑器后停止。")))
				[SNew(STextBlock).Text(NSLOCTEXT("MMDStudio","EnableLive","允许本机 AI 编辑  ·  CLI / MCP"))]]];
	}

private:
	TSharedPtr<FStudioViewport> Preview;
	FString MeasureLabel = TEXT("测帧耗时");
	virtual void Tick(const FGeometry& Geometry, double Time, float DeltaTime) override
	{
		SCompoundWidget::Tick(Geometry, Time, DeltaTime);
		if (Preview) Preview->FinishMeasurement(MeasureLabel);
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
		if (!Key.IsEmpty()) Args.SetStringField(Key, Value);
		if (Action == TEXT("camera.frame"))
		{
			Args.SetBoolField(TEXT("keep_selection"), true);
			if (InLevel(Camera)) Args.SetStringField(TEXT("camera"), Camera->GetPathName());
		}
		if (Action == TEXT("light.rig") && Lights.Num() == 3)
		{
			TArray<TSharedPtr<FJsonValue>> Paths;
			for (auto Light : Lights) if (InLevel(Light)) Paths.Add(MakeShared<FJsonValueString>(Light->GetPathName()));
			if (Paths.Num() == 3) Args.SetArrayField(TEXT("reuse"), Paths);
			else if (!Paths.IsEmpty()) { SetStatus(TEXT("原灯组不完整，请先还原或移除其余灯光。")); return; }
		}
		AActor* Subject = HasSubject() ? Selected() : nullptr;
		if (!Execute(Action, Args, Result, Message)) { SetStatus(Message); return; }
		if (Action == TEXT("camera.frame"))
		{
			const FString Path = Result.GetStringField(TEXT("actor"));
			Camera = FindObject<AActor>(nullptr, *Path);
			FJsonObject View, Feedback;
			View.SetStringField(TEXT("actor"), Path);
			FString Note;
			if (!Execute(TEXT("viewport.look"), View, Feedback, Note)) Message = Note;
			else Message = TEXT("镜头已对准角色。");
			if (const auto* Sequence = ULevelSequenceEditorBlueprintLibrary::GetCurrentLevelSequence())
			{
				const auto* Track = Sequence->GetMovieScene()->GetCameraCutTrack();
				if (!Track || Track->GetAllSections().IsEmpty())
					Message += Execute(TEXT("sequence.camera"), View, Feedback, Note) ? TEXT("已绑定当前序列。") : Note;
				else Message += TEXT("保留原有切镜。");
			}
		}
		else if (Action == TEXT("light.rig"))
		{
			Lights.Reset();
			for (const auto& Item : Result.GetArrayField(TEXT("lights")))
				Lights.Add(FindObject<AActor>(nullptr, *Item->AsObject()->GetStringField(TEXT("actor"))));
			Message = TEXT("灯光已更新。在大纲的 MMD 文件夹中可单独调整。");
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
		const auto Cameras = Row(Main, TEXT("镜头"));
		for (bool bPortrait : {false,true})
			Button(Cameras,bPortrait ? TEXT("半身") : TEXT("全身"),TEXT("camera.frame"),TEXT("shot"),bPortrait ? TEXT("portrait") : TEXT("full"),TEXT("创建或调整本次工作台相机。序列无切镜时自动绑定。"));
		const auto LightsRow = Row(Main, TEXT("灯光"));
		for (bool bWarm : {false,true})
			Button(LightsRow,bWarm ? TEXT("夕阳") : TEXT("柔光"),TEXT("light.rig"),TEXT("preset"),bWarm ? TEXT("sunset") : TEXT("portrait"),TEXT("创建或更新本次工作台三点灯组，保留关卡原有灯光。"));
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
