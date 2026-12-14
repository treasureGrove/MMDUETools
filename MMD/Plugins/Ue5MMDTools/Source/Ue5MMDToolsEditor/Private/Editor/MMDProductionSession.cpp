#include "Animation/SkeletalMeshActor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "LevelSequence.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "MovieScene.h"
#include "MovieSceneObjectBindingID.h"
#include "MovieSceneSpawnable.h"
#include "MovieSceneSpawnableAnnotation.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Stage/MMDStageLibrary.h"
#include "Stage/MMDStageRenderPreset.h"
#include "Subsystems/AssetEditorSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Animation/Skeleton.h"
#include "Misc/AutomationTest.h"
#include "PreviewScene.h"
#endif

namespace
{
	FGuid FindProductionCharacterBinding(ULevelSequence* Sequence, const FString& MeshPath)
	{
		UMovieScene* Scene = Sequence ? Sequence->GetMovieScene() : nullptr;
		if (!Scene || MeshPath.IsEmpty()) return {};
		FGuid Found;
		for (int32 Index = 0; Index < Scene->GetSpawnableCount(); ++Index)
		{
			FMovieSceneSpawnable& Spawnable = Scene->GetSpawnable(Index);
			auto* Template = Cast<ASkeletalMeshActor>(Spawnable.GetObjectTemplate());
			const auto* Component = Template ? Template->GetSkeletalMeshComponent() : nullptr;
			const auto* Mesh = Component ? Component->GetSkeletalMeshAsset() : nullptr;
			if (!Mesh || Mesh->GetPathName() != MeshPath) continue;
			if (Found.IsValid()) return {};
			Found = Spawnable.GetGuid();
		}
		return Found;
	}

	USkeletalMeshComponent* ResolveProductionCharacter(UWorld* World, ULevelSequence* Sequence, const FGuid& Binding,
		const FString& MeshPath, const TArray<UObject*>& BoundObjects)
	{
		if (BoundObjects.Num() != 1 || !World || !Sequence || !Binding.IsValid()) return nullptr;
		auto* Actor = Cast<ASkeletalMeshActor>(BoundObjects[0]);
		if (!IsValid(Actor) || Actor->GetWorld() != World) return nullptr;
		// 绑定可能被重定向到关卡里已有的同模型角色，仅恢复本序列生成的实例。
		const auto Spawn = FMovieSceneSpawnableAnnotation::Find(Actor);
		if (!Spawn || Spawn->OriginatingSequence.Get() != Sequence || Spawn->ObjectBindingID != Binding) return nullptr;
		auto* Component = Actor->GetSkeletalMeshComponent();
		const auto* Mesh = Component ? Component->GetSkeletalMeshAsset() : nullptr;
		return Mesh && Mesh->GetPathName() == MeshPath ? Component : nullptr;
	}

	bool ApplyProductionCharacterPreset(UWorld* World, ULevelSequence* Sequence, const FGuid& Binding,
		const FString& MeshPath, UMMDStageRenderPreset* Preset)
	{
		using FEditor = ULevelSequenceEditorBlueprintLibrary;
		if (!GEditor || GEditor->PlayWorld || !World || World != GEditor->GetEditorWorldContext().World()
			|| FEditor::GetCurrentLevelSequence() != Sequence || FEditor::GetFocusedLevelSequence() != Sequence) return false;
		auto* Component = ResolveProductionCharacter(World, Sequence, Binding, MeshPath,
			FEditor::GetBoundObjects(UE::MovieScene::FRelativeObjectBindingID(Binding)));
		return Component && UMMDStageLibrary::ApplyCharacterRenderPreset(Component, Preset);
	}

	bool ReadProductionDirectory(const TSharedPtr<FJsonObject>& Report, const TCHAR* Field, const FString& Output, FString& Directory)
	{
		if (!Report->TryGetStringField(Field, Directory) || Directory.IsEmpty()) return false;
		Directory = FPaths::ConvertRelativePathToFull(Output, Directory);
		FPaths::NormalizeDirectoryName(Directory);
		return FPaths::CollapseRelativeDirectories(Directory) && IFileManager::Get().DirectoryExists(*Directory);
	}

	bool ValidProductionRoot(const FString& Root, const TCHAR* Prefix)
	{
		if (!Root.StartsWith(Prefix) || !Root.EndsWith(TEXT("/"))) return false;
		const FString Leaf = Root.RightChop(FCString::Strlen(Prefix)).LeftChop(1);
		return !Leaf.IsEmpty() && !Leaf.Contains(TEXT("/"))
			&& FPackageName::IsValidLongPackageName(Root + TEXT("MMDProductionValidation"));
	}

	bool CanMountProductionDirectory(const FString& Root, const FString& Directory)
	{
		if (!FPackageName::MountPointExists(Root)) return true;
		FString Probe;
		return FPackageName::TryConvertLongPackageNameToFilename(Root + TEXT("MMDProductionValidation"), Probe)
			&& FPaths::IsSamePath(FPaths::ConvertRelativePathToFull(FPaths::GetPath(Probe)), Directory);
	}

	void OpenMMDProduction(const TArray<FString>& Args)
	{
		if (Args.Num() < 1 || Args.Num() > 2 || !GEditor || IsRunningCommandlet())
		{
			UE_LOG(LogTemp, Warning, TEXT("MMD.OpenProduction 用法：在编辑器控制台执行 MMD.OpenProduction \"样片输出目录\" [-NoPreset]")); return;
		}
		const bool bNoPreset = Args.Num() >= 2 && (Args[1].Equals(TEXT("-NoPreset"), ESearchCase::IgnoreCase)
			|| Args[1].Equals(TEXT("NoPreset"), ESearchCase::IgnoreCase));
		FString Output = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), Args[0]);
		FPaths::NormalizeDirectoryName(Output);
		FPaths::CollapseRelativeDirectories(Output);
		FString Json;
		TSharedPtr<FJsonObject> Report;
		FString ModelDirectory, ModelRoot, ModelSourceType, AssetsDirectory, AssetsRoot, SequencePath, MeshPath;
		if (!IFileManager::Get().DirectoryExists(*Output)
			|| !FFileHelper::LoadFileToString(Json, *(Output / TEXT("report.json")))
			|| !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Report) || !Report.IsValid()
			|| !ReadProductionDirectory(Report, TEXT("assets_directory"), Output, AssetsDirectory)
			|| !Report->TryGetStringField(TEXT("assets_mount_root"), AssetsRoot)
			|| !Report->TryGetStringField(TEXT("sequence"), SequencePath)
			|| !ValidProductionRoot(AssetsRoot, TEXT("/Game/MMDProductions/"))
			|| !FPaths::IsUnderDirectory(AssetsDirectory, Output))
		{
			UE_LOG(LogTemp, Error, TEXT("[MMD.OpenProduction] 报告缺少有效作品信息或目录不存在：%s"), *Output); return;
		}
		Report->TryGetStringField(TEXT("model_source_type"), ModelSourceType);
		Report->TryGetStringField(TEXT("mesh"), MeshPath);
		const bool bProjectModel = ModelSourceType == TEXT("project_asset");
		if (bProjectModel)
		{
			FString ModelAssetPath, MeshFilename;
			Report->TryGetStringField(TEXT("model_asset"), ModelAssetPath);
			const FString MeshPackage = FPackageName::ObjectPathToPackageName(MeshPath);
			if (MeshPath != ModelAssetPath || !MeshPackage.StartsWith(TEXT("/Game/"))
				|| !FPackageName::IsValidLongPackageName(MeshPackage)
				|| MeshPath != MeshPackage + TEXT(".") + FPackageName::GetLongPackageAssetName(MeshPackage)
				|| !FPackageName::TryConvertLongPackageNameToFilename(MeshPackage, MeshFilename, FPackageName::GetAssetPackageExtension())
				|| !FPaths::IsUnderDirectory(FPaths::ConvertRelativePathToFull(MeshFilename), FPaths::ConvertRelativePathToFull(FPaths::ProjectContentDir()))
				|| IFileManager::Get().FileSize(*MeshFilename) <= 0)
			{
				UE_LOG(LogTemp, Error, TEXT("[MMD.OpenProduction] 原工程模型资产不存在或路径无效：%s"), *MeshPath); return;
			}
		}
		else if ((!ModelSourceType.IsEmpty() && ModelSourceType != TEXT("cache"))
			|| !ReadProductionDirectory(Report, TEXT("model_directory"), Output, ModelDirectory)
			|| !Report->TryGetStringField(TEXT("model_mount_root"), ModelRoot)
			|| !ValidProductionRoot(ModelRoot, TEXT("/Game/MMDModels/"))
			|| !CanMountProductionDirectory(ModelRoot, ModelDirectory))
		{
			UE_LOG(LogTemp, Error, TEXT("[MMD.OpenProduction] 模型缓存无效或挂载名称已被占用。")); return;
		}
		const FString Package = FPackageName::ObjectPathToPackageName(SequencePath);
		if (!Package.StartsWith(AssetsRoot) || !FPackageName::IsValidLongPackageName(Package)
			|| SequencePath != Package + TEXT(".") + FPackageName::GetLongPackageAssetName(Package))
		{
			UE_LOG(LogTemp, Error, TEXT("[MMD.OpenProduction] 序列路径不属于本次作品。")); return;
		}
		const FString SequenceFile = AssetsDirectory / Package.RightChop(AssetsRoot.Len()) + FPackageName::GetAssetPackageExtension();
		if (!FPaths::IsUnderDirectory(FPaths::ConvertRelativePathToFull(SequenceFile), AssetsDirectory)
			|| IFileManager::Get().FileSize(*SequenceFile) <= 0
			|| !CanMountProductionDirectory(AssetsRoot, AssetsDirectory))
		{
			UE_LOG(LogTemp, Error, TEXT("[MMD.OpenProduction] 序列文件不存在或相同挂载名指向其他目录；未覆盖现有挂载。")); return;
		}
		// 挂载保留至编辑器退出，供序列随后加载模型、贴图和已烘焙动画。
		if (!bProjectModel && !FPackageName::MountPointExists(ModelRoot)) FPackageName::RegisterMountPoint(ModelRoot, ModelDirectory + TEXT("/"));
		if (!FPackageName::MountPointExists(AssetsRoot)) FPackageName::RegisterMountPoint(AssetsRoot, AssetsDirectory + TEXT("/"));
		ULevelSequence* Sequence = LoadObject<ULevelSequence>(nullptr, *SequencePath);
		UAssetEditorSubsystem* Editors = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>();
		if (!Sequence || !Editors || !Editors->OpenEditorForAsset(Sequence))
		{
			UE_LOG(LogTemp, Error, TEXT("[MMD.OpenProduction] 无法打开作品序列：%s"), *SequencePath); return;
		}
		FString CharacterPreset = TEXT("Original"), StagePreset = TEXT("Studio");
		Report->TryGetStringField(TEXT("character_preset"), CharacterPreset);
		Report->TryGetStringField(TEXT("stage_preset"), StagePreset);
		if (!bNoPreset && !CharacterPreset.IsEmpty()
			&& !CharacterPreset.Equals(TEXT("Original"), ESearchCase::IgnoreCase)
			&& !CharacterPreset.Equals(TEXT("None"), ESearchCase::IgnoreCase))
		{
			const FGuid Binding = FindProductionCharacterBinding(Sequence, MeshPath);
			if (!Binding.IsValid())
			{
				UE_LOG(LogTemp, Warning, TEXT("[MMD.OpenProduction] 作品中未能确定唯一角色绑定，跳过风格恢复：%s"), *SequencePath);
			}
			else if (UMMDStageRenderPreset* PresetObj = LoadObject<UMMDStageRenderPreset>(nullptr, *CharacterPreset))
			{
				UWorld* EditorWorld = GEditor->GetEditorWorldContext().World();
				if (!ApplyProductionCharacterPreset(EditorWorld, Sequence, Binding, MeshPath, PresetObj))
				{
					TWeakObjectPtr<UWorld> WeakWorld(EditorWorld);
					TWeakObjectPtr<ULevelSequence> WeakSequence(Sequence);
					TWeakObjectPtr<UMMDStageRenderPreset> WeakPreset(PresetObj);
					FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
						[WeakWorld, WeakSequence, WeakPreset, Binding, MeshPath, RemainingTries = 12](float) mutable -> bool
						{
							if (!WeakWorld.IsValid() || !WeakSequence.IsValid() || !WeakPreset.IsValid()) return false;
							if (ApplyProductionCharacterPreset(WeakWorld.Get(), WeakSequence.Get(), Binding, MeshPath, WeakPreset.Get())) return false;
							if (--RemainingTries > 0) return true;
							UE_LOG(LogTemp, Warning, TEXT("[MMD.OpenProduction] 未能对当前序列的唯一角色实例恢复风格：%s"), *MeshPath);
							return false;
						}), 0.05f);
				}
			}
		}
		UE_LOG(LogTemp, Display, TEXT("[MMD.OpenProduction] 已打开作品序列：%s（角色预设：%s，舞台/场景：%s）；源模型没有复制或保存。"),
			*SequencePath, *CharacterPreset, *StagePreset);
	}

	FAutoConsoleCommand OpenProductionCommand(TEXT("MMD.OpenProduction"),
		TEXT("MMD.OpenProduction <OutputDir> [-NoPreset]：挂载本地样片报告并打开可编辑 LevelSequence（默认同步应用报告记录的角色风格预设）。"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&OpenMMDProduction));
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDProductionBindingTest, "Ue5MMDTools.Studio.ProductionBinding",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDProductionBindingTest::RunTest(const FString& Parameters)
{
	FPreviewScene::ConstructionValues Values;
	Values.SetCreateDefaultLighting(false).SetCreatePhysicsScene(false).SetEditor(true);
	FPreviewScene Preview(Values);
	UWorld* World = Preview.GetWorld();
	if (!TestNotNull(TEXT("隔离编辑世界"), World)) return false;
	ULevelSequence* Sequence = NewObject<ULevelSequence>();
	Sequence->Initialize();
	UMovieScene* Scene = Sequence->GetMovieScene();
	USkeletalMesh* Mesh = NewObject<USkeletalMesh>();
	Mesh->SetSkeleton(NewObject<USkeleton>());
	const FString MeshPath = Mesh->GetPathName();
	auto* Template = NewObject<ASkeletalMeshActor>(Scene, NAME_None, RF_Transactional);
	Template->GetSkeletalMeshComponent()->SetSkeletalMeshAsset(Mesh);
	const FGuid Binding = Scene->AddSpawnable(TEXT("作品角色"), *Template);
	if (!TestTrue(TEXT("按作品模板匹配唯一绑定"), Binding.IsValid() && FindProductionCharacterBinding(Sequence, MeshPath) == Binding)) return false;
	TestFalse(TEXT("缺少网格路径时不猜测绑定"), FindProductionCharacterBinding(Sequence, FString()).IsValid());
	auto* Neighbor = World->SpawnActor<ASkeletalMeshActor>();
	auto* Character = World->SpawnActor<ASkeletalMeshActor>();
	if (!TestNotNull(TEXT("关卡同模型角色"), Neighbor) || !TestNotNull(TEXT("作品角色"), Character)) return false;
	for (ASkeletalMeshActor* Actor : {Neighbor, Character})
	{
		Actor->GetSkeletalMeshComponent()->UnregisterComponent();
		Actor->GetSkeletalMeshComponent()->SetSkeletalMeshAsset(Mesh);
	}
	FMovieSceneSpawnableAnnotation::Add(Character, Binding, MovieSceneSequenceID::Root, Sequence);
	TestNull(TEXT("角色未生成时不寻找相邻角色"), ResolveProductionCharacter(World, Sequence, Binding, MeshPath, {}));
	TestNull(TEXT("重定向到同网格的关卡角色也不修改"), ResolveProductionCharacter(World, Sequence, Binding, MeshPath, {Neighbor}));
	TestNull(TEXT("同一绑定包含多个对象时不批量修改"), ResolveProductionCharacter(World, Sequence, Binding, MeshPath, {Neighbor, Character}));
	TestNull(TEXT("跳过不同的绑定 ID"), ResolveProductionCharacter(World, Sequence, FGuid::NewGuid(), MeshPath, {Character}));
	TestNull(TEXT("跳过其他序列的实例"), ResolveProductionCharacter(World, NewObject<ULevelSequence>(), Binding, MeshPath, {Character}));
	TestTrue(TEXT("只恢复本序列实际生成的角色"), ResolveProductionCharacter(World, Sequence, Binding, MeshPath, {Character}) == Character->GetSkeletalMeshComponent());
	auto* Other = NewObject<ASkeletalMeshActor>(Scene, NAME_None, RF_Transactional);
	Other->GetSkeletalMeshComponent()->SetSkeletalMeshAsset(Mesh);
	Scene->AddSpawnable(TEXT("第二个同模型角色"), *Other);
	TestFalse(TEXT("同网格绑定不唯一时不自动恢复"), FindProductionCharacterBinding(Sequence, MeshPath).IsValid());
	return true;
}
#endif
