#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"
#include "Stage/MMDMaterialRole.h"

class UMaterialInterface;
class USkeletalMeshComponent;

namespace MMDStudioMaterials
{
enum class EMaterialGroup : uint8 { All, General, Toon, Face, Hair, Cloth, Metal, Eye, Alpha };

namespace Toon
{
inline constexpr TCHAR Root[] = TEXT("/Ue5MMDTools/Resources/StudioToon/");
inline constexpr EBlendMode Blends[] = { BLEND_Opaque, BLEND_Masked, BLEND_TranslucentGreyTransmittance };

struct FRecipe
{
	const TCHAR* Id;
	const TCHAR* Label;
	EMaterialGroup Group;
	FColor Swatch;
	FLinearColor Shadow;
	float Step, Feather, Middle;
	float Roughness, Specular, Metallic, Anisotropy;
	float HighlightStep, HighlightGain;
	float Saturation, EdgeWidth, EdgeStrength;
	FLinearColor EdgeColor;
	float DiffuseGI, Reflection;
};

TConstArrayView<FRecipe> Recipes();
struct FStyle
{
	const TCHAR* Id;
	const TCHAR* Label;
	const TCHAR* Description;
	const TCHAR* Roles[6];
};
TConstArrayView<FStyle> Styles();
EMMDMaterialRole ResolveRole(USkeletalMeshComponent* Component, int32 Slot);
const FRecipe* ForRole(const FStyle& Style, int32 Role);
FString MasterName(EBlendMode Blend);
FString InstancePath(const FRecipe& Recipe, EBlendMode Blend);
const FRecipe* Find(const FString& ObjectPath);
UMaterialInterface* MatchBlend(UMaterialInterface* Parent, UMaterialInterface* Source);
}
}
