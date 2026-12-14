// Copyright Epic Games, Inc. All Rights Reserved.

#include "Ue5MMDToolsEditor.h"
#include "Ue5MMDToolsCommands.h"
#include "Ue5MMDToolsStyle.h"

#include "Misc/CoreDelegates.h"
#include "Framework/Docking/TabManager.h"
#include "Studio/MMDStudioService.h"
#include "HAL/IConsoleManager.h"

#include "ToolMenus.h"
#include "Editor/FMMDActorImportService.h"
#include "Import/TMMDMeshBuilder.h"
#include "UObject/CoreRedirects.h"
#include "Widgets/Docking/SDockTab.h"

#if WITH_EDITOR
#include "EditorModeRegistry.h"
#include "Editor/MMDMaterialPickerMode.h"
#endif

static const FName MMDStudioTabName("MMDStudioWorkbench");

static void OpenStudioPanel()
{
	FGlobalTabmanager::Get()->TryInvokeTab(MMDStudioTabName);
}

static FAutoConsoleCommand OpenStudioCommand(TEXT("MMD.Studio"), TEXT("打开当前关卡的 MMD 制作工作台"),
	FConsoleCommandDelegate::CreateStatic(&OpenStudioPanel));
static FAutoConsoleCommand CmdMMDOpenPanel(TEXT("MMD.OpenPanel"), TEXT("打开同一 MMD 制作工作台，兼容旧脚本"),
	FConsoleCommandDelegate::CreateStatic(&OpenStudioPanel));

#define LOCTEXT_NAMESPACE "FUe5MMDToolsEditorModule"


void FUe5MMDToolsEditorModule::StartupModule()
{
	// Default 阶段 CoreRedirects 已初始化，先迁移旧编辑器类引用，再加载编辑器资产。
	TArray<FCoreRedirect> Redirects;
	for (const TCHAR* ClassName : { TEXT("AnimGraphNode_MMDSkeletalControl"), TEXT("MMDToolPanelWidget"), TEXT("MMDToolPreviewRenderer"), TEXT("MMDMaterialEnsure"), TEXT("MMDMigrateShadowCommandlet"), TEXT("MMDValidateImportCommandlet"), TEXT("MMDValidateMaterialsCommandlet") })
	{
		Redirects.Emplace(ECoreRedirectFlags::Type_Class,
			FString(TEXT("/Script/Ue5MMDTools.")) + ClassName,
			FString(TEXT("/Script/Ue5MMDToolsEditor.")) + ClassName);
	}
	FCoreRedirects::AddRedirectList(Redirects, TEXT("Ue5MMDTools module split"));
	TMMDMeshBuilder::InitializeAsyncImports();
	ActorImportService = MakeUnique<FMMDActorImportService>();
	IMMDActorImportService::Set(ActorImportService.Get());
	// 引擎初始化后再注册工作台。
	OnPostEngineInitHandle = FCoreDelegates::GetOnPostEngineInit().AddRaw(this, &FUe5MMDToolsEditorModule::OnPostEngineInit);
}

void FUe5MMDToolsEditorModule::OnPostEngineInit()
{
	// 命令let 只需加载类型和 shader 路径，不注册交互式编辑器界面。
	if (IsRunningCommandlet())
	{
		return;
	}
#if WITH_EDITOR
	// 材质拾取模式（选中 AMMDActor 自动进入，点击部位高亮材质）
	FEditorModeRegistry::Get().RegisterMode(
		FMMDMaterialPickerMode::EM_MaterialPicker,
		MakeShareable(new FMMDMaterialPickerMode::FFactory));
#endif

	FUe5MMDToolsStyle::Initialize();
	FUe5MMDToolsStyle::ReloadTextures();
	FUe5MMDToolsCommands::Register();

	PluginCommands = MakeShareable(new FUICommandList);
	PluginCommands->MapAction(
		FUe5MMDToolsCommands::Get().OpenPluginWindow,
		FExecuteAction::CreateRaw(this, &FUe5MMDToolsEditorModule::PluginButtonClicked),
		FCanExecuteAction());

	UToolMenus::RegisterStartupCallback(
		FSimpleMulticastDelegate::FDelegate::CreateRaw(this, &FUe5MMDToolsEditorModule::RegisterMenus));

	// 旧布局只迁移标签标识，不再构造额外的预览场景。
	FGlobalTabmanager::Get()->AddLegacyTabType(TEXT("Ue5MMDTools"), MMDStudioTabName);
	FTabManager::RegisterDefaultTabWindowSize(FTabId(MMDStudioTabName), FVector2D(420, 680));
	FGlobalTabmanager::Get()->RegisterNomadTabSpawner(MMDStudioTabName,
		FOnSpawnTab::CreateLambda([](const FSpawnTabArgs&)
		{
			auto Tab = SNew(SDockTab).TabRole(ETabRole::NomadTab);
			Tab->SetContent(MMDStudio::MakePanel(Tab));
			return Tab;
		}))
		.SetDisplayName(LOCTEXT("MMDStudioWorkbench", "MMD Studio 制作工作台")).SetMenuType(ETabSpawnerMenuType::Hidden);
	if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioLive"))) MMDStudio::Listen(true);
	bEditorUIInitialized = true;
}

void FUe5MMDToolsEditorModule::ShutdownModule()
{
	if (OnPostEngineInitHandle.IsValid())
	{
		FCoreDelegates::GetOnPostEngineInit().Remove(OnPostEngineInitHandle);
		OnPostEngineInitHandle.Reset();
	}

	TMMDMeshBuilder::ShutdownAsyncImports();
	IMMDActorImportService::Set(nullptr);
	ActorImportService.Reset();
	if (!bEditorUIInitialized)
	{
		return;
	}
	bEditorUIInitialized = false;
	MMDStudio::Shutdown();
	FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(MMDStudioTabName);

#if WITH_EDITOR
	FEditorModeRegistry::Get().UnregisterMode(FMMDMaterialPickerMode::EM_MaterialPicker);
#endif

	UToolMenus::UnRegisterStartupCallback(this);
	UToolMenus::UnregisterOwner(this);
	FUe5MMDToolsStyle::Shutdown();
	FUe5MMDToolsCommands::Unregister();
}

void FUe5MMDToolsEditorModule::PluginButtonClicked()
{
	OpenStudioPanel();
}

void FUe5MMDToolsEditorModule::RegisterMenus()
{
	FToolMenuOwnerScoped OwnerScoped(this);
	{
		UToolMenu* Menu = UToolMenus::Get()->ExtendMenu("LevelEditor.MainMenu.Window");
		FToolMenuSection& Section = Menu->FindOrAddSection("WindowLayout");
		Section.AddMenuEntryWithCommandList(
			FUe5MMDToolsCommands::Get().OpenPluginWindow, PluginCommands);
	}
	{
		UToolMenu* Toolbar = UToolMenus::Get()->ExtendMenu("LevelEditor.LevelEditorToolBar");
		FToolMenuSection& Section = Toolbar->FindOrAddSection("Settings");
		FToolMenuEntry& Entry = Section.AddEntry(
			FToolMenuEntry::InitToolBarButton(FUe5MMDToolsCommands::Get().OpenPluginWindow));
		Entry.SetCommandList(PluginCommands);
	}
}

#undef LOCTEXT_NAMESPACE
IMPLEMENT_MODULE(FUe5MMDToolsEditorModule, Ue5MMDToolsEditor)
