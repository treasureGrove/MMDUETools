#include "FMMDAnimeLightViewExtension.h"
#include "Rendering/MMDLightViewSettings.h"
#include "Rendering/MMDEndfieldNativeProfile.h"
#include "Rendering/UMMDAnimeLightDataSubsystem.h"
#include "Rendering/UMMDShadowMapSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/EngineTypes.h"
#include "SceneView.h"
#include "SceneInterface.h"

const TCHAR FMMDLightViewSettings::GSubclassIdentifier[] = TEXT("FMMDLightViewSettings");

void FMMDAnimeLightViewExtension::SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView)
{
	// SetupView 已有准确的主相机位置、旋转与投影矩阵，可直接按真实视锥构造 CSM。
	// 只处理 ViewFamily 的第一个非 SceneCapture 视图，避免分屏/立体视图重复提交。
	// 编辑器拾取只输出对象 ID，无需更新兼容光照或提交阴影深度。
	if (InViewFamily.EngineShowFlags.HitProxies || InView.bIsSceneCapture ||
		(InViewFamily.Views.Num() > 0 && InViewFamily.Views[0] != &InView))
	{
		return;
	}

	// 只在同一个视图内复用扫描结果，材质切换或切换世界时立即重新判断。
	UWorld* World = InViewFamily.Scene ? InViewFamily.Scene->GetWorld() : nullptr;
	const bool bNeedsLegacy = MMDEndfieldNativeProfile::DoesWorldRequireLegacyLightPipeline(World);
	const auto* Settings = InViewFamily.GetExtentionData<FMMDLightViewSettings>();

	// 1. 先提交方向光深度 CustomRenderPass（写 MMDShadowMapRT）+ 设置阴影相机基（写入 LightDataSubsystem）。
	//    必须在 CollectLightsForFrame 之前，保证同一帧的相机基被一起打包进 LightDataRT。
	if (UMMDShadowMapSubsystem* ShadowSubsystem = UMMDShadowMapSubsystem::Get())
	{
		ShadowSubsystem->UpdateShadowForFrame(&InViewFamily, &InView, bNeedsLegacy);
	}

	// 2. 收集场景灯光 + 阴影相机基，一起推到 render thread，本帧 BasePass 前写入 LightDataRT。
	if (UMMDAnimeLightDataSubsystem* Subsystem = UMMDAnimeLightDataSubsystem::Get())
	{
		Subsystem->CollectLightsForFrame(World, &InView.ViewLocation, bNeedsLegacy, Settings && Settings->bLightweight);
	}
}

void FMMDAnimeLightViewExtension::PreRenderViewFamily_RenderThread(
	FRDGBuilder& GraphBuilder,
	FSceneViewFamily& InViewFamily)
{
	if (InViewFamily.EngineShowFlags.HitProxies || InViewFamily.Views.Num() == 0 || InViewFamily.Views[0]->bIsSceneCapture)
	{
		return;
	}

	if (UMMDAnimeLightDataSubsystem* Subsystem = UMMDAnimeLightDataSubsystem::Get())
	{
		Subsystem->WriteLightData_RenderThread(GraphBuilder);
	}
}
