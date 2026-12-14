#pragma once

#include "CoreMinimal.h"

class USkeletalMeshComponent;
class UAnimSequence;
class UMMDPhysicsProfile;

namespace MMDStudioPhysics
{
	UAnimSequence* Bake(USkeletalMeshComponent* Component, UAnimSequence* Source, const UMMDPhysicsProfile* Profile,
		int32 Rate, int32 Warmup, FString& Error);
}
