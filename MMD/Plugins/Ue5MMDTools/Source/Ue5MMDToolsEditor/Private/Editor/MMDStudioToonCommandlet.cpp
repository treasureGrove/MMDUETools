#include "MMDStudioToonCommandlet.h"

#include "Studio/MMDStudioToonLibrary.h"
#include "AssetCompilingManager.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Curves/CurveLinearColor.h"
#include "Engine/Texture2D.h"
#include "Engine/StaticMesh.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshCompiler.h"
#include "Engine/ToonProfile.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionSubstrate.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialInstanceConstant.h"
#include "MaterialShared.h"
#include "Misc/App.h"
#include "Misc/PackageName.h"
#include "ShaderCompiler.h"
#include "UObject/MetaData.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

DEFINE_LOG_CATEGORY_STATIC(LogMMDStudioToon, Log, All);

namespace MMDStudioMaterials::Toon::Generator
{
constexpr TCHAR Owner[] = TEXT("MMDStudioToonGenerator");

template<class T>
T* GetAsset(const FString& Name, bool bGenerate, TArray<TStrongObjectPtr<UObject>>& Assets)
{
	const FString Path = FString(Root) + Name;
	T* Asset = nullptr;
	if (FPackageName::DoesPackageExist(Path))
	{
		Asset = LoadObject<T>(nullptr, *(Path + TEXT(".") + Name));
		if (!Asset || Asset->GetOutermost()->GetMetaData().GetValue(Asset, Owner) != TEXT("1"))
		{
			UE_LOG(LogMMDStudioToon, Error, TEXT("不是工作台生成的资产，已停止：%s"), *Path);
			return nullptr;
		}
	}
	else if (bGenerate)
	{
		Asset = NewObject<T>(CreatePackage(*Path), *Name, RF_Public | RF_Standalone);
		if constexpr (std::is_same_v<T, UMaterial>)
		{
			FArchiveUObject InitialArchive;
			Asset->Serialize(InitialArchive);
		}
		Asset->GetOutermost()->GetMetaData().SetValue(Asset, Owner, TEXT("1"));
		FAssetRegistryModule::AssetCreated(Asset);
	}
	else
	{
		UE_LOG(LogMMDStudioToon, Error, TEXT("缺少资产：%s"), *Path);
		return nullptr;
	}
	Assets.Emplace(Asset);
	return Asset;
}

void ConfigureProfile(UToonProfile* Profile, const FRecipe& R)
{
	Profile->Settings = GetDefault<UToonProfile>()->Settings;
	auto& S = Profile->Settings;
	S.DiffuseRamp.ExternalCurve = nullptr;
	S.SpecularRamp.ExternalCurve = nullptr;
	const auto Key = [](FRichCurve& Curve, float Time, float Value)
	{
		Curve.SetKeyInterpMode(Curve.AddKey(Time, Value), RCIM_Linear);
	};
	for (int32 Channel = 0; Channel < 4; ++Channel)
	{
		auto& D = S.DiffuseRamp.ColorCurves[Channel];
		auto& H = S.SpecularRamp.ColorCurves[Channel];
		D.Reset();
		H.Reset();
		if (Channel == 3)
		{
			// 普通原生 Toon 不写终末地或暖暖专用标记。
			Key(D, 0, 1);
			Key(H, 0, 1);
			continue;
		}
		const float Shade = R.Shadow.Component(Channel);
		Key(D, 0, Shade);
		if (R.Middle > 0)
		{
			Key(D, R.Step - R.Middle - R.Feather, Shade);
			Key(D, R.Step - R.Middle + R.Feather, FMath::Lerp(Shade, 1.f, .5f));
		}
		Key(D, R.Step - R.Feather, R.Middle > 0 ? FMath::Lerp(Shade, 1.f, .5f) : Shade);
		Key(D, R.Step + R.Feather, 1);
		Key(D, 1, 1);
		const float HighlightWidth = FMath::Clamp(R.Feather, .018f, .16f);
		Key(H, 0, 0);
		if (R.Group == EMaterialGroup::Hair || R.Group == EMaterialGroup::Metal)
		{
			// 在 GGX 主高光外再加一档较弱的反射，发丝呈带状、硬表面呈分段。
			const float Start = R.HighlightStep - HighlightWidth;
			const float Soft = R.HighlightGain * (R.Group == EMaterialGroup::Hair ? .25f : .19f);
			Key(H, Start * .13f, 0);
			Key(H, Start * .26f, Soft);
			Key(H, Start * .73f, Soft);
		}
		Key(H, R.HighlightStep - HighlightWidth, 0);
		Key(H, R.HighlightStep + HighlightWidth, R.HighlightGain);
		Key(H, 1, R.HighlightGain);
	}
	S.DiffuseRampOffsetTexture = nullptr;
	S.SpecularRampOffsetTexture = nullptr;
	S.ShadowHatchingPatternTexture = nullptr;
	S.DiffuseRampOffsetStrength = S.SpecularRampOffsetStrength = S.ShadowHatchingPatternStrength = 0;
	S.bDiffuseRampIncludeShadow = true;
	S.DiffuseIndirectScale = R.DiffuseGI;
	S.SpecularIndirectScale = R.Reflection;
	Profile->PostEditChange();
}

template<class T>
T* Node(UMaterial* Material, int32 X, int32 Y)
{
	T* N = NewObject<T>(Material);
	N->Material = Material;
	N->MaterialExpressionEditorX = X;
	N->MaterialExpressionEditorY = Y;
	Material->GetExpressionCollection().Expressions.Add(N);
	return N;
}

void ConfigureMaster(UMaterial* M, EBlendMode Blend, UTexture2D* White, UToonProfile* DefaultProfile)
{
	M->GetExpressionCollection().Empty();
	M->MaterialDomain = MD_Surface;
	M->BlendMode = Blend;
	M->SetShadingModel(MSM_DefaultLit);
	M->TwoSided = true;
	M->bTangentSpaceNormal = false;
	M->bUseMaterialAttributes = false;
	M->SetUsageByFlag(MATUSAGE_SkeletalMesh, true);
	M->SetUsageByFlag(MATUSAGE_MorphTargets, true);
	M->OpacityMaskClipValue = .1f;
	M->bCastDynamicShadowAsMasked = false;
	M->TranslucencyLightingMode = TLM_SurfacePerPixelLighting;
	const auto Scalar = [M](const TCHAR* Name, int32 X, int32 Y, float Value, float Min = 0.f, float Max = 1.f)
	{
		auto* P = Node<UMaterialExpressionScalarParameter>(M, X, Y);
		P->ParameterName = Name;
		P->ExpressionGUID = FGuid::NewGuid();
		P->Group = TEXT("MMD Studio");
		P->DefaultValue = Value;
		P->SliderMin = Min;
		P->SliderMax = Max;
		return P;
	};
	const auto Color = [M](const TCHAR* Name, int32 X, int32 Y)
	{
		auto* P = Node<UMaterialExpressionVectorParameter>(M, X, Y);
		P->ParameterName = Name;
		P->ExpressionGUID = FGuid::NewGuid();
		P->Group = TEXT("MMD Studio");
		P->DefaultValue = FLinearColor::White;
		return P;
	};
	auto* Tex = Node<UMaterialExpressionTextureSampleParameter2D>(M, -1750, -420);
	Tex->ParameterName = TEXT("BaseColorMap");
	Tex->ExpressionGUID = FGuid::NewGuid();
	Tex->Texture = White;
	Tex->SamplerType = SAMPLERTYPE_Color;
	auto* Base = Node<UMaterialExpressionMultiply>(M, -1320, -520);
	Base->A.Connect(0, Tex);
	Base->B.Connect(0, Color(TEXT("DiffuseColor"), -1750, -680));
	auto* Surface = Node<UMaterialExpressionCustom>(M, -1020, -450);
	Surface->Description = TEXT("工作台底色与边缘");
	Surface->OutputType = CMOT_Float3;
	Surface->Code = TEXT("#include \"/Plugin/Ue5MMDTools/TMMDShader/TMMDStudioSurface.usf\"\nreturn 0;");
	Surface->Inputs.Reset();
	auto Connect = [Surface](const TCHAR* Name, UMaterialExpression* Expression)
	{
		auto& Input = Surface->Inputs.AddDefaulted_GetRef();
		Input.InputName = Name;
		Input.Input.Connect(0, Expression);
	};
	Connect(TEXT("base_color"), Base);
	Connect(TEXT("color_saturation"), Scalar(TEXT("ColorSaturation"), -1330, -350, 1, 0, 2));
	Connect(TEXT("edge_width"), Scalar(TEXT("EdgeWidth"), -1330, -180, .2f));
	Connect(TEXT("edge_strength"), Scalar(TEXT("EdgeStrength"), -1330, -10, 0));
	Connect(TEXT("edge_color"), Color(TEXT("EdgeColor"), -1330, 160));
	Surface->RebuildOutputs();

	auto* Toon = Node<UMaterialExpressionSubstrateToonBSDF>(M, -550, -180);
	Toon->ToonProfile = DefaultProfile;
	Toon->BaseColor.Connect(0, Surface);
	Toon->Roughness.Connect(0, Scalar(TEXT("ToonRoughness"), -890, -120, .5f, .04f));
	Toon->Specular.Connect(0, Scalar(TEXT("ToonSpecular"), -890, 50, .36f));
	Toon->Metallic.Connect(0, Scalar(TEXT("ToonMetallic"), -890, 220, 0));
	Toon->Anisotropy.Connect(0, Scalar(TEXT("ToonAnisotropy"), -890, 390, 0, -1));
	auto* Data = M->GetEditorOnlyData();
	Data->FrontMaterial.Connect(0, Toon);
	if (Blend != BLEND_Opaque)
	{
		auto* Opacity = Node<UMaterialExpressionMultiply>(M, -560, 650);
		Opacity->A.Connect(4, Tex);
		Opacity->B.Connect(0, Scalar(TEXT("Opacity"), -890, 720, 1));
		if (Blend == BLEND_Masked) Data->OpacityMask.Connect(0, Opacity);
		else
		{
			auto* Weight = Node<UMaterialExpressionSubstrateWeight>(M, -280, -130);
			Weight->A.Connect(0, Toon);
			Weight->Weight.Connect(0, Opacity);
			Data->FrontMaterial.Connect(0, Weight);
		}
	}
	M->PostEditChange();
}

void ConfigureInstance(UMaterialInstanceConstant* MI, UMaterial* Master, UToonProfile* Profile, const FRecipe& R)
{
	MI->ClearParameterValuesEditorOnly();
	MI->SetParentEditorOnly(Master);
	MI->bOverrideToonProfile = true;
	MI->ToonProfileOverride = Profile;
	MI->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("ToonRoughness")), R.Roughness);
	MI->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("ToonSpecular")), R.Specular);
	MI->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("ToonMetallic")), R.Metallic);
	MI->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("ToonAnisotropy")), R.Anisotropy);
	MI->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("ColorSaturation")), R.Saturation);
	MI->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("EdgeWidth")), R.EdgeWidth);
	MI->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("EdgeStrength")), R.EdgeStrength);
	MI->SetVectorParameterValueEditorOnly(FMaterialParameterInfo(TEXT("EdgeColor")), R.EdgeColor);
	MI->PostEditChange();
}

bool ConfigureBackdrop(UStaticMesh* Mesh, UMaterial* Paper)
{
	// 无缝纸由地面、四分之一圆弧与立面组成。用顶点色压暗上沿，默认光照材质接收真实阴影。
	Paper->GetExpressionCollection().Empty();
	Paper->MaterialDomain = MD_Surface;
	Paper->SetShadingModel(MSM_DefaultLit);
	Paper->TwoSided = true;
	auto* Tint = Node<UMaterialExpressionVectorParameter>(Paper, -660, -70);
	Tint->ParameterName = TEXT("PaperColor");
	Tint->ExpressionGUID = FGuid::NewGuid();
	Tint->DefaultValue = FLinearColor(.55f, .63f, .74f);
	auto* Multiply = Node<UMaterialExpressionMultiply>(Paper, -280, 50);
	Multiply->A.Connect(0, Tint);
	Multiply->B.Connect(0, Node<UMaterialExpressionVertexColor>(Paper, -660, 220));
	auto* Data = Paper->GetEditorOnlyData();
	Data->BaseColor.Connect(0, Multiply);
	Data->Roughness.UseConstant = true;
	Data->Roughness.Constant = .9f;
	Data->Specular.UseConstant = true;
	Data->Specular.Constant = .15f;
	Paper->PostEditChange();

	FMeshDescription D;
	FStaticMeshAttributes A(D);
	A.Register();
	const FPolygonGroupID Group = D.CreatePolygonGroup();
	A.GetPolygonGroupMaterialSlotNames()[Group] = TEXT("Paper");
	auto UV = A.GetVertexInstanceUVs();
	UV.SetNumChannels(1);
	TArray<FVertexInstanceID> Vertices;
	const auto Row = [&](float Y, float Z, float Angle, float Tone)
	{
		for (int32 Edge = 0; Edge < 2; ++Edge)
		{
			const auto V = D.CreateVertex();
			A.GetVertexPositions()[V] = FVector3f(Edge ? 850.f : -850.f, Y, Z);
			const auto Corner = D.CreateVertexInstance(V);
			A.GetVertexInstanceNormals()[Corner] = FVector3f(0, FMath::Sin(Angle), FMath::Cos(Angle));
			A.GetVertexInstanceTangents()[Corner] = FVector3f(1,0,0);
			A.GetVertexInstanceBinormalSigns()[Corner] = -1.f;
			A.GetVertexInstanceColors()[Corner] = FVector4f(Tone,Tone,Tone,1.f);
			UV.Set(Corner, 0, FVector2f(float(Edge), (520.f - Y + Z) / 1550.f));
			Vertices.Add(Corner);
		}
		if (Vertices.Num() >= 4)
		{
			const auto* P = Vertices.GetData() + Vertices.Num() - 4;
			const FVertexInstanceID First[] = {P[0], P[1], P[2]};
			const FVertexInstanceID Second[] = {P[2], P[1], P[3]};
			D.CreateTriangle(Group, MakeArrayView(First));
			D.CreateTriangle(Group, MakeArrayView(Second));
		}
	};
	Row(520.f, 0, 0, 1);
	for (int32 Step = 0; Step <= 24; ++Step)
	{
		const float Angle = UE_HALF_PI * float(Step) / 24.f;
		Row(-155.f - 165.f * FMath::Sin(Angle), 165.f * (1.f - FMath::Cos(Angle)), Angle, 1.f - .32f * Step / 24.f);
	}
	Row(-320.f, 340.f, UE_HALF_PI, .34f);
	Row(-320.f, 710.f, UE_HALF_PI, .19f);
	Mesh->GetStaticMaterials().Reset();
	Mesh->GetStaticMaterials().Add(FStaticMaterial(Paper, TEXT("Paper"), TEXT("Paper")));
	Mesh->SetNumSourceModels(1);
	auto& Settings = Mesh->GetSourceModel(0).BuildSettings;
	Settings.bRecomputeNormals = Settings.bRecomputeTangents = false;
	Settings.bGenerateLightmapUVs = false;
	Mesh->SetLightMapCoordinateIndex(0);
	UStaticMesh::FBuildMeshDescriptionsParams Build;
	Build.bBuildSimpleCollision = false;
	Build.bFastBuild = false;
	Build.bUseHashAsGuid = true;
	if (!Mesh->BuildFromMeshDescriptions({&D}, Build)) return false;
	UStaticMesh* Meshes[] = {Mesh};
	FStaticMeshCompilingManager::Get().FinishCompilation(MakeArrayView(Meshes));
	return Mesh->GetBounds().BoxExtent.Z >= 350;
}

bool CheckShaders(TConstArrayView<UMaterial*> Masters)
{
	for (auto* M : Masters) M->ForceRecompileForRendering(EMaterialShaderPrecompileMode::Default);
	FAssetCompilingManager::Get().FinishAllCompilation();
	GShaderCompilingManager->FinishAllCompilation();
	FlushRenderingCommands();
	for (auto* M : Masters)
	{
		auto* Res = M->GetMaterialResource(GMaxRHIShaderPlatform);
		auto* Map = Res ? Res->GetGameThreadShaderMap() : nullptr;
		if (!Map || !Res->GetCompileErrors().IsEmpty() || !Res->IsCompilationFinished() || !Map->CompiledSuccessfully()
			|| !Map->IsCompilationFinalized() || Map->GetShaderNum() == 0 || !Map->IsValidForRendering(false))
		{
			if (Res) for (const FString& Error : Res->GetCompileErrors()) UE_LOG(LogMMDStudioToon, Error, TEXT("%s"), *Error);
			UE_LOG(LogMMDStudioToon, Error, TEXT("材质未就绪：%s"), *M->GetName());
			return false;
		}
		UE_LOG(LogMMDStudioToon, Display, TEXT("%s shaders=%d"), *M->GetName(), Map->GetShaderNum());
	}
	return true;
}
}

UMMDStudioToonCommandlet::UMMDStudioToonCommandlet()
{
	IsClient = IsServer = false;
	IsEditor = LogToConsole = true;
}

int32 UMMDStudioToonCommandlet::Main(const FString& Params)
{
	using namespace MMDStudioMaterials::Toon;
	using namespace MMDStudioMaterials::Toon::Generator;
	const bool bGenerate = FParse::Param(*Params, TEXT("Generate"));
	if (!FApp::CanEverRender() || !GShaderCompilingManager || GUsingNullRHI)
	{
		UE_LOG(LogMMDStudioToon, Error, TEXT("需要 -AllowCommandletRendering 和可用的渲染设备。"));
		return 1;
	}
	auto* White = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
	if (!White) return 1;
	TArray<TStrongObjectPtr<UObject>> Assets;
	TArray<UToonProfile*> Profiles;
	TArray<UMaterial*> Masters;
	for (const auto& R : Recipes())
	{
		auto* Profile = GetAsset<UToonProfile>(FString(TEXT("TP_Studio_")) + R.Id, bGenerate, Assets);
		if (!Profile) return 1;
		if (bGenerate) ConfigureProfile(Profile, R);
		Profiles.Add(Profile);
	}
	for (EBlendMode Blend : Blends)
	{
		auto* Master = GetAsset<UMaterial>(MasterName(Blend), bGenerate, Assets);
		if (!Master) return 1;
		if (bGenerate) ConfigureMaster(Master, Blend, White, Profiles[0]);
		Masters.Add(Master);
		for (int32 I = 0; I < Profiles.Num(); ++I)
		{
			const auto& R = Recipes()[I];
			const FString Name = FPackageName::ObjectPathToObjectName(InstancePath(R, Blend));
			auto* MI = GetAsset<UMaterialInstanceConstant>(Name, bGenerate, Assets);
			if (!MI) return 1;
			if (bGenerate) ConfigureInstance(MI, Master, Profiles[I], R);
			if (MI->Parent != Master || MI->GetBlendMode() != Blend || !MI->bOverrideToonProfile || MI->ToonProfileOverride != Profiles[I])
			{
				UE_LOG(LogMMDStudioToon, Error, TEXT("材质绑定错误：%s"), *Name);
				return 1;
			}
		}
	}
	auto* Paper = GetAsset<UMaterial>(TEXT("M_StudioPaper"), bGenerate, Assets);
	auto* Sweep = GetAsset<UStaticMesh>(TEXT("SM_StudioSweep"), bGenerate, Assets);
	if (!Paper || !Sweep || (bGenerate && !ConfigureBackdrop(Sweep, Paper))) return 1;
	if (Sweep->GetStaticMaterials().Num() != 1 || Sweep->GetMaterial(0) != Paper) return 1;
	Masters.Add(Paper);
	if (!CheckShaders(Masters)) return 1;
	if (bGenerate)
	{
		FSavePackageArgs Args;
		Args.TopLevelFlags = RF_Public | RF_Standalone;
		for (const auto& Asset : Assets)
		{
			UPackage* Package = Asset->GetOutermost();
			const FString Filename = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
			if (!UPackage::SavePackage(Package, Asset.Get(), *Filename, Args)) return 1;
		}
	}
	UE_LOG(LogMMDStudioToon, Display, TEXT("Verified %d assets, %d presets, %d masters + paper backdrop. Saved=%d"), Assets.Num(), Recipes().Num(), Masters.Num() - 1, bGenerate);
	return 0;
}
