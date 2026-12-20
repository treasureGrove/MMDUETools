#pragma once

#include "CoreMinimal.h"

class APostProcessVolume;
class FJsonObject;
class SWidget;
struct FPostProcessSettings;

namespace MMDStudioLooks
{
struct FGrade
{
	const TCHAR* Id;
	const TCHAR* Label;
	const TCHAR* Description;
	FColor Palette[3];
	float Saturation, Contrast, Gamma;
	FVector4 Gain, Shadows, Highlights;
	float Bloom, Threshold, Vignette;
};
struct FQuality
{
	const TCHAR* Id;
	const TCHAR* Label;
	const TCHAR* Description;
};
TConstArrayView<FGrade> Grades();
TConstArrayView<FQuality> Qualities();
void SetGrade(FPostProcessSettings& Settings, const FGrade& Grade);
void SetQuality(FPostProcessSettings& Settings, const FString& Quality);
bool Execute(UWorld* World, const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error);
TSharedRef<SWidget> MakePanel();
}
