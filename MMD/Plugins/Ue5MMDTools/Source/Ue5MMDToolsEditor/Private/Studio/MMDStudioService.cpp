#include "Studio/MMDStudioService.h"
#include "Studio/MMDStudioLooks.h"
#include "Studio/MMDStudioMaterials.h"
#include "Studio/MMDStudioMaterialFraming.h"
#include "Studio/MMDStudioPhysics.h"
#include "Studio/MMDStudioProduction.h"
#include "Actors/AMMDActor.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Stage/MMDStageActor.h"
#include "Stage/MMDStageRenderPreset.h"
#include "Stage/MMDStageMaterialState.h"
#include "Stage/MMDStudioStyleState.h"
#include "Import/MMDModelDataAsset.h"
#include "UI/MMDPreviewFraming.h"
#include "CineCameraActor.h"
#include "CineCameraComponent.h"
#include "Components/LightComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/DirectionalLight.h"
#include "Engine/Selection.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMeshActor.h"
#include "EngineUtils.h"
#include "ImageUtils.h"
#include "LevelEditorViewport.h"
#include "LevelUtils.h"
#include "Misc/FileHelper.h"
#include "LevelSequence.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "MovieScene.h"
#include "MovieSceneTrack.h"
#include "ScopedTransaction.h"
#include "UnrealClient.h"

namespace MMDStudio
{
namespace Scene
{
	static AActor* Resolve(UWorld* World, const FJsonObject& Args)
	{
		FString Path;
		if (Args.HasField(TEXT("actor")))
		{
			if (!Args.TryGetStringField(TEXT("actor"), Path) || Path.IsEmpty()) return nullptr;
			for (TActorIterator<AActor> It(World); It; ++It)
				if (It->GetPathName() == Path) return *It;
			return nullptr;
		}
		USelection* Selection = GEditor->GetSelectedActors();
		AActor* Selected = Selection->Num() == 1 ? Cast<AActor>(Selection->GetSelectedObject(0)) : nullptr;
		return IsValid(Selected) && Selected->GetWorld() == World ? Selected : nullptr;
	}

	static bool ReadVector(const FJsonObject& Args, const TCHAR* Key, FVector& Value)
	{
		if (!Args.HasField(Key)) return true;
		const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
		if (!Args.TryGetArrayField(Key, Array) || Array->Num() != 3) return false;
		for (int32 Index = 0; Index < 3; ++Index)
		{
			if ((*Array)[Index]->Type != EJson::Number || !(*Array)[Index]->TryGetNumber(Value[Index]) || !FMath::IsFinite(Value[Index]) || FMath::Abs(Value[Index]) > 1.e8) return false;
		}
		return true;
	}

	static TArray<TSharedPtr<FJsonValue>> Vec(const FVector& V)
	{
		return {MakeShared<FJsonValueNumber>(V.X), MakeShared<FJsonValueNumber>(V.Y), MakeShared<FJsonValueNumber>(V.Z)};
	}

	static void Describe(AActor* Actor, FJsonObject& Result)
	{
		Result.SetStringField(TEXT("actor"), Actor->GetPathName());
		Result.SetStringField(TEXT("label"), Actor->GetActorLabel());
		Result.SetStringField(TEXT("class"), Actor->GetClass()->GetName());
		Result.SetArrayField(TEXT("location"), Vec(Actor->GetActorLocation()));
		const FRotator Rotation = Actor->GetActorRotation();
		Result.SetArrayField(TEXT("rotation"), Vec({Rotation.Pitch, Rotation.Yaw, Rotation.Roll}));
		Result.SetBoolField(TEXT("selected"), Actor->IsSelected());
		if (const auto* Light = Cast<ALight>(Actor))
		{
			Result.SetNumberField(TEXT("intensity"), Light->GetLightComponent()->Intensity);
			Result.SetNumberField(TEXT("temperature"), Light->GetLightComponent()->Temperature);
		}
		if (const auto* Camera = Cast<ACineCameraActor>(Actor))
		{
			const UCineCameraComponent* Lens = Camera->GetCineCameraComponent();
			Result.SetNumberField(TEXT("lens"), Lens->CurrentFocalLength);
			Result.SetNumberField(TEXT("aperture"), Lens->CurrentAperture);
			Result.SetNumberField(TEXT("focus"), Lens->FocusSettings.ManualFocusDistance);
		}
	}

	static bool Search(const FJsonObject& Args, FJsonObject& Result, FString& Error)
	{
		FString Folder = TEXT("/Game"), Filter, Class;
		Args.TryGetStringField(TEXT("folder"), Folder);
		Args.TryGetStringField(TEXT("filter"), Filter);
		Args.TryGetStringField(TEXT("class_name"), Class);
		Folder.RemoveFromEnd(TEXT("/"));
		IAssetRegistry& Registry = FAssetRegistryModule::GetRegistry();
		if (Folder.Len() >= NAME_SIZE || !Folder.StartsWith(TEXT("/")) || !Registry.PathExists(Folder))
		{ Error = TEXT("请指定已挂载的 UE 资产目录。"); return false; }
		FARFilter Query;
		Query.PackagePaths.Add(FName(*Folder));
		Query.bRecursivePaths = true;
		TArray<TSharedPtr<FJsonValue>> Items;
		Registry.EnumerateAssets(Query, [&](const FAssetData& Asset)
		{
			if ((!Class.IsEmpty() && !Asset.AssetClassPath.GetAssetName().ToString().Equals(Class, ESearchCase::IgnoreCase)) ||
				(!Filter.IsEmpty() && !Asset.AssetName.ToString().Contains(Filter))) return true;
			if (Items.Num() >= 200) { Result.SetBoolField(TEXT("truncated"), true); return false; }
			auto Item = MakeShared<FJsonObject>();
			Item->SetStringField(TEXT("asset"), Asset.GetSoftObjectPath().ToString());
			Item->SetStringField(TEXT("class"), Asset.AssetClassPath.GetAssetName().ToString());
			Items.Add(MakeShared<FJsonValueObject>(Item));
			return true;
		});
		Result.SetArrayField(TEXT("assets"), Items);
		return true;
	}

	static bool AdjustCamera(AActor* Actor, const FJsonObject& Args, FJsonObject& Result, FString& Error)
	{
		auto* Camera = Cast<ACineCameraActor>(Actor);
		if (!Camera) { Error = TEXT("请选择电影摄像机。"); return false; }
		auto* Lens = Camera->GetCineCameraComponent();
		const auto& Limits = Lens->LensSettings;
		const auto Read = [&Args](const TCHAR* Key, float& Value, float Min, float Max)
		{
			return !Args.HasField(Key) || (Args.HasTypedField<EJson::Number>(Key) && Args.TryGetNumberField(Key, Value)
				&& FMath::IsFinite(Value) && Value >= Min && Value <= Max);
		};
		float FocalLength = Lens->CurrentFocalLength, Aperture = Lens->CurrentAperture;
		FCameraFocusSettings Focus = Lens->FocusSettings;
		if ((!Args.HasField(TEXT("lens")) && !Args.HasField(TEXT("aperture")) && !Args.HasField(TEXT("focus")))
			|| !Read(TEXT("lens"), FocalLength, Limits.MinFocalLength, Limits.MaxFocalLength)
			|| !Read(TEXT("aperture"), Aperture, Limits.MinFStop, Limits.MaxFStop)
			|| !Read(TEXT("focus"), Focus.ManualFocusDistance, 0.1f, 1.e8f))
		{ Error = TEXT("请在镜头允许范围内指定焦距、光圈或手动对焦距离。"); return false; }
		const FScopedTransaction Transaction(NSLOCTEXT("MMDStudio", "Lens", "调整 MMD 镜头"));
		Camera->Modify();
		Lens->Modify();
		Lens->SetCurrentFocalLength(FocalLength);
		Lens->SetCurrentAperture(Aperture);
		if (Args.HasField(TEXT("focus")))
		{
			Focus.FocusMethod = ECameraFocusMethod::Manual;
			Lens->SetFocusSettings(Focus);
		}
		Lens->PostEditChange();
		GEditor->RedrawLevelEditingViewports();
		Describe(Camera, Result);
		return true;
	}

	static void Select(AActor* Actor)
	{
		GEditor->SelectNone(false, true);
		GEditor->SelectActor(Actor, true, true);
		GEditor->RedrawLevelEditingViewports();
	}

	static bool Inspect(UWorld* World, const FJsonObject& Args, FJsonObject& Result, FString& Error)
	{
		FString Filter;
		Args.TryGetStringField(TEXT("filter"), Filter);
		bool bSelected = false;
		Args.TryGetBoolField(TEXT("selected"), bSelected);
		TArray<TSharedPtr<FJsonValue>> Items;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (!It->IsListedInSceneOutliner() || (bSelected && !It->IsSelected()) || (!Filter.IsEmpty() && !It->GetActorLabel().Contains(Filter) && !It->GetClass()->GetName().Contains(Filter))) continue;
			if (Items.Num() >= 500) { Result.SetBoolField(TEXT("truncated"), true); break; }
			TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
			Describe(*It, *Item);
			Items.Add(MakeShared<FJsonValueObject>(Item));
		}
		Result.SetArrayField(TEXT("actors"), Items);
		Result.SetStringField(TEXT("level"), World->GetCurrentLevel()->GetPathName());
		return true;
	}

	static bool Look(UWorld* World, const FJsonObject& Args, FJsonObject& Result, FString& Error)
	{
		FLevelEditorViewportClient* Client = GCurrentLevelEditingViewportClient;
		if (!Client || !Client->Viewport || !Client->IsPerspective() || Client->IsAnyActorLocked())
		{ Error = TEXT("请激活未锁定到演员或序列的关卡透视视口。"); return false; }
		auto* Camera = Cast<ACameraActor>(Resolve(World, Args));
		if (!Camera || !Camera->GetCameraComponent()) { Error = TEXT("请选择一台关卡相机。"); return false; }
		UCameraComponent* Lens = Camera->GetCameraComponent();
		Client->SetViewLocation(Lens->GetComponentLocation());
		Client->SetViewRotation(Lens->GetComponentRotation());
		const FIntPoint Pixels = Client->Viewport->GetSizeXY();
		const double Aspect = double(Pixels.X) / FMath::Max(Pixels.Y, 1);
		Client->ViewFOV = float(MMDGetViewportFramingFOV(Lens->FieldOfView, Lens->AspectRatio, Aspect));
		bool bGame;
		if (Args.TryGetBoolField(TEXT("game"), bGame)) Client->SetGameView(bGame);
		Client->Invalidate();
		Describe(Camera, Result);
		Result.SetBoolField(TEXT("game"), Client->IsInGameView());
		Result.SetNumberField(TEXT("fov"), Client->ViewFOV);
		return true;
	}

	static bool Capture(FJsonObject& Result, FString& Error)
	{
		FLevelEditorViewportClient* Client = GCurrentLevelEditingViewportClient;
		if (GUsingNullRHI || !Client || !Client->Viewport || !Client->IsPerspective()) { Error = TEXT("请激活关卡透视视口并启用图形渲染。"); return false; }
		FViewport* Viewport = Client->Viewport;
		const FIntPoint Size = Viewport->GetSizeXY();
		TArray<FColor> Pixels;
		if (Size.X < 1 || Size.Y < 1 || int64(Size.X) * Size.Y > 33554432 || !GetViewportScreenShot(Viewport, Pixels) || Pixels.Num() != Size.X * Size.Y)
		{ Error = TEXT("无法读取关卡画面。"); return false; }
		for (FColor& Pixel : Pixels) Pixel.A = 255;
		TArray64<uint8> Png;
		FImageUtils::PNGCompressImageArray(Size.X, Size.Y, Pixels, Png);
		const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("MMDStudio/Frames") / (FGuid::NewGuid().ToString() + TEXT(".png")));
		if (Png.IsEmpty() || !IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true) || !FFileHelper::SaveArrayToFile(Png, *Path)) { Error = TEXT("无法保存视口图片。"); return false; }
		Result.SetStringField(TEXT("image"), Path);
		return true;
	}

	static void GetSubjectBounds(AActor* Subject, FVector& Center, FVector& Extent)
	{
		// 角色的剔除范围可能为描边或物理扩张，取景和地面位置只考虑实际姿势。
		const FBox Pose = MMDStudioMaterials::PosedBounds(Subject->FindComponentByClass<USkeletalMeshComponent>());
		if (Pose.IsValid && Pose.GetSize().Z > 2.) Pose.GetCenterAndExtents(Center, Extent);
		else Subject->GetActorBounds(false, Center, Extent);
	}

	static const FName LightRoles[] = {TEXT("MMDStudio.Key"), TEXT("MMDStudio.Fill"), TEXT("MMDStudio.Rim")};

	// 只在面板没有会话引用时查找。仅复用当前层级中标记完整且唯一的工作台对象。
	static bool FindSetup(UWorld* World, FJsonObject& Args, bool bCamera, bool bRig, FString& Error)
	{
		ULevel* Level = World->GetCurrentLevel();
		if (bCamera && !Args.HasField(TEXT("camera")))
		{
			for (TActorIterator<ACineCameraActor> It(World); It; ++It)
			{
				if (It->GetLevel() != Level || !It->ActorHasTag(TEXT("MMDStudioCamera"))) continue;
				if (Args.HasField(TEXT("camera"))) { Error = TEXT("有多台工作台相机，请在大纲中确认保留哪一台。"); return false; }
				Args.SetStringField(TEXT("camera"), It->GetPathName());
			}
		}
		if (bRig && !Args.HasField(TEXT("reuse")))
		{
			ADirectionalLight* Found[3] = {};
			int32 Count = 0;
			for (TActorIterator<ADirectionalLight> It(World); It; ++It)
			{
				if (It->GetLevel() != Level || !It->ActorHasTag(TEXT("MMDStudioLight"))) continue;
				++Count;
				const TCHAR* LegacyNames[] = {TEXT("MMD Key"),TEXT("MMD Fill"),TEXT("MMD Rim")};
				const bool bLegacy = !It->ActorHasTag(LightRoles[0]) && !It->ActorHasTag(LightRoles[1]) && !It->ActorHasTag(LightRoles[2]);
				for (int32 I = 0; I < 3; ++I)
					if (It->ActorHasTag(LightRoles[I]) || (bLegacy && It->GetActorLabel() == LegacyNames[I])) Found[I] = *It;
			}
			if (Count)
			{
				if (Count != 3 || !Found[0] || !Found[1] || !Found[2] || Found[0]->GetFolderPath() != Found[1]->GetFolderPath()
					|| Found[0]->GetFolderPath() != Found[2]->GetFolderPath())
				{ Error = TEXT("工作台灯组不完整或有多组，请在大纲检查主灯、补光和轮廓光。"); return false; }
				TArray<TSharedPtr<FJsonValue>> Paths;
				for (auto* Light : Found) Paths.Add(MakeShared<FJsonValueString>(Light->GetPathName()));
				Args.SetArrayField(TEXT("reuse"), MoveTemp(Paths));
			}
		}
		return true;
	}

	static bool SetupRig(UWorld* World, const FJsonObject& Args, FJsonObject& Result, FString& Error)
	{
		AActor* Subject = Resolve(World, Args);
		if (!Subject && Args.HasField(TEXT("actor"))) { Error = TEXT("找不到指定的布光对象。"); return false; }
		FString Preset = TEXT("portrait");
		Args.TryGetStringField(TEXT("preset"), Preset);
		const bool bSunset = Preset == TEXT("sunset");
		const bool bStudio = Preset == TEXT("studio");
		if (!bSunset && !bStudio && Preset != TEXT("portrait")) { Error = TEXT("灯组支持 studio、portrait 或 sunset。"); return false; }
		FVector Center(0,0,bStudio ? 90 : 120), Extent(60,60,90);
		if (Subject) GetSubjectBounds(Subject, Center, Extent);
		if (!ReadVector(Args, TEXT("location"), Center)) { Error = TEXT("布光中心需要三个坐标。"); return false; }
		auto* PaperMesh = bStudio ? LoadObject<UStaticMesh>(nullptr, TEXT("/Ue5MMDTools/Resources/StudioToon/SM_StudioSweep.SM_StudioSweep")) : nullptr;
		if (bStudio && !PaperMesh) { Error = TEXT("缺少工作台无缝纸资产。"); return false; }
		// 高位柔光避开正面眼部高光，夕阳将主要暖色放在轮廓光上。
		struct FLightRecipe { FRotator Rotation; float Intensity; float Kelvin; };
		static const FLightRecipe Studio[] = {
			{{-35,-53,0},2.75f,5600}, {{-14,-128,0},1.18f,7100}, {{-28,127,0},1.28f,7900} };
		static const FLightRecipe Sunset[] = {
			{{-60,-22,0},1.25f,4100}, {{-41,-166,0},.30f,7100}, {{-28,139,0},1.55f,2800} };
		static const FLightRecipe Portrait[] = {
			{{-84,-35,0},2.2f,5600}, {{-64,145,0},.48f,7100}, {{-56,35,0},.85f,6000} };
		const FLightRecipe* Recipe = bStudio ? Studio : bSunset ? Sunset : Portrait;
		const TCHAR* Labels[] = {TEXT("MMD Key"), TEXT("MMD Fill"), TEXT("MMD Rim")};
		const FName Folder(*FString::Printf(TEXT("MMD/Studio_%s"), *FGuid::NewGuid().ToString().Left(6)));
		ULevel* Level = World->GetCurrentLevel();
		TArray<ADirectionalLight*> Previous;
		if (Args.HasField(TEXT("reuse")))
		{
			TArray<FString> Paths;
			if (!Args.TryGetStringArrayField(TEXT("reuse"), Paths) || Paths.Num() != 3) { Error = TEXT("需指定完整灯组。"); return false; }
			for (const auto& Path : Paths)
			{
				ADirectionalLight* Existing = FindObject<ADirectionalLight>(nullptr, *Path);
				if (!IsValid(Existing) || Existing->GetLevel() != Level || Existing->IsLockLocation() || !Existing->IsEditable()
					|| !Existing->ActorHasTag(TEXT("MMDStudioLight")) || Previous.Contains(Existing))
				{ Error = TEXT("此灯组已更改或锁定，请检查大纲。"); return false; }
				Previous.Add(Existing);
			}
		}
		const auto SweepTag = [](const AActor* Key) { return FName(*(TEXT("MMDStudio.Sweep.") + Key->GetActorGuid().ToString())); };
		AStaticMeshActor* Sweep = nullptr;
		if (Previous.Num())
		{
			const FName Tag = SweepTag(Previous[0]);
			for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
			{
				if (It->GetLevel() != Level || !It->ActorHasTag(Tag)) continue;
				if (Sweep || !It->IsEditable() || It->IsLockLocation())
				{ Error = TEXT("棚拍背景重复或已锁定，请检查大纲。"); return false; }
				Sweep = *It;
			}
		}
		FScopedTransaction Transaction(NSLOCTEXT("MMDStudio", "LightRig", "设置 MMD 三点灯组"), !GEditor->IsTransactionActive());
		Level->Modify();
		const bool bNewSweep = bStudio && !Sweep;
		if (bNewSweep)
		{
			FActorSpawnParameters Params;
			Params.ObjectFlags |= RF_Transactional;
			Params.OverrideLevel = Level;
			Sweep = World->SpawnActor<AStaticMeshActor>(FVector::ZeroVector, FRotator::ZeroRotator, Params);
			if (!Sweep) { Transaction.Cancel(); Error = TEXT("无法放置棚拍背景。"); return false; }
		}
		TArray<ALight*> Created;
		TArray<TSharedPtr<FJsonValue>> Items;
		for (int32 Index = 0; Index < 3; ++Index)
		{
			FActorSpawnParameters Params;
			Params.ObjectFlags |= RF_Transactional;
			Params.OverrideLevel = Level;
			// 方向光可直接使用 UE 的照度单位。所有灯均可在大纲中独立编辑。
			const FVector Local = -Recipe[Index].Rotation.Vector() * 260.;
			const FVector Offset = Subject ? Subject->GetActorQuat().RotateVector(Local) : Local;
			ALight* Light = Previous.IsEmpty() ? World->SpawnActor<ADirectionalLight>(Center + Offset, FRotator::ZeroRotator, Params) : Previous[Index];
			if (!Light)
			{
				for (ALight* Existing : Created) World->EditorDestroyActor(Existing, true);
				if (bNewSweep) World->EditorDestroyActor(Sweep, true);
				Transaction.Cancel(); Error = TEXT("生成灯组失败。"); return false;
			}
			if (Previous.IsEmpty())
			{
				Created.Add(Light);
				Light->Tags.Add(TEXT("MMDStudioLight"));
				Light->SetActorLabel(Labels[Index]);
				Light->SetFolderPath(Folder);
			}
			Light->Modify();
			Light->Tags.AddUnique(LightRoles[Index]);
			ULightComponent* Component = Light->GetLightComponent();
			Component->Modify();
			Component->SetMobility(EComponentMobility::Movable);
			// 方向光类默认带有俯角，生成后按世界方向设置，避免重复俯转。
			Light->SetActorLocationAndRotation(Center + Offset, (-Offset).Rotation());
			Component->SetIntensity(Recipe[Index].Intensity);
			Component->SetUseTemperature(true);
			Component->SetTemperature(Recipe[Index].Kelvin);
			Component->SetCastShadows(Index == 0);
			auto* Sun = CastChecked<UDirectionalLightComponent>(Component);
			Sun->LightSourceAngle = Index == 0 ? (bSunset ? 2.f : 6.f) : 10.f;
			Sun->ForwardShadingPriority = Index == 0 ? 1 : 0;
			Light->PostEditChange();
			TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
			Describe(Light, *Item);
			Items.Add(MakeShared<FJsonValueObject>(Item));
		}
		if (Sweep)
		{
			Sweep->Modify();
			auto* Sheet = Sweep->GetStaticMeshComponent();
			Sheet->Modify();
			if (bNewSweep)
			{
				auto* Key = Previous.IsEmpty() ? Created[0] : Previous[0];
				Sweep->Tags.Add(SweepTag(Key));
				Sweep->SetActorLabel(TEXT("MMD · 无缝背景纸"));
				Sweep->SetFolderPath(Key->GetFolderPath());
				Sheet->SetMobility(EComponentMobility::Movable);
				Sheet->SetStaticMesh(PaperMesh);
				Sheet->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				Sheet->SetCanEverAffectNavigation(false);
				Sheet->SetCastShadow(false);
			}
			if (bStudio)
			{
				const double HalfHeight = Extent.Z > 1 ? Extent.Z : 90.;
				const FRotator Rotation(0, Subject ? Subject->GetActorRotation().Yaw : 0, 0);
				Sweep->SetActorTransform(FTransform(Rotation, Center - FVector(0,0,HalfHeight + .5), FVector(HalfHeight / 90.)));
			}
			Sheet->SetVisibility(bStudio);
			Sweep->SetActorHiddenInGame(!bStudio);
			Sweep->PostEditChange();
			Result.SetStringField(TEXT("backdrop"), Sweep->GetPathName());
		}
		Result.SetArrayField(TEXT("lights"), Items);
		GEditor->RedrawLevelEditingViewports();
		return true;
	}

	static bool Spawn(UWorld* World, const FJsonObject& Args, FJsonObject& Result, FString& Error)
	{
		FString Path;
		FVector Location = FVector::ZeroVector;
		if (!Args.TryGetStringField(TEXT("asset"), Path) || Path.Len() >= NAME_SIZE || !Path.Contains(TEXT(".")) || Path.Contains(TEXT(":"))
			|| !FPackageName::IsValidObjectPath(Path) || !ReadVector(Args, TEXT("location"), Location))
		{ Error = TEXT("需要 UE 资产完整对象路径和可选位置 [X,Y,Z]。"); return false; }
		UObject* Asset = FSoftObjectPath(Path).TryLoad();
		UBlueprint* BP = Cast<UBlueprint>(Asset);
		UClass* Class = nullptr;
		if (Cast<USkeletalMesh>(Asset)) Class = AMMDActor::StaticClass();
		else if (Cast<UStaticMesh>(Asset)) Class = AStaticMeshActor::StaticClass();
		else if (Cast<UMMDStageRenderPreset>(Asset)) Class = AMMDStageActor::StaticClass();
		else if (BP && BP->GeneratedClass && BP->GeneratedClass->IsChildOf(AMMDActor::StaticClass()) && !BP->GeneratedClass->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated)) Class = BP->GeneratedClass;
		if (!Class) { Error = TEXT("请拖入 MMD 角色蓝图、骨骼网格、静态网格或舞台预设。"); return false; }
		FScopedTransaction Transaction(NSLOCTEXT("MMDStudio", "Spawn", "放置 MMD 资产"));
		FActorSpawnParameters Params;
		Params.OverrideLevel = World->GetCurrentLevel();
		Params.ObjectFlags |= RF_Transactional;
		Params.bDeferConstruction = true;
		Params.OverrideLevel->Modify();
		const FTransform Transform(Location);
		AActor* Actor = World->SpawnActor<AActor>(Class, Transform, Params);
		if (!Actor) { Transaction.Cancel(); Error = TEXT("当前关卡无法放置此资产。"); return false; }
		if (auto* Stage = Cast<AMMDStageActor>(Actor)) Stage->RenderPreset = CastChecked<UMMDStageRenderPreset>(Asset);
		if (auto* Static = Cast<AStaticMeshActor>(Actor)) Static->GetStaticMeshComponent()->SetStaticMesh(CastChecked<UStaticMesh>(Asset));
		if (auto* Mesh = Cast<USkeletalMesh>(Asset))
		{
			auto* Character = CastChecked<AMMDActor>(Actor);
			Character->GetMeshComponent()->SetSkeletalMesh(Mesh);
			const auto* Meta = Mesh->GetAssetUserData<UMMDSkeletalMeshUserData>();
			if (Meta && Meta->ModelDataAsset) Character->SourcePMXFilePath = Meta->ModelDataAsset->SourcePMXFilePath;
		}
		Actor->FinishSpawning(Transform);
		Actor->SetActorLabel(Asset->GetName());
		Select(Actor);
		Describe(Actor, Result);
		return true;
	}

	static bool Frame(UWorld* World, AActor* Subject, const FJsonObject& Args, FJsonObject& Result, FString& Error)
	{
		FString Shot = TEXT("full");
		Args.TryGetStringField(TEXT("shot"), Shot);
		if (Shot != TEXT("full") && Shot != TEXT("portrait")) { Error = TEXT("景别支持 full 或 portrait。"); return false; }
		FVector Center, Extent;
		GetSubjectBounds(Subject, Center, Extent);
		if (Extent.Z < 1) { Error = TEXT("当前对象没有有效的角色范围。"); return false; }
		const bool bPortrait = Shot == TEXT("portrait");
		if (bPortrait)
		{
			// 取上半身，保留头顶和肩线。展开的手臂与长发不拉远半身镜头。
			Center.Z += Extent.Z * .56;
			const double UpperWidth = Extent.Z * .54;
			Extent = FVector(FMath::Min(Extent.X, UpperWidth), FMath::Min(Extent.Y, UpperWidth), Extent.Z * .44);
		}
		const FVector Direction = Subject->GetActorQuat().GetRightVector();
		FScopedTransaction Transaction(NSLOCTEXT("MMDStudio", "Camera", "添加 MMD 电影机"), !GEditor->IsTransactionActive());
		FActorSpawnParameters Params;
		Params.OverrideLevel = World->GetCurrentLevel();
		Params.ObjectFlags |= RF_Transactional;
		Params.OverrideLevel->Modify();
		FString Existing;
		ACineCameraActor* Camera = nullptr;
		if (Args.TryGetStringField(TEXT("camera"), Existing))
		{
			Camera = FindObject<ACineCameraActor>(nullptr, *Existing);
			if (!IsValid(Camera) || Camera->GetLevel()!=Params.OverrideLevel || Camera->IsLockLocation() || !Camera->IsEditable() || !Camera->ActorHasTag(TEXT("MMDStudioCamera")))
			{ Transaction.Cancel(); Error = TEXT("请检查工作台相机是否已锁定或移除。"); return false; }
		}
		else
		{
			Camera = World->SpawnActor<ACineCameraActor>(Center, (-Direction).Rotation(), Params);
			if (Camera) Camera->Tags.Add(TEXT("MMDStudioCamera"));
		}
		if (!Camera) { Transaction.Cancel(); Error = TEXT("无法创建电影机。"); return false; }
		UCineCameraComponent* Lens = Camera->GetCineCameraComponent();
		Camera->Modify();
		Lens->Modify();
		Lens->SetCurrentFocalLength(45.f);
		const double Distance = MMDGetBoundsFramingDistance(FBox::BuildAABB(Center, Extent), Direction,
			Lens->AspectRatio, Lens->GetHorizontalFieldOfView(), bPortrait ? 1.09 : 1.18);
		Camera->SetActorLocationAndRotation(Center + Direction * Distance, (-Direction).Rotation());
		FCameraFocusSettings Focus;
		Focus.ManualFocusDistance = Distance;
		Camera->GetCineCameraComponent()->SetFocusSettings(Focus);
		bool bKeepSelection = false;
		Args.TryGetBoolField(TEXT("keep_selection"), bKeepSelection);
		if (!bKeepSelection) Select(Camera);
		Describe(Camera, Result);
		return true;
	}

	static bool StudioShot(UWorld* World, AActor* Subject, FJsonObject Setup, FJsonObject& Result, FString& Error)
	{
		auto* Body = Subject->FindComponentByClass<USkeletalMeshComponent>();
		if (!Body || !Body->GetSkeletalMeshAsset()) { Error = TEXT("请先选中一位角色。"); return false; }
		const bool bKeepSelection = Subject->IsSelected() && GEditor->GetSelectedActorCount() == 1;
		if (!FindSetup(World, Setup, true, true, Error)) return false;
		FJsonObject Look, Status;
		if (!MMDStudioLooks::Execute(World, TEXT("look.status"), Look, Status, Error)) return false;
		// 已设置过的档位（包括已停用的覆盖）、局部材质和舞台预设都保持原样。
		if (!Status.HasField(TEXT("grade_actor"))) Look.SetStringField(TEXT("preset"), TEXT("daylight"));
		if (!Status.HasField(TEXT("lighting_actor"))) Look.SetStringField(TEXT("quality"), TEXT("lumen"));
		const bool bStyle = !Body->GetAssetUserData<UMMDStudioStyleState>() && !Body->GetAssetUserData<UMMDStageMaterialState>()
			&& !Body->OverrideMaterials.ContainsByPredicate([](const auto& Material) { return Material != nullptr; });
		Setup.SetStringField(TEXT("actor"), Subject->GetPathName());
		Setup.SetStringField(TEXT("preset"), TEXT("studio"));
		Setup.SetStringField(TEXT("shot"), TEXT("full"));
		Setup.SetBoolField(TEXT("keep_selection"), true);
		const auto Compose = [&]()
		{
			if (bStyle)
			{
				FJsonObject Style;
				Style.SetStringField(TEXT("actor"), Subject->GetPathName());
				Style.SetStringField(TEXT("preset"), TEXT("cel"));
				if (!MMDStudioMaterials::Execute(TEXT("material.style"), Style, Result, Error)) return false;
			}
			Result.SetBoolField(TEXT("styled"), bStyle);
			if (!SetupRig(World, Setup, Result, Error) || !Frame(World, Subject, Setup, Result, Error)) return false;
			if ((Look.HasField(TEXT("preset")) || Look.HasField(TEXT("quality")))
				&& !MMDStudioLooks::Execute(World, TEXT("look.apply"), Look, Status, Error)) return false;
			Result.SetStringField(TEXT("grade"), Status.GetStringField(TEXT("preset")));
			Result.SetStringField(TEXT("quality"), Status.GetStringField(TEXT("quality")));
			const auto* Sequence = ULevelSequenceEditorBlueprintLibrary::GetCurrentLevelSequence();
			if (Sequence && Sequence->GetMovieScene() && !Sequence->GetMovieScene()->IsReadOnly()
				&& ULevelSequenceEditorBlueprintLibrary::GetFocusedLevelSequence() == Sequence)
			{
				const auto* Cuts = Sequence->GetMovieScene()->GetCameraCutTrack();
				if (!Cuts || Cuts->GetAllSections().IsEmpty())
				{
					FJsonObject Bind;
					Bind.SetStringField(TEXT("actor"), Result.GetStringField(TEXT("actor")));
					if (!MMDStudioProduction::Execute(TEXT("sequence.camera"), Bind, Result, Error)) return false;
				}
			}
			return true;
		};
		FGuid Id;
		{
			FScopedTransaction Batch(TEXT("MMDStudio"), NSLOCTEXT("MMDStudio", "Shoot", "MMD Studio · 一键试拍"), Subject);
			if (!Batch.IsOutstanding() || !GUndo) { Error = TEXT("当前编辑器不能创建可撤销的试拍。"); return false; }
			Id = GUndo->GetContext().TransactionId;
			if (Compose())
			{
				if (bKeepSelection && (!Subject->IsSelected() || GEditor->GetSelectedActorCount() != 1)) Select(Subject);
				return true;
			}
		}
		// Cancel 只丢弃撤销记录。失败时核对本次事务 ID 后再回滚，防止撤回上一步编辑。
		if (Id.IsValid() && GEditor->Trans && GEditor->Trans->GetUndoContext().TransactionId == Id)
		{
			if (!GEditor->UndoTransaction(false)) Error += TEXT(" 回滚未完成，请检查工作台对象。");
		}
		Result = FJsonObject();
		return false;
	}
}

bool Execute(const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error)
{
	// 首次绑定切镜后 Sequencer 可能在帧末才提交事务。视口对齐只改变观察位置，不写关卡。
	if (!IsInGameThread() || !GEditor || GEditor->PlayWorld || (GEditor->IsTransactionActive() && Action != TEXT("viewport.look")))
	{ Error = TEXT("请先结束 PIE 或当前编辑操作。"); return false; }
	UWorld* World = GEditor->GetEditorWorldContext().World();
	if (!World || !World->GetCurrentLevel()) { Error = TEXT("没有打开编辑关卡。"); return false; }
	if (Action == TEXT("scene.inspect")) return Scene::Inspect(World, Args, Result, Error);
	if (Action == TEXT("asset.search")) return Scene::Search(Args, Result, Error);
	if (Action == TEXT("viewport.look")) return Scene::Look(World, Args, Result, Error);
	if (Action == TEXT("viewport.capture")) return Scene::Capture(Result, Error);
	if (Action.StartsWith(TEXT("look."))) return MMDStudioLooks::Execute(World, Action, Args, Result, Error);
	if (FLevelUtils::IsLevelLocked(World->GetCurrentLevel())) { Error = TEXT("当前层级已锁定。"); return false; }
	if (Action == TEXT("actor.spawn")) return Scene::Spawn(World, Args, Result, Error);
	const bool bCamera = Action == TEXT("camera.frame");
	const bool bRig = Action == TEXT("light.rig");
	if (bRig || bCamera || Action == TEXT("scene.studio"))
	{
		FJsonObject Setup = Args;
		bool bReuse = false;
		Args.TryGetBoolField(TEXT("reuse_level"), bReuse);
		if (bReuse && !Scene::FindSetup(World, Setup, bCamera, bRig, Error)) return false;
		if (bRig) return Scene::SetupRig(World, Setup, Result, Error);
		AActor* Subject = Scene::Resolve(World, Args);
		if (!Subject || !Subject->IsEditable() || FLevelUtils::IsLevelLocked(Subject->GetLevel()))
		{ Error = TEXT("请先选中一个可编辑的角色。"); return false; }
		return bCamera ? Scene::Frame(World, Subject, Setup, Result, Error) : Scene::StudioShot(World, Subject, Setup, Result, Error);
	}
	if (Action.StartsWith(TEXT("material."))) return MMDStudioMaterials::Execute(Action, Args, Result, Error);
	if (Action.StartsWith(TEXT("physics."))) return MMDStudioPhysics::Execute(Action, Args, Result, Error);
	if (Action.StartsWith(TEXT("sequence.")) || Action.StartsWith(TEXT("motion.")) || Action == TEXT("render.queue")) return MMDStudioProduction::Execute(Action, Args, Result, Error);
	const bool bLight = Action == TEXT("light.set");
	if (!bLight && Action != TEXT("actor.select") && Action != TEXT("actor.transform") && Action != TEXT("camera.set"))
	{ Error = TEXT("未注册的工作台操作。"); return false; }
	AActor* Actor = Scene::Resolve(World, Args);
	if (!Actor || !Actor->IsEditable() || FLevelUtils::IsLevelLocked(Actor->GetLevel())) { Error = TEXT("请选中一个可编辑对象，或传入完整 actor 路径。"); return false; }
	if (Action == TEXT("camera.set")) return Scene::AdjustCamera(Actor, Args, Result, Error);
	if (Action == TEXT("actor.select")) Scene::Select(Actor);
	else
	{
		FVector Location = Actor->GetActorLocation();
		const FRotator R = Actor->GetActorRotation();
		FVector Angles(R.Pitch,R.Yaw,R.Roll);
		const bool bMove = Args.HasField(TEXT("location")) || Args.HasField(TEXT("rotation"));
		ALight* Light = Cast<ALight>(Actor);
		ULightComponent* Component = bLight && Light ? Light->GetLightComponent() : nullptr;
		double Intensity = 0, Temperature = 0;
		const bool bIntensity = Args.HasField(TEXT("intensity"));
		const bool bTemperature = Args.HasField(TEXT("temperature"));
		if ((bLight && !Component) || (!bMove && !bIntensity && !bTemperature) || (!bLight && (bIntensity || bTemperature))
			|| (bMove && (Actor->IsLockLocation() || !Actor->GetRootComponent()))
			|| !Scene::ReadVector(Args, TEXT("location"), Location) || !Scene::ReadVector(Args, TEXT("rotation"), Angles)
			|| (bIntensity && (!Args.TryGetNumberField(TEXT("intensity"), Intensity) || !FMath::IsFinite(Intensity) || Intensity < 0 || Intensity > 1.e9))
			|| (bTemperature && (!Args.TryGetNumberField(TEXT("temperature"), Temperature) || !FMath::IsFinite(Temperature) || Temperature < 1700 || Temperature > 12000)))
		{ Error = TEXT("请检查目标、变换锁定、坐标、强度或色温（1700–12000 K）。"); return false; }
		const FScopedTransaction Transaction(NSLOCTEXT("MMDStudio", "Adjust", "调整 MMD 场景对象"));
		Actor->Modify();
		if (bMove)
		{
			Actor->GetRootComponent()->Modify();
			Actor->SetActorLocationAndRotation(Location, FRotator(Angles.X, Angles.Y, Angles.Z));
			Actor->PostEditMove(true);
		}
		if (Component)
		{
			Component->Modify();
			if (bIntensity) Component->Intensity = Intensity;
			if (bTemperature) { Component->bUseTemperature = true; Component->Temperature = Temperature; }
			Component->PostEditChange();
		}
		GEditor->RedrawLevelEditingViewports();
	}
	Scene::Describe(Actor, Result);
	return true;
}
}
