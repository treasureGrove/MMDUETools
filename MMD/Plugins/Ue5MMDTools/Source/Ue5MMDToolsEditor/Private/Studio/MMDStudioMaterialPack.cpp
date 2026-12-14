#include "Studio/MMDStudioMaterialPack.h"
#include "Studio/MMDStudioMaterialLibrary.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Dom/JsonObject.h"
#include "IAssetTools.h"
#include "MaterialDomain.h"
#include "Materials/Material.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

namespace MMDStudioMaterials::Private
{
static IAssetRegistry& MaterialRegistry()
{
	return FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
}

FString ActivePack()
{
	FString Path;
	GConfig->GetString(LibrarySection, TEXT("Pack"), Path, GEditorPerProjectIni);
	return Path;
}

static bool IsAssetPath(const FString& Path)
{
	return Path.Len() < NAME_SIZE && Path.Contains(TEXT(".")) && !Path.Contains(TEXT(":")) && FPackageName::IsValidObjectPath(Path);
}

static FARFilter PackFilter(const UMMDStudioMaterialPack* Pack)
{
	FARFilter Filter = LibraryFilter({});
	Filter.PackagePaths.Reset();
	// 目录和收藏取并集，直接混用两种 FARFilter 字段会得到交集。
	if (Pack)
	{
		TSet<FSoftObjectPath> Objects;
		TArray<FString> Existing;
		for (const FString& Folder : Pack->Folders)
			if (Folder.Len() < NAME_SIZE && Folder.StartsWith(TEXT("/")) && MaterialRegistry().PathExists(Folder)) Existing.AddUnique(Folder);
		if (!Existing.IsEmpty())
		{
			TArray<FAssetData> Assets;
			MaterialRegistry().GetAssets(LibraryFilter(Existing), Assets);
			for (const FAssetData& Asset : Assets) Objects.Add(Asset.GetSoftObjectPath());
		}
		for (const auto& Material : Pack->Materials)
			if (!Material.IsNull()) Objects.Add(Material.ToSoftObjectPath());
		Filter.SoftObjectPaths = Objects.Array();
	}
	// 空包或已删除的包不能意外展开成全部资产。
	if (Filter.SoftObjectPaths.IsEmpty()) Filter.SoftObjectPaths.Emplace(TEXT("/Temp/MMDStudioEmpty.MMDStudioEmpty"));
	return Filter;
}

FARFilter ActiveFilter(bool bParentsOnly)
{
	const FString Path = ActivePack();
	FARFilter Filter = Path.IsEmpty() ? LibraryFilter(LibraryFolders())
		: PackFilter(IsAssetPath(Path) ? LoadObject<UMMDStudioMaterialPack>(nullptr, *Path, nullptr, LOAD_Quiet | LOAD_NoWarn) : nullptr);
	if (bParentsOnly) Filter.ClassPaths[0] = UMaterial::StaticClass()->GetClassPathName();
	return Filter;
}

static bool SelectPack(const FString& Path, FJsonObject& Result, FString& Error)
{
	if (!Path.IsEmpty() && (!IsAssetPath(Path) || !LoadObject<UMMDStudioMaterialPack>(nullptr, *Path, nullptr, LOAD_Quiet | LOAD_NoWarn)))
	{
		Error = TEXT("找不到指定的 MMD Studio 材质包，请检查项目内容路径。");
		return false;
	}
	GConfig->SetString(LibrarySection, TEXT("Pack"), *Path, GEditorPerProjectIni);
	GConfig->Flush(false, GEditorPerProjectIni);
	Result.SetStringField(TEXT("pack"), Path);
	return true;
}

static bool NewName(const FJsonObject& Args, bool bPack, FString& Package, FString& Name, FString& Error)
{
	FString Input;
	if (!Args.TryGetStringField(TEXT("name"), Input) || Input.TrimStartAndEnd().IsEmpty() || Input.Len() > 80
		|| !FName::IsValidXName(Input, INVALID_OBJECTNAME_CHARACTERS) || Input.Contains(TEXT("/")) || Input.Contains(TEXT(".")))
	{
		Error = TEXT("请输入 1 至 80 个字符的资产名称，使用文字、数字和下划线。");
		return false;
	}
	const FString Base = (bPack ? TEXT("/Game/MMDStudio/Packs/DA_") : TEXT("/Game/MMDStudio/Parents/M_")) + Input;
	if (!FPackageName::IsValidLongPackageName(Base)) { Error = TEXT("资产名包含 UE 不支持的字符。"); return false; }
	FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get().CreateUniqueAssetName(Base, TEXT(""), Package, Name);
	if (FPackageName::DoesPackageExist(Package) || FindPackage(nullptr, *Package)) { Error = TEXT("名称已占用，请重新命名。"); return false; }
	return true;
}

bool PackAction(const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error)
{
	FString Path;
	if (Action == TEXT("material.pack.load"))
	{
		if (!Args.TryGetStringField(TEXT("pack"), Path)) { Error = TEXT("请选择材质包或传入空字符串返回目录库。"); return false; }
		return SelectPack(Path, Result, Error);
	}
	const bool bPack = Action == TEXT("material.pack.save");
	FString Package, Name;
	if (!NewName(Args, bPack, Package, Name, Error)) return false;
	if (!bPack)
	{
		UMaterial* Template = Args.TryGetStringField(TEXT("material"), Path) && IsAssetPath(Path)
			? LoadObject<UMaterial>(nullptr, *Path, nullptr, LOAD_Quiet | LOAD_NoWarn) : nullptr;
		if (!Template || !Template->IsAsset() || Template->HasAnyFlags(RF_Transient) || Template->MaterialDomain != MD_Surface
			|| (!Template->GetUsageByFlag(MATUSAGE_SkeletalMesh) && !Template->bAutomaticallySetUsageInEditor))
		{
			Error = TEXT("请选一个支持骨骼网格的 UE 表面父材质，材质实例请先打开它的父材质。");
			return false;
		}
		// 整图复制，材质函数与贴图仍引用原有资产；不改源图、不改受管风格注册表。
		UMaterial* Copy = DuplicateObject<UMaterial>(Template, CreatePackage(*Package), FName(*Name));
		if (!Copy) { Error = TEXT("父材质复制失败。"); return false; }
		Copy->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
		Copy->PostEditChange();
		if (!SaveNewAsset(Copy, Error)) return false;
		Result.SetStringField(TEXT("material"), Copy->GetPathName());
		return true;
	}
	TArray<FString> Folders, Paths;
	if ((Args.HasField(TEXT("folders")) && !Args.TryGetStringArrayField(TEXT("folders"), Folders))
		|| (Args.HasField(TEXT("materials")) && !Args.TryGetStringArrayField(TEXT("materials"), Paths)) || (Folders.IsEmpty() && Paths.IsEmpty()))
	{
		Error = TEXT("请先在库中多选材质，或在内容浏览器的目录树选中材质目录。");
		return false;
	}
	for (FString& Folder : Folders)
	{
		Folder.RemoveFromEnd(TEXT("/"));
		if (Folder.Len() >= NAME_SIZE || !Folder.StartsWith(TEXT("/")) || !MaterialRegistry().PathExists(Folder))
		{ Error = TEXT("无法注册未挂载目录 ") + Folder; return false; }
	}
	TArray<TSoftObjectPtr<UMaterialInterface>> Materials;
	for (const FString& Item : Paths)
	{
		if (!IsAssetPath(Item) || !MaterialRegistry().GetAssetByObjectPath(FSoftObjectPath(Item)).IsInstanceOf(UMaterialInterface::StaticClass()))
		{ Error = TEXT("材质包包含无效材质 ") + Item; return false; }
		Materials.AddUnique(TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(Item)));
	}
	UMMDStudioMaterialPack* Pack = NewObject<UMMDStudioMaterialPack>(CreatePackage(*Package), FName(*Name), RF_Public | RF_Standalone | RF_Transactional);
	for (const FString& Folder : Folders) Pack->Folders.AddUnique(Folder);
	Pack->Materials = MoveTemp(Materials);
	if (!SaveNewAsset(Pack, Error)) return false;
	return SelectPack(Pack->GetPathName(), Result, Error);
}
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioMaterialPackTest, "Ue5MMDTools.Studio.MaterialPack",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioMaterialPackTest::RunTest(const FString& Parameters)
{
	using namespace MMDStudioMaterials::Private;
	UMMDStudioMaterialPack* Pack = NewObject<UMMDStudioMaterialPack>(GetTransientPackage());
	const FSoftObjectPath One(TEXT("/Ue5MMDTools/Resources/MaterialInstance/M_MMD_Base_Opaque.M_MMD_Base_Opaque"));
	const FSoftObjectPath Two(TEXT("/Ue5MMDTools/Stages/Materials/M_MMD_Reference_Genshin_Opaque.M_MMD_Reference_Genshin_Opaque"));
	Pack->Materials.Emplace(One);
	Pack->Materials.Emplace(Two);
	Pack->Materials.Emplace(One);
	const FARFilter Filter = PackFilter(Pack);
	TestTrue(TEXT("多选材质去重并按对象过滤"), Filter.PackagePaths.IsEmpty() && Filter.SoftObjectPaths.Num() == 2
		&& Filter.SoftObjectPaths.Contains(One) && Filter.SoftObjectPaths.Contains(Two));
	TestFalse(TEXT("空包不会展开全库"), PackFilter(nullptr).SoftObjectPaths.IsEmpty());
	FJsonObject Args, Result;
	FString Error;
	Args.SetStringField(TEXT("name"), TEXT("../Override"));
	TestFalse(TEXT("拒绝在创建时指定路径"), PackAction(TEXT("material.pack.save"), Args, Result, Error));
	return true;
}
#endif
