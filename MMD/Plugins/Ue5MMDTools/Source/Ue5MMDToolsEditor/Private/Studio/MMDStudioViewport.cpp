#include "Studio/MMDStudioViewport.h"
#include "Studio/MMDStudioService.h"
#include "Editor.h"
#include "Engine/World.h"
#include "LevelEditorViewport.h"
#include "Physics/MMDPhysicsSimulator.h"

namespace MMDStudio
{
	FStudioViewportMeasurement::FStudioViewportMeasurement(const FAutoRegister& AutoRegister)
		: FSceneViewExtensionBase(AutoRegister)
		, InitialWorlds(FMMDPhysicsSimulator::WorldCreations.Load())
		, InitialCalls(FMMDPhysicsSimulator::SimulationCalls.Load())
	{
	}

	FString FStudioViewportMeasurement::Report()
	{
		double FrameP95 = 0.;
		const FString Summary = Stats.Report(&FrameP95);
		UE_LOG(LogTemp, Display, TEXT("[MMDPerf] lastViewport=%s %s WorldCreations=%llu SimulationCalls=%llu"),
			*LastSize.ToString(), *Summary, FMMDPhysicsSimulator::WorldCreations.Load() - InitialWorlds,
			FMMDPhysicsSimulator::SimulationCalls.Load() - InitialCalls);
		return Stats.Frame.Num() >= 20 ? FString::Printf(TEXT("P95 %.1f ms"), FrameP95) : TEXT("帧数不足，重测");
	}

	bool FStudioViewportMeasurement::IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const
	{
		if (!IsInGameThread() || !Context.Viewport || !GEditor || GEditor->PlayWorld
			|| GIsHighResScreenshot || Context.IsStereoSupported() || FPlatformTime::Seconds() - Start > Duration) return false;
		const auto* Client = GCurrentLevelEditingViewportClient;
		if (!Client || Client->Viewport != Context.Viewport || !Client->IsPerspective() || Client->GetViewMode() != VMI_Lit
			|| !Client->GetWorld() || Client->GetWorld()->WorldType != EWorldType::Editor) return false;
		const EPage Page = VisiblePage();
		return Page == EPage::Scene || Page == EPage::Materials || Page == EPage::Physics;
	}

	void FStudioViewportMeasurement::SetupView(FSceneViewFamily& Family, FSceneView& View)
	{
		const auto* Client = GCurrentLevelEditingViewportClient;
		const auto& Flags = Family.EngineShowFlags;
		if (!Client || !Client->Viewport || Family.RenderTarget != Client->Viewport || Family.ViewMode != VMI_Lit
			|| Flags.HitProxies || Flags.PathTracing || View.bIsSceneCapture || View.bIsReflectionCapture || LastSampleFrame == GFrameCounter) return;

		const double Now = FPlatformTime::Seconds();
		LastSize = Client->Viewport->GetSizeXY();
		if (Last > 0) Stats.Record(Now - Last);
		LastSampleFrame = GFrameCounter;
		Last = Now;
	}
}
