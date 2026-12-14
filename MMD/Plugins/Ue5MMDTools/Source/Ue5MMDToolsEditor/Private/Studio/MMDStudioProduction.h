#pragma once

#include "CoreMinimal.h"

class ACameraActor;
class FJsonObject;
class SWidget;

namespace MMDStudioProduction
{
	TSharedRef<SWidget> MakePanel(TAttribute<ACameraActor*> StudioCamera);
	bool Execute(const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error);
}
