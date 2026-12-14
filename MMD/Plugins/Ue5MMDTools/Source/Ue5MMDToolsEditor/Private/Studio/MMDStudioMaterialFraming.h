#pragma once

#include "CoreMinimal.h"

class USkeletalMeshComponent;

namespace MMDStudioMaterials
{
	struct FMaterialFrame
	{
		FVector Location;
		FRotator Rotation;
		float FOV;
	};

	FMaterialFrame FramePart(USkeletalMeshComponent* Source, int32 Slot);
	int32 SuggestedPart(USkeletalMeshComponent* Source, FName MaterialName);
}
