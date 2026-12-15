#include "Studio/MMDStudioViewport.h"
#include "Studio/MMDStudioService.h"
#include "Editor.h"
#include "Engine/World.h"
#include "LegacyScreenPercentageDriver.h"
#include "Rendering/MMDLightViewSettings.h"
#include "LevelEditorViewport.h"
#include "RHI.h"

namespace MMDStudio
{
	FStudioViewport::FStudioViewport(const FAutoRegister& AutoRegister) : FSceneViewExtensionBase(AutoRegister)
	{
		const uint64 VideoMemory = GRHIGlobals.GpuInfo.DedicatedVideoMemory;
		bLightweight = VideoMemory > 0 && VideoMemory <= 8ull * 1024 * 1024 * 1024;
	}

	void FStudioViewport::StartMeasurement()
	{
		Stats.Emplace();
		Start = FPlatformTime::Seconds();
		Last = 0;
		LightFrames = 0;
		LastSize = FIntPoint::ZeroValue;
	}

	void FStudioViewport::FinishMeasurement(FString& Label)
	{
		if (!Stats || FPlatformTime::Seconds() - Start < 10.) return;
		double FrameP95 = 0.;
		const FString Report = Stats->Report(&FrameP95);
		UE_LOG(LogTemp, Display, TEXT("[MMDPerf] lastViewport=%s lightweightSamples=%d %s"), *LastSize.ToString(), LightFrames, *Report);
		Label = Stats->Frame.Num() >= 20 ? FString::Printf(TEXT("P95 %.1f ms"), FrameP95) : TEXT("帧数不足，重测");
		Stats.Reset();
	}

	bool FStudioViewport::IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const
	{
		if (!IsInGameThread() || (!bLightweight && !Stats) || !Context.Viewport || !GEditor || GEditor->PlayWorld
			|| GIsHighResScreenshot || Context.IsStereoSupported() || CurrentViewportPreview().Get() != this) return false;
		const auto* Client = GCurrentLevelEditingViewportClient;
		if (!Client || Client->Viewport != Context.Viewport || !Client->IsPerspective() || Client->GetViewMode() != VMI_Lit
			|| !Client->SupportsPreviewResolutionFraction() || !Client->GetWorld() || Client->GetWorld()->WorldType != EWorldType::Editor) return false;
		const EPage Page = VisiblePage();
		return Page == EPage::Scene || Page == EPage::Materials || Page == EPage::Physics;
	}

	void FStudioViewport::SetupView(FSceneViewFamily& Family, FSceneView& View)
	{
		auto* Client = GCurrentLevelEditingViewportClient;
		auto& Flags = Family.EngineShowFlags;
		if (!Client || !Client->Viewport || Family.RenderTarget != Client->Viewport || Family.ViewMode != VMI_Lit
			|| Flags.HitProxies || Flags.PathTracing || View.bIsSceneCapture || View.bIsReflectionCapture) return;

		const bool bApply = bLightweight && !Family.GetScreenPercentageInterface() && Family.SupportsScreenPercentage();
		if (Stats && LastSampleFrame != GFrameCounter && FPlatformTime::Seconds() - Start <= 10.)
		{
			const double Now = FPlatformTime::Seconds();
			LastSize = Client->Viewport->GetSizeXY();
			if (Last > 0)
			{
				Stats->Record(Now - Last);
				if (bApply) ++LightFrames;
			}
			LastSampleFrame = GFrameCounter;
			Last = Now;
		}
		if (!bApply) return;
		Family.GetOrCreateExtentionData<FMMDLightViewSettings>()->bLightweight = true;

		// 仅给当前帧安装 UE 自带的比例驱动，保留视口手动设置和更低的原始比例。
		const float Original = Client->IsPreviewingScreenPercentage() ? Client->GetPreviewScreenPercentage() * .01f
			: Client->GetDefaultPrimaryResolutionFractionTarget();
		const auto Size = Client->Viewport->GetSizeXY();
		const float Pixels = FMath::Max(1.f, float(Size.X) * Size.Y);
		LastFraction = FMath::Min(Original, FMath::Clamp(FMath::Sqrt(1280.f * 720.f / Pixels), .5f, 1.f));
		LastPreviewFrame = GFrameCounter;
		Flags.SetScreenPercentage(LastFraction != 1.f);
		Family.SetScreenPercentageInterface(new FLegacyScreenPercentageDriver(Family, LastFraction));
		Flags.SetLumenGlobalIllumination(false);
		Flags.SetLumenReflections(false);
		Flags.SetScreenSpaceReflections(false);
		Flags.SetVolumetricFog(false);
		Flags.SetMotionBlur(false);
		Flags.SetDepthOfField(false);
		View.bAllowRayTracing = false;
		if (View.AntiAliasingMethod == AAM_TSR) View.AntiAliasingMethod = AAM_TemporalAA;
	}
}
