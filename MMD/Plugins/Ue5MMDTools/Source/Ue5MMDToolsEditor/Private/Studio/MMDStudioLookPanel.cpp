#include "Studio/MMDStudioLooks.h"
#include "Studio/MMDStudioService.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/World.h"
#include "LevelUtils.h"
#include "ScopedTransaction.h"
#include "Styling/AppStyle.h"
#include "Widgets/Colors/SColorBlock.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "MMDStudioLook"
namespace MMDStudioLooks
{
class SLookPanel final : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SLookPanel) {}
	SLATE_END_ARGS()

	void Construct(const FArguments&)
	{
		const auto Lights = SNew(SHorizontalBox);
		const auto Colors = SNew(SHorizontalBox);
		for (const auto& Item : Qualities())
		{
			const FString Id(Item.Id);
			Lights->AddSlot().FillWidth(1).Padding(2, 0)
				[SNew(SButton).Tag(FName(*(TEXT("look.quality.") + Id))).HAlign(HAlign_Center).ContentPadding(FMargin(2,5))
					.Text(FText::FromString(Item.Label)).ToolTipText(FText::FromString(Item.Description))
					.ButtonColorAndOpacity_Lambda([this, Id](){ return Selected(Id == Quality); })
					.OnClicked_Lambda([this, Id]() { return Apply(TEXT("quality"), Id); })];
		}
		for (const auto& Item : Grades())
		{
			const FString Id(Item.Id);
			const auto Strip = SNew(SHorizontalBox);
			for (const FColor Color : Item.Palette)
				Strip->AddSlot().FillWidth(1)[SNew(SColorBlock).Color(FLinearColor::FromSRGBColor(Color)).Size(FVector2D(10, 10))];
			Colors->AddSlot().FillWidth(1).Padding(2, 0)
				[SNew(SButton).Tag(FName(*(TEXT("look.preset.") + Id))).ContentPadding(FMargin(4,4))
					.ToolTipText(FText::FromString(Item.Description))
					.ButtonColorAndOpacity_Lambda([this, Id](){ return Selected(Id == Preset); })
					.OnClicked_Lambda([this, Id]() { return Apply(TEXT("preset"), Id); })
					[SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()[Strip]
						+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0,4,0,0)
							[SNew(STextBlock).Text(FText::FromString(Item.Label))]]];
		}
		ChildSlot
		[SNew(SBorder).BorderImage(FAppStyle::GetBrush("Brushes.Panel")).Padding(FMargin(8,9))
			[SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(2,0,2,7)
					[SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
							[SNew(STextBlock).Font(FAppStyle::GetFontStyle("NormalFontBold")).Text(LOCTEXT("Lighting","全局光照与反射"))]
						+ SHorizontalBox::Slot().FillWidth(1).HAlign(HAlign_Right).VAlign(VAlign_Center)
							[SNew(STextBlock).ColorAndOpacity(FSlateColor::UseSubduedForeground())
								.Text_Lambda([this]() { return LightingHint; })]]
				+ SVerticalBox::Slot().AutoHeight()[Lights]
				+ SVerticalBox::Slot().AutoHeight().Padding(2,11,2,6)
					[SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
							[SNew(STextBlock).Font(FAppStyle::GetFontStyle("NormalFontBold")).Text(LOCTEXT("Color","画面调色"))]
						+ SHorizontalBox::Slot().AutoWidth()
							[SNew(SButton).Tag(TEXT("look.preset.none")).Text(LOCTEXT("Clear","原色"))
								.ToolTipText(LOCTEXT("ClearTip","停用工作台调色。保持光照档位与关卡原有后处理。"))
								.IsEnabled_Lambda([this](){ return Preset != TEXT("none"); })
								.OnClicked_Lambda([this]() { return Apply(TEXT("preset"), TEXT("none")); })]]
				+ SVerticalBox::Slot().AutoHeight()[Colors]
				+ SVerticalBox::Slot().AutoHeight().Padding(2,7,2,0)
					[SNew(SHorizontalBox).IsEnabled_Lambda([this](){ return Preset != TEXT("none"); })
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(STextBlock).Text(LOCTEXT("Strength","强度"))]
						+ SHorizontalBox::Slot().FillWidth(1).Padding(10,0).VAlign(VAlign_Center)
							[SNew(SSlider).Tag(TEXT("look.strength")).StepSize(.01f)
								.Value_Lambda([this]() { return Strength; })
								.OnMouseCaptureBegin(this, &SLookPanel::BeginDrag)
								.OnMouseCaptureEnd(this, &SLookPanel::EndDrag)
								.OnValueChanged(this, &SLookPanel::ChangeStrength)]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
							[SNew(SBox).WidthOverride(40)
								[SNew(STextBlock).Justification(ETextJustify::Right).Text_Lambda([this](){ return FText::AsPercent(Strength); })]]]
				+ SVerticalBox::Slot().AutoHeight()
					[SNew(STextBlock).AutoWrapText(true).ColorAndOpacity(FLinearColor(1,.53f,.28f))
						.Visibility_Lambda([this](){ return Message.IsEmpty() && ReadError.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
						.Text_Lambda([this](){ return FText::FromString(ReadError.IsEmpty() ? Message : ReadError); })]]];
		Refresh();
	}

	virtual void Tick(const FGeometry& Geometry, const double Time, const float Delta) override
	{
		SCompoundWidget::Tick(Geometry, Time, Delta);
		if (Time > NextRead && !Drag && GEditor && !GEditor->IsTransactionActive() && !GEditor->PlayWorld)
		{
			NextRead = Time + .5;
			Refresh();
		}
	}

private:
	static FSlateColor Selected(bool bActive)
	{
		return FSlateColor(bActive ? FLinearColor(.08f,2.5f,7.f) : FLinearColor::White);
	}

	void Read(const FJsonObject& Result)
	{
		Preset = Result.GetStringField(TEXT("preset"));
		Quality = Result.GetStringField(TEXT("quality"));
		Strength = Result.GetNumberField(TEXT("strength"));
		FString Path;
		Volume = Result.TryGetStringField(TEXT("grade_actor"), Path) ? Cast<APostProcessVolume>(FSoftObjectPath(Path).ResolveObject()) : nullptr;
		if (Quality == TEXT("draft")) LightingHint = LOCTEXT("SSR","屏幕空间反射");
		else if (!Result.GetBoolField(TEXT("lumen_allowed"))) LightingHint = LOCTEXT("Blocked","引擎画质限制了 Lumen");
		else if (Quality == TEXT("level")) LightingHint = Result.GetBoolField(TEXT("project_lumen"))
			? LOCTEXT("Project","项目默认 Lumen") : LOCTEXT("Level","使用关卡设置");
		else LightingHint = Quality == TEXT("cinematic") ? LOCTEXT("Fine","Lumen · 高质量") : LOCTEXT("Normal","Lumen · 标准");
	}

	void Refresh()
	{
		FJsonObject Args, Result;
		ReadError.Reset();
		if (MMDStudio::Execute(TEXT("look.status"), Args, Result, ReadError)) Read(Result);
	}

	FReply Apply(const FString& Field, const FString& Id)
	{
		FJsonObject Args, Result;
		Args.SetStringField(Field, Id);
		if (Field == TEXT("preset") && Id != TEXT("none") && Strength <= 0.f) Args.SetNumberField(TEXT("strength"), 1);
		Message.Reset();
		if (MMDStudio::Execute(TEXT("look.apply"), Args, Result, Message)) Read(Result);
		return FReply::Handled();
	}

	void BeginDrag()
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!Volume.IsValid() || !World || GEditor->IsTransactionActive() || GEditor->PlayWorld ||
			!Volume->IsEditable() || FLevelUtils::IsLevelLocked(Volume->GetLevel()) ||
			Volume->GetLevel() != World->GetCurrentLevel()) return;
		Message.Reset();
		Drag = MakeUnique<FScopedTransaction>(LOCTEXT("Weight","MMD Studio · 调色强度"));
		Volume->Modify();
	}

	void ChangeStrength(float Value)
	{
		if (Drag && Volume.IsValid())
		{
			Strength = Value;
			Volume->BlendWeight = Value;
			GEditor->RedrawLevelEditingViewports();
		}
		else if (!Drag)
		{
			FJsonObject Args, Result;
			Args.SetNumberField(TEXT("strength"), Value);
			Message.Reset();
			if (MMDStudio::Execute(TEXT("look.apply"), Args, Result, Message)) Read(Result);
		}
	}

	void EndDrag()
	{
		if (!Drag) return;
		if (Volume.IsValid()) Volume->PostEditChange();
		Drag.Reset();
		Refresh();
	}

	TUniquePtr<FScopedTransaction> Drag;
	TWeakObjectPtr<APostProcessVolume> Volume;
	FString Preset = TEXT("none"), Quality = TEXT("level"), Message, ReadError;
	FText LightingHint;
	float Strength = 1.f;
	double NextRead = 0;
};

TSharedRef<SWidget> MakePanel()
{
	return SNew(SLookPanel);
}
}
#undef LOCTEXT_NAMESPACE
