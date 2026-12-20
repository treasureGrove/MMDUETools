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
	FBox PosedBounds(USkeletalMeshComponent* Source);
	int32 FindFaceSlot(USkeletalMeshComponent* Source);
}
