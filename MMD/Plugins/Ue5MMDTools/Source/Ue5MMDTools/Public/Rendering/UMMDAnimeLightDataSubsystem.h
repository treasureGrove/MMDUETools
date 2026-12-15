#pragma once
#include "CoreMinimal.h"
#include "Subsystems/EngineSubsystem.h"
#include "UMMDAnimeLightDataSubsystem.generated.h"

class UTextureRenderTarget2D;
class UWorld;
class FRDGBuilder;

/**
 * Collects scene lights on the game thread (triggered from a view extension's
 * SetupViewFamily, so it stays synchronized with the current frame), packs them
 * into a light data buffer (16 lights x 4 float4 per light), and writes it into
 * a user-provided UTextureRenderTarget2D from the view extension's render-thread
 * pre-render callback, before the current frame's BasePass.
 *
 * Light data texture layout (width = 16 * 4 = 64, height = 2, RGBA32F):
 *   row 0, slot i occupies texels x = i*4+0 .. i*4+3:
 *     +0 : float4(position.rgb, type)   type: 0=empty 1=point 2=spot 3=directional 4=rect
 *     +1 : float4(color.rgb, intensity)
 *     +2 : float4(direction.rgb, radius)  directional uses direction, point/spot use radius
 *     +3 : float4(innerCos, outerCos, falloff, 0)   rect: (sizeX, sizeY, 0, 0)
 *   row 1, texels x = 0..17 : MMD 四级联阴影相机数据（见 UMMDShadowMapSubsystem，材质侧由
 *   MMDToonLighting.ush 的 SampleMMDShadow 读取）。
 *   row 1, x=18 : (遍历灯数, 阴影质量, 预留, 有效=1)，旧布局回退16灯/High。
 */
UENUM(BlueprintType)
enum class EMMDShadowFilterQuality : uint8 { High, Low };

UCLASS()
class UE5MMDTOOLS_API UMMDAnimeLightDataSubsystem : public UEngineSubsystem
{
	GENERATED_BODY()

public:
	static constexpr int32 MaxLights = 16;

	/** Accessor for the game-thread subsystem (returns null if the engine isn't ready). */
	static UMMDAnimeLightDataSubsystem* Get();

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** Collects lights and pushes them to the render thread for the current frame.
	 *  Called from a view extension's SetupView on the game thread. */
	void CollectLightsForFrame(UWorld* InWorld = nullptr, const FVector* InCameraPosition = nullptr,
		TOptional<bool> NeedsLegacy = {}, bool bLightweight = false);

	/** 判断给定世界本帧是否需要收集与写入旧 Unlit LightDataRT（纯原生 Substrate Toon 世界按需休眠）。 */
	bool ShouldCollectLightsForWorld(UWorld* World) const;

	bool WasLastFrameSkippedForNativeOnly() const { return bLastFrameSkippedForNativeOnly; }

	/** 渲染线程在场景渲染开始时写入 LightDataRT，保证阴影 atlas 与相机基来自同一帧。 */
	void WriteLightData_RenderThread(FRDGBuilder& GraphBuilder);

	/** Register the render target that will receive the packed light data. */
	UFUNCTION(BlueprintCallable, Category = "MMD Anime|LightData")
	void SetLightDataRenderTarget(UTextureRenderTarget2D* InRenderTarget);

	UFUNCTION(BlueprintPure, Category = "MMD Anime|LightData")
	UTextureRenderTarget2D* GetLightDataRenderTarget() const { return LightDataRT; }

	UFUNCTION(BlueprintCallable, Category = "MMD Anime|LightData")
	void SetLightDataCollectionEnabled(bool bInEnabled) { bCollectionEnabled = bInEnabled; }

	/** 高质量为默认值；低成本档使用较窄的连续 tent 核。 */
	UFUNCTION(BlueprintCallable, Category = "MMD Anime|Shadow")
	void SetShadowFilterQuality(EMMDShadowFilterQuality InQuality) { ShadowFilterQuality = InQuality; }

	UFUNCTION(BlueprintPure, Category = "MMD Anime|Shadow")
	EMMDShadowFilterQuality GetShadowFilterQuality() const { return ShadowFilterQuality; }

	/** 设置本帧的阴影相机数据（18 个 float4 = 4 级联基 + 主相机位置/前向），
	 *  会被写进 LightDataRT 第 2 行（y=1）。布局见 MMDToonLighting.ush 的 SampleMMDShadow 注释。
	 *  游戏线程调用。 */
	void SetShadowCameraData(const FVector4f InData[18]);

	/** 设置“预览灯光覆盖”数据（已按 LightDataRT 布局打包，MaxLights*4 个 float4）。
	 *  预览场景的灯是孤儿组件（无 owner actor），GWorld 扫描收集不到，
	 *  所以预览视口切光照环境时，直接把打包好的数据推给子系统覆盖 LightDataRT，
	 *  让预览里的 MMD 材质读到正确的环境灯光。 */
	void SetPreviewLightOverride(const TArray<FVector4f>& InData);
	/** 从预览世界实际存在的灯光生成覆盖，供舞台 LookDev 使用。 */
	void SetPreviewLightOverrideFromWorld(UWorld* World, const FVector* CameraPosition = nullptr);

	/** 清除预览灯光覆盖，恢复从 GWorld 收集主世界灯光。 */
	void ClearPreviewLightOverride();

	/** 是否有生效中的预览灯光覆盖。 */
	bool HasPreviewLightOverride() const { return PreviewLightOverrideData.Num() == MaxLights * 4; }

private:
	void CollectLights(UWorld* World, TArray<FVector4f>& OutData, const FVector* InCameraPosition);

	/** Auto-loads (or auto-creates in the editor) the light data RT asset and registers it. */
	void AutoSetupLightDataRT();

	EMMDShadowFilterQuality ShadowFilterQuality = EMMDShadowFilterQuality::High;
	bool bCollectionEnabled = true;
	bool bAutoSetupDone = false;
	bool bLastFrameSkippedForNativeOnly = false;

	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> LightDataRT = nullptr;

	// Render-thread-owned copy of the latest packed light data.
	TArray<FVector4f> RenderThreadLightData;

	// Game-thread-owned preview light override (MaxLights*4 float4, LightDataRT row 0 layout).
	// When set, CollectLightsForFrame uses this instead of scanning GWorld.
	TArray<FVector4f> PreviewLightOverrideData;

	// Game-thread-owned shadow camera data, written to LightDataRT row 1.
	TArray<FVector4f> ShadowCameraData;
};
