#include "Studio/MMDStudioMaterials.h"
#include "Studio/MMDStudioMaterialPortrait.h"
#include "Studio/MMDStudioMaterialLibrary.h"
#include "Studio/MMDStudioMaterialPack.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Components/SkeletalMeshComponent.h"
#include "ContentBrowserModule.h"
#include "ContentBrowserItemPath.h"
#include "Dom/JsonObject.h"
#include "DragAndDrop/AssetDragDropOp.h"
#include "Editor.h"
#include "Editor/MMDMaterialPickerMode.h"
#include "EditorModeManager.h"
#include "Engine/SkeletalMesh.h"
#include "IContentBrowserSingleton.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "PropertyCustomizationHelpers.h"
#include "SAssetDropTarget.h"
#include "Stage/MMDStageLibrary.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSearchBox.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SExpandableArea.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/STileView.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

#define LOCTEXT_NAMESPACE "MMDStudioMaterialPanel"

namespace MMDStudioMaterials
{
struct FMaterialTile
{
	FAssetData Asset;
	FText Label;
};
using FMaterialItem = TSharedPtr<FMaterialTile>;

// 常用页只展示有缩略图、支持角色底图的父材质，按使用场景排列。
static TArray<FMaterialItem> RecommendedMaterials(IAssetRegistry& Registry)
{
	struct FPreset { const TCHAR* Name; FText Label; };
	const FPreset Presets[] = {
		{ TEXT("M_MMDStandard_Opaque"), LOCTEXT("ClassicOpaque", "MMD 经典") },
		{ TEXT("M_MMDStandard_Translucent"), LOCTEXT("ClassicTranslucent", "MMD 透明") },
		{ TEXT("M_MMD_ReferenceToon"), LOCTEXT("Reference", "柔和卡通") },
		{ TEXT("M_MMD_UniversalAnimeToon"), LOCTEXT("Anime", "通用动画") },
		{ TEXT("M_MMD_Face"), LOCTEXT("Face", "脸部") },
		{ TEXT("M_MMD_Eye"), LOCTEXT("Eye", "眼睛") },
		{ TEXT("M_MMD_Base_Opaque"), LOCTEXT("Base", "基础") },
		{ TEXT("M_MMD_Base_Masked"), LOCTEXT("Masked", "遮罩") }
	};
	TArray<FMaterialItem> Items;
	for (const FPreset& Preset : Presets)
	{
		const FString Path = FString::Printf(TEXT("/Ue5MMDTools/Resources/MaterialInstance/%s.%s"), Preset.Name, Preset.Name);
		FAssetData Asset = Registry.GetAssetByObjectPath(FSoftObjectPath(Path));
		if (Asset.IsValid() && Asset.IsInstanceOf(UMaterial::StaticClass()))
			Items.Add(MakeShared<FMaterialTile>(FMaterialTile{ MoveTemp(Asset), Preset.Label }));
	}
	return Items;
}

class SMaterialPanel final : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SMaterialPanel) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& Args)
	{
		ChildSlot
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
			[SAssignNew(Heading, STextBlock).AutoWrapText(true)]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 3)
			[SNew(SBox).Visibility_Lambda([this]() { return Target.IsValid() ? EVisibility::Visible : EVisibility::Collapsed; })
				[SNew(SAssetDropTarget)
					.OnAreAssetsAcceptableForDrop_Lambda([this](TArrayView<FAssetData> Assets) { return HasSlot() && CanDrop(Assets); })
					.OnAssetsDropped_Lambda([this](const FDragDropEvent&, TArrayView<FAssetData> Assets)
					{
						if (Assets.Num() == 1) ChangeSlot(Picked, &Assets[0]);
					})
					[SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1)
						[SAssignNew(PartPicker, SComboButton).Tag(TEXT("MMDStudio.PartPicker"))
							.ToolTipText(LOCTEXT("PartsTip", "选择部位，或将材质拖到当前部位。"))
							.ButtonContent()[SNew(STextBlock).Text_Lambda([this]()
							{
								return HasSlot() ? Labels[Picked] : LOCTEXT("SelectSlot", "选择部位…");
							})]
							.MenuContent()[SNew(SBox).MinDesiredWidth(240).MaxDesiredHeight(310)[SAssignNew(Slots, SScrollBox)]]]
						+ SHorizontalBox::Slot().AutoWidth().Padding(4, 0)
						[SNew(SButton).Text(LOCTEXT("Edit", "编辑")).IsEnabled_Lambda([this]() { return HasSlot(); })
							.ToolTipText(LOCTEXT("EditTip", "打开当前材质资产。共享资产的修改会影响其他使用者。"))
							.OnClicked_Lambda([this]()
							{
								UMaterialInterface* Asset = HasSlot() ? Target->GetMaterial(Picked) : nullptr;
								if (Asset && Asset->IsAsset() && GEditor) GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->OpenEditorForAsset(Asset);
								else Status->SetText(LOCTEXT("Transient", "当前槽为空或使用临时材质。"));
								return FReply::Handled();
							})]
						+ SHorizontalBox::Slot().AutoWidth()
						[SNew(SButton).Text(LOCTEXT("Reset", "重置")).IsEnabled_Lambda([this]() { return HasSlot(); })
							.ToolTipText(LOCTEXT("ResetTip", "恢复网格的默认材质。"))
							.OnClicked_Lambda([this]() { ChangeSlot(Picked, nullptr); return FReply::Handled(); })]]]]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 3)
			[SNew(SWrapBox).UseAllottedSize(true)
				+ SWrapBox::Slot().Padding(0, 2, 10, 2)
				[SAssignNew(Keep, SCheckBox).IsChecked(ECheckBoxState::Checked)
					.OnCheckStateChanged_Lambda([this](ECheckBoxState) { ResetPortraits(); })
					.ToolTipText(LOCTEXT("Transfer", "保留贴图换父材质并保存独立实例。关闭后直接使用选中的共享材质。"))
					[SNew(STextBlock).Text(LOCTEXT("Keep", "保留贴图"))]]
				+ SWrapBox::Slot().Padding(0, 2, 10, 2)
				[SAssignNew(SameRole, SCheckBox).IsEnabled_Lambda([this]() { return HasSlot(); })
					.OnCheckStateChanged_Lambda([this](ECheckBoxState) { ResetPortraits(); })
					.ToolTipText(LOCTEXT("BatchTip", "同时更改这个角色的同类槽。通用槽只允许单独更改。"))
					[SNew(STextBlock).Text(LOCTEXT("Batch", "同类槽"))]]
				+ SWrapBox::Slot().Padding(0, 2)
				[SNew(SCheckBox).Visibility_Lambda([this]() { return bRecommended ? EVisibility::Collapsed : EVisibility::Visible; })
					.IsChecked_Lambda([this]() { return bParentsOnly ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
					.OnCheckStateChanged_Lambda([this](ECheckBoxState State) { bParentsOnly = State == ECheckBoxState::Checked; RefreshLibrary(); })
					[SNew(STextBlock).Text(LOCTEXT("ParentsOnly", "只看父材质"))]]
				+ SWrapBox::Slot().Padding(8, 0, 0, 0)
				[SNew(SButton).Text(LOCTEXT("Recapture", "刷新预览"))
					.IsEnabled_Lambda([this]() { return Target.IsValid(); })
					.ToolTipText(LOCTEXT("RecaptureTip", "灯光或姿势改变后，重新拍摄部位。悬停缩略图查看前后对照。"))
					.OnClicked_Lambda([this]() { ResetPortraits(); return FReply::Handled(); })]]
			+ SVerticalBox::Slot().AutoHeight()
			[SAssignNew(Status, STextBlock).AutoWrapText(true)]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
			[SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
				[SNew(SCheckBox).Style(FAppStyle::Get(), "ToggleButtonCheckbox")
					.IsChecked_Lambda([this]() { return bRecommended ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
					.OnCheckStateChanged_Lambda([this](ECheckBoxState) { SwitchLibrary(true); })
					[SNew(STextBlock).Text(LOCTEXT("Common", "常用"))]]
				+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0)
				[SNew(SCheckBox).Style(FAppStyle::Get(), "ToggleButtonCheckbox")
					.IsChecked_Lambda([this]() { return bRecommended ? ECheckBoxState::Unchecked : ECheckBoxState::Checked; })
					.OnCheckStateChanged_Lambda([this](ECheckBoxState) { SwitchLibrary(false); })
					[SNew(STextBlock).Text_Lambda([this]()
					{
						if (!PackPath.IsEmpty()) return LOCTEXT("ActivePack", "材质包");
						return Packages.IsEmpty() ? LOCTEXT("Project", "项目") : LOCTEXT("MyFolders", "我的目录");
					})]]
				+ SHorizontalBox::Slot().FillWidth(1)
				[SAssignNew(Search, SSearchBox).HintText(LOCTEXT("Search", "搜索当前材质库"))
					.OnTextChanged_Lambda([this](const FText&) { FilterTiles(); })]]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
			[SAssignNew(EmptyText, STextBlock).AutoWrapText(true)]
			+ SVerticalBox::Slot().AutoHeight()
			[SNew(SBox).HeightOverride(234.f)
				[SAssignNew(Library, STileView<FMaterialItem>)
					.ListItemsSource(&VisibleItems).ItemWidth(94.f).ItemHeight(116.f)
					.SelectionMode(ESelectionMode::Multi).OnGenerateTile(this, &SMaterialPanel::MakeTile)
					.OnMouseButtonDoubleClick_Lambda([this](FMaterialItem Item) { ApplyThumbnail(Item->Asset); })]]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
			[SNew(SExpandableArea).InitiallyCollapsed(true)
				.HeaderContent()[SNew(STextBlock).Text(LOCTEXT("Mapping", "自定义底图映射"))]
				.BodyContent()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1)[SAssignNew(From, SEditableTextBox).HintText(LOCTEXT("From", "源参数 · 自动"))
						.OnTextChanged_Lambda([this](const FText&) { ResetPortraits(); })]
					+ SHorizontalBox::Slot().AutoWidth().Padding(5, 0)[SNew(STextBlock).Text(LOCTEXT("Arrow", "→"))]
					+ SHorizontalBox::Slot().FillWidth(1)[SAssignNew(To, SEditableTextBox).HintText(LOCTEXT("To", "目标参数 · 自动"))
						.OnTextChanged_Lambda([this](const FText&) { ResetPortraits(); })]
				]]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 3)
			[SNew(SExpandableArea).InitiallyCollapsed(true)
				.HeaderContent()[SNew(STextBlock).Text(LOCTEXT("Folders", "目录与材质包"))]
				.BodyContent()
				[SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 3)
						[SNew(SButton).Text(LOCTEXT("Add", "加入所选目录"))
							.ToolTipText(LOCTEXT("AddTip", "在内容浏览器选择一个已挂载的目录，加入后只显示已加入的材质包。"))
							.OnClicked_Lambda([this]()
							{
								TArray<FString> Paths;
								Browser().GetSelectedPathViewFolders(Paths);
								if (Paths.Num() == 1) ChangeFolder(FContentBrowserItemPath(*Paths[0], EContentBrowserPathType::Virtual).GetInternalPathString(), true);
								else Status->SetText(LOCTEXT("PickFolder", "请先在内容浏览器的目录树选中一个目录。"));
								return FReply::Handled();
							})]
					+ SVerticalBox::Slot().AutoHeight()[SAssignNew(FolderRows, SVerticalBox)]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
					[SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 5, 0)
						[SNew(STextBlock).Text(LOCTEXT("Pack", "材质包"))]
						+ SHorizontalBox::Slot().FillWidth(1)
						[SNew(SObjectPropertyEntryBox).AllowedClass(UMMDStudioMaterialPack::StaticClass()).DisplayThumbnail(false)
							.ObjectPath_Lambda([this]() { return PackPath; })
							.OnObjectChanged_Lambda([this](const FAssetData& Data)
							{
								FJsonObject Request, Result;
								FString Error;
								Request.SetStringField(TEXT("pack"), Data.IsValid() ? Data.GetSoftObjectPath().ToString() : FString());
								if (MMDStudioMaterials::Execute(TEXT("material.pack.load"), Request, Result, Error)) RefreshLibrary();
								Status->SetText(FText::FromString(Error));
							})]
						+ SHorizontalBox::Slot().AutoWidth()
						[SNew(SButton).Text(LOCTEXT("Refresh", "刷新")).OnClicked_Lambda([this](){ RefreshLibrary(); return FReply::Handled(); })]]
				]]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 5)
			[SNew(SExpandableArea).InitiallyCollapsed(true)
				.HeaderContent()[SNew(STextBlock).Text(LOCTEXT("Wizard", "新建父材质或材质包"))]
				.BodyContent()
				[SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
					[SNew(STextBlock).AutoWrapText(true).Text(LOCTEXT("Help", "在上方选一个表面父材质，另存副本并在 UE 中编辑。材质函数与贴图继续共享，专用风格绑定不会复制。"))]
					+ SVerticalBox::Slot().AutoHeight()
					[SAssignNew(NewAssetName, SEditableTextBox).HintText(LOCTEXT("Name", "新资产名 · 重名自动编号"))]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
					[SNew(SWrapBox).UseAllottedSize(true)
						+ SWrapBox::Slot().Padding(2)[SNew(SButton).Text(LOCTEXT("Copy", "复制父材质并编辑"))
							.OnClicked_Lambda([this](){ return CreateAssetFromSelection(true, false); })]
						+ SWrapBox::Slot().Padding(2)[SNew(SButton).Text(LOCTEXT("SaveItems", "所选材质存为包"))
							.ToolTipText(LOCTEXT("SelectItems", "在上方库中按 Ctrl 多选，未选时读取内容浏览器中选中的材质。"))
							.OnClicked_Lambda([this](){ return CreateAssetFromSelection(false, false); })]
						+ SWrapBox::Slot().Padding(2)[SNew(SButton).Text(LOCTEXT("SaveDirs", "所选目录存为包"))
							.ToolTipText(LOCTEXT("SelectDirs", "在内容浏览器的目录树按 Ctrl 多选目录，包含子目录。"))
							.OnClicked_Lambda([this](){ return CreateAssetFromSelection(false, true); })]]]]
		];
		RefreshLibrary();
		RefreshSlots();
	}

	virtual void Tick(const FGeometry& Geometry, const double Time, const float Delta) override
	{
		SCompoundWidget::Tick(Geometry, Time, Delta);
		RenderNextPortrait();
		if (Time < NextRefresh) return;
		NextRefresh = Time + .2;
		RefreshSlots();
		if (Private::LibraryFolders() != Packages || PackPath != Private::ActivePack()
			|| (bWaitingForRegistry && !IAssetRegistry::GetChecked().IsLoadingAssets())) RefreshLibrary();
	}

private:
	static IContentBrowserSingleton& Browser()
	{
		return FModuleManager::LoadModuleChecked<FContentBrowserModule>(TEXT("ContentBrowser")).Get();
	}

	FReply CreateAssetFromSelection(bool bParent, bool bFolders)
	{
		FJsonObject Request, Result;
		FString Error;
		Request.SetStringField(TEXT("name"), NewAssetName->GetText().ToString().TrimStartAndEnd());
		TArray<TSharedPtr<FJsonValue>> Items;
		if (bFolders)
		{
			TArray<FString> Paths;
			Browser().GetSelectedPathViewFolders(Paths);
			for (const FString& Path : Paths)
				Items.Add(MakeShared<FJsonValueString>(FContentBrowserItemPath(*Path, EContentBrowserPathType::Virtual).GetInternalPathString()));
			Request.SetArrayField(TEXT("folders"), MoveTemp(Items));
		}
		else
		{
			TArray<FAssetData> Assets;
			for (const FMaterialItem& Item : Library->GetSelectedItems()) Assets.Add(Item->Asset);
			if (Assets.IsEmpty()) Browser().GetSelectedAssets(Assets);
			if (bParent && Assets.Num() == 1) Request.SetStringField(TEXT("material"), Assets[0].GetSoftObjectPath().ToString());
			else if (!bParent)
			{
				for (const FAssetData& Item : Assets) Items.Add(MakeShared<FJsonValueString>(Item.GetSoftObjectPath().ToString()));
				Request.SetArrayField(TEXT("materials"), MoveTemp(Items));
			}
		}
		if (!MMDStudioMaterials::Execute(bParent ? TEXT("material.parent.create") : TEXT("material.pack.save"), Request, Result, Error))
		{
			Status->SetText(FText::FromString(Error));
			return FReply::Handled();
		}
		const FString Path = Result.GetStringField(bParent ? TEXT("material") : TEXT("pack"));
		Status->SetText(FText::FromString(TEXT("已保存 ") + Path));
		if (bParent && GEditor)
		{
			if (UObject* Asset = FSoftObjectPath(Path).TryLoad())
			{
				Browser().SyncBrowserToAssets(TArray<FAssetData>{FAssetData(Asset)});
				GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->OpenEditorForAsset(Asset);
			}
		}
		else RefreshLibrary();
		return FReply::Handled();
	}

	void ChangeFolder(const FString& Folder, bool bAdd)
	{
		FJsonObject Args, Result;
		FString Error;
		Args.SetStringField(TEXT("folder"), Folder);
		if (!MMDStudioMaterials::Execute(bAdd ? TEXT("material.register") : TEXT("material.unregister"), Args, Result, Error))
			Status->SetText(FText::FromString(Error));
		else
		{
			Status->SetText(FText::GetEmpty());
			RefreshLibrary();
		}
	}

	void RefreshLibrary()
	{
		const TArray<FString> NextPackages = Private::LibraryFolders();
		const FString NextPack = Private::ActivePack();
		if (NextPack != PackPath || NextPackages != Packages)
		{
			PackPath = NextPack;
			Packages = NextPackages;
			bRecommended = bParentsOnly = PackPath.IsEmpty() && Packages.IsEmpty();
			Search->SetText(FText::GetEmpty());
		}
		FolderRows->ClearChildren();
		FolderRows->SetVisibility(PackPath.IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed);
		for (const FString& Folder : Packages)
		{
			FolderRows->AddSlot().AutoHeight().Padding(0, 2)
			[SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1)[SNew(STextBlock).Text(FText::FromString(Folder)).AutoWrapText(true)]
				+ SHorizontalBox::Slot().AutoWidth()[SNew(SButton).Text(LOCTEXT("Remove", "移出库"))
					.ToolTipText(LOCTEXT("RemoveTip", "仅从材质库移除目录，不删除资产。"))
					.OnClicked_Lambda([this, Folder]() { ChangeFolder(Folder, false); return FReply::Handled(); })]];
		}
		// 直接按注册表的内部路径取资产，避免内容浏览器的虚拟路径与用户隐藏插件设置改变结果。
		IAssetRegistry& Registry = IAssetRegistry::GetChecked();
		bWaitingForRegistry = Registry.IsLoadingAssets();
		if (bRecommended) LibraryItems = RecommendedMaterials(Registry);
		else
		{
			TArray<FAssetData> Assets;
			Registry.GetAssets(Private::ActiveFilter(bParentsOnly), Assets);
			Assets.Sort([](const FAssetData& A, const FAssetData& B) { return A.PackageName.LexicalLess(B.PackageName); });
			LibraryItems.Reset(Assets.Num());
			for (FAssetData& Asset : Assets)
			{
				const FText Label = FText::FromName(Asset.AssetName);
				LibraryItems.Add(MakeShared<FMaterialTile>(FMaterialTile{ MoveTemp(Asset), Label }));
			}
		}
		FilterTiles();
	}

	void SwitchLibrary(bool bCommon)
	{
		if (bRecommended == bCommon) return;
		bRecommended = bCommon;
		Search->SetText(FText::GetEmpty());
		RefreshLibrary();
	}

	void FilterTiles()
	{
		if (!Library || !Search) return;
		Frames.Reset();
		const FString Query = Search->GetText().ToString().TrimStartAndEnd();
		VisibleItems.Reset();
		for (const FMaterialItem& Item : LibraryItems)
			if (Query.IsEmpty() || Item->Label.ToString().Contains(Query) || Item->Asset.PackageName.ToString().Contains(Query))
				VisibleItems.Add(Item);
		Library->ClearSelection();
		Library->ScrollToTop();
		Library->RequestListRefresh();
		EmptyText->SetVisibility(VisibleItems.IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed);
		if (!VisibleItems.IsEmpty()) return;
		if (bWaitingForRegistry) EmptyText->SetText(LOCTEXT("Scanning", "正在查找材质…"));
		else if (!Query.IsEmpty()) EmptyText->SetText(LOCTEXT("NoMatch", "未找到匹配项，试试清空搜索或切换材质库。"));
		else if (bRecommended) EmptyText->SetText(LOCTEXT("NoCommon", "找不到内置父材质，请切换材质库。"));
		else if (bParentsOnly) EmptyText->SetText(LOCTEXT("NoParent", "没有父材质，取消「只看父材质」可查看实例。"));
		else EmptyText->SetText(LOCTEXT("NoMaterials", "当前库没有可用材质，请检查目录或材质包。"));
	}

	void ResetPortraits()
	{
		Frames.Reset();
		for (const auto& Weak : Swatches)
			if (auto Tile = Weak.Pin()) Tile->Reset();
	}

	void RenderNextPortrait()
	{
		Swatches.RemoveAll([](const auto& W) { return !W.IsValid(); });
		if (Swatches.IsEmpty() || !GEditor || GEditor->PlayWorld || IsGarbageCollecting()) return;
		auto* Component = Target.Get();
		if (Component && (Component->GetSkeletalMeshAsset() != Mesh.Get() || !Mesh.IsValid() || Mesh->IsCompiling())) return;
		// 仅绘制列表实际创建的行，每帧最多拍一张。编译中的材质让出后续帧。
		for (int32 Step = 0; Step < Swatches.Num(); ++Step)
		{
			NextTile %= Swatches.Num();
			const auto Tile = Swatches[NextTile++].Pin();
			if (!Tile || !Tile->IsPending()) continue;
			const auto& Asset = Tile->GetAsset();
			const int32 Slot = HasSlot() ? Picked : (Component ? SuggestedPart(Component, Asset.AssetName) : INDEX_NONE);
			FJsonObject Request;
			BuildRequest(Request, Slot, &Asset);
			Tile->Render(Component, Slot, Frames.FindOrAdd(Slot), Request);
			break;
		}
	}

	TSharedRef<ITableRow> MakeTile(FMaterialItem Item, const TSharedRef<STableViewBase>& Owner)
	{
		const auto Thumb = SNew(SMaterialPortrait, Item->Asset, Item->Label);
		Swatches.Add(Thumb);
		return SNew(STableRow<FMaterialItem>, Owner)
			.Padding(FMargin(3.f)).ToolTipText(FText::FromString(Item->Asset.GetSoftObjectPath().ToString()))
			.OnDragDetected_Lambda([Item](const FGeometry&, const FPointerEvent& Event)
			{
				if (!Event.IsMouseButtonDown(EKeys::LeftMouseButton)) return FReply::Unhandled();
				return FReply::Handled().BeginDragDrop(FAssetDragDropOp::New(Item->Asset));
			})
			[SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
				[SNew(SBox).WidthOverride(88.f).HeightOverride(88.f)[Thumb]]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 2)
				[SNew(STextBlock).Text(Item->Label).Justification(ETextJustify::Center).OverflowPolicy(ETextOverflowPolicy::Ellipsis)]];
	}

	void ApplyThumbnail(const FAssetData& Asset)
	{
		if (HasSlot()) ChangeSlot(Picked, &Asset);
		else Status->SetText(LOCTEXT("PickPart", "请先选择角色和部位。"));
	}

	void BuildRequest(FJsonObject& Args, int32 Index, const FAssetData* Asset) const
	{
		Args.SetNumberField(TEXT("slot"), Index);
		Args.SetBoolField(TEXT("same_role"), SameRole->IsChecked());
		if (Asset)
		{
			Args.SetStringField(TEXT("material"), Asset->GetSoftObjectPath().ToString());
			Args.SetStringField(TEXT("mode"), Keep->IsChecked() ? TEXT("parent") : TEXT("direct"));
			Args.SetStringField(TEXT("source_base_parameter"), From->GetText().ToString().TrimStartAndEnd());
			Args.SetStringField(TEXT("base_parameter"), To->GetText().ToString().TrimStartAndEnd());
		}
	}

	void ChangeSlot(int32 Index, const FAssetData* Asset)
	{
		FJsonObject Args, Result;
		FString Error;
		if (!Labels.IsValidIndex(Index) || !Target.IsValid() || Private::ResolveCharacter({}, Error) != Target.Get() || Target->GetSkeletalMeshAsset() != Mesh.Get())
		{
			Status->SetText(LOCTEXT("Stale", "选择已变化，请在新角色的材质槽上重试。"));
			return;
		}
		BuildRequest(Args, Index, Asset);
		if (!MMDStudioMaterials::Execute(Asset ? TEXT("material.apply") : TEXT("material.reset"), Args, Result, Error))
		{
			Status->SetText(FText::FromString(Error));
			return;
		}
		FString Message = FString::Printf(TEXT("已更新 %d 个槽 · Ctrl+Z 撤销"), int32(Result.GetNumberField(TEXT("changed"))));
		if (Asset && Keep->IsChecked()) Message += TEXT(" · 独立实例已保存");
		if (Result.GetBoolField(TEXT("blend_changed"))) Message += TEXT(" 混合模式已变化，请检查透明边缘。");
		Status->SetText(FText::FromString(Message));
		RefreshSlots();
	}

	bool HasSlot() const
	{
		return Target.IsValid() && Mesh.IsValid() && Target->GetSkeletalMeshAsset() == Mesh.Get() && Labels.IsValidIndex(Picked);
	}

	static bool CanDrop(TArrayView<FAssetData> Assets)
	{
		return Assets.Num() == 1 && Assets[0].IsInstanceOf(UMaterialInterface::StaticClass());
	}

	void SelectSlot(int32 Index)
	{
		Picked = Index;
		if (Picked == INDEX_NONE) SameRole->SetIsChecked(ECheckBoxState::Unchecked);
		ResetPortraits();
		Status->SetText(FText::GetEmpty());
		PartPicker->SetIsOpen(false);
	}

	TSharedRef<SWidget> MakeRow(int32 Index)
	{
		return SNew(SAssetDropTarget)
			.OnAreAssetsAcceptableForDrop_Static(&SMaterialPanel::CanDrop)
			.OnAssetsDropped_Lambda([this, Index](const FDragDropEvent&, TArrayView<FAssetData> Assets)
			{
				if (CanDrop(Assets)) { SelectSlot(Index); ChangeSlot(Index, &Assets[0]); }
			})
			[SNew(SButton).Tag(FName(*FString::Printf(TEXT("MMDStudio.Slot.%d"), Index))).HAlign(HAlign_Left).Text(Labels[Index])
				.OnClicked_Lambda([this, Index]() { SelectSlot(Index); return FReply::Handled(); })];
	}

	void RefreshSlots()
	{
		FString Error;
		USkeletalMeshComponent* Component = Private::ResolveCharacter({}, Error);
		USkeletalMesh* Current = Component ? Component->GetSkeletalMeshAsset() : nullptr;
		const int32 Count = Current ? Current->GetMaterials().Num() : 0;
		if (Target.Get() != Component || Mesh.Get() != Current || Labels.Num() != Count)
		{
			Target = Component;
			Mesh = Current;
			LastViewportSlot = INDEX_NONE;
			SameRole->SetIsChecked(ECheckBoxState::Unchecked);
			SelectSlot(Count == 1 ? 0 : INDEX_NONE);
			Labels.Reset();
			Slots->ClearChildren();
			if (Count > 1)
			{
				Slots->AddSlot().Padding(0, 1)[SNew(SButton).HAlign(HAlign_Left).Text(LOCTEXT("Auto", "自动取景"))
					.OnClicked_Lambda([this]() { SelectSlot(INDEX_NONE); return FReply::Handled(); })];
			}
			for (int32 Index = 0; Index < Count; ++Index)
			{
				const EMMDMaterialRole Role = UMMDStageLibrary::GetResolvedCharacterMaterialRole(Component, Index);
				Labels.Add(FText::FromString(FString::Printf(TEXT("%d  %s · %s"), Index, *Current->GetMaterials()[Index].MaterialSlotName.ToString(),
					*StaticEnum<EMMDMaterialRole>()->GetDisplayNameTextByValue(static_cast<int64>(Role)).ToString())));
				Slots->AddSlot().Padding(0, 1)[MakeRow(Index)];
			}
		}
		// 撤销、细节面板和 CLI 均可能从工作台以外改掉材质绑定。
		bool bBindingsChanged = Materials.Num() != Count;
		Materials.SetNum(Count);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			UMaterialInterface* Bound = Component->GetMaterial(Index);
			bBindingsChanged |= Materials[Index].Get() != Bound;
			Materials[Index] = Bound;
		}
		if (bBindingsChanged) ResetPortraits();
		const auto* Picker = Component
			? GLevelEditorModeTools().GetActiveModeTyped<FMMDMaterialPickerMode>(FMMDMaterialPickerMode::EM_MaterialPicker) : nullptr;
		const int32 Index = Picker ? Picker->GetPickedSlot(Component) : INDEX_NONE;
		if (Index != LastViewportSlot && Labels.IsValidIndex(Index)) SelectSlot(Index);
		LastViewportSlot = Index;
		if (!Component) Heading->SetText(FText::FromString(Error));
		else
		{
			const FString Hint = HasSlot() ? TEXT("悬停对比，双击或拖放应用") : TEXT("自动取景 · 悬停对比，选部位后应用");
			Heading->SetText(FText::FromString(Component->GetOwner()->GetActorLabel() + TEXT("  ·  ") + Hint));
			Heading->SetToolTipText(FText::FromString(HasSlot() ? GetNameSafe(Component->GetMaterial(Picked)) : FString()));
		}
	}

	TWeakObjectPtr<USkeletalMeshComponent> Target;
	TArray<TWeakPtr<SMaterialPortrait>> Swatches;
	TMap<int32, FPortrait> Frames;
	int32 NextTile = 0;
	TWeakObjectPtr<USkeletalMesh> Mesh;
	TArray<TWeakObjectPtr<UMaterialInterface>> Materials;
	TSharedPtr<STextBlock> Heading, Status;
	TSharedPtr<SCheckBox> Keep, SameRole;
	TSharedPtr<SEditableTextBox> From, To, NewAssetName;
	TArray<FMaterialItem> LibraryItems, VisibleItems;
	TSharedPtr<STileView<FMaterialItem>> Library;
	TSharedPtr<SSearchBox> Search;
	TSharedPtr<STextBlock> EmptyText;
	bool bRecommended = true;
	bool bWaitingForRegistry = false;
	FString PackPath;
	bool bParentsOnly = true;
	TSharedPtr<SScrollBox> Slots;
	TSharedPtr<SVerticalBox> FolderRows;
	TArray<FText> Labels;
	TSharedPtr<SComboButton> PartPicker;
	int32 LastViewportSlot = INDEX_NONE;
	TArray<FString> Packages;
	int32 Picked = INDEX_NONE;
	double NextRefresh = 0;
};

TSharedRef<SWidget> MakePanel()
{
	return SNew(SScrollBox) + SScrollBox::Slot().Padding(12)[SNew(SMaterialPanel)];
}
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioMaterialLibraryTest, "Ue5MMDTools.Studio.MaterialLibrary",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioMaterialLibraryTest::RunTest(const FString& Parameters)
{
	const auto Items = MMDStudioMaterials::RecommendedMaterials(IAssetRegistry::GetChecked());
	TestEqual(TEXT("常用库可直接读取八个内置父材质"), Items.Num(), 8);
	if (Items.Num() < 2) return false;
	TestEqual(TEXT("首选经典 MMD"), Items[0]->Asset.AssetName, FName(TEXT("M_MMDStandard_Opaque")));
	TestEqual(TEXT("透明版紧邻不透明版"), Items[1]->Asset.AssetName, FName(TEXT("M_MMDStandard_Translucent")));
	TSet<FSoftObjectPath> Paths;
	for (const auto& Item : Items)
	{
		Paths.Add(Item->Asset.GetSoftObjectPath());
		TestTrue(TEXT("缩略图指向有显示名的父材质"), !Item->Label.IsEmpty() && Item->Asset.IsInstanceOf(UMaterial::StaticClass()));
	}
	TestEqual(TEXT("每个入口使用独立资产"), Paths.Num(), Items.Num());
	return true;
}
#endif

#undef LOCTEXT_NAMESPACE
