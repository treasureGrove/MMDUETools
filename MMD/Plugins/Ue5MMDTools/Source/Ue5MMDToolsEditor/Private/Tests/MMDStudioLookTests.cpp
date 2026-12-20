#if WITH_DEV_AUTOMATION_TESTS
#include "Studio/MMDStudioLooks.h"
#include "Studio/MMDStudioMaterials.h"
#include "Studio/MMDStudioService.h"
#include "Studio/MMDStudioToonLibrary.h"
#include "Actors/AMMDActor.h"
#include "AssetCompilingManager.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "CineCameraActor.h"
#include "Engine/DirectionalLight.h"
#include "Engine/StaticMeshActor.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/Selection.h"
#include "Engine/SkeletalMesh.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/AutomationTest.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "Rendering/MMDEndfieldNativeProfile.h"
#include "Rendering/MMDOutlineLibrary.h"
#include "Stage/MMDStudioStyleState.h"
#include "Tests/MMDStudioTestMount.h"
#include "Tests/AutomationEditorCommon.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioLookTest, "Ue5MMDTools.Studio.Look",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioLookTest::RunTest(const FString&)
{
	using namespace MMDStudioMaterials;
	FJsonObject Args, Result;
	FString Error;
	auto Run = [&](const TCHAR* Action)
	{
		Result = FJsonObject();
		Error.Reset();
		return MMDStudio::Execute(Action, Args, Result, Error);
	};
	auto Check = [&](const TCHAR* Action)
	{
		const bool bSuccess = Run(Action);
		if (!bSuccess) AddError(FString(Action) + TEXT(" · ") + Error);
		return bSuccess;
	};
	for (const auto& R : Toon::Recipes())
	{
		for (auto Blend : Toon::Blends)
		{
			auto* Parent = LoadObject<UMaterialInstanceConstant>(nullptr, *Toon::InstancePath(R, Blend));
			if (!TestNotNull(R.Label, Parent)) return false;
			TestTrue(TEXT("工作台父材质识别为原生"), MMDEndfieldNativeProfile::IsManagedMaterial(Parent));
			TestTrue(TEXT("保留混合方式"), Parent->GetBlendMode() == Blend);
			TestTrue(TEXT("每款指定 Toon Profile"), Parent->bOverrideToonProfile && Parent->ToonProfileOverride);
			TestEqual(TEXT("统一底图参数"), BaseTextureParameter(Parent), FName(TEXT("BaseColorMap")));
			float Roughness = 0;
			TestTrue(TEXT("粗糙度与配方一致"), Parent->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("ToonRoughness")), Roughness)
				&& FMath::IsNearlyEqual(Roughness, R.Roughness));
		}
	}
	for (const auto& Style : Toon::Styles())
		for (int32 Role = 0; Role < 6; ++Role) TestNotNull(Style.Label, Toon::ForRole(Style, Role));
	for (const auto& Grade : MMDStudioLooks::Grades())
	{
		FPostProcessSettings Settings;
		MMDStudioLooks::SetGrade(Settings, Grade);
		TestTrue(Grade.Label, Settings.bOverride_BloomIntensity && !Settings.bOverride_AutoExposureMethod
			&& !Settings.bOverride_DepthOfFieldFstop && !Settings.bOverride_DynamicGlobalIlluminationMethod);
	}
	if (!FParse::Param(FCommandLine::Get(), TEXT("MMDStudioLookTest"))) return true;
	if (!TestTrue(TEXT("隔离测试进程"), FApp::IsUnattended() && FParse::Param(FCommandLine::Get(), TEXT("NoRestoreOpenAssetTabs")))) return false;

	UWorld* World = FAutomationEditorCommonUtils::CreateNewMap();
	if (!TestNotNull(TEXT("临时空关卡"), World)) return false;
	auto* Original = World->SpawnActor<APostProcessVolume>();
	if (!Original) return false;
	Original->bUnbound = true;
	Original->Settings.bOverride_BloomIntensity = true;
	Original->Settings.BloomIntensity = .135f;
	auto CountVolumes = [World]()
	{
		int32 Count = 0;
		for (TActorIterator<APostProcessVolume> It(World); It; ++It) ++Count;
		return Count;
	};
	Args.SetStringField(TEXT("preset"), TEXT("bad"));
	TestFalse(TEXT("拒绝无效预设"), Run(TEXT("look.apply")));
	Args.SetStringField(TEXT("preset"), TEXT("sakura"));
	Args.SetNumberField(TEXT("strength"), 1.2);
	TestFalse(TEXT("拒绝越界强度"), Run(TEXT("look.apply")));
	TestEqual(TEXT("无副作用"), CountVolumes(), 1);
	Args.SetNumberField(TEXT("strength"), .75);
	Args.SetStringField(TEXT("quality"), TEXT("cinematic"));
	if (!Check(TEXT("look.apply"))) return false;
	TestEqual(TEXT("首次创建两份互不干扰的覆盖"), CountVolumes(), 3);
	const FString GradePath = Result.GetStringField(TEXT("grade_actor"));
	const FString GiPath = Result.GetStringField(TEXT("lighting_actor"));
	auto* Grade = FindObject<APostProcessVolume>(nullptr, *GradePath);
	auto* GI = FindObject<APostProcessVolume>(nullptr, *GiPath);
	if (!TestTrue(TEXT("全局调色与 GI"), Grade && GI && Grade->bUnbound && GI->bUnbound)) return false;
	TestTrue(TEXT("调色强度不影响光照"), Grade->BlendWeight == .75f && GI->BlendWeight == 1 && GI->Settings.LumenFinalGatherQuality == 2.f);
	TestTrue(TEXT("Lumen 两条路径"), GI->Settings.DynamicGlobalIlluminationMethod == EDynamicGlobalIlluminationMethod::Lumen
		&& GI->Settings.ReflectionMethod == EReflectionMethod::Lumen);
	Args = FJsonObject();
	Args.SetStringField(TEXT("quality"), TEXT("draft"));
	if (!Check(TEXT("look.apply"))) return false;
	TestTrue(TEXT("快速预览保留调色"), GI->Settings.DynamicGlobalIlluminationMethod == EDynamicGlobalIlluminationMethod::None
		&& GI->Settings.ReflectionMethod == EReflectionMethod::ScreenSpace && Grade->BlendWeight == .75f);
	GEditor->UndoTransaction();
	TestTrue(TEXT("光照可撤销"), GI->Settings.LumenFinalGatherQuality == 2.f && GI->Settings.DynamicGlobalIlluminationMethod == EDynamicGlobalIlluminationMethod::Lumen);
	for (const auto& Item : MMDStudioLooks::Grades())
	{
		Args = FJsonObject();
		Args.SetStringField(TEXT("preset"), Item.Id);
		if (!Check(TEXT("look.apply"))) return false;
		TestTrue(Item.Label, Result.GetStringField(TEXT("grade_actor")) == GradePath && Grade->Settings.BloomIntensity == Item.Bloom);
	}
	Args = FJsonObject();
	if (!Check(TEXT("look.reset"))) return false;
	TestTrue(TEXT("还原只停用自身，保留用户已有体积"), !Grade->bEnabled && !GI->bEnabled && CountVolumes() == 3 && Original->Settings.BloomIntensity == .135f);

	FString MeshPath;
	if (!FParse::Value(FCommandLine::Get(), TEXT("MMDStudioLookMesh="), MeshPath)) return true;
	MMDStudioTest::FModelMount Mount;
	if (!TestTrue(TEXT("只挂载隔离测试模型"), Mount.Open(MeshPath))) return false;
	Args.SetStringField(TEXT("asset"), MeshPath);
	if (!Check(TEXT("actor.spawn"))) return false;
	FAssetCompilingManager::Get().FinishAllCompilation();
	auto* Actor = GEditor->GetSelectedActors()->GetTop<AMMDActor>();
	if (!TestNotNull(TEXT("已放置角色"), Actor)) return false;
	auto* Component = Actor->GetMeshComponent();
	const auto Before = Component->GetMaterials();
	if (!TestTrue(TEXT("有材质槽"), Before.Num() > 1)) return false;
	const auto Overlays = Component->GetComponentMaterialSlotsOverlayMaterial();
	auto CheckObjects = [this,World](int32 Rigs)
	{
		int32 Lights = 0, Cameras = 0, Sweeps = 0;
		for (TActorIterator<ADirectionalLight> It(World); It; ++It) ++Lights;
		for (TActorIterator<ACineCameraActor> It(World); It; ++It) ++Cameras;
		for (TActorIterator<AStaticMeshActor> It(World); It; ++It) ++Sweeps;
		TestTrue(TEXT("一套试拍对象仅含三灯一机一背景"), Lights == Rigs*3 && Cameras == Rigs && Sweeps == Rigs);
	};
	Args = FJsonObject();
	Args.SetStringField(TEXT("camera"), TEXT("/Game/Invalid.Invalid:PersistentLevel.Missing"));
	TestFalse(TEXT("试拍途中遇到失效相机"), Run(TEXT("scene.studio")));
	TestTrue(TEXT("不撤销上一次编辑，完整回滚材质"), IsValid(Actor) && Component->GetMaterials() == Before
		&& !Component->GetAssetUserData<UMMDStudioStyleState>());
	CheckObjects(0);
	Args = FJsonObject();
	if (!Check(TEXT("scene.studio"))) return false;
	TestTrue(TEXT("首次试拍应用整角风格"), Result.GetBoolField(TEXT("styled")) && Actor->IsSelected());
	CheckObjects(1);
	GEditor->UndoTransaction();
	CheckObjects(0);
	TestTrue(TEXT("试拍只需一步撤销"), Component->GetMaterials() == Before && Component->GetComponentMaterialSlotsOverlayMaterial() == Overlays);
	GEditor->RedoTransaction();
	CheckObjects(1);
	if (!Check(TEXT("scene.studio"))) return false;
	TestFalse(TEXT("再次试拍保留原风格"), Result.GetBoolField(TEXT("styled")));
	const FString PaperPath = Result.GetStringField(TEXT("backdrop"));
	auto* Paper = FindObject<AStaticMeshActor>(nullptr, *PaperPath);
	if (!TestNotNull(TEXT("背景已生成"), Paper)) return false;
	CheckObjects(1);
	Args.SetBoolField(TEXT("reuse_level"), true);
	Args.SetStringField(TEXT("preset"), TEXT("portrait"));
	if (!Check(TEXT("light.rig"))) return false;
	TestTrue(TEXT("柔光收起背景"), Paper->IsHidden() && !Paper->GetStaticMeshComponent()->IsVisible());
	Args.SetStringField(TEXT("preset"), TEXT("studio"));
	if (!Check(TEXT("light.rig"))) return false;
	TestTrue(TEXT("棚拍复用原背景"), PaperPath == Result.GetStringField(TEXT("backdrop")) && !Paper->IsHidden() && Paper->GetStaticMeshComponent()->IsVisible());
	CheckObjects(1);
	Args = FJsonObject();
	Args.SetStringField(TEXT("preset"), TEXT("original"));
	if (!Check(TEXT("material.style"))) return false;
	Args = FJsonObject();
	Args.SetStringField(TEXT("preset"), TEXT("cel"));
	if (!Check(TEXT("material.style"))) return false;
	AddInfo(FString::Printf(TEXT("风格绑定 %d / %d，跳过 %d"), int32(Result.GetNumberField(TEXT("changed"))), Before.Num(), Result.GetArrayField(TEXT("skipped")).Num()));
	for (const auto& Reason : Result.GetArrayField(TEXT("skipped"))) AddInfo(Reason->AsString());
	TestEqual(TEXT("测试角色所有槽均绑定"), int32(Result.GetNumberField(TEXT("changed"))), Before.Num());
	for (int32 I = 0; I < Before.Num(); ++I)
	{
		auto* Current = Component->GetMaterial(I);
		if (!Current || !Before[I]) return false;
		TestTrue(TEXT("材质由当前角色内嵌"), Current->GetOuter() == Component && !Current->IsAsset());
		TestTrue(TEXT("换风格不改变透明方式"), Current->GetBlendMode() == Before[I]->GetBlendMode());
		UTexture* Source = nullptr;
		UTexture* NewTexture = nullptr;
		if (Before[I]->GetTextureParameterValue(FHashedMaterialParameterInfo(BaseTextureParameter(Before[I])), Source) && Source)
			TestTrue(TEXT("迁移同一底图"), Current->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("BaseColorMap")), NewTexture) && NewTexture == Source);
	}
	GEditor->UndoTransaction();
	TestTrue(TEXT("整角换装一次撤销"), Component->GetMaterials() == Before && !Component->GetAssetUserData<UMMDStudioStyleState>());
	GEditor->RedoTransaction();
	TestNotNull(TEXT("整角换装重做"), Component->GetAssetUserData<UMMDStudioStyleState>());
	Args.SetStringField(TEXT("preset"), TEXT("pastel"));
	if (!Check(TEXT("material.style"))) return false;
	Component->SetMaterial(0, Before[1]);
	const int32 OutlineSlot = Overlays.IndexOfByPredicate([](const auto& Slot){ return Slot != nullptr; });
	if (!Mount.Root.IsEmpty()) TestTrue(TEXT("新导入测试样本包含原始描边"), OutlineSlot != INDEX_NONE);
	if (OutlineSlot != INDEX_NONE)
	{
		const auto Soft = Component->GetComponentMaterialSlotsOverlayMaterial();
		TestTrue(TEXT("柔线在原槽创建"), Soft[OutlineSlot] != Overlays[OutlineSlot] && Soft[OutlineSlot]->GetOuter() == Component);
		Args.SetStringField(TEXT("preset"), TEXT("off"));
		if (!Check(TEXT("material.outline"))) return false;
		UMMDOutlineLibrary::ApplyMMDOutline(Component);
		TestNull(TEXT("重新构建仍关闭描边"), Component->GetOverlayMaterial(true, OutlineSlot));
		GEditor->UndoTransaction();
		TestTrue(TEXT("撤销单独描边"), Component->GetComponentMaterialSlotsOverlayMaterial() == Soft);
		Args.SetStringField(TEXT("preset"), TEXT("ink"));
		if (!Check(TEXT("material.outline"))) return false;
		TestTrue(TEXT("切换墨线保留手调表面"), Component->GetMaterial(0) == Before[1] && Component->GetOverlayMaterial(true, OutlineSlot) != Soft[OutlineSlot]);
	}
	Args.SetStringField(TEXT("preset"), TEXT("original"));
	if (!Check(TEXT("material.style"))) return false;
	TestTrue(TEXT("还原全部描边"), Component->GetComponentMaterialSlotsOverlayMaterial() == Overlays);
	TestTrue(TEXT("还原保留单独修改的槽"), Component->GetMaterial(0) == Before[1] && Component->GetMaterial(1) == Before[1]);
	Component->SetMaterial(0, nullptr);
	Args.SetStringField(TEXT("preset"), TEXT("nocturne"));
	if (!Check(TEXT("material.style"))) return false;
	if (OutlineSlot != INDEX_NONE)
	{
		Args.SetStringField(TEXT("preset"), TEXT("ink"));
		if (!Check(TEXT("material.outline"))) return false;
	}
	Args.SetStringField(TEXT("preset"), TEXT("neon"));
	Args.SetStringField(TEXT("quality"), TEXT("lumen"));
	if (!Check(TEXT("look.apply"))) return false;
	TestTrue(TEXT("保持选中角色"), Actor->IsSelected());
	if (!FParse::Param(FCommandLine::Get(), TEXT("MMDStudioLookSave"))) return true;

	const FString Id = TEXT("MMDLookTest") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	const FString Root = TEXT("/Game/") + Id + TEXT("/");
	const FString Folder = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("StudioTests/Looks") / Id) + TEXT("/");
	FPackageName::RegisterMountPoint(Root, Folder);
	ON_SCOPE_EXIT { FPackageName::UnRegisterMountPoint(Root, Folder); };
	const FString Filename = Folder / TEXT("Look.umap");
	if (!TestTrue(TEXT("只写新建的测试关卡"), !FPaths::FileExists(Filename) && World == GEditor->GetEditorWorldContext().World()
		&& FEditorFileUtils::SaveMap(World, Filename))) return false;
	FAutomationEditorCommonUtils::CreateNewMap();
	if (!TestTrue(TEXT("重新打开测试关卡"), FEditorFileUtils::LoadMap(Filename, false, false))) return false;
	UWorld* Reloaded = GEditor->GetEditorWorldContext().World();
	Args = FJsonObject();
	if (!Check(TEXT("look.status"))) return false;
	TestTrue(TEXT("重开保留调色与 Lumen"), Result.GetStringField(TEXT("preset")) == TEXT("neon") && Result.GetStringField(TEXT("quality")) == TEXT("lumen"));
	AMMDActor* ReloadedActor = nullptr;
	{
		// 先销毁迭代器，再切换测试关卡，避免其析构访问已清理的世界。
		for (TActorIterator<AMMDActor> It(Reloaded); It; ++It) { ReloadedActor = *It; break; }
	}
	if (!TestNotNull(TEXT("角色已读回"), ReloadedActor)) return false;
	auto* ReloadedComponent = ReloadedActor->GetMeshComponent();
	auto* State = ReloadedComponent->GetAssetUserData<UMMDStudioStyleState>();
	if (!TestTrue(TEXT("重开保留角色风格"), State && State->Preset == TEXT("nocturne") && State->Applied.Num() == Before.Num())) return false;
	if (OutlineSlot != INDEX_NONE)
	{
		UMMDOutlineLibrary::ApplyMMDOutline(ReloadedComponent);
		TestTrue(TEXT("重开并重新构建仍为墨线"), State->Outline == TEXT("ink")
			&& ReloadedComponent->GetOverlayMaterial(true, OutlineSlot) == State->AppliedOverlays[OutlineSlot]
			&& State->AppliedOverlays[OutlineSlot]->GetOuter() == ReloadedComponent);
	}
	for (int32 I = 0; I < State->Applied.Num(); ++I)
		TestTrue(TEXT("重开材质实例绑定"), State->Applied[I] && ReloadedComponent->GetMaterial(I) == State->Applied[I]
			&& MMDEndfieldNativeProfile::IsManagedMaterial(State->Applied[I]));
	Args.SetStringField(TEXT("actor"), ReloadedActor->GetPathName());
	Args.SetStringField(TEXT("preset"), TEXT("original"));
	if (!Check(TEXT("material.style"))) return false;
	TestTrue(TEXT("重开仍可完整还原"), !ReloadedComponent->GetAssetUserData<UMMDStudioStyleState>()
		&& ReloadedComponent->GetMaterial(0) == ReloadedComponent->GetSkeletalMeshAsset()->GetMaterials()[0].MaterialInterface);
	FAutomationEditorCommonUtils::CreateNewMap();
	return true;
}
#endif
