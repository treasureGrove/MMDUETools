#pragma once

#include "CoreMinimal.h"
#include "Engine/AssetUserData.h"
#include "MMDStudioStyleState.generated.h"

class UMaterialInterface;
class USkeletalMesh;

/** 工作台整角换装随关卡保存。单槽后续手动替换的材质不参与还原。 */
UCLASS()
class UE5MMDTOOLS_API UMMDStudioStyleState : public UAssetUserData
{
	GENERATED_BODY()
public:
	UPROPERTY()
	TObjectPtr<USkeletalMesh> SourceMesh;

	UPROPERTY()
	FName Preset;

	UPROPERTY()
	TArray<TObjectPtr<UMaterialInterface>> SourceOverrides;

	UPROPERTY()
	TArray<TObjectPtr<UMaterialInterface>> Applied;

	UPROPERTY()
	FName Outline;

	// 仅记录组件原本绑定的 PMX 描边。关闭时 AppliedOverlays 为空指针，SourceOverlays 仍可恢复。
	UPROPERTY()
	TArray<TObjectPtr<UMaterialInterface>> SourceOverlays;

	UPROPERTY()
	TArray<TObjectPtr<UMaterialInterface>> AppliedOverlays;
};
