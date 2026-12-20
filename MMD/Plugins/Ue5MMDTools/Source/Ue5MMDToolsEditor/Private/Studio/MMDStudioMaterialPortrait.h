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
		TSharedPtr<TAtomic<float>, ESPMode::ThreadSafe> Exposure;
		FTransform Transform;
		TArray<FTransform> Bones;
		TStrongObjectPtr<UTextureRenderTarget2D> Original;
	};

	class SMaterialPortrait final : public SCompoundWidget
	{
	public:
		SLATE_BEGIN_ARGS(SMaterialPortrait) {}
		SLATE_END_ARGS()
		void Construct(const FArguments&, const FAssetData& Asset, const FText& Name, bool bFaceMaterial);
		void Reset(bool bRefreshSphere = false);
		void Render(UWorld* SwatchWorld, USkeletalMeshComponent* Source, int32 Selected, TMap<int32, FPortrait>& Frames, const FJsonObject& Request);
		bool IsSphere() const { return bSphere; }
		bool HasComparison() const { return bComparison; }
		bool IsPending() const { return bPending && FPlatformTime::Seconds() >= NextCheck; }
		const FAssetData& GetAsset() const { return Material; }
	private:
		void ShowSphere(UWorld* World);
		void ShowSwatch(UTextureRenderTarget2D* Target, bool bAsSphere);
		bool WaitForShaders(UMaterialInterface* Parent, UWorld* World);
		void UseAssetThumbnail(const FString& Reason);
		FAssetData Material;
		FText Label;
		double CompileStarted = 0;
		double NextCheck = 0;
		TStrongObjectPtr<UTextureRenderTarget2D> Swatch;
		bool bPending = true;
		bool bSphere = false;
		bool bComparison = false;
		bool bFacial = false;
		bool bTryingFace = false;
		bool bFaceFailed = false;
	};
}
