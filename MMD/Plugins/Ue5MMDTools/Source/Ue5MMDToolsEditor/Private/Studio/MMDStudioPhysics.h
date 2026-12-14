#pragma once

#include "CoreMinimal.h"

class FJsonObject;
class SWidget;
class FPrimitiveDrawInterface;
struct FViewportClick;
class HHitProxy;

namespace MMDStudioPhysics
{
	TSharedRef<SWidget> MakePanel();
	bool Execute(const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error);
	void Draw(FPrimitiveDrawInterface* PDI);
	bool Pick(HHitProxy* HitProxy, const FViewportClick& Click);
}
