#include "Studio/MMDStudioFileDrop.h"

#include "Studio/MMDStudioService.h"
#include "DesktopPlatformModule.h"
#include "IDesktopPlatform.h"
#include "Framework/Application/SlateApplication.h"
#include "SAssetDropTarget.h"
#include "Sound/SoundBase.h"
#include "Widgets/Input/SButton.h"
#include "Actors/AMMDActor.h"
#include "Animation/AnimSequence.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "FileHelpers.h"
#include "Engine/Level.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Import/MMDModelDataAsset.h"
#include "Import/TMMDMeshBuilder.h"
#include "Input/DragAndDrop.h"
#include "LevelSequence.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "LevelUtils.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "MovieScene.h"
#include "MovieSceneBinding.h"
#include "MovieSceneObjectBindingID.h"
#include "ScopedTransaction.h"
#include "Sections/MovieSceneSkeletalAnimationSection.h"
#include "Selection.h"
#include "Styling/AppStyle.h"
#include "Tracks/MovieSceneSkeletalAnimationTrack.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Text/STextBlock.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInterface.h"
#include "Engine/Texture.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Tests/AutomationEditorCommon.h"
#include "MovieSceneTrack.h"
#include "Stage/MMDStudioStyleState.h"
#endif

// 和网格导入器使用同一份包名规则，导入前检查它将写入的固定目录。
FString FixMMDName(const FString& InName, const FString& Prefix);

namespace MMDStudioFileDrop
{
using FEditor = ULevelSequenceEditorBlueprintLibrary;

static FString SourcePath(USkeletalMesh* Mesh)
{
	const auto* Data = Mesh ? Mesh->GetAssetUserData<UMMDSkeletalMeshUserData>() : nullptr;
	return Data && Data->ModelDataAsset ? Data->ModelDataAsset->SourcePMXFilePath : FString();
}

static bool Recognizes(const FString& File)
{
	const FString Extension = FPaths::GetExtension(File);
	return Extension.Equals(TEXT("pmx"), ESearchCase::IgnoreCase) || Extension.Equals(TEXT("vmd"), ESearchCase::IgnoreCase);
}

// 异步导入器已保存网格和骨架，只补存本次新目录中的贴图和材质，避免下次启动丢失依赖。
static bool SaveNewDependencies(const FString& Root)
{
	TArray<UPackage*> Packages;
	const FString Materials = Root / TEXT("Materials/");
	const FString Textures = Root / TEXT("Textures/");
	FEditorFileUtils::GetDirtyContentPackages(Packages, [&Materials, &Textures](UPackage* Package)
	{
		const FString Name = Package->GetName();
		return !(Name.StartsWith(Materials) || Name.StartsWith(Textures)) || FPackageName::DoesPackageExist(Name);
	});
	return Packages.IsEmpty() || UEditorLoadingAndSavingUtils::SavePackages(Packages, true);
}

static FString ImportVMD(const FString& File, UWorld& World, const PMXDatas* Parsed = nullptr);

static FString Place(USkeletalMesh* Mesh, ULevel* RequestedLevel, const FString& Motion, const PMXDatas* Parsed = nullptr)
{
	if (!Mesh || !Mesh->GetSkeleton()) return TEXT("PMX 导入失败，请查看输出日志。");
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!World || !RequestedLevel || RequestedLevel != World->GetCurrentLevel())
		return TEXT("关卡已切换，保留网格资产，请从内容浏览器拖入。") + Mesh->GetPathName();
	FJsonObject Args, Result;
	FString Error;
	Args.SetStringField(TEXT("asset"), Mesh->GetPathName());
	if (!MMDStudio::Execute(TEXT("actor.spawn"), Args, Result, Error)) return Error + TEXT("  ") + Mesh->GetPathName();
	if (!Motion.IsEmpty())
	{
		const AMMDActor* Actor = GEditor->GetSelectedActorCount() == 1 ? GEditor->GetSelectedActors()->GetTop<AMMDActor>() : nullptr;
		if (!Actor || Actor->GetPathName() != Result.GetStringField(TEXT("actor")) || Actor->GetLevel() != RequestedLevel
			|| Actor->GetMeshComponent()->GetSkeletalMeshAsset() != Mesh)
			return TEXT("已放入角色。选择已改变，请选中该角色后再拖入动作。");
		return TEXT("已放入角色 · ") + ImportVMD(Motion, *World, Parsed);
	}
	return TEXT("已放入角色，拖入动作即可自动创建序列。");
}

static UMovieSceneSkeletalAnimationSection* FacialTarget(ULevelSequence* Sequence, USkeletalMeshComponent* Component)
{
	if (!Sequence || Sequence != FEditor::GetFocusedLevelSequence()) return nullptr;
	const UMovieScene* Scene = Sequence->GetMovieScene();
	if (!Scene || Scene->IsReadOnly()) return nullptr;
	TArray<UMovieSceneSkeletalAnimationSection*> Candidates;
	TArray<UMovieSceneSkeletalAnimationSection*> Selected;
	const auto Selection = FEditor::GetSelectedSections();
	for (const FMovieSceneBinding& Binding : Scene->GetBindings())
	{
		const auto* Track = Scene->FindTrack<UMovieSceneSkeletalAnimationTrack>(Binding.GetObjectGuid());
		if (!Track) continue;
		const auto Objects = FEditor::GetBoundObjects(UE::MovieScene::FRelativeObjectBindingID(Binding.GetObjectGuid()));
		if (!Objects.Contains(Component) && !Objects.Contains(Component->GetOwner())) continue;
		for (UMovieSceneSection* Section : Track->GetAllSections())
		{
			auto* Clip = Cast<UMovieSceneSkeletalAnimationSection>(Section);
			if (!Clip || Clip->IsLocked() || !Clip->IsActive()) continue;
			Candidates.Add(Clip);
			if (Selection.Contains(Clip)) Selected.Add(Clip);
		}
	}
	if (Selected.Num() == 1) return Selected[0];
	return Candidates.Num() == 1 ? Candidates[0] : nullptr;
}

static FString AddFacial(const VMDData& Data, const FMMDAnimationImportContext& Context, USkeletalMeshComponent* Component)
{
	UMovieSceneSkeletalAnimationSection* Clip = FacialTarget(FEditor::GetCurrentLevelSequence(), Component);
	UAnimSequence* Original = Clip ? Cast<UAnimSequence>(Clip->GetAnimation()) : nullptr;
	if (!Original || Original->GetSkeleton() != Context.Skeleton)
		return TEXT("检测到纯表情，请先为当前角色添加动作。有多个片段时，在 Sequencer 选中其中一个再拖入。");
	FMMDAnimationImportSettings Settings;
	Settings.bImportBoneTracks = false;
	Settings.bBakeMMDIKToFK = false;
	FMMDAnimationImportReport Report;
	if (!TMMDMeshBuilder::AnalyzeVMDAnimationImport(Data, Context, Settings, Report) || Report.MatchedMorphTrackCount == 0)
		return TEXT("当前角色没有匹配的表情曲线。");
	IAssetTools& Tools = FAssetToolsModule::GetModule().Get();
	FString PackageName, Name;
	Tools.CreateUniqueAssetName(TEXT("/Game/MMDStudio/Animation/") + Original->GetName(), TEXT("_Face"), PackageName, Name);
	auto* Copy = Cast<UAnimSequence>(Tools.DuplicateAsset(Name, FPackageName::GetLongPackagePath(PackageName), Original));
	if (!Copy || !TMMDMeshBuilder::AppendVMDMorphCurvesToAnimSequence(Copy, Data, Context, Settings, &Report))
		return TEXT("未能写入表情副本，原动作保持不变。");
	{
		const FScopedTransaction Transaction(NSLOCTEXT("MMDStudio", "AttachFace", "绑定表情动作副本"));
		Clip->Modify();
		Clip->Params.Animation = Copy;
		Clip->MarkAsChanged();
	}
	FEditor::RefreshCurrentLevelSequence();
	return TEXT("已在当前片段使用表情副本 ") + Copy->GetName();
}

static FString AddMotion(const FString& File, const VMDData& Data, AActor* Actor, USkeletalMeshComponent* Component, const PMXDatas* Parsed)
{
	USkeletalMesh* Mesh = Component ? Component->GetSkeletalMeshAsset() : nullptr;
	if (!Mesh || !Mesh->GetSkeleton()) return TEXT("请先在关卡中选中一个带骨骼网格的角色。");
	FString PMX = SourcePath(Mesh);
	if (PMX.IsEmpty())
		if (auto* MMD = Cast<AMMDActor>(Actor)) PMX = MMD->SourcePMXFilePath;
	FMMDAnimationImportContext Context;
	FMMDAnimationImportReport Report;
	if (!TMMDMeshBuilder::BuildAnimationImportContext(Mesh, Parsed ? Parsed : TMMDMeshBuilder::GetOrParsePMXData(PMX), PMX, File, Context, &Report))
		return TEXT("无法建立该角色的 VMD 导入上下文。");
	if (Data.BoneKeyframes.IsEmpty()) return AddFacial(Data, Context, Component);
	UAnimSequence* Animation = TMMDMeshBuilder::BuildVMDAnimation(Data, Context, FMMDAnimationImportSettings(), &Report);
	if (!Animation) return Report.Errors.IsEmpty() ? TEXT("VMD 动作导入失败。") : Report.Errors[0];
	FJsonObject Args, Result;
	FString Error;
	Args.SetStringField(TEXT("actor"), Actor->GetPathName());
	Args.SetStringField(TEXT("asset"), Animation->GetPathName());
	if (!MMDStudio::Execute(TEXT("motion.apply"), Args, Result, Error))
		return Error + TEXT("  已创建动作 ") + Animation->GetPathName();
	return TEXT("已添加动作 · ") + Animation->GetName();
}

static FString ImportVMD(const FString& File, UWorld& World, const PMXDatas* Parsed)
{
	TVMDParser Parser;
	if (!Parser.ParseVMDFile(File)) return TEXT("无法解析 VMD 文件。");
	VMDData& Data = Parser.VMDInfo;
	AActor* Actor = GEditor->GetSelectedActorCount() == 1 ? GEditor->GetSelectedActors()->GetTop<AActor>() : nullptr;
	USkeletalMeshComponent* Mesh = nullptr;
	if (IsValid(Actor) && Actor->GetWorld() == &World && !Actor->HasAnyFlags(RF_Transient) && !FLevelUtils::IsLevelLocked(Actor->GetLevel()))
	{
		TInlineComponentArray<USkeletalMeshComponent*> Components(Actor);
		for (USkeletalMeshComponent* Part : Components)
		{
			if (!Part->GetSkeletalMeshAsset()) continue;
			if (Mesh) { Mesh = nullptr; break; }
			Mesh = Part;
		}
	}
	TArray<FString> Messages;
	if (!Data.BoneKeyframes.IsEmpty() || !Data.MorphKeyframes.IsEmpty()) Messages.Add(AddMotion(File, Data, Actor, Mesh, Parsed));
	if (!Data.CameraKeyframes.IsEmpty())
	{
		ULevelSequence* Current = FEditor::GetCurrentLevelSequence();
		FString Error;
		ULevelSequence* Camera = ImportCamera(File, MoveTemp(Data.CameraKeyframes), Error);
		if (!Camera) Messages.Add(Error);
		else if (Current && Current == FEditor::GetFocusedLevelSequence() && AttachCamera(Camera, Current, Mesh ? Mesh->GetComponentTransform() : FTransform::Identity, Error))
		{
			FEditor::RefreshCurrentLevelSequence();
			Messages.Add(TEXT("已将 VMD 镜头加入 ") + Current->GetName());
		}
		else
		{
			if (!Current) FEditor::OpenLevelSequence(Camera);
			Messages.Add(Error + TEXT(" 已生成独立镜头序列 ") + Camera->GetPathName());
		}
	}
	return Messages.IsEmpty() ? TEXT("未找到动作、表情或相机帧。") : FString::Join(Messages, TEXT("\n"));
}

class SFileDrop final : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SFileDrop) {}
	SLATE_END_ARGS()

	void Construct(const FArguments&)
	{
		ChildSlot[SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[SNew(SAssetDropTarget)
				.OnAreAssetsAcceptableForDrop_Lambda([](TArrayView<FAssetData> Assets){ return Assets.Num() == 1; })
				.OnAssetsDropped_Lambda([this](const FDragDropEvent&, TArrayView<FAssetData> Assets)
				{
					if (Assets.Num() == 1) AddAsset(Assets[0]);
				})
				[SNew(SButton).HAlign(HAlign_Center).ContentPadding(FMargin(12,14))
					.IsEnabled_Lambda([this]() { return !ImportHandle; })
					.ButtonColorAndOpacity(FLinearColor(.12f,.43f,.78f))
					.OnClicked_Lambda([this]()
					{
						TArray<FString> Files;
						IDesktopPlatform* Desktop = FDesktopPlatformModule::Get();
						if (Desktop && Desktop->OpenFileDialog(FSlateApplication::Get().FindBestParentWindowHandleForDialogs(AsShared()),
							TEXT("选择角色、动作或两者一起导入"), TEXT(""), TEXT(""), TEXT("MMD (*.pmx;*.vmd)|*.pmx;*.vmd"), EFileDialogFlags::Multiple, Files))
							ImportFiles(Files);
						return FReply::Handled();
					})
					[SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
						[SNew(STextBlock).Font(FAppStyle::GetFontStyle("BoldFont")).Text_Lambda([this]()
						{
							if (ImportHandle) return ImportHandle->GetProgressText();
							const bool bActor = GEditor && GEditor->GetSelectedActorCount() == 1 && GEditor->GetSelectedActors()->GetTop<AMMDActor>();
							return FText::FromString(bActor ? TEXT("拖入动作或点击选择文件") : TEXT("拖入角色或点击选择文件"));
						})]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,5,0,0)
						[SNew(STextBlock).AutoWrapText(true).Justification(ETextJustify::Center).Text(FText::FromString(TEXT("可同时拖入一个 PMX 和一个 VMD")))]]]]
			+ SVerticalBox::Slot().AutoHeight()
			[SNew(STextBlock).AutoWrapText(true).Margin(FMargin(0,6)).Text_Lambda([this](){return FText::FromString(Status);})
				.Visibility_Lambda([this](){return Status.IsEmpty()?EVisibility::Collapsed:EVisibility::Visible;})]];
	}

	virtual FReply OnDragOver(const FGeometry&, const FDragDropEvent& Event) override
	{
		auto Op = Event.GetOperationAs<FExternalDragOperation>();
		return Op && Op->HasFiles() && Op->GetFiles().ContainsByPredicate(Recognizes) ? FReply::Handled() : FReply::Unhandled();
	}

	virtual FReply OnDrop(const FGeometry&, const FDragDropEvent& Event) override
	{
		auto Op = Event.GetOperationAs<FExternalDragOperation>();
		if (!Op || !Op->HasFiles() || !Op->GetFiles().ContainsByPredicate(Recognizes)) return FReply::Unhandled();
		ImportFiles(Op->GetFiles());
		return FReply::Handled();
	}

private:
	void AddAsset(const FAssetData& Asset)
	{
		if (ImportHandle) { Status = TEXT("请等待模型完成导入。"); return; }
		const FString Action = Asset.IsInstanceOf<UAnimSequence>() ? TEXT("motion.apply") : Asset.IsInstanceOf<USoundBase>() ? TEXT("sequence.audio")
			: Asset.IsInstanceOf<ULevelSequence>() ? TEXT("sequence.open") : TEXT("actor.spawn");
		FJsonObject Args, Result;
		Args.SetStringField(TEXT("asset"), Asset.GetSoftObjectPath().ToString());
		if (MMDStudio::Execute(Action, Args, Result, Status))
			Status = Result.HasField(TEXT("warning")) ? Result.GetStringField(TEXT("warning")) : TEXT("已载入 · ") + Asset.AssetName.ToString();
	}

	void ImportFiles(TConstArrayView<FString> Files)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (ImportHandle) Status = TEXT("正在导入 PMX，请等待完成后再拖入下一个文件。");
		else if (!World || !World->GetCurrentLevel() || GEditor->PlayWorld || GEditor->IsTransactionActive() || FLevelUtils::IsLevelLocked(World->GetCurrentLevel()))
			Status = TEXT("请退出运行或编辑操作，并解锁当前层级。");
		else
		{
			FString Model, Motion;
			for (const FString& Input : Files)
			{
				const bool bPMX = Input.EndsWith(TEXT(".pmx"), ESearchCase::IgnoreCase);
				FString& File = bPMX ? Model : Motion;
				if (!Recognizes(Input) || !File.IsEmpty()) { Status = TEXT("每次可选一个 PMX、一个 VMD，或两者一起。"); return; }
				File = FPaths::ConvertRelativePathToFull(Input);
				FPaths::NormalizeFilename(File);
				if (!FPaths::FileExists(File)) { Status = TEXT("找不到文件  ") + FPaths::GetCleanFilename(File); return; }
			}
			if (!Model.IsEmpty()) ImportPMX(Model, *World->GetCurrentLevel(), Motion);
			else if (!Motion.IsEmpty()) Status = ImportVMD(Motion, *World);
		}
	}

#if WITH_DEV_AUTOMATION_TESTS
	friend class FMMDStudioFileDropTest;
#endif
	FString Status;
	TSharedPtr<FMMDAsyncMeshImportHandle> ImportHandle;

	void ImportPMX(const FString& File, ULevel& Level, const FString& Motion)
	{
		const FString Name = FixMMDName(FPaths::GetBaseFilename(File), FString());
		const FString Root = TEXT("/Game/MMDModels/") + Name;
		const FString MeshPackage = Root / TEXT("Model") / Name;
		const FString ObjectPath = MeshPackage + TEXT(".") + Name;
		if (!FPackageName::IsValidObjectPath(ObjectPath)) { Status = TEXT("模型文件名无法用作 UE 资产名，请重命名后重试。"); return; }
		if (FPackageName::DoesPackageExist(MeshPackage) || FindPackage(nullptr, *MeshPackage))
		{
			USkeletalMesh* Existing = LoadObject<USkeletalMesh>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
			if (Existing && !SourcePath(Existing).IsEmpty() && FPaths::IsSamePath(File, SourcePath(Existing)))
			{
				Status = TEXT("复用已有资产。") + Place(Existing, &Level, Motion);
				return;
			}
		}
		const FString Folder = FPackageName::LongPackageNameToFilename(Root);
		if (FPaths::DirectoryExists(Folder) || FAssetRegistryModule::GetRegistry().HasAssets(FName(*Root), true) || FindPackage(nullptr, *MeshPackage))
		{
			Status = TEXT("同名导入目录已存在，请从内容浏览器拖入已有模型，或重命名源文件。") + Root;
			return;
		}
		TWeakPtr<SFileDrop> Weak = SharedThis(this);
		const TWeakObjectPtr<ULevel> Target(&Level);
		const TWeakObjectPtr<ULevelSequence> Sequence(FEditor::GetCurrentLevelSequence());
		ImportHandle = TMMDMeshBuilder::ImportSkeletalMeshFromPMXAsync(File, Root, Name,
			[Weak, Target, Root, Sequence, Motion](USkeletalMesh* Mesh, const PMXDatas* Parsed)
			{
				const bool bSaved = !Mesh || SaveNewDependencies(Root);
				const bool bChanged = !Motion.IsEmpty() && (Sequence.IsStale() || Sequence.Get() != FEditor::GetCurrentLevelSequence());
				FString Message = Place(Mesh, Target.Get(), bChanged ? FString() : Motion, Parsed);
				if (bChanged) Message += TEXT(" 当前序列已切换，请重新拖入 VMD。");
				if (!bSaved) Message += TEXT(" 材质或贴图未能全部保存，请检查输出日志并保存模型目录。");
				if (TSharedPtr<SFileDrop> Panel = Weak.Pin())
				{
					Panel->ImportHandle.Reset();
					Panel->Status = Message;
				}
			});
		Status = ImportHandle ? TEXT("正在异步导入 ") + Name : FString(TEXT("当前已有模型正在导入，请稍后重试。"));
	}
};

TSharedRef<SWidget> MakePanel()
{
	return SNew(SFileDrop);
}

#if WITH_DEV_AUTOMATION_TESTS
static bool DropExternalFile(SFileDrop& Panel, const FString& File)
{
	const FDragDropEvent Event(FPointerEvent(), FExternalDragOperation::NewFiles({File}));
	return Panel.OnDragOver(FGeometry(), Event).IsEventHandled() && Panel.OnDrop(FGeometry(), Event).IsEventHandled();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioFileDropTest, "Ue5MMDTools.Studio.FileDrop",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioFileDropTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("识别大写 PMX"), Recognizes(TEXT("D:/素材/示例.PMX")));
	TestTrue(TEXT("识别带空格的 VMD"), Recognizes(TEXT("D:/素材/Motion 1.vmd")));
	TestFalse(TEXT("不接管其他拖放"), Recognizes(TEXT("D:/素材/动作.vmd.txt")));
	FString Error;
	TestNull(TEXT("空镜头不生成资产"), ImportCamera(TEXT("Empty.vmd"), {}, Error));
	TestFalse(TEXT("无目标序列不导入镜头"), AttachCamera(nullptr, nullptr, FTransform::Identity, Error));

	FString PMX, VMD;
	FParse::Value(FCommandLine::Get(), TEXT("MMDStudioTestPMX="), PMX);
	FParse::Value(FCommandLine::Get(), TEXT("MMDStudioTestVMD="), VMD);
	if (PMX.IsEmpty() && VMD.IsEmpty()) return true;
	if (!TestTrue(TEXT("请同时指定有效的测试 PMX 与动作 VMD"), PMX.EndsWith(TEXT(".pmx")) && VMD.EndsWith(TEXT(".vmd"))
		&& FPaths::FileExists(PMX) && FPaths::FileExists(VMD))) return false;
	if (!TestTrue(TEXT("真实拖放测试需要空闲的编辑器和未打开序列的关卡"), GEditor && !IsRunningCommandlet()
		&& !GEditor->PlayWorld && GEditor->GetEditorWorldContext().World() && !FEditor::GetCurrentLevelSequence())) return false;
	PMX = FPaths::ConvertRelativePathToFull(PMX);
	if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioTrialShot")))
	{
		if (!TestTrue(TEXT("试拍流程仅在隔离进程的空关卡中测试"), FApp::IsUnattended()
			&& FParse::Param(FCommandLine::Get(), TEXT("MMDStudioTestSandbox"))
			&& FParse::Param(FCommandLine::Get(), TEXT("MMDStudioPairedImport"))
			&& FParse::Param(FCommandLine::Get(), TEXT("NoRestoreOpenAssetTabs"))
			&& FAutomationEditorCommonUtils::CreateNewMap())) return false;
	}
	const FString Root = TEXT("/Game/MMDModels/") + FixMMDName(FPaths::GetBaseFilename(PMX), FString());
	if (!TestTrue(TEXT("测试模型资产目录有效"), FPackageName::IsValidLongPackageName(Root))) return false;
	struct FImportMount
	{
		FString Path, Directory;
		~FImportMount() { if (!Path.IsEmpty()) FPackageName::UnRegisterMountPoint(Path, Directory); }
	};
	const auto Mount = MakeShared<FImportMount>();
	if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioTestSandbox")))
	{
		if (!TestFalse(TEXT("只在未占用的模型名下测试"), FPaths::DirectoryExists(FPackageName::LongPackageNameToFilename(Root))
			|| FPackageName::MountPointExists(Root + TEXT("/")) || FAssetRegistryModule::GetRegistry().HasAssets(FName(*Root), true))) return false;
		// 注册挂载点会创建目录。挂在模型目录的上一级，保持新模型名尚未占用。
		if (!TestTrue(TEXT("仅限独立后台测试进程"), FApp::IsUnattended() && FParse::Param(FCommandLine::Get(), TEXT("NoRestoreOpenAssetTabs")))) return false;
		Mount->Path = TEXT("/Game/MMDModels/");
		Mount->Directory = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("StudioTests/Import") / FGuid::NewGuid().ToString(EGuidFormats::Digits)) + TEXT("/");
		FPackageName::RegisterMountPoint(Mount->Path, Mount->Directory);
		if (!TestTrue(TEXT("测试网格写入 Saved"), FPaths::IsUnderDirectory(FPaths::ConvertRelativePathToFull(
			FPackageName::LongPackageNameToFilename(Root / TEXT("Model/Test"))), Mount->Directory))) return false;
	}
	AddInfo(TEXT("[MMDStudio.FileDrop] ModelRoot=") + FPaths::ConvertRelativePathToFull(FPackageName::LongPackageNameToFilename(Root)));
	const TSharedRef<SFileDrop> Panel = SNew(SFileDrop);
	const TWeakObjectPtr<ULevel> Level(GEditor->GetEditorWorldContext().World()->GetCurrentLevel());
	const double Start = FPlatformTime::Seconds();
	const bool bPair = FParse::Param(FCommandLine::Get(), TEXT("MMDStudioPairedImport"));
	if (bPair)
	{
		const FDragDropEvent Event(FPointerEvent(), FExternalDragOperation::NewFiles({VMD, PMX}));
		if (!TestTrue(TEXT("同时拖入动作和模型"), Panel->OnDrop(FGeometry(), Event).IsEventHandled())) return false;
	}
	else if (!TestTrue(TEXT("外部 PMX 拖入"), DropExternalFile(*Panel, PMX))) return false;
	const bool bReuse = FParse::Param(FCommandLine::Get(), TEXT("MMDStudioReuseTest"));
	if (bReuse && !TestTrue(TEXT("同源模型复用磁盘资产"), !Panel->ImportHandle && Panel->Status.StartsWith(TEXT("复用已有资产")))) return false;
	if (!bReuse && !Panel->ImportHandle)
	{
		AddError(TEXT("未启动异步导入，请使用未导入过的模型名。") + Panel->Status);
		return false;
	}
	const double Deadline = FPlatformTime::Seconds() + 300.0;
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Panel, Level, PMX, VMD, Deadline, Start, Mount, bPair,
		Subject = TWeakObjectPtr<AMMDActor>(), MotionDeadline = 0.0, Trial = 0, Title = FString(), CameraPath = FString(),
		OriginalClip = TWeakObjectPtr<UMovieSceneSkeletalAnimationSection>()]() mutable
	{
		if (Panel->ImportHandle)
		{
			if (FPlatformTime::Seconds() < Deadline) return false;
			Panel->ImportHandle->Cancel();
			AddError(TEXT("PMX 异步导入超时。") + Panel->Status);
			return true;
		}
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!TestTrue(TEXT("测试过程中仍在原关卡"), Level.IsValid() && World && Level.Get() == World->GetCurrentLevel())) return true;
		if (MotionDeadline == 0.0)
		{
			AddInfo(FString::Printf(TEXT("[MMDStudio.FileDrop] %s=%.3f"), bPair ? TEXT("pair_ready_ms") : TEXT("pmx_ready_ms"), (FPlatformTime::Seconds() - Start) * 1000.0));
			AMMDActor* Actor = GEditor->GetSelectedActorCount() == 1 ? GEditor->GetSelectedActors()->GetTop<AMMDActor>() : nullptr;
			if (!TestTrue(TEXT("导入后在原关卡仅选中新增 MMD 角色。") + Panel->Status, Actor && Actor->GetLevel() == Level.Get())) return true;
			USkeletalMesh* Mesh = Actor->GetMeshComponent()->GetSkeletalMeshAsset();
			const auto* Meta = Mesh ? Mesh->GetAssetUserData<UMMDSkeletalMeshUserData>() : nullptr;
			if (!TestTrue(TEXT("PMX 来源匹配且包含已导入的刚体"), Meta && Meta->ModelDataAsset
				&& FPaths::IsSamePath(SourcePath(Mesh), PMX) && !Meta->ModelDataAsset->Rigids.IsEmpty())) return true;
			int32 MaterialCount = 0, TextureCount = 0;
			int32 ClassicOpaque = 0, ClassicTranslucent = 0;
			const bool bCheckClassic = FParse::Param(FCommandLine::Get(), TEXT("MMDStudioClassicTest"));
			for (const auto& Slot : Mesh->GetMaterials())
			{
				const auto* Material = Slot.MaterialInterface.Get();
				if (!Material || !Material->GetPathName().StartsWith(TEXT("/Game/MMDModels/"))) continue;
				++MaterialCount;
				if (bCheckClassic)
				{
					const auto* Instance = Cast<UMaterialInstance>(Material);
					const FName Parent = Instance && Instance->Parent ? Instance->Parent->GetFName() : NAME_None;
					if (Material->GetBlendMode() == BLEND_Opaque && Parent == TEXT("M_MMDStandard_Opaque")) ++ClassicOpaque;
					if (Material->GetBlendMode() == BLEND_Translucent && Parent == TEXT("M_MMDStandard_Translucent")) ++ClassicTranslucent;
				}
				TestTrue(TEXT("角色材质已落盘"), FPackageName::DoesPackageExist(Material->GetOutermost()->GetName()));
				UTexture* Texture = nullptr;
				if (Material->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("BaseColorMap")), Texture)
					&& Texture && Texture->GetPathName().StartsWith(TEXT("/Game/MMDModels/")))
				{
					++TextureCount;
					TestTrue(TEXT("底图已落盘"), FPackageName::DoesPackageExist(Texture->GetOutermost()->GetName()));
				}
			}
			AddInfo(FString::Printf(TEXT("[MMDStudio.FileDrop] MaterialSlots=%d TexturedSlots=%d"), MaterialCount, TextureCount));
			if (bCheckClassic)
			{
				AddInfo(FString::Printf(TEXT("[MMDStudio.FileDrop] ClassicOpaque=%d ClassicTranslucent=%d"), ClassicOpaque, ClassicTranslucent));
				TestEqual(TEXT("默认按透明需求绑定经典 MMD 父材质"), ClassicOpaque + ClassicTranslucent, Mesh->GetMaterials().Num());
			}
			if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioTexturedTest")))
				TestTrue(TEXT("带贴图测试模型保留材质和底图"), MaterialCount == Mesh->GetMaterials().Num() && TextureCount > 0);
			if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioReuseTest"))) return true;
			AddInfo(FString::Printf(TEXT("[MMDStudio.FileDrop] Actor=%s Mesh=%s Rigids=%d"), *Actor->GetPathName(), *Mesh->GetPathName(), Meta->ModelDataAsset->Rigids.Num()));
			Subject = Actor;
			if (!bPair)
			{
				if (!TestNull(TEXT("不向用户已打开的序列写入测试动作"), FEditor::GetCurrentLevelSequence())) return true;
				const double MotionStart = FPlatformTime::Seconds();
				if (!TestTrue(TEXT("外部 VMD 拖入"), DropExternalFile(*Panel, VMD))) return true;
				AddInfo(FString::Printf(TEXT("[MMDStudio.FileDrop] vmd_apply_ms=%.3f"), (FPlatformTime::Seconds() - MotionStart) * 1000.0));
			}
			MotionDeadline = FPlatformTime::Seconds() + 15.0;
			return false;
		}
		if (!TestTrue(TEXT("VMD 导入后角色仍在关卡"), Subject.IsValid() && Subject->GetLevel() == Level.Get())) return true;
		ULevelSequence* Sequence = FEditor::GetCurrentLevelSequence();
		USkeletalMeshComponent* Component = Subject->GetMeshComponent();
		if (Trial > 0)
		{
			if (!TestNotNull(TEXT("试拍未关闭 Sequencer"), Sequence)) return true;
			if (GEditor->IsTransactionActive())
			{
				if (FPlatformTime::Seconds() < MotionDeadline) return false;
				AddError(TEXT("等待 Sequencer 结束编辑超时 · ") + GEditor->GetTransactionName().ToString());
				return true;
			}
			UMovieSceneTrack* Track = Sequence->GetMovieScene()->GetCameraCutTrack();
			AddInfo(FString::Printf(TEXT("试拍步骤 %d · %s"), Trial, *GEditor->GetTransactionName().ToString()));
			if (Trial == 1)
			{
				TestTrue(TEXT("首次试拍后角色仍是唯一选择"), Subject->IsSelected() && GEditor->GetSelectedActorCount() == 1);
				if (!TestEqual(TEXT("没有额外撤销层"), GEditor->GetTransactionName().ToString(), Title)
					|| !TestTrue(TEXT("撤销试拍"), GEditor->UndoTransaction())) return true;
			}
			else if (Trial == 2)
			{
				TestTrue(TEXT("还原空切镜"), !Track || Track->GetAllSections().IsEmpty());
				TestFalse(TEXT("还原角色原材质"), Component->GetAssetUserData<UMMDStudioStyleState>() != nullptr);
				TestTrue(TEXT("保留导入动作"), OriginalClip.IsValid() && FacialTarget(Sequence, Component) == OriginalClip.Get());
				if (!TestTrue(TEXT("重做试拍"), GEditor->RedoTransaction())) return true;
			}
			else
			{
				FJsonObject Args, Result;
				FString Why;
				if (Trial == 3)
				{
					if (!TestTrue(TEXT("重做试拍恢复一个切镜"), Track && Track->GetAllSections().Num() == 1)) return true;
					const auto* Cut = Track->GetAllSections()[0];
					Args.SetStringField(TEXT("actor"), Subject->GetPathName());
					if (!MMDStudio::Execute(TEXT("scene.studio"), Args, Result, Why)) { AddError(Why); return true; }
					TestTrue(TEXT("保留原切镜和材质"), !Result.GetBoolField(TEXT("styled")) && !Result.HasField(TEXT("binding"))
						&& Track->GetAllSections().Num() == 1 && Track->GetAllSections()[0] == Cut && CameraPath == Result.GetStringField(TEXT("actor")));
				}
				else
				{
					Args.SetStringField(TEXT("actor"), CameraPath);
					Args.SetBoolField(TEXT("game"), true);
					if (!GUsingNullRHI && !MMDStudio::Execute(TEXT("viewport.look"), Args, Result, Why)) AddError(Why);
					Args = FJsonObject();
					Args.SetNumberField(TEXT("frame"), 60);
					if (!MMDStudio::Execute(TEXT("sequence.seek"), Args, Result, Why)) AddError(Why);
					// 编辑器的撤销、重做会清除选择，下一项面板测试需要明确选中已导入角色。
					GEditor->SelectNone(false, true);
					GEditor->SelectActor(Subject.Get(), true, true);
					return true;
				}
			}
			++Trial;
			return false;
		}
		UMovieSceneSkeletalAnimationSection* Clip = FacialTarget(Sequence, Component);
		if (!Clip && FPlatformTime::Seconds() < MotionDeadline) return false;
		if (!TestNotNull(TEXT("当前序列中存在绑定到导入角色的动作片段。") + Panel->Status, Clip)) return true;
		const auto* Motion = Cast<UAnimSequence>(Clip->GetAnimation());
		if (!TestTrue(TEXT("动作骨架匹配、片段有效且已写入新资产"), Motion && Motion->GetPlayLength() > 0.f
			&& Motion->GetSkeleton() == Component->GetSkeletalMeshAsset()->GetSkeleton() && !Clip->GetRange().IsEmpty()
			&& FPackageName::DoesPackageExist(Motion->GetOutermost()->GetName()))) return true;
		GEditor->SelectNone(false, true);
		GEditor->SelectActor(Subject.Get(), true, true);
		TestTrue(TEXT("保留唯一选中的导入角色"), GEditor->GetSelectedActorCount() == 1 && Subject->IsSelected());
		AddInfo(FString::Printf(TEXT("[MMDStudio.FileDrop] Motion=%s Sequence=%s Duration=%.3fs"),
			*Motion->GetPathName(), *Sequence->GetPathName(), Motion->GetPlayLength()));
		if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioTrialShot")))
		{
			FJsonObject Args, Result;
			FString Why;
			if (!MMDStudio::Execute(TEXT("scene.studio"), Args, Result, Why)) { AddError(Why); return true; }
			auto* Track = Sequence->GetMovieScene()->GetCameraCutTrack();
			if (!TestTrue(TEXT("一键绑定相机并配置默认材质、Lumen 和清昼"), Track && Track->GetAllSections().Num() == 1
				&& Result.HasField(TEXT("binding")) && Result.GetBoolField(TEXT("styled"))
				&& Result.GetStringField(TEXT("quality")) == TEXT("lumen") && Result.GetStringField(TEXT("grade")) == TEXT("daylight"))) return true;
			CameraPath = Result.GetStringField(TEXT("actor"));
			Args.SetStringField(TEXT("actor"), CameraPath);
			if (!GUsingNullRHI && !MMDStudio::Execute(TEXT("viewport.look"), Args, Result, Why)) AddError(Why);
			Title = GEditor->GetTransactionName().ToString();
			AddInfo(FString::Printf(TEXT("试拍当帧 · %s · Active=%d"), *Title, int32(GEditor->IsTransactionActive())));
			OriginalClip = Clip;
			MotionDeadline = FPlatformTime::Seconds() + 15.;
			Trial = 1;
			return false;
		}
		return true;
	}));
	return true;
}
#endif
}
