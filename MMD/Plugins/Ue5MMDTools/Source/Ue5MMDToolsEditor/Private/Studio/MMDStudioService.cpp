#include "Studio/MMDStudioService.h"
#include "Studio/MMDStudioMaterials.h"
#include "Studio/MMDStudioPhysics.h"
#include "Studio/MMDStudioProduction.h"
#include "Actors/AMMDActor.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Stage/MMDStageActor.h"
#include "Stage/MMDStageRenderPreset.h"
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
		Client->ViewFOV = Lens->FieldOfView;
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

	static bool SetupRig(UWorld* World, const FJsonObject& Args, FJsonObject& Result, FString& Error)
	{
		AActor* Subject = Resolve(World, Args);
		if (!Subject && Args.HasField(TEXT("actor"))) { Error = TEXT("找不到指定的布光对象。"); return false; }
		FVector Center(0,0,120), Extent;
		if (Subject) Subject->GetActorBounds(false, Center, Extent);
		if (!ReadVector(Args, TEXT("location"), Center)) { Error = TEXT("布光中心需要三个坐标。"); return false; }
		FString Preset = TEXT("portrait");
		Args.TryGetStringField(TEXT("preset"), Preset);
		const bool bSunset = Preset == TEXT("sunset");
		if (!bSunset && Preset != TEXT("portrait")) { Error = TEXT("灯组支持 portrait 或 sunset。"); return false; }
		// 高位柔光避开正面眼部高光，夕阳将主要暖色放在轮廓光上。
		const FRotator Angles[] = {
			bSunset ? FRotator(-60,-22,0) : FRotator(-84,-35,0),
			bSunset ? FRotator(-41,-166,0) : FRotator(-64,145,0),
			bSunset ? FRotator(-28,139,0) : FRotator(-56,35,0)
		};
		const TCHAR* Labels[] = {TEXT("MMD Key"), TEXT("MMD Fill"), TEXT("MMD Rim")};
		const float Intensities[] = {bSunset ? 1.25f : 2.2f, bSunset ? .3f : .48f, bSunset ? 1.55f : .85f};
		const float Temperatures[] = {bSunset ? 4100.f : 5600.f, 7100.f, bSunset ? 2800.f : 6000.f};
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
		FScopedTransaction Transaction(NSLOCTEXT("MMDStudio", "LightRig", "设置 MMD 三点灯组"));
		Level->Modify();
		TArray<ALight*> Created;
		TArray<TSharedPtr<FJsonValue>> Items;
		for (int32 Index = 0; Index < 3; ++Index)
		{
			FActorSpawnParameters Params;
			Params.ObjectFlags |= RF_Transactional;
			Params.OverrideLevel = Level;
			// 方向光可直接使用 UE 的照度单位。所有灯均可在大纲中独立编辑。
			const FVector Local = -Angles[Index].Vector() * 260.;
			const FVector Offset = Subject ? Subject->GetActorQuat().RotateVector(Local) : Local;
			ALight* Light = Previous.IsEmpty() ? World->SpawnActor<ADirectionalLight>(Center + Offset, FRotator::ZeroRotator, Params) : Previous[Index];
			if (!Light)
			{
				for (ALight* Existing : Created) World->EditorDestroyActor(Existing, true);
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
			ULightComponent* Component = Light->GetLightComponent();
			Component->Modify();
			Component->SetMobility(EComponentMobility::Movable);
			// 方向光类默认带有俯角，生成后按世界方向设置，避免重复俯转。
			Light->SetActorLocationAndRotation(Center + Offset, (-Offset).Rotation());
			Component->SetIntensity(Intensities[Index]);
			Component->SetUseTemperature(true);
			Component->SetTemperature(Temperatures[Index]);
			Component->SetCastShadows(Index == 0);
			auto* Sun = CastChecked<UDirectionalLightComponent>(Component);
			Sun->LightSourceAngle = Index == 0 ? (bSunset ? 2.f : 6.f) : 10.f;
			Sun->ForwardShadingPriority = Index == 0 ? 1 : 0;
			Light->PostEditChange();
			TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
			Describe(Light, *Item);
			Items.Add(MakeShared<FJsonValueObject>(Item));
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
		Subject->GetActorBounds(false, Center, Extent);
		if (Extent.Z < 1) { Error = TEXT("当前对象没有有效的角色范围。"); return false; }
		const bool bPortrait = Shot == TEXT("portrait");
		if (bPortrait) Center.Z += Extent.Z * .64;
		const FVector Direction = Subject->GetActorQuat().GetRightVector();
		FScopedTransaction Transaction(NSLOCTEXT("MMDStudio", "Camera", "添加 MMD 电影机"));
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
		const double Distance = bPortrait ? Extent.Z * 2.1 : MMDGetBoundsFramingDistance(
			FBox::BuildAABB(Center, Extent), Direction, Lens->AspectRatio, Lens->GetHorizontalFieldOfView());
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
}

bool Execute(const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error)
{
	if (!IsInGameThread() || !GEditor || GEditor->PlayWorld || GEditor->IsTransactionActive())
	{ Error = TEXT("请先结束 PIE 或当前编辑操作。"); return false; }
	UWorld* World = GEditor->GetEditorWorldContext().World();
	if (!World || !World->GetCurrentLevel()) { Error = TEXT("没有打开编辑关卡。"); return false; }
	if (Action == TEXT("scene.inspect")) return Scene::Inspect(World, Args, Result, Error);
	if (Action == TEXT("asset.search")) return Scene::Search(Args, Result, Error);
	if (Action == TEXT("viewport.look")) return Scene::Look(World, Args, Result, Error);
	if (Action == TEXT("viewport.capture")) return Scene::Capture(Result, Error);
	if (FLevelUtils::IsLevelLocked(World->GetCurrentLevel())) { Error = TEXT("当前层级已锁定。"); return false; }
	if (Action == TEXT("actor.spawn")) return Scene::Spawn(World, Args, Result, Error);
	if (Action == TEXT("light.rig")) return Scene::SetupRig(World, Args, Result, Error);
	if (Action.StartsWith(TEXT("material."))) return MMDStudioMaterials::Execute(Action, Args, Result, Error);
	if (Action.StartsWith(TEXT("physics."))) return MMDStudioPhysics::Execute(Action, Args, Result, Error);
	if (Action.StartsWith(TEXT("sequence.")) || Action.StartsWith(TEXT("motion.")) || Action == TEXT("render.queue")) return MMDStudioProduction::Execute(Action, Args, Result, Error);
	const bool bLight = Action == TEXT("light.set");
	if (!bLight && Action != TEXT("actor.select") && Action != TEXT("actor.transform") && Action != TEXT("camera.frame") && Action != TEXT("camera.set"))
	{ Error = TEXT("未注册的工作台操作。"); return false; }
	AActor* Actor = Scene::Resolve(World, Args);
	if (!Actor || !Actor->IsEditable() || FLevelUtils::IsLevelLocked(Actor->GetLevel())) { Error = TEXT("请选中一个可编辑对象，或传入完整 actor 路径。"); return false; }
	if (Action == TEXT("camera.frame")) return Scene::Frame(World, Actor, Args, Result, Error);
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
