#include "Studio/MMDStudioPhysics.h"
#include "Studio/MMDStudioPhysicsInternal.h"
#include "Studio/MMDStudioBake.h"
#include "Animation/AnimSequence.h"
#include "Animation/MMDPhysicsPlaybackAnimInstance.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/Selection.h"
#include "Engine/SkeletalMesh.h"
#include "EngineUtils.h"
#include "LevelUtils.h"
#include "Misc/PackageName.h"
#include "ScopedTransaction.h"

namespace MMDStudioPhysics
{
bool FTarget::Resolve(const FJsonObject* Args)
{
	if (!GEditor || GEditor->PlayWorld) return false;
	UWorld* World = GEditor->GetEditorWorldContext().World();
	if (!World) return false;
	AActor* Actor = nullptr;
	if (Args && Args->HasField(TEXT("actor")))
	{
		FString Path;
		if (!Args->TryGetStringField(TEXT("actor"), Path) || Path.IsEmpty()) return false;
		for (TActorIterator<AActor> It(World); It; ++It)
			if (It->GetPathName() == Path) { Actor = *It; break; }
	}
	else if (const USelection* Selection = GEditor->GetSelectedActors(); Selection && Selection->Num() == 1)
		Actor = Cast<AActor>(Selection->GetSelectedObject(0));
	if (!IsValid(Actor) || Actor->GetWorld() != World) return false;
	TInlineComponentArray<USkeletalMeshComponent*> Components(Actor);
	for (USkeletalMeshComponent* Candidate : Components)
	{
		if (!Candidate->GetSkeletalMeshAsset()) continue;
		const auto* Meta = Candidate->GetSkeletalMeshAsset()->GetAssetUserData<UMMDSkeletalMeshUserData>();
		if (!Meta || !Meta->ModelDataAsset || Meta->ModelDataAsset->Rigids.IsEmpty()) continue;
		if (Mesh) return false;
		Mesh = Candidate;
		Data = Meta->ModelDataAsset;
		Profile = Mesh->GetAssetUserData<UMMDPhysicsProfile>();
		if (Profile && Profile->Mesh != Mesh->GetSkeletalMeshAsset()) Profile = nullptr;
	}
	return Mesh != nullptr;
}

static bool Number(const FJsonObject& Args, const TCHAR* Key, auto& Value, double Min, double Max)
{
	if (!Args.HasField(Key)) return true;
	double N;
	if (!Args.HasTypedField<EJson::Number>(Key) || !Args.TryGetNumberField(Key, N) || !FMath::IsFinite(N) || N < Min || N > Max) return false;
	if constexpr (std::is_integral_v<std::remove_reference_t<decltype(Value)>>)
		if (N != FMath::TruncToDouble(N)) return false;
	Value = static_cast<std::remove_reference_t<decltype(Value)>>(N);
	return true;
}

static bool VectorField(const FJsonObject& Args, const TCHAR* Key, FVector& V, double Min, double Max)
{
	if (!Args.HasField(Key)) return true;
	const TArray<TSharedPtr<FJsonValue>>* Values;
	if (!Args.TryGetArrayField(Key, Values) || Values->Num() != 3) return false;
	for (int32 I=0; I<3; ++I)
		if ((*Values)[I]->Type != EJson::Number || !(*Values)[I]->TryGetNumber(V[I]) || !FMath::IsFinite(V[I]) || V[I] < Min || V[I] > Max) return false;
	return true;
}

static bool EditBody(const FJsonObject& A, FMMDPhysicsRigidBodyData& B)
{
	return Number(A,TEXT("mass"),B.Mass,0,10000) && Number(A,TEXT("group"),B.CollisionGroup,0,15)
		&& Number(A,TEXT("mask"),B.CollisionMask,0,65535) && Number(A,TEXT("type"),B.PhysicsMode,0,2)
		&& Number(A,TEXT("friction"),B.Friction,0,10) && Number(A,TEXT("restitution"),B.Restitution,0,1)
		&& Number(A,TEXT("linear_damping"),B.LinearDamping,0,1) && Number(A,TEXT("angular_damping"),B.AngularDamping,0,1)
		&& VectorField(A,TEXT("position"),B.ShapePosition,-10000,10000) && VectorField(A,TEXT("rotation"),B.ShapeRotation,-100,100)
		&& VectorField(A,TEXT("size"),B.ShapeSize,0,1000)
		&& (!A.HasField(TEXT("size")) || (B.ShapeSize.X > 0 && (B.ShapeType != 1 || B.ShapeSize.GetMin() > 0)));
}

static bool EditJoint(const FJsonObject& A, FMMDPhysicsJointData& J)
{
	return VectorField(A,TEXT("position"),J.Position,-10000,10000) && VectorField(A,TEXT("rotation"),J.Rotation,-100,100)
		&& VectorField(A,TEXT("spring_position"),J.SpringPosition,0,100000) && VectorField(A,TEXT("spring_rotation"),J.SpringRotation,0,100000)
		&& VectorField(A,TEXT("limit_min"),J.LimitRotationMin,-100,100) && VectorField(A,TEXT("limit_max"),J.LimitRotationMax,-100,100)
		&& VectorField(A,TEXT("position_min"),J.LimitPositionMin,-1000,1000) && VectorField(A,TEXT("position_max"),J.LimitPositionMax,-1000,1000);
}

static void Summary(const FTarget& T, FJsonObject& Out)
{
	const auto* P = T.Profile;
	Out.SetStringField(TEXT("actor"),T.Mesh->GetOwner()->GetPathName());
	Out.SetStringField(TEXT("mode"),!P ? TEXT("original") : P->Mode==EMMDPhysicsMode::Always ? TEXT("always") : P->Mode==EMMDPhysicsMode::Playback ? TEXT("playback") : TEXT("off"));
	Out.SetNumberField(TEXT("gravity"),P ? P->Gravity : 9.8);
	Out.SetNumberField(TEXT("bodies"),T.Data->Rigids.Num());
	Out.SetNumberField(TEXT("joints"),T.Data->Joints.Num());
	Out.SetBoolField(TEXT("floor"),P && P->bFloor);
	Out.SetBoolField(TEXT("show_bodies"),P && P->bShowBodies);
	Out.SetBoolField(TEXT("show_joints"),P && P->bShowJoints);
	Out.SetNumberField(TEXT("body_overrides"),P ? P->RigidOverrides.Num() : 0);
	Out.SetNumberField(TEXT("joint_overrides"),P ? P->JointOverrides.Num() : 0);
}

bool Execute(const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error)
{
	FTarget T;
	auto Fail = [&Error](const TCHAR* Text){ Error = Text; return false; };
	if (!T.Resolve(&Args)) return Fail(TEXT("请在编辑关卡中选择一个带有 PMX 刚体数据的单网格角色。"));
	if (Action == TEXT("physics.inspect"))
	{
		Summary(T,Result);
		int32 Index = 0;
		if (!Number(Args,TEXT("index"),Index,0,FMath::Max(T.Data->Rigids.Num(),T.Data->Joints.Num())-1)) return Fail(TEXT("下标越界。"));
		Result.SetNumberField(TEXT("index"),Index);
		auto Vec = [&](const TCHAR* Key,const FVector& V){ Result.SetArrayField(Key,{MakeShared<FJsonValueNumber>(V.X),MakeShared<FJsonValueNumber>(V.Y),MakeShared<FJsonValueNumber>(V.Z)}); };
		if (T.Data->Rigids.IsValidIndex(Index))
		{
			const auto& B = T.Body(Index);
			Result.SetStringField(TEXT("body"),B.Name);
			Result.SetNumberField(TEXT("mass"),B.Mass);
			Result.SetNumberField(TEXT("group"),B.CollisionGroup);
			Result.SetNumberField(TEXT("mask"),B.CollisionMask);
			Result.SetNumberField(TEXT("type"),B.PhysicsMode);
			Result.SetNumberField(TEXT("friction"),B.Friction);
			Result.SetNumberField(TEXT("restitution"),B.Restitution);
			Result.SetNumberField(TEXT("linear_damping"),B.LinearDamping);
			Result.SetNumberField(TEXT("angular_damping"),B.AngularDamping);
			Vec(TEXT("position"),B.ShapePosition); Vec(TEXT("rotation"),B.ShapeRotation); Vec(TEXT("size"),B.ShapeSize);
		}
		if (T.Data->Joints.IsValidIndex(Index))
		{
			const auto& J = T.Joint(Index);
			Result.SetStringField(TEXT("joint"),J.Name);
			Result.SetNumberField(TEXT("body_a"),J.RigidBodyIndexA);
			Result.SetNumberField(TEXT("body_b"),J.RigidBodyIndexB);
			Vec(TEXT("joint_position"),J.Position); Vec(TEXT("joint_rotation"),J.Rotation);
			Vec(TEXT("spring_rotation"),J.SpringRotation); Vec(TEXT("spring_position"),J.SpringPosition);
			Vec(TEXT("limit_min"),J.LimitRotationMin); Vec(TEXT("limit_max"),J.LimitRotationMax);
			Vec(TEXT("position_min"),J.LimitPositionMin); Vec(TEXT("position_max"),J.LimitPositionMax);
		}
		return true;
	}
	if (FLevelUtils::IsLevelLocked(T.Mesh->GetOwner()->GetLevel())) return Fail(TEXT("当前角色所在层级已锁定。"));
	if (Action == TEXT("physics.bake"))
	{
		FString Path;
		int32 Rate = 30, Warmup = 30;
		if (!Args.TryGetStringField(TEXT("asset"),Path) || Path.Len() >= NAME_SIZE || !Path.StartsWith(TEXT("/Game/"))
			|| !Path.Contains(TEXT(".")) || Path.Contains(TEXT(":")) || !FPackageName::IsValidObjectPath(Path))
			return Fail(TEXT("请选择 /Game/ 下的合法动作资产路径，例如 /Game/Motion/Idle.Idle。"));
		if (!Number(Args,TEXT("fps"),Rate,30,60) || (Rate != 30 && Rate != 60) || !Number(Args,TEXT("warmup"),Warmup,0,600))
			return Fail(TEXT("帧率仅限 30 或 60，预热帧数须为 0 到 600 的整数。"));
		UAnimSequence* Baked = Bake(T.Mesh,LoadObject<UAnimSequence>(nullptr,*Path),T.Profile,Rate,Warmup,Error);
		if (!Baked) return false;
		Result.SetStringField(TEXT("asset"),Baked->GetPathName());
		return true;
	}
	FMMDPhysicsRigidBodyData Body;
	FMMDPhysicsJointData Joint;
	int32 Index = INDEX_NONE;
	const bool bBody = Action == TEXT("physics.body"), bJoint = Action == TEXT("physics.joint");
	if (bBody || bJoint)
	{
		if (!Args.HasField(TEXT("index")) || !Number(Args,TEXT("index"),Index,0,(bBody ? T.Data->Rigids.Num() : T.Data->Joints.Num())-1)) return Fail(TEXT("请指定有效的刚体或关节下标。"));
		if (bBody) Body = T.Body(Index); else Joint = T.Joint(Index);
		if (!(bBody ? EditBody(Args,Body) : EditJoint(Args,Joint))) return Fail(TEXT("刚体或关节参数超出范围。"));
	}
	else if (Action != TEXT("physics.configure") && Action != TEXT("physics.restore") && Action != TEXT("physics.reset")) return Fail(TEXT("未知物理命令。"));
	FString Mode;
	if (Args.HasField(TEXT("mode")) && (!Args.TryGetStringField(TEXT("mode"),Mode) || (Mode != TEXT("always") && Mode != TEXT("playback") && Mode != TEXT("off")))) return Fail(TEXT("模式须为 always、playback 或 off。"));
	float Gravity = T.Profile ? T.Profile->Gravity : 9.8f;
	if (!Number(Args,TEXT("gravity"),Gravity,0,100)) return Fail(TEXT("重力加速度需在 0–100 m/s² 内。"));
	for (const TCHAR* Key : {TEXT("floor"),TEXT("show_bodies"),TEXT("show_joints"),TEXT("revert")})
		if (Args.HasField(Key) && !Args.HasTypedField<EJson::Boolean>(Key)) return Fail(TEXT("开关参数须为布尔值。"));
	const FScopedTransaction Transaction(NSLOCTEXT("MMDStudioPhysics","Edit","修改 MMD 物理"));
	const bool bResetSimulation = Action != TEXT("physics.configure") || Args.HasField(TEXT("mode"))
		|| Args.HasField(TEXT("gravity")) || Args.HasField(TEXT("floor"));
	T.Mesh->Modify();
	const bool bWasAlways = T.Profile && T.Profile->Mode == EMMDPhysicsMode::Always;
	const bool bReleaseTick = bWasAlways && !T.Profile->bOriginalEditorTick
		&& !Cast<UMMDPhysicsPlaybackAnimInstance>(T.Mesh->GetAnimInstance());
	if (Action == TEXT("physics.restore"))
	{
		T.Mesh->RemoveUserDataOfClass(UMMDPhysicsProfile::StaticClass());
		T.Profile = nullptr;
	}
	else
	{
		if (!T.Profile)
		{
			T.Profile = NewObject<UMMDPhysicsProfile>(T.Mesh,NAME_None,RF_Transactional);
			T.Profile->Mesh = T.Mesh->GetSkeletalMeshAsset();
			T.Profile->bOriginalEditorTick = T.Mesh->GetUpdateAnimationInEditor();
			T.Mesh->AddAssetUserData(T.Profile);
		}
		auto& P = *T.Profile;
		P.SetFlags(RF_Transactional);
		P.Modify();
		if (bResetSimulation) P.Revision = FGuid::NewGuid();
		P.Gravity = Gravity;
		if (!Mode.IsEmpty()) P.Mode = Mode == TEXT("always") ? EMMDPhysicsMode::Always : Mode == TEXT("playback") ? EMMDPhysicsMode::Playback : EMMDPhysicsMode::Off;
		Args.TryGetBoolField(TEXT("floor"),P.bFloor);
		Args.TryGetBoolField(TEXT("show_bodies"),P.bShowBodies);
		Args.TryGetBoolField(TEXT("show_joints"),P.bShowJoints);
		bool bRevert = false;
		Args.TryGetBoolField(TEXT("revert"),bRevert);
		if (bBody) { P.SelectedBody = Index; if (bRevert) P.RigidOverrides.Remove(Index); else P.RigidOverrides.Add(Index,Body); }
		if (bJoint) { P.SelectedJoint = Index; if (bRevert) P.JointOverrides.Remove(Index); else P.JointOverrides.Add(Index,Joint); }
		// 辅助线和参数编辑不接管组件更新。只在进出始终模拟时改变额外的编辑器驱动。
		if (!bWasAlways && P.Mode == EMMDPhysicsMode::Always)
		{
			P.bOriginalEditorTick = T.Mesh->GetUpdateAnimationInEditor();
			if (!P.bOriginalEditorTick) T.Mesh->SetUpdateAnimationInEditor(true);
		}
	}
	if (bReleaseTick && (!T.Profile || T.Profile->Mode != EMMDPhysicsMode::Always)) T.Mesh->SetUpdateAnimationInEditor(false);
	if (bResetSimulation)
		if (auto* Instance = Cast<UMMDPhysicsPlaybackAnimInstance>(T.Mesh->GetAnimInstance())) Instance->ResetPhysics();
	GEditor->RedrawLevelEditingViewports(true);
	Summary(T,Result);
	return true;
}
}
