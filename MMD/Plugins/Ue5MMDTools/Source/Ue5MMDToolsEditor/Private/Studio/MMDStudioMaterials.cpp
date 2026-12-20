#include "Studio/MMDStudioMaterials.h"
#include "Studio/MMDStudioMaterialLibrary.h"
#include "Studio/MMDStudioToonLibrary.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Selection.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Texture.h"
#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "IAssetTools.h"
#include "Import/MMDModelDataAsset.h"
#include "LevelUtils.h"
#include "MaterialDomain.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialParameters.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Rendering/MMDOutlineState.h"
#include "ScopedTransaction.h"
#include "Stage/MMDStageLibrary.h"
#include "Stage/MMDStageMaterialState.h"
#include "Stage/MMDStudioStyleState.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UnrealType.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Animation/Skeleton.h"
#include "Misc/AutomationTest.h"
#endif

#define LOCTEXT_NAMESPACE "MMDStudioMaterials"

namespace MMDStudioMaterials
{
namespace Private
{
	bool Fail(FString& Error, const FString& Reason)
	{
		Error = Reason;
		return false;
	}

	USkeletalMeshComponent* ResolveCharacter(const FString& Path, FString& Error)
	{
		UWorld* World = GEditor && !GEditor->PlayWorld ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!World)
		{
			Error = TEXT("请在编辑器关卡中操作，先结束播放或模拟。");
			return nullptr;
		}
		AActor* Actor = nullptr;
		if (!Path.IsEmpty())
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (It->GetPathName() == Path) { Actor = *It; break; }
			}
		}
		else if (USelection* Selection = GEditor->GetSelectedActors(); Selection && Selection->Num() == 1)
		{
			Actor = Cast<AActor>(Selection->GetSelectedObject(0));
		}
		if (!IsValid(Actor) || Actor->GetWorld() != World)
		{
			Error = Path.IsEmpty() ? TEXT("请在当前关卡中选中一个角色。") : TEXT("当前关卡未找到指定的 Actor 路径。");
			return nullptr;
		}
		USkeletalMeshComponent* Found = nullptr;
		TInlineComponentArray<USkeletalMeshComponent*> Components(Actor);
		for (USkeletalMeshComponent* Component : Components)
		{
			if (!IsValid(Component) || !Component->GetSkeletalMeshAsset() || Component->IsVisualizationComponent()) continue;
			if (Found)
			{
				Error = TEXT("这个角色有多个骨骼网格，无法唯一确定材质槽。");
				return nullptr;
			}
			Found = Component;
		}
		if (!Found) Error = TEXT("当前选择没有可用的骨骼网格。");
		return Found;
	}

	TArray<TSharedPtr<FJsonValue>> Strings(const TArray<FString>& Entries)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FString& Entry : Entries) Values.Add(MakeShared<FJsonValueString>(Entry));
		return Values;
	}

	TArray<FString> LibraryFolders()
	{
		TArray<FString> Folders;
		GConfig->GetArray(LibrarySection, TEXT("Folders"), Folders, GEditorPerProjectIni);
		return Folders;
	}

	FARFilter LibraryFilter(const TArray<FString>& Folders)
	{
		FARFilter Filter;
		Filter.ClassPaths.Add(UMaterialInterface::StaticClass()->GetClassPathName());
		Filter.bRecursiveClasses = true;
		Filter.bRecursivePaths = true;
		if (Folders.IsEmpty())
		{
			Filter.PackagePaths.Add(FName(TEXT("/Game")));
			Filter.PackagePaths.Add(FName(TEXT("/Ue5MMDTools")));
		}
		for (const FString& Folder : Folders) Filter.PackagePaths.Add(FName(*Folder));
		return Filter;
	}

	bool LibraryAction(const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error)
	{
		IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		TArray<FString> Folders = LibraryFolders();
		if (Action == TEXT("material.library"))
		{
			TArray<FAssetData> Assets;
			bool bParentsOnly = false;
			if (Args.HasField(TEXT("parents_only")) && (!Args.HasTypedField<EJson::Boolean>(TEXT("parents_only"))
				|| !Args.TryGetBoolField(TEXT("parents_only"), bParentsOnly))) return Fail(Error, TEXT("parents_only 必须为布尔值。"));
			Registry.GetAssets(ActiveFilter(bParentsOnly), Assets);
			TArray<FString> Paths;
			for (const FAssetData& Asset : Assets) Paths.Add(Asset.GetSoftObjectPath().ToString());
			Paths.Sort();
			Result.SetArrayField(TEXT("materials"), Strings(Paths));
		}
		else
		{
			FString Folder;
			if (!Args.TryGetStringField(TEXT("folder"), Folder) || Folder.IsEmpty()) return Fail(Error, TEXT("请填写材质包的 UE 目录，如 /Game/Looks。"));
			Folder.TrimStartAndEndInline();
			Folder.RemoveFromEnd(TEXT("/"));
			if (Action == TEXT("material.register"))
			{
				if (Folder.Len() >= NAME_SIZE || !Folder.StartsWith(TEXT("/")) || !Registry.PathExists(Folder)) return Fail(Error, TEXT("请使用内容浏览器中已挂载的材质目录。"));
				Folders.AddUnique(Folder);
			}
			else if (!Folders.Remove(Folder)) return Fail(Error, TEXT("这个目录尚未加入材质库。"));
			GConfig->SetArray(LibrarySection, TEXT("Folders"), Folders, GEditorPerProjectIni);
			GConfig->RemoveKey(LibrarySection, TEXT("Pack"), GEditorPerProjectIni);
			GConfig->Flush(false, GEditorPerProjectIni);
		}
		Result.SetStringField(TEXT("pack"), ActivePack());
		Result.SetArrayField(TEXT("folders"), Strings(Folders));
		return true;
	}

	TArray<FName> TextureNames(UMaterialInterface* Material)
	{
		TArray<FName> Names;
		if (!Material) return Names;
		TArray<FMaterialParameterInfo> Infos;
		TArray<FGuid> Ids;
		Material->GetAllTextureParameterInfo(Infos, Ids);
		for (const FMaterialParameterInfo& Info : Infos)
			if (Info.Association == EMaterialParameterAssociation::GlobalParameter) Names.AddUnique(Info.Name);
		return Names;
	}

	FName FindBase(const TArray<FName>& Names, const FString& Specified)
	{
		if (!Specified.IsEmpty()) return Names.Contains(FName(*Specified)) ? FName(*Specified) : NAME_None;
		// 忽略空格和下划线，保留底图别名优先级；显式映射始终精确匹配。
		for (const TCHAR* Alias : {TEXT("BaseColorTex"), TEXT("BaseColorMap"), TEXT("BaseColorTexture"), TEXT("BaseColor"),
			TEXT("BaseTexture"), TEXT("BaseTex"), TEXT("BaseMap"), TEXT("DiffuseTexture"), TEXT("DiffuseTex"), TEXT("DiffuseMap"),
			TEXT("Diffuse"), TEXT("Albedo"), TEXT("AlbedoMap"), TEXT("AlbedoTexture"), TEXT("AlbedoTex"), TEXT("MainTex")})
		{
			for (const FName Name : Names)
			{
				const FString Key = Name.ToString().Replace(TEXT(" "), TEXT("")).Replace(TEXT("_"), TEXT(""));
				if (Key.Equals(Alias, ESearchCase::IgnoreCase)) return Name;
			}
		}
		return NAME_None;
	}

	struct FTransfer
	{
		int32 Slot = INDEX_NONE;
		UMaterialInterface* Replacement = nullptr;
		TMap<FName, UTexture*> Textures;
		FName TintParameter;
		FLinearColor Tint;
		FName ScalarParameter = TEXT("Opacity");
		TOptional<float> Scalar;
		TOptional<float> MaskClip;
	};

	bool PrepareTransfer(UMaterialInterface* Source, UMaterialInterface* Parent, const FString& From, const FString& To,
		FTransfer& Transfer, FString& Error)
	{
		if (!Source) return Fail(Error, TEXT("源槽为空，请直接使用材质。"));
		const TArray<FName> SourceNames = TextureNames(Source);
		const TArray<FName> DestNames = TextureNames(Parent);
		const FName SourceBase = FindBase(SourceNames, From);
		const FName DestBase = FindBase(DestNames, To);
		if (SourceBase.IsNone() && (!From.IsEmpty() || !SourceNames.IsEmpty()))
			return Fail(Error, TEXT("无法识别源底图，请填写源贴图参数名或选择直接使用。"));
		if (DestBase.IsNone() && (!To.IsEmpty() || !SourceBase.IsNone()))
			return Fail(Error, TEXT("目标材质没有匹配的底图参数，请指定目标贴图参数名或选择直接使用。"));
		for (const FName Name : DestNames)
		{
			const FName SourceName = Name == DestBase ? SourceBase : Name;
			if (SourceName.IsNone() || !SourceNames.Contains(SourceName)) continue;
			UTexture* Texture = nullptr;
			if (!Source->GetTextureParameterValue(FHashedMaterialParameterInfo(SourceName), Texture) || !Texture)
			{
				if (Name == DestBase && !Parent->GetPathName().StartsWith(Toon::Root)) return Fail(Error, TEXT("源材质的底图参数没有绑定贴图。"));
				continue;
			}
			UTexture* Default = nullptr;
			Parent->GetTextureParameterValue(FHashedMaterialParameterInfo(Name), Default);
			if (!Texture->IsAsset() || Texture->HasAnyFlags(RF_Transient) || (Default &&
				(Texture->GetMaterialType() != Default->GetMaterialType() || Texture->IsCurrentlyVirtualTextured() != Default->IsCurrentlyVirtualTextured())))
				return Fail(Error, FString::Printf(TEXT("贴图 %s 无法持久化或与参数 %s 的采样类型不匹配。"), *Texture->GetName(), *Name.ToString()));
			Transfer.Textures.Add(Name, Texture);
		}
		if (Source->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("DiffuseColor")), Transfer.Tint)
			|| Source->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("BaseColor")), Transfer.Tint))
		{
			FLinearColor Unused;
			for (const TCHAR* Name : {TEXT("DiffuseColor"), TEXT("BaseColor")})
			{
				if (Parent->GetVectorParameterValue(FHashedMaterialParameterInfo(Name), Unused)) { Transfer.TintParameter = FName(Name); break; }
			}
		}
		float Value = 1.f;
		if (Parent->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Opacity")), Value)
			&& Source->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Opacity")), Value)) Transfer.Scalar = Value;
		if (Source->GetBlendMode() == BLEND_Masked && Parent->GetBlendMode() == BLEND_Masked && Parent->GetPathName().StartsWith(Toon::Root)
			&& !FMath::IsNearlyEqual(Source->GetOpacityMaskClipValue(), Parent->GetOpacityMaskClipValue()))
			Transfer.MaskClip = Source->GetOpacityMaskClipValue();
		if (Transfer.Textures.IsEmpty() && Transfer.TintParameter.IsNone()) return Fail(Error, TEXT("没有可迁移的底图或底色参数，请选择直接使用。"));
		return true;
	}

	UMaterialInstanceConstant* MakeInstance(UMaterialInterface* Parent, UObject* Outer, FName Name, const FTransfer& Transfer, bool bTune)
	{
		// 调整已有实例时复制它的覆盖和父级，避免多次调参产生过深的继承链。
		UMaterialInstanceConstant* Original = bTune ? Cast<UMaterialInstanceConstant>(Parent) : nullptr;
		UMaterialInstanceConstant* Instance = Original ? DuplicateObject<UMaterialInstanceConstant>(Original, Outer, Name)
			: NewObject<UMaterialInstanceConstant>(Outer, Name);
		if (!Instance) return nullptr;
		if (Outer != GetTransientPackage())
			Instance->SetFlags(Outer->IsA<UPackage>() ? RF_Public | RF_Standalone | RF_Transactional : RF_Transactional);
		if (!Original) Instance->SetParentEditorOnly(Parent);
		if (Transfer.MaskClip.IsSet())
		{
			Instance->BasePropertyOverrides.bOverride_OpacityMaskClipValue = true;
			Instance->BasePropertyOverrides.OpacityMaskClipValue = Transfer.MaskClip.GetValue();
		}
		for (const auto& Pair : Transfer.Textures) Instance->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(Pair.Key), Pair.Value);
		if (!Transfer.TintParameter.IsNone()) Instance->SetVectorParameterValueEditorOnly(FMaterialParameterInfo(Transfer.TintParameter), Transfer.Tint);
		if (Transfer.Scalar.IsSet()) Instance->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(Transfer.ScalarParameter), Transfer.Scalar.GetValue());
		// 新建且尚未注册的实例没有子实例或场景引用。交互更新仍刷新自身资源与参数 GUID，
		// 同时避免 UE 为每个槽遍历全部材质实例、清空虚拟纹理缓存。复制已有实例仍走完整通知。
		if (Original) Instance->PostEditChange();
		else
		{
			FPropertyChangedEvent Change(nullptr, EPropertyChangeType::Interactive);
			Instance->PostEditChangeProperty(Change);
		}
		return Instance;
	}

	bool SaveInstance(UMaterialInterface* Parent, FTransfer& Transfer, FString& Error, bool bTune = false)
	{
		FString PackageName, Name;
		const FString Base = FString::Printf(TEXT("/Game/MMDStudio/Materials/MI_%s_Slot%d"),
			*(bTune ? Parent->GetMaterial() : Parent)->GetName().Left(48), Transfer.Slot);
		FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get().CreateUniqueAssetName(Base, TEXT(""), PackageName, Name);
		if (FPackageName::DoesPackageExist(PackageName) || FindPackage(nullptr, *PackageName))
			return Fail(Error, TEXT("新实例名称已占用，未覆盖已有资产。"));
		UMaterialInstanceConstant* Instance = MakeInstance(Parent, CreatePackage(*PackageName), FName(*Name), Transfer, bTune);
		if (!Instance) return Fail(Error, TEXT("创建独立材质实例失败。"));
		if (!SaveNewAsset(Instance, Error)) return false;
		Transfer.Replacement = Instance;
		return true;
	}

	bool SaveNewAsset(UObject* Asset, FString& Error)
	{
		UPackage* Package = Asset->GetOutermost();
		const FString PackageName = Package->GetName();
		FAssetRegistryModule::AssetCreated(Asset);
		Package->MarkPackageDirty();
		const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		if (!UPackage::SavePackage(Package, Asset, *Filename, SaveArgs))
		{
			FAssetRegistryModule::AssetDeleted(Asset);
			Asset->ClearFlags(RF_Public | RF_Standalone);
			Package->SetDirtyFlag(false);
			return Fail(Error, TEXT("无法保存新资产 ") + PackageName);
		}
		return true;
	}

	void ListSlots(USkeletalMeshComponent* Component, FJsonObject& Result)
	{
		TArray<TSharedPtr<FJsonValue>> Slots;
		const auto& Materials = Component->GetSkeletalMeshAsset()->GetMaterials();
		for (int32 Index = 0; Index < Materials.Num(); ++Index)
		{
			UMaterialInterface* Current = Component->GetMaterial(Index);
			auto Entry = MakeShared<FJsonObject>();
			Entry->SetNumberField(TEXT("slot"), Index);
			Entry->SetStringField(TEXT("name"), Materials[Index].MaterialSlotName.ToString());
			Entry->SetStringField(TEXT("role"), StaticEnum<EMMDMaterialRole>()->GetNameStringByValue(static_cast<int64>(Toon::ResolveRole(Component, Index))));
			Entry->SetStringField(TEXT("material"), Current ? Current->GetPathName() : FString());
			TArray<FString> Names;
			for (const FName Name : TextureNames(Current)) Names.Add(Name.ToString());
			Entry->SetArrayField(TEXT("texture_parameters"), Strings(Names));
			Slots.Add(MakeShared<FJsonValueObject>(Entry));
		}
		Result.SetArrayField(TEXT("slots"), MoveTemp(Slots));
	}

	constexpr float MaxRGB = 16.f;

	TArray<TSharedPtr<FJsonValue>> ColorArray(const FLinearColor& Value)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const float Channel : { Value.R, Value.G, Value.B, Value.A }) Values.Add(MakeShared<FJsonValueNumber>(Channel));
		return Values;
	}

	void ScalarRange(UMaterialInterface* Source, const FMaterialParameterInfo& Info, float& Min, float& Max)
	{
		const bool bUnit = Info.Name == TEXT("Opacity") || Info.Name == TEXT("Roughness") || Info.Name == TEXT("Metallic")
			|| Info.Name == TEXT("Specular") || Info.Name == TEXT("AmbientOcclusion");
		Min = bUnit ? 0.f : -10000.f;
		Max = bUnit ? 1.f : 10000.f;
		float Low = 0.f, High = 0.f;
		if (Source->GetScalarParameterSliderMinMax(FHashedMaterialParameterInfo(Info), Low, High)
			&& FMath::IsFinite(Low) && FMath::IsFinite(High) && FMath::Max(Low, Min) < FMath::Min(High, Max))
		{
			Min = FMath::Max(Min, Low);
			Max = FMath::Min(Max, High);
		}
	}

	void ListParameters(UMaterialInterface* Source, FJsonObject& Result)
	{
		TArray<FMaterialParameterInfo> Infos;
		TArray<FGuid> Ids;
		TArray<TSharedPtr<FJsonValue>> Scalars, Colors;
		Source->GetAllScalarParameterInfo(Infos, Ids);
		for (const FMaterialParameterInfo& Info : Infos)
		{
			float Value, Min, Max;
			if (Info.Association != EMaterialParameterAssociation::GlobalParameter || Info.Name.IsNone()
				|| !Source->GetScalarParameterValue(FHashedMaterialParameterInfo(Info), Value) || !FMath::IsFinite(Value)) continue;
			ScalarRange(Source, Info, Min, Max);
			auto Item = MakeShared<FJsonObject>();
			Item->SetStringField(TEXT("name"), Info.Name.ToString());
			Item->SetNumberField(TEXT("value"), Value);
			Item->SetNumberField(TEXT("min"), Min);
			Item->SetNumberField(TEXT("max"), Max);
			Scalars.Add(MakeShared<FJsonValueObject>(Item));
		}
		Infos.Reset();
		Ids.Reset();
		Source->GetAllVectorParameterInfo(Infos, Ids);
		for (const FMaterialParameterInfo& Info : Infos)
		{
			FLinearColor Value;
			if (Info.Association != EMaterialParameterAssociation::GlobalParameter || Info.Name.IsNone()
				|| !Source->GetVectorParameterValue(FHashedMaterialParameterInfo(Info), Value)
				|| !FMath::IsFinite(Value.R) || !FMath::IsFinite(Value.G) || !FMath::IsFinite(Value.B) || !FMath::IsFinite(Value.A)) continue;
			auto Item = MakeShared<FJsonObject>();
			Item->SetStringField(TEXT("name"), Info.Name.ToString());
			Item->SetArrayField(TEXT("value"), ColorArray(Value));
			Colors.Add(MakeShared<FJsonValueObject>(Item));
		}
		Result.SetArrayField(TEXT("scalars"), MoveTemp(Scalars));
		Result.SetArrayField(TEXT("colors"), MoveTemp(Colors));
		Result.SetNumberField(TEXT("rgb_max"), MaxRGB);
		Result.SetNumberField(TEXT("alpha_max"), 1);
	}

	bool ReadAdjustment(UMaterialInterface* Source, const FJsonObject& Args, FTransfer& Change, FString& Error)
	{
		FString Parameter;
		if (!Args.HasTypedField<EJson::String>(TEXT("parameter")) || !Args.TryGetStringField(TEXT("parameter"), Parameter)
			|| Parameter.IsEmpty() || Parameter.Len() >= NAME_SIZE) return Fail(Error, TEXT("请提供 material.parameters 列出的参数名。"));
		const bool bScalar = Args.HasTypedField<EJson::Number>(TEXT("value"));
		if (!bScalar && !Args.HasTypedField<EJson::Array>(TEXT("value"))) return Fail(Error, TEXT("value 需要数字或四个数字组成的 RGBA 数组。"));
		TArray<FMaterialParameterInfo> Infos;
		TArray<FGuid> Ids;
		if (bScalar) Source->GetAllScalarParameterInfo(Infos, Ids);
		else Source->GetAllVectorParameterInfo(Infos, Ids);
		const FMaterialParameterInfo Info(FName(*Parameter, FNAME_Find));
		if (Info.Name.IsNone() || !Infos.Contains(Info)) return Fail(Error, TEXT("当前材质没有该类型的全局参数，请用 material.parameters 核对名称和类型。"));
		if (bScalar)
		{
			float Min, Max;
			ScalarRange(Source, Info, Min, Max);
			const double Value = Args.GetNumberField(TEXT("value"));
			if (!FMath::IsFinite(Value) || Value < Min || Value > Max)
				return Fail(Error, FString::Printf(TEXT("标量超出允许范围 [%g, %g]。"), Min, Max));
			Change.ScalarParameter = Info.Name;
			Change.Scalar = static_cast<float>(Value);
		}
		else
		{
			const auto& Channels = Args.GetArrayField(TEXT("value"));
			if (Channels.Num() != 4) return Fail(Error, TEXT("请传入四个通道的线性 RGBA。"));
			float Values[4];
			for (int32 i = 0; i < 4; ++i)
			{
				double Value;
				if (!Channels[i] || Channels[i]->Type != EJson::Number || !Channels[i]->TryGetNumber(Value) || !FMath::IsFinite(Value)
					|| Value < 0 || Value > (i == 3 ? 1.f : MaxRGB)) return Fail(Error, TEXT("线性 RGB 范围为 0 至 16，Alpha 范围为 0 至 1。"));
				Values[i] = static_cast<float>(Value);
			}
			Change.TintParameter = Info.Name;
			Change.Tint = FLinearColor(Values[0], Values[1], Values[2], Values[3]);
		}
		return true;
	}

	void BindChanges(USkeletalMeshComponent* Component, TConstArrayView<FTransfer> Changes)
	{
		const FScopedTransaction Transaction(LOCTEXT("ChangeSlots", "MMD Studio · 更改角色材质"));
		Component->GetOwner()->Modify();
		Component->SetFlags(RF_Transactional);
		Component->Modify();
		for (const FTransfer& Change : Changes) Component->SetMaterial(Change.Slot, Change.Replacement);
		Component->GetOwner()->MarkPackageDirty();
		GEditor->RedrawLevelEditingViewports();
	}

	bool ReadSlot(USkeletalMeshComponent* Component, const FJsonObject& Args, int32& Slot, FString& Error)
	{
		const int32 Count = Component->GetSkeletalMeshAsset()->GetMaterials().Num();
		double Requested = -1;
		if (!Args.HasTypedField<EJson::Number>(TEXT("slot")) || !Args.TryGetNumberField(TEXT("slot"), Requested)
			|| !(Requested >= 0 && Requested < Count) || Requested != static_cast<int32>(Requested))
			return Fail(Error, TEXT("请指定有效的整数材质槽 slot，从 0 开始。"));
		Slot = static_cast<int32>(Requested);
		return true;
	}

	struct FReplacementPlan
	{
		UMaterialInterface* Parent = nullptr;
		bool bCreate = false;
		bool bBlendChanged = false;
		TArray<FTransfer> Changes;
	};

	bool PrepareReplacements(USkeletalMeshComponent* Component, int32 Slot, const FJsonObject& Args,
		bool bReset, bool bPreview, FReplacementPlan& Plan, FString& Error)
	{
		const int32 Count = Component->GetSkeletalMeshAsset()->GetMaterials().Num();
		bool bSameRole = false;
		if (Args.HasField(TEXT("same_role")) && !Args.TryGetBoolField(TEXT("same_role"), bSameRole)) return Fail(Error, TEXT("same_role 必须为布尔值。"));
		const EMMDMaterialRole Role = Toon::ResolveRole(Component, Slot);
		if (bSameRole && Role == EMMDMaterialRole::Generic) return Fail(Error, TEXT("通用槽未识别出具体部位，请取消同类替换。"));
		UMaterialInterface*& Parent = Plan.Parent;
		FString Mode = TEXT("parent"), SourceBase, DestBase;
		if (!bReset)
		{
			FString Path;
			if ((Args.HasField(TEXT("mode")) && !Args.TryGetStringField(TEXT("mode"), Mode)) || (Mode != TEXT("parent") && Mode != TEXT("direct")))
				return Fail(Error, TEXT("mode 仅支持 parent 或 direct。"));
			if (!Args.TryGetStringField(TEXT("material"), Path) || Path.Len() >= NAME_SIZE || !FPackageName::IsValidObjectPath(Path) || !Path.Contains(TEXT(".")) || Path.Contains(TEXT(":")))
				return Fail(Error, TEXT("请提供完整材质资产路径，如 /Game/Looks/M_Linen.M_Linen。"));
			if ((Args.HasField(TEXT("base_parameter")) && !Args.TryGetStringField(TEXT("base_parameter"), DestBase))
				|| (Args.HasField(TEXT("source_base_parameter")) && !Args.TryGetStringField(TEXT("source_base_parameter"), SourceBase))
				|| DestBase.Len() >= NAME_SIZE || SourceBase.Len() >= NAME_SIZE) return Fail(Error, TEXT("底图参数名无效。"));
			Parent = LoadObject<UMaterialInterface>(nullptr, *Path, nullptr, LOAD_Quiet | LOAD_NoWarn);
			const UMaterial* Base = Parent ? Parent->GetMaterial() : nullptr;
			if (!Base || !Parent->IsAsset() || Parent->HasAnyFlags(RF_Transient) || Base->MaterialDomain != MD_Surface)
				return Fail(Error, TEXT("请使用有效的 UE 表面材质或材质实例。"));
			// 缩略图不得触发 UE 自动写入骨骼网格使用标记。
			if (!Base->GetUsageByFlag(MATUSAGE_SkeletalMesh) && (bPreview || !Base->bAutomaticallySetUsageInEditor))
				return Fail(Error, TEXT("目标材质不支持骨骼网格，请在父材质中启用 Used with Skeletal Mesh。"));
		}
		Plan.bCreate = !bReset && Mode == TEXT("parent");
		for (int32 Index = 0; Index < Count; ++Index)
		{
			if (Index != Slot && (!bSameRole || Role != Toon::ResolveRole(Component, Index))) continue;
			FTransfer& Change = Plan.Changes.AddDefaulted_GetRef();
			Change.Slot = Index;
			UMaterialInterface* Source = Component->GetMaterial(Index);
			Change.Replacement = Plan.bCreate ? Toon::MatchBlend(Parent, Source) : Parent;
			if (Plan.bCreate && !Change.Replacement) return Fail(Error, TEXT("缺少匹配透明方式的工作台材质，已取消替换。"));
			Plan.bBlendChanged |= Change.Replacement && Source && Source->GetBlendMode() != Change.Replacement->GetBlendMode();
			if (Plan.bCreate && !PrepareTransfer(Source, Change.Replacement, SourceBase, DestBase, Change, Error))
			{
				Error = FString::Printf(TEXT("槽 %d · %s"), Index, *Error);
				return false;
			}
		}
		return true;
	}

	UMaterialInterface* MakeOutline(USkeletalMeshComponent* Component, UMaterialInterface* Source,
		int32 Slot, FName Mode)
	{
		if (Mode == TEXT("off")) return nullptr;
		if (Mode == TEXT("source")) return Source;
		float Size = 0, Screen = 0;
		FLinearColor Color;
		if (!Source->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("OutlineScreenSpace")), Screen)
			|| !Source->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("EdgeSize")), Size)
			|| !Source->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("EdgeColor")), Color)
			|| !FMath::IsFinite(Size) || Size <= 0 || Color.A <= 0) return Source;

		const bool bInk = Mode == TEXT("ink");
		FLinearColor Line(.21f, .18f, .25f);
		float Width = bInk ? 2.15f : 1.7f;
		switch (Toon::ResolveRole(Component, Slot))
		{
		case EMMDMaterialRole::Skin: Line = FLinearColor(.35f, .14f, .12f); Width *= .78f; break;
		case EMMDMaterialRole::Eye: Line = FLinearColor(.065f, .045f, .075f); Width *= .7f; break;
		case EMMDMaterialRole::Hair: Line = FLinearColor(.09f, .165f, .21f); break;
		case EMMDMaterialRole::Metal: Line = FLinearColor(.14f, .155f, .22f); Width *= .88f; break;
		default: break;
		}
		Line = FMath::Lerp(Color, Line, .9f) * (bInk ? .1f : 1.f);
		Line.A = Color.A;
		auto* Instance = NewObject<UMaterialInstanceConstant>(Component, NAME_None, RF_Transactional);
		Instance->SetParentEditorOnly(Source);
		Instance->SetVectorParameterValueEditorOnly(TEXT("EdgeColor"), Line);
		// 限制极细的 PMX 线宽，顶点 EdgeScale 仍由原材质处理。
		Instance->SetScalarParameterValueEditorOnly(TEXT("EdgeSize"), FMath::Clamp(Size, .9f, 1.22f));
		Instance->SetScalarParameterValueEditorOnly(TEXT("OutlineScreenSpace"), 1.f);
		Instance->SetScalarParameterValueEditorOnly(TEXT("OutlinePixelWidth"), Width);
		Instance->SetScalarParameterValueEditorOnly(TEXT("OutlineReferenceHeight"), 1080.f);
		Instance->PostEditChange();
		return Instance;
	}

	int32 ApplyOutlines(USkeletalMeshComponent* Component, UMMDStudioStyleState* State, FName Mode)
	{
		const auto* PMX = State->SourceMesh->GetAssetUserData<UMMDSkeletalMeshUserData>();
		if (!PMX || PMX->OutlineMaterials.IsEmpty() || Component->GetOverlayMaterial()
			|| Component->GetAssetUserData<UMMDOutlineState>()) return 0;

		const bool bInitial = State->Outline.IsNone();
		const int32 Count = FMath::Min(Component->GetNumMaterials(), PMX->OutlineMaterials.Num());
		State->SourceOverlays.SetNum(Count);
		State->AppliedOverlays.SetNum(Count);
		int32 Changed = 0;
		for (int32 I = 0; I < Count; ++I)
		{
			auto* Source = PMX->OutlineMaterials[I].Get();
			if (!Source) continue;
			auto* Current = Component->GetOverlayMaterial(true, I);
			if (bInitial ? Current != Source : (State->SourceOverlays[I] != Source || State->AppliedOverlays[I] != Current)) continue;
			State->SourceOverlays[I] = Source;
			State->AppliedOverlays[I] = MakeOutline(Component, Source, I, Mode);
			Component->SetOverlayMaterial(State->AppliedOverlays[I], true, I);
			++Changed;
		}
		if (Changed) State->Outline = Mode;
		return Changed;
	}

	bool ChangeOutlines(USkeletalMeshComponent* Component, const FJsonObject& Args, FJsonObject& Result, FString& Error)
	{
		FString Id;
		if (!Args.TryGetStringField(TEXT("preset"), Id)
			|| (Id != TEXT("source") && Id != TEXT("soft") && Id != TEXT("ink") && Id != TEXT("off")))
			return Fail(Error, TEXT("请选择原始、柔线、墨线或关闭。"));
		auto* State = Component->GetAssetUserData<UMMDStudioStyleState>();
		if (!State || State->SourceMesh != Component->GetSkeletalMeshAsset() || State->Outline.IsNone())
			return Fail(Error, TEXT("请先对带 PMX 描边的角色应用风格。"));
		AActor* Actor = Component->GetOwner();
		if (!Actor->IsEditable() || FLevelUtils::IsLevelLocked(Actor->GetLevel())) return Fail(Error, TEXT("当前角色不可编辑。"));
		FScopedTransaction Transaction(LOCTEXT("Outline", "MMD Studio · 角色描边"));
		Actor->Modify();
		Component->Modify();
		State->Modify();
		const int32 Changed = ApplyOutlines(Component, State, FName(*Id));
		if (!Changed)
		{
			Transaction.Cancel();
			return Fail(Error, TEXT("没有可调整的 PMX 描边，已保留当前叠加材质。"));
		}
		Actor->MarkPackageDirty();
		GEditor->RedrawLevelEditingViewports();
		Result.SetStringField(TEXT("preset"), Id);
		Result.SetNumberField(TEXT("changed"), Changed);
		return true;
	}

	bool ChangeStyle(USkeletalMeshComponent* Component, const FJsonObject& Args, FJsonObject& Result, FString& Error)
	{
		FString Id;
		if (!Args.TryGetStringField(TEXT("preset"), Id)) return Fail(Error, TEXT("请指定整角风格。"));
		const bool bRestore = Id == TEXT("original");
		const auto* Style = Toon::Styles().FindByPredicate([&Id](const Toon::FStyle& S){ return Id == S.Id; });
		if (!Style && !bRestore) return Fail(Error, TEXT("未知整角风格。"));
		AActor* Actor = Component->GetOwner();
		if (!Actor->IsEditable() || FLevelUtils::IsLevelLocked(Actor->GetLevel())) return Fail(Error, TEXT("当前角色不可编辑。"));
		if (const auto* Old = Component->GetAssetUserData<UMMDStageMaterialState>(); Old && Old->bHasMaterialSnapshot)
			return Fail(Error, TEXT("请先恢复临时预设，再应用整角风格。"));

		auto* State = Component->GetAssetUserData<UMMDStudioStyleState>();
		auto* Mesh = Component->GetSkeletalMeshAsset();
		const bool bMeshChanged = State && State->SourceMesh != Mesh;
		if (bRestore && !State) return Fail(Error, TEXT("当前角色没有工作台整角风格。"));
		if (!bRestore && bMeshChanged) return Fail(Error, TEXT("网格已更换，请先点「原材质」清理旧风格。"));
		TArray<FTransfer> Changes;
		TArray<FString> Skipped;
		if (bRestore)
		{
			for (int32 Index = 0; Index < State->Applied.Num(); ++Index)
			{
				// 只撤回此风格仍然占用的槽。后加的局部调整、其他工具的修改均保留。
				if (!State->Applied[Index] || !Component->OverrideMaterials.IsValidIndex(Index)
					|| Component->OverrideMaterials[Index] != State->Applied[Index]) continue;
				auto& Change = Changes.AddDefaulted_GetRef();
				Change.Slot = Index;
				if (!bMeshChanged && State->SourceOverrides.IsValidIndex(Index)) Change.Replacement = State->SourceOverrides[Index];
			}
		}
		else
		{
			for (int32 Index = 0; Index < Mesh->GetMaterials().Num(); ++Index)
			{
				UMaterialInterface* Source = Component->GetMaterial(Index);
				const auto Role = Toon::ResolveRole(Component, Index);
				const auto* Recipe = Toon::ForRole(*Style, int32(Role));
				if (!Source || Source->HasAnyFlags(RF_Transient))
				{
					Skipped.Add(FString::Printf(TEXT("%d · 空槽或临时材质"), Index));
					continue;
				}
				if (!Recipe) return Fail(Error, TEXT("找不到对应的部位配方。"));
				auto* Parent = LoadObject<UMaterialInterface>(nullptr, *Toon::InstancePath(*Recipe, Source->GetBlendMode()));
				if (!Parent || !Parent->GetMaterial() || !Parent->GetMaterial()->GetUsageByFlag(MATUSAGE_SkeletalMesh))
					return Fail(Error, FString::Printf(TEXT("缺少可用的风格材质 %s，角色未更改。"), Recipe->Label));
				FTransfer Change;
				Change.Slot = Index;
				Change.Replacement = Parent;
				FString Reason;
				if (Source->GetBlendMode() != Parent->GetBlendMode() || !PrepareTransfer(Source, Parent, {}, {}, Change, Reason))
				{
					Skipped.Add(FString::Printf(TEXT("%d · %s"), Index, Reason.IsEmpty() ? TEXT("特殊混合方式") : *Reason));
					continue;
				}
				Changes.Add(MoveTemp(Change));
			}
			if (Changes.IsEmpty()) return Fail(Error, TEXT("没有可迁移底色或贴图的槽，请在部位菜单单独试用。"));
		}
		FScopedTransaction Transaction(LOCTEXT("Style", "MMD Studio · 角色风格"), !GEditor->IsTransactionActive());
		Actor->Modify();
		Component->SetFlags(RF_Transactional);
		Component->Modify();
		if (bRestore)
		{
			for (int32 I = 0; I < State->SourceOverlays.Num(); ++I)
			{
				if (State->SourceOverlays[I] && State->AppliedOverlays.IsValidIndex(I)
					&& Component->GetOverlayMaterial(true, I) == State->AppliedOverlays[I])
					Component->SetOverlayMaterial(bMeshChanged ? nullptr : State->SourceOverlays[I].Get(), true, I);
			}
			Component->RemoveUserDataOfClass(UMMDStudioStyleState::StaticClass());
		}
		else
		{
			// 由组件持有，每次试色不在内容浏览器生成一整套新资产。
			for (auto& Change : Changes)
			{
				auto* Instance = MakeInstance(Change.Replacement, Component, NAME_None, Change, false);
				if (!Instance)
				{
					Transaction.Cancel();
					return Fail(Error, TEXT("创建角色材质失败，未改动绑定。"));
				}
				Change.Replacement = Instance;
			}
			if (!State)
			{
				State = NewObject<UMMDStudioStyleState>(Component, NAME_None, RF_Transactional);
				Component->AddAssetUserData(State);
			}
			State->SetFlags(RF_Transactional);
			State->Modify();
			State->SourceMesh = Mesh;
			State->Preset = FName(*Id);
			if (State->Outline.IsNone()) ApplyOutlines(Component, State, TEXT("soft"));
			if (!State->Outline.IsNone()) Result.SetStringField(TEXT("outline"), State->Outline.ToString());
			State->SourceOverrides.SetNum(Mesh->GetMaterials().Num());
			State->Applied.SetNum(Mesh->GetMaterials().Num());
			for (const auto& Change : Changes)
			{
				const int32 I = Change.Slot;
				auto* Previous = Component->OverrideMaterials.IsValidIndex(I) ? Component->OverrideMaterials[I].Get() : nullptr;
				if (State->Applied[I] != Previous) State->SourceOverrides[I] = Previous;
				State->Applied[I] = Change.Replacement;
			}
		}
		for (const auto& Change : Changes) Component->SetMaterial(Change.Slot, Change.Replacement);
		Actor->MarkPackageDirty();
		GEditor->RedrawLevelEditingViewports();
		Result.SetStringField(TEXT("preset"), Id);
		Result.SetNumberField(TEXT("changed"), Changes.Num());
		Result.SetArrayField(TEXT("skipped"), Strings(Skipped));
		return true;
	}

	bool ChangeSlots(USkeletalMeshComponent* Component, const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error)
	{
		int32 Slot;
		if (!ReadSlot(Component, Args, Slot, Error)) return false;
		Result.SetNumberField(TEXT("slot"), Slot);
		if (Action == TEXT("material.parameters"))
		{
			UMaterialInterface* Source = Component->GetMaterial(Slot);
			if (!Source) return Fail(Error, TEXT("这个材质槽为空。"));
			Result.SetStringField(TEXT("material"), Source->GetPathName());
			ListParameters(Source, Result);
			return true;
		}
		if (FLevelUtils::IsLevelLocked(Component->GetOwner()->GetLevel())) return Fail(Error, TEXT("角色所在关卡已锁定。"));
		if (const auto* State = Component->GetAssetUserData<UMMDStageMaterialState>(); State && State->bHasMaterialSnapshot)
			return Fail(Error, State->SourceMesh == Component->GetSkeletalMeshAsset()
				? TEXT("请先在材质页点击「恢复角色原材质」，再替换或调整材质。")
				: TEXT("请先在材质页点击「清理旧网格预设」，再替换或调整材质。"));
		if (Action == TEXT("material.promote"))
		{
			UMaterialInterface* Source = Component->GetMaterial(Slot);
			if (!Source || Source->GetOuter() != Component || !Source->IsA<UMaterialInstanceConstant>()
				|| !Component->GetAssetUserData<UMMDStudioStyleState>())
				return Fail(Error, TEXT("当前槽不是工作台内嵌材质。"));
			FTransfer Change;
			Change.Slot = Slot;
			if (!SaveInstance(Source, Change, Error, true)) return false;
			BindChanges(Component, MakeArrayView(&Change, 1));
			Result.SetStringField(TEXT("material"), Change.Replacement->GetPathName());
			return true;
		}
		if (Action == TEXT("material.tune"))
		{
			UMaterialInterface* Source = Component->GetMaterial(Slot);
			if (!Source || (!Source->IsAsset() && Source->GetOuter() != Component) || Source->HasAnyFlags(RF_Transient) || !Source->GetMaterial()
				|| (!Source->IsA<UMaterial>() && !Source->IsA<UMaterialInstanceConstant>()))
				return Fail(Error, TEXT("调参需要有效的父材质或已保存的常量材质实例。"));
			FTransfer Change;
			Change.Slot = Slot;
			if (!ReadAdjustment(Source, Args, Change, Error) || !SaveInstance(Source, Change, Error, true)) return false;
			BindChanges(Component, MakeArrayView(&Change, 1));
			Result.SetStringField(TEXT("previous_material"), Source->GetPathName());
			Result.SetStringField(TEXT("material"), Change.Replacement->GetPathName());
			Result.SetArrayField(TEXT("created"), Strings({Change.Replacement->GetPathName()}));
			Result.SetStringField(TEXT("parameter"), Args.GetStringField(TEXT("parameter")));
			if (Change.Scalar.IsSet()) Result.SetNumberField(TEXT("value"), Change.Scalar.GetValue());
			else Result.SetArrayField(TEXT("value"), ColorArray(Change.Tint));
			return true;
		}
		const double Start = FPlatformTime::Seconds();
		FReplacementPlan Plan;
		if (!PrepareReplacements(Component, Slot, Args, Action == TEXT("material.reset"), false, Plan, Error)) return false;
		const double Prepared = FPlatformTime::Seconds();
		// 先校验整组，再创建唯一实例。撤销只回退角色绑定，保留用户可以继续编辑的资产。
		TArray<FString> Created;
		if (Plan.bCreate)
		{
			for (FTransfer& Change : Plan.Changes)
			{
				if (!SaveInstance(Change.Replacement, Change, Error))
				{
					if (!Created.IsEmpty()) Error += TEXT("。角色未改动，已保存的实例仍在 /Game/MMDStudio/Materials。");
					Result.SetArrayField(TEXT("created"), Strings(Created));
					return false;
				}
				Created.Add(Change.Replacement->GetPathName());
			}
		}
		const double Saved = FPlatformTime::Seconds();
		BindChanges(Component, Plan.Changes);
		const double Finished = FPlatformTime::Seconds();
		if (Finished - Start >= .05 || FParse::Param(FCommandLine::Get(), TEXT("MMDStudioPerf")))
		{
			UE_LOG(LogTemp, Display, TEXT("[MMDStudio.Material] %s slots=%d instances=%d prepare=%.2fms createSave=%.2fms bind=%.2fms"),
				*Action, Plan.Changes.Num(), Created.Num(), (Prepared - Start) * 1000., (Saved - Prepared) * 1000., (Finished - Saved) * 1000.);
		}
		Result.SetArrayField(TEXT("created"), Strings(Created));
		Result.SetNumberField(TEXT("changed"), Plan.Changes.Num());
		Result.SetBoolField(TEXT("blend_changed"), Plan.bBlendChanged);
		return true;
	}
}

FName BaseTextureParameter(UMaterialInterface* Material)
{
	return Private::FindBase(Private::TextureNames(Material), FString());
}

bool PreparePreview(USkeletalMeshComponent* Source, USkinnedMeshComponent* Preview, const FJsonObject& Args, FString& Error)
{
	Error.Reset();
	if (!IsInGameThread() || !IsValid(Source) || !IsValid(Preview) || Preview == Source || !Preview->HasAnyFlags(RF_Transient)
		|| !Source->GetSkeletalMeshAsset() || Preview->GetSkinnedAsset() != Source->GetSkeletalMeshAsset())
		return Private::Fail(Error, TEXT("材质预览需要相同骨骼网格的临时副本。"));
	int32 Slot;
	Private::FReplacementPlan Plan;
	if (!Private::ReadSlot(Source, Args, Slot, Error) || !Private::PrepareReplacements(Source, Slot, Args, false, true, Plan, Error))
		return false;
	if (Plan.bCreate)
	{
		for (Private::FTransfer& Change : Plan.Changes)
		{
			UMaterialInstanceDynamic* Instance = UMaterialInstanceDynamic::Create(Change.Replacement, Preview);
			if (!Instance) return Private::Fail(Error, TEXT("无法创建临时材质实例。"));
			Instance->SetFlags(RF_Transient);
			for (const auto& Pair : Change.Textures) Instance->SetTextureParameterValue(Pair.Key, Pair.Value);
			if (!Change.TintParameter.IsNone()) Instance->SetVectorParameterValue(Change.TintParameter, Change.Tint);
			if (Change.Scalar.IsSet()) Instance->SetScalarParameterValue(Change.ScalarParameter, Change.Scalar.GetValue());
			Change.Replacement = Instance;
		}
	}
	for (const Private::FTransfer& Change : Plan.Changes) Preview->SetMaterial(Change.Slot, Change.Replacement);
	return true;
}

bool Execute(const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error)
{
	Error.Reset();
	if (!IsInGameThread()) return Private::Fail(Error, TEXT("材质操作需要在编辑器主线程执行。"));
	if (Action == TEXT("material.parent.create") || Action == TEXT("material.pack.save") || Action == TEXT("material.pack.load"))
		return Private::PackAction(Action, Args, Result, Error);
	if (Action == TEXT("material.library") || Action == TEXT("material.register") || Action == TEXT("material.unregister"))
		return Private::LibraryAction(Action, Args, Result, Error);
	if (Action != TEXT("material.list") && Action != TEXT("material.apply") && Action != TEXT("material.reset")
		&& Action != TEXT("material.promote") && Action != TEXT("material.outline")
		&& Action != TEXT("material.parameters") && Action != TEXT("material.tune") && Action != TEXT("material.restore") && Action != TEXT("material.style"))
		return Private::Fail(Error, TEXT("不支持的材质操作。"));
	FString Path;
	if (Args.HasField(TEXT("actor")) && (!Args.TryGetStringField(TEXT("actor"), Path) || Path.IsEmpty()))
		return Private::Fail(Error, TEXT("actor 应为关卡 Actor 的完整路径，省略时使用唯一选中角色。"));
	USkeletalMeshComponent* Component = Private::ResolveCharacter(Path, Error);
	if (!Component) return false;
	Result.SetStringField(TEXT("actor"), Component->GetOwner()->GetPathName());
	if (Action == TEXT("material.style")) return Private::ChangeStyle(Component, Args, Result, Error);
	if (Action == TEXT("material.outline")) return Private::ChangeOutlines(Component, Args, Result, Error);
	if (Action == TEXT("material.restore"))
	{
		const auto* State = Component->GetAssetUserData<UMMDStageMaterialState>();
		if (!State || !State->bHasMaterialSnapshot) return Private::Fail(Error, TEXT("角色没有可恢复的预设快照。"));
		const bool bMeshChanged = State->SourceMesh != Component->GetSkeletalMeshAsset();
		if (FLevelUtils::IsLevelLocked(Component->GetOwner()->GetLevel())) return Private::Fail(Error, TEXT("角色所在关卡已锁定。"));
		FScopedTransaction Transaction(LOCTEXT("Restore", "MMD Studio · 恢复角色原材质"));
		Component->GetOwner()->Modify();
		Component->SetFlags(RF_Transactional);
		Component->Modify();
		// 换网格时库函数只清理旧预设占用的槽，返回 false 表示没有回填旧网格快照。
		const bool bRestored = UMMDStageLibrary::RestoreCharacterMaterials(Component);
		if ((!bMeshChanged && !bRestored) || Component->GetAssetUserData<UMMDStageMaterialState>())
		{
			Transaction.Cancel();
			return Private::Fail(Error, TEXT("恢复角色原材质失败。"));
		}
		Result.SetBoolField(TEXT("cleared_stale_preset"), bMeshChanged);
		Component->GetOwner()->MarkPackageDirty();
		GEditor->RedrawLevelEditingViewports();
		return true;
	}
	if (Action != TEXT("material.list")) return Private::ChangeSlots(Component, Action, Args, Result, Error);
	Private::ListSlots(Component, Result);
	return true;
}
}

#undef LOCTEXT_NAMESPACE

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioMaterialTest, "Ue5MMDTools.Studio.Materials",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioMaterialTest::RunTest(const FString& Parameters)
{
	using MMDStudioMaterials::Private::FindBase;
	const TArray<FName> Names = { FName(TEXT("BaseColorMap")), FName(TEXT("CustomAlbedo")), FName(TEXT("BaseColor")) };
	TestEqual(TEXT("识别 PMX 底图"), FindBase(Names, FString()), FName(TEXT("BaseColorMap")));
	for (const TCHAR* Alias : {TEXT("Base Texture"), TEXT("BaseColor"), TEXT("Base Color"), TEXT("Albedo_Texture"), TEXT("base_color_tex")})
		TestEqual(TEXT("识别常见底图名称"), FindBase({FName(Alias)}, FString()), FName(Alias));
	TestEqual(TEXT("允许手动映射异名贴图"), FindBase(Names, TEXT("CustomAlbedo")), FName(TEXT("CustomAlbedo")));
	TestTrue(TEXT("错误显式映射不能静默回退"), FindBase(Names, TEXT("Missing")).IsNone());
	TestTrue(TEXT("未识别的源参数不能自动当作底图"), FindBase({FName(TEXT("Normal"))}, FString()).IsNone());
	const FARFilter Default = MMDStudioMaterials::Private::LibraryFilter({});
	TestTrue(TEXT("默认包含工程和插件材质"), Default.PackagePaths.Contains(FName(TEXT("/Game")))
		&& Default.PackagePaths.Contains(FName(TEXT("/Ue5MMDTools"))) && Default.bRecursiveClasses && Default.bRecursivePaths);
	const FARFilter Pack = MMDStudioMaterials::Private::LibraryFilter({TEXT("/Game/Looks")});
	TestTrue(TEXT("注册后按目录过滤"), Pack.PackagePaths.Num() == 1 && Pack.PackagePaths.Contains(FName(TEXT("/Game/Looks"))));
	FJsonObject Args, Result;
	FString Error;
	UMaterialInterface* Original = LoadObject<UMaterialInterface>(nullptr, TEXT("/Ue5MMDTools/Resources/MaterialInstance/M_MMD_Base_Opaque.M_MMD_Base_Opaque"));
	UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, TEXT("/Ue5MMDTools/Stages/Materials/M_MMD_Reference_Genshin_Opaque.M_MMD_Reference_Genshin_Opaque"));
	UTexture* Base = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/Black.Black"));
	if (!TestNotNull(TEXT("原始角色材质"), Original) || !TestNotNull(TEXT("新父材质"), Parent) || !TestNotNull(TEXT("底图"), Base)) return false;
	UMaterialInstanceConstant* Source = NewObject<UMaterialInstanceConstant>(GetTransientPackage(), NAME_None, RF_Transient);
	Source->SetParentEditorOnly(Original);
	Source->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(TEXT("BaseColorMap")), Base);
	MMDStudioMaterials::Private::FTransfer Transfer;
	if (!MMDStudioMaterials::Private::PrepareTransfer(Source, Parent, FString(), FString(), Transfer, Error))
	{
		AddError(Error);
		return false;
	}
	TestTrue(TEXT("跨材质底图参数迁移保留贴图"), Transfer.Textures.FindRef(FName(TEXT("base_color_tex"))) == Base);
	TestFalse(TEXT("异名贴图指定错误时不允许替换"), MMDStudioMaterials::Private::PrepareTransfer(Source, Parent, FString(), TEXT("Missing"), Transfer, Error));
	Args.SetStringField(TEXT("actor"), TEXT(""));
	TestFalse(TEXT("空路径不允许回退到选择"), MMDStudioMaterials::Execute(TEXT("material.reset"), Args, Result, Error));
	TestFalse(TEXT("非法操作被拒绝"), MMDStudioMaterials::Execute(TEXT("material.invalid"), Args, Result, Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioMaterialPreviewTest, "Ue5MMDTools.Studio.MaterialPreview",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioMaterialPreviewTest::RunTest(const FString& Parameters)
{
	using MMDStudioMaterials::PreparePreview;
	UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, TEXT("/Ue5MMDTools/Resources/MaterialInstance/M_MMDStandard_Translucent.M_MMDStandard_Translucent"));
	UTexture* Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/Black.Black"));
	if (!TestNotNull(TEXT("经典透明材质"), Parent) || !TestNotNull(TEXT("底图"), Texture)) return false;
	const bool bDirty = Parent->GetOutermost()->IsDirty();
	const FLinearColor Tint(.2f, .6f, .4f);
	USkeletalMesh* Mesh = NewObject<USkeletalMesh>(GetTransientPackage(), NAME_None, RF_Transient);
	Mesh->SetSkeleton(NewObject<USkeleton>(GetTransientPackage(), NAME_None, RF_Transient));
	auto* Source = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
	auto* Preview = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
	auto* Original = UMaterialInstanceDynamic::Create(Parent, Source);
	Original->SetTextureParameterValue(TEXT("BaseColorMap"), Texture);
	Original->SetVectorParameterValue(TEXT("DiffuseColor"), Tint);
	Original->SetScalarParameterValue(TEXT("Opacity"), .5f);
	for (const TCHAR* Name : { TEXT("Hair"), TEXT("Hair"), TEXT("Face") })
	{
		FSkeletalMaterial& Slot = Mesh->GetMaterials().AddDefaulted_GetRef();
		Slot.MaterialSlotName = FName(Name);
		Slot.MaterialInterface = Original;
	}
	Source->SetSkeletalMesh(Mesh);
	Preview->SetSkeletalMesh(Mesh);
	FJsonObject Args;
	FString Error;
	Args.SetNumberField(TEXT("slot"), 0);
	Args.SetStringField(TEXT("material"), Parent->GetPathName());
	TestFalse(TEXT("拒绝把源组件当作副本"), PreparePreview(Source, Source, Args, Error));
	if (!PreparePreview(Source, Preview, Args, Error)) { AddError(Error); return false; }
	auto* Instance = Cast<UMaterialInstanceDynamic>(Preview->GetMaterial(0));
	if (!TestTrue(TEXT("预览只创建临时动态实例"), Instance && Instance != Original && Instance->HasAnyFlags(RF_Transient)
		&& Instance->GetOuter() == Preview && Instance->Parent == Parent)) return false;
	UTexture* ActualTexture = nullptr;
	FLinearColor ActualTint;
	float Opacity = 0.f;
	TestTrue(TEXT("预览保留底图、底色与透明度"),
		Instance->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("BaseColorMap")), ActualTexture) && ActualTexture == Texture
		&& Instance->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("DiffuseColor")), ActualTint) && Tint.Equals(ActualTint)
		&& Instance->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Opacity")), Opacity) && Opacity == .5f);
	TestTrue(TEXT("默认只预览目标槽"), Preview->GetMaterial(1) == Original);
	Args.SetStringField(TEXT("base_parameter"), TEXT("Missing"));
	TestFalse(TEXT("预览遵循手动贴图映射的校验"), PreparePreview(Source, Preview, Args, Error));
	TestTrue(TEXT("校验失败不修改预览"), Preview->GetMaterial(0) == Instance);
	Args.RemoveField(TEXT("base_parameter"));
	Args.SetStringField(TEXT("mode"), TEXT("direct"));
	Args.SetBoolField(TEXT("same_role"), true);
	if (!PreparePreview(Source, Preview, Args, Error)) { AddError(Error); return false; }
	TestTrue(TEXT("直接替换覆盖同类槽"), Preview->GetMaterial(0) == Parent && Preview->GetMaterial(1) == Parent && Preview->GetMaterial(2) == Original);
	TestTrue(TEXT("源组件、网格和父材质未修改"), Source->GetNumOverrideMaterials() == 0 && Source->GetMaterial(0) == Original
		&& Mesh->GetMaterials()[0].MaterialInterface == Original && Parent->GetOutermost()->IsDirty() == bDirty);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioTuneTest, "Ue5MMDTools.Studio.MaterialTune",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioTuneTest::RunTest(const FString& Parameters)
{
	using namespace MMDStudioMaterials::Private;
	UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Ue5MMDTools/Resources/MaterialInstance/M_MMD_Base_Opaque.M_MMD_Base_Opaque"));
	if (!TestNotNull(TEXT("可调父材质"), Base)) return false;
	FJsonObject Info, Args;
	ListParameters(Base, Info);
	const auto& Colors = Info.GetArrayField(TEXT("colors"));
	const auto& Scalars = Info.GetArrayField(TEXT("scalars"));
	if (!TestTrue(TEXT("参数查询含标量和颜色"), !Colors.IsEmpty() && !Scalars.IsEmpty())) return false;
	const auto First = Scalars[0]->AsObject();
	Args.SetStringField(TEXT("parameter"), First->GetStringField(TEXT("name")));
	const double Min = First->GetNumberField(TEXT("min"));
	const double Max = First->GetNumberField(TEXT("max"));
	FString Error;
	FTransfer Scalar;
	Args.SetNumberField(TEXT("value"), Max + 1);
	TestFalse(TEXT("拒绝超出滑杆或硬上限的标量"), ReadAdjustment(Base, Args, Scalar, Error));
	Args.SetStringField(TEXT("value"), TEXT("1"));
	TestFalse(TEXT("拒绝字符串代替数字"), ReadAdjustment(Base, Args, Scalar, Error));
	Args.SetNumberField(TEXT("value"), (Min + Max) * .5);
	if (!TestTrue(TEXT("识别有效标量"), ReadAdjustment(Base, Args, Scalar, Error))) return false;
	UMaterialInstanceConstant* FirstMI = MakeInstance(Base, GetTransientPackage(), NAME_None, Scalar, true);
	if (!TestNotNull(TEXT("从父材质创建临时实例"), FirstMI)) return false;
	FTransfer Color;
	Args.SetStringField(TEXT("parameter"), Colors[0]->AsObject()->GetStringField(TEXT("name")));
	Args.SetArrayField(TEXT("value"), ColorArray(FLinearColor(1.f, .3f, .4f, 2.f)));
	TestFalse(TEXT("拒绝 Alpha 越界"), ReadAdjustment(FirstMI, Args, Color, Error));
	Args.SetArrayField(TEXT("value"), ColorArray(FLinearColor(17.f, .3f, .4f, 1.f)));
	TestFalse(TEXT("拒绝 RGB 越界"), ReadAdjustment(FirstMI, Args, Color, Error));
	const FLinearColor Desired(2.f, .12f, .65f, .8f);
	Args.SetArrayField(TEXT("value"), ColorArray(Desired));
	if (!TestTrue(TEXT("允许线性高亮颜色"), ReadAdjustment(FirstMI, Args, Color, Error))) return false;
	FLinearColor Before, After, Tuned;
	const FHashedMaterialParameterInfo Key(Color.TintParameter);
	if (!TestTrue(TEXT("读取原始颜色"), FirstMI->GetVectorParameterValue(Key, Before))) return false;
	UMaterialInstanceConstant* Copy = MakeInstance(FirstMI, GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UMaterialInstanceConstant::StaticClass()), Color, true);
	if (!TestNotNull(TEXT("复制已有实例"), Copy)) return false;
	TestTrue(TEXT("新实例保持原有父级"), Copy != FirstMI && Copy->Parent == FirstMI->Parent);
	float PreviousScalar = 0.f;
	TestTrue(TEXT("新实例保留前次调整"), Copy->GetScalarParameterValue(FHashedMaterialParameterInfo(Scalar.ScalarParameter), PreviousScalar)
		&& PreviousScalar == Scalar.Scalar.GetValue());
	TestTrue(TEXT("颜色覆盖仅写入副本"), Copy->GetVectorParameterValue(Key, Tuned) && Tuned.Equals(Desired)
		&& FirstMI->GetVectorParameterValue(Key, After) && After.Equals(Before));
	return true;
}
#endif
