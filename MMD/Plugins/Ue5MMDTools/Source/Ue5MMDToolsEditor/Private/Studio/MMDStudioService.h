#pragma once

#include "CoreMinimal.h"

class FJsonObject;
class SDockTab;
class SWidget;

namespace MMDStudio
{
	enum class EPage : int32 { Hidden = INDEX_NONE, Scene, Materials, Physics, Output };
	EPage VisiblePage();
	TSharedRef<SWidget> MakePanel(const TSharedPtr<SDockTab>& Owner = nullptr);
	bool Execute(const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error);
	bool IsListening();
	bool Listen(bool bEnable);
	void Shutdown();
}
