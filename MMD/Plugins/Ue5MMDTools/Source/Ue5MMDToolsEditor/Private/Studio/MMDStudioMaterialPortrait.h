#pragma once

#include "CoreMinimal.h"
#include "AssetRegistry/AssetData.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Studio/MMDStudioMaterialFraming.h"
#include "Widgets/SCompoundWidget.h"

class FJsonObject;
struct FStreamableHandle;
class USkeletalMeshComponent;
class UMaterialInterface;

namespace MMDStudioMaterials
{
	class SMaterialTip;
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
		void SelectPart(int32 Slot);
		void ReuseSphere(UTextureRenderTarget2D* Image);
		UTextureRenderTarget2D* GetSphere() const { return bSphere ? Swatch.Get() : nullptr; }
		void Render(UWorld* SwatchWorld, USkeletalMeshComponent* Source, int32 Selected, TMap<int32, FPortrait>& Frames, const FJsonObject& Request);
		bool IsSphere() const { return bSphere; }
		bool HasComparison() const { return bComparison; }
		bool IsPending(bool bHasSlot) const;
		bool PrepareMaterial(TSharedPtr<FStreamableHandle>& PendingLoad);
		const FAssetData& GetAsset() const { return Material; }
	private:
		void ShowSphere(UWorld* World);
		void ShowSwatch(UTextureRenderTarget2D* Target, bool bAsSphere);
		bool WaitForShaders(UMaterialInterface* Parent, UWorld* World);
		void UseAssetThumbnail(const FString& Reason);
		FAssetData Material;
		TSharedPtr<FStreamableHandle> MaterialLoad;
		FText Label;
		double CompileStarted = 0;
		double NextCheck = 0;
		TStrongObjectPtr<UTextureRenderTarget2D> Swatch;
		TSharedPtr<SMaterialTip> Tip;
		TSharedPtr<SWidget> FaceComparison;
		int32 FaceSlot = INDEX_NONE;
		bool bPending = true;
		bool bSphere = false;
		bool bComparison = false;
		bool bFacial = false;
		bool bTryingFace = false;
		bool bFaceFailed = false;
	};
}
