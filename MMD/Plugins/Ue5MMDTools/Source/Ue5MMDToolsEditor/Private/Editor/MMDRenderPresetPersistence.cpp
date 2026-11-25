#include "Editor/MMDRenderPresetPersistence.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Curves/CurveLinearColor.h"
#include "Engine/ToonProfile.h"
#include "Engine/Texture.h"
#include "HAL/FileManager.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialParameters.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace
{
	UObject* FindExistingAsset(const FString& PackageName, const FString& AssetName)
	{
		if (UPackage* Package = FindPackage(nullptr, *PackageName))
		{
			if (UObject* Found = FindObject<UObject>(Package, *AssetName)) return Found;
		}
		// 不存在的包直接返回，避免对每个新资产都做一次失败的加载。
		if (!FPackageName::DoesPackageExist(PackageName)) return nullptr;
		return LoadObject<UObject>(nullptr, *(PackageName + TEXT(".") + AssetName), nullptr, LOAD_Quiet | LOAD_NoWarn);
	}

	bool IsPersistentAsset(const UObject* Object)
	{
		return Object && Object->GetOutermost() != GetTransientPackage() && !Object->HasAnyFlags(RF_Transient);
	}

	bool SavePackageOf(UObject* Asset, FString& OutError)
	{
		if (!Asset || !Asset->GetOutermost())
		{
			OutError = TEXT("保存目标资产无效");
			return false;
		}
		UPackage* Package = Asset->GetOutermost();
		Package->MarkPackageDirty();
		const FString Filename = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
		FSavePackageArgs Args;
		Args.TopLevelFlags = RF_Public | RF_Standalone;
		Args.SaveFlags = SAVE_None;
		Args.Error = GError;
		Args.bWarnOfLongFilename = false;
		if (!UPackage::SavePackage(Package, Asset, *Filename, Args))
		{
			OutError = FString::Printf(TEXT("保存资产包失败：%s"), *Package->GetName());
			return false;
		}
		return true;
	}

	bool CopyTransientCurve(const FString& Folder, const FString& Name, const TCHAR* Suffix,
		TObjectPtr<UCurveLinearColor>& Curve, MMDRenderPresetPersistence::FBatch& Batch, FString& OutError)
	{
		UCurveLinearColor* Source = Curve.Get();
		if (!Source || IsPersistentAsset(Source)) return true;
		const FString AssetName = Name + Suffix;
		const FString PackageName = Folder / AssetName;
		UObject* Existing = FindExistingAsset(PackageName, AssetName);
		UCurveLinearColor* Target = Cast<UCurveLinearColor>(Existing);
		if (Existing && !Target)
		{
			OutError = FString::Printf(TEXT("Profile 曲线资产类型冲突：%s"), *PackageName);
			return false;
		}
		if (!Target)
		{
			Target = NewObject<UCurveLinearColor>(CreatePackage(*PackageName), FName(*AssetName), RF_Public | RF_Standalone);
			FAssetRegistryModule::AssetCreated(Target);
		}
		Target->Modify();
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Target->FloatCurves); ++Index) Target->FloatCurves[Index] = Source->FloatCurves[Index];
		Curve = Target;
		Batch.Add(Target);
		return true;
	}
	UMaterialInterface* GetImmediateParent(UMaterialInterface* Source)
	{
		if (UMaterialInstance* Instance = Cast<UMaterialInstance>(Source)) return Instance->Parent.Get();
		return Source ? Source->GetMaterial() : nullptr;
	}

	bool PersistProfile(UMaterialInstanceDynamic* Source, const FString& Folder, const FString& Name,
		MMDRenderPresetPersistence::FBatch& Batch, UToonProfile*& OutProfile, FString& OutError)
	{
		OutProfile = nullptr;
		if (!Source || !Source->bOverrideToonProfile || !Source->ToonProfileOverride) return true;
		UToonProfile* SourceProfile = Source->ToonProfileOverride.Get();
		if (IsPersistentAsset(SourceProfile))
		{
			OutProfile = SourceProfile;
			return true;
		}
		if (UToonProfile** Shared = Batch.Profiles.Find(SourceProfile))
		{
			OutProfile = *Shared;
			return true;
		}
		const FString PackageName = Folder / Name;
		UObject* Existing = FindExistingAsset(PackageName, Name);
		UToonProfile* Target = Cast<UToonProfile>(Existing);
		if (Existing && !Target)
		{
			OutError = FString::Printf(TEXT("Toon Profile 资产类型冲突：%s"), *PackageName);
			return false;
		}
		if (!Target)
		{
			Target = DuplicateObject<UToonProfile>(SourceProfile, CreatePackage(*PackageName), FName(*Name));
			if (!Target)
			{
				OutError = FString::Printf(TEXT("创建 Toon Profile 失败：%s"), *PackageName);
				return false;
			}
			FAssetRegistryModule::AssetCreated(Target);
		}
		else
		{
			Target->Modify();
			Target->Settings = SourceProfile->Settings;
			Target->Guid = SourceProfile->Guid;
		}
		Target->ClearFlags(RF_Transient);
		Target->SetFlags(RF_Public | RF_Standalone);
		if (!CopyTransientCurve(Folder, Name, TEXT("_DiffuseCurve"), Target->Settings.DiffuseRamp.ExternalCurve, Batch, OutError)
			|| !CopyTransientCurve(Folder, Name, TEXT("_SpecularCurve"), Target->Settings.SpecularRamp.ExternalCurve, Batch, OutError)
			|| !CopyTransientCurve(Folder, Name, TEXT("_ShadowHatchingCurve"), Target->Settings.ShadowHatchingPatternDistributionRamp.ExternalCurve, Batch, OutError)
			|| !CopyTransientCurve(Folder, Name, TEXT("_SpecularIndirectCurve"), Target->Settings.SpecularIndirectRamp.ExternalCurve, Batch, OutError))
			return false;
		Target->PostEditChange();
		Batch.Profiles.Add(SourceProfile, Target);
		Batch.Add(Target);
		OutProfile = Target;
		return true;
	}

	void CopyParameters(UMaterialInterface* Source, UMaterialInstanceConstant* Target)
	{
		TArray<FMaterialParameterInfo> Infos;
		TArray<FGuid> Ids;
		Source->GetAllScalarParameterInfo(Infos, Ids);
		for (const FMaterialParameterInfo& Info : Infos)
		{
			float Value = 0.0f;
			if (Source->GetScalarParameterValue(FHashedMaterialParameterInfo(Info), Value)) Target->SetScalarParameterValueEditorOnly(Info, Value);
		}
		Infos.Reset(); Ids.Reset();
		Source->GetAllVectorParameterInfo(Infos, Ids);
		for (const FMaterialParameterInfo& Info : Infos)
		{
			FLinearColor Value;
			if (Source->GetVectorParameterValue(FHashedMaterialParameterInfo(Info), Value)) Target->SetVectorParameterValueEditorOnly(Info, Value);
		}
		Infos.Reset(); Ids.Reset();
		Source->GetAllTextureParameterInfo(Infos, Ids);
		for (const FMaterialParameterInfo& Info : Infos)
		{
			UTexture* Value = nullptr;
			if (Source->GetTextureParameterValue(FHashedMaterialParameterInfo(Info), Value) && Value) Target->SetTextureParameterValueEditorOnly(Info, Value);
		}
	}
	bool PrepareInstance(const FString& Folder, const FString& Name, UMaterialInterface* Source,
		UMaterialInstanceConstant*& OutInstance, FString& OutError)
	{
		OutInstance = nullptr;
		UMaterialInterface* Parent = GetImmediateParent(Source);
		if (!Parent)
		{
			OutError = FString::Printf(TEXT("源材质没有有效父材质：%s"), *GetNameSafe(Source));
			return false;
		}
		const FString PackageName = Folder / Name;
		UObject* Existing = FindExistingAsset(PackageName, Name);
		if (Existing && !Cast<UMaterialInstanceConstant>(Existing))
		{
			OutError = FString::Printf(TEXT("材质实例资产类型冲突：%s"), *PackageName);
			return false;
		}
		OutInstance = Cast<UMaterialInstanceConstant>(Existing);
		if (!OutInstance)
		{
			OutInstance = NewObject<UMaterialInstanceConstant>(CreatePackage(*PackageName), FName(*Name),
				RF_Public | RF_Standalone | RF_Transactional);
			if (!OutInstance)
			{
				OutError = FString::Printf(TEXT("创建材质实例失败：%s"), *PackageName);
				return false;
			}
			FAssetRegistryModule::AssetCreated(OutInstance);
		}
		OutInstance->Modify();
		OutInstance->SetParentEditorOnly(Parent);
		OutInstance->ClearParameterValuesEditorOnly();
		OutInstance->ToonProfileOverride = nullptr;
		OutInstance->bOverrideToonProfile = false;
		if (UMaterialInstance* SourceInstance = Cast<UMaterialInstance>(Source)) OutInstance->CopyInterpParameters(SourceInstance);
		CopyParameters(Source, OutInstance);
		return true;
	}
}

namespace MMDRenderPresetPersistence
{
	bool ValidateMaterialSource(UMaterialInterface* Source, FString& OutError)
	{
		OutError.Reset();
		if (!Cast<UMaterialInstanceDynamic>(Source))
		{
			OutError = FString::Printf(TEXT("当前材质槽不是预览生成的动态材质：%s"), *GetNameSafe(Source));
			return false;
		}
		if (!GetImmediateParent(Source))
		{
			OutError = FString::Printf(TEXT("预览材质没有有效父材质：%s"), *GetNameSafe(Source));
			return false;
		}
		return true;
	}

	bool CreateOrUpdateMaterialInstance(const FString& AssetFolder, const FString& AssetName, UMaterialInterface* Source,
		const FString& ProfileFolder, const FString& ProfileName, FBatch& Batch, UMaterialInstanceConstant*& OutInstance, FString& OutError)
	{
		OutError.Reset();
		if (!ValidateMaterialSource(Source, OutError) || !PrepareInstance(AssetFolder, AssetName, Source, OutInstance, OutError)) return false;
		UToonProfile* Profile = nullptr;
		if (!PersistProfile(Cast<UMaterialInstanceDynamic>(Source), ProfileFolder, ProfileName, Batch, Profile, OutError)) return false;
		OutInstance->ToonProfileOverride = Profile;
		OutInstance->bOverrideToonProfile = Profile != nullptr;
		OutInstance->PostEditChange();
		Batch.Add(OutInstance);
		return true;
	}

	bool CreateOrUpdateOverlayInstance(const FString& AssetFolder, const FString& AssetName, UMaterialInterface* Source,
		FBatch& Batch, UMaterialInstanceConstant*& OutInstance, FString& OutError)
	{
		OutError.Reset();
		if (!ValidateMaterialSource(Source, OutError) || !PrepareInstance(AssetFolder, AssetName, Source, OutInstance, OutError)) return false;
		OutInstance->PostEditChange();
		Batch.Add(OutInstance);
		return true;
	}

	bool SaveAsset(UObject* Asset, FString& OutError)
	{
		OutError.Reset();
		return SavePackageOf(Asset, OutError);
	}
}
