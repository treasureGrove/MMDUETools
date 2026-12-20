#pragma once

#include "CoreMinimal.h"
#include "DynamicRHI.h"
#include "RenderTimer.h"

namespace MMDStudio
{
	// 与 stat unit 一样读取引擎上一帧计时，不等待 GPU。
	struct FFrameStats
	{
		TArray<double> Frame, Game, Draw, GPU;

		void Record(double Interval)
		{
			Frame.Add(Interval * 1000.0);
			if (GGameThreadTime) Game.Add(FPlatformTime::ToMilliseconds(GGameThreadTime));
			if (GRenderThreadTime) Draw.Add(FPlatformTime::ToMilliseconds(GRenderThreadTime));
			if (const uint32 Cycles = RHIGetGPUFrameCycles()) GPU.Add(FPlatformTime::ToMilliseconds(Cycles));
		}

		static double P95(const TArray<double>& Sorted)
		{
			return Sorted.IsEmpty() ? 0.0 : Sorted[FMath::CeilToInt(0.95 * Sorted.Num()) - 1];
		}

		FString Report(double* OutFrameP95 = nullptr)
		{
			auto Pair = [](TArray<double>& Times)
			{
				if (Times.IsEmpty()) return FString(TEXT("n/a"));
				Times.Sort();
				if (P95(Times) < 0.005) return FString(TEXT("n/a"));
				return FString::Printf(TEXT("%.2f/%.2f"), Times[(Times.Num()-1)/2], P95(Times));
			};
			const FString Total = Pair(Frame);
			if (OutFrameP95) *OutFrameP95 = P95(Frame);
			return FString::Printf(TEXT("%s samples=%d P50/P95 ms Frame=%s Game=%s Draw=%s GPU=%s maxFrame=%.2f"),
				*GRHIAdapterName, Frame.Num(), *Total, *Pair(Game), *Pair(Draw), *Pair(GPU), Frame.IsEmpty() ? 0. : Frame.Last());
		}
	};
}
