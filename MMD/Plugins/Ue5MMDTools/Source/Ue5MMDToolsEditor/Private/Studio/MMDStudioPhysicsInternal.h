#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "UObject/StrongObjectPtr.h"
#include "Physics/MMDPhysicsProfile.h"
#include "Import/MMDModelDataAsset.h"
#include "Components/SkeletalMeshComponent.h"

class UAnimSequence;

namespace MMDStudioPhysics
{
	USkeletalMeshComponent* DisplayMesh(USkeletalMeshComponent* Source);
	class FPreview
	{
	public:
		~FPreview();
		bool Start(UAnimSequence* Animation, FString& Error, bool bUseCache = false);
		void Stop();
		void TogglePause();
		bool IsCache() const { return IsActive() && bCached; }
		float Time() const;
		float Duration() const;
		void SeekCache(float Seconds);
		bool IsActive() const { return Copy.IsValid(); }
		bool IsPlaying() const;
	private:
		bool Tick(float Delta);
		void SyncProfile(const UMMDPhysicsProfile* Profile);
		void ObserveAnimation(UAnimSequence* Animation);
		bool bCached = false;
		bool bPoseDirty = true;
		TWeakObjectPtr<UObject> AnimationModel;
		FDelegateHandle ModelChanged;
		TWeakObjectPtr<USkeletalMeshComponent> Original;
		TStrongObjectPtr<USkeletalMeshComponent> Copy;
		FGuid Revision;
		FDelegateHandle WorldCleanup;
		FDelegateHandle BeginPlay;
		FTSTicker::FDelegateHandle TickHandle;
	};

	// 只保存与烘焙有关的数据。显示开关和实时播放模式不参与比较。
	struct FBakeSettings
	{
		TWeakObjectPtr<USkeletalMeshComponent> Component;
		TWeakObjectPtr<USkeletalMesh> Mesh;
		FTransform ToWorld;
		float Gravity = UMMDPhysicsProfile::DefaultGravity;
		bool bFloor = UMMDPhysicsProfile::DefaultFloor;
		int32 Rate = 0;
		int32 Warmup = 0;
		TArray<FMMDPhysicsRigidBodyData> Bodies;
		TArray<FMMDPhysicsJointData> Joints;
		void Capture(const struct FTarget& Target, int32 InRate, int32 InWarmup);
		bool Matches(const struct FTarget& Target, int32 InRate, int32 InWarmup) const;
	};

	struct FTarget
	{
		USkeletalMeshComponent* Mesh = nullptr;
		const UMMDModelDataAsset* Data = nullptr;
		UMMDPhysicsProfile* Profile = nullptr;
		bool Resolve(const FJsonObject* Args = nullptr);
		float Gravity() const { return Profile ? Profile->Gravity : UMMDPhysicsProfile::DefaultGravity; }
		bool FloorEnabled() const { return Profile ? Profile->bFloor : UMMDPhysicsProfile::DefaultFloor; }
		const FMMDPhysicsRigidBodyData& Body(int32 I) const
		{
			if (Profile)
				if (const auto* Value = Profile->RigidOverrides.Find(I); Value && Value->Name == Data->Rigids[I].Name) return *Value;
			return Data->Rigids[I];
		}
		const FMMDPhysicsJointData& Joint(int32 I) const
		{
			if (Profile)
				if (const auto* Value = Profile->JointOverrides.Find(I); Value && Value->Name == Data->Joints[I].Name) return *Value;
			return Data->Joints[I];
		}
	};
}
