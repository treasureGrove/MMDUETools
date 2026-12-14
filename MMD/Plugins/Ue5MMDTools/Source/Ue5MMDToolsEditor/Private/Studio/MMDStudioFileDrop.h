#pragma once

#include "CoreMinimal.h"

class SWidget;
class ULevelSequence;
struct VMDCameraKeyframe;

namespace MMDStudioFileDrop
{
	TSharedRef<SWidget> MakePanel();
	ULevelSequence* ImportCamera(const FString& SelectedFile, TArray<VMDCameraKeyframe> CameraKeys, FString& Error);
	bool AttachCamera(ULevelSequence* Camera, ULevelSequence* Target, const FTransform& RootTransform, FString& Error);
}
