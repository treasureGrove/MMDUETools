#include "Studio/MMDStudioPhysics.h"
#include "Studio/MMDStudioPhysicsInternal.h"
#include "Studio/MMDStudioService.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "LevelSequence.h"
#include "Misc/MessageDialog.h"
#include "Misc/PackageName.h"
#include "MovieScene.h"
#include "MovieSceneBinding.h"
#include "MovieSceneSequencePlayer.h"
#include "MovieSceneObjectBindingID.h"
#include "Sections/MovieSceneSkeletalAnimationSection.h"
#include "Tracks/MovieSceneSkeletalAnimationTrack.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/Skeleton.h"
#include "Dom/JsonObject.h"
#include "PropertyCustomizationHelpers.h"
#include "Editor.h"
#include "Styling/AppStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SNumericEntryBox.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Layout/SExpandableArea.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Text/STextBlock.h"

namespace MMDStudioPhysics
{
class SPhysicsPanel final : public SCompoundWidget
{
	TSharedPtr<STextBlock> Status;
	FString Motion;
	FPreview Preview;
	FString Baked;
	FString BakedFrom;
	FBakeSettings Settings;
	FGuid SourceGuid, BakedGuid, SkeletonGuid, CheckedRevision;
	bool bPhysicsMatches = false;
	bool bAppended = false;
	using FSequenceEditor = ULevelSequenceEditorBlueprintLibrary;
	TWeakObjectPtr<USkeletalMeshComponent> Current;
	TWeakObjectPtr<USkeletalMesh> CurrentModel;
	TWeakObjectPtr<const UMMDModelDataAsset> CurrentData;
	bool bManual = false;
	double NextCheck = 0.;
	int32 Warmup = 30;
	int32 Rate = 30;

	// 读取当前聚焦的序列，匹配角色或其骨骼组件绑定。动作有歧义时留给用户手选。
	static FString SequenceMotion(USkeletalMeshComponent* Component)
	{
		ULevelSequence* Sequence = FSequenceEditor::GetFocusedLevelSequence();
		const UMovieScene* Scene = Sequence ? Sequence->GetMovieScene() : nullptr;
		if (!Scene || !Component || !Component->GetSkeletalMeshAsset()) return {};
		const USkeleton* Skeleton = Component->GetSkeletalMeshAsset()->GetSkeleton();
		if (!Skeleton) return {};
		const FFrameNumber Frame = FSequenceEditor::GetLocalPosition(EMovieSceneTimeUnit::TickResolution).Frame.FloorToFrame();
		TArray<UAnimSequence*> All, AtFrame;
		for (const FMovieSceneBinding& Binding : Scene->GetBindings())
		{
			bool bMatched = false;
			for (const UMovieSceneTrack* Track : Binding.GetTracks())
			{
				if (!Track || !Track->IsA<UMovieSceneSkeletalAnimationTrack>() || Track->IsEvalDisabled()) continue;
				if (!bMatched)
				{
					const auto Objects = FSequenceEditor::GetBoundObjects(UE::MovieScene::FRelativeObjectBindingID(Binding.GetObjectGuid()));
					if (!Objects.Contains(Component) && !Objects.Contains(Component->GetOwner())) break;
					bMatched = true;
				}
				for (const UMovieSceneSection* Section : Track->GetAllSections())
				{
					const auto* Clip = Cast<UMovieSceneSkeletalAnimationSection>(Section);
					if (!Clip || !Clip->IsActive() || Track->IsRowEvalDisabled(Clip->GetRowIndex())) continue;
					UAnimSequence* Asset = Cast<UAnimSequence>(Clip->GetAnimation());
					if (!Asset || Asset->GetSkeleton() != Skeleton) continue;
					All.AddUnique(Asset);
					if (Clip->GetRange().Contains(Frame)) AtFrame.AddUnique(Asset);
				}
			}
		}
		if (AtFrame.Num() == 1) return AtFrame[0]->GetPathName();
		return All.Num() == 1 ? All[0]->GetPathName() : FString();
	}

	void RefreshSource(double Now, bool bImmediately = false)
	{
		FTarget T;
		USkeletalMeshComponent* Selected = T.Resolve() ? T.Mesh : nullptr;
		CurrentData = Selected ? T.Data : nullptr;
		USkeletalMesh* SelectedModel = Selected ? Selected->GetSkeletalMeshAsset() : nullptr;
		if (Current.Get() != Selected || CurrentModel.Get() != SelectedModel || Current.IsStale())
		{
			Preview.Stop();
			Current = Selected;
			CurrentModel = SelectedModel;
			bManual = false;
			Motion.Reset();
			Status->SetText(FText::GetEmpty());
			bImmediately = true;
		}
		if (!Selected || bManual || (!bImmediately && Now < NextCheck)) return;
		NextCheck = Now + 0.2;
		const FString Path = SequenceMotion(Selected);
		if (Path != Motion)
		{
			Preview.Stop();
			Motion = Path;
			Status->SetText(FText::GetEmpty());
		}
	}

	// 只读控件共用本次面板刷新解析的角色。写入和正式回放仍重新校验当前选择。
	bool ReadTarget(FTarget& Target) const
	{
		Target.Mesh = Current.Get();
		Target.Data = CurrentData.Get();
		if (!Target.Mesh || !Target.Data || !CurrentModel.IsValid() || Target.Mesh->GetSkeletalMeshAsset() != CurrentModel.Get()) return false;
		Target.Profile = Target.Mesh->GetAssetUserData<UMMDPhysicsProfile>();
		if (Target.Profile && Target.Profile->Mesh != CurrentModel.Get()) Target.Profile = nullptr;
		return true;
	}

	static FGuid AnimationGuid(UAnimSequence* Sequence)
	{
		const IAnimationDataModel* Model = Sequence ? Sequence->GetDataModel() : nullptr;
		return Model ? Model->GenerateGuid() : FGuid();
	}

	bool CurrentCache(bool bVerify = false)
	{
		FTarget T;
		if (Baked.IsEmpty() || Motion != BakedFrom || !SourceGuid.IsValid() || !BakedGuid.IsValid() || !(bVerify ? T.Resolve() : ReadTarget(T))
			|| Settings.Component.Get() != T.Mesh || Settings.Mesh.Get() != T.Mesh->GetSkeletalMeshAsset()
			|| !Settings.Mesh->GetSkeleton() || Settings.Mesh->GetSkeleton()->GetGuid() != SkeletonGuid
			|| Settings.Rate != Rate || Settings.Warmup != Warmup || !Settings.ToWorld.Equals(T.Mesh->GetComponentTransform())) return false;
		// 控件刷新仅检查轻量标识。修改配置或执行回放、追加时再核对所有刚体和关节。
		const FGuid Revision = T.Profile ? T.Profile->Revision : FGuid();
		if (bVerify || Revision != CheckedRevision)
		{
			CheckedRevision = Revision;
			bPhysicsMatches = Settings.Matches(T, Rate, Warmup);
		}
		return bPhysicsMatches;
	}

	UAnimSequence* ValidateCache(FString& Message)
	{
		if (CurrentCache(true))
		{
			UAnimSequence* Source = LoadObject<UAnimSequence>(nullptr, *Motion, nullptr, LOAD_NoWarn | LOAD_Quiet);
			UAnimSequence* Result = LoadObject<UAnimSequence>(nullptr, *Baked, nullptr, LOAD_NoWarn | LOAD_Quiet);
			if (Source && Result && Source->GetSkeleton() == Settings.Mesh->GetSkeleton() && Result->GetSkeleton() == Source->GetSkeleton()
				&& AnimationGuid(Source) == SourceGuid && AnimationGuid(Result) == BakedGuid) return Result;
			BakedGuid.Invalidate();
		}
		Message = TEXT("角色、动作或物理参数已变化，原缓存失效。请重新烘焙。");
		return nullptr;
	}

	virtual void Tick(const FGeometry& Geometry, double Time, float DeltaSeconds) override
	{
		SCompoundWidget::Tick(Geometry, Time, DeltaSeconds);
		RefreshSource(Time);
		if (Preview.IsCache() && !CurrentCache()) Preview.Stop();
	}

	void Run(const FString& Action,const FJsonObject& Args)
	{
		FJsonObject Result;
		FString Text;
		if (Action==TEXT("physics.bake")) Preview.Stop();
		if (MMDStudio::Execute(Action,Args,Result,Text))
		{
			if (FString Path; Result.TryGetStringField(TEXT("asset"),Path))
			{
				FTarget T;
				Baked.Reset();
				Text.Reset();
				if (UAnimSequence* Asset = FindObject<UAnimSequence>(nullptr,*Path))
				{
					if (T.Resolve() && Asset->GetSkeleton())
					{
						Settings.Capture(T, Rate, Warmup);
						Baked = Path;
						BakedFrom = Motion;
						SourceGuid = AnimationGuid(LoadObject<UAnimSequence>(nullptr, *Motion));
						BakedGuid = AnimationGuid(Asset);
						SkeletonGuid = Asset->GetSkeleton()->GetGuid();
						CheckedRevision = T.Profile ? T.Profile->Revision : FGuid();
						bPhysicsMatches = true;
						bAppended = false;
					}
				}
			}
			else Text.Reset();
		}
		Status->SetText(FText::FromString(Text));
	}
	static void Numeric(SVerticalBox& Rows, const TCHAR* Label, TFunction<TOptional<double>()> Read, TFunction<void(double)> Write, double Min, double Max, int32 Precision=3)
	{
		Rows.AddSlot().AutoHeight().Padding(0,2)[SNew(SHorizontalBox)
			+SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[SNew(STextBlock).Text(FText::FromString(Label))]
			+SHorizontalBox::Slot().FillWidth(1)[SNew(SNumericEntryBox<double>).MinValue(Min).MaxValue(Max).MaxFractionalDigits(Precision)
				.Value_Lambda([Read]{return Read();}).OnValueCommitted_Lambda([Write](double V,ETextCommit::Type How){if (How!=ETextCommit::OnCleared) Write(V);})]];
	}
	static int32 SelectedIndex(const FTarget& Target, bool bJoint)
	{
		const UMMDPhysicsProfile* Profile = Target.Profile;
		const int32 I = Profile ? (bJoint ? Profile->SelectedJoint : Profile->SelectedBody) : 0;
		if (bJoint ? Target.Data->Joints.IsValidIndex(I) : Target.Data->Rigids.IsValidIndex(I)) return I;
		return INDEX_NONE;
	}

	// 输入框按 PMX 的 X/Y/Z 排列，界面使用度，服务层保持原始弧度。
	template<class Record>
	void VectorRow(SVerticalBox& Rows, const TCHAR* Label, FString Key, FVector Record::* Field,
		double Min, double Max, bool bDegrees = false)
	{
		const auto GetVector = [Field](const FTarget& Target, int32 I) -> FVector
		{
			if constexpr (std::is_same_v<Record, FMMDPhysicsJointData>) return Target.Joint(I).*Field;
			else return Target.Body(I).*Field;
		};
		const double Scale = bDegrees ? FMath::RadiansToDegrees(1.) : 1.;
		TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox);
		Rows.AddSlot().AutoHeight().Padding(0, 2)[Row];
		Row->AddSlot().AutoWidth().VAlign(VAlign_Center)[SNew(STextBlock).Text(FText::FromString(Label)).MinDesiredWidth(78)];
		for (int32 Axis = 0; Axis < 3; ++Axis)
		{
			Row->AddSlot().FillWidth(1).Padding(2, 0)[SNew(SNumericEntryBox<double>)
				.MinDesiredValueWidth(26).MinValue(Min * Scale).MaxValue(Max * Scale).MaxFractionalDigits(4)
				.Value_Lambda([this, GetVector, Axis, Scale]() -> TOptional<double>
				{
					FTarget Target;
					if (!ReadTarget(Target)) return {};
					const int32 I = SelectedIndex(Target, std::is_same_v<Record, FMMDPhysicsJointData>);
					if (I == INDEX_NONE) return {};
					return GetVector(Target, I)[Axis] * Scale;
				})
				.OnValueCommitted_Lambda([this, GetVector, Key, Axis, Scale](double Value, ETextCommit::Type How)
				{
					FTarget Target;
					if (How == ETextCommit::OnCleared || !Target.Resolve()) return;
					constexpr bool bJoint = std::is_same_v<Record, FMMDPhysicsJointData>;
					const int32 I = SelectedIndex(Target, bJoint);
					if (I == INDEX_NONE) return;
					FVector V = GetVector(Target, I);
					V[Axis] = Value / Scale;
					FJsonObject Args;
					Args.SetNumberField(TEXT("index"), I);
					Args.SetArrayField(Key, {MakeShared<FJsonValueNumber>(V.X), MakeShared<FJsonValueNumber>(V.Y), MakeShared<FJsonValueNumber>(V.Z)});
					Run(bJoint ? TEXT("physics.joint") : TEXT("physics.body"), Args);
				})];
		}
	}

	void Advanced(SVerticalBox& Rows, bool bJoint)
	{
		Rows.AddSlot().AutoHeight().Padding(0, 5)[SNew(STextBlock).Text(FText::FromString(TEXT("X / Y / Z　·　PMX 单位")))];
		if (bJoint)
		{
			using FJoint = FMMDPhysicsJointData;
			VectorRow(Rows, TEXT("旋转弹簧"), TEXT("spring_rotation"), &FJoint::SpringRotation, 0, 100000);
			VectorRow(Rows, TEXT("关节位置"), TEXT("position"), &FJoint::Position, -10000, 10000);
			VectorRow(Rows, TEXT("旋转 °"), TEXT("rotation"), &FJoint::Rotation, -100, 100, true);
			VectorRow(Rows, TEXT("位移下限"), TEXT("position_min"), &FJoint::LimitPositionMin, -1000, 1000);
			VectorRow(Rows, TEXT("位移上限"), TEXT("position_max"), &FJoint::LimitPositionMax, -1000, 1000);
			VectorRow(Rows, TEXT("角度下限 °"), TEXT("limit_min"), &FJoint::LimitRotationMin, -100, 100, true);
			VectorRow(Rows, TEXT("角度上限 °"), TEXT("limit_max"), &FJoint::LimitRotationMax, -100, 100, true);
			VectorRow(Rows, TEXT("位移弹簧"), TEXT("spring_position"), &FJoint::SpringPosition, 0, 100000);
		}
		else
		{
			using FBody = FMMDPhysicsRigidBodyData;
			TSharedRef<SWrapBox> Types = SNew(SWrapBox).UseAllottedSize(true);
			Rows.AddSlot().AutoHeight()[Types];
			for (int32 Mode = 0; Mode < 3; ++Mode)
			{
				const TCHAR* Name = Mode == 0 ? TEXT("跟随骨骼") : Mode == 1 ? TEXT("物理演算") : TEXT("物理 + 骨骼");
				Types->AddSlot().Padding(1)[SNew(SCheckBox).Style(FAppStyle::Get(), "ToggleButtonCheckbox")
					.IsChecked_Lambda([this, Mode]
					{
						FTarget Target;
						const int32 I = ReadTarget(Target) ? SelectedIndex(Target, false) : INDEX_NONE;
						return I != INDEX_NONE && Target.Body(I).PhysicsMode == Mode ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
					})
					.OnCheckStateChanged_Lambda([this, Mode](ECheckBoxState State)
					{
						FTarget Target;
						if (State != ECheckBoxState::Checked || !Target.Resolve()) return;
						FJsonObject Args;
						Args.SetNumberField(TEXT("index"), SelectedIndex(Target, false));
						Args.SetNumberField(TEXT("type"), Mode);
						Run(TEXT("physics.body"), Args);
					})[SNew(STextBlock).Text(FText::FromString(Name)).Margin(FMargin(4, 2))]];
			}
			VectorRow(Rows, TEXT("刚体位置"), TEXT("position"), &FBody::ShapePosition, -10000, 10000);
			VectorRow(Rows, TEXT("旋转 °"), TEXT("rotation"), &FBody::ShapeRotation, -100, 100, true);
			VectorRow(Rows, TEXT("尺寸"), TEXT("size"), &FBody::ShapeSize, 0, 1000);
			Rows.AddSlot().AutoHeight()[SNew(STextBlock).AutoWrapText(true).Text_Lambda([this]
			{
				FTarget Target;
				const int32 I = ReadTarget(Target) ? SelectedIndex(Target, false) : INDEX_NONE;
				if (I == INDEX_NONE) return FText::GetEmpty();
				const int32 Type = Target.Body(I).ShapeType;
				return FText::FromString(Type == 0 ? TEXT("球体 · X 为半径") : Type == 1 ? TEXT("盒体 · X、Y、Z 为各轴半长") : TEXT("胶囊 · X 为半径，Y 为柱高"));
			})];
		}
		Rows.AddSlot().AutoHeight().Padding(0, 4)[SNew(SButton)
			.Text(FText::FromString(bJoint ? TEXT("还原当前关节") : TEXT("还原当前刚体")))
			.IsEnabled_Lambda([this, bJoint]
			{
				FTarget Target;
				if (!ReadTarget(Target) || !Target.Profile) return false;
				const int32 I = SelectedIndex(Target, bJoint);
				return bJoint ? Target.Profile->JointOverrides.Contains(I) : Target.Profile->RigidOverrides.Contains(I);
			})
			.OnClicked_Lambda([this, bJoint]
			{
				FTarget Target;
				if (Target.Resolve())
				{
					FJsonObject Args;
					Args.SetStringField(TEXT("actor"), Target.Mesh->GetOwner()->GetPathName());
					Args.SetNumberField(TEXT("index"), SelectedIndex(Target, bJoint));
					Args.SetBoolField(TEXT("revert"), true);
					const FText Question = FText::FromString(bJoint ? TEXT("还原当前关节的参数？") : TEXT("还原当前刚体的参数？"));
					if (FMessageDialog::Open(EAppMsgType::YesNo, Question) == EAppReturnType::Yes)
						Run(bJoint ? TEXT("physics.joint") : TEXT("physics.body"), Args);
				}
				return FReply::Handled();
			})];
	}

	void Index(SVerticalBox& Rows, bool bJoint)
	{
		Numeric(Rows, bJoint?TEXT("关节编号"):TEXT("刚体编号"),[this, bJoint]()->TOptional<double>{
			FTarget T; if (!ReadTarget(T)) return {};
			return T.Profile ? double(bJoint?T.Profile->SelectedJoint:T.Profile->SelectedBody) : 0.;
		},[this,bJoint](double V){
			FTarget T;
			if (!T.Resolve()) return;
			if (!T.Profile) {Run(TEXT("physics.configure"),{}); T.Profile=T.Mesh->GetAssetUserData<UMMDPhysicsProfile>();}
			if (!T.Profile) return;
			const int32 I = FMath::RoundToInt(V);
			if (bJoint && T.Data->Joints.IsValidIndex(I)) T.Profile->SelectedJoint=I;
			else if (!bJoint && T.Data->Rigids.IsValidIndex(I)) T.Profile->SelectedBody=I;
			else Status->SetText(FText::FromString(TEXT("下标越界，已保留原选择。")));
			GEditor->RedrawLevelEditingViewports(false);
		},0,100000,0);
		Rows.AddSlot().AutoHeight().Padding(0,4)[SNew(STextBlock).AutoWrapText(true).Text_Lambda([this, bJoint]{
			FTarget T; if (!ReadTarget(T)) return FText::GetEmpty();
			const int32 I=T.Profile ? (bJoint ? T.Profile->SelectedJoint : T.Profile->SelectedBody) : 0;
			if (bJoint && T.Data->Joints.IsValidIndex(I)) return FText::FromString(FString::Printf(TEXT("%s　%d ↔ %d"),*T.Joint(I).Name,T.Joint(I).RigidBodyIndexA,T.Joint(I).RigidBodyIndexB));
			if (!bJoint && T.Data->Rigids.IsValidIndex(I)) return FText::FromString(T.Body(I).Name);
			return FText::FromString(TEXT("无数据"));
		})];
	}

	void MakeControls(SVerticalBox& Main)
	{
		Main.AddSlot().AutoHeight().Padding(0, 0, 0, 8)[SNew(STextBlock).Font(FAppStyle::GetFontStyle("BoldFont"))
			.AutoWrapText(true).Text_Lambda([this]
			{
				AActor* Actor = Current.IsValid() ? Current->GetOwner() : nullptr;
				return Actor ? FText::FromString(Actor->GetActorLabel()) : FText::GetEmpty();
			})];
		TSharedRef<SWrapBox> Modes = SNew(SWrapBox).UseAllottedSize(true);
		Main.AddSlot().AutoHeight()[Modes];
		auto AddMode = [this, Modes](const TCHAR* Label, FString Key, EMMDPhysicsMode Id)
		{
			Modes->AddSlot().Padding(0, 0, 4, 2)[SNew(SCheckBox).Style(FAppStyle::Get(), "ToggleButtonCheckbox")
				.IsChecked_Lambda([this, Id]
				{
					FTarget T;
					if (!ReadTarget(T)) return ECheckBoxState::Unchecked;
					const auto Mode = T.Profile ? T.Profile->Mode : EMMDPhysicsMode::Playback;
					return Mode == Id ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
				})
				.OnCheckStateChanged_Lambda([this, Key](ECheckBoxState State)
				{
					if (State != ECheckBoxState::Checked) return;
					FJsonObject Args;
					Args.SetStringField(TEXT("mode"), Key);
					Run(TEXT("physics.configure"), Args);
				})[SNew(STextBlock).Text(FText::FromString(Label)).Margin(FMargin(8, 4))]];
		};
		AddMode(TEXT("始终模拟"), TEXT("always"), EMMDPhysicsMode::Always);
		AddMode(TEXT("仅播放时"), TEXT("playback"), EMMDPhysicsMode::Playback);
		AddMode(TEXT("关闭物理"), TEXT("off"), EMMDPhysicsMode::Off);

		Main.AddSlot().AutoHeight().Padding(0, 12, 0, 5)[SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[SNew(STextBlock).Text_Lambda([this]
			{
				return FText::FromString(bManual ? TEXT("手选动作") : Motion.IsEmpty() ? TEXT("选择动作") : TEXT("序列动作"));
			})]
			+ SHorizontalBox::Slot().AutoWidth()[SNew(SButton).Text(FText::FromString(TEXT("跟随序列")))
				.Visibility_Lambda([this]{ return bManual ? EVisibility::Visible : EVisibility::Collapsed; })
				.OnClicked_Lambda([this]
				{
					bManual = false;
					RefreshSource(0., true);
					return FReply::Handled();
				})]];
		Main.AddSlot().AutoHeight()[SNew(SObjectPropertyEntryBox).AllowedClass(UAnimSequence::StaticClass()).DisplayThumbnail(false)
			.ObjectPath_Lambda([this]{ return Motion; })
			.OnObjectChanged_Lambda([this](const FAssetData& Asset)
			{
				Preview.Stop();
				Status->SetText(FText::GetEmpty());
				bManual = Asset.IsValid();
				if (bManual) Motion = Asset.GetSoftObjectPath().ToString();
				else RefreshSource(0., true);
			})];
		Main.AddSlot().AutoHeight().Padding(0, 10, 0, 6)[SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1)[SNew(SButton).Tag(TEXT("MMDStudio.Preview")).HAlign(HAlign_Center).ContentPadding(FMargin(8, 6))
				.IsEnabled_Lambda([this]{ return !Motion.IsEmpty(); })
				.ToolTipText(FText::FromString(TEXT("暂停序列后，在关卡中单独试播完整动作。")))
				.Text_Lambda([this]
				{
					return FText::FromString(!Preview.IsActive() || Preview.IsCache() ? TEXT("试播动作") : Preview.IsPlaying() ? TEXT("暂停") : TEXT("继续"));
				})
				.OnClicked_Lambda([this]
				{
					RefreshSource(0., true);
					if (Preview.IsActive() && !Preview.IsCache()) Preview.TogglePause();
					else
					{
						FString Error;
						Preview.Start(Motion.IsEmpty() ? nullptr : LoadObject<UAnimSequence>(nullptr, *Motion), Error);
						Status->SetText(FText::FromString(Error));
					}
					return FReply::Handled();
				})]
			+ SHorizontalBox::Slot().AutoWidth()[SNew(SButton).Tag(TEXT("MMDStudio.Stop")).ContentPadding(FMargin(8, 6)).Text(FText::FromString(TEXT("停止")))
				.Visibility_Lambda([this]{ return Preview.IsActive() ? EVisibility::Visible : EVisibility::Collapsed; })
				.OnClicked_Lambda([this]{ Preview.Stop(); return FReply::Handled(); })]
			+ SHorizontalBox::Slot().FillWidth(1).Padding(6, 0, 0, 0)[SNew(SButton).HAlign(HAlign_Center).ContentPadding(FMargin(8, 6))
				.Tag(TEXT("MMDStudio.Bake")).Text(FText::FromString(TEXT("烘焙物理")))
				.ToolTipText(FText::FromString(TEXT("按当前角色位置计算完整动作，在源动作旁生成新资产。关闭实时物理也可以烘焙。")))
				.IsEnabled_Lambda([this]{ return !Motion.IsEmpty(); })
				.OnClicked_Lambda([this]
				{
					RefreshSource(0., true);
					FJsonObject Args;
					Args.SetStringField(TEXT("asset"), Motion);
					Args.SetNumberField(TEXT("fps"), Rate);
					Args.SetNumberField(TEXT("warmup"), Warmup);
					Run(TEXT("physics.bake"), Args);
					return FReply::Handled();
				})]];
	}

	void MakeResult(SVerticalBox& Main)
	{
		TSharedRef<SVerticalBox> ResultBox = SNew(SVerticalBox).Visibility_Lambda([this]
		{
			return !Baked.IsEmpty() && Settings.Component == Current && BakedFrom == Motion ? EVisibility::Visible : EVisibility::Collapsed;
		});
		Main.AddSlot().AutoHeight()[ResultBox];
		ResultBox->AddSlot().AutoHeight().Padding(0, 4)[SNew(STextBlock).AutoWrapText(true)
			.ToolTipText_Lambda([this]{ return FText::FromString(Baked); })
			.Text_Lambda([this]
			{
				if (!CurrentCache()) return FText::FromString(TEXT("设置已变化，请重新烘焙。"));
				if (!Preview.IsCache()) return FText::FromString(TEXT("已烘焙 · ") + FPackageName::ObjectPathToObjectName(Baked));
				return FText::FromString(FString::Printf(TEXT("回放　%d / %d 帧"), FMath::RoundToInt(Preview.Time()*Rate), FMath::RoundToInt(Preview.Duration()*Rate)));
			})];
		ResultBox->AddSlot().AutoHeight()[SNew(SHorizontalBox)
			.Visibility_Lambda([this]{ return CurrentCache() ? EVisibility::Visible : EVisibility::Collapsed; })
			+ SHorizontalBox::Slot().FillWidth(1)[SNew(SButton).HAlign(HAlign_Center)
				.Tag(TEXT("MMDStudio.Replay")).Text_Lambda([this]{return FText::FromString(!Preview.IsCache()?TEXT("回放结果"):Preview.IsPlaying()?TEXT("暂停回放"):TEXT("继续回放"));})
				.OnClicked_Lambda([this]
				{
					FString Message;
					if (Preview.IsCache()) Preview.TogglePause();
					else if (UAnimSequence* Cache = ValidateCache(Message)) Preview.Start(Cache, Message, true);
					Status->SetText(FText::FromString(Message));
					return FReply::Handled();
				})]
			+ SHorizontalBox::Slot().FillWidth(1).Padding(6, 0, 0, 0)[SNew(SButton).HAlign(HAlign_Center)
				.Text_Lambda([this]{return FText::FromString(bAppended ? TEXT("已追加") : TEXT("追加到序列"));})
				.ToolTipText(FText::FromString(TEXT("打开主序列并暂停，将结果接在当前角色已有动作之后。")))
				.IsEnabled_Lambda([this]{return !bAppended && FSequenceEditor::GetCurrentLevelSequence() && !FSequenceEditor::IsPlaying();})
				.OnClicked_Lambda([this]
				{
					FString Message;
					if (!FSequenceEditor::GetCurrentLevelSequence() || FSequenceEditor::IsPlaying()) Message = TEXT("请打开并暂停序列。");
					else if (!bAppended && ValidateCache(Message))
					{
						Preview.Stop();
						FJsonObject Args, Result;
						Args.SetStringField(TEXT("asset"), Baked);
						bAppended = MMDStudio::Execute(TEXT("motion.apply"), Args, Result, Message);
					}
					Status->SetText(FText::FromString(Message));
					return FReply::Handled();
				})]];
		ResultBox->AddSlot().AutoHeight()[SNew(SSlider)
			.Visibility_Lambda([this]{ return Preview.IsCache() ? EVisibility::Visible : EVisibility::Collapsed; })
			.StepSize_Lambda([this]{return 1.f/FMath::Max(Preview.Duration()*Rate,1.f);}).MouseUsesStep(true)
			.Value_Lambda([this]{return Preview.IsCache() && Preview.Duration()>0.f ? Preview.Time()/Preview.Duration():0.f;})
			.OnValueChanged_Lambda([this](float Value){Preview.SeekCache(FMath::RoundToFloat(Value*Preview.Duration()*Rate)/Rate);})];
	}

	static TSharedRef<SVerticalBox> Fold(SVerticalBox& Main, const TCHAR* Label)
	{
		TSharedRef<SVerticalBox> Rows = SNew(SVerticalBox);
		Main.AddSlot().AutoHeight().Padding(0, 4)[SNew(SExpandableArea).InitiallyCollapsed(true)
			.AreaTitle(FText::FromString(Label)).Padding(FMargin(6, 4)).BodyContent()[Rows]];
		return Rows;
	}

	void MakeOptions(SVerticalBox& Main)
	{
		auto Toggle = [this](SVerticalBox& Rows, const TCHAR* Label, FString Key, bool UMMDPhysicsProfile::* Flag)
		{
			Rows.AddSlot().AutoHeight().Padding(0, 3)[SNew(SCheckBox)
				.IsChecked_Lambda([this, Flag]
				{
					FTarget T;
					if (!ReadTarget(T)) return ECheckBoxState::Unchecked;
					const bool bChecked = Flag == &UMMDPhysicsProfile::bFloor ? T.FloorEnabled() : T.Profile && T.Profile->*Flag;
					return bChecked ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
				})
				.OnCheckStateChanged_Lambda([this, Key](ECheckBoxState State)
				{
					FJsonObject Args;
					Args.SetBoolField(Key, State == ECheckBoxState::Checked);
					Run(TEXT("physics.configure"), Args);
				})[SNew(STextBlock).Text(FText::FromString(Label))]];
		};
		const auto Options = Fold(Main, TEXT("模拟与烘焙设置"));
		Toggle(*Options, TEXT("地面碰撞 · Z = 0"), TEXT("floor"), &UMMDPhysicsProfile::bFloor);
		Numeric(*Options, TEXT("重力 m/s²"), [this]() -> TOptional<double>
		{
			FTarget T;
			if (!ReadTarget(T)) return {};
			return T.Gravity();
		}, [this](double V)
		{
			FJsonObject Args;
			Args.SetNumberField(TEXT("gravity"), V);
			Run(TEXT("physics.configure"), Args);
		}, 0, 100);
		Numeric(*Options, TEXT("预热帧数"), [this]() -> TOptional<double>{return double(Warmup);},
			[this](double V){ Warmup = FMath::RoundToInt(V); }, 0, 600, 0);
		Options->AddSlot().AutoHeight().Padding(0, 4)[SNew(SCheckBox)
			.IsChecked_Lambda([this]{ return Rate == 60 ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
			.OnCheckStateChanged_Lambda([this](ECheckBoxState State){ Rate = State == ECheckBoxState::Checked ? 60 : 30; })
			[SNew(STextBlock).Text(FText::FromString(TEXT("使用 60 fps 烘焙（默认 30 fps）")))]];
		Options->AddSlot().AutoHeight().Padding(0, 6)[SNew(SButton).Text(FText::FromString(TEXT("重置模拟姿势")))
			.OnClicked_Lambda([this]{ Run(TEXT("physics.reset"), {}); return FReply::Handled(); })];
		Options->AddSlot().AutoHeight()[SNew(SButton).Text(FText::FromString(TEXT("恢复角色原始物理设置…")))
			.IsEnabled_Lambda([this]{ FTarget T; return ReadTarget(T) && T.Profile; })
			.OnClicked_Lambda([this]
			{
				FTarget T;
				if (!T.Resolve() || !T.Profile) return FReply::Handled();
				FJsonObject Args;
				Args.SetStringField(TEXT("actor"), T.Mesh->GetOwner()->GetPathName());
				const FText Question = FText::FromString(FString::Printf(TEXT("清除“%s”的所有刚体、关节和环境修改？"), *T.Mesh->GetOwner()->GetActorLabel()));
				if (FMessageDialog::Open(EAppMsgType::YesNo, Question) == EAppReturnType::Yes) Run(TEXT("physics.restore"), Args);
				return FReply::Handled();
			})];

		const auto Bodies = Fold(Main, TEXT("刚体"));
		Toggle(*Bodies, TEXT("在视口显示并点选刚体"), TEXT("show_bodies"), &UMMDPhysicsProfile::bShowBodies);
		Index(*Bodies, false);
		auto Scalar=[this, Bodies](const TCHAR* Label,const FString& Key,auto Field,double Max,int32 Precision=3){
			Numeric(*Bodies, Label,[this, Field]()->TOptional<double>{ FTarget T; if (!ReadTarget(T)) return {}; int32 I=T.Profile?T.Profile->SelectedBody:0; if (!T.Data->Rigids.IsValidIndex(I)) return {};return double(T.Body(I).*Field);},
				[this,Key](double V){FTarget T; if (!T.Resolve()) return;FJsonObject A;A.SetNumberField(TEXT("index"),T.Profile?T.Profile->SelectedBody:0);A.SetNumberField(Key,V);Run(TEXT("physics.body"),A);},0,Max,Precision);
		};
		Scalar(TEXT("质量"),TEXT("mass"),&FMMDPhysicsRigidBodyData::Mass,10000);
		Scalar(TEXT("线性阻尼"),TEXT("linear_damping"),&FMMDPhysicsRigidBodyData::LinearDamping,1);
		Scalar(TEXT("旋转阻尼"),TEXT("angular_damping"),&FMMDPhysicsRigidBodyData::AngularDamping,1);
		Scalar(TEXT("摩擦"),TEXT("friction"),&FMMDPhysicsRigidBodyData::Friction,10);
		Scalar(TEXT("弹性"),TEXT("restitution"),&FMMDPhysicsRigidBodyData::Restitution,1);
		Scalar(TEXT("碰撞组 (0–15)"),TEXT("group"),&FMMDPhysicsRigidBodyData::CollisionGroup,15,0);
		Scalar(TEXT("碰撞掩码"),TEXT("mask"),&FMMDPhysicsRigidBodyData::CollisionMask,65535,0);
		Advanced(*Bodies, false);

		const auto Joints = Fold(Main, TEXT("关节"));
		Toggle(*Joints, TEXT("在视口显示并点选关节"), TEXT("show_joints"), &UMMDPhysicsProfile::bShowJoints);
		Index(*Joints, true);
		Advanced(*Joints, true);
	}

public:
	SLATE_BEGIN_ARGS(SPhysicsPanel) {}
	SLATE_END_ARGS()
	void Construct(const FArguments&)
	{
		TSharedRef<SVerticalBox> Main = SNew(SVerticalBox);
		ChildSlot[SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()[SNew(STextBlock).Margin(FMargin(12)).AutoWrapText(true)
				.Visibility_Lambda([this]{ return Current.IsValid() ? EVisibility::Collapsed : EVisibility::Visible; })
				.Text(FText::FromString(TEXT("在关卡中选中一个带刚体的 MMD 角色，即可试播和烘焙物理。")))]
			+ SVerticalBox::Slot().FillHeight(1)[SNew(SScrollBox)
				.Visibility_Lambda([this]{ return Current.IsValid() ? EVisibility::Visible : EVisibility::Collapsed; })
				+ SScrollBox::Slot().Padding(12, 0, 12, 10)[Main]]];
		MakeControls(*Main);
		Main->AddSlot().AutoHeight()[SAssignNew(Status, STextBlock).AutoWrapText(true)];
		MakeResult(*Main);
		MakeOptions(*Main);
		RefreshSource(0., true);
	}
};

TSharedRef<SWidget> MakePanel() { return SNew(SPhysicsPanel); }
}
