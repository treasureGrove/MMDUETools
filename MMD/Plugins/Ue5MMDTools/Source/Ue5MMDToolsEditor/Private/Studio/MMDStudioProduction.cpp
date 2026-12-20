#include "Studio/MMDStudioProduction.h"

#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "Audio.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Camera/CameraActor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "FileHelpers.h"
#include "Engine/Level.h"
#include "Selection.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/Docking/TabManager.h"
#include "LevelSequence.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "LevelUtils.h"
#include "Misc/PackageName.h"
#include "MoviePipelineEditorBlueprintLibrary.h"
#include "MoviePipelinePrimaryConfig.h"
#include "MoviePipelineQueue.h"
#include "MoviePipelineQueueSubsystem.h"
#include "MovieScene.h"
#include "MovieSceneSequencePlayer.h"
#include "MovieSceneObjectBindingID.h"
#include "MovieSceneSequence.h"
#include "PropertyCustomizationHelpers.h"
#include "Studio/MMDStudioService.h"
#include "Widgets/Layout/SExpandableArea.h"
#include "Widgets/Layout/SScrollBox.h"
#include "ScopedTransaction.h"
#include "Sections/MovieSceneCameraCutSection.h"
#include "Sound/SoundBase.h"
#include "Tracks/MovieSceneAudioTrack.h"
#include "Tracks/MovieSceneCameraCutTrack.h"
#include "Tracks/MovieSceneSkeletalAnimationTrack.h"
#include "UObject/Package.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "CineCameraActor.h"
#include "Misc/AutomationTest.h"
#include "PreviewScene.h"
#include "Sound/SoundWave.h"
#endif

#define LOCTEXT_NAMESPACE "MMDStudioProduction"

namespace MMDStudioProduction
{
namespace Private
{
	using FSequenceEditor = ULevelSequenceEditorBlueprintLibrary;

	static bool Fail(FString& Error, const FString& Message)
	{
		Error = Message;
		return false;
	}

	static FString Param(const FJsonObject& Args, const TCHAR* Key)
	{
		FString Value;
		Args.TryGetStringField(Key, Value);
		return Value;
	}

	template<typename T>
	static T* ResolveAsset(const FString& Path)
	{
		if (Path.Len() >= NAME_SIZE || !FPackageName::IsValidObjectPath(Path) || Path.Contains(TEXT(":"))) return nullptr;
		return LoadObject<T>(nullptr, *Path, nullptr, LOAD_NoWarn);
	}

	static AActor* GetActor(UWorld& World, const FJsonObject& Args)
	{
		AActor* Actor = nullptr;
		if (Args.HasField(TEXT("actor")))
		{
			const FString Path = Param(Args, TEXT("actor"));
			for (TActorIterator<AActor> It(&World); It; ++It)
				if (It->GetPathName() == Path) { Actor = *It; break; }
		}
		else if (GEditor->GetSelectedActorCount() == 1)
		{
			Actor = GEditor->GetSelectedActors()->GetTop<AActor>();
		}
		return IsValid(Actor) && Actor->GetWorld() == &World && !Actor->HasAnyFlags(RF_Transient)
			&& !Actor->ActorHasTag(TEXT("SequencerActor")) && Actor->GetLevel() && !FLevelUtils::IsLevelLocked(Actor->GetLevel()) ? Actor : nullptr;
	}

	static ULevelSequence* NewSequence(double Seconds)
	{
		FString PackageName, Name;
		FAssetToolsModule::GetModule().Get().CreateUniqueAssetName(TEXT("/Game/MMDStudio/LS_MMD"), TEXT(""), PackageName, Name);
		UPackage* Package = CreatePackage(*PackageName);
		ULevelSequence* Sequence = NewObject<ULevelSequence>(Package, *Name, RF_Public | RF_Standalone | RF_Transactional);
		Sequence->Initialize();
		UMovieScene* Scene = Sequence->GetMovieScene();
		Scene->SetDisplayRate(FFrameRate(30, 1));
		Scene->SetPlaybackRange(FFrameNumber(0), FMath::Max(1, Scene->GetTickResolution().AsFrameTime(Seconds).CeilToFrame().Value));
		Scene->SetWorkingRange(-0.5, Seconds + 0.5);
		Scene->SetViewRange(-0.1, Seconds + 0.1);
		FAssetRegistryModule::AssetCreated(Sequence);
		Sequence->MarkPackageDirty();
		return Sequence;
	}

	static bool HasActiveCamera(const UMovieScene& Scene)
	{
		const UMovieSceneTrack* Cuts = Scene.GetCameraCutTrack();
		if (!Cuts || Cuts->IsEvalDisabled()) return false;
		for (const UMovieSceneSection* Section : Cuts->GetAllSections())
		{
			const auto* Cut = Cast<UMovieSceneCameraCutSection>(Section);
			if (Cut && Cut->IsActive() && Cut->GetCameraBindingID().IsValid() && Cut->GetRange().Overlaps(Scene.GetPlaybackRange())) return true;
		}
		return false;
	}

	static bool Saved(const UObject& Object)
	{
		const UPackage* Package = Object.GetOutermost();
		return !Package->IsDirty() && FPackageName::DoesPackageExist(Package->GetName());
	}

	static bool Queue(UWorld& World, ULevelSequence& Sequence, const FJsonObject& Args, FJsonObject& Result, FString& Error)
	{
		if (!Saved(World) || !Saved(Sequence)) return Fail(Error, TEXT("请先保存当前关卡和关卡序列，再加入渲染队列。"));
		for (ULevel* Level : World.GetLevels())
		{
			if (!Level) continue;
			if (Level->GetOutermost()->IsDirty()) return Fail(Error, TEXT("请先保存修改过的子关卡。"));
			for (const UPackage* External : Level->GetOutermost()->GetExternalPackages())
				if (External && External->IsDirty()) return Fail(Error, TEXT("请先保存关卡外部 Actor。"));
		}
		if (!HasActiveCamera(*Sequence.GetMovieScene())) return Fail(Error, TEXT("请先在播放区间内绑定镜头。"));
		UMoviePipelinePrimaryConfig* Preset = nullptr;
		if (Args.HasField(TEXT("preset")))
		{
			Preset = ResolveAsset<UMoviePipelinePrimaryConfig>(Param(Args, TEXT("preset")));
			if (!Preset || !Saved(*Preset)) return Fail(Error, TEXT("请选择已保存的 Movie Pipeline Primary Config 渲染预设。"));
		}
		auto* Subsystem = GEditor->GetEditorSubsystem<UMoviePipelineQueueSubsystem>();
		if (!Subsystem || !Subsystem->GetQueue() || Subsystem->IsRendering()) return Fail(Error, TEXT("当前渲染队列不可用或正在渲染。"));
		{
			const FScopedTransaction Transaction(LOCTEXT("Queue", "添加 MMD 渲染任务"));
			auto* Job = UMoviePipelineEditorBlueprintLibrary::CreateJobFromSequence(Subsystem->GetQueue(), &Sequence);
			if (!Job) return Fail(Error, TEXT("创建 MRQ 任务失败，请检查 Movie Render Pipeline 工程设置。"));
			if (Preset) Job->SetPresetOrigin(Preset);
			else UMoviePipelineEditorBlueprintLibrary::ApplyDefaultConfigurationTypeToJob(Job);
			Result.SetStringField(TEXT("job"), Job->JobName);
			Result.SetStringField(TEXT("map"), Job->Map.ToString());
			Result.SetBoolField(TEXT("queued"), true);
		}
		if (!IsRunningCommandlet()) FGlobalTabmanager::Get()->TryInvokeTab(FName(TEXT("MoviePipelineQueue")));
		return true;
	}

	static bool AddCamera(ULevelSequence& Sequence, ACameraActor& Camera, FJsonObject& Result, FString& Error)
	{
		UMovieScene& Scene = *Sequence.GetMovieScene();
		auto* Track = Cast<UMovieSceneCameraCutTrack>(Scene.GetCameraCutTrack());
		if (Track && !Track->GetAllSections().IsEmpty()) return Fail(Error, TEXT("已有切镜，请在 Sequencer 中调整，工作台会保留已有镜头。"));
		const FScopedTransaction Transaction(LOCTEXT("BindCamera", "绑定 MMD 关卡相机"), !GEditor->IsTransactionActive());
		Sequence.Modify();
		Scene.Modify();
		const FGuid Id = static_cast<UMovieSceneSequence&>(Sequence).CreatePossessable(&Camera);
		if (!Id.IsValid()) return Fail(Error, TEXT("绑定关卡相机失败。"));
		if (!Track) Track = Cast<UMovieSceneCameraCutTrack>(Scene.AddCameraCutTrack(UMovieSceneCameraCutTrack::StaticClass()));
		if (!Track) return Fail(Error, TEXT("创建相机轨道失败。"));
		auto* Cut = Track->AddNewCameraCut(UE::MovieScene::FRelativeObjectBindingID(Id), Scene.GetPlaybackRange().GetLowerBoundValue());
		if (!Cut) return Fail(Error, TEXT("创建镜头片段失败。"));
		Cut->SetRange(Scene.GetPlaybackRange());
		Result.SetStringField(TEXT("binding"), Id.ToString());
		return true;
	}

	static bool AppendClip(ULevelSequence& Sequence, USkeletalMeshComponent* Mesh, UAnimSequence* Motion, USoundBase* Sound, FJsonObject& Result, FString& Error)
	{
		UMovieScene& Scene = *Sequence.GetMovieScene();
		const TRange<FFrameNumber> Playback = Scene.GetPlaybackRange();
		const double Seconds = Motion ? Motion->GetPlayLength() : Sound->GetDuration();
		const double Ticks = Seconds * Scene.GetTickResolution().AsDecimal();
		if (!(Ticks > 0 && Ticks < MAX_int32)) return Fail(Error, TEXT("素材时长无效或超出序列范围。"));
		const FScopedTransaction Transaction(LOCTEXT("Append", "添加 MMD 序列片段"));
		Sequence.Modify();
		Scene.Modify();
		FGuid Binding;
		UMovieSceneTrack* Existing = nullptr;
		if (Mesh)
		{
			// UE 5.8 的 CreatePossessable 会复用现有绑定，并为组件绑定父 Actor。
			Binding = static_cast<UMovieSceneSequence&>(Sequence).CreatePossessable(Mesh);
			if (!Binding.IsValid()) return Fail(Error, TEXT("无法绑定当前角色的骨骼组件。"));
			Existing = Scene.FindTrack<UMovieSceneSkeletalAnimationTrack>(Binding);
			Result.SetStringField(TEXT("binding"), Binding.ToString());
		}
		else Existing = Scene.FindTrack<UMovieSceneAudioTrack>();

		FFrameNumber Start = Playback.GetLowerBoundValue();
		if (Existing)
		{
			for (const UMovieSceneSection* Section : Existing->GetAllSections())
			{
				if (!Section->HasEndFrame()) return Fail(Error, TEXT("该轨道存在无结束时间的片段，请先在 Sequencer 中裁剪。"));
				Start = FMath::Max(Start, Section->GetExclusiveEndFrame());
			}
			Existing->Modify();
		}
		const int32 Length = FMath::CeilToInt(Ticks);
		if (int64(Start.Value) + Length > MAX_int32) return Fail(Error, TEXT("片段超出序列范围。"));
		const FFrameNumber End(Start.Value + Length);
		UMovieSceneSection* Added = nullptr;
		if (Motion)
		{
			auto* Track = Existing ? Cast<UMovieSceneSkeletalAnimationTrack>(Existing) : Scene.AddTrack<UMovieSceneSkeletalAnimationTrack>(Binding);
			if (Track) Added = Track->AddNewAnimation(Start, Motion);
		}
		else
		{
			auto* Track = Existing ? Cast<UMovieSceneAudioTrack>(Existing) : Scene.AddTrack<UMovieSceneAudioTrack>();
			if (Track) Added = Track->AddNewSound(Sound, Start);
		}
		if (!Added) return Fail(Error, TEXT("无法添加序列片段。"));
		Added->SetRange(TRange<FFrameNumber>(Start, End));
		if (End > Playback.GetUpperBoundValue())
		{
			Scene.SetPlaybackRange(TRange<FFrameNumber>(Playback.GetLowerBoundValue(), End));
			if (UMovieSceneTrack* Cuts = Scene.GetCameraCutTrack(); Cuts && Cuts->GetAllSections().Num() == 1)
			{
				UMovieSceneSection* Shot = Cuts->GetAllSections()[0];
				if (!Shot->IsLocked() && Shot->GetRange() == Playback)
				{
					Shot->Modify();
					Shot->SetRange(Scene.GetPlaybackRange());
				}
			}
		}
		Result.SetNumberField(TEXT("start_seconds"), Scene.GetTickResolution().AsSeconds(Start));
		Result.SetNumberField(TEXT("end_seconds"), Scene.GetTickResolution().AsSeconds(End));
		return true;
	}
}

bool Execute(const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error)
{
	using namespace Private;
	if (!IsInGameThread() || !GEditor || GEditor->PlayWorld) return Fail(Error, TEXT("请在编辑器中退出运行模式。"));
	UWorld* World = GEditor->GetEditorWorldContext().World();
	if (!World) return Fail(Error, TEXT("请打开关卡。"));
	if (Action == TEXT("sequence.seek"))
	{
		ULevelSequence* Sequence = FSequenceEditor::GetCurrentLevelSequence();
		if (!Sequence || !Sequence->GetMovieScene() || FSequenceEditor::GetFocusedLevelSequence() != Sequence || FSequenceEditor::IsPlaying())
			return Fail(Error, TEXT("请先打开并暂停主序列。"));
		double Frame = 0;
		if (!Args.TryGetNumberField(TEXT("frame"), Frame) || !FMath::IsFinite(Frame) || FMath::Abs(Frame) > 1.e8 || Frame != FMath::TruncToDouble(Frame))
			return Fail(Error, TEXT("请提供序列显示帧号。"));
		const UMovieScene* Scene = Sequence->GetMovieScene();
		const FFrameTime Time(FFrameNumber(static_cast<int32>(Frame)));
		const double Tick = Frame * Scene->GetTickResolution().AsDecimal() / Scene->GetDisplayRate().AsDecimal();
		if (!(Tick >= MIN_int32 && Tick <= MAX_int32) || !Scene->GetPlaybackRange().Contains(FFrameNumber(FMath::FloorToInt32(Tick))))
			return Fail(Error, TEXT("帧号超出当前序列播放区间。"));
		FSequenceEditor::SetGlobalPosition(FMovieSceneSequencePlaybackParams(Time, EUpdatePositionMethod::Jump));
		Result.SetNumberField(TEXT("frame"), FSequenceEditor::GetGlobalPosition().Frame.AsDecimal());
		Result.SetStringField(TEXT("sequence"), Sequence->GetPathName());
		return true;
	}
	const bool Motion = Action == TEXT("motion.apply");
	const bool Audio = Action == TEXT("sequence.audio");
	const bool Camera = Action == TEXT("sequence.camera");
	const bool Create = Action == TEXT("sequence.create");
	const bool Open = Action == TEXT("sequence.open");
	const bool Render = Action == TEXT("render.queue");
	if (!Motion && !Audio && !Camera && !Create && !Open && !Render) return Fail(Error, TEXT("无法识别的制作操作。"));

	const FString Asset = Param(Args, TEXT("asset"));
	ULevelSequence* Sequence = nullptr;
	if (!Create)
	{
		if (Args.HasField(TEXT("sequence")) || Open || (Render && Args.HasField(TEXT("asset"))))
		{
			Sequence = ResolveAsset<ULevelSequence>(Args.HasField(TEXT("sequence")) ? Param(Args, TEXT("sequence")) : Asset);
			if (!Sequence) return Fail(Error, TEXT("找不到指定关卡序列。"));
		}
		else
		{
			Sequence = FSequenceEditor::GetCurrentLevelSequence();
			if (Sequence && Sequence != FSequenceEditor::GetFocusedLevelSequence()) return Fail(Error, TEXT("请先返回主序列，或指定目标序列。"));
		}
	}
	if (!Sequence && !Motion && !Create) return Fail(Error, TEXT("请先新建或打开关卡序列。"));
	if (Sequence && !Sequence->GetMovieScene()) return Fail(Error, TEXT("无效的关卡序列。"));
	if (Render)
	{
		Result.SetStringField(TEXT("sequence"), Sequence->GetPathName());
		return Queue(*World, *Sequence, Args, Result, Error);
	}
	if (Sequence && !Open)
	{
		const UMovieScene* Scene = Sequence->GetMovieScene();
		if (Scene->IsReadOnly() || ((Motion || Audio) && Scene->IsPlaybackRangeLocked())) return Fail(Error, TEXT("序列或播放范围已锁定，请先解锁。"));
		if (!Scene->GetPlaybackRange().HasLowerBound() || !Scene->GetPlaybackRange().HasUpperBound() || Scene->GetPlaybackRange().IsEmpty())
			return Fail(Error, TEXT("请先设置有效的播放范围。"));
	}
	if (Motion || Camera)
	{
		AActor* Actor = GetActor(*World, Args);
		if (!Actor) return Fail(Error, TEXT("请在未锁定的关卡中只选中一个角色或相机。"));
		Result.SetStringField(TEXT("actor"), Actor->GetPathName());
		if (Camera)
		{
			auto* SelectedCamera = Cast<ACameraActor>(Actor);
			if (!SelectedCamera) return Fail(Error, TEXT("请选择关卡中的相机。"));
			if (!AddCamera(*Sequence, *SelectedCamera, Result, Error)) return false;
		}
		else
		{
			auto* Animation = ResolveAsset<UAnimSequence>(Asset);
			if (!Animation || !Animation->GetSkeleton() || !(Animation->GetPlayLength() > 0)) return Fail(Error, TEXT("请指定有效的 AnimSequence 动作资产。"));
			USkeletalMeshComponent* Mesh = nullptr;
			TInlineComponentArray<USkeletalMeshComponent*> Components(Actor);
			for (USkeletalMeshComponent* Component : Components)
			{
				USkeletalMesh* Model = Component->GetSkeletalMeshAsset();
				if (!Model || !Model->GetSkeleton() || !Model->GetSkeleton()->IsCompatibleForEditor(Animation->GetSkeleton())) continue;
				if (Mesh) return Fail(Error, TEXT("角色有多个匹配的骨骼组件，请在 Sequencer 内指定组件。"));
				Mesh = Component;
			}
			if (!Mesh) return Fail(Error, TEXT("所选角色没有与该动作兼容的骨架。"));
			if (!Sequence) Sequence = NewSequence(Animation->GetPlayLength());
			if (!AppendClip(*Sequence, Mesh, Animation, nullptr, Result, Error)) return false;
		}
	}
	else if (Audio)
	{
		USoundBase* Sound = ResolveAsset<USoundBase>(Asset);
		if (!Sound || Sound->GetDuration() == INDEFINITELY_LOOPING_DURATION) return Fail(Error, TEXT("请指定具有明确时长的声音资产。"));
		if (!AppendClip(*Sequence, nullptr, nullptr, Sound, Result, Error)) return false;
	}
	else if (Create) Sequence = NewSequence(5.0);

	Result.SetStringField(TEXT("sequence"), Sequence->GetPathName());
	if (!IsRunningCommandlet())
	{
		if (FSequenceEditor::GetCurrentLevelSequence() != Sequence && !FSequenceEditor::OpenLevelSequence(Sequence))
		{
			if (Open) return Fail(Error, TEXT("无法打开 Sequencer。"));
			Result.SetStringField(TEXT("warning"), TEXT("操作已写入序列，请从内容浏览器打开。"));
		}
		if (FSequenceEditor::GetCurrentLevelSequence() == Sequence) FSequenceEditor::RefreshCurrentLevelSequence();
	}
	return true;
}

class SProductionPanel final : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SProductionPanel) {}
		SLATE_ATTRIBUTE(ACameraActor*, StudioCamera)
	SLATE_END_ARGS()

	void Construct(const FArguments& Args)
	{
		StudioCamera = Args._StudioCamera;
		ChildSlot[SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
			[SNew(STextBlock).Font(FAppStyle::GetFontStyle("BoldFont")).AutoWrapText(true).Text_Lambda([]()
			{
				const ULevelSequence* Sequence = Private::FSequenceEditor::GetCurrentLevelSequence();
				return Sequence ? FText::FromString(Sequence->GetName()) : LOCTEXT("NoSequence", "先在场景页拖入动作，或新建空序列。");
			})]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
			[SNew(SButton).Text(LOCTEXT("Create", "新建空序列"))
				.Visibility_Lambda([]{ return Current() ? EVisibility::Collapsed : EVisibility::Visible; })
				.OnClicked_Lambda([this]{ Run(TEXT("sequence.create")); return FReply::Handled(); })]
			+ SVerticalBox::Slot().AutoHeight()
			[SNew(SVerticalBox).Visibility_Lambda([]{ return Current() ? EVisibility::Visible : EVisibility::Collapsed; })
				+ SVerticalBox::Slot().AutoHeight().Padding(0,6)
				[SNew(STextBlock).AutoWrapText(true).Text_Lambda([this]
				{
					if (!HasCamera())
					{
						if (HasCuts()) return LOCTEXT("InvalidCut", "已有切镜未生效，请在 Sequencer 检查镜头轨道和播放范围。");
						if (const auto* Candidate = CameraToBind()) return FText::FromString(TEXT("可用相机   ") + Candidate->GetActorLabel());
						return LOCTEXT("NeedCamera", "在场景页点全身或半身，或在关卡中选中一台相机。");
					}
					if (!Ready()) return LOCTEXT("SaveFirst", "镜头已绑定。请先保存关卡和序列。");
					return LOCTEXT("Ready", "镜头已绑定。可在队列中检查设置并开始渲染。");
				})]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 6)
				[SNew(SButton).Tag(TEXT("MMDStudio.BindCamera")).HAlign(HAlign_Center).ContentPadding(6)
					.Text_Lambda([this]{ return CameraToBind() == StudioCamera.Get(nullptr) ? LOCTEXT("ReuseCamera", "使用工作台相机") : LOCTEXT("Camera", "绑定已选相机"); })
					.Visibility_Lambda([this]{ return !HasCuts() && CameraToBind() ? EVisibility::Visible : EVisibility::Collapsed; })
					.OnClicked_Lambda([this]{ Run(TEXT("sequence.camera")); return FReply::Handled(); })]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
				[SNew(SButton).HAlign(HAlign_Center).ContentPadding(6).Text(LOCTEXT("SaveShot", "保存关卡和序列…"))
					.Visibility_Lambda([]{ return HasCamera() && !Ready() ? EVisibility::Visible : EVisibility::Collapsed; })
					.OnClicked_Lambda([this]
					{
						if (Current() && GEditor && !GEditor->PlayWorld && !GEditor->IsTransactionActive())
						{
							UWorld* World = GEditor->GetEditorWorldContext().World();
							if (World)
							{
								TArray<UPackage*> Packages{World->GetOutermost(), Current()->GetOutermost()};
								Status = FText::GetEmpty();
								FEditorFileUtils::PromptForCheckoutAndSave(Packages, true, true);
							}
						}
						return FReply::Handled();
					})]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 6)
				[SNew(SExpandableArea).InitiallyCollapsed(true)
					.HeaderContent()[SNew(STextBlock).Text(LOCTEXT("Preset", "渲染预设（可选）"))]
					.BodyContent()[SNew(SObjectPropertyEntryBox).AllowedClass(UMoviePipelinePrimaryConfig::StaticClass()).DisplayThumbnail(false)
						.ObjectPath_Lambda([this]() { return PresetPath; })
						.OnObjectChanged_Lambda([this](const FAssetData& Data) { PresetPath = Data.IsValid() ? Data.GetSoftObjectPath().ToString() : FString(); })]]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 8)
				[SNew(SButton).HAlign(HAlign_Center).ContentPadding(8).Text(LOCTEXT("Render", "加入电影渲染队列"))
					.IsEnabled_Lambda([]{ return HasCamera() && Ready(); })
					.OnClicked_Lambda([this]{ Run(TEXT("render.queue")); return FReply::Handled(); })]]
			+ SVerticalBox::Slot().AutoHeight()[SNew(STextBlock).AutoWrapText(true).Text_Lambda([this](){ return Status; })]];
	}

private:
	FString PresetPath;
	FText Status;
	TAttribute<ACameraActor*> StudioCamera;
	ACameraActor* CameraToBind() const
	{
		if (GEditor && GEditor->GetSelectedActorCount() == 1)
			if (auto* Selected = Cast<ACameraActor>(GEditor->GetSelectedActors()->GetTop<AActor>())) return Selected;
		return StudioCamera.Get(nullptr);
	}
	static bool HasCuts()
	{
		const auto* Track = Current() && Current()->GetMovieScene() ? Current()->GetMovieScene()->GetCameraCutTrack() : nullptr;
		return Track && !Track->GetAllSections().IsEmpty();
	}
	static ULevelSequence* Current() { return Private::FSequenceEditor::GetCurrentLevelSequence(); }
	static bool HasCamera() { return Current() && Current()->GetMovieScene() && Private::HasActiveCamera(*Current()->GetMovieScene()); }
	static bool Ready()
	{
		const auto* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		return World && Current() && !World->GetOutermost()->IsDirty() && !Current()->GetOutermost()->IsDirty();
	}
	void Run(const FString& Action)
	{
		FJsonObject Args, Result;
		FString Error;
		if (!PresetPath.IsEmpty()) Args.SetStringField(TEXT("preset"), PresetPath);
		if (Action == TEXT("sequence.camera"))
		{
			const auto* Candidate = CameraToBind();
			if (!IsValid(Candidate)) return;
			Args.SetStringField(TEXT("actor"), Candidate->GetPathName());
		}
		Status = FText::GetEmpty();
		if (!MMDStudio::Execute(Action, Args, Result, Error)) Status = FText::FromString(Error);
		else if (Result.HasField(TEXT("warning"))) Status = FText::FromString(Result.GetStringField(TEXT("warning")));
		else if (Action == TEXT("render.queue")) Status = LOCTEXT("Queued", "已加入队列，请在 MRQ 中启动渲染。");
	}
};

TSharedRef<SWidget> MakePanel(TAttribute<ACameraActor*> StudioCamera)
{
	return SNew(SScrollBox) + SScrollBox::Slot().Padding(12, 0)[SNew(SProductionPanel).StudioCamera(StudioCamera)];
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioProductionTest, "Ue5MMDTools.Studio.Production",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioProductionTest::RunTest(const FString& Parameters)
{
	FPreviewScene::ConstructionValues Values;
	Values.SetCreateDefaultLighting(false).SetCreatePhysicsScene(false).SetEditor(true);
	FPreviewScene Preview(Values);
	UWorld* World = Preview.GetWorld();
	if (!TestNotNull(TEXT("隔离的测试世界"), World)) return false;
	ACameraActor* Camera = World->SpawnActor<ACineCameraActor>();
	if (!TestNotNull(TEXT("测试相机"), Camera)) return false;
	ULevelSequence* Sequence = NewObject<ULevelSequence>(GetTransientPackage(), NAME_None, RF_Transient);
	Sequence->Initialize();
	UMovieScene* Scene = Sequence->GetMovieScene();
	Scene->SetTickResolutionDirectly(FFrameRate(24000, 1));
	Scene->SetPlaybackRange(FFrameNumber(0), 24000);
	FJsonObject Args, Result;
	FString Error;
	TestFalse(TEXT("空序列没有有效镜头"), Private::HasActiveCamera(*Scene));
	if (!TestTrue(TEXT("绑定已有相机"), Private::AddCamera(*Sequence, *Camera, Result, Error))) return false;
	TestTrue(TEXT("切镜在播放区间内生效"), Private::HasActiveCamera(*Scene));
	TestEqual(TEXT("绑定已有相机无需生成相机副本"), Scene->GetSpawnableCount(), 0);
	TestFalse(TEXT("重复操作保留已有切镜"), Private::AddCamera(*Sequence, *Camera, Result, Error));
	USoundWave* Sound = NewObject<USoundWave>();
	Sound->Duration = 1.0f;
	for (int32 Index = 0; Index < 2; ++Index)
	{
		if (!TestTrue(TEXT("追加声音"), Private::AppendClip(*Sequence, nullptr, nullptr, Sound, Result, Error))) return false;
		TestEqual(TEXT("顺接到上一段结尾"), Result.GetNumberField(TEXT("start_seconds")), double(Index));
	}
	const auto* Audio = Scene->FindTrack<UMovieSceneAudioTrack>();
	if (!TestNotNull(TEXT("原生音频轨"), Audio)) return false;
	TestEqual(TEXT("旧音乐片段仍在"), Audio->GetAllSections().Num(), 2);
	TestEqual(TEXT("序列扩展到两秒"), Scene->GetPlaybackRange().GetUpperBoundValue().Value, 48000);
	TestTrue(TEXT("单个全长切镜同步延长"), Scene->GetCameraCutTrack()->GetAllSections()[0]->GetRange() == Scene->GetPlaybackRange());
	TestFalse(TEXT("未保存关卡和序列禁止入队"), Private::Queue(*World, *Sequence, Args, Result, Error));
	TestFalse(TEXT("没有创建任务"), Result.HasField(TEXT("job")));
	return true;
}
#endif
}

#undef LOCTEXT_NAMESPACE
