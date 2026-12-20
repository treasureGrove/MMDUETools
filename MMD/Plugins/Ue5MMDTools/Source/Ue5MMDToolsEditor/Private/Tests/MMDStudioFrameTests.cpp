#if WITH_DEV_AUTOMATION_TESTS
#include "Studio/MMDStudioService.h"
#include "Actors/AMMDActor.h"
#include "Animation/AnimSequence.h"
#include "Rendering/MMDOutlineLibrary.h"
#include "AssetCompilingManager.h"
#include "CineCameraActor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/Selection.h"
#include "Engine/SkeletalMesh.h"
#include "Stage/MMDStageLibrary.h"
#include "Materials/MaterialInterface.h"
#include "Studio/MMDStudioMaterials.h"
#include "Studio/MMDStudioToonLibrary.h"
#include "EngineUtils.h"
#include "LevelEditorViewport.h"
#include "Misc/AutomationTest.h"
#include "SceneView.h"
#include "SceneViewExtension.h"
#include "SEditorViewport.h"
#include "Slate/SceneViewport.h"
#include "ShaderCompiler.h"
#include "Tests/MMDStudioTestMount.h"
#include "Tests/AutomationEditorCommon.h"

namespace MMDStudioTest
{
// 取真实关卡视口的最终设置，避免把项目开关误当作当前视图。
class FViewProbe : public FSceneViewExtensionBase
{
public:
	FViewProbe(const FAutoRegister& Register) : FSceneViewExtensionBase(Register) {}
	virtual void BeginRenderViewFamily(FSceneViewFamily& Family) override
	{
		if (!GCurrentLevelEditingViewportClient || Family.Scene != GCurrentLevelEditingViewportClient->GetScene()
			|| Family.Views.IsEmpty() || Family.Views[0]->bIsSceneCapture || !Family.EngineShowFlags.Game) return;
		const auto& S = Family.Views[0]->FinalPostProcessSettings;
		GI = int32(S.DynamicGlobalIlluminationMethod);
		Reflections = int32(S.ReflectionMethod);
		Bloom = S.BloomIntensity;
		++Frames;
	}
	int32 GI = -1, Reflections = -1, Frames = 0;
	float Bloom = -1;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioFramesTest, "Ue5MMDTools.Studio.Frames",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioFramesTest::RunTest(const FString&)
{
	if (!FParse::Param(FCommandLine::Get(), TEXT("MMDStudioLookFrames"))) return true;
	FString Mesh;
	if (!TestTrue(TEXT("需要独立渲染会话及模型"), FApp::IsUnattended() && !GUsingNullRHI
		&& FParse::Param(FCommandLine::Get(), TEXT("NoRestoreOpenAssetTabs"))
		&& FParse::Value(FCommandLine::Get(), TEXT("MMDStudioLookMesh="), Mesh))) return false;
	UWorld* World = FAutomationEditorCommonUtils::CreateNewMap();
	if (!World) return false;
	const auto Mount = MakeShared<MMDStudioTest::FModelMount>();
	if (!TestTrue(TEXT("仅挂载导入测试的隔离样本"), Mount->Open(Mesh))) return false;
	FJsonObject Args, Result;
	FString Error;
	auto Call = [&](const TCHAR* Action)
	{
		Result = FJsonObject();
		const bool OK = MMDStudio::Execute(Action, Args, Result, Error);
		if (!OK) AddError(FString(Action) + TEXT(" · ") + Error);
		Args = FJsonObject();
		return OK;
	};
	Args.SetStringField(TEXT("asset"), Mesh);
	if (!Call(TEXT("actor.spawn"))) return false;
	FAssetCompilingManager::Get().FinishAllCompilation();
	auto* Dancer = GEditor->GetSelectedActors()->GetTop<AMMDActor>();
	if (!TestNotNull(TEXT("选中角色"), Dancer)) return false;
	auto* Body = Dancer->GetMeshComponent();
	float Time = 0.f;
	if (!Mount->Root.IsEmpty() && FParse::Value(FCommandLine::Get(), TEXT("MMDStudioLookTime="), Time))
	{
		TArray<FString> Motions;
		IFileManager::Get().FindFiles(Motions, *(Mount->Directory / TEXT("Animation/*.uasset")), true, false);
		if (!TestEqual(TEXT("隔离样本有唯一的动作资产"), Motions.Num(), 1)) return false;
		const FString Name = FPaths::GetBaseFilename(Motions[0]);
		auto* Motion = LoadObject<UAnimSequence>(nullptr, *(Mount->Root + TEXT("Animation/") + Name + TEXT(".") + Name));
		if (!TestTrue(TEXT("在同一隔离导入目录读取动作帧"), Motion && Motion->GetSkeleton() == Body->GetSkeletalMeshAsset()->GetSkeleton()
			&& Time >= 0 && Time <= Motion->GetPlayLength())) return false;
		Body->SetAnimationMode(EAnimationMode::AnimationSingleNode);
		Body->SetAnimation(Motion);
		Body->SetPosition(Time, false);
		Body->Stop();
		Body->TickAnimation(0, false);
		Body->RefreshBoneTransforms();
	}
	if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioNoOutlines")))
		TestTrue(TEXT("关闭 PMX 轮廓以对比原始边线"), UMMDOutlineLibrary::ApplyMMDOutline(Body, false));
	for (int32 I = 0; I < Body->GetNumMaterials(); ++I)
	{
		auto* Material = Body->GetMaterial(I);
		if (!Material) continue;
		FLinearColor Tint = FLinearColor::White;
		Material->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("DiffuseColor")), Tint);
		UTexture* Texture = nullptr;
		Material->GetTextureParameterValue(FHashedMaterialParameterInfo(MMDStudioMaterials::BaseTextureParameter(Material)), Texture);
		UE_LOG(LogTemp, Display, TEXT("LookSource[%d] %s Role=%d Tint=%.2f,%.2f,%.2f Tex=%s"), I, *Material->GetName(),
			int32(MMDStudioMaterials::Toon::ResolveRole(Body,I)), Tint.R,Tint.G,Tint.B, *GetNameSafe(Texture));
	}
	Args.SetStringField(TEXT("preset"), TEXT("studio"));
	if (!Call(TEXT("light.rig"))) return false;
	Args.SetStringField(TEXT("shot"), FParse::Param(FCommandLine::Get(), TEXT("MMDStudioFullShot")) ? TEXT("full") : TEXT("portrait"));
	Args.SetBoolField(TEXT("keep_selection"), true);
	if (!Call(TEXT("camera.frame"))) return false;
	Args.SetStringField(TEXT("actor"), Result.GetStringField(TEXT("actor")));
	Args.SetBoolField(TEXT("game"), true);
	const auto Widget = GCurrentLevelEditingViewportClient ? GCurrentLevelEditingViewportClient->GetEditorViewportWidget() : nullptr;
	const auto Viewport = Widget ? Widget->GetSceneViewport() : nullptr;
	if (!TestTrue(TEXT("有可绘制视口"), Viewport.IsValid())) return false;
	if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioVerticalShot"))) Viewport->SetFixedViewportSize(900, 1200);
	else Viewport->SetFixedViewportSize(1280, 720);
	if (!Call(TEXT("viewport.look"))) return false;
	GCurrentLevelEditingViewportClient->SetRealtime(true);
	const auto Probe = FSceneViewExtensions::NewExtension<MMDStudioTest::FViewProbe>();
	const FString Dir = FPaths::ProjectSavedDir() / TEXT("MMDStudio/Automation") / FString::FromInt(FPlatformProcess::GetCurrentProcessId());
	IFileManager::Get().MakeDirectory(*Dir, true);
	const auto Shot = [this, Probe, Dir](FString Style, FString Grade, FString Quality, FString Outline = {})
	{
		ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Style, Grade, Quality, Probe, Outline]()
		{
			if (HasAnyErrors()) return;
			FString Why;
			FJsonObject Request, Response;
			if (!Style.IsEmpty())
			{
				Request.SetStringField(TEXT("preset"), Style);
				if (!MMDStudio::Execute(TEXT("material.style"), Request, Response, Why)) { AddError(Why); return; }
				TestTrue(TEXT("所有槽完成替换"), Response.GetArrayField(TEXT("skipped")).IsEmpty());
			}
			if (!Outline.IsEmpty())
			{
				Request.SetStringField(TEXT("preset"), Outline);
				if (!MMDStudio::Execute(TEXT("material.outline"), Request, Response, Why)) { AddError(Why); return; }
				AddInfo(FString::Printf(TEXT("描边 %s · %d 槽"), *Outline, int32(Response.GetNumberField(TEXT("changed")))));
			}
			Request.SetStringField(TEXT("preset"), Grade);
			Request.SetStringField(TEXT("quality"), Quality);
			if (!MMDStudio::Execute(TEXT("look.apply"), Request, Response, Why)) { AddError(Why); return; }
			FAssetCompilingManager::Get().FinishAllCompilation();
			GShaderCompilingManager->FinishAllCompilation();
			Probe->Frames = 0;
			GCurrentLevelEditingViewportClient->Invalidate();
		}));
		ADD_LATENT_AUTOMATION_COMMAND(FUntilCommand([this, Probe]()
		{
			if (HasAnyErrors() || Probe->Frames >= 28) return true;
			GCurrentLevelEditingViewportClient->Viewport->Draw(false);
			return false;
		}, [this, Probe](){ AddError(FString::Printf(TEXT("视口仅收到 %d 帧"), Probe->Frames)); return true; }, 20.f));
		ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([this, Probe, Dir, Style, Grade, Quality, Outline]()
		{
			if (HasAnyErrors()) return;
			const FString Name = Outline.IsEmpty() ? (Style.IsEmpty() ? TEXT("source") : Style) + TEXT("-") + Grade + TEXT("-") + Quality
				: TEXT("outline-") + Outline;
			AddInfo(FString::Printf(TEXT("Frame %s GI=%d reflection=%d bloom=%.3f N=%d"), *Name, Probe->GI, Probe->Reflections, Probe->Bloom, Probe->Frames));
			const bool bFast = Quality == TEXT("draft");
			TestEqual(TEXT("视口动态间接光"), Probe->GI, int32(bFast ? EDynamicGlobalIlluminationMethod::None : EDynamicGlobalIlluminationMethod::Lumen));
			TestEqual(TEXT("视口反射方式"), Probe->Reflections, int32(bFast ? EReflectionMethod::ScreenSpace : EReflectionMethod::Lumen));
			FJsonObject Request, Response;
			FString Why;
			if (!MMDStudio::Execute(TEXT("viewport.capture"), Request, Response, Why)) { AddError(Why); return; }
			const FString Path = Response.GetStringField(TEXT("image"));
			TestTrue(TEXT("归档本次视口实拍"), IFileManager::Get().Copy(*(Dir / (Name + TEXT(".png"))), *Path) == COPY_OK);
		}));
	};
	Shot({}, TEXT("none"), TEXT("lumen"));
	Shot(TEXT("cel"), TEXT("daylight"), TEXT("draft"));
	Shot(TEXT("cel"), TEXT("daylight"), TEXT("lumen"));
	if (FParse::Param(FCommandLine::Get(), TEXT("MMDStudioOutlineFrames")))
	{
		for (const auto* Outline : {TEXT("source"), TEXT("off"), TEXT("ink"), TEXT("soft")})
			Shot({}, TEXT("daylight"), TEXT("lumen"), Outline);
	}
	Shot(TEXT("cel"), TEXT("sakura"), TEXT("lumen"));
	Shot(TEXT("cel"), TEXT("sunset"), TEXT("lumen"));
	Shot(TEXT("cel"), TEXT("neon"), TEXT("lumen"));
	Shot(TEXT("cel"), TEXT("ink"), TEXT("lumen"));
	Shot(TEXT("nocturne"), TEXT("daylight"), TEXT("lumen"));
	Shot(TEXT("pastel"), TEXT("daylight"), TEXT("lumen"));
	Shot(TEXT("cel"), TEXT("sakura"), TEXT("cinematic"));
	ADD_LATENT_AUTOMATION_COMMAND(FDelayedFunctionLatentCommand([Viewport, Mount]()
	{
		Viewport->SetFixedViewportSize(0, 0);
		if (!Mount->Root.IsEmpty()) FAutomationEditorCommonUtils::CreateNewMap();
	}));
	return true;
}
#endif
