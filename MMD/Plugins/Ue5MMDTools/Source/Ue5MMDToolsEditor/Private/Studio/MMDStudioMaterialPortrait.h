#pragma once

#include "CoreMinimal.h"
#include "AssetRegistry/AssetData.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Studio/MMDStudioMaterialFraming.h"
#include "Widgets/SCompoundWidget.h"

class FJsonObject;
class USkeletalMeshComponent;
class UMaterialInterface;

namespace MMDStudioMaterials
{
	struct FPortrait
	{
		FMaterialFrame Camera{};
		FTransform Transform;
		TArray<FTransform> Bones;
		TStrongObjectPtr<UTextureRenderTarget2D> Original;
	};

	class SMaterialPortrait final : public SCompoundWidget
	{
	public:
		SLATE_BEGIN_ARGS(SMaterialPortrait) {}
		SLATE_END_ARGS()
		void Construct(const FArguments&, const FAssetData& Asset, const FText& Name);
		void Reset();
		void Render(USkeletalMeshComponent* Source, int32 Slot, FPortrait& Portrait, const FJsonObject& Request);
		bool IsPending() const { return bPending && FPlatformTime::Seconds() >= NextCheck; }
		const FAssetData& GetAsset() const { return Material; }
	private:
		bool WaitForShaders(UMaterialInterface* Parent, UWorld* World);
		void UseAssetThumbnail(const FString& Reason);
		FAssetData Material;
		FText Label;
		double CompileStarted = 0;
		double NextCheck = 0;
		bool bPending = true;
	};
}
