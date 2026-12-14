#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "MMDStudioMaterialPack.generated.h"

class UMaterialInterface;

/** 工作台材质库索引。目录按需扫描，独立选材只保存软引用。 */
UCLASS(meta=(DisplayName="MMD Studio 材质包"))
class UMMDStudioMaterialPack : public UDataAsset
{
	GENERATED_BODY()
public:
	UPROPERTY(EditAnywhere, Category="Materials", meta=(DisplayName="材质目录"))
	TArray<FString> Folders;

	UPROPERTY(EditAnywhere, Category="Materials", meta=(DisplayName="单独收藏"))
	TArray<TSoftObjectPtr<UMaterialInterface>> Materials;

	virtual bool IsEditorOnly() const override { return true; }
};
