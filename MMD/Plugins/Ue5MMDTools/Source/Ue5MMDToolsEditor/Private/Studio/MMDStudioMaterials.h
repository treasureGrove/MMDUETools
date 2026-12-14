#pragma once

#include "CoreMinimal.h"

class FJsonObject;
class UMaterialInterface;
class SWidget;
class USkeletalMeshComponent;
class USkinnedMeshComponent;

namespace MMDStudioMaterials
{
	TSharedRef<SWidget> MakePanel();
	FName BaseTextureParameter(UMaterialInterface* Material);
	// 调用方先把源材质复制到临时组件。预览只覆盖本次应用涉及的槽。
	bool PreparePreview(USkeletalMeshComponent* Source, USkinnedMeshComponent* Preview, const FJsonObject& Args, FString& Error);
	bool Execute(const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error);
}
