#pragma once

#include "CoreMinimal.h"

class FJsonObject;
class SWidget;

namespace MMDStudioMaterials
{
	TSharedRef<SWidget> MakePanel();
	bool Execute(const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error);
}
