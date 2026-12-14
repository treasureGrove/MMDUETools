#pragma once

#include "AssetRegistry/ARFilter.h"

class USkeletalMeshComponent;
class FJsonObject;

namespace MMDStudioMaterials::Private
{
	inline constexpr const TCHAR* LibrarySection = TEXT("Ue5MMDTools.Studio.Materials");
	USkeletalMeshComponent* ResolveCharacter(const FString& Path, FString& Error);
	TArray<FString> LibraryFolders();
	FARFilter LibraryFilter(const TArray<FString>& Folders);
	FString ActivePack();
	FARFilter ActiveFilter(bool bParentsOnly = false);
	bool PackAction(const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error);
	bool SaveNewAsset(UObject* Asset, FString& Error);
}
