#pragma once

#include "CoreMinimal.h"
#include "SceneViewExtension.h"
#include "Studio/MMDStudioFrameStats.h"

namespace MMDStudio
{
	class FStudioViewport final : public FSceneViewExtensionBase
	{
	public:
		explicit FStudioViewport(const FAutoRegister& AutoRegister);
		bool bLightweight = false;
		float LastFraction = 0;
		uint64 LastPreviewFrame = 0;
		virtual int32 GetPriority() const override { return 1; }
		void StartMeasurement();
		void FinishMeasurement(FString& Label);
		virtual bool IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const override;
		virtual void SetupView(FSceneViewFamily& Family, FSceneView& View) override;
	private:
		TOptional<FFrameStats> Stats;
		double Start = 0, Last = 0;
		uint64 LastSampleFrame = 0;
		int32 LightFrames = 0;
		FIntPoint LastSize = FIntPoint::ZeroValue;
	};

	TSharedPtr<FStudioViewport> CurrentViewportPreview();
}
