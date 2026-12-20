#include "Studio/MMDStudioMaterialFraming.h"
#include "Studio/MMDStudioToonLibrary.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Materials/MaterialInterface.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/MMDEndfieldHeadFrame.h"
#include "Stage/MMDStageLibrary.h"

namespace MMDStudioMaterials
{
static FBox PartBounds(USkeletalMeshComponent* Source, USkeletalMesh* Mesh, int32 Slot);

static bool IsFaceSlot(const USkeletalMesh* Mesh, int32 Slot)
{
	if (!Mesh->GetMaterials().IsValidIndex(Slot)) return false;
	const FString Name = Mesh->GetMaterials()[Slot].MaterialSlotName.ToString();
	return Name.Contains(TEXT("face")) || Name.Contains(TEXT("顔")) || Name.Contains(TEXT("脸")) || Name.Contains(TEXT("臉"));
}

int32 FindFaceSlot(USkeletalMeshComponent* Source)
{
	auto* Mesh = Source ? Source->GetSkeletalMeshAsset() : nullptr;
	if (!Mesh || Mesh->IsCompiling()) return INDEX_NONE;
	int32 Best = INDEX_NONE;
	double Largest = -1;
	for (int32 Slot = 0; Slot < Mesh->GetMaterials().Num(); ++Slot)
	{
		if (!IsFaceSlot(Mesh, Slot) || !Source->GetMaterial(Slot) || Toon::ResolveRole(Source, Slot) != EMMDMaterialRole::Skin) continue;
		// PMX 常将眼周小片也命名为 face01，优先取覆盖完整脸部的材质段。
		const auto Part = PartBounds(Source, Mesh, Slot);
		const double Area = Part.IsValid ? Part.GetSize().X * Part.GetSize().Z : 0.;
		if (Area > Largest) { Largest = Area; Best = Slot; }
	}
	return Best;
}

static FBox PartBounds(USkeletalMeshComponent* Source, USkeletalMesh* Mesh, int32 Slot)
{
	FBox Box(ForceInit);
	FSkeletalMeshRenderData* Data = Mesh->GetResourceForRendering();
	if (!Data || Data->LODRenderData.IsEmpty() || (Slot != INDEX_NONE && !Mesh->GetMaterials().IsValidIndex(Slot))) return Box;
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
		if (!Section.NumTriangles || (Slot != INDEX_NONE && (Override != INDEX_NONE ? Override : Section.MaterialIndex) != Slot)) continue;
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

FBox PosedBounds(USkeletalMeshComponent* Source)
{
	auto* Mesh = Source ? Source->GetSkeletalMeshAsset() : nullptr;
	if (!Mesh || Mesh->IsCompiling()) return FBox(ForceInit);
	const FBox Local = PartBounds(Source, Mesh, INDEX_NONE);
	return (Local.IsValid ? Local : Mesh->GetBounds().GetBox()).TransformBy(Source->GetComponentTransform());
}

FMaterialFrame FramePart(USkeletalMeshComponent* Source, int32 Slot)
{
	USkeletalMesh* Mesh = Source ? Source->GetSkeletalMeshAsset() : nullptr;
	if (!Mesh || Mesh->IsCompiling()) return { FVector(0, 300, 80), FRotator(0, -90, 0), 35.f };
	const FBox Body = Mesh->GetBounds().GetBox();
	const double Height = FMath::Max(Body.GetSize().Z, 1.0);
	const auto Role = Toon::ResolveRole(Source, Slot);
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
	const bool bFace = bDetail && Role == EMMDMaterialRole::Skin && IsFaceSlot(Mesh, Slot);
	const double HalfWidth = FMath::Max3(Extent.X, Extent.Z, Height * Scale.Z * (bFace ? .077 : .035)) * (bDetail ? .96 : 1.16);
	const double Distance = FMath::Max(35.0, HalfWidth * 4.0);
	FQuat LocalView = FRotator(0, bDetail ? -75 : -90, 0).Quaternion();
	FVector Target = Part.GetCenter();
	if (bFace)
	{
		FMMDReferenceHeadFrame Reference;
		FString Reason;
		const auto& Pose = Source->GetComponentSpaceTransforms();
		if (MMDEndfieldHeadFrame::BuildReferenceFrame(Mesh, NAME_None, Reference, Reason) && Reference.bValid
			&& Pose.IsValidIndex(Reference.HeadIndex) && !Pose[Reference.HeadIndex].ContainsNaN())
		{
			// 随头部朝向拍摄，避免动作中低头或转身后只拍到刘海。
			const FTransform& Head = Pose[Reference.HeadIndex];
			const FQuat Delta = Head.GetRotation() * Reference.ReferenceHeadRotation.Inverse();
			LocalView = Delta * FRotationMatrix::MakeFromXZ(-Reference.ForwardRef, Reference.UpRef).ToQuat();
			if (Reference.bFromFaceData) Target = Head.TransformPosition(Reference.CenterHeadLocal);
		}
	}
	const FRotator Rotation = (Transform.GetRotation() * LocalView).Rotator();
	const FVector Location = Transform.TransformPosition(Target) - Rotation.Vector() * (Extent.Y + Distance);
	const float FOV = FMath::Max(1.f, float(FMath::RadiansToDegrees(2.0 * FMath::Atan(HalfWidth / Distance))));
	return { Location, Rotation, FOV };
}
}
