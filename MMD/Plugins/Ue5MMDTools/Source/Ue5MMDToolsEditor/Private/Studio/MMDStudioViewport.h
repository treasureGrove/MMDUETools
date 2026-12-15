#pragma once

#include "CoreMinimal.h"
#include "SceneViewExtension.h"
#include "Studio/MMDStudioFrameStats.h"

namespace MMDStudio
{
	class FStudioViewportMeasurement final : public FSceneViewExtensionBase
	{
	public:
		static constexpr float Duration = 10.f;
		explicit FStudioViewportMeasurement(const FAutoRegister& AutoRegister);
		FString Report();
		virtual bool IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const override;
		virtual void SetupView(FSceneViewFamily& Family, FSceneView& View) override;
	private:
		FFrameStats Stats;
		const double Start = FPlatformTime::Seconds();
		const uint64 InitialWorlds;
		const uint64 InitialCalls;
		double Last = 0;
		uint64 LastSampleFrame = 0;
		FIntPoint LastSize = FIntPoint::ZeroValue;
	};
}
