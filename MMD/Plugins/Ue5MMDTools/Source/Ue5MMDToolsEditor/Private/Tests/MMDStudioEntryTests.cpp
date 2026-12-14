#if WITH_DEV_AUTOMATION_TESTS
#include "Ue5MMDToolsEditor.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Framework/Docking/TabManager.h"
#include "HAL/IConsoleManager.h"
#include "Import/TMMDMeshBuilder.h"
#include "Misc/AutomationTest.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Input/SCheckBox.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioEntryTest, "Ue5MMDTools.Studio.Entry",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioEntryTest::RunTest(const FString&)
{
	const auto Manager = FGlobalTabmanager::Get();
	const FName Studio(TEXT("MMDStudioWorkbench"));
	const FName Old(TEXT("Ue5MMDTools"));
	TestEqual(TEXT("旧布局重定向到工作台"), Manager->GetTabTypeForPotentiallyLegacyTab(Old), Studio);
	if (!FParse::Param(FCommandLine::Get(), TEXT("MMDStudioSinglePanelTest"))) return true;

	// 仅在专门的离屏测试进程中实际打开面板，保留已有布局和选择。
	UWorld* World = GEditor->GetEditorWorldContext().World();
	const bool bAlreadyOpen = Manager->FindExistingLiveTab(Studio).IsValid();
	IConsoleManager::Get().ProcessUserConsoleInput(TEXT("MMD.OpenPanel"), *GLog, World);
	const auto Tab = Manager->FindExistingLiveTab(Studio);
	if (!TestTrue(TEXT("旧命令打开工作台"), Tab.IsValid())) return false;
	const auto Content = Tab->GetContent();
	TestEqual(TEXT("工作台面板类型"), Content->GetType(), FName(TEXT("SStudioPanel")));
	IConsoleManager::Get().ProcessUserConsoleInput(TEXT("MMD.Studio"), *GLog, World);
	TestTrue(TEXT("重复命令复用原标签"), Manager->FindExistingLiveTab(Studio) == Tab);
	FModuleManager::GetModuleChecked<FUe5MMDToolsEditorModule>(TEXT("Ue5MMDToolsEditor")).PluginButtonClicked();
	TestTrue(TEXT("菜单与工具栏回调复用原面板"), Manager->FindExistingLiveTab(Studio) == Tab && Tab->GetContent() == Content);
	TestTrue(TEXT("保持编辑器当前关卡"), World && World == GEditor->GetEditorWorldContext().World());
	TArray<TSharedRef<SWidget>> Pending{Content};
	TSharedPtr<SCheckBox> Classic;
	while (!Pending.IsEmpty())
	{
		const auto Widget = Pending.Pop();
		const FName Type = Widget->GetType();
		if (Type == TEXT("SCheckBox") && Widget->GetTag() == TEXT("MMDStudio.ClassicImport")) Classic = StaticCastSharedRef<SCheckBox>(Widget);
		TestTrue(TEXT("面板不含自建视口"), Type != TEXT("MMDViewPanel") && Type != TEXT("SViewport") && Type != TEXT("MMDImportSetting"));
		auto* Children = Widget->GetChildren();
		for (int32 i = 0; i < Children->Num(); ++i) Pending.Add(Children->GetChildAt(i));
	}
	if (TestTrue(TEXT("场景页提供经典导入开关"), Classic.IsValid()))
	{
		TestTrue(TEXT("默认使用经典材质"), Classic->IsChecked() && TMMDMeshBuilder::IsUseStandardMaterials());
		Classic->ToggleCheckedState();
		TestFalse(TEXT("可切换到分部位材质"), TMMDMeshBuilder::IsUseStandardMaterials());
		Classic->ToggleCheckedState();
		TestTrue(TEXT("重新启用经典材质"), TMMDMeshBuilder::IsUseStandardMaterials());
	}
	if (!bAlreadyOpen) Tab->RequestCloseTab();
	return true;
}
#endif
