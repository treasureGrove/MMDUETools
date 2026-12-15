#include "Studio/MMDStudioPhysics.h"
#include "Studio/MMDStudioPhysicsInternal.h"
#include "Physics/MMDPhysicsSimulator.h"
#include "EditorViewportClient.h"
#include "Editor.h"
#include "Engine/SkeletalMesh.h"
#include "HitProxies.h"
#include "PrimitiveDrawingUtils.h"
#include "SceneManagement.h"

struct HMMDStudioPhysicsHandle : public HHitProxy
{
	DECLARE_HIT_PROXY();
	int32 Index;
	bool bJoint;
	HMMDStudioPhysicsHandle(int32 I, bool bInJoint) : HHitProxy(HPP_Foreground), Index(I), bJoint(bInJoint) {}
};
IMPLEMENT_HIT_PROXY(HMMDStudioPhysicsHandle,HHitProxy);

namespace MMDStudioPhysics
{
bool Pick(HHitProxy* HitProxy, const FViewportClick& Click)
{
	auto* Handle = HitProxyCast<HMMDStudioPhysicsHandle>(HitProxy);
	FTarget T;
	if (!Handle || Click.GetKey()!=EKeys::LeftMouseButton || !T.Resolve() || !T.Profile) return false;
	if (Handle->bJoint) T.Profile->SelectedJoint = Handle->Index;
	else T.Profile->SelectedBody = Handle->Index;
	GEditor->RedrawLevelEditingViewports(false);
	return true;
}

void Draw(FPrimitiveDrawInterface* PDI)
{
	FTarget T;
	if (!PDI || !T.Resolve() || !T.Profile || !(T.Profile->bShowBodies || T.Profile->bShowJoints)) return;
	const FTransform World = T.Mesh->GetComponentTransform();
	const auto& Skeleton = T.Mesh->GetSkeletalMeshAsset()->GetRefSkeleton();
	TArray<FTransform> Ref;
	Skeleton.GetBoneAbsoluteTransforms(Ref);
	const auto& Pose = DisplayMesh(T.Mesh)->GetComponentSpaceTransforms();
	const bool bDrawJoints = T.Profile->bShowJoints && !T.Data->Joints.IsEmpty();
	TArray<FTransform> Bodies, ModelShapes;
	if (bDrawJoints)
	{
		Bodies.Reserve(T.Data->Rigids.Num());
		ModelShapes.Reserve(T.Data->Rigids.Num());
	}
	for (int32 I=0; I<T.Data->Rigids.Num(); ++I)
	{
		const auto& B = T.Body(I);
		const int32 Bone = B.RelatedBoneIndex+1;
		FTransform Shape = FMMDPhysicsSimulator::ModelTransform(B.ShapePosition,B.ShapeRotation);
		if (bDrawJoints) ModelShapes.Add(Shape);
		if (Bone > 0 && Ref.IsValidIndex(Bone) && Pose.IsValidIndex(Bone)) Shape = Shape.GetRelativeTransform(Ref[Bone]) * Pose[Bone];
		Shape *= World;
		if (bDrawJoints) Bodies.Add(Shape);
		if (!T.Profile->bShowBodies) continue;
		const bool bFocus = I == T.Profile->SelectedBody;
		const auto Color = bFocus ? FLinearColor::Yellow : B.PhysicsMode==0 ? FLinearColor::Green : FLinearColor::White;
		const float Width = bFocus ? 2.5f : 0.5f;
		if (PDI->IsHitTesting()) PDI->SetHitProxy(new HMMDStudioPhysicsHandle(I,false));
		if (B.ShapeType==1)
		{
			const FVector Extent = FVector(B.ShapeSize.X,B.ShapeSize.Z,B.ShapeSize.Y)*8.;
			DrawWireBox(PDI,Shape.ToMatrixNoScale(),FBox(-Extent,Extent),Color,SDPG_Foreground,Width);
		}
		else if (B.ShapeType==2)
			DrawWireCapsule(PDI,Shape.GetLocation(),Shape.GetUnitAxis(EAxis::X),Shape.GetUnitAxis(EAxis::Y),Shape.GetUnitAxis(EAxis::Z),Color,B.ShapeSize.X*8.,B.ShapeSize.X*8.+B.ShapeSize.Y*4.,12,SDPG_Foreground,Width);
		else DrawWireSphere(PDI,Shape.GetLocation(),Color,B.ShapeSize.X*8.,12,SDPG_Foreground,Width);
		if (PDI->IsHitTesting()) PDI->SetHitProxy(nullptr);
	}
	if (!bDrawJoints) return;
	for (int32 I=0; I<T.Data->Joints.Num(); ++I)
	{
		const auto& J = T.Joint(I);
		if (!Bodies.IsValidIndex(J.RigidBodyIndexA) || !Bodies.IsValidIndex(J.RigidBodyIndexB)) continue;
		const auto Joint = FMMDPhysicsSimulator::ModelTransform(J.Position,J.Rotation).GetRelativeTransform(ModelShapes[J.RigidBodyIndexA]) * Bodies[J.RigidBodyIndexA];
		const bool bFocus = I == T.Profile->SelectedJoint;
		const auto Color = bFocus ? FLinearColor::Yellow : FLinearColor(0.1f,0.7f,1.f);
		if (PDI->IsHitTesting()) PDI->SetHitProxy(new HMMDStudioPhysicsHandle(I,true));
		for (int32 Body : {J.RigidBodyIndexA,J.RigidBodyIndexB})
			PDI->DrawLine(Bodies[Body].GetLocation(),Joint.GetLocation(),Color,SDPG_Foreground,bFocus ? 3.f : 1.f);
		PDI->DrawPoint(Joint.GetLocation(),Color,bFocus ? 9.f : 5.f,SDPG_Foreground);
		if (bFocus)
		{
			const FVector Basis[] = {Joint.GetUnitAxis(EAxis::X),Joint.GetUnitAxis(EAxis::Z),-Joint.GetUnitAxis(EAxis::Y)};
			const FLinearColor Colors[] = {FLinearColor::Red,FLinearColor::Green,FLinearColor::Blue};
			for (int32 Axis=0; Axis<3; ++Axis)
				DrawArc(PDI,Joint.GetLocation(),Basis[(Axis+1)%3],Basis[(Axis+2)%3],FMath::RadiansToDegrees(J.LimitRotationMin[Axis]),FMath::RadiansToDegrees(J.LimitRotationMax[Axis]),4.,16,Colors[Axis],SDPG_Foreground);
		}
		if (PDI->IsHitTesting()) PDI->SetHitProxy(nullptr);
	}
}
}
