#include "Studio/MMDStudioLooks.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/Level.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "LevelUtils.h"
#include "ScopedTransaction.h"

namespace MMDStudioLooks
{
TConstArrayView<FGrade> Grades()
{
	// 只覆盖分级、辉光和暗角，保留关卡曝光以及相机对焦、景深。
	static const FGrade Presets[] =
	{
		{ TEXT("daylight"), TEXT("清昼"), TEXT("清澈的冷色阴影与干净的亮部，适合日景。"),
			{{72,126,170},{154,212,230},{253,244,206}}, 1.08f,1.045f,1.025f,
			FVector4{1.01,1.035,1.055,1}, FVector4{.93,1.02,1.12,1}, FVector4{1.04,1.02,.97,1}, .23f,1.1f,.15f },
		{ TEXT("sakura"), TEXT("樱雾"), TEXT("降低反差，加入粉紫暗部与柔和泛光。"),
			{{128,102,158},{245,167,191},{255,233,217}}, .94f,.91f,1.06f,
			FVector4{1.08,.99,1.035,1}, FVector4{1.08,.94,1.11,1}, FVector4{1.12,1.01,.98,1}, .65f,.72f,.20f },
		{ TEXT("sunset"), TEXT("夕照"), TEXT("琥珀色高光与蓝紫阴影，适合逆光镜头。"),
			{{78,68,123},{228,116,82},{255,210,124}}, 1.10f,1.09f,1.02f,
			FVector4{1.12,.99,.88,1}, FVector4{.94,.88,1.13,1}, FVector4{1.24,1.02,.74,1}, .48f,.94f,.29f },
		{ TEXT("neon"), TEXT("霓虹"), TEXT("青蓝暗部与洋红高光，加强舞台灯的颜色对比。"),
			{{39,52,130},{65,212,230},{248,102,202}}, 1.19f,1.15f,.96f,
			FVector4{.95,.98,1.14,1}, FVector4{.69,1.04,1.29,1}, FVector4{1.23,.87,1.08,1}, .72f,.86f,.33f },
		{ TEXT("ink"), TEXT("银幕"), TEXT("黑白高反差与轻微暗角，适合检查轮廓和明暗分组。"),
			{{52,53,61},{153,156,161},{244,241,228}}, 0,1.17f,1.01f,
			FVector4{1,1,1,1}, FVector4{1,1,1,1}, FVector4{1,1,1,1}, .19f,1.35f,.38f }
	};
	return MakeArrayView(Presets);
}

TConstArrayView<FQuality> Qualities()
{
	static const FQuality Options[] =
	{
		{ TEXT("level"), TEXT("跟随关卡"), TEXT("移除工作台光照覆盖，沿用原关卡。此示例工程默认使用 Lumen。") },
		{ TEXT("draft"), TEXT("快速预览"), TEXT("关闭动态间接光，使用屏幕空间反射。适合排动作。") },
		{ TEXT("lumen"), TEXT("Lumen"), TEXT("使用 Lumen 全局光照和反射。需要平台和引擎画质选项支持。") },
		{ TEXT("cinematic"), TEXT("精细"), TEXT("提高 Lumen 场景细节、最终聚集和反射质量，适合检查成片。") }
	};
	return MakeArrayView(Options);
}

void SetGrade(FPostProcessSettings& S, const FGrade& Grade)
{
	S.bOverride_ColorSaturation = S.bOverride_ColorContrast = S.bOverride_ColorGamma = true;
	S.ColorSaturation = FVector4(1, 1, 1, Grade.Saturation);
	S.ColorContrast = FVector4(1, 1, 1, Grade.Contrast);
	S.ColorGamma = FVector4(1, 1, 1, Grade.Gamma);
	S.bOverride_ColorGain = S.bOverride_ColorGainShadows = S.bOverride_ColorGainHighlights = true;
	S.ColorGain = Grade.Gain;
	S.ColorGainShadows = Grade.Shadows;
	S.ColorGainHighlights = Grade.Highlights;
	S.bOverride_BloomIntensity = S.bOverride_BloomThreshold = S.bOverride_VignetteIntensity = true;
	S.BloomIntensity = Grade.Bloom;
	S.BloomThreshold = Grade.Threshold;
	S.VignetteIntensity = Grade.Vignette;
	S.bOverride_MotionBlurAmount = S.bOverride_SceneFringeIntensity = true;
	S.MotionBlurAmount = S.SceneFringeIntensity = 0;
}

void SetQuality(FPostProcessSettings& S, const FString& Quality)
{
	const bool bPreview = Quality == TEXT("draft");
	const bool bFine = Quality == TEXT("cinematic");
	S.bOverride_DynamicGlobalIlluminationMethod = S.bOverride_ReflectionMethod = true;
	S.DynamicGlobalIlluminationMethod = bPreview ? EDynamicGlobalIlluminationMethod::None : EDynamicGlobalIlluminationMethod::Lumen;
	S.ReflectionMethod = bPreview ? EReflectionMethod::ScreenSpace : EReflectionMethod::Lumen;
	S.bOverride_LumenSceneLightingQuality = S.bOverride_LumenSceneDetail = !bPreview;
	S.bOverride_LumenFinalGatherQuality = S.bOverride_LumenReflectionQuality = !bPreview;
	S.LumenSceneLightingQuality = S.LumenSceneDetail = bFine ? 2.f : 1.f;
	S.LumenFinalGatherQuality = S.LumenReflectionQuality = bFine ? 2.f : 1.f;
}

namespace Private
{
const FName GradeTag(TEXT("MMDStudio.Look.Grade"));
const FName LightTag(TEXT("MMDStudio.Look.Lighting"));
constexpr TCHAR Prefix[] = TEXT("MMDStudio.Setting.");

struct FState
{
	APostProcessVolume* Grade = nullptr;
	APostProcessVolume* Lighting = nullptr;

	static FString Read(APostProcessVolume* Volume, const TCHAR* Default)
	{
		if (Volume && Volume->bEnabled)
			for (const auto Tag : Volume->Tags)
				if (FString Text = Tag.ToString(); Text.RemoveFromStart(Prefix)) return Text;
		return Default;
	}

	bool Gather(UWorld* World, FString& Error)
	{
		for (TActorIterator<APostProcessVolume> It(World); It; ++It)
		{
			if (It->GetLevel() != World->GetCurrentLevel()) continue;
			const bool bGrade = It->ActorHasTag(GradeTag);
			const bool bLight = It->ActorHasTag(LightTag);
			if (!bGrade && !bLight) continue;
			auto& Target = bGrade ? Grade : Lighting;
			if (Target || (bGrade && bLight))
			{
				Error = TEXT("当前层级有重复的工作台后处理体积，请在大纲检查 MMD 文件夹。");
				return false;
			}
			Target = *It;
		}
		return true;
	}

	void Describe(FJsonObject& Result) const
	{
		Result.SetStringField(TEXT("preset"), Read(Grade, TEXT("none")));
		Result.SetStringField(TEXT("quality"), Read(Lighting, TEXT("level")));
		Result.SetNumberField(TEXT("strength"), Grade ? Grade->BlendWeight : 1.f);
		if (Grade) Result.SetStringField(TEXT("grade_actor"), Grade->GetPathName());
		if (Lighting) Result.SetStringField(TEXT("lighting_actor"), Lighting->GetPathName());
		const auto Value = [](const TCHAR* Name)
		{
			auto* Variable = IConsoleManager::Get().FindConsoleVariable(Name);
			return Variable ? Variable->GetInt() : 0;
		};
		Result.SetBoolField(TEXT("project_lumen"), Value(TEXT("r.DynamicGlobalIlluminationMethod")) == 1 && Value(TEXT("r.ReflectionMethod")) == 1);
		Result.SetBoolField(TEXT("distance_fields"), Value(TEXT("r.GenerateMeshDistanceFields")) != 0);
		Result.SetBoolField(TEXT("hardware_rt_requested"), Value(TEXT("r.Lumen.HardwareRayTracing")) != 0);
		Result.SetBoolField(TEXT("lumen_allowed"), Value(TEXT("r.Lumen.DiffuseIndirect.Allow")) && Value(TEXT("r.Lumen.Reflections.Allow")));
	}
};

APostProcessVolume* Spawn(UWorld* World, bool bGrade)
{
	FActorSpawnParameters P;
	P.OverrideLevel = World->GetCurrentLevel();
	P.ObjectFlags |= RF_Transactional;
	P.CustomPreSpawnInitialization = [bGrade](AActor* Actor)
	{
		auto* V = CastChecked<APostProcessVolume>(Actor);
		V->Priority = bGrade ? 101.f : 100.f;
		// UE 禁止修改已设为全局的体积的空间加载标志。
		if (V->CanChangeIsSpatiallyLoadedFlag()) V->SetIsSpatiallyLoaded(false);
		V->bUnbound = true;
		V->bEnabled = false;
		V->Tags.Add(bGrade ? GradeTag : LightTag);
	};
	auto* V = World->SpawnActor<APostProcessVolume>(FVector::ZeroVector, FRotator::ZeroRotator, P);
	if (V)
	{
		V->SetActorLabel(bGrade ? TEXT("MMD · 画面调色") : TEXT("MMD · 全局光照"));
		V->SetFolderPath(TEXT("MMD"));
	}
	return V;
}

void Write(APostProcessVolume* V, const FString& Id, bool bEnabled, float Weight)
{
	V->Modify();
	V->Tags.RemoveAll([](FName Name){ return Name.ToString().StartsWith(Prefix); });
	V->Tags.Add(FName(*(FString(Prefix) + Id)));
	V->bEnabled = bEnabled;
	V->bUnbound = true;
	V->BlendWeight = Weight;
}
}

bool Execute(UWorld* World, const FString& Action, const FJsonObject& Args, FJsonObject& Result, FString& Error)
{
	using namespace Private;
	FState State;
	if (!State.Gather(World, Error)) return false;
	if (Action == TEXT("look.status"))
	{
		State.Describe(Result);
		return true;
	}
	const bool bReset = Action == TEXT("look.reset");
	if (!bReset && Action != TEXT("look.apply")) { Error = TEXT("未知画面操作。"); return false; }
	const bool bGrade = bReset || Args.HasField(TEXT("preset")) || Args.HasField(TEXT("strength"));
	const bool bLighting = bReset || Args.HasField(TEXT("quality"));
	FString Preset = bReset ? TEXT("none") : State.Read(State.Grade, TEXT("none"));
	FString Quality = bReset ? TEXT("level") : State.Read(State.Lighting, TEXT("level"));
	double Strength = bReset || !State.Grade ? 1.0 : State.Grade->BlendWeight;
	if ((!bGrade && !bLighting) || (!bReset &&
		((Args.HasField(TEXT("preset")) && !Args.TryGetStringField(TEXT("preset"), Preset)) ||
		(Args.HasField(TEXT("quality")) && !Args.TryGetStringField(TEXT("quality"), Quality)) ||
		(Args.HasField(TEXT("strength")) && (!Args.HasTypedField<EJson::Number>(TEXT("strength")) || !Args.TryGetNumberField(TEXT("strength"), Strength))))))
	{
		Error = TEXT("请指定调色预设、光照档位或强度。");
		return false;
	}
	const auto* Grade = Grades().FindByPredicate([&](const FGrade& G){ return Preset == G.Id; });
	const bool bUseLight = Quality != TEXT("level");
	if ((bGrade && !Grade && Preset != TEXT("none")) || (bLighting && !Qualities().ContainsByPredicate([&](const FQuality& Q){ return Quality == Q.Id; }))
		|| !FMath::IsFinite(Strength) || Strength < 0 || Strength > 1 || (!bReset && !Grade && Args.HasField(TEXT("strength"))))
	{
		Error = TEXT("请先选有效预设，强度范围为 0 到 1。");
		return false;
	}
	if (FLevelUtils::IsLevelLocked(World->GetCurrentLevel()) ||
		(bGrade && State.Grade && !State.Grade->IsEditable()) || (bLighting && State.Lighting && !State.Lighting->IsEditable()))
	{
		Error = TEXT("当前层级或工作台后处理体积不可编辑。");
		return false;
	}
	FScopedTransaction Transaction(NSLOCTEXT("MMDStudio","Look","MMD Studio · 调整画面"), !GEditor->IsTransactionActive());
	const bool bSpawnGrade = bGrade && Grade && !State.Grade;
	const bool bSpawnLight = bLighting && bUseLight && !State.Lighting;
	if (bSpawnGrade || bSpawnLight) World->GetCurrentLevel()->Modify();
	if (bSpawnGrade) State.Grade = Spawn(World, true);
	if (bSpawnLight) State.Lighting = Spawn(World, false);
	if ((bSpawnGrade && !State.Grade) || (bSpawnLight && !State.Lighting))
	{
		if (bSpawnGrade && State.Grade) World->EditorDestroyActor(State.Grade, true);
		if (bSpawnLight && State.Lighting) World->EditorDestroyActor(State.Lighting, true);
		Transaction.Cancel();
		Error = TEXT("工作台后处理体积创建失败。");
		return false;
	}
	// 调色与 GI 分开混合，拖动强度不会改变光照档位。保留其他体积和镜头设置。
	if (bGrade && State.Grade)
	{
		Write(State.Grade, Preset, Grade != nullptr, Strength);
		if (Grade) SetGrade(State.Grade->Settings, *Grade);
		State.Grade->PostEditChange();
	}
	if (bLighting && State.Lighting)
	{
		Write(State.Lighting, Quality, bUseLight, 1.f);
		if (bUseLight) SetQuality(State.Lighting->Settings, Quality);
		State.Lighting->PostEditChange();
	}
	GEditor->RedrawLevelEditingViewports();
	State.Describe(Result);
	return true;
}
}
