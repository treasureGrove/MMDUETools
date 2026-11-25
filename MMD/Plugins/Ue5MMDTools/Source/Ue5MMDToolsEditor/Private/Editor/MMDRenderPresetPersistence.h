#pragma once

#include "CoreMinimal.h"
#include "UObject/StrongObjectPtr.h"

class UMaterialInterface;
class UMaterialInstanceConstant;
class UToonProfile;

// 把面板预览用的临时 MID 转成可保存的材质实例资产。
namespace MMDRenderPresetPersistence
{
	// 一次同步内累积待保存资产，最后统一保存；同一份源 Toon Profile 只落盘一份。
	struct FBatch
	{
		TArray<TStrongObjectPtr<UObject>> Assets;
		TMap<const UToonProfile*, UToonProfile*> Profiles;
		void Add(UObject* Asset) { if (Asset) Assets.AddUnique(TStrongObjectPtr<UObject>(Asset)); }
	};

	bool ValidateMaterialSource(UMaterialInterface* Source, FString& OutError);

	bool CreateOrUpdateMaterialInstance(const FString& AssetFolder, const FString& AssetName, UMaterialInterface* Source,
		const FString& ProfileFolder, const FString& ProfileName, FBatch& Batch, UMaterialInstanceConstant*& OutInstance, FString& OutError);

	bool CreateOrUpdateOverlayInstance(const FString& AssetFolder, const FString& AssetName, UMaterialInterface* Source,
		FBatch& Batch, UMaterialInstanceConstant*& OutInstance, FString& OutError);

	// 单个资产包的保存；调用方按帧逐个调用，避免一次性卡住编辑器。
	bool SaveAsset(UObject* Asset, FString& OutError);
}
