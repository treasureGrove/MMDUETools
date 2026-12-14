#include "Studio/MMDStudioMaterialFraming.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Materials/MaterialInterface.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Stage/MMDStageLibrary.h"

namespace MMDStudioMaterials
{
int32 SuggestedPart(USkeletalMeshComponent* Source, FName MaterialName)
{
	const USkeletalMesh* Mesh = Source ? Source->GetSkeletalMeshAsset() : nullptr;
	if (!Mesh || Mesh->IsCompiling()) return INDEX_NONE;
	const bool bEye = MaterialName == TEXT("M_MMD_Eye");
	const bool bToon = MaterialName == TEXT("M_MMD_ReferenceToon") || MaterialName == TEXT("M_MMD_UniversalAnimeToon") || MaterialName == TEXT("M_MMD_Hair");
	const bool bAlpha = MaterialName == TEXT("M_MMDStandard_Translucent") || MaterialName == TEXT("M_MMD_Base_Masked");
	int32 Best = INDEX_NONE;
	int32 BestScore = -1;
	for (int32 Slot = 0; Slot < Mesh->GetMaterials().Num(); ++Slot)
	{
		const UMaterialInterface* Material = Source->GetMaterial(Slot);
		if (!Material) continue;
		const EMMDMaterialRole Role = UMMDStageLibrary::GetResolvedCharacterMaterialRole(Source, Slot);
		const FString Name = Mesh->GetMaterials()[Slot].MaterialSlotName.ToString();
		const bool bSolid = Material->GetBlendMode() == BLEND_Opaque;
		int32 Score = bSolid ? 1 : 0;
		if (bEye && Role == EMMDMaterialRole::Eye)
		{
			// 优先虹膜，避免把眼白当作眼睛着色示例。
			Score = Name.Contains(TEXT("eyeball")) || Name.Contains(TEXT("白目")) ? 4 : 5;
		}
		else if (bToon && Role == EMMDMaterialRole::Hair)
		{
			// 着色分界在带色发束上更容易观察，避免浅色皮肤高光掩盖差别。
			Score = bSolid ? 5 : 6;
		}
		else if (bAlpha)
		{
			Score = (Role == EMMDMaterialRole::Hair ? 3 : 0) + (bSolid ? 0 : 2);
		}
		else if (Role == EMMDMaterialRole::Skin)
		{
			Score += Name.Contains(TEXT("face")) || Name.Contains(TEXT("顔")) || Name.Contains(TEXT("脸")) ? 3 : 1;
		}
		if (Score > BestScore) { Best = Slot; BestScore = Score; }
	}
	return Best;
}

static FBox PartBounds(USkeletalMeshComponent* Source, USkeletalMesh* Mesh, int32 Slot)
{
	FBox Box(ForceInit);
	FSkeletalMeshRenderData* Data = Mesh->GetResourceForRendering();
	if (!Data || Data->LODRenderData.IsEmpty() || !Mesh->GetMaterials().IsValidIndex(Slot)) return Box;
	const auto& LOD = Data->LODRenderData[0];
	const auto* Info = Mesh->GetLODInfo(0);
	const auto& Positions = LOD.StaticVertexBuffers.PositionVertexBuffer;
	if (!Positions.GetVertexData() || !Info) return Box;
	FSkinWeightVertexBuffer* Weights = Source->GetSkinWeightBuffer(0);
	const bool bSkin = Weights && Weights->GetNeedsCPUAccess() && Weights->GetNumVertices() == Positions.GetNumVertices()
		&& !Source->LeaderPoseComponent.IsValid() && !Mesh->GetRefBasesInvMatrix().IsEmpty()
		&& Source->GetComponentSpaceTransforms().Num() >= Mesh->GetRefBasesInvMatrix().Num();
	for (int32 Index = 0; Index < LOD.RenderSections.Num(); ++Index)
	{
		const auto& Section = LOD.RenderSections[Index];
		const int32 Override = Info->LODMaterialMap.IsValidIndex(Index) ? Info->LODMaterialMap[Index] : INDEX_NONE;
		if ((Override != INDEX_NONE ? Override : Section.MaterialIndex) != Slot || !Section.NumTriangles) continue;
		// 每段限量采样。无可用蒙皮权重时使用参考姿势，不请求 GPU 回读。
		const uint32 Step = FMath::Max(1u, FMath::DivideAndRoundUp(Section.NumVertices, 1024u));
		for (uint32 Vertex = 0; Vertex < Section.NumVertices; Vertex += Step)
		{
			const uint32 Id = Section.BaseVertexIndex + Vertex;
			if (Id >= Positions.GetNumVertices()) break;
			const FVector3f Point = bSkin ? USkinnedMeshComponent::GetSkinnedVertexPosition(Source, Id, LOD, *Weights)
				: Positions.VertexPosition(Id);
			if (!Point.ContainsNaN()) Box += FVector(Point);
		}
	}
	return Box;
}

FMaterialFrame FramePart(USkeletalMeshComponent* Source, int32 Slot)
{
	USkeletalMesh* Mesh = Source ? Source->GetSkeletalMeshAsset() : nullptr;
	if (!Mesh || Mesh->IsCompiling()) return { FVector(0, 300, 80), FRotator(0, -90, 0), 35.f };
	const FBox Body = Mesh->GetBounds().GetBox();
	const double Height = FMath::Max(Body.GetSize().Z, 1.0);
	const auto Role = UMMDStageLibrary::GetResolvedCharacterMaterialRole(Source, Slot);
	FBox Part = PartBounds(Source, Mesh, Slot);
	if (!Part.IsValid) Part = Body;
	else if (Role == EMMDMaterialRole::Hair)
	{
		// 长发近景保留发根和刘海，避免为收进发尾而缩到全身。
		Part.Min.Z = FMath::Max(Part.Min.Z, Part.Max.Z - Height * 0.21);
	}
	const FTransform& Transform = Source->GetComponentTransform();
	const FVector Scale = Transform.GetScale3D().GetAbs();
	const FVector Extent = Part.GetExtent() * Scale;
	const bool bDetail = Part.GetSize().Z < Height * .26 && (Role == EMMDMaterialRole::Skin || Role == EMMDMaterialRole::Hair);
	const double HalfWidth = FMath::Max3(Extent.X, Extent.Z, Height * Scale.Z * 0.035) * (bDetail ? .96 : 1.16);
	const double Distance = FMath::Max(35.0, HalfWidth * 4.0);
	const FRotator Rotation = (Transform.GetRotation() * FRotator(0, bDetail ? -75 : -90, 0).Quaternion()).Rotator();
	const FVector Location = Transform.TransformPosition(Part.GetCenter()) - Rotation.Vector() * (Extent.Y + Distance);
	const float FOV = FMath::Max(1.f, float(FMath::RadiansToDegrees(2.0 * FMath::Atan(HalfWidth / Distance))));
	return { Location, Rotation, FOV };
}
}
