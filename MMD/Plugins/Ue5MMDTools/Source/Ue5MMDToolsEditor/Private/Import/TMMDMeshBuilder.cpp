#include "TMMDMeshBuilder.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif
#include "Import/MMDPhysicsDataUtils.h"
#include "TPMXParser.h"
#include "MMDModelDataAsset.h"
#include "Editor/MMDOutlineMaterial.h"
#include "Editor/MMDEndfieldFaceBinding.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/AnimData/CurveIdentifier.h"
#include "Animation/AnimCurveTypes.h"
#include "Animation/Skeleton.h"
#include "Rigs/RigHierarchy.h"
#include "Curves/RichCurve.h"
#include "Misc/FrameRate.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Misc/PackageName.h"
//构建
#include "ImportUtils/SkelImport.h"                  
#include "ImportUtils/SkeletalMeshImportUtils.h"       
#include "MeshUtilities.h"                             
#include "Engine/SkinnedAssetCommon.h"
#include "SkinnedAssetCompiler.h"
#include "Rendering/SkeletalMeshModel.h"             
#include "Rendering/SkeletalMeshLODModel.h"           
#include "Components/SkinnedMeshComponent.h"  
//材质
#include "Materials/Material.h"
#include "MaterialDomain.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInstanceBasePropertyOverrides.h"
//转换
#include "Factories/TextureFactory.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "Misc/FileHelper.h"
#include "Misc/SlowTask.h"
#include "Async/Async.h"
#include "Async/ParallelFor.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif
#include "Async/TaskGraphInterfaces.h"
#include "Containers/Ticker.h"
#include "UI/MMDImportSetting.h"
#include <atomic>
#include "Engine/Texture2D.h"
#include "Engine/Engine.h"
#include "IImageWrapperModule.h"
#include "Modules/ModuleManager.h"
//动画蓝图
#include "Factories/AnimBlueprintFactory.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/SavePackage.h"
#include "Animation/MorphTarget.h"
//IKRig
#if WITH_EDITOR
#include "MMDVersionCompat.h"
#include "RigEditor/IKRigController.h"
#if MMD_UE_VERSION_AT_LEAST(5, 8)
#include "Rig/Solvers/IKRigFullBodyIK.h"
#else
#include "Rig/Solvers/IKRig_FBIKSolver.h"
#endif
#include "Retargeter/IKRetargeter.h"
#include "Retargeter/RetargetOps/FKChainsOp.h"
#include "RetargetEditor/IKRetargeterController.h"
#endif
#pragma region 材质贴图
static constexpr uint8 PMX_DRAW_DOUBLE_SIDED = 0x01;
static constexpr uint8 PMX_DRAW_CAST_SHADOW = 0x04;

static void MMDImportBakeFaceData(USkeletalMesh* Mesh)
{
	MMDEndfieldFaceBinding::FResult Result;
	const FString Folder = FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName()) / TEXT("Derived");
	MMDEndfieldFaceBinding::BakeAndBind(Mesh, Folder, true, Result);
	for (const FString& Error : Result.Errors)
		UE_LOG(LogTemp, Warning, TEXT("[MMD 自动脸部数据] %s"), *Error);
	UE_LOG(LogTemp, Log, TEXT("[MMD 自动脸部数据] %s: %d 个材质槽，%d 个有效 texel；未识别区域使用通用着色"),
		*Mesh->GetName(), Result.BoundSlots.Num(), Result.FaceTexelCount);
}

static uint16 ReadBmpU16(const TArray<uint8>& Data, int32 Offset)
{
	return (Offset >= 0 && Offset + 1 < Data.Num())
		? static_cast<uint16>(Data[Offset] | (Data[Offset + 1] << 8))
		: 0;
}

static uint32 ReadBmpU32(const TArray<uint8>& Data, int32 Offset)
{
	return (Offset >= 0 && Offset + 3 < Data.Num())
		? static_cast<uint32>(Data[Offset] | (Data[Offset + 1] << 8) | (Data[Offset + 2] << 16) | (Data[Offset + 3] << 24))
		: 0;
}

static int32 ReadBmpS32(const TArray<uint8>& Data, int32 Offset)
{
	return static_cast<int32>(ReadBmpU32(Data, Offset));
}

static uint8 ExtractBmpMaskChannel(uint32 Pixel, uint32 Mask)
{
	if (Mask == 0)
	{
		return 255;
	}

	uint32 Shift = 0;
	while (((Mask >> Shift) & 1u) == 0u && Shift < 32)
	{
		++Shift;
	}

	const uint32 Value = (Pixel & Mask) >> Shift;
	const uint32 MaxValue = Mask >> Shift;
	return MaxValue > 0 ? static_cast<uint8>((Value * 255u + MaxValue / 2u) / MaxValue) : 0;
}

static bool DecodeBmpToBGRA8(const TArray<uint8>& FileData, TArray<uint8>& OutPixels, int32& OutWidth, int32& OutHeight)
{
	if (FileData.Num() < 54 || FileData[0] != 'B' || FileData[1] != 'M')
	{
		return false;
	}

	const int32 PixelOffset = static_cast<int32>(ReadBmpU32(FileData, 10));
	const int32 HeaderSize = static_cast<int32>(ReadBmpU32(FileData, 14));
	if (HeaderSize < 40 || PixelOffset <= 0 || PixelOffset >= FileData.Num())
	{
		return false;
	}

	const int32 Width = ReadBmpS32(FileData, 18);
	const int32 SignedHeight = ReadBmpS32(FileData, 22);
	const uint16 Planes = ReadBmpU16(FileData, 26);
	const uint16 BitsPerPixel = ReadBmpU16(FileData, 28);
	const uint32 Compression = ReadBmpU32(FileData, 30);

	if (Width <= 0 || SignedHeight == 0 || Planes != 1)
	{
		return false;
	}

	if (!((BitsPerPixel == 24 && Compression == 0) || (BitsPerPixel == 32 && (Compression == 0 || Compression == 3))))
	{
		return false;
	}

	const int32 Height = FMath::Abs(SignedHeight);
	const bool bTopDown = SignedHeight < 0;
	const int64 RowStride = ((static_cast<int64>(Width) * BitsPerPixel + 31) / 32) * 4;
	if (RowStride <= 0 || static_cast<int64>(PixelOffset) + RowStride * Height > FileData.Num())
	{
		return false;
	}

	uint32 RedMask = 0x00ff0000;
	uint32 GreenMask = 0x0000ff00;
	uint32 BlueMask = 0x000000ff;
	uint32 AlphaMask = 0xff000000;
	if (BitsPerPixel == 32 && Compression == 3)
	{
		const int32 MaskOffset = 14 + 40;
		if (MaskOffset + 11 < FileData.Num())
		{
			RedMask = ReadBmpU32(FileData, MaskOffset);
			GreenMask = ReadBmpU32(FileData, MaskOffset + 4);
			BlueMask = ReadBmpU32(FileData, MaskOffset + 8);
			AlphaMask = MaskOffset + 15 < FileData.Num() ? ReadBmpU32(FileData, MaskOffset + 12) : 0;
		}
	}

	OutWidth = Width;
	OutHeight = Height;
	OutPixels.SetNumUninitialized(Width * Height * 4);

	for (int32 Y = 0; Y < Height; ++Y)
	{
		const int32 SourceY = bTopDown ? Y : (Height - 1 - Y);
		const int64 SourceRow = static_cast<int64>(PixelOffset) + static_cast<int64>(SourceY) * RowStride;
		uint8* Dest = OutPixels.GetData() + static_cast<int64>(Y) * Width * 4;

		for (int32 X = 0; X < Width; ++X)
		{
			if (BitsPerPixel == 24)
			{
				const int64 Source = SourceRow + static_cast<int64>(X) * 3;
				Dest[X * 4 + 0] = FileData[Source + 0];
				Dest[X * 4 + 1] = FileData[Source + 1];
				Dest[X * 4 + 2] = FileData[Source + 2];
				Dest[X * 4 + 3] = 255;
			}
			else
			{
				const uint32 Pixel = ReadBmpU32(FileData, static_cast<int32>(SourceRow + static_cast<int64>(X) * 4));
				Dest[X * 4 + 0] = ExtractBmpMaskChannel(Pixel, BlueMask);
				Dest[X * 4 + 1] = ExtractBmpMaskChannel(Pixel, GreenMask);
				Dest[X * 4 + 2] = ExtractBmpMaskChannel(Pixel, RedMask);
				Dest[X * 4 + 3] = AlphaMask != 0 ? ExtractBmpMaskChannel(Pixel, AlphaMask) : 255;
			}
		}
	}

	return true;
}

static UTexture2D* CreateTextureFromBGRA8(UPackage* Package, const FString& AssetName, const TArray<uint8>& Pixels, int32 Width, int32 Height)
{
	if (!Package || Pixels.Num() != Width * Height * 4)
	{
		return nullptr;
	}

	UTexture2D* Texture = NewObject<UTexture2D>(Package, FName(*AssetName), RF_Public | RF_Standalone);
	if (!Texture)
	{
		return nullptr;
	}

	Texture->Source.Init(Width, Height, 1, 1, TSF_BGRA8, Pixels.GetData());
	Texture->SRGB = true;
	Texture->CompressionSettings = TC_Default;
	Texture->MipGenSettings = TMGS_FromTextureGroup;
	Texture->UpdateResource();
	Texture->PostEditChange();

	return Texture;
}

FString FixMMDName(const FString& InName, const FString& Prefix = TEXT(""))
{
	FString Name = InName;
	Name = Name.Replace(TEXT(" "), TEXT("_"))
		.Replace(TEXT("."), TEXT("_"))
		.Replace(TEXT("-"), TEXT("_"))
		.Replace(TEXT("("), TEXT("_"))
		.Replace(TEXT(")"), TEXT("_"))
		.Replace(TEXT("["), TEXT("_"))
		.Replace(TEXT("]"), TEXT("_"))
		.Replace(TEXT("中"), TEXT("ZH"))
		.Replace(TEXT("文"), TEXT("WEN"))
		.Replace(TEXT("<"), TEXT("_"))
		.Replace(TEXT(">"), TEXT("_"))
		.Replace(TEXT(":"), TEXT("_"))
		.Replace(TEXT("*"), TEXT("_"))
		.Replace(TEXT("?"), TEXT("_"))
		.Replace(TEXT("\""), TEXT("_"))
		.Replace(TEXT("|"), TEXT("_"))
		.Replace(TEXT(","), TEXT("_"))
		.Replace(TEXT("&"), TEXT("_"))
		.Replace(TEXT("!"), TEXT("_"))
		.Replace(TEXT("~"), TEXT("_"))
		.Replace(TEXT("@"), TEXT("_"))
		.Replace(TEXT("#"), TEXT("_"))
		.Replace(TEXT("'"), TEXT("_"));
	while (Name.Contains(TEXT("__"))) Name = Name.Replace(TEXT("__"), TEXT("_"));
	if (!Name.IsEmpty() && !FChar::IsAlpha(Name[0])) Name = Prefix + Name;
	if (Name.IsEmpty()) Name = Prefix + TEXT("Unknown");
	return Name;
}

FString FixAnimAssetName(const FString& InName)
{
	return FixMMDName(InName, TEXT("Anim_"));
}

static FString FixMMDBoneName(const FString& InName)
{
	// 动画数据模型经过 ControlRig；骨架必须使用相同名字，防止压缩时丢失 '+' 等骨骼。
	FString Name = URigHierarchy::GetSanitizedName(FRigName(InName), false).GetName();
	return Name.IsEmpty() || FName(*Name).IsNone() ? TEXT("MMDBone") : Name;
}

static TArray<FString> BuildMMDImportedBoneNames(const PMXDatas& PMXInfo)
{
	TArray<FString> Names;
	TSet<FName> UsedNames;
	UsedNames.Add(TEXT("Root"));
	for (const FPMXBone& Bone : PMXInfo.ModelBones)
	{
		const FString BaseName = FixMMDBoneName(Bone.NameJP.IsEmpty() ? Bone.NameEN : Bone.NameJP);
		FString Name = BaseName;
		int32 Suffix = 1;
		while (UsedNames.Contains(FName(*Name)))
		{
			// 为后缀留空间，使再次经过 ControlRig 的名字仍保持不变。
			const FString SuffixText = FString::Printf(TEXT("_%d"), Suffix++);
			Name = BaseName.Left(UE_RIGHIERARCHY_DEFAULT_MAX_NAME_LENGTH - SuffixText.Len()) + SuffixText;
		}
		UsedNames.Add(FName(*Name));
		Names.Add(MoveTemp(Name));
	}
	return Names;
}

FVector ConvertMMDPositionToUnreal(const FVector& InPos, float Scale)
{
	FVector TempPos(InPos.Z * Scale, InPos.X * Scale, InPos.Y * Scale);
	return FVector(TempPos.Y, -TempPos.X, TempPos.Z);
}

FQuat ConvertMMDQuatToUnreal(const FQuat& InQuat)
{
	const FQuat AxisSwap(InQuat.Z, InQuat.X, InQuat.Y, InQuat.W);
	return FQuat(AxisSwap.Y, -AxisSwap.X, AxisSwap.Z, AxisSwap.W);
}

FString BuildMMDAnimationFolderPath(const FMMDAnimationImportContext& Context)
{
	FString ModelName = TEXT("UnknownModel");
	if (Context.PMXData != nullptr)
	{
		ModelName = !Context.PMXData->ModelNameEN.IsEmpty() ? Context.PMXData->ModelNameEN : Context.PMXData->ModelNameJP;
	}
	if (!Context.SourcePMXFilePath.IsEmpty())
	{
		ModelName = FPaths::GetBaseFilename(Context.SourcePMXFilePath);
	}
	return FString("/Game/MMDModels/") + FixMMDName(ModelName) + TEXT("/Animation");
}

template<typename KeyType, typename NameAccessor>
TArray<TPair<FString, int32>> BuildTrackCounts(const TArray<KeyType>& Keys, NameAccessor&& Accessor)
{
	TMap<FString, int32> Counts;
	for (const KeyType& Key : Keys)
	{
		const FString Name = Accessor(Key);
		int32& Count = Counts.FindOrAdd(Name);
		++Count;
	}

	TArray<TPair<FString, int32>> Result;
	for (const TPair<FString, int32>& Pair : Counts)
	{
		Result.Add(Pair);
	}
	Result.Sort([](const TPair<FString, int32>& A, const TPair<FString, int32>& B)
	{
		return A.Key < B.Key;
	});
	return Result;
}

static FString NormalizeMMDName(const FString& InName)
{
	FString Result;
	Result.Reserve(InName.Len());
	for (TCHAR Ch : InName)
	{
		if (Ch == 0x3000)
		{
			Result.AppendChar(TEXT(' '));
		}
		else if (Ch >= 0xFF01 && Ch <= 0xFF5E)
		{
			const TCHAR HalfWidth = static_cast<TCHAR>(Ch - 0xFEE0);
			Result.AppendChar(FChar::ToLower(HalfWidth));
		}
		else
		{
			Result.AppendChar(FChar::ToLower(Ch));
		}
	}
	Result.TrimStartAndEndInline();
	Result.ReplaceInline(TEXT("ウインク"), TEXT("ウィンク"), ESearchCase::CaseSensitive);
	Result.ReplaceInline(TEXT("ｳｨﾝｸ"), TEXT("ウィンク"), ESearchCase::CaseSensitive);
	return Result;
}

static void GetMMDMorphSynonymCandidates(const FString& SourceName, TArray<FString>& OutCandidates)
{
	OutCandidates.Reset();
	const FString NormalizedSource = NormalizeMMDName(SourceName);
	if (NormalizedSource.IsEmpty())
	{
		return;
	}

	static const TArray<TArray<const TCHAR*>> SynonymGroups = {
		{ TEXT("まばたき"), TEXT("瞬き"), TEXT("blink") },
		{ TEXT("笑い"), TEXT("笑顔"), TEXT("にこり"), TEXT("にっこり"), TEXT("smile") },
		{ TEXT("ウィンク"), TEXT("ウインク"), TEXT("wink") },
		{ TEXT("ウィンク右"), TEXT("ウインク右"), TEXT("wink_r"), TEXT("wink right") },
		{ TEXT("ウィンク2"), TEXT("ウインク2"), TEXT("ウィンク２"), TEXT("ウインク２") },
		{ TEXT("ウィンク2右"), TEXT("ウインク2右"), TEXT("ウィンク２右"), TEXT("ウインク２右") },
		{ TEXT("びっくり"), TEXT("驚き"), TEXT("surprise") },
		{ TEXT("怒り"), TEXT("怒"), TEXT("真面目"), TEXT("anger"), TEXT("serious") },
		{ TEXT("困る"), TEXT("困"), TEXT("困り"), TEXT("sad"), TEXT("trouble") },
		{ TEXT("にやり"), TEXT("ニヤリ"), TEXT("grin") },
		{ TEXT("じと目"), TEXT("ジト目") },
		{ TEXT("なごみ"), TEXT("和み") },
		{ TEXT("あ"), TEXT("a"), TEXT("aa") },
		{ TEXT("い"), TEXT("i"), TEXT("ii") },
		{ TEXT("う"), TEXT("u"), TEXT("uu") },
		{ TEXT("え"), TEXT("e"), TEXT("ee") },
		{ TEXT("お"), TEXT("o"), TEXT("oo") },
		{ TEXT("ワ"), TEXT("わ") }
	};

	for (const TArray<const TCHAR*>& Group : SynonymGroups)
	{
		bool bInGroup = false;
		for (const TCHAR* Term : Group)
		{
			if (NormalizeMMDName(Term) == NormalizedSource)
			{
				bInGroup = true;
				break;
			}
		}
		if (bInGroup)
		{
			for (const TCHAR* Term : Group)
			{
				if (SourceName != Term)
				{
					OutCandidates.AddUnique(Term);
				}
			}
		}
	}
}

// Morph 目标净化名映射缓存：FixMMDName 开销大（20+ 次字符串替换），
// VMD 每条轨迹解析都会遍历全部 morph 目标做净化名比较，缓存后每个网格只净化一次。
// 键为 FixMMDName(目标名) 及 NormalizeMMDName(目标名)，值取首个命中目标（保持与逐目标匹配一致的顺序语义）。
static const TMap<FString, FName>& GetMorphSanitizedNameMap(const USkeletalMesh* SkeletalMesh)
{
	struct FMorphNameCache
	{
		TMap<TWeakObjectPtr<const USkeletalMesh>, TMap<FString, FName>> ByMesh;
	};
	static FMorphNameCache Cache;

	TMap<FString, FName>& Map = Cache.ByMesh.FindOrAdd(SkeletalMesh);
	if (Map.Num() == 0)
	{
		for (UMorphTarget* MorphTarget : SkeletalMesh->GetMorphTargets())
		{
			if (MorphTarget != nullptr)
			{
				const FName TargetName = MorphTarget->GetFName();
				const FString TargetStr = TargetName.ToString();
				const FString NormalizedKey = NormalizeMMDName(TargetStr);
				if (!NormalizedKey.IsEmpty() && !Map.Contains(NormalizedKey))
				{
					Map.Add(NormalizedKey, TargetName);
				}
				const FString Key = FixMMDName(TargetStr);
				if (!Map.Contains(Key))
				{
					Map.Add(Key, TargetName);
				}
			}
		}

		// 顺带清理失效网格缓存，避免长会话下无限增长
		if (Cache.ByMesh.Num() > 8)
		{
			for (auto It = Cache.ByMesh.CreateIterator(); It; ++It)
			{
				if (!It.Key().IsValid())
				{
					It.RemoveCurrent();
				}
			}
		}
	}
	return Map;
}

bool TryResolveMorphTargetName(const USkeletalMesh* SkeletalMesh, const FString& SourceName, FName& OutMorphName)
{
	if (SkeletalMesh == nullptr)
	{
		return false;
	}

	// 精确名优先
	for (UMorphTarget* MorphTarget : SkeletalMesh->GetMorphTargets())
	{
		if (MorphTarget != nullptr && MorphTarget->GetFName().ToString() == SourceName)
		{
			OutMorphName = MorphTarget->GetFName();
			return true;
		}
	}

	// 全半角规范化名与净化名匹配（走缓存映射）
	const TMap<FString, FName>& SanitizedMap = GetMorphSanitizedNameMap(SkeletalMesh);
	if (const FName* FoundNorm = SanitizedMap.Find(NormalizeMMDName(SourceName)))
	{
		OutMorphName = *FoundNorm;
		return true;
	}
	if (const FName* Found = SanitizedMap.Find(FixMMDName(SourceName)))
	{
		OutMorphName = *Found;
		return true;
	}

	return false;
}

const FPMXMorph* FindPMXMorphByName(const PMXDatas* PMXData, const FString& SourceName, int32* OutMorphIndex = nullptr)
{
	if (PMXData == nullptr)
	{
		return nullptr;
	}

	const FString NormalizedSource = NormalizeMMDName(SourceName);
	const FString FixedSource = FixMMDName(SourceName);
	for (int32 MorphIndex = 0; MorphIndex < PMXData->ModelMorphs.Num(); ++MorphIndex)
	{
		const FPMXMorph& Morph = PMXData->ModelMorphs[MorphIndex];
		const bool bNameMatches =
			Morph.NameJP == SourceName ||
			Morph.NameEN == SourceName ||
			(!NormalizedSource.IsEmpty() && (NormalizeMMDName(Morph.NameJP) == NormalizedSource || NormalizeMMDName(Morph.NameEN) == NormalizedSource)) ||
			FixMMDName(Morph.NameJP) == FixedSource ||
			FixMMDName(Morph.NameEN) == FixedSource;
		if (bNameMatches)
		{
			if (OutMorphIndex != nullptr)
			{
				*OutMorphIndex = MorphIndex;
			}
			return &Morph;
		}
	}

	return nullptr;
}

static const FMMDModelMorphData* FindModelDataMorphByName(const UMMDModelDataAsset* ModelDataAsset, const FString& SourceName, int32* OutMorphIndex = nullptr)
{
	if (ModelDataAsset == nullptr || ModelDataAsset->Morphs.Num() == 0)
	{
		return nullptr;
	}

	const FString NormalizedSource = NormalizeMMDName(SourceName);
	const FString FixedSource = FixMMDName(SourceName);
	for (int32 MorphIndex = 0; MorphIndex < ModelDataAsset->Morphs.Num(); ++MorphIndex)
	{
		const FMMDModelMorphData& Morph = ModelDataAsset->Morphs[MorphIndex];
		const bool bNameMatches =
			Morph.NameJP == SourceName ||
			Morph.NameEN == SourceName ||
			(!NormalizedSource.IsEmpty() && (NormalizeMMDName(Morph.NameJP) == NormalizedSource || NormalizeMMDName(Morph.NameEN) == NormalizedSource)) ||
			FixMMDName(Morph.NameJP) == FixedSource ||
			FixMMDName(Morph.NameEN) == FixedSource;
		if (bNameMatches)
		{
			if (OutMorphIndex != nullptr)
			{
				*OutMorphIndex = MorphIndex;
			}
			return &Morph;
		}
	}

	return nullptr;
}

struct FMMDMorphTargetContribution
{
	FName TargetMorphName = NAME_None;
	float WeightScale = 1.0f;
};

void AddMorphTargetContribution(TArray<FMMDMorphTargetContribution>& Contributions, FName TargetMorphName, float WeightScale)
{
	if (TargetMorphName == NAME_None || FMath::IsNearlyZero(WeightScale))
	{
		return;
	}

	for (FMMDMorphTargetContribution& Contribution : Contributions)
	{
		if (Contribution.TargetMorphName == TargetMorphName)
		{
			Contribution.WeightScale += WeightScale;
			return;
		}
	}

	FMMDMorphTargetContribution NewContribution;
	NewContribution.TargetMorphName = TargetMorphName;
	NewContribution.WeightScale = WeightScale;
	Contributions.Add(NewContribution);
}

void ResolvePMXMorphContributionsRecursive(
	const USkeletalMesh* SkeletalMesh,
	const PMXDatas* PMXData,
	int32 MorphIndex,
	float WeightScale,
	TSet<int32>& VisitingMorphs,
	TArray<FMMDMorphTargetContribution>& OutContributions)
{
	if (SkeletalMesh == nullptr || PMXData == nullptr || !PMXData->ModelMorphs.IsValidIndex(MorphIndex) || FMath::IsNearlyZero(WeightScale))
	{
		return;
	}

	if (VisitingMorphs.Contains(MorphIndex))
	{
		return;
	}
	VisitingMorphs.Add(MorphIndex);

	const FPMXMorph& Morph = PMXData->ModelMorphs[MorphIndex];
	const FString PreferredName = !Morph.NameJP.IsEmpty() ? Morph.NameJP : Morph.NameEN;
	if (Morph.MorphType == 1)
	{
		FName TargetMorphName = NAME_None;
		if (TryResolveMorphTargetName(SkeletalMesh, PreferredName, TargetMorphName))
		{
			AddMorphTargetContribution(OutContributions, TargetMorphName, WeightScale);
		}
	}
	else if (Morph.MorphType == 0)
	{
		for (const FPMXMorphGroup& Group : Morph.Groups)
		{
			ResolvePMXMorphContributionsRecursive(SkeletalMesh, PMXData, Group.MorphIndex, WeightScale * Group.Weight, VisitingMorphs, OutContributions);
		}
	}
	else if (Morph.MorphType == 9)
	{
		for (const FPMXMorphFlip& Flip : Morph.Flips)
		{
			ResolvePMXMorphContributionsRecursive(SkeletalMesh, PMXData, Flip.MorphIndex, WeightScale * Flip.Weight, VisitingMorphs, OutContributions);
		}
	}

	VisitingMorphs.Remove(MorphIndex);
}

static void ResolveModelDataMorphContributionsRecursive(
	const USkeletalMesh* SkeletalMesh,
	const UMMDModelDataAsset* ModelDataAsset,
	int32 MorphIndex,
	float WeightScale,
	TSet<int32>& VisitingMorphs,
	TArray<FMMDMorphTargetContribution>& OutContributions)
{
	if (SkeletalMesh == nullptr || ModelDataAsset == nullptr || !ModelDataAsset->Morphs.IsValidIndex(MorphIndex) || FMath::IsNearlyZero(WeightScale))
	{
		return;
	}

	if (VisitingMorphs.Contains(MorphIndex))
	{
		return;
	}
	VisitingMorphs.Add(MorphIndex);

	const FMMDModelMorphData& Morph = ModelDataAsset->Morphs[MorphIndex];
	const FString PreferredName = !Morph.NameJP.IsEmpty() ? Morph.NameJP : Morph.NameEN;
	if (Morph.MorphType == 1)
	{
		FName TargetMorphName = NAME_None;
		if (TryResolveMorphTargetName(SkeletalMesh, PreferredName, TargetMorphName))
		{
			AddMorphTargetContribution(OutContributions, TargetMorphName, WeightScale);
		}
	}
	else if (Morph.MorphType == 0 || Morph.MorphType == 9)
	{
		for (const FMMDModelMorphChildData& Child : Morph.Children)
		{
			ResolveModelDataMorphContributionsRecursive(SkeletalMesh, ModelDataAsset, Child.MorphIndex, WeightScale * Child.Weight, VisitingMorphs, OutContributions);
		}
	}

	VisitingMorphs.Remove(MorphIndex);
}

static TArray<FMMDMorphTargetContribution> ResolveSingleMorphNameContributions(
	const USkeletalMesh* SkeletalMesh,
	const PMXDatas* PMXData,
	const UMMDModelDataAsset* ModelDataAsset,
	const FString& CandidateName)
{
	TArray<FMMDMorphTargetContribution> Contributions;

	FName DirectMorphName = NAME_None;
	if (TryResolveMorphTargetName(SkeletalMesh, CandidateName, DirectMorphName))
	{
		AddMorphTargetContribution(Contributions, DirectMorphName, 1.0f);
		return Contributions;
	}

	int32 PMXMorphIndex = INDEX_NONE;
	if (FindPMXMorphByName(PMXData, CandidateName, &PMXMorphIndex) != nullptr)
	{
		TSet<int32> VisitingMorphs;
		ResolvePMXMorphContributionsRecursive(SkeletalMesh, PMXData, PMXMorphIndex, 1.0f, VisitingMorphs, Contributions);
		if (Contributions.Num() > 0)
		{
			return Contributions;
		}
	}

	int32 ModelDataMorphIndex = INDEX_NONE;
	if (FindModelDataMorphByName(ModelDataAsset, CandidateName, &ModelDataMorphIndex) != nullptr)
	{
		TSet<int32> VisitingMorphs;
		ResolveModelDataMorphContributionsRecursive(SkeletalMesh, ModelDataAsset, ModelDataMorphIndex, 1.0f, VisitingMorphs, Contributions);
	}

	return Contributions;
}

TArray<FMMDMorphTargetContribution> ResolveMorphTargetContributions(const USkeletalMesh* SkeletalMesh, const PMXDatas* PMXData, const FString& SourceName, const UMMDModelDataAsset* InModelDataAsset = nullptr)
{
	const UMMDModelDataAsset* ModelDataAsset = InModelDataAsset;
	if (ModelDataAsset == nullptr && SkeletalMesh != nullptr)
	{
		if (const UMMDSkeletalMeshUserData* UserData = const_cast<USkeletalMesh*>(SkeletalMesh)->GetAssetUserData<UMMDSkeletalMeshUserData>())
		{
			ModelDataAsset = UserData->ModelDataAsset;
		}
	}

	TArray<FMMDMorphTargetContribution> Contributions = ResolveSingleMorphNameContributions(SkeletalMesh, PMXData, ModelDataAsset, SourceName);
	if (Contributions.Num() > 0)
	{
		return Contributions;
	}

	TArray<FString> SynonymCandidates;
	GetMMDMorphSynonymCandidates(SourceName, SynonymCandidates);
	for (const FString& Candidate : SynonymCandidates)
	{
		Contributions = ResolveSingleMorphNameContributions(SkeletalMesh, PMXData, ModelDataAsset, Candidate);
		if (Contributions.Num() > 0)
		{
			return Contributions;
		}
	}

	return Contributions;
}

template<typename TReportArray>
void AppendUniqueMessage(TReportArray& Messages, const FString& Message)
{
	Messages.AddUnique(Message);
}

struct FResolvedVMDBoneKey
{
	int32 Frame = 0;
	FVector Position = FVector::ZeroVector;
	FQuat Rotation = FQuat::Identity;
	uint8 Interpolation[64] = {};
};

struct FVMDWrittenTrackDiagnostic
{
	FName BoneName = NAME_None;
	int32 SourceKeyCount = 0;
	float MaxTranslationDelta = 0.0f;
	float MaxRotationDeltaDegrees = 0.0f;
	bool bSetKeysSucceeded = false;
};

struct FVMDMorphCurveDiagnostic
{
	FName MorphName = NAME_None;
	int32 SourceKeyCount = 0;
	bool bSetKeysSucceeded = false;
};

struct FMMDIKDebugLog
{
	int32 Remaining = 96;
	int32 Suppressed = 0;

	void Log(const FString& Message)
	{
		if (Remaining > 0)
		{
			UE_LOG(LogTemp, Verbose, TEXT("[MMD IK Debugger] %s"), *Message);
			--Remaining;
		}
		else
		{
			++Suppressed;
		}
	}

	void LogAlways(const FString& Message)
	{
		UE_LOG(LogTemp, Verbose, TEXT("[MMD IK Debugger] %s"), *Message);
	}

	void FlushSuppressed()
	{
		if (Suppressed > 0)
		{
			UE_LOG(LogTemp, Verbose, TEXT("[MMD IK Debugger] Suppressed %d additional messages."), Suppressed);
		}
	}
};

enum class EVMDInterpolationChannel : uint8
{
	PositionX = 0,
	PositionY = 1,
	PositionZ = 2,
	Rotation = 3
};

struct FMMDIKBakeChain
{
	struct FLink
	{
		int32 BoneIndex = INDEX_NONE;
		bool bHasLimit = false;
		FVector LowerLimitDegrees = FVector::ZeroVector;
		FVector UpperLimitDegrees = FVector::ZeroVector;
	};

	FName IKBoneName = NAME_None;
	FName TargetBoneName = NAME_None;
	int32 PMXBoneIndex = INDEX_NONE;
	int32 IKBoneIndex = INDEX_NONE;
	int32 TargetBoneIndex = INDEX_NONE;
	TArray<FLink> Links;
	int32 PMXLoopCount = 0;
	int32 IterationCount = 0;
	float AngleLimitRadians = PI;
	FString InvalidReason;
};

struct FMMDPMXRuntimeBone
{
	int32 PMXBoneIndex = INDEX_NONE;
	int32 SkeletonBoneIndex = INDEX_NONE;
	int32 InheritParentSkeletonBoneIndex = INDEX_NONE;
	int32 DeformLayer = 0;
	bool bInheritRotation = false;
	bool bInheritTranslation = false;
	float InheritInfluence = 0.0f;
	bool bHasIK = false;
};

struct FMMDPMXSpaceRuntimeBone
{
	int32 PMXBoneIndex = INDEX_NONE;
	int32 InheritParentPMXBoneIndex = INDEX_NONE;
	int32 DeformLayer = 0;
	bool bInheritRotation = false;
	bool bInheritTranslation = false;
	float InheritInfluence = 0.0f;
	bool bHasIK = false;
};

struct FMMDPMXSpaceIKChain
{
	struct FLink
	{
		int32 PMXBoneIndex = INDEX_NONE;
		bool bHasLimit = false;
		FVector LowerLimitRadians = FVector::ZeroVector;
		FVector UpperLimitRadians = FVector::ZeroVector;
	};

	int32 PMXBoneIndex = INDEX_NONE;
	int32 TargetPMXBoneIndex = INDEX_NONE;
	TArray<FLink> Links;
	int32 IterationCount = 0;
	float AngleLimitRadians = PI;
};

struct FMMDBoneSpaceConverter
{
	FName BoneName = NAME_None;
	bool bUsesPMXLocalAxis = false;
	FVector PMXAxisX = FVector::ForwardVector;
	FVector PMXAxisY = FVector::RightVector;
	FVector PMXAxisZ = FVector::UpVector;

	FVector ConvertPosition(const FVector& MMDPosition, float Scale) const
	{
		return ConvertMMDPositionToUnreal(MMDPosition, Scale);
	}

	FQuat ConvertRotation(const FQuat& MMDRotation) const
	{
		return ConvertMMDQuatToUnreal(MMDRotation).GetNormalized();
	}
};

static float EvaluateUnitCubicBezier(float T, float Control1, float Control2)
{
	const float InvT = 1.0f - T;
	return (3.0f * InvT * InvT * T * Control1)
		+ (3.0f * InvT * T * T * Control2)
		+ (T * T * T);
}

static float EvaluateVMDBezierAlpha(const uint8 Interpolation[64], EVMDInterpolationChannel Channel, float LinearAlpha)
{
	LinearAlpha = FMath::Clamp(LinearAlpha, 0.0f, 1.0f);
	const int32 ChannelIndex = static_cast<int32>(Channel);
	const float X1 = FMath::Clamp(static_cast<float>(Interpolation[ChannelIndex]) / 127.0f, 0.0f, 1.0f);
	const float Y1 = FMath::Clamp(static_cast<float>(Interpolation[ChannelIndex + 4]) / 127.0f, 0.0f, 1.0f);
	const float X2 = FMath::Clamp(static_cast<float>(Interpolation[ChannelIndex + 8]) / 127.0f, 0.0f, 1.0f);
	const float Y2 = FMath::Clamp(static_cast<float>(Interpolation[ChannelIndex + 12]) / 127.0f, 0.0f, 1.0f);

	float Low = 0.0f;
	float High = 1.0f;
	float Param = LinearAlpha;
	for (int32 Iteration = 0; Iteration < 12; ++Iteration)
	{
		Param = (Low + High) * 0.5f;
		const float X = EvaluateUnitCubicBezier(Param, X1, X2);
		if (X < LinearAlpha)
		{
			Low = Param;
		}
		else
		{
			High = Param;
		}
	}

	return FMath::Clamp(EvaluateUnitCubicBezier(Param, Y1, Y2), 0.0f, 1.0f);
}

static float GetQuatDeltaDegrees(const FQuat& A, const FQuat& B)
{
	const float Dot = FMath::Clamp(static_cast<float>(FMath::Abs(A.GetNormalized() | B.GetNormalized())), 0.0f, 1.0f);
	return FMath::RadiansToDegrees(2.0f * FMath::Acos(Dot));
}

static void ApplyResolvedVMDKeyToRawTransform(const FResolvedVMDBoneKey& Key, FVector& OutMMDPosition, FQuat& OutMMDRotation)
{
	OutMMDPosition = Key.Position;
	OutMMDRotation = Key.Rotation.GetNormalized();
}

static void SampleResolvedVMDTrackAtFrame(const TArray<FResolvedVMDBoneKey>& Keys, int32 FrameIndex, FVector& OutMMDPosition, FQuat& OutMMDRotation)
{
	if (Keys.Num() == 0)
	{
		OutMMDPosition = FVector::ZeroVector;
		OutMMDRotation = FQuat::Identity;
		return;
	}

	// 二分查找首个 Frame > FrameIndex 的关键帧（VMD 关键帧按帧号升序存储）
	const int32 NextIndex = static_cast<int32>(Algo::UpperBoundBy(Keys, FrameIndex, [](const FResolvedVMDBoneKey& K) { return K.Frame; }));

	if (NextIndex > 0 && Keys[NextIndex - 1].Frame == FrameIndex)
	{
		ApplyResolvedVMDKeyToRawTransform(Keys[NextIndex - 1], OutMMDPosition, OutMMDRotation);
		return;
	}
	if (NextIndex == 0)
	{
		OutMMDPosition = FVector::ZeroVector;
		OutMMDRotation = FQuat::Identity;
		return;
	}
	if (NextIndex >= Keys.Num())
	{
		ApplyResolvedVMDKeyToRawTransform(Keys.Last(), OutMMDPosition, OutMMDRotation);
		return;
	}

	const FResolvedVMDBoneKey& PreviousKey = Keys[NextIndex - 1];
	const FResolvedVMDBoneKey& NextKey = Keys[NextIndex];
	const int32 FrameDelta = NextKey.Frame - PreviousKey.Frame;
	if (FrameDelta <= 0)
	{
		ApplyResolvedVMDKeyToRawTransform(PreviousKey, OutMMDPosition, OutMMDRotation);
		return;
	}

	const float LinearAlpha = static_cast<float>(FrameIndex - PreviousKey.Frame) / static_cast<float>(FrameDelta);
	const FVector InterpolatedPosition(
		FMath::Lerp(PreviousKey.Position.X, NextKey.Position.X, EvaluateVMDBezierAlpha(NextKey.Interpolation, EVMDInterpolationChannel::PositionX, LinearAlpha)),
		FMath::Lerp(PreviousKey.Position.Y, NextKey.Position.Y, EvaluateVMDBezierAlpha(NextKey.Interpolation, EVMDInterpolationChannel::PositionY, LinearAlpha)),
		FMath::Lerp(PreviousKey.Position.Z, NextKey.Position.Z, EvaluateVMDBezierAlpha(NextKey.Interpolation, EVMDInterpolationChannel::PositionZ, LinearAlpha)));
	const FQuat InterpolatedRotation = FQuat::Slerp(
		PreviousKey.Rotation,
		NextKey.Rotation,
		EvaluateVMDBezierAlpha(NextKey.Interpolation, EVMDInterpolationChannel::Rotation, LinearAlpha)).GetNormalized();

	OutMMDPosition = InterpolatedPosition;
	OutMMDRotation = InterpolatedRotation;
}

static int32 FindBoneInRefSkeletonSkippingImportRoot(const FReferenceSkeleton& RefSkeleton, const FString& BoneName)
{
	const int32 StartIndex = RefSkeleton.GetNum() > 0 && RefSkeleton.GetBoneName(0) == TEXT("Root") ? 1 : 0;
	const FName ExactName(*BoneName);
	for (int32 BoneIndex = StartIndex; BoneIndex < RefSkeleton.GetNum(); ++BoneIndex)
	{
		if (RefSkeleton.GetBoneName(BoneIndex) == ExactName)
		{
			return BoneIndex;
		}
	}
	const FName RigName(*FixMMDBoneName(BoneName));
	for (int32 BoneIndex = StartIndex; BoneIndex < RefSkeleton.GetNum(); ++BoneIndex)
	{
		if (RefSkeleton.GetBoneName(BoneIndex) == RigName) return BoneIndex;
	}

	const FString NormalizedName = NormalizeMMDName(BoneName);
	if (!NormalizedName.IsEmpty())
	{
		for (int32 BoneIndex = StartIndex; BoneIndex < RefSkeleton.GetNum(); ++BoneIndex)
		{
			if (NormalizeMMDName(RefSkeleton.GetBoneName(BoneIndex).ToString()) == NormalizedName)
			{
				return BoneIndex;
			}
		}
	}

	const FString SanitizedName = FixMMDName(BoneName);
	for (int32 BoneIndex = StartIndex; BoneIndex < RefSkeleton.GetNum(); ++BoneIndex)
	{
		if (FixMMDName(RefSkeleton.GetBoneName(BoneIndex).ToString()) == SanitizedName)
		{
			return BoneIndex;
		}
	}
	return INDEX_NONE;
}

static int32 FindPMXBoneInRefSkeleton(const FReferenceSkeleton& RefSkeleton, const FPMXBone& Bone, int32 PMXBoneIndex)
{
	const int32 ExpectedSkeletonIndex = PMXBoneIndex + 1;
	if (RefSkeleton.GetNum() > 0
		&& RefSkeleton.GetBoneName(0) == TEXT("Root")
		&& ExpectedSkeletonIndex < RefSkeleton.GetNum())
	{
		const FString ExpectedBoneName = RefSkeleton.GetBoneName(ExpectedSkeletonIndex).ToString();
		if (ExpectedBoneName == Bone.NameJP || FixMMDName(ExpectedBoneName) == FixMMDName(Bone.NameJP))
		{
			return ExpectedSkeletonIndex;
		}
		if (!Bone.NameEN.IsEmpty() && (ExpectedBoneName == Bone.NameEN || FixMMDName(ExpectedBoneName) == FixMMDName(Bone.NameEN)))
		{
			return ExpectedSkeletonIndex;
		}
	}

	int32 BoneIndex = FindBoneInRefSkeletonSkippingImportRoot(RefSkeleton, Bone.NameJP);
	if (BoneIndex != INDEX_NONE)
	{
		return BoneIndex;
	}
	if (!Bone.NameEN.IsEmpty())
	{
		BoneIndex = FindBoneInRefSkeletonSkippingImportRoot(RefSkeleton, Bone.NameEN);
	}
	return BoneIndex;
}

static TArray<int32> BuildPMXToSkeletonBoneMap(const PMXDatas* PMXData, const FReferenceSkeleton& RefSkeleton)
{
	TArray<int32> PMXToSkeleton;
	if (PMXData == nullptr)
	{
		return PMXToSkeleton;
	}

	// 预构建参考骨骼的净化名→索引映射（FixMMDName 开销大，只做一次）
	TMap<FString, int32> SanitizedNameMap;
	SanitizedNameMap.Reserve(RefSkeleton.GetNum());
	for (int32 i = 0; i < RefSkeleton.GetNum(); ++i)
	{
		SanitizedNameMap.Add(FixMMDName(RefSkeleton.GetBoneName(i).ToString()), i);
	}

	PMXToSkeleton.SetNum(PMXData->ModelBones.Num());
	const TArray<FString> ImportedNames = BuildMMDImportedBoneNames(*PMXData);
	for (int32 PMXBoneIndex = 0; PMXBoneIndex < PMXData->ModelBones.Num(); ++PMXBoneIndex)
	{
		const FPMXBone& PMXBone = PMXData->ModelBones[PMXBoneIndex];

		// 旧导入保留原名；必须先按原名和位置匹配，避免 '+A' 错配成旧资产的 '_A'。
		const int32 ExpectedSkeletonIndex = PMXBoneIndex + 1;
		if (ExpectedSkeletonIndex < RefSkeleton.GetNum()
			&& RefSkeleton.GetBoneName(ExpectedSkeletonIndex).ToString() == PMXBone.NameJP)
		{
			PMXToSkeleton[PMXBoneIndex] = ExpectedSkeletonIndex;
			continue;
		}
		const int32 ImportedBoneIndex = RefSkeleton.FindBoneIndex(FName(*ImportedNames[PMXBoneIndex]));
		if (ImportedBoneIndex != INDEX_NONE)
		{
			PMXToSkeleton[PMXBoneIndex] = ImportedBoneIndex;
			continue;
		}

		// 净化名查找（O(1)）
		FString SanitizedJP = FixMMDName(PMXBone.NameJP);
		if (const int32* Found = SanitizedNameMap.Find(SanitizedJP))
		{
			PMXToSkeleton[PMXBoneIndex] = *Found;
			continue;
		}
		if (!PMXBone.NameEN.IsEmpty())
		{
			FString SanitizedEN = FixMMDName(PMXBone.NameEN);
			if (const int32* Found = SanitizedNameMap.Find(SanitizedEN))
			{
				PMXToSkeleton[PMXBoneIndex] = *Found;
				continue;
			}
		}

		PMXToSkeleton[PMXBoneIndex] = FindBoneInRefSkeletonSkippingImportRoot(RefSkeleton, PMXBone.NameJP);
	}
	return PMXToSkeleton;
}

static FVector GetSafePMXLocalAxis(const FVector& Axis, const FVector& Fallback)
{
	const float SizeSquared = Axis.SizeSquared();
	return SizeSquared > KINDA_SMALL_NUMBER ? Axis * FMath::InvSqrt(SizeSquared) : Fallback;
}

static TMap<FName, FMMDBoneSpaceConverter> BuildVMDToUEBoneConverters(
	const PMXDatas* PMXData,
	const FReferenceSkeleton& RefSkeleton,
	const TArray<int32>& PMXToSkeleton,
	FMMDIKDebugLog* DebugLog)
{
	TMap<FName, FMMDBoneSpaceConverter> Converters;
	if (PMXData == nullptr)
	{
		return Converters;
	}

	for (int32 PMXBoneIndex = 0; PMXBoneIndex < PMXData->ModelBones.Num(); ++PMXBoneIndex)
	{
		if (!PMXToSkeleton.IsValidIndex(PMXBoneIndex) || PMXToSkeleton[PMXBoneIndex] == INDEX_NONE)
		{
			continue;
		}

		const FPMXBone& PMXBone = PMXData->ModelBones[PMXBoneIndex];
		FMMDBoneSpaceConverter Converter;
		Converter.BoneName = RefSkeleton.GetBoneName(PMXToSkeleton[PMXBoneIndex]);
		Converter.bUsesPMXLocalAxis = (PMXBone.Flags & 0x0800) != 0;
		if (Converter.bUsesPMXLocalAxis)
		{
			Converter.PMXAxisX = GetSafePMXLocalAxis(PMXBone.LocalAxisX, FVector::ForwardVector);
			Converter.PMXAxisZ = GetSafePMXLocalAxis(PMXBone.LocalAxisZ, FVector::UpVector);
			Converter.PMXAxisY = GetSafePMXLocalAxis(FVector::CrossProduct(Converter.PMXAxisZ, Converter.PMXAxisX), FVector::RightVector);
			Converter.PMXAxisZ = GetSafePMXLocalAxis(FVector::CrossProduct(Converter.PMXAxisX, Converter.PMXAxisY), Converter.PMXAxisZ);
		}

		Converters.Add(Converter.BoneName, Converter);
	}

	return Converters;
}

static void PopulateMMDModelDataAsset(UMMDModelDataAsset* ModelDataAsset, const PMXDatas& PMXInfo, const FReferenceSkeleton& RefSkeleton, const FString& PMXFilePath)
{
	if (ModelDataAsset == nullptr)
	{
		return;
	}

	ModelDataAsset->ModelId = FixMMDName(FPaths::GetBaseFilename(PMXFilePath));
	ModelDataAsset->ModelNameJP = PMXInfo.ModelNameJP;
	ModelDataAsset->ModelNameEN = PMXInfo.ModelNameEN;
	BuildMMDPhysicsData(PMXInfo, ModelDataAsset->Rigids, ModelDataAsset->Joints);
	ModelDataAsset->SourcePMXFilePath = PMXFilePath;
	ModelDataAsset->Bones.Reset(PMXInfo.ModelBones.Num());
	const TArray<int32> PMXToSkeleton = BuildPMXToSkeletonBoneMap(&PMXInfo, RefSkeleton);

	for (int32 PMXBoneIndex = 0; PMXBoneIndex < PMXInfo.ModelBones.Num(); ++PMXBoneIndex)
	{
		const FPMXBone& PMXBone = PMXInfo.ModelBones[PMXBoneIndex];
		FMMDModelBoneData& BoneData = ModelDataAsset->Bones.AddDefaulted_GetRef();
		BoneData.NameJP = PMXBone.NameJP;
		BoneData.NameEN = PMXBone.NameEN;
		BoneData.ParentBoneIndex = PMXBone.ParentBoneIndex;
		BoneData.Position = PMXBone.Position;
		BoneData.DeformLayer = PMXBone.DeformLayer;
		BoneData.Flags = static_cast<int32>(PMXBone.Flags);
		BoneData.InheritParentIndex = PMXBone.InheritParentIndex;
		BoneData.InheritInfluence = PMXBone.InheritInfluence;
		BoneData.FixedAxis = PMXBone.Axis;
		BoneData.LocalAxisX = PMXBone.LocalAxisX;
		BoneData.LocalAxisZ = PMXBone.LocalAxisZ;
		BoneData.IKTargetBoneIndex = PMXBone.IKTargetBoneIndex;
		BoneData.IKLoopCount = PMXBone.IKLoopCount;
		BoneData.IKLimitAngle = PMXBone.IKLimitAngle;
		BoneData.UEBoneIndex = PMXToSkeleton[PMXBoneIndex];
		BoneData.UEBoneName = BoneData.UEBoneIndex != INDEX_NONE ? RefSkeleton.GetBoneName(BoneData.UEBoneIndex) : NAME_None;

		BoneData.IKLinks.Reserve(PMXBone.IKLinks.Num());
		for (const FPMXIKLink& PMXLink : PMXBone.IKLinks)
		{
			FMMDModelIKLinkData& LinkData = BoneData.IKLinks.AddDefaulted_GetRef();
			LinkData.LinkBoneIndex = PMXLink.LinkBoneIndex;
			LinkData.bHasLimit = PMXLink.HasLimit != 0;
			LinkData.LowerLimit = PMXLink.LowerLimit;
			LinkData.UpperLimit = PMXLink.UpperLimit;
		}
	}

	ModelDataAsset->Morphs.Reset(PMXInfo.ModelMorphs.Num());
	for (const FPMXMorph& PMXMorph : PMXInfo.ModelMorphs)
	{
		FMMDModelMorphData& MorphData = ModelDataAsset->Morphs.AddDefaulted_GetRef();
		MorphData.NameJP = PMXMorph.NameJP;
		MorphData.NameEN = PMXMorph.NameEN;
		MorphData.Panel = PMXMorph.Panel;
		MorphData.MorphType = PMXMorph.MorphType;
		if (PMXMorph.MorphType == 0)
		{
			MorphData.Children.Reserve(PMXMorph.Groups.Num());
			for (const FPMXMorphGroup& Group : PMXMorph.Groups)
			{
				FMMDModelMorphChildData& Child = MorphData.Children.AddDefaulted_GetRef();
				Child.MorphIndex = Group.MorphIndex;
				Child.Weight = Group.Weight;
			}
		}
		else if (PMXMorph.MorphType == 9)
		{
			MorphData.Children.Reserve(PMXMorph.Flips.Num());
			for (const FPMXMorphFlip& Flip : PMXMorph.Flips)
			{
				FMMDModelMorphChildData& Child = MorphData.Children.AddDefaulted_GetRef();
				Child.MorphIndex = Flip.MorphIndex;
				Child.Weight = Flip.Weight;
			}
		}
	}
}

static UMMDModelDataAsset* CreateMMDModelDataAssetForMesh(USkeletalMesh* SkeletalMesh, const PMXDatas& PMXInfo, const FReferenceSkeleton& RefSkeleton, const FString& BasePath, const FString& CleanAssetName, const FString& PMXFilePath)
{
#if WITH_EDITOR
	if (SkeletalMesh == nullptr)
	{
		return nullptr;
	}

	const FString DataPath = BasePath + TEXT("Data/");
	const FString AssetName = CleanAssetName + TEXT("_MMDModelData");
	const FString PackageName = DataPath + AssetName;
	UPackage* Package = CreatePackage(*PackageName);
	if (Package == nullptr)
	{
		UE_LOG(LogTemp, Warning, TEXT("MMDModelData: Failed to create package: %s"), *PackageName);
		return nullptr;
	}

	// 重试导入时复用旧 DataAsset，避免同一个 Package 内产生同名导出对象。
	Package->FullyLoad();
	UMMDModelDataAsset* ModelDataAsset = FindObject<UMMDModelDataAsset>(Package, *AssetName);
	const bool bCreatedNewAsset = ModelDataAsset == nullptr;
	if (bCreatedNewAsset)
	{
		ModelDataAsset = NewObject<UMMDModelDataAsset>(
			Package, *AssetName, RF_Public | RF_Standalone | RF_Transactional);
	}
	if (ModelDataAsset == nullptr)
	{
		UE_LOG(LogTemp, Warning, TEXT("MMDModelData: Failed to create asset: %s"), *AssetName);
		return nullptr;
	}

	ModelDataAsset->Modify();
	PopulateMMDModelDataAsset(ModelDataAsset, PMXInfo, RefSkeleton, PMXFilePath);
	ModelDataAsset->MarkPackageDirty();
	if (bCreatedNewAsset)
	{
		FAssetRegistryModule::AssetCreated(ModelDataAsset);
	}

	UMMDSkeletalMeshUserData* UserData = SkeletalMesh->GetAssetUserData<UMMDSkeletalMeshUserData>();
	if (UserData == nullptr)
	{
		UserData = NewObject<UMMDSkeletalMeshUserData>(
			SkeletalMesh, UMMDSkeletalMeshUserData::StaticClass(), NAME_None, RF_Public | RF_Transactional);
		SkeletalMesh->AddAssetUserData(UserData);
	}
	UserData->Modify();
	UserData->ModelDataAsset = ModelDataAsset;
	SkeletalMesh->MarkPackageDirty();

	return ModelDataAsset;
#else
	return nullptr;
#endif
}

#if WITH_EDITOR
static bool SaveMMDGeneratedAsset(UObject* Asset, const TCHAR* AssetLabel)
{
	if (Asset == nullptr)
	{
		return false;
	}

	UPackage* Package = Asset->GetOutermost();
	if (Package == nullptr)
	{
		return false;
	}

	const FString FilePath = FPackageName::LongPackageNameToFilename(
		Package->GetName(), FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_None;
	SaveArgs.Error = GError;
	SaveArgs.bWarnOfLongFilename = false;
	const bool bSaved = UPackage::SavePackage(Package, Asset, *FilePath, SaveArgs);
	if (!bSaved)
	{
		UE_LOG(LogTemp, Warning, TEXT("MMD import: failed to save %s: %s"), AssetLabel, *FilePath);
	}
	return bSaved;
}

static bool CreateMMDOutlineMaterialsForMesh(USkeletalMesh* Mesh, const PMXDatas& PMXInfo, const FString& BasePath)
{
	UMMDSkeletalMeshUserData* UserData = Mesh ? Mesh->GetAssetUserData<UMMDSkeletalMeshUserData>() : nullptr;
	if (UserData == nullptr) return false;
	UserData->Modify();
	UserData->OutlineMaterials.Reset();
	UserData->OutlineMaterials.SetNum(Mesh->GetMaterials().Num());
	UMaterial* Parent = nullptr;
	bool Success = true;
	for (int32 Index = 0; Index < PMXInfo.ModelMaterials.Num(); ++Index)
	{
		if (!UserData->OutlineMaterials.IsValidIndex(Index)) break;
		const FPMXMaterial& Material = PMXInfo.ModelMaterials[Index];
		const FVector4& Color = Material.EdgeColor;
		if ((Material.DrawFlags & 0x10) == 0 || !FMath::IsFinite(Material.EdgeSize) || Material.EdgeSize <= 0
			|| !FMath::IsFinite(Color.X) || !FMath::IsFinite(Color.Y) || !FMath::IsFinite(Color.Z)
			|| !FMath::IsFinite(Color.W) || Color.W <= 0) continue;
		if (Parent == nullptr) Parent = GetOrCreateMMDOutlineMaterial();
		if (Parent == nullptr) return false;
		const FString Name = FString::Printf(TEXT("MI_Outline_%d"), Index);
		UPackage* Package = CreatePackage(*(BasePath + TEXT("Materials/Outline/") + Name));
		if (Package == nullptr) { Success = false; continue; }
		Package->FullyLoad();
		UMaterialInstanceConstant* Instance = CreateMMDOutlineMaterialInstance(Package, *Name, Parent,
			FLinearColor(Color.X, Color.Y, Color.Z, Color.W), Material.EdgeSize);
		if (Instance == nullptr) { Success = false; continue; }
		UserData->OutlineMaterials[Index] = Instance;
		Success &= SaveMMDGeneratedAsset(Instance, TEXT("OutlineMaterial"));
	}
	Mesh->MarkPackageDirty();
	return Success;
}
#endif

static UMMDModelDataAsset* FindMMDModelDataAsset(USkeletalMesh* SkeletalMesh)
{
	if (SkeletalMesh == nullptr)
	{
		return nullptr;
	}

	if (const UMMDSkeletalMeshUserData* UserData = SkeletalMesh->GetAssetUserData<UMMDSkeletalMeshUserData>())
	{
		return UserData->ModelDataAsset;
	}
	return nullptr;
}

static TArray<FMMDPMXRuntimeBone> BuildMMDPMXRuntimeBones(const PMXDatas* PMXData, const FReferenceSkeleton& RefSkeleton, const TArray<int32>& PMXToSkeleton, FMMDIKDebugLog* DebugLog)
{
	TArray<FMMDPMXRuntimeBone> RuntimeBones;
	if (PMXData == nullptr)
	{
		return RuntimeBones;
	}

	RuntimeBones.Reserve(PMXData->ModelBones.Num());
	for (int32 PMXBoneIndex = 0; PMXBoneIndex < PMXData->ModelBones.Num(); ++PMXBoneIndex)
	{
		if (!PMXToSkeleton.IsValidIndex(PMXBoneIndex) || PMXToSkeleton[PMXBoneIndex] == INDEX_NONE)
		{
			continue;
		}

		const FPMXBone& PMXBone = PMXData->ModelBones[PMXBoneIndex];
		FMMDPMXRuntimeBone RuntimeBone;
		RuntimeBone.PMXBoneIndex = PMXBoneIndex;
		RuntimeBone.SkeletonBoneIndex = PMXToSkeleton[PMXBoneIndex];
		RuntimeBone.DeformLayer = PMXBone.DeformLayer;
		RuntimeBone.bInheritRotation = (PMXBone.Flags & 0x0100) != 0;
		RuntimeBone.bInheritTranslation = (PMXBone.Flags & 0x0200) != 0;
		RuntimeBone.InheritInfluence = PMXBone.InheritInfluence;
		RuntimeBone.bHasIK = (PMXBone.Flags & 0x0020) != 0;
		if (PMXToSkeleton.IsValidIndex(PMXBone.InheritParentIndex))
		{
			RuntimeBone.InheritParentSkeletonBoneIndex = PMXToSkeleton[PMXBone.InheritParentIndex];
		}
		RuntimeBones.Add(RuntimeBone);
	}

	RuntimeBones.Sort([](const FMMDPMXRuntimeBone& A, const FMMDPMXRuntimeBone& B)
	{
		if (A.DeformLayer != B.DeformLayer)
		{
			return A.DeformLayer < B.DeformLayer;
		}
		if (A.bHasIK != B.bHasIK)
		{
			return !A.bHasIK && B.bHasIK;
		}
		return A.PMXBoneIndex < B.PMXBoneIndex;
	});

	return RuntimeBones;
}

static int32 ResolveModelDataBoneToSkeletonIndex(const FMMDModelBoneData& BoneData, const FReferenceSkeleton& RefSkeleton)
{
	if (BoneData.UEBoneIndex != INDEX_NONE
		&& BoneData.UEBoneIndex < RefSkeleton.GetNum()
		&& BoneData.UEBoneIndex != 0
		&& RefSkeleton.GetBoneName(BoneData.UEBoneIndex) == BoneData.UEBoneName)
	{
		return BoneData.UEBoneIndex;
	}

	if (BoneData.UEBoneName != NAME_None)
	{
		const int32 BoneIndex = FindBoneInRefSkeletonSkippingImportRoot(RefSkeleton, BoneData.UEBoneName.ToString());
		if (BoneIndex != INDEX_NONE)
		{
			return BoneIndex;
		}
	}

	int32 BoneIndex = FindBoneInRefSkeletonSkippingImportRoot(RefSkeleton, BoneData.NameJP);
	if (BoneIndex != INDEX_NONE)
	{
		return BoneIndex;
	}
	if (!BoneData.NameEN.IsEmpty())
	{
		BoneIndex = FindBoneInRefSkeletonSkippingImportRoot(RefSkeleton, BoneData.NameEN);
	}

	return BoneIndex;
}

static TArray<int32> BuildModelDataToSkeletonBoneMap(const UMMDModelDataAsset* ModelDataAsset, const FReferenceSkeleton& RefSkeleton)
{
	TArray<int32> ModelDataToSkeleton;
	if (ModelDataAsset == nullptr)
	{
		return ModelDataToSkeleton;
	}

	ModelDataToSkeleton.SetNum(ModelDataAsset->Bones.Num());
	for (int32 PMXBoneIndex = 0; PMXBoneIndex < ModelDataAsset->Bones.Num(); ++PMXBoneIndex)
	{
		ModelDataToSkeleton[PMXBoneIndex] = ResolveModelDataBoneToSkeletonIndex(ModelDataAsset->Bones[PMXBoneIndex], RefSkeleton);
	}
	return ModelDataToSkeleton;
}

static TArray<FMMDPMXRuntimeBone> BuildMMDModelDataRuntimeBones(const UMMDModelDataAsset* ModelDataAsset, const FReferenceSkeleton& RefSkeleton, const TArray<int32>& ModelDataToSkeleton)
{
	TArray<FMMDPMXRuntimeBone> RuntimeBones;
	if (ModelDataAsset == nullptr)
	{
		return RuntimeBones;
	}

	RuntimeBones.Reserve(ModelDataAsset->Bones.Num());
	for (int32 PMXBoneIndex = 0; PMXBoneIndex < ModelDataAsset->Bones.Num(); ++PMXBoneIndex)
	{
		if (!ModelDataToSkeleton.IsValidIndex(PMXBoneIndex) || ModelDataToSkeleton[PMXBoneIndex] == INDEX_NONE)
		{
			continue;
		}

		const FMMDModelBoneData& BoneData = ModelDataAsset->Bones[PMXBoneIndex];
		FMMDPMXRuntimeBone RuntimeBone;
		RuntimeBone.PMXBoneIndex = PMXBoneIndex;
		RuntimeBone.SkeletonBoneIndex = ModelDataToSkeleton[PMXBoneIndex];
		RuntimeBone.DeformLayer = BoneData.DeformLayer;
		RuntimeBone.bInheritRotation = (BoneData.Flags & 0x0100) != 0;
		RuntimeBone.bInheritTranslation = (BoneData.Flags & 0x0200) != 0;
		RuntimeBone.InheritInfluence = BoneData.InheritInfluence;
		RuntimeBone.bHasIK = (BoneData.Flags & 0x0020) != 0;
		if (ModelDataToSkeleton.IsValidIndex(BoneData.InheritParentIndex))
		{
			RuntimeBone.InheritParentSkeletonBoneIndex = ModelDataToSkeleton[BoneData.InheritParentIndex];
		}
		RuntimeBones.Add(RuntimeBone);
	}

	RuntimeBones.Sort([](const FMMDPMXRuntimeBone& A, const FMMDPMXRuntimeBone& B)
	{
		if (A.DeformLayer != B.DeformLayer)
		{
			return A.DeformLayer < B.DeformLayer;
		}
		if (A.bHasIK != B.bHasIK)
		{
			return !A.bHasIK && B.bHasIK;
		}
		return A.PMXBoneIndex < B.PMXBoneIndex;
	});

	return RuntimeBones;
}

static void BuildComponentSpacePoseForFrame(const FReferenceSkeleton& RefSkeleton, const TArray<TArray<FTransform>>& LocalTransforms, int32 FrameIndex, TArray<FTransform>& OutComponentTransforms)
{
	const int32 NumBones = RefSkeleton.GetNum();
	OutComponentTransforms.SetNum(NumBones);
	for (int32 BoneIndex = 0; BoneIndex < NumBones; ++BoneIndex)
	{
		const FTransform& LocalTransform = LocalTransforms[BoneIndex][FrameIndex];
		const int32 ParentIndex = RefSkeleton.GetParentIndex(BoneIndex);
		OutComponentTransforms[BoneIndex] = ParentIndex != INDEX_NONE
			? LocalTransform * OutComponentTransforms[ParentIndex]
			: LocalTransform;
	}
}

static void ConvertMMDIKLimitToUnrealDegrees(const FVector& LowerRadians, const FVector& UpperRadians, FVector& OutLowerDegrees, FVector& OutUpperDegrees)
{
	const FVector LowerAxes(LowerRadians.X, -UpperRadians.Z, LowerRadians.Y);
	const FVector UpperAxes(UpperRadians.X, -LowerRadians.Z, UpperRadians.Y);
	OutLowerDegrees = FVector(FMath::RadiansToDegrees(LowerAxes.X), FMath::RadiansToDegrees(LowerAxes.Y), FMath::RadiansToDegrees(LowerAxes.Z));
	OutUpperDegrees = FVector(FMath::RadiansToDegrees(UpperAxes.X), FMath::RadiansToDegrees(UpperAxes.Y), FMath::RadiansToDegrees(UpperAxes.Z));
}

static FQuat ClampLocalRotationByMMDIKLimit(const FQuat& LocalRotation, const FQuat& ReferenceLocalRotation, const FMMDIKBakeChain::FLink& Link)
{
	if (!Link.bHasLimit)
	{
		return LocalRotation.GetNormalized();
	}

	const FQuat DeltaFromRef = (ReferenceLocalRotation.Inverse() * LocalRotation).GetNormalized();
	const FRotator DeltaRotator = DeltaFromRef.Rotator();
	const FVector ClampedAxisDegrees(
		FMath::ClampAngle(DeltaRotator.Roll, Link.LowerLimitDegrees.X, Link.UpperLimitDegrees.X),
		FMath::ClampAngle(DeltaRotator.Pitch, Link.LowerLimitDegrees.Y, Link.UpperLimitDegrees.Y),
		FMath::ClampAngle(DeltaRotator.Yaw, Link.LowerLimitDegrees.Z, Link.UpperLimitDegrees.Z));
	const FQuat ClampedDelta = FRotator(ClampedAxisDegrees.Y, ClampedAxisDegrees.Z, ClampedAxisDegrees.X).Quaternion();
	return (ReferenceLocalRotation * ClampedDelta).GetNormalized();
}

static TArray<FMMDIKBakeChain> BuildMMDIKBakeChains(const PMXDatas* PMXData, const FReferenceSkeleton& RefSkeleton, const TArray<int32>& PMXToSkeleton, TSet<FName>& InOutTracksToWrite, FMMDIKDebugLog* DebugLog)
{
	TArray<FMMDIKBakeChain> Chains;
	if (PMXData == nullptr)
	{
		return Chains;
	}

	for (int32 PMXBoneIndex = 0; PMXBoneIndex < PMXData->ModelBones.Num(); ++PMXBoneIndex)
	{
		const FPMXBone& PMXBone = PMXData->ModelBones[PMXBoneIndex];
		if ((PMXBone.Flags & 0x0020) == 0 || PMXBone.IKLinks.Num() == 0)
		{
			continue;
		}
		if (!PMXToSkeleton.IsValidIndex(PMXBoneIndex) || !PMXToSkeleton.IsValidIndex(PMXBone.IKTargetBoneIndex))
		{
			continue;
		}

		FMMDIKBakeChain Chain;
		Chain.PMXBoneIndex = PMXBoneIndex;
		Chain.IKBoneIndex = PMXToSkeleton[PMXBoneIndex];
		Chain.TargetBoneIndex = PMXToSkeleton[PMXBone.IKTargetBoneIndex];
		if (Chain.IKBoneIndex == INDEX_NONE || Chain.TargetBoneIndex == INDEX_NONE)
		{
			continue;
		}

		Chain.IKBoneName = RefSkeleton.GetBoneName(Chain.IKBoneIndex);
		Chain.TargetBoneName = RefSkeleton.GetBoneName(Chain.TargetBoneIndex);
		Chain.PMXLoopCount = PMXBone.IKLoopCount;
		Chain.IterationCount = FMath::Clamp(FMath::Max(PMXBone.IKLoopCount, 64), 1, 256);
		Chain.AngleLimitRadians = PMXBone.IKLimitAngle > SMALL_NUMBER ? PMXBone.IKLimitAngle : PI;

		int32 FirstLinkIndex = 0;
		if (PMXBone.IKLinks[0].LinkBoneIndex == PMXBone.IKTargetBoneIndex && PMXBone.IKLinks.Num() > 1)
		{
			FirstLinkIndex = 1;
		}

		bool bValidChain = true;
		int32 ExpectedChildBoneIndex = Chain.TargetBoneIndex;
		for (int32 LinkIndex = FirstLinkIndex; LinkIndex < PMXBone.IKLinks.Num(); ++LinkIndex)
		{
			const FPMXIKLink& Link = PMXBone.IKLinks[LinkIndex];
			if (!PMXToSkeleton.IsValidIndex(Link.LinkBoneIndex))
			{
				Chain.InvalidReason = FString::Printf(TEXT("link PMX index out of range: %d"), Link.LinkBoneIndex);
				bValidChain = false;
				break;
			}

			const int32 LinkBoneIndex = PMXToSkeleton[Link.LinkBoneIndex];
			if (LinkBoneIndex == INDEX_NONE)
			{
				Chain.InvalidReason = FString::Printf(TEXT("link bone is not in target skeleton: %d"), Link.LinkBoneIndex);
				bValidChain = false;
				break;
			}
			if (RefSkeleton.GetParentIndex(ExpectedChildBoneIndex) != LinkBoneIndex)
			{
				Chain.InvalidReason = FString::Printf(TEXT("invalid parent chain: expected parent of %s to be %s"),
					*RefSkeleton.GetBoneName(ExpectedChildBoneIndex).ToString(),
					*RefSkeleton.GetBoneName(LinkBoneIndex).ToString());
				bValidChain = false;
				break;
			}

			FMMDIKBakeChain::FLink ChainLink;
			ChainLink.BoneIndex = LinkBoneIndex;
			ChainLink.bHasLimit = Link.HasLimit != 0;
			if (ChainLink.bHasLimit)
			{
				ConvertMMDIKLimitToUnrealDegrees(Link.LowerLimit, Link.UpperLimit, ChainLink.LowerLimitDegrees, ChainLink.UpperLimitDegrees);
			}

			Chain.Links.Add(ChainLink);
			InOutTracksToWrite.Add(RefSkeleton.GetBoneName(LinkBoneIndex));
			ExpectedChildBoneIndex = LinkBoneIndex;
		}

		if (!bValidChain)
		{
			if (DebugLog != nullptr)
			{
				DebugLog->Log(FString::Printf(TEXT("IK chain skipped: %s -> %s | %s"),
					*Chain.IKBoneName.ToString(),
					*Chain.TargetBoneName.ToString(),
					*Chain.InvalidReason));
			}
			continue;
		}

		if (Chain.Links.Num() > 0)
		{
			InOutTracksToWrite.Add(Chain.IKBoneName);
			InOutTracksToWrite.Add(Chain.TargetBoneName);
			Chains.Add(MoveTemp(Chain));
		}
	}

	return Chains;
}

static TArray<FMMDIKBakeChain> BuildMMDModelDataIKBakeChains(const UMMDModelDataAsset* ModelDataAsset, const FReferenceSkeleton& RefSkeleton, const TArray<int32>& ModelDataToSkeleton, TSet<FName>& InOutTracksToWrite, FMMDIKDebugLog* DebugLog)
{
	TArray<FMMDIKBakeChain> Chains;
	if (ModelDataAsset == nullptr)
	{
		return Chains;
	}

	for (int32 PMXBoneIndex = 0; PMXBoneIndex < ModelDataAsset->Bones.Num(); ++PMXBoneIndex)
	{
		const FMMDModelBoneData& BoneData = ModelDataAsset->Bones[PMXBoneIndex];
		if ((BoneData.Flags & 0x0020) == 0 || BoneData.IKLinks.Num() == 0)
		{
			continue;
		}
		if (!ModelDataToSkeleton.IsValidIndex(PMXBoneIndex) || !ModelDataToSkeleton.IsValidIndex(BoneData.IKTargetBoneIndex))
		{
			continue;
		}

		FMMDIKBakeChain Chain;
		Chain.PMXBoneIndex = PMXBoneIndex;
		Chain.IKBoneIndex = ModelDataToSkeleton[PMXBoneIndex];
		Chain.TargetBoneIndex = ModelDataToSkeleton[BoneData.IKTargetBoneIndex];
		if (Chain.IKBoneIndex == INDEX_NONE || Chain.TargetBoneIndex == INDEX_NONE)
		{
			continue;
		}

		Chain.IKBoneName = RefSkeleton.GetBoneName(Chain.IKBoneIndex);
		Chain.TargetBoneName = RefSkeleton.GetBoneName(Chain.TargetBoneIndex);
		Chain.PMXLoopCount = BoneData.IKLoopCount;
		Chain.IterationCount = FMath::Clamp(FMath::Max(BoneData.IKLoopCount, 64), 1, 256);
		Chain.AngleLimitRadians = BoneData.IKLimitAngle > SMALL_NUMBER ? BoneData.IKLimitAngle : PI;

		int32 FirstLinkIndex = 0;
		if (BoneData.IKLinks[0].LinkBoneIndex == BoneData.IKTargetBoneIndex && BoneData.IKLinks.Num() > 1)
		{
			FirstLinkIndex = 1;
		}

		bool bValidChain = true;
		int32 ExpectedChildBoneIndex = Chain.TargetBoneIndex;
		for (int32 LinkIndex = FirstLinkIndex; LinkIndex < BoneData.IKLinks.Num(); ++LinkIndex)
		{
			const FMMDModelIKLinkData& Link = BoneData.IKLinks[LinkIndex];
			if (!ModelDataToSkeleton.IsValidIndex(Link.LinkBoneIndex))
			{
				Chain.InvalidReason = FString::Printf(TEXT("link PMX index out of range: %d"), Link.LinkBoneIndex);
				bValidChain = false;
				break;
			}

			const int32 LinkBoneIndex = ModelDataToSkeleton[Link.LinkBoneIndex];
			if (LinkBoneIndex == INDEX_NONE)
			{
				Chain.InvalidReason = FString::Printf(TEXT("link bone is not in target skeleton: %d"), Link.LinkBoneIndex);
				bValidChain = false;
				break;
			}
			if (RefSkeleton.GetParentIndex(ExpectedChildBoneIndex) != LinkBoneIndex)
			{
				Chain.InvalidReason = FString::Printf(TEXT("invalid parent chain: expected parent of %s to be %s"),
					*RefSkeleton.GetBoneName(ExpectedChildBoneIndex).ToString(),
					*RefSkeleton.GetBoneName(LinkBoneIndex).ToString());
				bValidChain = false;
				break;
			}

			FMMDIKBakeChain::FLink ChainLink;
			ChainLink.BoneIndex = LinkBoneIndex;
			ChainLink.bHasLimit = Link.bHasLimit;
			if (ChainLink.bHasLimit)
			{
				ConvertMMDIKLimitToUnrealDegrees(Link.LowerLimit, Link.UpperLimit, ChainLink.LowerLimitDegrees, ChainLink.UpperLimitDegrees);
			}

			Chain.Links.Add(ChainLink);
			InOutTracksToWrite.Add(RefSkeleton.GetBoneName(LinkBoneIndex));
			ExpectedChildBoneIndex = LinkBoneIndex;
		}

		if (!bValidChain)
		{
			if (DebugLog != nullptr)
			{
				DebugLog->Log(FString::Printf(TEXT("ModelData IK chain skipped: %s -> %s | %s"),
					*Chain.IKBoneName.ToString(),
					*Chain.TargetBoneName.ToString(),
					*Chain.InvalidReason));
			}
			continue;
		}

		if (Chain.Links.Num() > 0)
		{
			InOutTracksToWrite.Add(Chain.IKBoneName);
			InOutTracksToWrite.Add(Chain.TargetBoneName);
			Chains.Add(MoveTemp(Chain));
		}
	}

	return Chains;
}

static void SolveMMDIKChainForFrame(const FReferenceSkeleton& RefSkeleton, const TArray<FTransform>& RefPose, const FMMDIKBakeChain& Chain, TArray<TArray<FTransform>>& LocalTransforms, int32 FrameIndex, TArray<FTransform>& ComponentTransforms)
{
	for (int32 IterationIndex = 0; IterationIndex < Chain.IterationCount; ++IterationIndex)
	{
		for (const FMMDIKBakeChain::FLink& Link : Chain.Links)
		{
			if (!ComponentTransforms.IsValidIndex(Link.BoneIndex)
				|| !ComponentTransforms.IsValidIndex(Chain.TargetBoneIndex)
				|| !ComponentTransforms.IsValidIndex(Chain.IKBoneIndex)
				|| !RefPose.IsValidIndex(Link.BoneIndex))
			{
				continue;
			}

			const FVector LinkPosition = ComponentTransforms[Link.BoneIndex].GetTranslation();
			const FVector EffectorVector = ComponentTransforms[Chain.TargetBoneIndex].GetTranslation() - LinkPosition;
			const FVector GoalVector = ComponentTransforms[Chain.IKBoneIndex].GetTranslation() - LinkPosition;
			if (EffectorVector.SizeSquared() <= KINDA_SMALL_NUMBER || GoalVector.SizeSquared() <= KINDA_SMALL_NUMBER)
			{
				continue;
			}

			FQuat DeltaRotation = FQuat::FindBetweenNormals(EffectorVector.GetSafeNormal(), GoalVector.GetSafeNormal());
			float DeltaAngle = 0.0f;
			FVector DeltaAxis = FVector::ForwardVector;
			DeltaRotation.ToAxisAndAngle(DeltaAxis, DeltaAngle);
			DeltaAngle = FMath::UnwindRadians(DeltaAngle);
			DeltaRotation = FQuat(DeltaAxis.GetSafeNormal(), FMath::Clamp(DeltaAngle, -Chain.AngleLimitRadians, Chain.AngleLimitRadians)).GetNormalized();

			FTransform NewComponentTransform = ComponentTransforms[Link.BoneIndex];
			NewComponentTransform.SetRotation((DeltaRotation * ComponentTransforms[Link.BoneIndex].GetRotation()).GetNormalized());
			const int32 ParentIndex = RefSkeleton.GetParentIndex(Link.BoneIndex);
			FTransform NewLocalTransform = ParentIndex != INDEX_NONE
				? NewComponentTransform.GetRelativeTransform(ComponentTransforms[ParentIndex])
				: NewComponentTransform;
			// PMX link limits are expressed in MMD local bone axes. The current UE Euler clamp is not equivalent
			// and can collapse the leg chain on models with custom leg axes, so keep the CCD solution unclamped here.
			NewLocalTransform.SetRotation(NewLocalTransform.GetRotation().GetNormalized());
			LocalTransforms[Link.BoneIndex][FrameIndex].SetRotation(NewLocalTransform.GetRotation().GetNormalized());
			BuildComponentSpacePoseForFrame(RefSkeleton, LocalTransforms, FrameIndex, ComponentTransforms);
		}
	}
}

static void ApplyMMDAppendAndIKByTransformOrder(const FReferenceSkeleton& RefSkeleton, const TArray<FTransform>& RefPose, const TArray<FMMDPMXRuntimeBone>& RuntimeBones, const TArray<FMMDIKBakeChain>& IKChains, TArray<TArray<FTransform>>& LocalTransforms, int32 NumKeys)
{
	TMap<int32, const FMMDIKBakeChain*> IKChainByPMXBone;
	for (const FMMDIKBakeChain& Chain : IKChains)
	{
		IKChainByPMXBone.Add(Chain.PMXBoneIndex, &Chain);
	}

	TArray<FTransform> ComponentTransforms;
	for (int32 FrameIndex = 0; FrameIndex < NumKeys; ++FrameIndex)
	{
		BuildComponentSpacePoseForFrame(RefSkeleton, LocalTransforms, FrameIndex, ComponentTransforms);
		for (const FMMDPMXRuntimeBone& RuntimeBone : RuntimeBones)
		{
			const int32 BoneIndex = RuntimeBone.SkeletonBoneIndex;
			const int32 InheritParentIndex = RuntimeBone.InheritParentSkeletonBoneIndex;
			if ((RuntimeBone.bInheritRotation || RuntimeBone.bInheritTranslation)
				&& LocalTransforms.IsValidIndex(BoneIndex)
				&& LocalTransforms.IsValidIndex(InheritParentIndex)
				&& RefPose.IsValidIndex(BoneIndex)
				&& RefPose.IsValidIndex(InheritParentIndex))
			{
				FTransform& BoneLocal = LocalTransforms[BoneIndex][FrameIndex];
				const FTransform& ParentLocal = LocalTransforms[InheritParentIndex][FrameIndex];
				const FTransform& ParentRefLocal = RefPose[InheritParentIndex];
				if (RuntimeBone.bInheritTranslation)
				{
					BoneLocal.AddToTranslation((ParentLocal.GetTranslation() - ParentRefLocal.GetTranslation()) * RuntimeBone.InheritInfluence);
				}
				if (RuntimeBone.bInheritRotation)
				{
					const FQuat ParentRotationDelta = (ParentRefLocal.GetRotation().Inverse() * ParentLocal.GetRotation()).GetNormalized();
					const FQuat WeightedDelta = FQuat::Slerp(FQuat::Identity, ParentRotationDelta, FMath::Clamp(RuntimeBone.InheritInfluence, 0.0f, 1.0f)).GetNormalized();
					BoneLocal.SetRotation((BoneLocal.GetRotation() * WeightedDelta).GetNormalized());
				}
				BuildComponentSpacePoseForFrame(RefSkeleton, LocalTransforms, FrameIndex, ComponentTransforms);
			}

			if (const FMMDIKBakeChain* const* Chain = IKChainByPMXBone.Find(RuntimeBone.PMXBoneIndex))
			{
				SolveMMDIKChainForFrame(RefSkeleton, RefPose, **Chain, LocalTransforms, FrameIndex, ComponentTransforms);
			}
		}
	}
}

static void LogVMDControlTrackStats(const TMap<FName, TArray<FResolvedVMDBoneKey>>& BoneTrackMap, FMMDIKDebugLog& DebugLog)
{
	const FName ControlBones[] = {
		FName(TEXT("\u5168\u3066\u306e\u89aa")),
		FName(TEXT("\u64cd\u4f5c\u4e2d\u5fc3")),
		FName(TEXT("\u30bb\u30f3\u30bf\u30fc")),
		FName(TEXT("\u30b0\u30eb\u30fc\u30d6")),
		FName(TEXT("\u8170")),
		FName(TEXT("\u53f3\u8db3\uff29\uff2b")),
		FName(TEXT("\u5de6\u8db3\uff29\uff2b")),
		FName(TEXT("\u53f3\u3064\u307e\u5148\uff29\uff2b")),
		FName(TEXT("\u5de6\u3064\u307e\u5148\uff29\uff2b")),
		FName(TEXT("\u53f3\u8db3IK\u89aa")),
		FName(TEXT("\u5de6\u8db3IK\u89aa")),
		FName(TEXT("\u4e21\u8db3IK\u89aa"))
	};

	for (const FName& BoneName : ControlBones)
	{
		const TArray<FResolvedVMDBoneKey>* Keys = BoneTrackMap.Find(BoneName);
		if (Keys == nullptr || Keys->Num() == 0)
		{
			DebugLog.Log(FString::Printf(TEXT("Track stats: %s | Keys=0"), *BoneName.ToString()));
			continue;
		}
		int32 MaxGap = 0;
		for (int32 KeyIndex = 1; KeyIndex < Keys->Num(); ++KeyIndex)
		{
			MaxGap = FMath::Max(MaxGap, (*Keys)[KeyIndex].Frame - (*Keys)[KeyIndex - 1].Frame);
		}
		DebugLog.Log(FString::Printf(TEXT("Track stats: %s | Keys=%d | First=%d | Last=%d | MaxGap=%d | VMDBezier=1"),
			*BoneName.ToString(),
			Keys->Num(),
			(*Keys)[0].Frame,
			Keys->Last().Frame,
			MaxGap));
	}
}

static float GetComponentSpaceBoneDistance(
	const FReferenceSkeleton& RefSkeleton,
	const TArray<TArray<FTransform>>& LocalTransforms,
	int32 FrameIndex,
	const FName& BoneA,
	const FName& BoneB)
{
	const int32 BoneIndexA = RefSkeleton.FindBoneIndex(BoneA);
	const int32 BoneIndexB = RefSkeleton.FindBoneIndex(BoneB);
	if (BoneIndexA == INDEX_NONE || BoneIndexB == INDEX_NONE)
	{
		return -1.0f;
	}

	TArray<FTransform> ComponentTransforms;
	BuildComponentSpacePoseForFrame(RefSkeleton, LocalTransforms, FrameIndex, ComponentTransforms);
	if (!ComponentTransforms.IsValidIndex(BoneIndexA) || !ComponentTransforms.IsValidIndex(BoneIndexB))
	{
		return -1.0f;
	}

	return static_cast<float>(FVector::Dist(ComponentTransforms[BoneIndexA].GetTranslation(), ComponentTransforms[BoneIndexB].GetTranslation()));
}

static FVector GetComponentSpaceBonePosition(
	const FReferenceSkeleton& RefSkeleton,
	const TArray<TArray<FTransform>>& LocalTransforms,
	int32 FrameIndex,
	const FName& BoneName,
	bool& bOutFound)
{
	bOutFound = false;
	const int32 BoneIndex = RefSkeleton.FindBoneIndex(BoneName);
	if (BoneIndex == INDEX_NONE)
	{
		return FVector::ZeroVector;
	}

	TArray<FTransform> ComponentTransforms;
	BuildComponentSpacePoseForFrame(RefSkeleton, LocalTransforms, FrameIndex, ComponentTransforms);
	if (!ComponentTransforms.IsValidIndex(BoneIndex))
	{
		return FVector::ZeroVector;
	}

	bOutFound = true;
	return ComponentTransforms[BoneIndex].GetTranslation();
}

static FVector SampleRawVMDPositionForBone(const TMap<FName, TArray<FResolvedVMDBoneKey>>& BoneTrackMap, const FName& BoneName, int32 FrameIndex)
{
	const TArray<FResolvedVMDBoneKey>* Keys = BoneTrackMap.Find(BoneName);
	if (Keys == nullptr)
	{
		return FVector::ZeroVector;
	}

	FVector RawMMDPosition = FVector::ZeroVector;
	FQuat RawMMDRotation = FQuat::Identity;
	SampleResolvedVMDTrackAtFrame(*Keys, FrameIndex, RawMMDPosition, RawMMDRotation);
	return RawMMDPosition;
}

static void LogMMDIKTargetFrameProbe(
	const FReferenceSkeleton& RefSkeleton,
	const TArray<TArray<FTransform>>& LocalTransforms,
	const TMap<FName, TArray<FResolvedVMDBoneKey>>& BoneTrackMap,
	int32 FrameIndex,
	FMMDIKDebugLog& DebugLog)
{
	const FName RightIK(TEXT("\u53f3\u8db3\uff29\uff2b"));
	const FName LeftIK(TEXT("\u5de6\u8db3\uff29\uff2b"));
	const FName RightIKParent(TEXT("\u53f3\u8db3IK\u89aa"));
	const FName LeftIKParent(TEXT("\u5de6\u8db3IK\u89aa"));
	const FName Center(TEXT("\u30bb\u30f3\u30bf\u30fc"));
	const FName Groove(TEXT("\u30b0\u30eb\u30fc\u30d6"));

	bool bFoundRightIK = false;
	bool bFoundLeftIK = false;
	bool bFoundRightParent = false;
	bool bFoundLeftParent = false;
	const FVector RightIKPos = GetComponentSpaceBonePosition(RefSkeleton, LocalTransforms, FrameIndex, RightIK, bFoundRightIK);
	const FVector LeftIKPos = GetComponentSpaceBonePosition(RefSkeleton, LocalTransforms, FrameIndex, LeftIK, bFoundLeftIK);
	const FVector RightParentPos = GetComponentSpaceBonePosition(RefSkeleton, LocalTransforms, FrameIndex, RightIKParent, bFoundRightParent);
	const FVector LeftParentPos = GetComponentSpaceBonePosition(RefSkeleton, LocalTransforms, FrameIndex, LeftIKParent, bFoundLeftParent);

	const FVector RightIKRaw = SampleRawVMDPositionForBone(BoneTrackMap, RightIK, FrameIndex);
	const FVector LeftIKRaw = SampleRawVMDPositionForBone(BoneTrackMap, LeftIK, FrameIndex);
	const FVector RightParentRaw = SampleRawVMDPositionForBone(BoneTrackMap, RightIKParent, FrameIndex);
	const FVector LeftParentRaw = SampleRawVMDPositionForBone(BoneTrackMap, LeftIKParent, FrameIndex);
	const FVector CenterRaw = SampleRawVMDPositionForBone(BoneTrackMap, Center, FrameIndex);
	const FVector GrooveRaw = SampleRawVMDPositionForBone(BoneTrackMap, Groove, FrameIndex);

	DebugLog.LogAlways(FString::Printf(TEXT("IK target frame @%d | RIK%s=(%.3f, %.3f, %.3f) LIK%s=(%.3f, %.3f, %.3f) | RIKParent%s=(%.3f, %.3f, %.3f) LIKParent%s=(%.3f, %.3f, %.3f)"),
		FrameIndex,
		bFoundRightIK ? TEXT("") : TEXT("?"),
		RightIKPos.X,
		RightIKPos.Y,
		RightIKPos.Z,
		bFoundLeftIK ? TEXT("") : TEXT("?"),
		LeftIKPos.X,
		LeftIKPos.Y,
		LeftIKPos.Z,
		bFoundRightParent ? TEXT("") : TEXT("?"),
		RightParentPos.X,
		RightParentPos.Y,
		RightParentPos.Z,
		bFoundLeftParent ? TEXT("") : TEXT("?"),
		LeftParentPos.X,
		LeftParentPos.Y,
		LeftParentPos.Z));
	DebugLog.LogAlways(FString::Printf(TEXT("IK target raw @%d | RIK=(%.3f, %.3f, %.3f) LIK=(%.3f, %.3f, %.3f) | RIKParent=(%.3f, %.3f, %.3f) LIKParent=(%.3f, %.3f, %.3f) | Center=(%.3f, %.3f, %.3f) Groove=(%.3f, %.3f, %.3f)"),
		FrameIndex,
		RightIKRaw.X,
		RightIKRaw.Y,
		RightIKRaw.Z,
		LeftIKRaw.X,
		LeftIKRaw.Y,
		LeftIKRaw.Z,
		RightParentRaw.X,
		RightParentRaw.Y,
		RightParentRaw.Z,
		LeftParentRaw.X,
		LeftParentRaw.Y,
		LeftParentRaw.Z,
		CenterRaw.X,
		CenterRaw.Y,
		CenterRaw.Z,
		GrooveRaw.X,
		GrooveRaw.Y,
		GrooveRaw.Z));
}

static void LogMMDIKCrossDistanceProbe(
	const FReferenceSkeleton& RefSkeleton,
	const TArray<TArray<FTransform>>& LocalTransforms,
	int32 FrameIndex,
	const TCHAR* Phase,
	FMMDIKDebugLog& DebugLog)
{
	const FName RightIK(TEXT("\u53f3\u8db3\uff29\uff2b"));
	const FName LeftIK(TEXT("\u5de6\u8db3\uff29\uff2b"));
	const FName RightAnkle(TEXT("\u53f3\u8db3\u9996"));
	const FName LeftAnkle(TEXT("\u5de6\u8db3\u9996"));

	DebugLog.LogAlways(FString::Printf(TEXT("IK cross %s @%d | RAnkle-RIK=%.3f RAnkle-LIK=%.3f | LAnkle-LIK=%.3f LAnkle-RIK=%.3f"),
		Phase,
		FrameIndex,
		GetComponentSpaceBoneDistance(RefSkeleton, LocalTransforms, FrameIndex, RightAnkle, RightIK),
		GetComponentSpaceBoneDistance(RefSkeleton, LocalTransforms, FrameIndex, RightAnkle, LeftIK),
		GetComponentSpaceBoneDistance(RefSkeleton, LocalTransforms, FrameIndex, LeftAnkle, LeftIK),
		GetComponentSpaceBoneDistance(RefSkeleton, LocalTransforms, FrameIndex, LeftAnkle, RightIK)));
}

static float GetRefPoseComponentSpaceBoneDistance(
	const FReferenceSkeleton& RefSkeleton,
	const TArray<FTransform>& RefPose,
	const FName& BoneA,
	const FName& BoneB)
{
	const int32 BoneIndexA = RefSkeleton.FindBoneIndex(BoneA);
	const int32 BoneIndexB = RefSkeleton.FindBoneIndex(BoneB);
	if (BoneIndexA == INDEX_NONE || BoneIndexB == INDEX_NONE)
	{
		return -1.0f;
	}

	TArray<FTransform> ComponentTransforms;
	ComponentTransforms.SetNum(RefSkeleton.GetNum());
	for (int32 BoneIndex = 0; BoneIndex < RefSkeleton.GetNum(); ++BoneIndex)
	{
		const FTransform& LocalTransform = RefPose.IsValidIndex(BoneIndex) ? RefPose[BoneIndex] : FTransform::Identity;
		const int32 ParentIndex = RefSkeleton.GetParentIndex(BoneIndex);
		ComponentTransforms[BoneIndex] = ParentIndex != INDEX_NONE
			? LocalTransform * ComponentTransforms[ParentIndex]
			: LocalTransform;
	}

	return static_cast<float>(FVector::Dist(ComponentTransforms[BoneIndexA].GetTranslation(), ComponentTransforms[BoneIndexB].GetTranslation()));
}

static void LogMMDIKSeparationProbe(
	const FReferenceSkeleton& RefSkeleton,
	const TArray<FTransform>& RefPose,
	const TArray<TArray<FTransform>>& LocalTransforms,
	const TMap<FName, TArray<FResolvedVMDBoneKey>>& BoneTrackMap,
	int32 NumKeys,
	const TCHAR* Phase,
	FMMDIKDebugLog& DebugLog)
{
	if (!UE_LOG_ACTIVE(LogTemp, Verbose)) return;
	const FName RightIK(TEXT("\u53f3\u8db3\uff29\uff2b"));
	const FName LeftIK(TEXT("\u5de6\u8db3\uff29\uff2b"));
	const FName RightAnkle(TEXT("\u53f3\u8db3\u9996"));
	const FName LeftAnkle(TEXT("\u5de6\u8db3\u9996"));

	float MinIKDistance = TNumericLimits<float>::Max();
	int32 MinIKFrame = 0;
	float MinAnkleDistance = TNumericLimits<float>::Max();
	int32 MinAnkleFrame = 0;
	TArray<float> IKDistances;
	TArray<float> AnkleDistances;
	IKDistances.SetNum(NumKeys);
	AnkleDistances.SetNum(NumKeys);

	for (int32 FrameIndex = 0; FrameIndex < NumKeys; ++FrameIndex)
	{
		const float IKDistance = GetComponentSpaceBoneDistance(RefSkeleton, LocalTransforms, FrameIndex, RightIK, LeftIK);
		IKDistances[FrameIndex] = IKDistance;
		if (IKDistance >= 0.0f && IKDistance < MinIKDistance)
		{
			MinIKDistance = IKDistance;
			MinIKFrame = FrameIndex;
		}

		const float AnkleDistance = GetComponentSpaceBoneDistance(RefSkeleton, LocalTransforms, FrameIndex, RightAnkle, LeftAnkle);
		AnkleDistances[FrameIndex] = AnkleDistance;
		if (AnkleDistance >= 0.0f && AnkleDistance < MinAnkleDistance)
		{
			MinAnkleDistance = AnkleDistance;
			MinAnkleFrame = FrameIndex;
		}
	}

	const float RefIKDistance = GetRefPoseComponentSpaceBoneDistance(RefSkeleton, RefPose, RightIK, LeftIK);
	const float RefAnkleDistance = GetRefPoseComponentSpaceBoneDistance(RefSkeleton, RefPose, RightAnkle, LeftAnkle);
	const float AnkleAtMinIK = AnkleDistances.IsValidIndex(MinIKFrame) ? AnkleDistances[MinIKFrame] : -1.0f;
	const float IKAtMinAnkle = IKDistances.IsValidIndex(MinAnkleFrame) ? IKDistances[MinAnkleFrame] : -1.0f;

	DebugLog.LogAlways(FString::Printf(TEXT("IK probe %s | RefIK=%.3f RefAnkle=%.3f | MinIK=%.3f@%d AnkleAtMinIK=%.3f | MinAnkle=%.3f@%d IKAtMinAnkle=%.3f"),
		Phase,
		RefIKDistance,
		RefAnkleDistance,
		MinIKDistance == TNumericLimits<float>::Max() ? -1.0f : MinIKDistance,
		MinIKFrame,
		AnkleAtMinIK,
		MinAnkleDistance == TNumericLimits<float>::Max() ? -1.0f : MinAnkleDistance,
		MinAnkleFrame,
		IKAtMinAnkle));
	LogMMDIKCrossDistanceProbe(RefSkeleton, LocalTransforms, MinAnkleFrame, Phase, DebugLog);
	if (FCString::Strcmp(Phase, TEXT("BeforeBake")) == 0)
	{
		LogMMDIKTargetFrameProbe(RefSkeleton, LocalTransforms, BoneTrackMap, 0, DebugLog);
		LogMMDIKTargetFrameProbe(RefSkeleton, LocalTransforms, BoneTrackMap, MinIKFrame, DebugLog);
		if (MinAnkleFrame != MinIKFrame)
		{
			LogMMDIKTargetFrameProbe(RefSkeleton, LocalTransforms, BoneTrackMap, MinAnkleFrame, DebugLog);
		}
	}
}

bool BuildResolvedBoneKeyMap(const VMDData& VmdData, const FMMDAnimationImportReport& Report, const FMMDAnimationImportSettings& Settings, TMap<FName, TArray<FResolvedVMDBoneKey>>& OutTrackMap)
{
	OutTrackMap.Reset();

	TMap<FString, FName> SourceToTargetBoneMap;
	for (const FMMDResolvedBoneTrack& Track : Report.BoneTracks)
	{
		if (Track.bMatched && Track.TargetBoneName != NAME_None)
		{
			SourceToTargetBoneMap.Add(Track.SourceBoneName, Track.TargetBoneName);
		}
	}

	for (const VMDBoneKeyframe& Keyframe : VmdData.BoneKeyframes)
	{
		const FName* TargetBoneName = SourceToTargetBoneMap.Find(Keyframe.BoneName);
		if (TargetBoneName == nullptr || *TargetBoneName == NAME_None)
		{
			continue;
		}

		FResolvedVMDBoneKey ResolvedKey;
		ResolvedKey.Frame = static_cast<int32>(Keyframe.FrameNumber);
		ResolvedKey.Position = Keyframe.Position;
		ResolvedKey.Rotation = Keyframe.Rotation.GetNormalized();
		FMemory::Memcpy(ResolvedKey.Interpolation, Keyframe.Interpolation, UE_ARRAY_COUNT(ResolvedKey.Interpolation));
		OutTrackMap.FindOrAdd(*TargetBoneName).Add(MoveTemp(ResolvedKey));
	}

	for (TPair<FName, TArray<FResolvedVMDBoneKey>>& Pair : OutTrackMap)
	{
		Pair.Value.Sort([](const FResolvedVMDBoneKey& A, const FResolvedVMDBoneKey& B)
		{
			return A.Frame < B.Frame;
		});
	}

	return OutTrackMap.Num() > 0;
}

static bool BuildPMXResolvedBoneKeyMap(const VMDData& VmdData, const UMMDModelDataAsset* ModelDataAsset, TMap<int32, TArray<FResolvedVMDBoneKey>>& OutTrackMap)
{
	OutTrackMap.Reset();
	if (ModelDataAsset == nullptr)
	{
		return false;
	}

	TMap<FString, int32> NameToPMXBoneIndex;
	TMap<FString, int32> NormalizedNameToPMXBoneIndex;
	for (int32 PMXBoneIndex = 0; PMXBoneIndex < ModelDataAsset->Bones.Num(); ++PMXBoneIndex)
	{
		const FMMDModelBoneData& BoneData = ModelDataAsset->Bones[PMXBoneIndex];
		if (!BoneData.NameJP.IsEmpty())
		{
			NameToPMXBoneIndex.FindOrAdd(BoneData.NameJP, PMXBoneIndex);
			const FString NormalizedJP = NormalizeMMDName(BoneData.NameJP);
			if (!NormalizedJP.IsEmpty())
			{
				NormalizedNameToPMXBoneIndex.FindOrAdd(NormalizedJP, PMXBoneIndex);
			}
		}
		if (!BoneData.NameEN.IsEmpty())
		{
			NameToPMXBoneIndex.FindOrAdd(BoneData.NameEN, PMXBoneIndex);
			const FString NormalizedEN = NormalizeMMDName(BoneData.NameEN);
			if (!NormalizedEN.IsEmpty())
			{
				NormalizedNameToPMXBoneIndex.FindOrAdd(NormalizedEN, PMXBoneIndex);
			}
		}
	}

	for (const VMDBoneKeyframe& Keyframe : VmdData.BoneKeyframes)
	{
		const int32* PMXBoneIndex = NameToPMXBoneIndex.Find(Keyframe.BoneName);
		if (PMXBoneIndex == nullptr)
		{
			const FString NormalizedSource = NormalizeMMDName(Keyframe.BoneName);
			if (!NormalizedSource.IsEmpty())
			{
				PMXBoneIndex = NormalizedNameToPMXBoneIndex.Find(NormalizedSource);
			}
		}
		if (PMXBoneIndex == nullptr)
		{
			continue;
		}

		FResolvedVMDBoneKey ResolvedKey;
		ResolvedKey.Frame = static_cast<int32>(Keyframe.FrameNumber);
		ResolvedKey.Position = Keyframe.Position;
		ResolvedKey.Rotation = Keyframe.Rotation.GetNormalized();
		FMemory::Memcpy(ResolvedKey.Interpolation, Keyframe.Interpolation, UE_ARRAY_COUNT(ResolvedKey.Interpolation));
		OutTrackMap.FindOrAdd(*PMXBoneIndex).Add(MoveTemp(ResolvedKey));
	}

	for (TPair<int32, TArray<FResolvedVMDBoneKey>>& Pair : OutTrackMap)
	{
		Pair.Value.Sort([](const FResolvedVMDBoneKey& A, const FResolvedVMDBoneKey& B)
		{
			return A.Frame < B.Frame;
		});
	}

	return OutTrackMap.Num() > 0;
}

static FVector ConvertMMDLocalTranslationWithAxis(const FVector& RawMMDPosition, const FMMDModelBoneData& BoneData, float Scale)
{
	return ConvertMMDPositionToUnreal(RawMMDPosition, Scale);
}

static FQuat ConvertMMDLocalRotationWithAxis(const FQuat& RawMMDRotation, const FMMDModelBoneData& BoneData)
{
	return ConvertMMDQuatToUnreal(RawMMDRotation).GetNormalized();
}

static FVector ConvertMMDLocalTranslationToPMXSpace(const FVector& RawMMDPosition, const FMMDModelBoneData& BoneData)
{
	return RawMMDPosition;
}

static FQuat ConvertMMDLocalRotationToPMXSpace(const FQuat& RawMMDRotation, const FMMDModelBoneData& BoneData)
{
	return RawMMDRotation.GetNormalized();
}

static FVector GetPMXRestLocalTranslation(const UMMDModelDataAsset* ModelDataAsset, int32 PMXBoneIndex)
{
	if (ModelDataAsset == nullptr || !ModelDataAsset->Bones.IsValidIndex(PMXBoneIndex))
	{
		return FVector::ZeroVector;
	}

	const FMMDModelBoneData& BoneData = ModelDataAsset->Bones[PMXBoneIndex];
	if (ModelDataAsset->Bones.IsValidIndex(BoneData.ParentBoneIndex))
	{
		return BoneData.Position - ModelDataAsset->Bones[BoneData.ParentBoneIndex].Position;
	}
	return BoneData.Position;
}

// 不受动画、附加变形和 IK 影响的骨骼只存一个静止变换。
static const FTransform& PMXLocalAt(const TArray<FTransform>& Track, int32 FrameIndex)
{
	return Track[Track.Num() == 1 ? 0 : FrameIndex];
}

static void BuildPMXSpaceComponentPoseForFrame(const UMMDModelDataAsset* ModelDataAsset, const TArray<TArray<FTransform>>& PMXLocalTransforms, int32 FrameIndex, TArray<FTransform>& OutComponentTransforms)
{
	const int32 NumPMXBones = ModelDataAsset ? ModelDataAsset->Bones.Num() : 0;
	OutComponentTransforms.SetNum(NumPMXBones);
	for (int32 PMXBoneIndex = 0; PMXBoneIndex < NumPMXBones; ++PMXBoneIndex)
	{
		const FTransform& LocalTransform = PMXLocalAt(PMXLocalTransforms[PMXBoneIndex], FrameIndex);
		const int32 ParentIndex = ModelDataAsset->Bones[PMXBoneIndex].ParentBoneIndex;
		OutComponentTransforms[PMXBoneIndex] = ModelDataAsset->Bones.IsValidIndex(ParentIndex)
			? LocalTransform * OutComponentTransforms[ParentIndex]
			: LocalTransform;
	}
}

static TArray<FMMDPMXSpaceRuntimeBone> BuildPMXSpaceRuntimeBones(const UMMDModelDataAsset* ModelDataAsset)
{
	TArray<FMMDPMXSpaceRuntimeBone> RuntimeBones;
	if (ModelDataAsset == nullptr)
	{
		return RuntimeBones;
	}

	RuntimeBones.Reserve(ModelDataAsset->Bones.Num());
	for (int32 PMXBoneIndex = 0; PMXBoneIndex < ModelDataAsset->Bones.Num(); ++PMXBoneIndex)
	{
		const FMMDModelBoneData& BoneData = ModelDataAsset->Bones[PMXBoneIndex];
		FMMDPMXSpaceRuntimeBone RuntimeBone;
		RuntimeBone.PMXBoneIndex = PMXBoneIndex;
		RuntimeBone.InheritParentPMXBoneIndex = BoneData.InheritParentIndex;
		RuntimeBone.DeformLayer = BoneData.DeformLayer;
		RuntimeBone.bInheritRotation = (BoneData.Flags & 0x0100) != 0;
		RuntimeBone.bInheritTranslation = (BoneData.Flags & 0x0200) != 0;
		RuntimeBone.InheritInfluence = BoneData.InheritInfluence;
		RuntimeBone.bHasIK = (BoneData.Flags & 0x0020) != 0;
		RuntimeBones.Add(RuntimeBone);
	}

	RuntimeBones.Sort([](const FMMDPMXSpaceRuntimeBone& A, const FMMDPMXSpaceRuntimeBone& B)
	{
		if (A.DeformLayer != B.DeformLayer)
		{
			return A.DeformLayer < B.DeformLayer;
		}
		if (A.bHasIK != B.bHasIK)
		{
			return !A.bHasIK && B.bHasIK;
		}
		return A.PMXBoneIndex < B.PMXBoneIndex;
	});

	return RuntimeBones;
}

static TArray<FMMDPMXSpaceIKChain> BuildPMXSpaceIKChains(const UMMDModelDataAsset* ModelDataAsset)
{
	TArray<FMMDPMXSpaceIKChain> Chains;
	if (ModelDataAsset == nullptr)
	{
		return Chains;
	}

	for (int32 PMXBoneIndex = 0; PMXBoneIndex < ModelDataAsset->Bones.Num(); ++PMXBoneIndex)
	{
		const FMMDModelBoneData& BoneData = ModelDataAsset->Bones[PMXBoneIndex];
		if ((BoneData.Flags & 0x0020) == 0 || BoneData.IKLinks.Num() == 0 || !ModelDataAsset->Bones.IsValidIndex(BoneData.IKTargetBoneIndex))
		{
			continue;
		}

		FMMDPMXSpaceIKChain Chain;
		Chain.PMXBoneIndex = PMXBoneIndex;
		Chain.TargetPMXBoneIndex = BoneData.IKTargetBoneIndex;
		Chain.IterationCount = FMath::Clamp(BoneData.IKLoopCount, 1, 256);
		Chain.AngleLimitRadians = BoneData.IKLimitAngle > SMALL_NUMBER ? BoneData.IKLimitAngle : PI;

		int32 FirstLinkIndex = 0;
		if (BoneData.IKLinks[0].LinkBoneIndex == BoneData.IKTargetBoneIndex && BoneData.IKLinks.Num() > 1)
		{
			FirstLinkIndex = 1;
		}

		for (int32 LinkIndex = FirstLinkIndex; LinkIndex < BoneData.IKLinks.Num(); ++LinkIndex)
		{
			const FMMDModelIKLinkData& SourceLink = BoneData.IKLinks[LinkIndex];
			if (!ModelDataAsset->Bones.IsValidIndex(SourceLink.LinkBoneIndex))
			{
				Chain.Links.Reset();
				break;
			}

			FMMDPMXSpaceIKChain::FLink Link;
			Link.PMXBoneIndex = SourceLink.LinkBoneIndex;
			Link.bHasLimit = SourceLink.bHasLimit;
			Link.LowerLimitRadians = SourceLink.LowerLimit;
			Link.UpperLimitRadians = SourceLink.UpperLimit;
			Chain.Links.Add(Link);
		}

		if (Chain.Links.Num() > 0)
		{
			Chains.Add(MoveTemp(Chain));
		}
	}

	return Chains;
}

static bool IsStandardMMDLegIKBoneName(const FString& BoneName)
{
	return BoneName == TEXT("\u53f3\u8db3\uff29\uff2b")
		|| BoneName == TEXT("\u5de6\u8db3\uff29\uff2b")
		|| BoneName == TEXT("\u53f3\u3064\u307e\u5148\uff29\uff2b")
		|| BoneName == TEXT("\u5de6\u3064\u307e\u5148\uff29\uff2b");
}

static bool IsStandardMMDLegIKBone(const UMMDModelDataAsset* ModelDataAsset, int32 PMXBoneIndex)
{
	if (ModelDataAsset == nullptr || !ModelDataAsset->Bones.IsValidIndex(PMXBoneIndex))
	{
		return false;
	}

	const FMMDModelBoneData& BoneData = ModelDataAsset->Bones[PMXBoneIndex];
	return IsStandardMMDLegIKBoneName(BoneData.NameJP) || IsStandardMMDLegIKBoneName(BoneData.NameEN);
}

static bool IsMMDArmOrHandBoneName(const FString& BoneName)
{
	return BoneName.Contains(TEXT("\u8155"))
		|| BoneName.Contains(TEXT("\u3072\u3058"))
		|| BoneName.Contains(TEXT("\u624b"))
		|| BoneName.Contains(TEXT("\u6307"))
		|| BoneName.Contains(TEXT("arm"), ESearchCase::IgnoreCase)
		|| BoneName.Contains(TEXT("elbow"), ESearchCase::IgnoreCase)
		|| BoneName.Contains(TEXT("hand"), ESearchCase::IgnoreCase)
		|| BoneName.Contains(TEXT("finger"), ESearchCase::IgnoreCase);
}

static bool IsMMDArmOrHandBone(const UMMDModelDataAsset* ModelDataAsset, int32 PMXBoneIndex)
{
	if (ModelDataAsset == nullptr || !ModelDataAsset->Bones.IsValidIndex(PMXBoneIndex))
	{
		return false;
	}

	const FMMDModelBoneData& BoneData = ModelDataAsset->Bones[PMXBoneIndex];
	return IsMMDArmOrHandBoneName(BoneData.NameJP) || IsMMDArmOrHandBoneName(BoneData.NameEN);
}

// PMX 单轴关节的其余两轴锁在零位。直接提取局部扭转，避免引入欧拉角的多解。
static FQuat LimitPMXHinge(const FQuat& Rotation, const FMMDPMXSpaceIKChain::FLink& Link)
{
	if (!Link.bHasLimit) return Rotation;
	int32 Axis = INDEX_NONE;
	for (int32 I = 0; I < 3; ++I)
	{
		const double Min = Link.LowerLimitRadians[I], Max = Link.UpperLimitRadians[I];
		if (Min == 0. && Max == 0.) continue;
		if (Axis != INDEX_NONE || Min > Max) return Rotation;
		Axis = I;
	}
	if (Axis == INDEX_NONE) return FQuat::Identity;
	FVector Direction = FVector::ZeroVector;
	Direction[Axis] = 1.;
	const double Twist = FVector::DotProduct(FVector(Rotation.X, Rotation.Y, Rotation.Z), Direction);
	double Angle = FMath::UnwindRadians(2. * FMath::Atan2(Twist, Rotation.W));
	const double Min = Link.LowerLimitRadians[Axis], Max = Link.UpperLimitRadians[Axis];
	if (Angle > Max && Angle - 2. * UE_DOUBLE_PI >= Min) Angle -= 2. * UE_DOUBLE_PI;
	if (Angle < Min && Angle + 2. * UE_DOUBLE_PI <= Max) Angle += 2. * UE_DOUBLE_PI;
	return FQuat(Direction, FMath::Clamp(Angle, Min, Max));
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDPMXIKHingeTest, "Ue5MMDTools.Studio.Physics.PMXIKHinge",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDPMXIKHingeTest::RunTest(const FString&)
{
	FMMDPMXSpaceIKChain::FLink Link;
	const FQuat Bend(FVector::ForwardVector, -.6);
	const FQuat Combined = FQuat(FVector::UpVector, .09) * Bend;
	TestTrue(TEXT("无约束保留原始旋转"), LimitPMXHinge(Combined, Link).Equals(Combined));
	Link.bHasLimit = true;
	Link.LowerLimitRadians.X = -1.;
	Link.UpperLimitRadians.X = -.01;
	TestTrue(TEXT("只允许局部 X 轴弯曲"), LimitPMXHinge(Combined, Link).Equals(Bend, 1.e-6));
	TestTrue(TEXT("等价四元数结果相同"), LimitPMXHinge(Combined * -1., Link).Equals(Bend, 1.e-6));
	TestTrue(TEXT("限制伸直角度"), LimitPMXHinge(FQuat::Identity, Link).Equals(FQuat(FVector::ForwardVector, -.01), 1.e-6));
	TestTrue(TEXT("限制最大弯曲角度"), LimitPMXHinge(FQuat(FVector::ForwardVector, -1.5), Link).Equals(FQuat(FVector::ForwardVector, -1.), 1.e-6));
	Link.LowerLimitRadians.Y = -.1;
	TestTrue(TEXT("多轴关节不套用单轴限制"), LimitPMXHinge(Combined, Link).Equals(Combined));
	return true;
}
#endif

// 避免每转动一个关节都重算头发、衣物等无关骨骼。按原始索引顺序求解所有链的共同祖先集。
struct FMMDIKPose
{
	TConstArrayView<int32> Bones;
	TConstArrayView<int32> Parents;
	TArray<FTransform> Components;

	void Refresh(const TArray<TArray<FTransform>>& Local, int32 Frame)
	{
		for (const int32 Bone : Bones)
		{
			const int32 Parent = Parents[Bone];
			const FTransform& Transform = PMXLocalAt(Local[Bone], Frame);
			Components[Bone] = Parents.IsValidIndex(Parent) ? Transform * Components[Parent] : Transform;
		}
	}
};

static void SolvePMXSpaceIKChainForFrame(const FMMDPMXSpaceIKChain& Chain, TArray<TArray<FTransform>>& PMXLocalTransforms, int32 FrameIndex, FMMDIKPose& Pose)
{
	const TArray<FTransform>& PMXComponentTransforms = Pose.Components;
	for (int32 IterationIndex = 0; IterationIndex < Chain.IterationCount; ++IterationIndex)
	{
		for (const FMMDPMXSpaceIKChain::FLink& Link : Chain.Links)
		{
			if (!PMXComponentTransforms.IsValidIndex(Link.PMXBoneIndex)
				|| !PMXComponentTransforms.IsValidIndex(Chain.TargetPMXBoneIndex)
				|| !PMXComponentTransforms.IsValidIndex(Chain.PMXBoneIndex))
			{
				continue;
			}

			const FVector LinkPosition = PMXComponentTransforms[Link.PMXBoneIndex].GetTranslation();
			const FVector EffectorVector = PMXComponentTransforms[Chain.TargetPMXBoneIndex].GetTranslation() - LinkPosition;
			const FVector GoalVector = PMXComponentTransforms[Chain.PMXBoneIndex].GetTranslation() - LinkPosition;
			if (EffectorVector.SizeSquared() <= KINDA_SMALL_NUMBER || GoalVector.SizeSquared() <= KINDA_SMALL_NUMBER)
			{
				continue;
			}

			FQuat DeltaRotation = FQuat::FindBetweenNormals(EffectorVector.GetSafeNormal(), GoalVector.GetSafeNormal());
			float DeltaAngle = 0.0f;
			FVector DeltaAxis = FVector::ForwardVector;
			DeltaRotation.ToAxisAndAngle(DeltaAxis, DeltaAngle);
			DeltaAngle = FMath::UnwindRadians(DeltaAngle);
			DeltaRotation = FQuat(DeltaAxis.GetSafeNormal(), FMath::Clamp(DeltaAngle, -Chain.AngleLimitRadians, Chain.AngleLimitRadians)).GetNormalized();

			FTransform NewComponentTransform = PMXComponentTransforms[Link.PMXBoneIndex];
			NewComponentTransform.SetRotation((DeltaRotation * NewComponentTransform.GetRotation()).GetNormalized());
			const int32 ParentIndex = Pose.Parents[Link.PMXBoneIndex];
			FTransform NewLocalTransform = Pose.Parents.IsValidIndex(ParentIndex)
				? NewComponentTransform.GetRelativeTransform(PMXComponentTransforms[ParentIndex])
				: NewComponentTransform;
			PMXLocalTransforms[Link.PMXBoneIndex][FrameIndex].SetRotation(
				LimitPMXHinge(NewLocalTransform.GetRotation().GetNormalized(), Link));
			Pose.Refresh(PMXLocalTransforms, FrameIndex);
		}
	}
}

static void ApplyPMXSpaceAppendAndIK(
	const UMMDModelDataAsset* ModelDataAsset,
	const TArray<FMMDPMXSpaceRuntimeBone>& RuntimeBones,
	const TArray<FMMDPMXSpaceIKChain>& IKChains,
	const TSet<int32>& PMXAppendBonesToEvaluate,
	TArray<TArray<FTransform>>& PMXLocalTransforms,
	int32 NumKeys)
{
	TMap<int32, const FMMDPMXSpaceIKChain*> IKChainByPMXBone;
	for (const FMMDPMXSpaceIKChain& Chain : IKChains)
	{
		if (IsStandardMMDLegIKBone(ModelDataAsset, Chain.PMXBoneIndex))
		{
			IKChainByPMXBone.Add(Chain.PMXBoneIndex, &Chain);
		}
	}

	if (IKChainByPMXBone.IsEmpty()) return;

	TArray<int32> Parents;
	Parents.Reserve(ModelDataAsset->Bones.Num());
	for (const FMMDModelBoneData& Bone : ModelDataAsset->Bones) Parents.Add(Bone.ParentBoneIndex);
	TBitArray<> Required(false, Parents.Num());
	const auto AddAncestors = [&](int32 Index)
	{
		while (Parents.IsValidIndex(Index) && !Required[Index])
		{
			Required[Index] = true;
			Index = Parents[Index];
		}
	};
	for (const auto& Entry : IKChainByPMXBone)
	{
		AddAncestors(Entry.Key);
		AddAncestors(Entry.Value->TargetPMXBoneIndex);
		for (const auto& Link : Entry.Value->Links) AddAncestors(Link.PMXBoneIndex);
	}
	bool bParentFirst = true;
	TArray<int32> PoseBones;
	for (TConstSetBitIterator<> It(Required); It; ++It)
	{
		const int32 Index = It.GetIndex();
		PoseBones.Add(Index);
		bParentFirst &= Parents[Index] < Index;
	}
	struct FStep
	{
		FMMDPMXSpaceRuntimeBone Bone;
		const FMMDPMXSpaceIKChain* Chain;
		bool bAppend;
		FVector RestPosition;
	};
	TArray<FStep> Steps;
	for (const FMMDPMXSpaceRuntimeBone& Bone : RuntimeBones)
	{
		const bool bAppend = PMXAppendBonesToEvaluate.Contains(Bone.PMXBoneIndex)
			&& Parents.IsValidIndex(Bone.InheritParentPMXBoneIndex);
		const auto* Chain = IKChainByPMXBone.FindRef(Bone.PMXBoneIndex);
		if (bAppend || Chain)
		{
			Steps.Add({Bone, Chain, bAppend, bAppend
				? GetPMXRestLocalTranslation(ModelDataAsset, Bone.InheritParentPMXBoneIndex) : FVector::ZeroVector});
		}
	}

	// 每块只写自己的帧。父骨后置的旧模型沿用原先的逐帧顺序，保持其历史求值语义。
	const int32 BlockSize = bParentFirst ? 24 : FMath::Max(1, NumKeys);
	ParallelFor(FMath::DivideAndRoundUp(NumKeys, BlockSize), [&](int32 Block)
	{
		FMMDIKPose Pose{PoseBones, Parents, {}};
		Pose.Components.SetNum(Parents.Num());
		const int32 End = FMath::Min((Block + 1) * BlockSize, NumKeys);
		for (int32 Frame = Block * BlockSize; Frame < End; ++Frame)
		{
			Pose.Refresh(PMXLocalTransforms, Frame);
			for (const FStep& Step : Steps)
			{
				const auto& Bone = Step.Bone;
				if (Step.bAppend)
				{
					FTransform& Local = PMXLocalTransforms[Bone.PMXBoneIndex][Frame];
					const FTransform& Parent = PMXLocalAt(PMXLocalTransforms[Bone.InheritParentPMXBoneIndex], Frame);
					if (Bone.bInheritTranslation)
						Local.AddToTranslation((Parent.GetTranslation() - Step.RestPosition) * Bone.InheritInfluence);
					if (Bone.bInheritRotation)
					{
						const FQuat Delta = FQuat::Slerp(FQuat::Identity, Parent.GetRotation(), FMath::Clamp(Bone.InheritInfluence, 0.0f, 1.0f)).GetNormalized();
						Local.SetRotation((Local.GetRotation() * Delta).GetNormalized());
					}
					Pose.Refresh(PMXLocalTransforms, Frame);
				}
				if (Step.Chain) SolvePMXSpaceIKChainForFrame(*Step.Chain, PMXLocalTransforms, Frame, Pose);
			}
		}
	});
}

static void BuildReferenceComponentTransforms(const FReferenceSkeleton& RefSkeleton, const TArray<FTransform>& RefPose, TArray<FTransform>& OutComponentTransforms)
{
	const int32 NumBones = RefSkeleton.GetNum();
	OutComponentTransforms.SetNum(NumBones);
	for (int32 BoneIndex = 0; BoneIndex < NumBones; ++BoneIndex)
	{
		const FTransform& LocalTransform = RefPose.IsValidIndex(BoneIndex) ? RefPose[BoneIndex] : FTransform::Identity;
		const int32 ParentIndex = RefSkeleton.GetParentIndex(BoneIndex);
		OutComponentTransforms[BoneIndex] = ParentIndex != INDEX_NONE
			? LocalTransform * OutComponentTransforms[ParentIndex]
			: LocalTransform;
	}
}

static FTransform ConvertPMXComponentTransformToUE(const FTransform& PMXComponentTransform, float Scale)
{
	const FVector UETranslation = ConvertMMDPositionToUnreal(PMXComponentTransform.GetTranslation(), Scale);
	const FQuat UERotation = ConvertMMDQuatToUnreal(PMXComponentTransform.GetRotation()).GetNormalized();
	return FTransform(UERotation, UETranslation, FVector::OneVector);
}

static bool EvaluateMMDModelDataPoseToLocalTransforms(
	const VMDData& VmdData,
	const UMMDModelDataAsset* ModelDataAsset,
	const FReferenceSkeleton& RefSkeleton,
	const TArray<FTransform>& RefPose,
	const FMMDAnimationImportSettings& Settings,
	int32 NumKeys,
	TArray<TArray<FTransform>>& OutLocalTransforms,
	TSet<FName>& OutTracksToWrite,
	FMMDIKDebugLog* DebugLog)
{
	if (ModelDataAsset == nullptr || ModelDataAsset->Bones.Num() == 0)
	{
		return false;
	}

	TMap<int32, TArray<FResolvedVMDBoneKey>> PMXTrackMap;
	if (!BuildPMXResolvedBoneKeyMap(VmdData, ModelDataAsset, PMXTrackMap))
	{
		return false;
	}

	OutTracksToWrite.Reset();
	const int32 NumBones = RefSkeleton.GetNum();
	const int32 NumPMXBones = ModelDataAsset->Bones.Num();

	TArray<TArray<FTransform>> PMXLocalTransforms;
	PMXLocalTransforms.SetNum(NumPMXBones);
	for (int32 PMXBoneIndex = 0; PMXBoneIndex < NumPMXBones; ++PMXBoneIndex)
	{
		const FVector RestLocalTranslation = GetPMXRestLocalTranslation(ModelDataAsset, PMXBoneIndex);
		PMXLocalTransforms[PMXBoneIndex].Init(FTransform(FQuat::Identity, RestLocalTranslation, FVector::OneVector),
			PMXTrackMap.Contains(PMXBoneIndex) ? NumKeys : 1);
	}

	int32 MappedTrackCount = 0;
	int32 MissingUETrackCount = 0;
	TArray<int32> PMXToSkeleton;
	PMXToSkeleton.SetNum(NumPMXBones);
	for (int32 PMXBoneIndex = 0; PMXBoneIndex < NumPMXBones; ++PMXBoneIndex)
	{
		PMXToSkeleton[PMXBoneIndex] = ResolveModelDataBoneToSkeletonIndex(ModelDataAsset->Bones[PMXBoneIndex], RefSkeleton);
	}

	for (const TPair<int32, TArray<FResolvedVMDBoneKey>>& Pair : PMXTrackMap)
	{
		const int32 PMXBoneIndex = Pair.Key;
		if (!ModelDataAsset->Bones.IsValidIndex(PMXBoneIndex))
		{
			continue;
		}

		const FMMDModelBoneData& BoneData = ModelDataAsset->Bones[PMXBoneIndex];
		const int32 UEBoneIndex = PMXToSkeleton.IsValidIndex(PMXBoneIndex) ? PMXToSkeleton[PMXBoneIndex] : INDEX_NONE;
		if (UEBoneIndex == INDEX_NONE)
		{
			++MissingUETrackCount;
			continue;
		}

		const TArray<FResolvedVMDBoneKey>& Keys = Pair.Value;
		const FVector RestLocalTranslation = GetPMXRestLocalTranslation(ModelDataAsset, PMXBoneIndex);
		for (int32 FrameIndex = 0; FrameIndex < NumKeys; ++FrameIndex)
		{
			FVector RawMMDPosition = FVector::ZeroVector;
			FQuat RawMMDRotation = FQuat::Identity;
			SampleResolvedVMDTrackAtFrame(Keys, FrameIndex, RawMMDPosition, RawMMDRotation);
			const FVector PMXTranslation = RestLocalTranslation + ConvertMMDLocalTranslationToPMXSpace(RawMMDPosition, BoneData);
			const FQuat PMXRotation = ConvertMMDLocalRotationToPMXSpace(RawMMDRotation, BoneData);
			PMXLocalTransforms[PMXBoneIndex][FrameIndex].SetTranslation(PMXTranslation);
			PMXLocalTransforms[PMXBoneIndex][FrameIndex].SetRotation(PMXRotation.GetNormalized());
		}
		++MappedTrackCount;
	}

	const TArray<FMMDPMXSpaceRuntimeBone> PMXRuntimeBones = Settings.bBakeMMDIKToFK
		? BuildPMXSpaceRuntimeBones(ModelDataAsset)
		: TArray<FMMDPMXSpaceRuntimeBone>();
	const TArray<FMMDPMXSpaceIKChain> PMXIKChains = Settings.bBakeMMDIKToFK
		? BuildPMXSpaceIKChains(ModelDataAsset)
		: TArray<FMMDPMXSpaceIKChain>();
	TSet<int32> PMXLegIKAffectedBones;
	for (const FMMDPMXSpaceIKChain& Chain : PMXIKChains)
	{
		if (!IsStandardMMDLegIKBone(ModelDataAsset, Chain.PMXBoneIndex))
		{
			continue;
		}

		PMXLegIKAffectedBones.Add(Chain.PMXBoneIndex);
		PMXLegIKAffectedBones.Add(Chain.TargetPMXBoneIndex);
		for (const FMMDPMXSpaceIKChain::FLink& Link : Chain.Links)
		{
			PMXLegIKAffectedBones.Add(Link.PMXBoneIndex);
		}
	}

	TSet<int32> PMXIKAppendBones;
	for (const FMMDPMXSpaceRuntimeBone& RuntimeBone : PMXRuntimeBones)
	{
		if ((RuntimeBone.bInheritRotation || RuntimeBone.bInheritTranslation)
			&& PMXLegIKAffectedBones.Contains(RuntimeBone.InheritParentPMXBoneIndex))
		{
			PMXIKAppendBones.Add(RuntimeBone.PMXBoneIndex);
		}
	}

	TSet<int32> PMXBonesToWrite;
	for (const TPair<int32, TArray<FResolvedVMDBoneKey>>& Pair : PMXTrackMap)
	{
		PMXBonesToWrite.Add(Pair.Key);
	}

	TSet<int32> PMXIKAffectedBones = PMXLegIKAffectedBones;
	for (const int32 PMXBoneIndex : PMXIKAppendBones)
	{
		PMXIKAffectedBones.Add(PMXBoneIndex);
	}

	for (const int32 PMXBoneIndex : PMXIKAffectedBones)
	{
		PMXBonesToWrite.Add(PMXBoneIndex);
		TArray<FTransform>& Track = PMXLocalTransforms[PMXBoneIndex];
		if (Track.Num() == 1 && NumKeys > 1)
		{
			const FTransform Rest = Track[0];
			Track.Init(Rest, NumKeys);
		}
	}

	if (Settings.bBakeMMDIKToFK)
	{
		ApplyPMXSpaceAppendAndIK(ModelDataAsset, PMXRuntimeBones, PMXIKChains, PMXIKAppendBones, PMXLocalTransforms, NumKeys);
	}

	// 仅写出真正会交给动画控制器的轨道。详细诊断需要完整骨架，按需保留。
	const bool bFullPose = UE_LOG_ACTIVE(LogTemp, Verbose);
	OutLocalTransforms.SetNum(NumBones);
	TBitArray<> NeededUE(bFullPose, NumBones);
	TArray<int32> WriteBones;
	for (int32 Index = 0; Index < NumPMXBones; ++Index)
	{
		const int32 Bone = PMXToSkeleton[Index];
		if (!OutLocalTransforms.IsValidIndex(Bone) || (!bFullPose && !PMXBonesToWrite.Contains(Index))) continue;
		if (!OutLocalTransforms[Bone].IsEmpty()) continue;
		OutLocalTransforms[Bone].SetNum(NumKeys);
		WriteBones.Add(Bone);
		NeededUE[Bone] = true;
		const int32 Parent = RefSkeleton.GetParentIndex(Bone);
		if (Parent != INDEX_NONE) NeededUE[Parent] = true;
	}
	if (bFullPose)
	{
		for (int32 Index = 0; Index < NumBones; ++Index)
			if (OutLocalTransforms[Index].IsEmpty())
				OutLocalTransforms[Index].Init(RefPose.IsValidIndex(Index) ? RefPose[Index] : FTransform::Identity, NumKeys);
	}

	TArray<int32> ConvertBones;
	for (int32 Index = 0; Index < NumPMXBones; ++Index)
	{
		const int32 Bone = PMXToSkeleton[Index];
		if (NeededUE.IsValidIndex(Bone) && NeededUE[Bone]) ConvertBones.Add(Index);
	}
	TArray<FTransform> PMXComponentTransforms;
	TArray<FTransform> UEComponentTransforms;
	BuildReferenceComponentTransforms(RefSkeleton, RefPose, UEComponentTransforms);
	for (int32 FrameIndex = 0; FrameIndex < NumKeys; ++FrameIndex)
	{
		BuildPMXSpaceComponentPoseForFrame(ModelDataAsset, PMXLocalTransforms, FrameIndex, PMXComponentTransforms);
		for (const int32 Index : ConvertBones)
		{
			UEComponentTransforms[PMXToSkeleton[Index]] = ConvertPMXComponentTransformToUE(PMXComponentTransforms[Index], Settings.PositionScale);
		}
		for (const int32 Bone : WriteBones)
		{
			const int32 Parent = RefSkeleton.GetParentIndex(Bone);
			const FTransform& ParentComponent = UEComponentTransforms.IsValidIndex(Parent) ? UEComponentTransforms[Parent] : FTransform::Identity;
			OutLocalTransforms[Bone][FrameIndex] = UEComponentTransforms[Bone].GetRelativeTransform(ParentComponent);
		}
	}

	int32 ArmHandOriginalTrackCount = 0;
	int32 ArmHandExtraWriteCount = 0;
	for (const int32 PMXBoneIndex : PMXBonesToWrite)
	{
		if (!IsMMDArmOrHandBone(ModelDataAsset, PMXBoneIndex))
		{
			continue;
		}
		if (PMXTrackMap.Contains(PMXBoneIndex))
		{
			++ArmHandOriginalTrackCount;
		}
		else
		{
			++ArmHandExtraWriteCount;
		}
	}

	for (const int32 PMXBoneIndex : PMXBonesToWrite)
	{
		const int32 UEBoneIndex = PMXToSkeleton.IsValidIndex(PMXBoneIndex) ? PMXToSkeleton[PMXBoneIndex] : INDEX_NONE;
		if (UEBoneIndex != INDEX_NONE)
		{
			OutTracksToWrite.Add(RefSkeleton.GetBoneName(UEBoneIndex));
		}
	}

	if (DebugLog != nullptr)
	{
		DebugLog->LogAlways(FString::Printf(TEXT("MMD ModelData PMX-space evaluator | PMXBones=%d | PMXTracks=%d | MappedTracks=%d | MissingUETracks=%d | PMXRuntime=%d | PMXIK=%d | WriteSelectedBones=%d | IKAppendBones=%d | ArmHandTracks=%d | ArmHandExtra=%d"),
			ModelDataAsset->Bones.Num(),
			PMXTrackMap.Num(),
			MappedTrackCount,
			MissingUETrackCount,
			PMXRuntimeBones.Num(),
			PMXIKChains.Num(),
			OutTracksToWrite.Num(),
			PMXIKAffectedBones.Num(),
			ArmHandOriginalTrackCount,
			ArmHandExtraWriteCount));
	}

	return OutTracksToWrite.Num() > 0;
}

int32 BuildMorphTargetsFromPMX(USkeletalMesh* SkeletalMesh, const PMXDatas& PMXInfo)
{
#if WITH_EDITOR
	if (SkeletalMesh == nullptr)
	{
		return 0;
	}

	FSkeletalMeshModel* ImportedModel = SkeletalMesh->GetImportedModel();
	if (ImportedModel == nullptr || ImportedModel->LODModels.Num() == 0)
	{
		UE_LOG(LogTemp, Warning, TEXT("PMX Morph: SkeletalMesh has no imported LOD model."));
		return 0;
	}

	const FSkeletalMeshLODModel& BaseLODModel = ImportedModel->LODModels[0];
	const FSkeletalMeshLODInfo* LODInfo = SkeletalMesh->GetLODInfo(0);
	const float PositionThreshold = LODInfo ? LODInfo->BuildSettings.MorphThresholdPosition : UE_THRESH_POINTS_ARE_NEAR;

	// 大部分 PMX 顶点只映射一次，内联首个索引，避免为每个顶点分配堆内存。
	TArray<TArray<uint32, TInlineAllocator<1>>> PMXVertexToRenderVertices;
	PMXVertexToRenderVertices.SetNum(PMXInfo.ModelVertices.Num());
	const int32 BaseVertexCount = BaseLODModel.NumVertices;
	int32 MappedRenderVertexCount = 0;

	if (BaseLODModel.MeshToImportVertexMap.Num() == BaseVertexCount)
	{
		for (int32 RenderVertexIndex = 0; RenderVertexIndex < BaseLODModel.MeshToImportVertexMap.Num(); ++RenderVertexIndex)
		{
			const int32 PMXVertexIndex = BaseLODModel.MeshToImportVertexMap[RenderVertexIndex];
			if (PMXVertexToRenderVertices.IsValidIndex(PMXVertexIndex))
			{
				PMXVertexToRenderVertices[PMXVertexIndex].Add(static_cast<uint32>(RenderVertexIndex));
				++MappedRenderVertexCount;
			}
		}
	}
	else if (BaseLODModel.GetRawPointIndices().Num() == BaseVertexCount)
	{
		const TArray<uint32>& RawPointIndices = BaseLODModel.GetRawPointIndices();
		for (int32 RenderVertexIndex = 0; RenderVertexIndex < RawPointIndices.Num(); ++RenderVertexIndex)
		{
			const int32 PMXVertexIndex = static_cast<int32>(RawPointIndices[RenderVertexIndex]);
			if (PMXVertexToRenderVertices.IsValidIndex(PMXVertexIndex))
			{
				PMXVertexToRenderVertices[PMXVertexIndex].Add(static_cast<uint32>(RenderVertexIndex));
				++MappedRenderVertexCount;
			}
		}
	}

	if (MappedRenderVertexCount == 0)
	{
		UE_LOG(LogTemp, Warning, TEXT("PMX Morph: no LOD import-vertex map found; falling back to raw PMX vertex indices. Morphs may deform incorrectly."));
	}
	else
	{
		UE_LOG(LogTemp, Log, TEXT("PMX Morph: mapped %d render vertices back to %d PMX vertices."), MappedRenderVertexCount, PMXInfo.ModelVertices.Num());
	}

	int32 ImportedMorphCount = 0;
	int32 SkippedMorphCount = 0;
	int32 MissingMappedVertexCount = 0;
	bool bNeedInitMorphTargets = false;
	auto ConvertMorphOffsetToUnreal = [](const FVector& PMXVector) -> FVector3f
	{
		FVector3f TempPos(PMXVector.Z * 8.0f, PMXVector.X * 8.0f, PMXVector.Y * 8.0f);
		return FVector3f(TempPos.Y, -TempPos.X, TempPos.Z);
	};

	for (const FPMXMorph& Morph : PMXInfo.ModelMorphs)
	{
		if (Morph.MorphType != 1)
		{
			++SkippedMorphCount;
			continue;
		}

		const FString PreferredName = !Morph.NameJP.IsEmpty() ? Morph.NameJP : Morph.NameEN;
		if (PreferredName.IsEmpty())
		{
			++SkippedMorphCount;
			continue;
		}

		TArray<FMorphTargetDelta> Deltas;
		Deltas.Reserve(Morph.Vertices.Num() * 2);
		TSet<uint32> AddedSourceIndices;

		for (const FPMXMorphVertex& MorphVertex : Morph.Vertices)
		{
			if (!PMXInfo.ModelVertices.IsValidIndex(MorphVertex.VertexIndex))
			{
				continue;
			}

			const FVector3f PositionDelta = ConvertMorphOffsetToUnreal(MorphVertex.PositionOffset);
			if (PositionDelta.IsNearlyZero())
			{
				continue;
			}

			TConstArrayView<uint32> RenderVertexIndices = PMXVertexToRenderVertices[MorphVertex.VertexIndex];
			const uint32 FallbackIndex = static_cast<uint32>(MorphVertex.VertexIndex);
			if (RenderVertexIndices.IsEmpty())
			{
				++MissingMappedVertexCount;
				if (MorphVertex.VertexIndex < BaseVertexCount)
				{
					RenderVertexIndices = MakeArrayView(&FallbackIndex, 1);
				}
			}

			for (const uint32 RenderVertexIndex : RenderVertexIndices)
			{
				if (AddedSourceIndices.Contains(RenderVertexIndex))
				{
					continue;
				}

				FMorphTargetDelta Delta;
				Delta.SourceIdx = RenderVertexIndex;
				Delta.PositionDelta = PositionDelta;
				Delta.TangentZDelta = FVector3f::ZeroVector;
				Deltas.Add(Delta);
				AddedSourceIndices.Add(RenderVertexIndex);
			}
		}

		if (Deltas.Num() == 0)
		{
			++SkippedMorphCount;
			continue;
		}

		const FName MorphTargetName(*PreferredName);
		UMorphTarget* MorphTarget = SkeletalMesh->FindMorphTarget(MorphTargetName);
		if (MorphTarget == nullptr)
		{
			MorphTarget = NewObject<UMorphTarget>(SkeletalMesh, MorphTargetName);
		}

		if (MorphTarget == nullptr)
		{
			++SkippedMorphCount;
			continue;
		}

		MorphTarget->PopulateDeltas(Deltas, 0, BaseLODModel.Sections, false, false, PositionThreshold);
		if (MorphTarget->HasValidData())
		{
			bNeedInitMorphTargets |= SkeletalMesh->RegisterMorphTarget(MorphTarget, false);
			++ImportedMorphCount;
		}
		else
		{
			++SkippedMorphCount;
		}
	}

	// 这里只刷新 Morph 名称映射，不在网格构建中途触发异步 RenderData 重建。
	// 中途启动 SkinnedAsset 编译后再 SavePackage 会让保存流程等待尚未完成的网格，造成导入卡死。
	if (bNeedInitMorphTargets)
	{
		SkeletalMesh->InitMorphTargets();
	}

	UE_LOG(LogTemp, Log, TEXT("PMX Morph: imported %d vertex morph targets, skipped %d non-imported morphs, missing mapped vertices %d."), ImportedMorphCount, SkippedMorphCount, MissingMappedVertexCount);
	return ImportedMorphCount;
#else
	(void)SkeletalMesh;
	(void)PMXInfo;
	return 0;
#endif
}
// 贴图导入去重缓存：MMD 模型多个材质共享同一贴图文件（base/sphere/toon 也常复用），
// 按源路径缓存已导入贴图，避免重复解码/压缩。弱引用防悬挂，GC 后自动重导。
// 缓存只在单次导入批次内有效（BuildSkeletalMeshFromPMX 开头 Reset），跨批次重导仍取新内容。
struct FMMDTextureImportCache
{
	TMap<FString, TWeakObjectPtr<UTexture2D>> BySourcePath;
	TMap<FString, FString> SourceByTargetName; // 目标包名 → 源路径（同名文件冲突检测）
};
static FMMDTextureImportCache GMMDTextureImportCache;

// 同图集的材质可以使用不同透明区域，只保留 alpha 通道供逐槽覆盖判定。
struct FMMDTextureAlphaPixels
{
	static constexpr int32 TileSize = 16;
	int32 Width = 0;
	int32 Height = 0;
	TArray64<uint8> Alpha;
	TArray<uint8> MinimumAlphaTiles;
	bool bFullyOpaque = false;
};
struct FMMDAlphaCoverageCache
{
	TMap<TWeakObjectPtr<UTexture2D>, FMMDTextureAlphaPixels> ByTexture;
};
static FMMDAlphaCoverageCache GMMDAlphaCoverageCache;
static void ResetMMDAlphaCoverageCache() { GMMDAlphaCoverageCache.ByTexture.Empty(); }

static void ResetMMDTextureImportCache() { GMMDTextureImportCache = FMMDTextureImportCache(); ResetMMDAlphaCoverageCache(); }

UTexture2D* CreateTextureFromFile(const FString& TexturePath, const FString& OutPath, const FString& AssetName) {

	if (!FPaths::FileExists(TexturePath))
	{
		UE_LOG(LogTemp, Warning, TEXT("Texture file does not exist: %s"), *TexturePath);
		return nullptr;
	}

	// 去重缓存：单次导入批次内按源路径去重（见 GMMDTextureImportCache 说明）
	{
		if (TWeakObjectPtr<UTexture2D>* Found = GMMDTextureImportCache.BySourcePath.Find(TexturePath))
		{
			if (Found->IsValid())
			{
				return Found->Get();
			}
		}
	}

	FString CleanAssetName = FixMMDName(AssetName, TEXT("M_"));

	FString SafeOutPath = FixMMDName(OutPath);
	if (!SafeOutPath.EndsWith(TEXT("/"))) {
		SafeOutPath += TEXT("/");
	}
	FString PackageName = SafeOutPath + CleanAssetName;

	// 不同目录下的同名贴图会映射到同一目标包名：加序号避免第二个材质绑错贴图
	if (const FString* ExistingSource = GMMDTextureImportCache.SourceByTargetName.Find(PackageName))
	{
		if (*ExistingSource != TexturePath)
		{
			for (int32 Suffix = 2; ; ++Suffix)
			{
				FString Candidate = SafeOutPath + CleanAssetName + FString::Printf(TEXT("_%d"), Suffix);
				Candidate = Candidate.Replace(TEXT("//"), TEXT("/"));
				if (!GMMDTextureImportCache.SourceByTargetName.Contains(Candidate))
				{
					PackageName = Candidate;
					break;
				}
			}
		}
	}

	PackageName = PackageName.Replace(TEXT("//"), TEXT("/"));

	if (PackageName.Contains(TEXT(" "))) {
		UE_LOG(LogTemp, Error, TEXT("包名仍然包含空格，这会导致错误: %s"), *PackageName);
		return nullptr;
	}
	UTextureFactory::SuppressImportOverwriteDialog(true);
	UTextureFactory* TextureFactory = NewObject<UTextureFactory>();
	TextureFactory->bCreateMaterial = false;

	TArray<uint8> FileData;
	if (!FFileHelper::LoadFileToArray(FileData, *TexturePath)) {
		UE_LOG(LogTemp, Warning, TEXT("Failed to load texture file: %s"), *TexturePath);
		return nullptr;
	}

	UPackage* Package = CreatePackage(*PackageName);
	if (!Package) {
		UE_LOG(LogTemp, Error, TEXT("CreatePackage failed: %s"), *PackageName);
		return nullptr;
	}

	const FString Extension = FPaths::GetExtension(TexturePath).ToLower();
	if (Extension == TEXT("bmp"))
	{
		TArray<uint8> DecodedPixels;
		int32 Width = 0;
		int32 Height = 0;
		if (DecodeBmpToBGRA8(FileData, DecodedPixels, Width, Height))
		{
			UTexture2D* BmpTexture = CreateTextureFromBGRA8(Package, CleanAssetName, DecodedPixels, Width, Height);
			if (BmpTexture)
			{
				FAssetRegistryModule::AssetCreated(BmpTexture);
				Package->MarkPackageDirty();
				GMMDTextureImportCache.BySourcePath.Add(TexturePath, BmpTexture);
				GMMDTextureImportCache.SourceByTargetName.Add(PackageName, TexturePath);
				UE_LOG(LogTemp, Verbose, TEXT("Successfully imported BMP texture: %s (%dx%d)"), *PackageName, Width, Height);
				return BmpTexture;
			}
		}
	}

	const uint8* FileBuffer = FileData.GetData();

	UTexture2D* ImportedTexture = Cast<UTexture2D>(TextureFactory->FactoryCreateBinary(
		UTexture2D::StaticClass(),
		Package,
		FName(*CleanAssetName),  // 使用清理后的名称
		RF_Public | RF_Standalone,
		nullptr,
		*FPaths::GetExtension(TexturePath),
		FileBuffer,
		FileBuffer + FileData.Num(),
		nullptr)
	);

	if (ImportedTexture) {
		FAssetRegistryModule::AssetCreated(ImportedTexture);
		Package->MarkPackageDirty();
		GMMDTextureImportCache.BySourcePath.Add(TexturePath, ImportedTexture);
		GMMDTextureImportCache.SourceByTargetName.Add(PackageName, TexturePath);
		UE_LOG(LogTemp, Verbose, TEXT("Successfully imported texture: %s"), *PackageName);
	}
	else {
		if (Extension == TEXT("bmp"))
		{
			TArray<uint8> DecodedPixels;
			int32 Width = 0;
			int32 Height = 0;
			if (DecodeBmpToBGRA8(FileData, DecodedPixels, Width, Height))
			{
				ImportedTexture = CreateTextureFromBGRA8(Package, CleanAssetName, DecodedPixels, Width, Height);
				if (ImportedTexture)
				{
					FAssetRegistryModule::AssetCreated(ImportedTexture);
					Package->MarkPackageDirty();
					GMMDTextureImportCache.BySourcePath.Add(TexturePath, ImportedTexture);
					GMMDTextureImportCache.SourceByTargetName.Add(PackageName, TexturePath);
					UE_LOG(LogTemp, Verbose, TEXT("Successfully imported BMP texture via fallback: %s (%dx%d)"), *PackageName, Width, Height);
				}
			}
		}

		if (!ImportedTexture)
		{
			UE_LOG(LogTemp, Warning, TEXT("Failed to import texture: %s"), *PackageName);
		}
	}

	return ImportedTexture;
}

static void SetScalarParameterIfPresent(UMaterialInstanceConstant* MaterialInstance, const FName& ParameterName, float Value)
{
	FMaterialParameterInfo ParamInfo(ParameterName);
	MaterialInstance->SetScalarParameterValueEditorOnly(ParamInfo, Value);
}

static void SetVectorParameterIfPresent(UMaterialInstanceConstant* MaterialInstance, const FName& ParameterName, const FLinearColor& Value)
{
	FMaterialParameterInfo ParamInfo(ParameterName);
	MaterialInstance->SetVectorParameterValueEditorOnly(ParamInfo, Value);
}

static void SetTextureParameterIfPresent(UMaterialInstanceConstant* MaterialInstance, const FName& ParameterName, UTexture* Texture)
{
	if (!MaterialInstance || !Texture)
	{
		return;
	}
	FMaterialParameterInfo ParamInfo(ParameterName);
	MaterialInstance->SetTextureParameterValueEditorOnly(ParamInfo, Texture);
}

static UMaterialInterface* LoadMMDBaseParent(const TCHAR* AssetName)
{
	const FString ParentPath = FString::Printf(TEXT("/Ue5MMDTools/Resources/MaterialInstance/%s.%s"), AssetName, AssetName);
	UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, *ParentPath);
	if (!Parent)
	{
		UE_LOG(LogTemp, Error, TEXT("Failed to load MMD base parent from path: %s"), *ParentPath);
	}
	return Parent;
}

static UMaterialInterface* LoadMMDOpaqueParent()      { return LoadMMDBaseParent(TEXT("M_MMD_Base_Opaque")); }
static UMaterialInterface* LoadMMDMaskedParent()      { return LoadMMDBaseParent(TEXT("M_MMD_Base_Masked")); }
static UMaterialInterface* LoadMMDTransparentParent() { return LoadMMDBaseParent(TEXT("M_MMD_Base_Transparent")); }
static UMaterialInterface* LoadMMDStandardOpaqueParent()      { return LoadMMDBaseParent(TEXT("M_MMDStandard_Opaque")); }
static UMaterialInterface* LoadMMDStandardTranslucentParent() { return LoadMMDBaseParent(TEXT("M_MMDStandard_Translucent")); }

// MMDStandard 材质导入开关（定义；见 TMMDMeshBuilder.h）。
bool TMMDMeshBuilder::bUseStandardMaterials = true;

// MMDStandard 共享 toon 内置 ramp（T_MMDToon01~10，由 Scripts/MMDStandard/CreateToonRampTextures.py 生成）。
static UTexture2D* LoadSharedToonRamp(int32 ToonNumber)
{
    const int32 Clamped = FMath::Clamp(ToonNumber, 0, 9);
    const FString RampName = FString::Printf(TEXT("T_MMDToon%02d"), Clamped + 1);
    return LoadObject<UTexture2D>(nullptr, *FString::Printf(
        TEXT("/Ue5MMDTools/Resources/ToonRamps/%s.%s"), *RampName, *RampName));
}

// 按部位分流：PMX 材质名命中 眼/发/脸 时挂特化父材质（M_MMD_Eye / M_MMD_Hair / M_MMD_Face）。
// 透明判定优先（头发阴影贴图 HS.png 等仍走 Transparent）；特化仅在不透明时生效；
// 特化父材质加载失败一律回退基础父材质，保证不漏连。
static UMaterialInterface* LoadMMDPartParent(const FString& MaterialName, bool bNeedsAlphaEvaluation)
{
	if (!bNeedsAlphaEvaluation)
	{
		const FString Lower = MaterialName.ToLower();
		static const TCHAR* EyeKeys[]  = { TEXT("eye"), TEXT("目"), TEXT("瞳"), TEXT("iris"), TEXT("虹彩") };
		static const TCHAR* HairKeys[] = { TEXT("hair"), TEXT("髪"), TEXT("发"), TEXT("发"), TEXT("前发") };
		static const TCHAR* FaceKeys[] = { TEXT("face"), TEXT("顔"), TEXT("颜"), TEXT("kao"), TEXT("肌"), TEXT("skin") };

		// 眼优先（部分模型眼睛材质同时带 face 字样）；发次之；脸最后
		for (const TCHAR* K : EyeKeys)
		{
			if (Lower.Contains(K))
			{
				if (UMaterialInterface* P = LoadMMDBaseParent(TEXT("M_MMD_Eye"))) { return P; }
				break;
			}
		}
		for (const TCHAR* K : HairKeys)
		{
			if (Lower.Contains(K))
			{
				if (UMaterialInterface* P = LoadMMDBaseParent(TEXT("M_MMD_Hair"))) { return P; }
				break;
			}
		}
		for (const TCHAR* K : FaceKeys)
		{
			if (Lower.Contains(K))
			{
				if (UMaterialInterface* P = LoadMMDBaseParent(TEXT("M_MMD_Face"))) { return P; }
				break;
			}
		}
	}
	return bNeedsAlphaEvaluation ? LoadMMDTransparentParent() : LoadMMDOpaqueParent();
}

struct FMMDUsedTextureAlpha
{
	int32 Samples = 0;
	int32 NonOpaqueSamples = 0;
	int32 SoftSamples = 0;
	int32 AlphaTriangles = 0;
	float MinAlpha = 255.0f;
	float MaxAlpha = 0.0f;

	void AddSample(float Alpha)
	{
		++Samples;
		NonOpaqueSamples += Alpha < 254.5f;
		SoftSamples += Alpha > 1.0f && Alpha < 254.0f;
		MinAlpha = FMath::Min(MinAlpha, Alpha);
		MaxAlpha = FMath::Max(MaxAlpha, Alpha);
	}
};

static const FMMDTextureAlphaPixels* GetMMDTextureAlphaPixels(UTexture2D* Texture)
{
	if (!Texture || !Texture->Source.IsValid() || Texture->Source.GetNumMips() == 0
		|| Texture->Source.GetFormat() != TSF_BGRA8) return nullptr;
	if (const FMMDTextureAlphaPixels* Cached = GMMDAlphaCoverageCache.ByTexture.Find(Texture))
	{
		return Cached->bFullyOpaque || !Cached->Alpha.IsEmpty() ? Cached : nullptr;
	}
	if (GMMDAlphaCoverageCache.ByTexture.Num() > 128)
		for (auto It = GMMDAlphaCoverageCache.ByTexture.CreateIterator(); It; ++It)
			if (!It.Key().IsValid()) It.RemoveCurrent();
	FMMDTextureAlphaPixels& Pixels = GMMDAlphaCoverageCache.ByTexture.Add(Texture);
	Pixels.Width = Texture->Source.GetSizeX();
	Pixels.Height = Texture->Source.GetSizeY();
	IImageWrapperModule& ImageWrapperModule = FModuleManager::LoadModuleChecked<IImageWrapperModule>("ImageWrapper");
	TArray64<uint8> BGRA8;
	if (Pixels.Width <= 0 || Pixels.Height <= 0
		|| !Texture->Source.GetMipData(BGRA8, 0, &ImageWrapperModule)
		|| BGRA8.Num() < int64(Pixels.Width) * Pixels.Height * 4)
	{
		return nullptr;
	}
	Pixels.Alpha.SetNumUninitialized(int64(Pixels.Width) * Pixels.Height);
	const int32 TileColumns = FMath::DivideAndRoundUp(Pixels.Width, FMMDTextureAlphaPixels::TileSize);
	const int32 TileRows = FMath::DivideAndRoundUp(Pixels.Height, FMMDTextureAlphaPixels::TileSize);
	Pixels.MinimumAlphaTiles.Init(255, TileColumns * TileRows);
	// 每个任务独占一行分块，只读解码后的像素，不跨线程访问贴图对象。
	ParallelFor(TileRows, [&](int32 TileY)
	{
		const int32 EndY = FMath::Min((TileY + 1) * FMMDTextureAlphaPixels::TileSize, Pixels.Height);
		for (int32 Y = TileY * FMMDTextureAlphaPixels::TileSize; Y < EndY; ++Y)
		{
			const int64 Offset = int64(Y) * Pixels.Width;
			const uint8* Row = BGRA8.GetData() + Offset * 4 + 3;
			uint8* Alpha = Pixels.Alpha.GetData() + Offset;
			for (int32 X = 0; X < Pixels.Width; ++X)
			{
				uint8& Minimum = Pixels.MinimumAlphaTiles[TileY * TileColumns + X / FMMDTextureAlphaPixels::TileSize];
				Alpha[X] = Row[X * 4];
				Minimum = FMath::Min(Minimum, Alpha[X]);
			}
		}
	}, TileRows < 16 ? EParallelForFlags::ForceSingleThread : EParallelForFlags::None);
	Pixels.bFullyOpaque = !Pixels.MinimumAlphaTiles.ContainsByPredicate([](uint8 A) { return A < 255; });
	if (Pixels.bFullyOpaque)
	{
		Pixels.Alpha.Empty();
		Pixels.MinimumAlphaTiles.Empty();
	}
	return &Pixels;
}

static double AddressMMDTextureUV(double UV, TextureAddress Address)
{
	if (Address == TA_Clamp) return FMath::Clamp(UV, 0.0, 1.0);
	if (Address == TA_Mirror)
	{
		const double Period = FMath::Fmod(UV, 2.0);
		const double Positive = Period < 0.0 ? Period + 2.0 : Period;
		return Positive <= 1.0 ? Positive : 2.0 - Positive;
	}
	return UV - FMath::FloorToDouble(UV);
}

static int32 AddressMMDTexturePixel(int32 Coordinate, int32 Size, TextureAddress Address)
{
	if (Address == TA_Wrap) return (Coordinate % Size + Size) % Size;
	if (Address == TA_Mirror)
	{
		const int32 Period = (Coordinate % (2 * Size) + 2 * Size) % (2 * Size);
		return Period < Size ? Period : 2 * Size - 1 - Period;
	}
	return FMath::Clamp(Coordinate, 0, Size - 1);
}

static float SampleMMDTextureAlpha(const FMMDTextureAlphaPixels& Pixels, const TextureAddress (&Addresses)[2], const FVector2D& UV)
{
	const TextureAddress AddressX = Addresses[0];
	const TextureAddress AddressY = Addresses[1];
	const double PixelX = AddressMMDTextureUV(UV.X, AddressX) * Pixels.Width - 0.5;
	const double PixelY = AddressMMDTextureUV(UV.Y, AddressY) * Pixels.Height - 0.5;
	const int32 X0 = FMath::FloorToInt(PixelX);
	const int32 Y0 = FMath::FloorToInt(PixelY);
	auto Alpha = [&](int32 X, int32 Y)
	{
		return float(Pixels.Alpha[int64(AddressMMDTexturePixel(Y, Pixels.Height, AddressY)) * Pixels.Width
			+ AddressMMDTexturePixel(X, Pixels.Width, AddressX)]);
	};
	const float FractionX = static_cast<float>(PixelX - X0);
	const float FractionY = static_cast<float>(PixelY - Y0);
	return FMath::Lerp(FMath::Lerp(Alpha(X0, Y0), Alpha(X0 + 1, Y0), FractionX),
		FMath::Lerp(Alpha(X0, Y0 + 1), Alpha(X0 + 1, Y0 + 1), FractionX), FractionY);
}

// 边界跟随源贴图的分块，避免从三角形起点等步长遍历时每块都跨过两个不透明区域。
struct FMMDAlphaSpan
{
	int32 Tile;
	int32 Last;
	int32 Source;
	int32 Step;

	FMMDAlphaSpan(int32 First, int32 Max, int32 Size, TextureAddress Mode)
	{
		constexpr int32 Span = FMMDTextureAlphaPixels::TileSize;
		Source = AddressMMDTexturePixel(First, Size, Mode);
		Tile = Source / Span;
		const bool bReverse = Mode == TA_Mirror && (First % (2 * Size) + 2 * Size) % (2 * Size) >= Size;
		Step = bReverse ? -1 : 1;
		const int32 Remaining = bReverse ? Source % Span : FMath::Min(Size - 1 - Source, Span - 1 - Source % Span);
		Last = FMath::Min(First + Remaining, Max);
		if (Mode == TA_Clamp && (First < 0 || First >= Size))
		{
			Step = 0;
			Last = First < 0 ? FMath::Min(-1, Max) : Max;
		}
	}
};

static bool MMDUVTriangleHasInteriorAlpha(const FMMDTextureAlphaPixels& Pixels, const TextureAddress (&Addresses)[2],
	const FVector2D (&UV)[3])
{
	if (Pixels.bFullyOpaque) return false;
	FVector2D LocalUV[3] = { UV[0], UV[1], UV[2] };
	for (int32 Axis = 0; Axis < 2; ++Axis)
	{
		const double Minimum = FMath::Min3(LocalUV[0][Axis], LocalUV[1][Axis], LocalUV[2][Axis]);
		const double Maximum = FMath::Max3(LocalUV[0][Axis], LocalUV[1][Axis], LocalUV[2][Axis]);
		// 超大平铺或跨 clamp 的非线性区域保守保留 alpha，避免不受限的像素遍历。
		if (Maximum - Minimum > 2.0 || (Addresses[Axis] == TA_Clamp && (Minimum < 0.0 || Maximum > 1.0)))
			return true;
		const double Period = Addresses[Axis] == TA_Mirror ? 2.0 : 1.0;
		const double Offset = Addresses[Axis] == TA_Clamp ? 0.0 : FMath::FloorToDouble(Minimum / Period) * Period;
		for (FVector2D& Point : LocalUV) Point[Axis] -= Offset;
	}
	FVector2D P[3];
	for (int32 Corner = 0; Corner < 3; ++Corner)
		P[Corner] = FVector2D(LocalUV[Corner].X * Pixels.Width - 0.5, LocalUV[Corner].Y * Pixels.Height - 0.5);
	auto Cross = [](const FVector2D& A, const FVector2D& B) { return A.X * B.Y - A.Y * B.X; };
	const double Area = Cross(P[1] - P[0], P[2] - P[0]);
	if (FMath::Abs(Area) <= UE_SMALL_NUMBER) return false;
	const int32 MinX = FMath::CeilToInt(FMath::Min3(P[0].X, P[1].X, P[2].X));
	const int32 MaxX = FMath::FloorToInt(FMath::Max3(P[0].X, P[1].X, P[2].X));
	const int32 MinY = FMath::CeilToInt(FMath::Min3(P[0].Y, P[1].Y, P[2].Y));
	const int32 MaxY = FMath::FloorToInt(FMath::Max3(P[0].Y, P[1].Y, P[2].Y));
	if (MaxX < MinX || MaxY < MinY) return false;
	// 超大贴图三角的候选区域最多检查 4M texel；超过时保留可能的透明度，不能卡住导入。
	if ((int64(MaxX) - MinX + 1) * (int64(MaxY) - MinY + 1) > 4 * 1024 * 1024)
		return true;
	const int32 TileColumns = FMath::DivideAndRoundUp(Pixels.Width, FMMDTextureAlphaPixels::TileSize);
	const double Sign = Area > 0.0 ? 1.0 : -1.0;
	int32 EndY, EndX;
	for (int32 BlockY = MinY; BlockY <= MaxY; BlockY = EndY + 1)
	{
		const FMMDAlphaSpan Rows(BlockY, MaxY, Pixels.Height, Addresses[1]);
		EndY = Rows.Last;
		for (int32 BlockX = MinX; BlockX <= MaxX; BlockX = EndX + 1)
		{
			const FMMDAlphaSpan Cols(BlockX, MaxX, Pixels.Width, Addresses[0]);
			EndX = Cols.Last;
			if (Pixels.MinimumAlphaTiles[Rows.Tile * TileColumns + Cols.Tile] == 255) continue;
			for (int32 Y = BlockY; Y <= EndY; ++Y)
			{
				const int32 SampleY = Rows.Source + (Y - BlockY) * Rows.Step;
				const uint8* Row = Pixels.Alpha.GetData() + int64(SampleY) * Pixels.Width;
				for (int32 X = BlockX; X <= EndX; ++X)
				{
					if (Row[Cols.Source + (X - BlockX) * Cols.Step] == 255) continue;
					const FVector2D Point(X, Y);
					if (Cross(P[1] - P[0], Point - P[0]) * Sign >= 0.0
						&& Cross(P[2] - P[1], Point - P[1]) * Sign >= 0.0
						&& Cross(P[0] - P[2], Point - P[2]) * Sign >= 0.0) return true;
				}
			}
		}
	}
	return false;
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDAlphaSpanTest, "Ue5MMDTools.Import.AlphaTileAddressing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDAlphaSpanTest::RunTest(const FString&)
{
	// 同时验证部分分块、非二次幂、负 UV 与多次跨边界的步长。
	int32 Samples = 0;
	for (const auto Mode : {TA_Clamp, TA_Wrap, TA_Mirror})
		for (const int32 Size : {1, 2, 7, 15, 16, 17, 31, 32, 65, 255, 511})
			for (int32 Start = -2 * Size; Start < 3 * Size; ++Start)
			{
				const int32 Limit = Start + (Start & 31);
				const FMMDAlphaSpan Range(Start, Limit, Size, Mode);
				if (Range.Last < Start || Range.Last > Limit) { AddError(TEXT("透明度分块未推进或越过上限")); return false; }
				for (int32 X = Start; X <= Range.Last; ++X)
				{
					const int32 Pixel = AddressMMDTexturePixel(X, Size, Mode);
					if (Range.Source + (X - Start) * Range.Step != Pixel || Pixel / FMMDTextureAlphaPixels::TileSize != Range.Tile)
					{
						AddError(FString::Printf(TEXT("透明度寻址不一致，模式 %d，尺寸 %d，起点 %d，坐标 %d"), int32(Mode), Size, Start, X));
						return false;
					}
					++Samples;
				}
			}
	AddInfo(FString::Printf(TEXT("核对 %d 个贴图采样坐标"), Samples));
	return true;
}
#endif

static FMMDUsedTextureAlpha GatherMMDUsedTextureAlpha(UTexture2D* Texture, const PMXDatas* PMXInfo, int32 MaterialIndex)
{
	FMMDUsedTextureAlpha Result;
	if (!PMXInfo || !PMXInfo->ModelMaterials.IsValidIndex(MaterialIndex)) return Result;
	const FMMDTextureAlphaPixels* Pixels = GetMMDTextureAlphaPixels(Texture);
	if (!Pixels) return Result;
	int64 FirstIndex = 0;
	for (int32 Index = 0; Index < MaterialIndex; ++Index)
		FirstIndex += FMath::Max(PMXInfo->ModelMaterials[Index].FaceIndexCount, 0);
	const int64 LastIndex = FMath::Min(FirstIndex + FMath::Max(PMXInfo->ModelMaterials[MaterialIndex].FaceIndexCount, 0),
		int64(PMXInfo->ModelIndices.Num()));
	if (LastIndex <= FirstIndex) return Result;
	const TextureAddress Addresses[] = {Texture->AddressX.GetValue(), Texture->AddressY.GetValue()};
	constexpr int32 IndicesPerBlock = 2048 * 3;
	const int32 BlockCount = int32(FMath::DivideAndRoundUp(LastIndex - FirstIndex, int64(IndicesPerBlock)));
	TArray<FMMDUsedTextureAlpha, TInlineAllocator<8>> Blocks;
	Blocks.SetNum(BlockCount);
	ParallelFor(BlockCount, [&](int32 Block)
	{
		FMMDUsedTextureAlpha Partial;
		const int64 Begin = FirstIndex + int64(Block) * IndicesPerBlock;
		const int64 End = FMath::Min(LastIndex, Begin + IndicesPerBlock);
		for (int64 Index = Begin; Index + 2 < End; Index += 3)
		{
			FVector2D UV[3];
			bool bValidUV = true;
			for (int32 Corner = 0; Corner < 3; ++Corner)
			{
				const int32 VertexIndex = PMXInfo->ModelIndices[static_cast<int32>(Index) + Corner];
				if (!PMXInfo->ModelVertices.IsValidIndex(VertexIndex)) { bValidUV = false; break; }
				UV[Corner] = PMXInfo->ModelVertices[VertexIndex].UV;
				bValidUV &= FMath::IsFinite(UV[Corner].X) && FMath::IsFinite(UV[Corner].Y);
			}
			if (!bValidUV) continue;
			if (Pixels->bFullyOpaque)
			{
				Partial.Samples += 7;
				Partial.MaxAlpha = 255.0f;
				continue;
			}
			const FVector2D Samples[] = { UV[0], UV[1], UV[2], (UV[0] + UV[1]) * 0.5,
				(UV[1] + UV[2]) * 0.5, (UV[2] + UV[0]) * 0.5, (UV[0] + UV[1] + UV[2]) / 3.0 };
			int32 NonOpaqueVertices = 0;
			int32 NonOpaqueEdges = 0;
			bool bNonOpaqueCenter = false;
			for (int32 SampleIndex = 0; SampleIndex < UE_ARRAY_COUNT(Samples); ++SampleIndex)
			{
				const float Alpha = SampleMMDTextureAlpha(*Pixels, Addresses, Samples[SampleIndex]);
				Partial.AddSample(Alpha);
				if (Alpha < 254.5f)
				{
					if (SampleIndex < 3) ++NonOpaqueVertices;
					else if (SampleIndex < 6) ++NonOpaqueEdges;
					else bNonOpaqueCenter = true;
				}
			}
			// 单个边界点的过滤色不能把整个实心材质改透明；折叠 Morph 面仍按自身 UV 检查。
			Partial.AlphaTriangles += bNonOpaqueCenter || NonOpaqueEdges >= 2 || NonOpaqueVertices == 3
				|| MMDUVTriangleHasInteriorAlpha(*Pixels, Addresses, UV);
		}
		Blocks[Block] = Partial;
	});
	for (const FMMDUsedTextureAlpha& Partial : Blocks)
	{
		Result.Samples += Partial.Samples;
		Result.NonOpaqueSamples += Partial.NonOpaqueSamples;
		Result.SoftSamples += Partial.SoftSamples;
		Result.AlphaTriangles += Partial.AlphaTriangles;
		Result.MinAlpha = FMath::Min(Result.MinAlpha, Partial.MinAlpha);
		Result.MaxAlpha = FMath::Max(Result.MaxAlpha, Partial.MaxAlpha);
	}
	return Result;
}

FString GetMaterialTexturePath(const FPMXMaterial& Material, const PMXDatas& PMXInfo, const FString& PMXFilePath, int32 TextureIndexOverride = -2) {
	const int32 TextureIndex = (TextureIndexOverride != -2) ? TextureIndexOverride : Material.TextureIndex;
	if (TextureIndex >= 0 && TextureIndex < PMXInfo.ModelTextureCount) {
		FString PMXDirectory = PMXFilePath;

		FString RelativeTexturePath = PMXInfo.ModelTexturePaths[TextureIndex];
		// 使用 FPaths::Combine 安全拼接路径
		FString FullTexturePath = FPaths::Combine(PMXDirectory, RelativeTexturePath);

		UE_LOG(LogTemp, Verbose, TEXT("拼接后的完整路径: '%s'"), *FullTexturePath);
		UE_LOG(LogTemp, Verbose, TEXT("文件是否存在: %s"), FPaths::FileExists(FullTexturePath) ? TEXT("是") : TEXT("否"));

		return FullTexturePath;
	}
	else if (TextureIndex == -1) {
		// 没有贴图
		return FString();
	}
	else {
		UE_LOG(LogTemp, Warning, TEXT("Invalid texture index %d for material %s"), TextureIndex, *Material.NameEN);
		return FString();
	}
}
UMaterialInterface* CreateMaterialFromMMDBase(UTexture2D* Texture2D, UTexture2D* MatCapTexture2D, UTexture2D* ToonTexture2D, const FPMXMaterial& PMXMaterial, const FString& MaterialName, const FString& OutPath,
	bool bStandardMaterials, const PMXDatas* SourcePMX = nullptr, int32 MaterialIndex = INDEX_NONE) {

	// 共享图集中的透明眼皮、表情和头发阴影不能由整图透明占比决定；实际使用区才有意义。
	const float MaterialAlpha = FMath::Clamp(PMXMaterial.DiffuseColor.W, 0.0f, 1.0f);
	const FMMDUsedTextureAlpha UsedAlpha = GatherMMDUsedTextureAlpha(Texture2D, SourcePMX, MaterialIndex);
	const bool bNeedsAlphaEvaluation = MaterialAlpha < 0.999f || UsedAlpha.AlphaTriangles > 0;
	UE_LOG(LogTemp, Log, TEXT("MMD material used alpha: Slot=%d Name=%s Samples=%d NonOpaque=%d Soft=%d AlphaTriangles=%d Min=%.3f Max=%.3f BlendMode=%d"),
		MaterialIndex, *MaterialName, UsedAlpha.Samples, UsedAlpha.NonOpaqueSamples, UsedAlpha.SoftSamples,
		UsedAlpha.AlphaTriangles, UsedAlpha.Samples ? UsedAlpha.MinAlpha : 255.0f,
		UsedAlpha.Samples ? UsedAlpha.MaxAlpha : 255.0f, bNeedsAlphaEvaluation ? int32(BLEND_Translucent) : int32(BLEND_Opaque));

	// MMDStandard 模式：统一挂通用 toon 父材质（不按部位分流）；加载失败回退现有链路保证不漏连。
	UMaterialInterface* ParentMaterial = nullptr;
	if (bStandardMaterials)
	{
		ParentMaterial = bNeedsAlphaEvaluation ? LoadMMDStandardTranslucentParent() : LoadMMDStandardOpaqueParent();
	}
	const bool bUsesStandardParent = ParentMaterial != nullptr;
	if (!ParentMaterial)
	{
		ParentMaterial = LoadMMDPartParent(MaterialName, bNeedsAlphaEvaluation);
	}
	if (!ParentMaterial) {
		return nullptr;
	}

	FString CleanMaterialName = FixMMDName(MaterialName, TEXT("M_"));

	FString SafeOutPath = OutPath;
	if (!SafeOutPath.EndsWith(TEXT("/")))
		SafeOutPath += TEXT("/");
	FString PackageName = SafeOutPath + CleanMaterialName;
	PackageName = PackageName.Replace(TEXT("//"), TEXT("/"));
	PackageName = PackageName.Replace(TEXT(" "), TEXT("_"));

	UPackage* Package = CreatePackage(*PackageName);
	if (!Package)
	{
		UE_LOG(LogTemp, Error, TEXT("CreatePackage failed: %s"), *PackageName);
		return nullptr;
	}

	Package->FullyLoad();

	UMaterialInstanceConstant* MatInst = FindObject<UMaterialInstanceConstant>(Package, *CleanMaterialName);
	if (!MatInst)
	{
		MatInst = NewObject<UMaterialInstanceConstant>(Package, *CleanMaterialName, RF_Public | RF_Standalone);
	}

	if (!MatInst)
	{
		UE_LOG(LogTemp, Error, TEXT("Create material instance failed: %s"), *PackageName);
		return nullptr;
	}

	MatInst->SetFlags(RF_Public | RF_Standalone);
	MatInst->Modify();
	// 重导也切换到能消费 alpha 的父材质；只覆盖 BlendMode 无法补齐旧父的 Opacity 图。
	MatInst->SetParentEditorOnly(ParentMaterial);

	// ---- 贴图参数 ----
	if (Texture2D)
	{
		SetTextureParameterIfPresent(MatInst, TEXT("BaseColorMap"), Texture2D);
		SetTextureParameterIfPresent(MatInst, TEXT("BaseColorTexture"), Texture2D);
		SetTextureParameterIfPresent(MatInst, TEXT("BaseColor"), Texture2D);
	}
	if (MatCapTexture2D)
	{
		SetTextureParameterIfPresent(MatInst, TEXT("mat_cap"), MatCapTexture2D);
		SetScalarParameterIfPresent(MatInst, TEXT("sphere_mode"), (float)PMXMaterial.SphereMode);
	}
	else
	{
		// 没有 sphere 贴图：mat_cap 用黑色兜底（绝不复用 base_color），并强制关闭 sphere 效果。
		if (UTexture2D* BlackTexture = LoadObject<UTexture2D>(
			nullptr, TEXT("/Engine/EngineResources/Black.Black")))
		{
			SetTextureParameterIfPresent(MatInst, TEXT("mat_cap"), BlackTexture);
		}
		SetScalarParameterIfPresent(MatInst, TEXT("sphere_mode"), 0.0f);
	}

	if (bUsesStandardParent)
	{
		if (ToonTexture2D)
		{
			SetTextureParameterIfPresent(MatInst, TEXT("ToonTex"), ToonTexture2D);
			SetScalarParameterIfPresent(MatInst, TEXT("toon_use_texture"), 1.0f);
		}
		else
		{
			// 没拿到 toon 贴图：退程序化 ramp（shader 内 pow 曲线），保证不黑不断链。
			SetScalarParameterIfPresent(MatInst, TEXT("toon_use_texture"), 0.0f);
		}
		if (MatCapTexture2D)
		{
			SetTextureParameterIfPresent(MatInst, TEXT("SphereTex"), MatCapTexture2D);
		}
		SetScalarParameterIfPresent(MatInst, TEXT("toon_strength"), 1.0f);
		SetScalarParameterIfPresent(MatInst, TEXT("shadow_strength"), 0.8f);
		SetScalarParameterIfPresent(MatInst, TEXT("ambient_strength"), 1.0f);
		SetScalarParameterIfPresent(MatInst, TEXT("other_lights_strength"), 0.35f);
	}

	// ---- PMX 标量/向量参数 ----
	// DiffuseColor.RGB 乘到 base_color（材质里 base_color = DiffuseColor × BaseColorMap）
	FLinearColor DiffuseColor(PMXMaterial.DiffuseColor);
	// 经典透明父材质还会乘 Opacity，PMX 透明度只写一次。
	if (bUsesStandardParent && bNeedsAlphaEvaluation) DiffuseColor.A = 1.0f;
	SetVectorParameterIfPresent(MatInst, TEXT("DiffuseColor"), DiffuseColor);
	SetScalarParameterIfPresent(MatInst, TEXT("specular_power"), PMXMaterial.SpecularPower);
	SetVectorParameterIfPresent(MatInst, TEXT("SpecularColor"), FLinearColor(PMXMaterial.SpecularColor));
	SetVectorParameterIfPresent(MatInst, TEXT("AmbientColor"), FLinearColor(PMXMaterial.AmbientColor));
	SetVectorParameterIfPresent(MatInst, TEXT("EdgeColor"), FLinearColor(PMXMaterial.EdgeColor));
	SetScalarParameterIfPresent(MatInst, TEXT("EdgeSize"), PMXMaterial.EdgeSize);

	// 每次重导都同步源 alpha，避免旧透明实例留下失效的 Opacity；图内再乘贴图 alpha。
	SetScalarParameterIfPresent(MatInst, TEXT("Opacity"), MaterialAlpha);

	// ---- 基础属性覆盖（透明度 / 双面 / 混合模式）----
	const float AlphaClipValue = bNeedsAlphaEvaluation ? 0.01f : 0.0f;
	// PMX assets often rely on thin shell geometry for hair, face decals and clothing frills.
	// Import as two-sided by default so a winding mismatch on one material slot does not make it invisible.
	MatInst->BasePropertyOverrides.bOverride_TwoSided = true;
	MatInst->BasePropertyOverrides.TwoSided = true;
	MatInst->BasePropertyOverrides.bOverride_BlendMode = true;
	MatInst->BasePropertyOverrides.BlendMode = bNeedsAlphaEvaluation ? BLEND_Translucent : BLEND_Opaque;
	MatInst->BasePropertyOverrides.bOverride_OpacityMaskClipValue = true;
	MatInst->BasePropertyOverrides.OpacityMaskClipValue = AlphaClipValue;
	MatInst->BasePropertyOverrides.bOverride_CastDynamicShadowAsMasked = true;
	MatInst->BasePropertyOverrides.bCastDynamicShadowAsMasked = false;

	MatInst->InitStaticPermutation();

	FAssetRegistryModule::AssetCreated(MatInst);
	MatInst->PostEditChange();
	Package->MarkPackageDirty();
	UE_LOG(LogTemp, Log, TEXT("MMD material instance updated: %s TwoSided=%d BlendMode=%d Alpha=%.3f BaseTex=%s MatCapTex=%s RenderCustomDepth=true"),
		*PackageName,
		MatInst->BasePropertyOverrides.TwoSided ? 1 : 0,
		static_cast<int32>(MatInst->BasePropertyOverrides.BlendMode),
		MaterialAlpha,
		Texture2D ? *Texture2D->GetName() : TEXT("None"),
		MatCapTexture2D ? *MatCapTexture2D->GetName() : TEXT("None"));

	return MatInst;
}

UMaterialInterface* CreateMaterialFromTexture(UTexture2D& Texture2D, const FPMXMaterial& PMXMaterial, const FString& MaterialName, const FString& OutPath) {
	return CreateMaterialFromMMDBase(&Texture2D, nullptr, nullptr, PMXMaterial, MaterialName, OutPath, TMMDMeshBuilder::IsUseStandardMaterials());
}

#pragma endregion
#pragma region 顶点
static constexpr float PMX_TO_UE_IMPORT_SCALE = 8.0f;
static constexpr float PMX_IMPORT_OUTLIER_COORD_LIMIT = 10000.0f;

FVector3f ConvertPMXVectorToUnreal(const FVector& PMXVector) {
	return FVector3f(
		PMXVector.X * PMX_TO_UE_IMPORT_SCALE,
		-PMXVector.Z * PMX_TO_UE_IMPORT_SCALE,
		PMXVector.Y * PMX_TO_UE_IMPORT_SCALE);
}
FVector3f ConvertPMXBonePositionToUnreal(const FVector& PMXPosition, float Scale = PMX_TO_UE_IMPORT_SCALE) {
	return FVector3f(
		PMXPosition.X * Scale,
		-PMXPosition.Z * Scale,
		PMXPosition.Y * Scale);
}

static bool IsPMXImportPositionOutlier(const FVector& PMXPosition)
{
	return !FMath::IsFinite(PMXPosition.X)
		|| !FMath::IsFinite(PMXPosition.Y)
		|| !FMath::IsFinite(PMXPosition.Z)
		|| FMath::Abs(PMXPosition.X) > PMX_IMPORT_OUTLIER_COORD_LIMIT
		|| FMath::Abs(PMXPosition.Y) > PMX_IMPORT_OUTLIER_COORD_LIMIT
		|| FMath::Abs(PMXPosition.Z) > PMX_IMPORT_OUTLIER_COORD_LIMIT;
}
static FVector3f ConvertPMXNormalToUnreal(const FVector& PMXNormal)
{
	FVector3f Normal(PMXNormal.X, -PMXNormal.Z, PMXNormal.Y);
	const float LenSq = Normal.SizeSquared();
	if (!FMath::IsFinite(LenSq) || LenSq <= KINDA_SMALL_NUMBER)
	{
		return FVector3f::ZeroVector;
	}
	return Normal * FMath::InvSqrt(LenSq);
}

static FVector3f GetFallbackFaceNormal(const FVector3f& P0, const FVector3f& P1, const FVector3f& P2)
{
	FVector3f FaceNormal = FVector3f::CrossProduct(P2 - P0, P1 - P0);
	const float LenSq = FaceNormal.SizeSquared();
	if (!FMath::IsFinite(LenSq) || LenSq <= KINDA_SMALL_NUMBER)
	{
		// 折叠表情三角没有可靠朝向，零值只标记几何证据缺失，不删除三角。
		return FVector3f::ZeroVector;
	}
	return FaceNormal * FMath::InvSqrt(LenSq);
}

static FVector3f SanitizePMXNormal(const FVector3f& Normal, const FVector3f& FallbackFaceNormal, int32& OutZeroFixedCount, int32& OutFlippedCount)
{
	const float FaceLenSq = FallbackFaceNormal.SizeSquared();
	const bool bHasGeometryNormal = FMath::IsFinite(FaceLenSq) && FaceLenSq > KINDA_SMALL_NUMBER;
	const FVector3f SafeFallback = bHasGeometryNormal
		? FallbackFaceNormal * FMath::InvSqrt(FaceLenSq) : FVector3f(0, 0, 1);
	const float LenSq = Normal.SizeSquared();
	if (!FMath::IsFinite(LenSq) || LenSq <= KINDA_SMALL_NUMBER)
	{
		++OutZeroFixedCount;
		return SafeFallback;
	}

	const FVector3f UnitNormal = Normal * FMath::InvSqrt(LenSq);
	if (bHasGeometryNormal && FVector3f::DotProduct(UnitNormal, SafeFallback) < -0.25f)
	{
		++OutFlippedCount;
		return -UnitNormal;
	}

	return UnitNormal;
}

static FVector3f MakeStableTangentX(const FVector3f& Normal)
{
	const FVector3f Up = FMath::Abs(Normal.Z) < 0.95f ? FVector3f(0.0f, 0.0f, 1.0f) : FVector3f(0.0f, 1.0f, 0.0f);
	FVector3f Tangent = FVector3f::CrossProduct(Up, Normal);
	const float LenSq = Tangent.SizeSquared();
	if (!FMath::IsFinite(LenSq) || LenSq <= KINDA_SMALL_NUMBER)
	{
		return FVector3f(1.0f, 0.0f, 0.0f);
	}
	return Tangent * FMath::InvSqrt(LenSq);
}

static int32 AddPMXWedge(FSkeletalMeshImportData& ImportData, const FPMXVertex& Vertex, int32 VertexIndex)
{
	SkeletalMeshImportData::FVertex Wedge;
	Wedge.VertexIndex = VertexIndex;
	Wedge.UVs[0] = FVector2f(Vertex.UV.X, Vertex.UV.Y);
	for (int32 UVIndex = 0; UVIndex < Vertex.AdditionalUVs.Num() && UVIndex < 7; ++UVIndex)
	{
		if (Vertex.AdditionalUVs.IsValidIndex(UVIndex))
		{
			Wedge.UVs[UVIndex + 1] = FVector2f(Vertex.AdditionalUVs[UVIndex].X, Vertex.AdditionalUVs[UVIndex].Y);
		}
	}
	const float EdgeScale = FMath::IsFinite(Vertex.Weight.EdgeScale) && Vertex.Weight.EdgeScale > 0 ? Vertex.Weight.EdgeScale : 0.0f;
	// Alpha 编码 e/(1+e)，保留大于 1 的边线倍率；RGB 不改变基础材质颜色。
	const uint8 EncodedEdgeScale = static_cast<uint8>(FMath::RoundToInt(255.0f * FMath::Clamp(EdgeScale / (1.0f + EdgeScale), 0.0f, 1.0f)));
	Wedge.Color = FColor(255, 255, 255, EncodedEdgeScale);
	return ImportData.Wedges.Add(Wedge);
}
#pragma endregion


// 单个 PMX 材质的贴图导入 + 材质实例创建（创建 UObject，必须游戏线程执行）
static SkeletalMeshImportData::FMaterial ImportSingleMMDMaterialAsset(
	const FPMXMaterial& Material, const PMXDatas& PMXInfo, const FString& PMXPath,
	const FString& PMXModelName, const int32 MaterialIndex, bool bStandardMaterials)
{
	SkeletalMeshImportData::FMaterial MaterialData;

	// 清理材质名称
	FString CleanMaterialName = Material.NameEN.IsEmpty() ? Material.NameJP : Material.NameEN;
	CleanMaterialName = FixMMDName(CleanMaterialName, TEXT("M_"));

	MaterialData.MaterialImportName = CleanMaterialName;
	MaterialData.Material = nullptr;

	FString TexturePath = GetMaterialTexturePath(Material, PMXInfo, PMXPath);
	UTexture2D* Texture = nullptr;

	// 只有当纹理存在时才创建材质
	if (!TexturePath.IsEmpty() && FPaths::FileExists(TexturePath)) {
		FString CleanFileName = FPaths::GetCleanFilename(TexturePath);
		// 也要清理文件名
		CleanFileName = CleanFileName.Replace(TEXT(" "), TEXT("_"));
		CleanFileName = CleanFileName.Replace(TEXT("-"), TEXT("_"));

		Texture = CreateTextureFromFile(TexturePath,
			FString("/Game/MMDModels/") + PMXModelName + FString("/Textures"),
			CleanFileName);
	}

	// ---- MMD MatCap / sphere 贴图 ----
	UTexture2D* MatCapTexture = nullptr;
	FString MatCapPath = GetMaterialTexturePath(Material, PMXInfo, PMXPath, Material.SphereTextureIndex);
	if (!MatCapPath.IsEmpty() && FPaths::FileExists(MatCapPath)) {
		FString CleanMatCapName = FPaths::GetCleanFilename(MatCapPath);
		CleanMatCapName = CleanMatCapName.Replace(TEXT(" "), TEXT("_"));
		CleanMatCapName = CleanMatCapName.Replace(TEXT("-"), TEXT("_"));

		MatCapTexture = CreateTextureFromFile(MatCapPath,
			FString("/Game/MMDModels/") + PMXModelName + FString("/Textures"),
			CleanMatCapName);
	}

	// 经典 MMD 材质还会读取 PMX 指定的 toon 贴图。
	// 解析器语义（PMX 规范）：UseSharedToon==1 → 共享 toon（ToonNumber 0-9，0 对应 toon01.bmp，
	// 取插件内置 ramp T_MMDToon01~10）；UseSharedToon==0 → 自定义 toon 贴图（ToonTextureIndex 查贴图表）。
	// 取不到时由材质端程序 ramp 兜底。
	UTexture2D* ToonTexture = nullptr;
	if (bStandardMaterials)
	{
		if (Material.UseSharedToon == 1)
		{
			ToonTexture = LoadSharedToonRamp(Material.ToonNumber);
			UE_LOG(LogTemp, Log, TEXT("Material[%d] 共享 toon%02d ramp: %s"), MaterialIndex,
				FMath::Clamp(Material.ToonNumber, 0, 9) + 1,
				ToonTexture ? TEXT("命中") : TEXT("缺失（程序 ramp 兜底）"));
		}
		else if (Material.ToonTextureIndex >= 0)
		{
			FString ToonPath = GetMaterialTexturePath(Material, PMXInfo, PMXPath, Material.ToonTextureIndex);
			if (!ToonPath.IsEmpty() && FPaths::FileExists(ToonPath)) {
				FString CleanToonName = FPaths::GetCleanFilename(ToonPath);
				CleanToonName = CleanToonName.Replace(TEXT(" "), TEXT("_"));
				CleanToonName = CleanToonName.Replace(TEXT("-"), TEXT("_"));

				ToonTexture = CreateTextureFromFile(ToonPath,
					FString("/Game/MMDModels/") + PMXModelName + FString("/Textures"),
					CleanToonName);
			}
			UE_LOG(LogTemp, Log, TEXT("Material[%d] 自定义 toon 贴图: %s"), MaterialIndex,
				ToonTexture ? *ToonTexture->GetName() : TEXT("缺失（程序 ramp 兜底）"));
		}
	}

	MaterialData.Material = CreateMaterialFromMMDBase(Texture,
		MatCapTexture,
		ToonTexture,
		Material,
		CleanMaterialName,
		FString("/Game/MMDModels/") + PMXModelName + FString("/Materials"), bStandardMaterials, &PMXInfo, MaterialIndex);

	return MaterialData;
}

// 材质/贴图资产批量导入（同步路径）：创建 UObject，必须游戏线程执行
static void ImportMMDMaterialAssets(FSkeletalMeshImportData& PMXImportData, const PMXDatas& PMXInfo, const FString& PMXFilePath) {
	const bool bStandardMaterials = TMMDMeshBuilder::IsUseStandardMaterials();
	FString PMXPath = FPaths::GetPath(PMXFilePath);
	FString PMXModelName = FPaths::GetBaseFilename(PMXFilePath);

	PMXImportData.Materials.Reserve(PMXInfo.ModelMaterials.Num());

	// 确保至少有一个默认材质
	if (PMXInfo.ModelMaterials.Num() == 0) {
		SkeletalMeshImportData::FMaterial DefaultMaterial;
		DefaultMaterial.MaterialImportName = TEXT("DefaultMaterial");
		DefaultMaterial.Material = nullptr; // 使用引擎默认材质
		PMXImportData.Materials.Add(DefaultMaterial);
		UE_LOG(LogTemp, Warning, TEXT("没有材质，创建默认材质"));
	}
	else {
		// 材质/贴图阶段是导入的主要耗时（贴图解码+压缩+材质编译），给出进度反馈
		const int32 TotalMaterials = PMXInfo.ModelMaterials.Num();
		FScopedSlowTask MaterialProgress(TotalMaterials, FText::FromString(TEXT("导入 MMD 材质与贴图...")));
		MaterialProgress.MakeDialog();
		for (int32 MaterialIndex = 0; MaterialIndex < TotalMaterials; ++MaterialIndex) {
			const auto& Material = PMXInfo.ModelMaterials[MaterialIndex];
			MaterialProgress.EnterProgressFrame(1, FText::FromString(FString::Printf(
				TEXT("导入材质 %d/%d: %s"), MaterialIndex + 1, TotalMaterials,
				*(Material.NameJP.IsEmpty() ? Material.NameEN : Material.NameJP))));
			PMXImportData.Materials.Add(ImportSingleMMDMaterialAsset(Material, PMXInfo, PMXPath, PMXModelName, MaterialIndex, bStandardMaterials));
		}
	}

	PMXImportData.MaxMaterialIndex = FMath::Max(0, PMXImportData.Materials.Num() - 1);

	UE_LOG(LogTemp, Log, TEXT("材质处理完成，共 %d 个材质"), PMXImportData.Materials.Num());
}

// 数据准备：点/面/楔形/骨骼/权重等纯数据填充，不创建 UObject，可在后台线程执行
static void PreparePMXImportData(FSkeletalMeshImportData& PMXImportData, const PMXDatas& PMXInfo, const FString& PMXFilePath) {
	FString PMXModelName = FPaths::GetBaseFilename(PMXFilePath);
	PMXImportData.bHasNormals = true;
	PMXImportData.bHasTangents = true;
	PMXImportData.bHasVertexColors = true;
	PMXImportData.NumTexCoords = 1 + PMXInfo.PMXGlobals.ExtraUV; // 主UV加上额外的UV
	PMXImportData.MaxMaterialIndex = PMXInfo.ModelMaterialCount;

#pragma region Wedges

	PMXImportData.Wedges.Reserve(PMXInfo.ModelIndicesCount);
#pragma endregion

#pragma region 顶点Points
	PMXImportData.Points.Reserve(PMXInfo.ModelVertices.Num());

	for (int32 i = 0; i < PMXInfo.ModelVertices.Num(); ++i) {
		const FPMXVertex& Vertex = PMXInfo.ModelVertices[i];
		PMXImportData.Points.Add(ConvertPMXVectorToUnreal(Vertex.Position));
	}
#pragma endregion

#pragma region 面
	PMXImportData.Faces.Reserve(PMXInfo.ModelIndicesCount / 3);
	int32 BaseIndex = 0;
	int32 ZeroNormalCount = 0;
	int32 FlippedNormalCount = 0;
	int32 OutlierTriangleCount = 0;
	TArray<int32> MaterialImportedTriangleCounts;
	TArray<int32> MaterialDegenerateTriangleCounts;
	TArray<int32> MaterialInvalidIndexTriangleCounts;
	TArray<int32> MaterialOutlierTriangleCounts;
	MaterialImportedTriangleCounts.SetNumZeroed(PMXInfo.ModelMaterials.Num());
	MaterialDegenerateTriangleCounts.SetNumZeroed(PMXInfo.ModelMaterials.Num());
	MaterialInvalidIndexTriangleCounts.SetNumZeroed(PMXInfo.ModelMaterials.Num());
	MaterialOutlierTriangleCounts.SetNumZeroed(PMXInfo.ModelMaterials.Num());
	for (int32 MatIndex = 0; MatIndex < PMXInfo.ModelMaterials.Num(); MatIndex++)
	{
		const FPMXMaterial& Material = PMXInfo.ModelMaterials[MatIndex];
		int32 FaceIndexCount = Material.FaceIndexCount;
		int32 TriangleCount = FaceIndexCount / 3;

		for (int32 f = 0; f < TriangleCount; f++)
		{
			int32 w0 = BaseIndex + f * 3 + 0;
			int32 w1 = BaseIndex + f * 3 + 1;
			int32 w2 = BaseIndex + f * 3 + 2;

			int32 vi0 = PMXInfo.ModelIndices[w0];
			int32 vi1 = PMXInfo.ModelIndices[w1];
			int32 vi2 = PMXInfo.ModelIndices[w2];

			// 退化剔除
			if (vi0 == vi1 || vi1 == vi2 || vi0 == vi2)
			{
				++MaterialDegenerateTriangleCounts[MatIndex];
				continue;
			}
			if (vi0 < 0 || vi1 < 0 || vi2 < 0 ||
				vi0 >= PMXInfo.ModelVertices.Num() ||
				vi1 >= PMXInfo.ModelVertices.Num() ||
				vi2 >= PMXInfo.ModelVertices.Num())
			{
				++MaterialInvalidIndexTriangleCounts[MatIndex];
				continue;
			}

			if (IsPMXImportPositionOutlier(PMXInfo.ModelVertices[vi0].Position)
				|| IsPMXImportPositionOutlier(PMXInfo.ModelVertices[vi1].Position)
				|| IsPMXImportPositionOutlier(PMXInfo.ModelVertices[vi2].Position))
			{
				++OutlierTriangleCount;
				++MaterialOutlierTriangleCounts[MatIndex];
				continue;
			}

			SkeletalMeshImportData::FTriangle Tri;
			Tri.WedgeIndex[0] = AddPMXWedge(PMXImportData, PMXInfo.ModelVertices[vi0], vi0);
			Tri.WedgeIndex[1] = AddPMXWedge(PMXImportData, PMXInfo.ModelVertices[vi2], vi2);
			Tri.WedgeIndex[2] = AddPMXWedge(PMXImportData, PMXInfo.ModelVertices[vi1], vi1);
			Tri.MatIndex = MatIndex;
			Tri.AuxMatIndex = 0;
			Tri.SmoothingGroups = 0;

			const FVector& N0 = PMXInfo.ModelVertices[vi0].Normal;
			const FVector& N1 = PMXInfo.ModelVertices[vi1].Normal;
			const FVector& N2 = PMXInfo.ModelVertices[vi2].Normal;
			const FVector3f P0 = PMXImportData.Points[vi0];
			const FVector3f P1 = PMXImportData.Points[vi1];
			const FVector3f P2 = PMXImportData.Points[vi2];
			const FVector3f FaceNormal = GetFallbackFaceNormal(P0, P2, P1);

			Tri.TangentZ[0] = SanitizePMXNormal(ConvertPMXNormalToUnreal(N0), FaceNormal, ZeroNormalCount, FlippedNormalCount);
			Tri.TangentZ[1] = SanitizePMXNormal(ConvertPMXNormalToUnreal(N2), FaceNormal, ZeroNormalCount, FlippedNormalCount);
			Tri.TangentZ[2] = SanitizePMXNormal(ConvertPMXNormalToUnreal(N1), FaceNormal, ZeroNormalCount, FlippedNormalCount);
			Tri.TangentX[0] = MakeStableTangentX(Tri.TangentZ[0]);
			Tri.TangentX[1] = MakeStableTangentX(Tri.TangentZ[1]);
			Tri.TangentX[2] = MakeStableTangentX(Tri.TangentZ[2]);
			Tri.TangentY[0] = FVector3f::CrossProduct(Tri.TangentZ[0], Tri.TangentX[0]).GetSafeNormal();
			Tri.TangentY[1] = FVector3f::CrossProduct(Tri.TangentZ[1], Tri.TangentX[1]).GetSafeNormal();
			Tri.TangentY[2] = FVector3f::CrossProduct(Tri.TangentZ[2], Tri.TangentX[2]).GetSafeNormal();

			PMXImportData.Faces.Add(Tri);
			++MaterialImportedTriangleCounts[MatIndex];
		}
		BaseIndex += FaceIndexCount;
	}

	PMXImportData.ComputeSmoothGroupFromNormals();
	UE_LOG(LogTemp, Log, TEXT("Original PMX normals applied. Triangles=%d Wedges=%d ZeroFixed=%d Flipped=%d OutlierTrianglesSkipped=%d"),
		PMXImportData.Faces.Num(), PMXImportData.Wedges.Num(), ZeroNormalCount, FlippedNormalCount, OutlierTriangleCount);
	for (int32 MatIndex = 0; MatIndex < PMXInfo.ModelMaterials.Num(); ++MatIndex)
	{
		const FPMXMaterial& Material = PMXInfo.ModelMaterials[MatIndex];
		const FString MaterialName = Material.NameJP.IsEmpty() ? Material.NameEN : Material.NameJP;
		UE_LOG(LogTemp, Verbose,
			TEXT("MMD_IMPORT_MATERIAL Mat=%d Name='%s' RawTriangles=%d ImportedTriangles=%d DegenerateSkipped=%d InvalidIndexSkipped=%d OutlierSkipped=%d"),
			MatIndex,
			*MaterialName,
			Material.FaceIndexCount / 3,
			MaterialImportedTriangleCounts.IsValidIndex(MatIndex) ? MaterialImportedTriangleCounts[MatIndex] : -1,
			MaterialDegenerateTriangleCounts.IsValidIndex(MatIndex) ? MaterialDegenerateTriangleCounts[MatIndex] : -1,
			MaterialInvalidIndexTriangleCounts.IsValidIndex(MatIndex) ? MaterialInvalidIndexTriangleCounts[MatIndex] : -1,
			MaterialOutlierTriangleCounts.IsValidIndex(MatIndex) ? MaterialOutlierTriangleCounts[MatIndex] : -1);
	}
#pragma endregion

#pragma region 骨骼Bone
	// 建立一个集合防止骨骼重名
	const TArray<FString> ImportedBoneNames = BuildMMDImportedBoneNames(PMXInfo);
	{
		SkeletalMeshImportData::FBone Root;
		Root.Name = TEXT("Root");
		Root.ParentIndex = INDEX_NONE;
		Root.NumChildren = 0;
		Root.BonePos.Transform = FTransform3f::Identity;
		Root.BonePos.Length = Root.BonePos.XSize = Root.BonePos.YSize = 1;
		PMXImportData.RefBonesBinary.Add(Root);
	}

	for (int32 i = 0; i < PMXInfo.ModelBoneCount; ++i) {
		const FPMXBone& Bone = PMXInfo.ModelBones[i];
		SkeletalMeshImportData::FBone NewBone;

		;

		NewBone.Name = ImportedBoneNames[i];
		int32 Parent = Bone.ParentBoneIndex;
		if (Parent >= 0 && Parent < PMXInfo.ModelBoneCount && Parent != i) {
			NewBone.ParentIndex = Parent + 1; // +1 因为Root
		}
		else {
			NewBone.ParentIndex = 0; // 默认挂在Root
		}
		FVector3f BoneGlobalPos = ConvertPMXBonePositionToUnreal(Bone.Position);

		// 计算相对父骨骼的位置（local）
		FVector3f BoneLocalPos = BoneGlobalPos;
		if (Bone.ParentBoneIndex >= 0 && Bone.ParentBoneIndex < PMXInfo.ModelBoneCount) {
			const FPMXBone& ParentPMXBone = PMXInfo.ModelBones[Bone.ParentBoneIndex];
			FVector3f ParentGlobalPos = ConvertPMXBonePositionToUnreal(ParentPMXBone.Position);
			BoneLocalPos = BoneGlobalPos - ParentGlobalPos;
		}
		NewBone.BonePos.Transform = FTransform3f(FQuat4f::Identity, BoneLocalPos);
		NewBone.BonePos.Length = NewBone.BonePos.XSize = NewBone.BonePos.YSize = 1;
		PMXImportData.RefBonesBinary.Add(NewBone);
	}
#pragma endregion

#pragma region 骨骼权重RawBoneInfluence
	TArray<TArray<TPair<int32, float>>> VertexInfluences;
	VertexInfluences.SetNum(PMXInfo.ModelVertexCount);

	// SDEF 顶点统计：UE 线性混合蒙皮（LBS）没有 SDEF 专属求解，只能按 BDEF2 近似，
	// 关节弯折处（腕/肘/足D）会有轻微塌陷。统计占比写进日志，让用户知道瑕疵来源。
	int32 SDEFVertexCount = 0;

	for (int32 i = 0; i < PMXInfo.ModelVertexCount; ++i) {
		const FPMXVertex& Vertex = PMXInfo.ModelVertices[i];
		const FPMXVertexWeight& Weight = Vertex.Weight;

		switch (Weight.WeightDeformType)
		{
		case 0: // BDEF1
			if (Weight.BoneIndices[0] >= 0) {
				VertexInfluences[i].Add(TPair<int32, float>(Weight.BoneIndices[0] + 1, 1.0f));
			}
			break;
		case 1: // BDEF2
		case 3: // SDEF（引擎 LBS 下按 BDEF2 近似，C/R0/R1 中心数据不参与蒙皮）
		{
			if (Weight.WeightDeformType == 3) {
				++SDEFVertexCount;
			}
			// 权重兜底：w0 非法时两骨各 0.5，避免某骨权重为 0 导致关联错位
			float w0 = FMath::IsFinite(Weight.Weights[0])
				? FMath::Clamp(Weight.Weights[0], 0.0f, 1.0f)
				: 0.5f;
			if (Weight.BoneIndices[0] >= 0) {
				VertexInfluences[i].Add(TPair<int32, float>(Weight.BoneIndices[0] + 1, w0));
			}
			if (Weight.BoneIndices[1] >= 0) {
				VertexInfluences[i].Add(TPair<int32, float>(Weight.BoneIndices[1] + 1, 1.0f - w0));
			}
		}
		break;
		case 2: // BDEF4
		case 4: // QDEF
			for (int j = 0; j < 4; ++j) {
				if (Weight.BoneIndices[j] >= 0 && Weight.Weights[j] > 0.0f) {
					VertexInfluences[i].Add(TPair<int32, float>(Weight.BoneIndices[j] + 1, Weight.Weights[j]));
				}
			}
			break;
		default:
			// 绑定到 Root（0）
			VertexInfluences[i].Add(TPair<int32, float>(0, 1.0f));
			break;
		}
	}

	// 归一化并写入 PMXImportData.Influences
	for (int32 i = 0; i < VertexInfluences.Num(); ++i) {
		float Sum = 0.0f;
		for (auto& P : VertexInfluences[i]) Sum += P.Value;
		if (Sum <= 0.0f) {
			// 保底绑定到 Root
			SkeletalMeshImportData::FRawBoneInfluence Inf;
			Inf.VertexIndex = i;
			Inf.BoneIndex = 0;
			Inf.Weight = 1.0f;
			PMXImportData.Influences.Add(Inf);
			continue;
		}
		// 写入并归一化
		for (auto& P : VertexInfluences[i]) {
			SkeletalMeshImportData::FRawBoneInfluence Inf;
			Inf.VertexIndex = i;              // 顶点索引（对应 PMXImportData.Points 的索引）
			Inf.BoneIndex = P.Key;            // 已经 +1 以对应 Root 在前的 RefBonesBinary
			Inf.Weight = P.Value / Sum;
			if (Inf.Weight > KINDA_SMALL_NUMBER) {
				PMXImportData.Influences.Add(Inf);
			}
		}
	}
#pragma endregion

#pragma region 顶点映射
	PMXImportData.PointToRawMap.Reserve(PMXInfo.ModelVertices.Num());
	for (int32 i = 0; i < PMXInfo.ModelVertices.Num(); ++i) {
		PMXImportData.PointToRawMap.Add(i);
	}
#pragma endregion



#pragma region MeshInfo
	SkeletalMeshImportData::FMeshInfo MeshInfo;
	MeshInfo.Name = FName(*PMXModelName);
	MeshInfo.NumVertices = PMXInfo.ModelVertices.Num();
	MeshInfo.StartImportedVertex = 0;
	PMXImportData.MeshInfos.Add(MeshInfo);
#pragma endregion

	UE_LOG(LogTemp, Log, TEXT("PreparePMXImportData 完成: 顶点=%d, 面=%d, 骨骼=%d, Influences=%d"),
		PMXImportData.Points.Num(), PMXImportData.Faces.Num(),
		PMXImportData.RefBonesBinary.Num(), PMXImportData.Influences.Num());

	if (SDEFVertexCount > 0)
	{
		const float SDEFRatio = 100.0f * SDEFVertexCount / FMath::Max<int32>(1, PMXInfo.ModelVertexCount);
		UE_LOG(LogTemp, Warning,
			TEXT("[MMD SDEF] 模型有 %d 个 SDEF 蒙皮顶点（占 %.1f%%）。UE 使用线性混合蒙皮，SDEF 只能按 BDEF2 近似，关节弯折处（腕/肘/足D）可能出现轻微塌陷，属已知限制。"),
			SDEFVertexCount, SDEFRatio);
	}
}

// PMX 解析缓存：VMD 导入/物理烘焙等操作会反复解析同一个 PMX（每次几十至上百毫秒 + 大量分配）。
// 按路径缓存解析结果，文件修改时间变化时重新解析；容量上限 4，超出按最旧淘汰。仅游戏线程访问。
struct FMMDParsedPMXCacheEntry
{
	FString FilePath;
	FDateTime FileTimestamp;
	TUniquePtr<PMXDatas> Data;
};
static TArray<FMMDParsedPMXCacheEntry> GParsedPMXCache;

const PMXDatas* TMMDMeshBuilder::GetOrParsePMXData(const FString& PMXFilePath)
{
	if (PMXFilePath.IsEmpty() || !FPaths::FileExists(PMXFilePath))
	{
		return nullptr;
	}

	const FDateTime Timestamp = IFileManager::Get().GetTimeStamp(*PMXFilePath);

	for (int32 Index = 0; Index < GParsedPMXCache.Num(); ++Index)
	{
		FMMDParsedPMXCacheEntry& Entry = GParsedPMXCache[Index];
		if (Entry.FilePath.Equals(PMXFilePath, ESearchCase::IgnoreCase))
		{
			if (Entry.FileTimestamp == Timestamp && Entry.Data.IsValid())
			{
				return Entry.Data.Get();
			}
			GParsedPMXCache.RemoveAt(Index); // 文件已修改，丢弃旧缓存
			break;
		}
	}

	TPMXParser Parser;
	if (!Parser.ParsePMXFile(PMXFilePath))
	{
		return nullptr;
	}

	FMMDParsedPMXCacheEntry Entry;
	Entry.FilePath = PMXFilePath;
	Entry.FileTimestamp = Timestamp;
	Entry.Data = MakeUnique<PMXDatas>(MoveTemp(Parser.PMXInfo));
	GParsedPMXCache.Add(MoveTemp(Entry));

	while (GParsedPMXCache.Num() > 4)
	{
		GParsedPMXCache.RemoveAt(0);
	}

	UE_LOG(LogTemp, Log, TEXT("[MMD PMX Cache] 已解析并缓存: %s"), *PMXFilePath);
	return GParsedPMXCache.Last().Data.Get();
}


// 由准备好的导入数据创建 SkeletalMesh/Skeleton 资产并完成构建、Morph、保存（创建 UObject，游戏线程执行）
static USkeletalMesh* BuildSkeletalMeshAssetsFromImportData(FSkeletalMeshImportData& PMXImportData, const PMXDatas& PMXInfo, const FString& PackagePath, const FString& AssetName, const FString& PMXFilePath)
{
	FString PMXModelName = FixMMDName(FPaths::GetBaseFilename(PMXFilePath));
	const FString PreferredAssetName = AssetName.IsEmpty() ? FPaths::GetBaseFilename(PMXFilePath) : AssetName;
	FString CleanAssetName = FixMMDName(PreferredAssetName);

	UE_LOG(LogTemp, Log, TEXT("=== 开始构建骨骼网格：%s -> %s ==="), *AssetName, *CleanAssetName);

	FString BasePath = FString("/Game/MMDModels/") + PMXModelName + TEXT("/");
	FString ModelPath = BasePath + TEXT("Model/");
	FString SkeletonPath = BasePath + TEXT("Skeleton/");

	FString PackageName = ModelPath + CleanAssetName;
	UPackage* Package = CreatePackage(*PackageName);
	USkeletalMesh* SkeletalMesh = NewObject<USkeletalMesh>(Package, *CleanAssetName, RF_Public | RF_Standalone);

	FString SkeletonName = CleanAssetName + TEXT("_Skeleton");
	FString SkeletonPackageName = SkeletonPath + SkeletonName;
	UPackage* SkeletonPackage = CreatePackage(*SkeletonPackageName);
	USkeleton* Skeleton = NewObject<USkeleton>(SkeletonPackage, *SkeletonName, RF_Public | RF_Standalone);

	int32 SkeletalDepth = 0;
	FReferenceSkeleton RefSkeleton;

	SkeletalMeshImportUtils::ProcessImportMeshInfluences(PMXImportData, CleanAssetName);
	SkeletalMeshImportUtils::ProcessImportMeshSkeleton(Skeleton, RefSkeleton, SkeletalDepth, PMXImportData);

	SkeletalMesh->SetRefSkeleton(RefSkeleton);

	if (RefSkeleton.GetNum() > 0) {
		Skeleton->RecreateBoneTree(SkeletalMesh);
	}

	UE_LOG(LogTemp, Verbose, TEXT("[MMD诊断] ProcessImportMeshSkeleton/RecreateBoneTree后: RefSkeleton.GetNum()=%d, GetRawBoneNum()=%d, Skeleton虚拟骨骼=%d, Skeleton骨骼树=%d"),
		RefSkeleton.GetNum(), RefSkeleton.GetRawBoneNum(),
		Skeleton ? Skeleton->GetVirtualBones().Num() : -1,
		Skeleton ? Skeleton->GetReferenceSkeleton().GetNum() : -1);

	if (SkeletalMesh->GetLODNum() == 0)
	{
		FSkeletalMeshLODInfo LODInfo;
		LODInfo.ScreenSize.Default = 1.0f;
		LODInfo.LODHysteresis = 0.02f;

		LODInfo.BuildSettings.bRecomputeNormals = false;
		LODInfo.BuildSettings.bRecomputeTangents = false;
		LODInfo.BuildSettings.bUseMikkTSpace = false;
		LODInfo.BuildSettings.bComputeWeightedNormals = false;
		LODInfo.BuildSettings.bRemoveDegenerates = true;
		LODInfo.BuildSettings.bUseFullPrecisionUVs = false;
		LODInfo.BuildSettings.bUseHighPrecisionTangentBasis = false;

		LODInfo.bAllowCPUAccess = true;
		LODInfo.bSupportUniformlyDistributedSampling = false;

		SkeletalMesh->AddLODInfo(LODInfo);
		UE_LOG(LogTemp, Verbose, TEXT("LODInfo 创建完成"));
	}

	FSkeletalMeshModel* ImportedModel = SkeletalMesh->GetImportedModel();
	if (!ImportedModel) {
		SkeletalMesh->AllocateResourceForRendering();
		ImportedModel = SkeletalMesh->GetImportedModel();
	}

	TUniquePtr<FSkeletalMeshLODModel> PendingLOD = MakeUnique<FSkeletalMeshLODModel>();

	// 使用 MeshUtilities 构建骨骼网格
	IMeshUtilities& MeshUtilities = FModuleManager::Get().LoadModuleChecked<IMeshUtilities>("MeshUtilities");

	IMeshUtilities::MeshBuildOptions BuildOptions;
	BuildOptions.bComputeNormals = false;
	BuildOptions.bComputeTangents = false;
	BuildOptions.bUseMikkTSpace = false;
	BuildOptions.bComputeWeightedNormals = false;
	BuildOptions.bRemoveDegenerateTriangles = true;

	TArray<FVector3f> LODPoints;
	TArray<SkeletalMeshImportData::FMeshWedge> LODWedges;
	TArray<SkeletalMeshImportData::FMeshFace> LODFaces;
	TArray<SkeletalMeshImportData::FVertInfluence> LODInfluences;
	TArray<int32> LODPointToRawMap;

	PMXImportData.CopyLODImportData(LODPoints, LODWedges, LODFaces, LODInfluences, LODPointToRawMap);

	UE_LOG(LogTemp, Log, TEXT("LOD数据: 顶点=%d, 楔形点=%d, 面=%d, 影响=%d"),
		LODPoints.Num(), LODWedges.Num(), LODFaces.Num(), LODInfluences.Num());

	// 构建/变形/保存阶段进度反馈
	FScopedSlowTask BuildProgress(4, FText::FromString(TEXT("构建 MMD 骨骼网格...")));
	BuildProgress.MakeDialog();
	BuildProgress.EnterProgressFrame(1, FText::FromString(TEXT("构建骨骼网格几何...")));

	// LOD 只消费复制的几何数据。材质和贴图在游戏线程创建，与网格构建重叠。
	TFuture<bool> MeshResult = Async(EAsyncExecution::ThreadPool, [&]()
	{
		return MeshUtilities.BuildSkeletalMesh(*PendingLOD, CleanAssetName, RefSkeleton, LODInfluences,
			LODWedges, LODFaces, LODPoints, LODPointToRawMap, BuildOptions);
	});
	ImportMMDMaterialAssets(PMXImportData, PMXInfo, PMXFilePath);
	const bool bBuildSuccess = MeshResult.Get();
	SkeletalMeshImportUtils::ProcessImportMeshMaterials(SkeletalMesh->GetMaterials(), PMXImportData);

	if (!bBuildSuccess) {
		UE_LOG(LogTemp, Error, TEXT("骨骼网格构建失败"));
		return nullptr;
	}
	ImportedModel->LODModels.Empty();
	ImportedModel->LODModels.Add(PendingLOD.Release());
	FSkeletalMeshLODModel& LODModel = ImportedModel->LODModels[0];

	UE_LOG(LogTemp, Verbose, TEXT("[MMD诊断] BuildSkeletalMesh后: RefSkeleton.GetNum()=%d, GetRawBoneNum()=%d, LODModel.RequiredBones=%d, LODModel.ActiveBoneIndices=%d, Sections=%d"),
		RefSkeleton.GetNum(), RefSkeleton.GetRawBoneNum(),
		LODModel.RequiredBones.Num(), LODModel.ActiveBoneIndices.Num(), LODModel.Sections.Num());
	for (int32 _mmdSecIdx = 0; _mmdSecIdx < LODModel.Sections.Num(); ++_mmdSecIdx) {
		const FSkelMeshSection& _mmdSec = LODModel.Sections[_mmdSecIdx];
		UE_LOG(LogTemp, Verbose, TEXT("[MMD诊断] Section[%d] BoneMap=%d, 最大BoneIndex=%d"),
			_mmdSecIdx, _mmdSec.BoneMap.Num(),
			_mmdSec.BoneMap.Num() > 0 ? _mmdSec.BoneMap[_mmdSec.BoneMap.Num() - 1] : -1);
	}

	for (FSkelMeshSection& Section : LODModel.Sections)
	{
		const FString MaterialName = PMXInfo.ModelMaterials.IsValidIndex(Section.MaterialIndex)
			? (PMXInfo.ModelMaterials[Section.MaterialIndex].NameJP.IsEmpty() ? PMXInfo.ModelMaterials[Section.MaterialIndex].NameEN : PMXInfo.ModelMaterials[Section.MaterialIndex].NameJP)
			: FString(TEXT("Invalid"));
		UE_LOG(LogTemp, Verbose,
			TEXT("MMD_UE_SECTION SectionMaterialIndex=%d MaterialName='%s' Triangles=%u Vertices=%d BaseIndex=%u BaseVertex=%u"),
			Section.MaterialIndex,
			*MaterialName,
			Section.NumTriangles,
			Section.GetNumVertices(),
			Section.BaseIndex,
			Section.BaseVertexIndex);

		if (PMXInfo.ModelMaterials.IsValidIndex(Section.MaterialIndex))
		{
			// MMD 模型默认投射直射光阴影（与场景物体/地面保持一致）。
			// 原实现按 PMX 0x04(cast shadow) flag 控制，但测试模型该位常缺失导致角色完全无投影，
			// 这里强制投射（MMD 通用模型均带阴影；半透明材质引擎本身不投阴影，不受影响）。
			Section.bCastShadow = true;
		}
	}

	LODModel.NumTexCoords = FMath::Max<uint32>(1, PMXImportData.NumTexCoords);


	SkeletalMesh->SetSkeleton(Skeleton);
	if (!Skeleton->MergeAllBonesToBoneTree(SkeletalMesh, false))
	{
		UE_LOG(LogTemp, Error, TEXT("MMD import: failed to merge mesh reference bones into Skeleton."));
		return nullptr;
	}
	Skeleton->SetPreviewMesh(SkeletalMesh);

	SkeletalMesh->CalculateInvRefMatrices();

	BuildProgress.EnterProgressFrame(1, FText::FromString(TEXT("构建顶点变形目标（Morph）...")));
	const int32 ImportedMorphTargets = BuildMorphTargetsFromPMX(SkeletalMesh, PMXInfo);
	if (ImportedMorphTargets > 0)
	{
		UE_LOG(LogTemp, Log, TEXT("SkeletalMesh morph targets registered: %d"), ImportedMorphTargets);
	}

	UMMDModelDataAsset* ModelDataAsset = CreateMMDModelDataAssetForMesh(SkeletalMesh, PMXInfo, RefSkeleton, BasePath, CleanAssetName, PMXFilePath);
	SkeletalMesh->SetHasVertexColors(PMXImportData.bHasVertexColors);
	SkeletalMesh->SetVertexColorGuid(FGuid::NewGuid());
	if (!CreateMMDOutlineMaterialsForMesh(SkeletalMesh, PMXInfo, BasePath))
	{
		UE_LOG(LogTemp, Warning, TEXT("MMD import: outline materials could not be created or saved."));
	}
	if (ModelDataAsset != nullptr)
	{
		UE_LOG(LogTemp, Log, TEXT("MMDModelData asset created: %s | Bones=%d"), *ModelDataAsset->GetPathName(), ModelDataAsset->Bones.Num());
	}

	const TArray<FMatrix44f>& RefBasesInvMatrix = SkeletalMesh->GetRefBasesInvMatrix();
	UE_LOG(LogTemp, Verbose, TEXT("RefBasesInvMatrix 数量: %d"), RefBasesInvMatrix.Num());

	if (RefBasesInvMatrix.Num() == 0) {
		UE_LOG(LogTemp, Error, TEXT("RefBasesInvMatrix 未正确初始化！"));
	}

	if (PMXImportData.Faces.Num() > 0) {
		FBox BoundingBox(ForceInit);
		for (const SkeletalMeshImportData::FTriangle& Face : PMXImportData.Faces) {
			for (int32 CornerIndex = 0; CornerIndex < 3; ++CornerIndex)
			{
				const int32 WedgeIndex = Face.WedgeIndex[CornerIndex];
				if (!PMXImportData.Wedges.IsValidIndex(WedgeIndex))
				{
					continue;
				}

				const int32 PointIndex = PMXImportData.Wedges[WedgeIndex].VertexIndex;
				if (PMXImportData.Points.IsValidIndex(PointIndex))
				{
					BoundingBox += FVector(PMXImportData.Points[PointIndex]);
				}
			}
		}
		FBoxSphereBounds ActualBounds(BoundingBox);
		SkeletalMesh->SetImportedBounds(MakeMMDOutlineImportBounds(SkeletalMesh, ActualBounds));
	}
	else {
		FBoxSphereBounds DefaultBounds(FBox(FVector(-100, -100, -100), FVector(100, 100, 100)));
		SkeletalMesh->SetImportedBounds(MakeMMDOutlineImportBounds(SkeletalMesh, DefaultBounds));
	}

	// 修复：确保 LODModel.RequiredBones 与 RefSkeleton 一致
	// PostEditChange() 会触发 Build()，Build() 内部会调用 CacheDerivedData -> BuildLODModel -> BuildFromLODModel
	// BuildFromLODModel 会从 LODModel.RequiredBones 拷贝到 LODRenderData.RequiredBones
	// 如果 LODModel.RequiredBones 被 Build 过程中重建（如 MeshBuilderModule 路径），可能膨胀
	// 这里在 PostEditChange 之前和之后都做验证，确保数据一致
	{
		const int32 BoneCount = RefSkeleton.GetNum();
		// 验证 LODModel.RequiredBones
		if (LODModel.RequiredBones.Num() != BoneCount) {
			UE_LOG(LogTemp, Error, TEXT("[MMD修复] Build后 LODModel.RequiredBones(%d) != RefSkeleton.GetNum(%d)，重新计算"),
				LODModel.RequiredBones.Num(), BoneCount);
			USkeletalMesh::CalculateRequiredBones(LODModel, RefSkeleton, nullptr);
		}
		// 验证 ActiveBoneIndices 中没有越界索引
		for (int32 i = LODModel.ActiveBoneIndices.Num() - 1; i >= 0; --i) {
			if (LODModel.ActiveBoneIndices[i] >= BoneCount) {
				UE_LOG(LogTemp, Error, TEXT("[MMD修复] ActiveBoneIndices[%d]=%d 越界(骨骼数=%d)，移除"),
					i, LODModel.ActiveBoneIndices[i], BoneCount);
				LODModel.ActiveBoneIndices.RemoveAt(i);
			}
		}
		LODModel.ActiveBoneIndices.Sort();
		// 验证每个 Section 的 BoneMap 没有越界索引
		for (int32 si = 0; si < LODModel.Sections.Num(); ++si) {
			FSkelMeshSection& Sec = LODModel.Sections[si];
			for (int32 bi = Sec.BoneMap.Num() - 1; bi >= 0; --bi) {
				if (Sec.BoneMap[bi] >= BoneCount) {
					UE_LOG(LogTemp, Error, TEXT("[MMD修复] Section[%d].BoneMap[%d]=%d 越界(骨骼数=%d)，移除"),
						si, bi, Sec.BoneMap[bi], BoneCount);
					Sec.BoneMap.RemoveAt(bi);
				}
			}
		}
	}

	// 完成构建和初始化
	BuildProgress.EnterProgressFrame(1, FText::FromString(TEXT("编译网格资源...")));
	SkeletalMesh->PostEditChange();
	SkeletalMesh->MarkPackageDirty();

	// 注册资源
	FAssetRegistryModule::AssetCreated(SkeletalMesh);
	FAssetRegistryModule::AssetCreated(Skeleton);
	SkeletonPackage->MarkPackageDirty();

#if WITH_EDITOR
	// 所有网格修改完成后再等待一次编译并保存；禁止在构建中途 SavePackage。
	BuildProgress.EnterProgressFrame(1, FText::FromString(TEXT("等待网格编译并保存...")));
	TArray<USkinnedAsset*> SkinnedAssetsToFinish;
	SkinnedAssetsToFinish.Add(SkeletalMesh);
	FSkinnedAssetCompilingManager::Get().FinishCompilation(SkinnedAssetsToFinish);
	MMDImportBakeFaceData(SkeletalMesh);
	SaveMMDGeneratedAsset(ModelDataAsset, TEXT("MMDModelData"));
	SaveMMDGeneratedAsset(Skeleton, TEXT("Skeleton"));
	SaveMMDGeneratedAsset(SkeletalMesh, TEXT("SkeletalMesh"));
#endif

	UE_LOG(LogTemp, Log, TEXT("骨骼网格创建成功: %s"), *PackageName);

	return SkeletalMesh;
}

// ============================ 同步/异步导入入口 ============================

struct FMMDAsyncMeshImportState;
// 仅游戏线程访问的当前异步导入（同一时间只允许一个）
static TSharedPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe>& GetActiveMMDAsyncImport()
{
	static TSharedPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe> Active;
	return Active;
}

static bool& IsMMDAsyncImportServiceStopped()
{
	static bool Stopped = false;
	return Stopped;
}

USkeletalMesh* TMMDMeshBuilder::BuildSkeletalMeshFromPMX(const PMXDatas& PMXInfo, const FString& PackagePath, const FString& AssetName, const FString& PMXFilePath)
{
	// 贴图去重缓存按导入批次重置，保证重导时重新读取磁盘上的最新贴图内容
	ResetMMDTextureImportCache();

	FSkeletalMeshImportData PMXImportData;
	PreparePMXImportData(PMXImportData, PMXInfo, PMXFilePath);
	ResetMMDTextureImportCache();

	if (PMXImportData.Points.Num() == 0 || PMXImportData.Faces.Num() == 0) {
		UE_LOG(LogTemp, Error, TEXT("导入数据无效"));
		return nullptr;
	}

	return BuildSkeletalMeshAssetsFromImportData(PMXImportData, PMXInfo, PackagePath, AssetName, PMXFilePath);
}

// 异步导入状态机：后台线程（解析+数据准备）→ 游戏线程分帧（贴图/材质）→ 游戏线程收尾（构建/保存/回调）。
// 只允许游戏线程触碰 UObject；后台阶段只操作纯数据（PMXDatas / FSkeletalMeshImportData）。
struct FMMDAsyncMeshImportState : public TSharedFromThis<FMMDAsyncMeshImportState, ESPMode::ThreadSafe>
{	FMMDAsyncMeshImportState() = default;
	~FMMDAsyncMeshImportState()
	{
		if (TickerHandle.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
		}
	}

	// ---- 阶段 1/2：后台线程执行（解析 + 纯数据准备）----
	void RunBackgroundWork()
	{
		auto DispatchFailureOnGameThread = [WeakThis = TWeakPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe>(AsShared())]()
		{
			AsyncTask(ENamedThreads::GameThread, [WeakThis]()
			{
				if (TSharedPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe> State = WeakThis.Pin())
				{
					State->FinishAndNotify(nullptr);
				}
			});
		};

		TPMXParser Parser;
		if (bCancelled.load(std::memory_order_relaxed))
		{
			UE_LOG(LogTemp, Log, TEXT("[MMD 异步导入] 已取消: %s"), *PMXFilePath);
			DispatchFailureOnGameThread();
			return;
		}
		if (!Parser.ParsePMXFile(PMXFilePath))
		{
			UE_LOG(LogTemp, Error, TEXT("[MMD 异步导入] PMX 解析失败: %s"), *PMXFilePath);
			DispatchFailureOnGameThread();
			return;
		}
		PMXData = MakeUnique<PMXDatas>(MoveTemp(Parser.PMXInfo));

		PreparePMXImportData(*ImportData, *PMXData, PMXFilePath);

		if (bCancelled.load(std::memory_order_relaxed))
		{
			UE_LOG(LogTemp, Log, TEXT("[MMD 异步导入] 已取消: %s"), *PMXFilePath);
			DispatchFailureOnGameThread();
			return;
		}

		// 回游戏线程进入分帧材质阶段
		AsyncTask(ENamedThreads::GameThread, [WeakThis = TWeakPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe>(AsShared())]()
		{
			if (TSharedPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe> State = WeakThis.Pin())
			{
				State->BeginMaterialPhaseOnGameThread();
			}
		});
	}

	// ---- 阶段 3 入口：游戏线程，启动分帧材质导入 ----
	void BeginMaterialPhaseOnGameThread()
	{
		if (bFinished) return;
		if (bCancelled.load(std::memory_order_relaxed) || IsMMDAsyncImportServiceStopped())
		{
			FinishAndNotify(nullptr);
			return;
		}
		if (ImportData->Points.Num() == 0 || ImportData->Faces.Num() == 0)
		{
			UE_LOG(LogTemp, Error, TEXT("导入数据无效"));
			FinishAndNotify(nullptr);
			return;
		}

		// 单批次开始：重置贴图去重缓存；空材质兜底
		ResetMMDTextureImportCache();
		if (PMXData->ModelMaterials.Num() == 0)
		{
			SkeletalMeshImportData::FMaterial DefaultMaterial;
			DefaultMaterial.MaterialImportName = TEXT("DefaultMaterial");
			ImportData->Materials.Add(DefaultMaterial);
		}
		else
		{
			ImportData->Materials.Reserve(PMXData->ModelMaterials.Num());
		}

		UE_LOG(LogTemp, Log, TEXT("[MMD 异步导入] 数据准备完成，开始分帧导入材质: %s（材质 %d 个）"),
			*PMXFilePath, PMXData->ModelMaterials.Num());

		// 给后台 LOD 独立的几何快照，材质继续在游戏线程分帧导入。
		bMaterialPhase = true;
		BeginBuildOnGameThread();
		if (bFinished) return;
		TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateSP(this, &FMMDAsyncMeshImportState::TickMaterials), 0.0f);
	}

	// ---- 阶段 3：游戏线程分帧导入贴图/材质（每帧限时，保持编辑器响应）----
	bool TickMaterials(float DeltaTime)
	{
		if (bFinished) return false;
		if (bCancelled.load(std::memory_order_relaxed) || IsMMDAsyncImportServiceStopped())
		{
			// 几何任务尚未返回时，由其回调完成取消，避免在此阻塞编辑器。
			if (bGeometryReady) FinishAndNotify(nullptr);
			return false;
		}
		const double FrameStart = FPlatformTime::Seconds();
		const int32 TotalMaterials = PMXData->ModelMaterials.Num();

		while (NextMaterialIndex < TotalMaterials && (FPlatformTime::Seconds() - FrameStart) < 0.012)
		{
			if (bCancelled.load(std::memory_order_relaxed))
			{
				if (bGeometryReady) FinishAndNotify(nullptr);
				return false;
			}
			ImportData->Materials.Add(ImportSingleMMDMaterialAsset(
				PMXData->ModelMaterials[NextMaterialIndex], *PMXData, PMXPath, PMXModelName, NextMaterialIndex, bStandardMaterials));
			++NextMaterialIndex;
		}

		// 进度上报（限频，避免每帧刷状态栏）
		const double Now = FPlatformTime::Seconds();
		if (Now - LastProgressReportTime > 0.4)
		{
			LastProgressReportTime = Now;
			MMDImportSetting::ShowGlobalImportProgress(FString::Printf(
				TEXT("正在后台导入材质 %d/%d..."), NextMaterialIndex, TotalMaterials));
		}

		if (NextMaterialIndex >= TotalMaterials)
		{
			ResetMMDTextureImportCache();
			ImportData->MaxMaterialIndex = FMath::Max(0, ImportData->Materials.Num() - 1);
			bMaterialsReady = true;
			if (bGeometryReady) SwapAndFinalize();
			return false;
		}
		return true; // 继续 tick
	}

// ---- 阶段 4a（游戏线程）：创建 UObject + 骨架 + LOD 数据准备，发出后台构建请求 ----
		void BeginBuildOnGameThread()
		{
			if (bFinished) return;
			if (bCancelled.load(std::memory_order_relaxed) || IsMMDAsyncImportServiceStopped())
			{
				FinishAndNotify(nullptr);
				return;
			}
			MMDImportSetting::ShowGlobalImportProgress(TEXT("构建 MMD 骨骼网格资产..."));

			PMXModelDirName = FixMMDName(FPaths::GetBaseFilename(PMXFilePath));
			CleanAsset = FixMMDName(FPaths::GetBaseFilename(PMXFilePath));
			CleanBasePath = FString("/Game/MMDModels/") + PMXModelDirName + TEXT("/");
			CleanSkeletonName = CleanAsset + TEXT("_Skeleton");

			const FString MeshPkgName = CleanBasePath + TEXT("Model/") + CleanAsset;
			const FString SkeletonPkgName = CleanBasePath + TEXT("Skeleton/") + CleanSkeletonName;

			SkeletalMeshPackage = CreatePackage(*MeshPkgName);
			SkeletalMesh = NewObject<USkeletalMesh>(SkeletalMeshPackage, *CleanAsset, RF_Public | RF_Standalone);
			SkeletonPackage = CreatePackage(*SkeletonPkgName);
			Skeleton = NewObject<USkeleton>(SkeletonPackage, *CleanSkeletonName, RF_Public | RF_Standalone);

			int32 SkeletalDepth = 0;
			SkeletalMeshImportUtils::ProcessImportMeshInfluences(*ImportData, CleanAsset);
			SkeletalMeshImportUtils::ProcessImportMeshSkeleton(Skeleton, LODRefSkeleton, SkeletalDepth, *ImportData);

			SkeletalMesh->SetRefSkeleton(LODRefSkeleton);
			if (LODRefSkeleton.GetNum() > 0) {
				Skeleton->RecreateBoneTree(SkeletalMesh);
			}

			if (SkeletalMesh->GetLODNum() == 0)
			{
				FSkeletalMeshLODInfo LODInfo;
				LODInfo.ScreenSize.Default = 1.0f;
				LODInfo.LODHysteresis = 0.02f;
				LODInfo.BuildSettings.bRecomputeNormals = false;
				LODInfo.BuildSettings.bRecomputeTangents = false;
				LODInfo.BuildSettings.bUseMikkTSpace = false;
				LODInfo.BuildSettings.bComputeWeightedNormals = false;
				LODInfo.BuildSettings.bRemoveDegenerates = true;
				LODInfo.BuildSettings.bUseFullPrecisionUVs = false;
				LODInfo.BuildSettings.bUseHighPrecisionTangentBasis = false;
				LODInfo.bAllowCPUAccess = true;
				LODInfo.bSupportUniformlyDistributedSampling = false;
				SkeletalMesh->AddLODInfo(LODInfo);
			}

			LODNumTexCoords = FMath::Max<uint32>(1, ImportData->NumTexCoords);
			MeshName = CleanAsset;

			LODBuildOptions.bComputeNormals = false;
			LODBuildOptions.bComputeTangents = false;
			LODBuildOptions.bUseMikkTSpace = false;
			LODBuildOptions.bComputeWeightedNormals = false;
			LODBuildOptions.bRemoveDegenerateTriangles = true;

			ImportData->CopyLODImportData(LODPoints, LODWedges, LODFaces, LODInfluences, LODPointToRawMap);

			MeshUtilities = &FModuleManager::Get().LoadModuleChecked<IMeshUtilities>("MeshUtilities");
			// 启动后台 LOD 构建
			LODWork = Async(EAsyncExecution::ThreadPool, [WeakThis = TWeakPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe>(AsShared())]()
			{
				if (TSharedPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe> State = WeakThis.Pin())
				{
					State->BuildLODOnBackgroundThread();
				}
			});
		}

		// ---- 阶段 4b（后台线程）：纯数据构建 LOD 模型 ----
		void BuildLODOnBackgroundThread()
		{
			if (bCancelled.load(std::memory_order_relaxed))
			{
				AsyncTask(ENamedThreads::GameThread, [WeakThis = TWeakPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe>(AsShared())]()
				{
					if (auto S = WeakThis.Pin()) S->FinishAndNotify(nullptr);
				});
				return;
			}

			BackgroundLODModel = MakeUnique<FSkeletalMeshLODModel>();
			const bool bOK = MeshUtilities->BuildSkeletalMesh(
				*BackgroundLODModel,
				MeshName,
				LODRefSkeleton,
				LODInfluences,
				LODWedges,
				LODFaces,
				LODPoints,
				LODPointToRawMap,
				LODBuildOptions
			);

			if (!bOK || bCancelled.load(std::memory_order_relaxed))
			{
				if (bOK)
				{
					UE_LOG(LogTemp, Log, TEXT("[MMD 异步导入] 已取消: %s"), *PMXFilePath);
				}
				else
				{
					UE_LOG(LogTemp, Error, TEXT("[MMD 异步导入] 骨骼网格构建失败"));
				}
				AsyncTask(ENamedThreads::GameThread, [WeakThis = TWeakPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe>(AsShared())]()
				{
					if (auto S = WeakThis.Pin()) S->FinishAndNotify(nullptr);
				});
				return;
			}

			AsyncTask(ENamedThreads::GameThread, [WeakThis = TWeakPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe>(AsShared())]()
			{
				if (auto S = WeakThis.Pin(); S && !S->bFinished)
				{
					S->bGeometryReady = true;
					if (S->bCancelled.load(std::memory_order_relaxed)) S->FinishAndNotify(nullptr);
					else if (S->bMaterialsReady) S->SwapAndFinalize();
				}
			});
		}

		// ---- 阶段 4c（游戏线程）：装入 LOD + Morph + 保存，完成后回调 ----
		void SwapAndFinalize()
		{
			if (bFinished) return;
			if (!SkeletalMesh || bCancelled.load(std::memory_order_relaxed) || IsMMDAsyncImportServiceStopped())
			{
				FinishAndNotify(nullptr);
				return;
			}

			FSkeletalMeshModel* ImportedModel = SkeletalMesh->GetImportedModel();
			SkeletalMeshImportUtils::ProcessImportMeshMaterials(SkeletalMesh->GetMaterials(), *ImportData);
			if (!ImportedModel || !BackgroundLODModel.IsValid())
			{
				FinishAndNotify(nullptr);
				return;
			}
			if (ImportedModel->LODModels.Num() == 0)
			{
				ImportedModel->LODModels.Add(BackgroundLODModel.Release());
			}
			else
			{
				// 理论上不会发生（网格是本次新建的），保守起见不覆盖已有 LOD
				UE_LOG(LogTemp, Warning, TEXT("[MMD 异步导入] 目标网格已有 LOD，跳过后台构建结果"));
				BackgroundLODModel.Reset();
			}
			FSkeletalMeshLODModel& LODModel = ImportedModel->LODModels[0];

			// Section 属性
			for (FSkelMeshSection& Section : LODModel.Sections)
			{
				Section.bCastShadow = true;
			}
			LODModel.NumTexCoords = LODNumTexCoords;

			SkeletalMesh->SetSkeleton(Skeleton);
			if (!Skeleton->MergeAllBonesToBoneTree(SkeletalMesh, false))
			{
				UE_LOG(LogTemp, Error, TEXT("MMD async import: failed to merge mesh reference bones into Skeleton."));
				FinishAndNotify(nullptr);
				return;
			}
			Skeleton->SetPreviewMesh(SkeletalMesh);
			SkeletalMesh->CalculateInvRefMatrices();

			// Morphs
			const int32 ImportedMorphCount = BuildMorphTargetsFromPMX(SkeletalMesh, *PMXData);
			if (ImportedMorphCount > 0)
			{
				UE_LOG(LogTemp, Log, TEXT("SkeletalMesh morph targets registered: %d"), ImportedMorphCount);
			}

			// DataAsset
			UMMDModelDataAsset* ModelDataAsset = CreateMMDModelDataAssetForMesh(
				SkeletalMesh, *PMXData, LODRefSkeleton, CleanBasePath, CleanAsset, PMXFilePath);
			SkeletalMesh->SetHasVertexColors(ImportData->bHasVertexColors);
			SkeletalMesh->SetVertexColorGuid(FGuid::NewGuid());
			if (!CreateMMDOutlineMaterialsForMesh(SkeletalMesh, *PMXData, CleanBasePath))
			{
				UE_LOG(LogTemp, Warning, TEXT("MMD import: outline materials could not be created or saved."));
			}
			if (ModelDataAsset)
			{
				UE_LOG(LogTemp, Log, TEXT("MMDModelData asset created: %s | Bones=%d"),
					*ModelDataAsset->GetPathName(), ModelDataAsset->Bones.Num());
			}

			// Bounds
			if (ImportData->Faces.Num() > 0)
			{
				FBox BoundingBox(ForceInit);
				for (const SkeletalMeshImportData::FTriangle& Face : ImportData->Faces)
				{
					for (int32 Corner = 0; Corner < 3; ++Corner)
					{
						const int32 WI = Face.WedgeIndex[Corner];
						if (ImportData->Wedges.IsValidIndex(WI))
						{
							const auto& LWedge = ImportData->Wedges[WI];
							const int32 PIdx = LWedge.VertexIndex;
							if (ImportData->Points.IsValidIndex(PIdx))
								BoundingBox += FVector(ImportData->Points[PIdx]);
						}
					}
				}
				SkeletalMesh->SetImportedBounds(MakeMMDOutlineImportBounds(SkeletalMesh, FBoxSphereBounds(BoundingBox)));
			}
			else
			{
				SkeletalMesh->SetImportedBounds(MakeMMDOutlineImportBounds(SkeletalMesh, FBoxSphereBounds(FBox(FVector(-100,-100,-100), FVector(100,100,100)))));
			}

			// RequiredBones 修复
			{
				const int32 BoneCount = LODRefSkeleton.GetNum();
				if (LODModel.RequiredBones.Num() != BoneCount)
					USkeletalMesh::CalculateRequiredBones(LODModel, LODRefSkeleton, nullptr);
				for (int32 i = LODModel.ActiveBoneIndices.Num() - 1; i >= 0; --i)
					if (LODModel.ActiveBoneIndices[i] >= BoneCount)
						LODModel.ActiveBoneIndices.RemoveAt(i);
				LODModel.ActiveBoneIndices.Sort();
				for (int32 si = 0; si < LODModel.Sections.Num(); ++si)
				{
					FSkelMeshSection& Sec = LODModel.Sections[si];
					for (int32 bi = Sec.BoneMap.Num() - 1; bi >= 0; --bi)
						if (Sec.BoneMap[bi] >= BoneCount)
							Sec.BoneMap.RemoveAt(bi);
				}
			}

			SkeletalMesh->PostEditChange();
			SkeletalMesh->MarkPackageDirty();

			FAssetRegistryModule::AssetCreated(SkeletalMesh);
			FAssetRegistryModule::AssetCreated(Skeleton);
			SkeletonPackage->MarkPackageDirty();

			// 编译 + 保存
#if WITH_EDITOR
			{
				TArray<USkinnedAsset*> SkinnedAssets;
				SkinnedAssets.Add(SkeletalMesh);
				FSkinnedAssetCompilingManager::Get().FinishCompilation(SkinnedAssets);
				MMDImportBakeFaceData(SkeletalMesh);
				SaveMMDGeneratedAsset(ModelDataAsset, TEXT("MMDModelData"));
				SaveMMDGeneratedAsset(Skeleton, TEXT("Skeleton"));
				SaveMMDGeneratedAsset(SkeletalMesh, TEXT("SkeletalMesh"));
			}
#endif

			UE_LOG(LogTemp, Log, TEXT("[MMD 异步导入] 骨骼网格创建成功: %s"), *SkeletalMesh->GetPathName());
			FinishAndNotify(SkeletalMesh);
		}

	void WaitForSubmittedWorkers()
	{
		// 后台工作只提交 GT 回调、不等待 GT；不持锁等待，避免 DLL 关闭后遗留代码继续执行。
		if (ParseWork.IsValid()) ParseWork.Wait();
		if (LODWork.IsValid()) LODWork.Wait();
	}

	void RemoveMaterialTicker()
	{
		if (TickerHandle.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
			TickerHandle.Reset();
		}
	}

	void FinishAndNotify(USkeletalMesh* BuiltMesh)
	{
		if (bFinished) return;
		bFinished = true;
		RemoveMaterialTicker();
		// 回调可能比后台 Future 的完成标记先运行，清 Active 前收齐这个短暂窗口。
		WaitForSubmittedWorkers();

		// 回调可直接开始下一批导入，因此先释放活动批次（仅游戏线程访问）。
		if (GetActiveMMDAsyncImport() == AsShared())
		{
			ResetMMDTextureImportCache();
			GetActiveMMDAsyncImport().Reset();
		}

		if (!bSuppressCallbacks && OnFinished)
		{
			OnFinished(BuiltMesh, PMXData.Get());
		}
	}

	// ---- 状态字段 ----
	FString PMXFilePath;
	FString PackagePath;
	FString AssetName;
	FString PMXPath;
	FString PMXModelName;
	// 分帧导入期间切换选项，只影响下一个模型。
	const bool bStandardMaterials = TMMDMeshBuilder::IsUseStandardMaterials();
	FMMDMeshImportFinished OnFinished;

	std::atomic<bool> bCancelled{false};
	bool bFinished = false;
	bool bSuppressCallbacks = false;
	TFuture<void> ParseWork;
	TFuture<void> LODWork;
	IMeshUtilities* MeshUtilities = nullptr;
	bool bMaterialsReady = false;
	bool bGeometryReady = false;
	bool bMaterialPhase = false;

	TUniquePtr<PMXDatas> PMXData;
	TUniquePtr<FSkeletalMeshImportData> ImportData;
	int32 NextMaterialIndex = 0;
	double LastProgressReportTime = 0.0;
	FTSTicker::FDelegateHandle TickerHandle;

	// 阶段 4 后台构建 LOD 的输入/输出
	TUniquePtr<FSkeletalMeshLODModel> BackgroundLODModel;
	FString MeshName;
	FReferenceSkeleton LODRefSkeleton;
	TArray<FVector3f> LODPoints;
	TArray<SkeletalMeshImportData::FMeshWedge> LODWedges;
	TArray<SkeletalMeshImportData::FMeshFace> LODFaces;
	TArray<SkeletalMeshImportData::FVertInfluence> LODInfluences;
	TArray<int32> LODPointToRawMap;
	IMeshUtilities::MeshBuildOptions LODBuildOptions;
	int32 LODNumTexCoords = 1;

	// 阶段 4 创建的游戏线程资产（在 Phase4a→4c 间保持）
	UPackage* SkeletalMeshPackage = nullptr;
	USkeletalMesh* SkeletalMesh = nullptr;
	USkeleton* Skeleton = nullptr;
	UPackage* SkeletonPackage = nullptr;
	FString BasePath; FString CleanBasePath; FString PMXModelDirName; FString CleanAsset; FString CleanSkeletonName;
};

FText FMMDAsyncMeshImportHandle::GetProgressText() const
{
	check(IsInGameThread());
	const auto State = StatePtr.Pin();
	if (!State || State->bFinished) return FText::FromString(TEXT("保存材质和贴图…"));
	if (!State->bMaterialPhase) return FText::FromString(TEXT("读取模型与骨架…"));
	if (!State->bMaterialsReady)
		return FText::FromString(FString::Printf(TEXT("导入材质与贴图  %d / %d"), State->NextMaterialIndex, State->PMXData->ModelMaterials.Num()));
	return FText::FromString(State->bGeometryReady ? TEXT("生成表情与模型资产…") : TEXT("构建骨骼网格…"));
}

void FMMDAsyncMeshImportHandle::Cancel()
{
	if (TSharedPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe> State = StatePtr.Pin())
	{
		State->bCancelled.store(true, std::memory_order_relaxed);
	}
}

bool FMMDAsyncMeshImportHandle::IsCancelled() const
{
	if (TSharedPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe> State = StatePtr.Pin())
	{
		return State->bCancelled.load(std::memory_order_relaxed);
	}
	return false;
}

TSharedPtr<FMMDAsyncMeshImportHandle> TMMDMeshBuilder::ImportSkeletalMeshFromPMXAsync(
	const FString& PMXFilePath, const FString& PackagePath, const FString& AssetName,
	FMMDMeshImportFinished OnFinished)
{
	check(IsInGameThread());
	if (IsMMDAsyncImportServiceStopped())
	{
		UE_LOG(LogTemp, Warning, TEXT("[MMD 异步导入] 服务已关闭，忽略本次请求: %s"), *PMXFilePath);
		return nullptr;
	}
	// 同一时间只允许一个异步导入（贴图去重缓存/全局状态按单批次设计）
	if (GetActiveMMDAsyncImport().IsValid())
	{
		UE_LOG(LogTemp, Warning, TEXT("[MMD 异步导入] 已有导入进行中，忽略本次请求: %s"), *PMXFilePath);
		return nullptr;
	}

	TSharedRef<FMMDAsyncMeshImportState, ESPMode::ThreadSafe> State = MakeShared<FMMDAsyncMeshImportState, ESPMode::ThreadSafe>();
	State->PMXFilePath = PMXFilePath;
	State->PackagePath = PackagePath;
	State->AssetName = AssetName;
	State->PMXPath = FPaths::GetPath(PMXFilePath);
	State->PMXModelName = FPaths::GetBaseFilename(PMXFilePath);
	// 调用方显式指定了规范化的模型目录时，材质也放在这个目录内，避免空格、连字符导致分散写盘。
	const FString ModelFolder = FixMMDName(State->PMXModelName);
	if (PackagePath == TEXT("/Game/MMDModels/") + ModelFolder) State->PMXModelName = ModelFolder;
	State->OnFinished = MoveTemp(OnFinished);
	State->ImportData = MakeUnique<FSkeletalMeshImportData>();
	GetActiveMMDAsyncImport() = State;

	UE_LOG(LogTemp, Log, TEXT("[MMD 异步导入] 开始: %s"), *PMXFilePath);

	// 后台线程：解析 + 数据准备（纯数据，不触碰 UObject）
	State->ParseWork = Async(EAsyncExecution::ThreadPool, [WeakState = TWeakPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe>(State)]()
	{
		if (TSharedPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe> S = WeakState.Pin())
		{
			S->RunBackgroundWork();
		}
	});

	TSharedPtr<FMMDAsyncMeshImportHandle> Handle = MakeShared<FMMDAsyncMeshImportHandle>();
	Handle->StatePtr = State;
	return Handle;
}

void TMMDMeshBuilder::InitializeAsyncImports()
{
	check(IsInGameThread());
	if (!GetActiveMMDAsyncImport().IsValid()) IsMMDAsyncImportServiceStopped() = false;
}

void TMMDMeshBuilder::ShutdownAsyncImports()
{
	check(IsInGameThread());
	IsMMDAsyncImportServiceStopped() = true;
	TSharedPtr<FMMDAsyncMeshImportState, ESPMode::ThreadSafe> State = GetActiveMMDAsyncImport();
	if (State.IsValid())
	{
		State->bCancelled.store(true, std::memory_order_relaxed);
		State->bSuppressCallbacks = true;
		State->OnFinished = nullptr;
		State->RemoveMaterialTicker();
		State->WaitForSubmittedWorkers();
	}
	// 两个 worker 已经返回，因此它们提交的回调此时均已入队；一次排空即可。
	FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
	if (State.IsValid()) State->FinishAndNotify(nullptr);
	GetActiveMMDAsyncImport().Reset();
}

UIKRigDefinition* TMMDMeshBuilder::BuildIKRigFromPMX(USkeletalMesh* SkeletalMesh, const FString& PMXFilePath)
{
#if WITH_EDITOR
	if (!SkeletalMesh) {
		UE_LOG(LogTemp, Error, TEXT("SkeletalMesh is null"));
		return nullptr;
	}
	auto FindMMDBone = [SkeletalMesh](const TArray<FString>& PossibleNames) -> FName
		{
			const FReferenceSkeleton& RefSkeleton = SkeletalMesh->GetRefSkeleton();
			for (const FString& BoneName : PossibleNames)
			{
				FName FoundName = FName(*BoneName);
				int32 BoneIndex = RefSkeleton.FindBoneIndex(FoundName);
				if (BoneIndex != INDEX_NONE)
				{
					UE_LOG(LogTemp, Log, TEXT("Found bone: %s"), *BoneName);
					return FoundName;
				}
			}
			return NAME_None;
		};
	FString PMXModelName = FixMMDName(FPaths::GetBaseFilename(PMXFilePath));
	FString IKRigPath = FString("/Game/MMDModels/") + PMXModelName + TEXT("/Animation");
	FString IKRigName = PMXModelName + TEXT("_IKRig");

	FString UniquePackageName, UniqueAssetName; {
		FAssetToolsModule& AssetToolsModule = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools");
		AssetToolsModule.Get().CreateUniqueAssetName(IKRigPath + TEXT("/") + IKRigName, TEXT(""), UniquePackageName, UniqueAssetName);
	}

	UPackage* Package = CreatePackage(*UniquePackageName);
	if (!Package)
	{
		UE_LOG(LogTemp, Error, TEXT("Failed to create package: %s"), *UniquePackageName);
		return nullptr;
	}

	UIKRigDefinition* IKRig = NewObject<UIKRigDefinition>(
		Package,
		UIKRigDefinition::StaticClass(),
		FName(*UniqueAssetName),
		RF_Public | RF_Standalone
	);
	if (!IKRig)
	{
		UE_LOG(LogTemp, Error, TEXT("Failed to create IKRigDefinition"));
		return nullptr;
	}

	UIKRigController* Controller = UIKRigController::GetController(IKRig);
	if (!Controller)
	{
		UE_LOG(LogTemp, Error, TEXT("Failed to get IKRigController"));
		return nullptr;
	}

	Controller->SetSkeletalMesh(SkeletalMesh);
	UE_LOG(LogTemp, Log, TEXT("Set SkeletalMesh for IKRig: %s"), *SkeletalMesh->GetName());

	FName RetargetRootBone = FindMMDBone({
			TEXT("腰"),      
			TEXT("Waist"),
			TEXT("センター"), 
			TEXT("Center"),
			TEXT("下半身"),    
			TEXT("LowerBody"),
			TEXT("Hips")
		});
	if (RetargetRootBone != NAME_None)
	{
		Controller->SetRetargetRoot(RetargetRootBone);
		UE_LOG(LogTemp, Log, TEXT("✅ Set Retarget Root: %s"), *RetargetRootBone.ToString());
	}
	else
	{
		UE_LOG(LogTemp, Warning, TEXT("⚠️ Could not find Retarget Root bone"));
	}
	// 添加重定向链
	{
		struct FMMDRetargetChain
		{
			FString ChainName;
			TArray<FString> StartBoneNames;
			TArray<FString> EndBoneNames;
		};
		TArray<FMMDRetargetChain> Chains = {
			{ TEXT("Root"),        { TEXT("Root") }, { TEXT("Root") } },

			{ TEXT("Spine"),       { TEXT("上半身") }, { TEXT("上半身2") } },

			{ TEXT("Neck"),        { TEXT("首") }, { TEXT("首") } },

			{ TEXT("Head"),        { TEXT("頭") }, { TEXT("頭") } },

			{ TEXT("RightArm"),    { TEXT("右腕") }, { TEXT("右手首") } },

			// ✅ 左腕、左手首（日文）- 注意截图是"左肩"开始
			{ TEXT("LeftArm"),     { TEXT("左腕") }, { TEXT("左手首") } },

			// ✅ 右足、右足先（日文）- EX是英文
			{ TEXT("RightLeg"),    { TEXT("右足D") }, { TEXT("右足先EX") } },

			// ✅ 左足、左足先（日文）
			{ TEXT("LeftLeg"),     { TEXT("左足D") }, { TEXT("左足先EX") } },

			// ✅ 手指（日文）- 親指、人指、中指、薬指、小指
			{ TEXT("LeftThumb"),   { TEXT("左親指０") }, { TEXT("左親指２") } },
			{ TEXT("LeftIndex"),   { TEXT("左人指１") }, { TEXT("左人指３") } },
			{ TEXT("LeftMiddle"),  { TEXT("左中指１") }, { TEXT("左中指３") } },
			{ TEXT("LeftRing"),    { TEXT("左薬指１") }, { TEXT("左薬指３") } },
			{ TEXT("LeftPinky"),   { TEXT("左小指１") }, { TEXT("左小指３") } },

			{ TEXT("RightThumb"),  { TEXT("右親指０") }, { TEXT("右親指２") } },
			{ TEXT("RightIndex"),  { TEXT("右人指１") }, { TEXT("右人指３") } },
			{ TEXT("RightMiddle"), { TEXT("右中指１") }, { TEXT("右中指３") } },
			{ TEXT("RightRing"),   { TEXT("右薬指１") }, { TEXT("右薬指３") } },
			{ TEXT("RightPinky"),  { TEXT("右小指１") }, { TEXT("右小指３") } },

			// ✅ 肩（日文）
			{ TEXT("LeftClavicle"), { TEXT("左肩") }, { TEXT("左肩") } },
			{ TEXT("RightClavicle"),{ TEXT("右肩") }, { TEXT("右肩") } }
		};

		int32 ChainCount = 0;
		for (const FMMDRetargetChain& Chain : Chains) {
			FName StartBone = FindMMDBone(Chain.StartBoneNames);
			FName EndBone = FindMMDBone(Chain.EndBoneNames);

			if (StartBone != NAME_None && EndBone != NAME_None)
			{
				FName ChainFName = FName(*Chain.ChainName);

				Controller->AddRetargetChain(ChainFName, StartBone, EndBone, NAME_None);
				ChainCount++;

				UE_LOG(LogTemp, Log, TEXT("✅ Added Retarget Chain: %s (%s -> %s)"),
					*Chain.ChainName, *StartBone.ToString(), *EndBone.ToString());
			}
			else
			{
				UE_LOG(LogTemp, Warning, TEXT("⚠️ Could not find bones for chain: %s"), *Chain.ChainName);
			}
		}
	}
	// 添加IK目标
	{
		struct FMMDIKGoal
		{
			FString GoalName;
			TArray<FString> BoneNames;
		};
		TArray<FMMDIKGoal> IKGoals = {
			// 左脚IK
			{
				TEXT("LeftFoot_IK"),
				{TEXT("左足首"), TEXT("LeftAnkle"), TEXT("LeftFoot")}
			},
			// 右脚IK
			{
				TEXT("RightFoot_IK"),
				{TEXT("右足首"), TEXT("RightAnkle"), TEXT("RightFoot")}
			},
			// 左手IK
			{
				TEXT("LeftHand_IK"),
				{TEXT("左手首"), TEXT("LeftWrist"), TEXT("LeftHand")}
			},
			// 右手IK
			{
				TEXT("RightHand_IK"),
				{TEXT("右手首"), TEXT("RightWrist"), TEXT("RightHand")}
			}
		};
		int32 GoalCount = 0;
		for (const FMMDIKGoal& Goal : IKGoals)
		{
			FName GoalBone = FindMMDBone(Goal.BoneNames);

			if (GoalBone != NAME_None)
			{
				FName GoalName = FName(*Goal.GoalName);

				Controller->AddNewGoal(GoalName, GoalBone);
				GoalCount++;
			}
			else
			{
				UE_LOG(LogTemp, Warning, TEXT("⚠️ Could not find bone for goal: %s"), *Goal.GoalName);
			}
		}
	}
	// 创建FBIK求解器
	{
#if ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 8
		int32 SolverIndex = Controller->AddSolver(TEXT("/Script/IKRig.FullBodyIKSolver"));
#else
		int32 SolverIndex = Controller->AddSolver(UIKRigFBIKSolver::StaticClass());
#endif

		if (SolverIndex != INDEX_NONE)
		{
			UE_LOG(LogTemp, Log, TEXT("✅ Added FBIK Solver at index: %d"), SolverIndex);

			// 连接Goals到求解器
			TArray<FName> GoalNames = {
				TEXT("LeftFoot_IK"),
				TEXT("RightFoot_IK"),
				TEXT("LeftHand_IK"),
				TEXT("RightHand_IK")
			};

			int32 ConnectedCount = 0;
			for (const FName& GoalName : GoalNames)
			{
				bool bConnected = Controller->ConnectGoalToSolver(GoalName, SolverIndex);

				if (bConnected)
				{
					ConnectedCount++;
					UE_LOG(LogTemp, Log, TEXT("✅ Connected Goal to Solver: %s"), *GoalName.ToString());
				}
			}

			UE_LOG(LogTemp, Log, TEXT("📊 Connected %d/%d Goals to Solver"), ConnectedCount, GoalNames.Num());
		}
		else
		{
			UE_LOG(LogTemp, Warning, TEXT("⚠️ Failed to add FBIK Solver"));
		}
	}

	Package->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(IKRig);

	const FString FilePath = FPackageName::LongPackageNameToFilename(
		Package->GetName(),
		FPackageName::GetAssetPackageExtension()
	);

	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GError;
	SaveArgs.SaveFlags = SAVE_None;
	SaveArgs.bWarnOfLongFilename = false;

	if (UPackage::SavePackage(Package, IKRig, *FilePath, SaveArgs))
	{
		UE_LOG(LogTemp, Log, TEXT("Successfully saved IKRig: %s"), *FilePath);
		UE_LOG(LogTemp, Log, TEXT("IKRig created with MMD bone mapping"));
	}
	else
	{
		UE_LOG(LogTemp, Error, TEXT("Failed to save IKRig: %s"), *FilePath);
	}

	return IKRig;

#else
	UE_LOG(LogTemp, Error, TEXT("IKRig can only be created in the editor."));
	return nullptr;
#endif
}

UAnimBlueprint* TMMDMeshBuilder::BuildAnimBlueprint(USkeletalMesh* SkeletalMesh, const FString& PMXFilePath)
{
	if (!SkeletalMesh) {
		UE_LOG(LogTemp, Error, TEXT("SkeletalMesh is null"));
		return nullptr;
	}

	FString PMXModelName = FixMMDName(FPaths::GetBaseFilename(PMXFilePath));
	FString AnimBPPackagePath = FString("/Game/MMDModels/") + PMXModelName + TEXT("/Animation");
	FString AnimBPName = PMXModelName + TEXT("_AnimBP");

	USkeleton* Skeleton = SkeletalMesh->GetSkeleton();
	if (!Skeleton) {
		UE_LOG(LogTemp, Error, TEXT("TargetMesh has no skeleton"));
		return nullptr;
	}

	FString UniquePackageName, UniqueAssetName;
	{
		FAssetToolsModule& AssetToolsModule = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools");
		AssetToolsModule.Get().CreateUniqueAssetName(AnimBPPackagePath + TEXT("/") + AnimBPName, TEXT(""), UniquePackageName, UniqueAssetName);
	}
	UPackage* Package = CreatePackage(*UniquePackageName);
	if (!Package) {
		UE_LOG(LogTemp, Error, TEXT("Failed to create package: %s"), *UniquePackageName);
		return nullptr;
	}

	UAnimBlueprintFactory* Factory = NewObject<UAnimBlueprintFactory>();
	Factory->TargetSkeleton = Skeleton;
	//Factory->ParentClass = UMMDAnimInstance::StaticClass();
	Factory->PreviewSkeletalMesh = SkeletalMesh;

	UAnimBlueprint* NewAnimBP = Cast<UAnimBlueprint>(Factory->FactoryCreateNew(
		UAnimBlueprint::StaticClass(),
		Package,
		*UniqueAssetName,
		RF_Public | RF_Standalone,
		nullptr,
		GWarn
	));

	if (!NewAnimBP) {
		UE_LOG(LogTemp, Error, TEXT("Failed to create AnimBlueprint"));
		return nullptr;
	}
	//if (NewAnimBP->ParentClass != UMMDAnimInstance::StaticClass()) {
	//	NewAnimBP->ParentClass = UMMDAnimInstance::StaticClass();
	//}
	FKismetEditorUtilities::CompileBlueprint(NewAnimBP);

	// Set PMX source path on AnimInstance CDO for preview auto physics rebuild
    //if (NewAnimBP->GeneratedClass)
    //{
    //    //if (UMMDAnimInstance* AnimCDO = Cast<UMMDAnimInstance>(NewAnimBP->GeneratedClass->GetDefaultObject()))
    //    //{
    //    //    AnimCDO->SetSourcePMXFilePath(PMXFilePath);
    //    //    AnimCDO->Modify();
    //    //    UE_LOG(LogTemp, Verbose, TEXT("[TMMDMeshBuilder] Set SourcePMXFilePath on AnimInstance CDO: %s"), *PMXFilePath);
    //    //}
    //}

	Package->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(NewAnimBP);

	const FString FilePath = FPackageName::LongPackageNameToFilename(
		Package->GetName(),
		FPackageName::GetAssetPackageExtension()
	);
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_None;
	SaveArgs.Error = GError;
	SaveArgs.bWarnOfLongFilename = false;

	if (UPackage::SavePackage(Package, nullptr, *FilePath, SaveArgs)) {
		UE_LOG(LogTemp, Log, TEXT("Successfully created and saved AnimBlueprint: %s"), *FilePath);
	}
	else {
		UE_LOG(LogTemp, Warning, TEXT("AnimBlueprint created but failed to save: %s"), *FilePath);
	}

	return NewAnimBP;
}
#if WITH_EDITOR
UIKRetargeter* TMMDMeshBuilder::BuildIKRetargeterFromPMX(UIKRigDefinition* IKRigTarget, const FString& PMXFilePath)
{
	if (!IKRigTarget) {
		UE_LOG(LogTemp, Error, TEXT("IKRigTarget is null"));
		return nullptr;
	}

	FString MannequinIKRigPath = FString("/Engine/Characters/Mannequins/Rigs/IK_Mannequin.IK_Mannequin");

	UIKRigDefinition* IKRigSource = LoadObject<UIKRigDefinition>(nullptr, *MannequinIKRigPath);
	if (!IKRigSource)
	{
		UE_LOG(LogTemp, Warning, TEXT("Failed to load Mannequin IKRig from: %s"), *MannequinIKRigPath);
		UE_LOG(LogTemp, Warning, TEXT("Trying alternative paths..."));

		TArray<FString> AlternativePaths = {
			TEXT("/Game/Characters/Mannequins/Rigs/IK_Mannequin"),
			TEXT("/Engine/Characters/Mannequin/Rigs/IK_Mannequin"),
			TEXT("/Script/Engine.IKRigDefinition'/Engine/Characters/Mannequins/Rigs/IK_Mannequin.IK_Mannequin'")
		};

		for (const FString& AltPath : AlternativePaths)
		{
			IKRigSource = LoadObject<UIKRigDefinition>(nullptr, *AltPath);
			if (IKRigSource)
			{
				UE_LOG(LogTemp, Log, TEXT("Loaded Mannequin IKRig from: %s"), *AltPath);
				break;
			}
		}

		if (!IKRigSource)
		{
			UE_LOG(LogTemp, Error, TEXT("Failed to load Mannequin IKRig. Please check the path."));
			return nullptr;
		}
	}

	FString PMXModelName = FixMMDName(FPaths::GetBaseFilename(PMXFilePath));
	FString RetargeterPath = FString("/Game/MMDModels/") + PMXModelName + TEXT("/Animation");
	FString RetargeterName = PMXModelName + TEXT("_RTG_FromMannequin");

	FString UniquePackageName, UniqueAssetName;
	{
		FAssetToolsModule& AssetToolsModule = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools");
		AssetToolsModule.Get().CreateUniqueAssetName(RetargeterPath + TEXT("/") + RetargeterName, TEXT(""), UniquePackageName, UniqueAssetName);
	}

	UPackage* Package = CreatePackage(*UniquePackageName);
	if(!Package)
	{
		UE_LOG(LogTemp, Error, TEXT("Failed to create package: %s"), *UniquePackageName);
		return nullptr;
	}

	UIKRetargeter* Retargeter = NewObject<UIKRetargeter>(
		Package,
		UIKRetargeter::StaticClass(),
		FName(*UniqueAssetName),
		RF_Public | RF_Standalone
	);

	if(!Retargeter)
	{
		UE_LOG(LogTemp, Error, TEXT("Failed to create IKRetargeter"));
		return nullptr;
	}

	UIKRetargeterController* Controller = UIKRetargeterController::GetController(Retargeter);
	if (!Controller)
	{
		UE_LOG(LogTemp, Error, TEXT("Failed to get IKRetargeterController"));
		return nullptr;
	}

	Controller->SetIKRig(ERetargetSourceOrTarget::Source, IKRigSource);
	Controller->SetIKRig(ERetargetSourceOrTarget::Target, IKRigTarget);
	UE_LOG(LogTemp, Log, TEXT("✅ Set Source IKRig: %s"), *IKRigSource->GetName());
	UE_LOG(LogTemp, Log, TEXT("✅ Set Target IKRig: %s"), *IKRigTarget->GetName());

	// UE 5.6+ 重定向器改为 Op 栈架构：程序化 NewObject 出来的资产 Op 栈为空，
	// 链映射无处写入，需先补默认栈（Pelvis / FK Chains / Run IKRig / RootMotion / CurveRemap）。
	if (Retargeter->GetRetargetOps().Num() == 0)
	{
		Controller->AddDefaultOps();
	}

	Retargeter->PostEditChange();

	// 自动映射骨骼链
	Controller->AutoMapChains(EAutoMapChainType::Fuzzy,true);
	UE_LOG(LogTemp, Log, TEXT("✅ Auto-mapped chains"));

	// 旧 Get/SetRetargetChainSettings 已在 5.6 弃用：链设置改经 FK Chains Op 控制器读写
	{
		int32 FKOpIndex = INDEX_NONE;
		const TArray<FInstancedStruct>& Ops = Retargeter->GetRetargetOps();
		for (int32 OpIndex = 0; OpIndex < Ops.Num(); ++OpIndex)
		{
			if (Ops[OpIndex].GetPtr<FIKRetargetFKChainsOp>())
			{
				FKOpIndex = OpIndex;
				break;
			}
		}

		if (FKOpIndex != INDEX_NONE)
		{
			if (UIKRetargetOpControllerBase* OpController = Controller->GetOpController(FKOpIndex))
			{
				if (UIKRetargetFKChainsController* FKController = Cast<UIKRetargetFKChainsController>(OpController))
				{
					FIKRetargetFKChainsOpSettings FKSettings = FKController->GetSettings();
					for (FRetargetFKChainSettings& Chain : FKSettings.ChainsToRetarget)
					{
						if (Chain.TargetChainName == TEXT("Root"))
						{
							Chain.TranslationMode = EFKChainTranslationMode::GloballyScaled;
							Chain.RotationMode = EFKChainRotationMode::Interpolated;
							FKController->SetSettings(FKSettings);
							UE_LOG(LogTemp, Log, TEXT("✅ Root chain: TranslationMode=GloballyScaled"));
							break;
						}
					}
				}
			}
		}
	}
	Controller->AutoAlignAllBones(ERetargetSourceOrTarget::Target);

	Package->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Retargeter);

	const FString FilePath = FPackageName::LongPackageNameToFilename(
		Package->GetName(),
		FPackageName::GetAssetPackageExtension()
	);

	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GError;
	SaveArgs.SaveFlags = SAVE_None;
	SaveArgs.bWarnOfLongFilename = false;

	if (UPackage::SavePackage(Package, Retargeter, *FilePath, SaveArgs))
	{
		UE_LOG(LogTemp, Log, TEXT("========================================"));
		UE_LOG(LogTemp, Log, TEXT("✅ Successfully saved IKRetargeter!"));
		UE_LOG(LogTemp, Log, TEXT("========================================"));
		UE_LOG(LogTemp, Log, TEXT("📁 Path: %s"), *UniquePackageName);
		UE_LOG(LogTemp, Log, TEXT("📥 Source: UE5 Mannequin (IK_Mannequin)"));
		UE_LOG(LogTemp, Log, TEXT("📤 Target: %s"), *IKRigTarget->GetName());
		UE_LOG(LogTemp, Log, TEXT(""));
		UE_LOG(LogTemp, Log, TEXT("🎉 You can now retarget Mannequin animations to your MMD model!"));
		UE_LOG(LogTemp, Log, TEXT("========================================"));
	}
	else
	{
		UE_LOG(LogTemp, Error, TEXT("❌ Failed to save IKRetargeter: %s"), *FilePath);
	}

	return Retargeter;
}

bool TMMDMeshBuilder::BuildAnimationImportContext(USkeletalMesh* SkeletalMesh, const PMXDatas* PMXData, const FString& PMXFilePath, const FString& VMDFilePath, FMMDAnimationImportContext& OutContext, FMMDAnimationImportReport* OutReport)
{
	OutContext = FMMDAnimationImportContext{};
	OutContext.SkeletalMesh = SkeletalMesh;
	OutContext.PMXData = PMXData;
	OutContext.ModelDataAsset = FindMMDModelDataAsset(SkeletalMesh);
	OutContext.SourcePMXFilePath = PMXFilePath;
	OutContext.SourceVMDFilePath = VMDFilePath;
	OutContext.Skeleton = SkeletalMesh ? SkeletalMesh->GetSkeleton() : nullptr;

	if (SkeletalMesh == nullptr)
	{
		if (OutReport)
		{
			AppendUniqueMessage(OutReport->Errors, TEXT("Animation import requires a valid SkeletalMesh."));
		}
		return false;
	}

	if (OutContext.Skeleton == nullptr)
	{
		if (OutReport)
		{
			AppendUniqueMessage(OutReport->Errors, TEXT("Target SkeletalMesh does not have a USkeleton."));
		}
		return false;
	}
	OutContext.PMXBoneToSkeleton = BuildPMXToSkeletonBoneMap(PMXData, OutContext.Skeleton->GetReferenceSkeleton());

	return true;
}

bool TMMDMeshBuilder::AnalyzeVMDAnimationImport(const VMDData& VmdData, const FMMDAnimationImportContext& Context, const FMMDAnimationImportSettings& Settings, FMMDAnimationImportReport& OutReport)
{
	OutReport = FMMDAnimationImportReport{};
	OutReport.PackagePath = BuildMMDAnimationFolderPath(Context);
	OutReport.AssetName = FixAnimAssetName(FPaths::GetBaseFilename(Context.SourceVMDFilePath));

	if (Context.SkeletalMesh == nullptr || Context.Skeleton == nullptr)
	{
		AppendUniqueMessage(OutReport.Errors, TEXT("AnalyzeVMDAnimationImport requires a valid SkeletalMesh and USkeleton."));
		return false;
	}

	const FReferenceSkeleton& RefSkeleton = Context.Skeleton->GetReferenceSkeleton();
	if (RefSkeleton.GetNum() <= 0)
	{
		AppendUniqueMessage(OutReport.Errors, TEXT("Target skeleton has no bones."));
		return false;
	}

	for (const VMDBoneKeyframe& Keyframe : VmdData.BoneKeyframes)
	{
		OutReport.MaxFrame = FMath::Max(OutReport.MaxFrame, static_cast<int32>(Keyframe.FrameNumber));
	}
	for (const VMDMorphKeyframe& Keyframe : VmdData.MorphKeyframes)
	{
		OutReport.MaxFrame = FMath::Max(OutReport.MaxFrame, static_cast<int32>(Keyframe.FrameNumber));
	}

	if (Settings.bImportBoneTracks)
	{
		const TArray<TPair<FString, int32>> BoneCounts = BuildTrackCounts(VmdData.BoneKeyframes, [](const VMDBoneKeyframe& Keyframe)
		{
			return Keyframe.BoneName;
		});

		OutReport.SourceBoneTrackCount = BoneCounts.Num();
		for (const TPair<FString, int32>& Pair : BoneCounts)
		{
			FMMDResolvedBoneTrack Track;
			Track.SourceBoneName = Pair.Key;
			Track.KeyCount = Pair.Value;

			const FString NormalizedSourceBone = NormalizeMMDName(Pair.Key);
			if (Context.ModelDataAsset != nullptr)
			{
				for (const FMMDModelBoneData& BoneData : Context.ModelDataAsset->Bones)
				{
					if (BoneData.NameJP == Pair.Key || (!BoneData.NameEN.IsEmpty() && BoneData.NameEN == Pair.Key))
					{
						Track.TargetBoneIndex = ResolveModelDataBoneToSkeletonIndex(BoneData, RefSkeleton);
						if (Track.TargetBoneIndex != INDEX_NONE) break;
					}
				}
				if (Track.TargetBoneIndex == INDEX_NONE && !NormalizedSourceBone.IsEmpty())
				{
					for (const FMMDModelBoneData& BoneData : Context.ModelDataAsset->Bones)
					{
						if (NormalizeMMDName(BoneData.NameJP) == NormalizedSourceBone
							|| (!BoneData.NameEN.IsEmpty() && NormalizeMMDName(BoneData.NameEN) == NormalizedSourceBone))
						{
							Track.TargetBoneIndex = ResolveModelDataBoneToSkeletonIndex(BoneData, RefSkeleton);
							if (Track.TargetBoneIndex != INDEX_NONE) break;
						}
					}
				}
			}
			if (Track.TargetBoneIndex == INDEX_NONE)
			{
				if (Context.PMXData != nullptr && Context.PMXBoneToSkeleton.Num() == Context.PMXData->ModelBones.Num())
				{
					for (int32 PMXBoneIndex = 0; PMXBoneIndex < Context.PMXData->ModelBones.Num(); ++PMXBoneIndex)
					{
						const FPMXBone& Bone = Context.PMXData->ModelBones[PMXBoneIndex];
						if (Bone.NameJP == Pair.Key || (!Bone.NameEN.IsEmpty() && Bone.NameEN == Pair.Key))
						{
							const int32 BoneIndex = Context.PMXBoneToSkeleton[PMXBoneIndex];
							if (RefSkeleton.GetRefBoneInfo().IsValidIndex(BoneIndex))
							{
								Track.TargetBoneIndex = BoneIndex;
								break;
							}
						}
					}
					if (Track.TargetBoneIndex == INDEX_NONE && !NormalizedSourceBone.IsEmpty())
					{
						for (int32 PMXBoneIndex = 0; PMXBoneIndex < Context.PMXData->ModelBones.Num(); ++PMXBoneIndex)
						{
							const FPMXBone& Bone = Context.PMXData->ModelBones[PMXBoneIndex];
							if (NormalizeMMDName(Bone.NameJP) == NormalizedSourceBone
								|| (!Bone.NameEN.IsEmpty() && NormalizeMMDName(Bone.NameEN) == NormalizedSourceBone))
							{
								const int32 BoneIndex = Context.PMXBoneToSkeleton[PMXBoneIndex];
								if (RefSkeleton.GetRefBoneInfo().IsValidIndex(BoneIndex))
								{
									Track.TargetBoneIndex = BoneIndex;
									break;
								}
							}
						}
					}
				}
			}
			if (Track.TargetBoneIndex == INDEX_NONE)
			{
				Track.TargetBoneIndex = FindBoneInRefSkeletonSkippingImportRoot(RefSkeleton, Pair.Key);
			}
			if (Track.TargetBoneIndex != INDEX_NONE)
			{
				Track.TargetBoneName = RefSkeleton.GetBoneName(Track.TargetBoneIndex);
				Track.bMatched = true;
				++OutReport.MatchedBoneTrackCount;
			}

			if (!Track.bMatched)
			{
				AppendUniqueMessage(OutReport.Warnings, FString::Printf(TEXT("Unmatched VMD bone track: %s"), *Track.SourceBoneName));
			}
			else if (Track.SourceBoneName == TEXT("Root")
				|| Track.SourceBoneName == TEXT("root")
				|| Track.SourceBoneName == TEXT("\u30bb\u30f3\u30bf\u30fc")
				|| Track.SourceBoneName == TEXT("Center")
				|| Track.SourceBoneName == TEXT("\u4e0a\u534a\u8eab")
				|| Track.SourceBoneName == TEXT("Spine"))
			{
				UE_LOG(LogTemp, Verbose, TEXT("[VMD Import] Control bone map: %s -> %s (index %d)"),
					*Track.SourceBoneName,
					*Track.TargetBoneName.ToString(),
					Track.TargetBoneIndex);
			}

			OutReport.BoneTracks.Add(MoveTemp(Track));
		}
	}

	if (Settings.bImportMorphCurves)
	{
		const TArray<TPair<FString, int32>> MorphCounts = BuildTrackCounts(VmdData.MorphKeyframes, [](const VMDMorphKeyframe& Keyframe)
		{
			return Keyframe.MorphName;
		});

		OutReport.SourceMorphTrackCount = MorphCounts.Num();
		for (const TPair<FString, int32>& Pair : MorphCounts)
		{
			FMMDResolvedMorphTrack Track;
			Track.SourceMorphName = Pair.Key;
			Track.KeyCount = Pair.Value;
			const TArray<FMMDMorphTargetContribution> Contributions = ResolveMorphTargetContributions(Context.SkeletalMesh, Context.PMXData, Pair.Key, Context.ModelDataAsset);
			Track.bMatched = Contributions.Num() > 0;
			if (Contributions.Num() == 1)
			{
				Track.TargetMorphName = Contributions[0].TargetMorphName;
			}
			if (Track.bMatched)
			{
				++OutReport.MatchedMorphTrackCount;
			}
			else
			{
				AppendUniqueMessage(OutReport.Warnings, FString::Printf(TEXT("Unmatched VMD morph track: %s"), *Track.SourceMorphName));
			}
			OutReport.MorphTracks.Add(MoveTemp(Track));
		}
	}

	if (Settings.bImportMorphCurves && Context.SkeletalMesh->GetMorphTargets().Num() == 0)
	{
		AppendUniqueMessage(OutReport.Warnings, TEXT("Target SkeletalMesh has no MorphTargets. Facial VMD curves cannot be played until PMX morph import is implemented."));
	}

	return !OutReport.HasErrors();
}

UAnimSequence* TMMDMeshBuilder::BuildVMDAnimation(const VMDData& VmdData, const FMMDAnimationImportContext& Context, const FMMDAnimationImportSettings& Settings, FMMDAnimationImportReport* OutReport)
{
	FMMDAnimationImportReport LocalReport;
	if (!AnalyzeVMDAnimationImport(VmdData, Context, Settings, LocalReport))
	{
		if (OutReport != nullptr)
		{
			*OutReport = LocalReport;
		}
		return nullptr;
	}

#if WITH_EDITOR
	if (!Settings.bImportBoneTracks)
	{
		AppendUniqueMessage(LocalReport.Errors, TEXT("Current BuildVMDAnimation implementation requires bone track import to be enabled."));
		if (OutReport != nullptr)
		{
			*OutReport = LocalReport;
		}
		return nullptr;
	}

	if (LocalReport.MatchedBoneTrackCount <= 0)
	{
		AppendUniqueMessage(LocalReport.Errors, TEXT("No VMD bone tracks matched the target skeleton."));
		if (OutReport != nullptr)
		{
			*OutReport = LocalReport;
		}
		return nullptr;
	}

	FString UniquePackageName;
	FString UniqueAssetName;
	if (!Settings.bTransientPreview)
	{
		FAssetToolsModule& AssetToolsModule = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools");
		AssetToolsModule.Get().CreateUniqueAssetName(LocalReport.PackagePath / LocalReport.AssetName, TEXT(""), UniquePackageName, UniqueAssetName);
	}
	else
	{
		UniqueAssetName = MakeUniqueObjectName(GetTransientPackage(), UAnimSequence::StaticClass(), *LocalReport.AssetName).ToString();
	}

	UPackage* Package = Settings.bTransientPreview ? GetTransientPackage() : CreatePackage(*UniquePackageName);
	if (Package == nullptr)
	{
		AppendUniqueMessage(LocalReport.Errors, FString::Printf(TEXT("Failed to create animation package: %s"), *UniquePackageName));
		if (OutReport != nullptr)
		{
			*OutReport = LocalReport;
		}
		return nullptr;
	}

	TMap<FName, TArray<FResolvedVMDBoneKey>> BoneTrackMap;
	if (!BuildResolvedBoneKeyMap(VmdData, LocalReport, Settings, BoneTrackMap))
	{
		AppendUniqueMessage(LocalReport.Errors, TEXT("Failed to build resolved VMD bone key map."));
		if (OutReport != nullptr)
		{
			*OutReport = LocalReport;
		}
		return nullptr;
	}

	UAnimSequence* AnimSequence = NewObject<UAnimSequence>(Package, *UniqueAssetName,
		Settings.bTransientPreview ? RF_Transient : RF_Public | RF_Standalone);
	if (AnimSequence == nullptr)
	{
		AppendUniqueMessage(LocalReport.Errors, FString::Printf(TEXT("Failed to create UAnimSequence: %s"), *UniqueAssetName));
		if (OutReport != nullptr)
		{
			*OutReport = LocalReport;
		}
		return nullptr;
	}

	AnimSequence->SetSkeleton(Context.Skeleton);
	AnimSequence->SetPreviewMesh(Context.SkeletalMesh);

	const FReferenceSkeleton& RefSkeleton = Context.Skeleton->GetReferenceSkeleton();
	const TArray<FTransform>& RefPose = RefSkeleton.GetRefBonePose();
	const int32 NumFrames = FMath::Max(LocalReport.MaxFrame, 1);
	const int32 NumKeys = NumFrames + 1;
	const int32 NumBones = RefSkeleton.GetNum();

	FMMDIKDebugLog IKDebugLog;
	const TArray<int32> PMXToSkeleton = Context.PMXData != nullptr && Context.PMXBoneToSkeleton.Num() == Context.PMXData->ModelBones.Num()
		? Context.PMXBoneToSkeleton
		: (Settings.bBakeMMDIKToFK || Context.PMXData != nullptr ? BuildPMXToSkeletonBoneMap(Context.PMXData, RefSkeleton) : TArray<int32>());
	const TArray<int32> ModelDataToSkeleton = Settings.bBakeMMDIKToFK || Context.ModelDataAsset != nullptr
		? BuildModelDataToSkeletonBoneMap(Context.ModelDataAsset, RefSkeleton)
		: TArray<int32>();
	const TMap<FName, FMMDBoneSpaceConverter> BoneConverters = BuildVMDToUEBoneConverters(Context.PMXData, RefSkeleton, PMXToSkeleton, Settings.bBakeMMDIKToFK ? &IKDebugLog : nullptr);
	if (Settings.bBakeMMDIKToFK)
	{
		IKDebugLog.LogAlways(FString::Printf(TEXT("Begin | PMXData=%s | ModelData=%s | SourceVMD=%s | MaxFrame=%d | SkeletonBones=%d"),
			Context.PMXData ? TEXT("true") : TEXT("false"),
			Context.ModelDataAsset ? TEXT("true") : TEXT("false"),
			*Context.SourceVMDFilePath,
			LocalReport.MaxFrame,
			NumBones));
		LogVMDControlTrackStats(BoneTrackMap, IKDebugLog);
	}

	TArray<TArray<FTransform>> LocalTransforms;
	TSet<FName> TracksToWrite;
	int32 ConverterFallbackTrackCount = 0;
	const bool bUsedModelDataEvaluator = EvaluateMMDModelDataPoseToLocalTransforms(
		VmdData,
		Context.ModelDataAsset,
		RefSkeleton,
		RefPose,
		Settings,
		NumKeys,
		LocalTransforms,
		TracksToWrite,
		Settings.bBakeMMDIKToFK ? &IKDebugLog : nullptr);
	if (!bUsedModelDataEvaluator)
	{
		LocalTransforms.SetNum(NumBones);
		for (int32 BoneIndex = 0; BoneIndex < NumBones; ++BoneIndex)
		{
			const FTransform DefaultTransform = RefPose.IsValidIndex(BoneIndex) ? RefPose[BoneIndex] : FTransform::Identity;
			LocalTransforms[BoneIndex].SetNum(NumKeys);
			for (int32 FrameIndex = 0; FrameIndex < NumKeys; ++FrameIndex)
			{
				LocalTransforms[BoneIndex][FrameIndex] = DefaultTransform;
			}
		}

		for (const TPair<FName, TArray<FResolvedVMDBoneKey>>& Pair : BoneTrackMap)
		{
			const FName BoneName = Pair.Key;
			const int32 BoneIndex = RefSkeleton.FindBoneIndex(BoneName);
			if (BoneIndex == INDEX_NONE)
			{
				continue;
			}

			TracksToWrite.Add(BoneName);
			const FTransform DefaultTransform = RefPose.IsValidIndex(BoneIndex) ? RefPose[BoneIndex] : FTransform::Identity;
			const TArray<FResolvedVMDBoneKey>& Keys = Pair.Value;
			const FMMDBoneSpaceConverter* Converter = BoneConverters.Find(BoneName);
			if (Converter == nullptr)
			{
				++ConverterFallbackTrackCount;
			}
			for (int32 FrameIndex = 0; FrameIndex < NumKeys; ++FrameIndex)
			{
				FVector RawMMDPosition = FVector::ZeroVector;
				FQuat RawMMDRotation = FQuat::Identity;
				SampleResolvedVMDTrackAtFrame(Keys, FrameIndex, RawMMDPosition, RawMMDRotation);
				const FVector ConvertedPosition = Converter != nullptr
					? Converter->ConvertPosition(RawMMDPosition, Settings.PositionScale)
					: ConvertMMDPositionToUnreal(RawMMDPosition, Settings.PositionScale);
				const FQuat ConvertedRotation = Converter != nullptr
					? Converter->ConvertRotation(RawMMDRotation)
					: ConvertMMDQuatToUnreal(RawMMDRotation).GetNormalized();
				const FVector CurrentPos = DefaultTransform.GetTranslation() + ConvertedPosition;
				const FQuat CurrentRot = (DefaultTransform.GetRotation() * ConvertedRotation).GetNormalized();
				LocalTransforms[BoneIndex][FrameIndex].SetTranslation(CurrentPos);
				LocalTransforms[BoneIndex][FrameIndex].SetRotation(CurrentRot);
			}
		}
	}
	const bool bUseModelDataRuntime = Settings.bBakeMMDIKToFK && !bUsedModelDataEvaluator && Context.ModelDataAsset != nullptr && ModelDataToSkeleton.Num() > 0;
	const TArray<FMMDPMXRuntimeBone> RuntimeBones = Settings.bBakeMMDIKToFK && !bUsedModelDataEvaluator
		? (bUseModelDataRuntime
			? BuildMMDModelDataRuntimeBones(Context.ModelDataAsset, RefSkeleton, ModelDataToSkeleton)
			: BuildMMDPMXRuntimeBones(Context.PMXData, RefSkeleton, PMXToSkeleton, &IKDebugLog))
		: TArray<FMMDPMXRuntimeBone>();
	const TArray<FMMDIKBakeChain> IKChains = Settings.bBakeMMDIKToFK && !bUsedModelDataEvaluator
		? (bUseModelDataRuntime
			? BuildMMDModelDataIKBakeChains(Context.ModelDataAsset, RefSkeleton, ModelDataToSkeleton, TracksToWrite, &IKDebugLog)
			: BuildMMDIKBakeChains(Context.PMXData, RefSkeleton, PMXToSkeleton, TracksToWrite, &IKDebugLog))
		: TArray<FMMDIKBakeChain>();
	if (Settings.bBakeMMDIKToFK)
	{
		LogMMDIKSeparationProbe(RefSkeleton, RefPose, LocalTransforms, BoneTrackMap, NumKeys, TEXT("BeforeBake"), IKDebugLog);
		if (!bUsedModelDataEvaluator)
		{
			ApplyMMDAppendAndIKByTransformOrder(RefSkeleton, RefPose, RuntimeBones, IKChains, LocalTransforms, NumKeys);
		}
		LogMMDIKSeparationProbe(RefSkeleton, RefPose, LocalTransforms, BoneTrackMap, NumKeys, TEXT("AfterBake"), IKDebugLog);
		const TCHAR* BakeRuntimeSource = bUsedModelDataEvaluator ? TEXT("ModelDataPMXSpace") : (bUseModelDataRuntime ? TEXT("ModelData") : (Context.PMXData ? TEXT("PMXData") : TEXT("None")));
		IKDebugLog.LogAlways(FString::Printf(TEXT("Bake summary | BakeRuntime=%s | PMXData=%s | ModelData=%s | RuntimeBones=%d | Chains=%d | TracksToWrite=%d"),
			BakeRuntimeSource,
			Context.PMXData ? TEXT("true") : TEXT("false"),
			Context.ModelDataAsset ? TEXT("true") : TEXT("false"),
			RuntimeBones.Num(),
			IKChains.Num(),
			TracksToWrite.Num()));
		IKDebugLog.LogAlways(FString::Printf(TEXT("VMD converter summary | ModelDataEvaluator=%s | Converters=%d | FallbackTracks=%d"),
			bUsedModelDataEvaluator ? TEXT("true") : TEXT("false"),
			BoneConverters.Num(),
			ConverterFallbackTrackCount));
		IKDebugLog.FlushSuppressed();
	}

	IAnimationDataController& Controller = AnimSequence->GetController();
	Controller.OpenBracket(FText::FromString(TEXT("Import VMD Animation")));
	Controller.InitializeModel();
	Controller.SetFrameRate(FFrameRate(FMath::RoundToInt32(Settings.FrameRate), 1), true);
	Controller.SetNumberOfFrames(FFrameNumber(NumFrames), true);

	TArray<FVMDWrittenTrackDiagnostic> TrackDiagnostics;
	TrackDiagnostics.Reserve(TracksToWrite.Num());
	int32 WrittenTrackCount = 0;
	int32 StaticTrackCount = 0;
	int32 FailedTrackCount = 0;

	for (const FName BoneName : TracksToWrite)
	{
		const int32 BoneIndex = RefSkeleton.FindBoneIndex(BoneName);
		if (BoneIndex == INDEX_NONE)
		{
			continue;
		}

		const FTransform DefaultTransform = RefPose.IsValidIndex(BoneIndex) ? RefPose[BoneIndex] : FTransform::Identity;
		TArray<FVector3f> PosKeys;
		TArray<FQuat4f> RotKeys;
		TArray<FVector3f> ScaleKeys;
		PosKeys.SetNum(NumKeys);
		RotKeys.SetNum(NumKeys);
		ScaleKeys.SetNum(NumKeys);

		const TArray<FResolvedVMDBoneKey>* SourceKeys = BoneTrackMap.Find(BoneName);
		FVMDWrittenTrackDiagnostic Diagnostic;
		Diagnostic.BoneName = BoneName;
		Diagnostic.SourceKeyCount = SourceKeys ? SourceKeys->Num() : 0;

		for (int32 FrameIndex = 0; FrameIndex < NumKeys; ++FrameIndex)
		{
			const FTransform& LocalTransform = LocalTransforms[BoneIndex][FrameIndex];
			PosKeys[FrameIndex] = FVector3f(LocalTransform.GetTranslation());
			RotKeys[FrameIndex] = FQuat4f(LocalTransform.GetRotation());
			ScaleKeys[FrameIndex] = FVector3f(LocalTransform.GetScale3D());
			Diagnostic.MaxTranslationDelta = FMath::Max(
				Diagnostic.MaxTranslationDelta,
				static_cast<float>(FVector::Dist(LocalTransform.GetTranslation(), DefaultTransform.GetTranslation())));
			Diagnostic.MaxRotationDeltaDegrees = FMath::Max(
				Diagnostic.MaxRotationDeltaDegrees,
				GetQuatDeltaDegrees(LocalTransform.GetRotation(), DefaultTransform.GetRotation()));
		}

		if (!Controller.AddBoneCurve(BoneName, false))
		{
			AppendUniqueMessage(LocalReport.Warnings, FString::Printf(TEXT("Failed to add VMD bone curve: %s"), *BoneName.ToString()));
			++FailedTrackCount;
			TrackDiagnostics.Add(MoveTemp(Diagnostic));
			continue;
		}

		Diagnostic.bSetKeysSucceeded = Controller.SetBoneTrackKeys(BoneName, PosKeys, RotKeys, ScaleKeys, false);
		if (!Diagnostic.bSetKeysSucceeded)
		{
			AppendUniqueMessage(LocalReport.Warnings, FString::Printf(TEXT("Failed to write VMD bone track keys: %s"), *BoneName.ToString()));
			++FailedTrackCount;
		}
		else
		{
			++WrittenTrackCount;
			if (Diagnostic.MaxTranslationDelta <= KINDA_SMALL_NUMBER && Diagnostic.MaxRotationDeltaDegrees <= KINDA_SMALL_NUMBER)
			{
				++StaticTrackCount;
			}
		}
		TrackDiagnostics.Add(MoveTemp(Diagnostic));
	}

	TMap<FString, TArray<FMMDMorphTargetContribution>> ResolvedMorphContributions;
	ResolvedMorphContributions.Reserve(LocalReport.MorphTracks.Num());
	for (const FMMDResolvedMorphTrack& Track : LocalReport.MorphTracks)
	{
		TArray<FMMDMorphTargetContribution> Contributions = ResolveMorphTargetContributions(Context.SkeletalMesh, Context.PMXData, Track.SourceMorphName, Context.ModelDataAsset);
		if (Contributions.Num() > 0)
		{
			ResolvedMorphContributions.Add(Track.SourceMorphName, MoveTemp(Contributions));
		}
	}

	TMap<FName, TArray<FRichCurveKey>> MorphCurveKeys;
	TMap<FName, int32> MorphSourceKeyCounts;
	int32 ExpandedMorphTrackCount = 0;
	if (Settings.bImportMorphCurves && ResolvedMorphContributions.Num() > 0)
	{
		for (const VMDMorphKeyframe& Keyframe : VmdData.MorphKeyframes)
		{
			const TArray<FMMDMorphTargetContribution>* Contributions = ResolvedMorphContributions.Find(Keyframe.MorphName);
			if (Contributions == nullptr || Contributions->Num() == 0)
			{
				continue;
			}

			const float Time = static_cast<float>(Keyframe.FrameNumber) / FMath::Max(Settings.FrameRate, KINDA_SMALL_NUMBER);
			for (const FMMDMorphTargetContribution& Contribution : *Contributions)
			{
				if (Contribution.TargetMorphName == NAME_None)
				{
					continue;
				}

				FRichCurveKey CurveKey(Time, Keyframe.Weight * Contribution.WeightScale);
				CurveKey.InterpMode = RCIM_Linear;
				MorphCurveKeys.FindOrAdd(Contribution.TargetMorphName).Add(CurveKey);
				++MorphSourceKeyCounts.FindOrAdd(Contribution.TargetMorphName);
			}
		}

		for (const TPair<FString, TArray<FMMDMorphTargetContribution>>& Pair : ResolvedMorphContributions)
		{
			if (Pair.Value.Num() > 1 || (Pair.Value.Num() == 1 && Pair.Value[0].TargetMorphName.ToString() != Pair.Key))
			{
				++ExpandedMorphTrackCount;
			}
		}
	}

	TArray<FVMDMorphCurveDiagnostic> MorphCurveDiagnostics;
	MorphCurveDiagnostics.Reserve(MorphCurveKeys.Num());
	int32 WrittenMorphCurveCount = 0;
	int32 FailedMorphCurveCount = 0;
	for (TPair<FName, TArray<FRichCurveKey>>& Pair : MorphCurveKeys)
	{
		const FName MorphName = Pair.Key;
		TArray<FRichCurveKey>& CurveKeys = Pair.Value;
		CurveKeys.Sort([](const FRichCurveKey& A, const FRichCurveKey& B)
		{
			return A.Time < B.Time;
		});

		TArray<FRichCurveKey> UniqueCurveKeys;
		UniqueCurveKeys.Reserve(CurveKeys.Num());
		for (const FRichCurveKey& CurveKey : CurveKeys)
		{
			if (UniqueCurveKeys.Num() > 0 && FMath::IsNearlyEqual(UniqueCurveKeys.Last().Time, CurveKey.Time))
			{
				UniqueCurveKeys.Last() = CurveKey;
			}
			else
			{
				UniqueCurveKeys.Add(CurveKey);
			}
		}

		FVMDMorphCurveDiagnostic Diagnostic;
		Diagnostic.MorphName = MorphName;
		Diagnostic.SourceKeyCount = MorphSourceKeyCounts.FindRef(MorphName);

		const FAnimationCurveIdentifier CurveId(MorphName, ERawCurveTrackTypes::RCT_Float);
		if (AnimSequence->GetDataModel()->FindCurve(CurveId) == nullptr)
		{
			Controller.AddCurve(CurveId, AACF_DefaultCurve | AACF_DriveMorphTarget_DEPRECATED, false);
		}
		if (!Settings.bTransientPreview) Context.Skeleton->AccumulateCurveMetaData(MorphName, false, true);

		Diagnostic.bSetKeysSucceeded = Controller.SetCurveKeys(CurveId, UniqueCurveKeys, false);
		if (Diagnostic.bSetKeysSucceeded)
		{
			++WrittenMorphCurveCount;
		}
		else
		{
			AppendUniqueMessage(LocalReport.Warnings, FString::Printf(TEXT("Failed to write VMD morph curve keys: %s"), *MorphName.ToString()));
			++FailedMorphCurveCount;
		}
		MorphCurveDiagnostics.Add(MoveTemp(Diagnostic));
	}

	Controller.NotifyPopulated();
	Controller.CloseBracket();
	const IAnimationDataModel* DataModel = AnimSequence->GetDataModel();
	UE_LOG(LogTemp, Log, TEXT("VMD AnimSequence data model: Tracks=%d/%d Keys=%d/%d Frames=%d Length=%.3f Written=%d Static=%d Failed=%d MorphCurves=%d/%d MorphExpanded=%d MorphFailed=%d"),
		DataModel ? DataModel->GetNumBoneTracks() : 0,
		TracksToWrite.Num(),
		DataModel ? DataModel->GetNumberOfKeys() : 0,
		NumKeys,
		NumFrames,
		DataModel ? DataModel->GetPlayLength() : 0.0f,
		WrittenTrackCount,
		StaticTrackCount,
		FailedTrackCount,
		WrittenMorphCurveCount,
		LocalReport.MatchedMorphTrackCount,
		ExpandedMorphTrackCount,
		FailedMorphCurveCount);

	AnimSequence->PostEditChange();
	if (Settings.bTransientPreview)
	{
		LocalReport.PackagePath = GetTransientPackage()->GetName();
		LocalReport.AssetName = UniqueAssetName;
		if (OutReport) *OutReport = LocalReport;
		return AnimSequence;
	}
	AnimSequence->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(AnimSequence);

	const FString FilePath = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GError;
	SaveArgs.SaveFlags = SAVE_None;
	SaveArgs.bWarnOfLongFilename = false;
	if (!UPackage::SavePackage(Package, AnimSequence, *FilePath, SaveArgs))
	{
		AppendUniqueMessage(LocalReport.Warnings, FString::Printf(TEXT("Failed to save generated animation package: %s"), *FilePath));
	}

	LocalReport.PackagePath = UniquePackageName;
	LocalReport.AssetName = UniqueAssetName;

	if (OutReport != nullptr)
	{
		*OutReport = LocalReport;
	}
	return AnimSequence;
#else
	AppendUniqueMessage(LocalReport.Errors, TEXT("BuildVMDAnimation is editor-only."));
	if (OutReport != nullptr)
	{
		*OutReport = LocalReport;
	}
	return nullptr;
#endif
}

bool TMMDMeshBuilder::AppendVMDMorphCurvesToAnimSequence(UAnimSequence* AnimSequence, const VMDData& VmdData, const FMMDAnimationImportContext& Context, const FMMDAnimationImportSettings& Settings, FMMDAnimationImportReport* OutReport)
{
#if WITH_EDITOR
	FMMDAnimationImportSettings MorphSettings = Settings;
	MorphSettings.bImportBoneTracks = false;
	MorphSettings.bImportMorphCurves = true;
	MorphSettings.bBakeMMDIKToFK = false;

	FMMDAnimationImportReport LocalReport;
	if (!AnimSequence)
	{
		AppendUniqueMessage(LocalReport.Errors, TEXT("Append facial VMD requires a target AnimSequence."));
		if (OutReport)
		{
			*OutReport = LocalReport;
		}
		return false;
	}

	if (!AnalyzeVMDAnimationImport(VmdData, Context, MorphSettings, LocalReport))
	{
		if (OutReport)
		{
			*OutReport = LocalReport;
		}
		return false;
	}

	if (LocalReport.MatchedMorphTrackCount <= 0)
	{
		AppendUniqueMessage(LocalReport.Errors, TEXT("No VMD morph tracks matched the target SkeletalMesh."));
		if (OutReport)
		{
			*OutReport = LocalReport;
		}
		return false;
	}

	TMap<FString, TArray<FMMDMorphTargetContribution>> ResolvedMorphContributions;
	ResolvedMorphContributions.Reserve(LocalReport.MorphTracks.Num());
	for (const FMMDResolvedMorphTrack& Track : LocalReport.MorphTracks)
	{
		TArray<FMMDMorphTargetContribution> Contributions = ResolveMorphTargetContributions(Context.SkeletalMesh, Context.PMXData, Track.SourceMorphName, Context.ModelDataAsset);
		if (Contributions.Num() > 0)
		{
			ResolvedMorphContributions.Add(Track.SourceMorphName, MoveTemp(Contributions));
		}
	}

	TMap<FName, TArray<FRichCurveKey>> MorphCurveKeys;
	TMap<FName, int32> MorphSourceKeyCounts;
	for (const VMDMorphKeyframe& Keyframe : VmdData.MorphKeyframes)
	{
		const TArray<FMMDMorphTargetContribution>* Contributions = ResolvedMorphContributions.Find(Keyframe.MorphName);
		if (!Contributions || Contributions->Num() == 0)
		{
			continue;
		}

		const float Time = static_cast<float>(Keyframe.FrameNumber) / FMath::Max(MorphSettings.FrameRate, KINDA_SMALL_NUMBER);
		for (const FMMDMorphTargetContribution& Contribution : *Contributions)
		{
			if (Contribution.TargetMorphName == NAME_None)
			{
				continue;
			}

			FRichCurveKey CurveKey(Time, Keyframe.Weight * Contribution.WeightScale);
			CurveKey.InterpMode = RCIM_Linear;
			MorphCurveKeys.FindOrAdd(Contribution.TargetMorphName).Add(CurveKey);
			++MorphSourceKeyCounts.FindOrAdd(Contribution.TargetMorphName);
		}
	}

	if (MorphCurveKeys.Num() == 0)
	{
		AppendUniqueMessage(LocalReport.Errors, TEXT("No writable morph curves were found in the selected facial VMD."));
		if (OutReport)
		{
			*OutReport = LocalReport;
		}
		return false;
	}

	IAnimationDataController& Controller = AnimSequence->GetController();
	Controller.OpenBracket(FText::FromString(TEXT("Append MMD Facial VMD")), false);

	int32 WrittenMorphCurveCount = 0;
	int32 FailedMorphCurveCount = 0;
	for (TPair<FName, TArray<FRichCurveKey>>& Pair : MorphCurveKeys)
	{
		const FName MorphName = Pair.Key;
		TArray<FRichCurveKey>& CurveKeys = Pair.Value;
		CurveKeys.Sort([](const FRichCurveKey& A, const FRichCurveKey& B)
		{
			return A.Time < B.Time;
		});

		TArray<FRichCurveKey> UniqueCurveKeys;
		UniqueCurveKeys.Reserve(CurveKeys.Num());
		for (const FRichCurveKey& CurveKey : CurveKeys)
		{
			if (UniqueCurveKeys.Num() > 0 && FMath::IsNearlyEqual(UniqueCurveKeys.Last().Time, CurveKey.Time))
			{
				UniqueCurveKeys.Last() = CurveKey;
			}
			else
			{
				UniqueCurveKeys.Add(CurveKey);
			}
		}

		const FAnimationCurveIdentifier CurveId(MorphName, ERawCurveTrackTypes::RCT_Float);
		if (AnimSequence->GetDataModel()->FindCurve(CurveId) == nullptr)
		{
			Controller.AddCurve(CurveId, AACF_DefaultCurve | AACF_DriveMorphTarget_DEPRECATED, false);
		}
		Context.Skeleton->AccumulateCurveMetaData(MorphName, false, true);

		if (Controller.SetCurveKeys(CurveId, UniqueCurveKeys, false))
		{
			++WrittenMorphCurveCount;
		}
		else
		{
			AppendUniqueMessage(LocalReport.Warnings, FString::Printf(TEXT("Failed to write VMD morph curve keys: %s"), *MorphName.ToString()));
			++FailedMorphCurveCount;
		}
	}

	Controller.NotifyPopulated();
	Controller.CloseBracket(false);

	AnimSequence->PostEditChange();
	AnimSequence->MarkPackageDirty();

	const FString FilePath = FPackageName::LongPackageNameToFilename(AnimSequence->GetOutermost()->GetName(), FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GError;
	SaveArgs.SaveFlags = SAVE_None;
	SaveArgs.bWarnOfLongFilename = false;
	if (!UPackage::SavePackage(AnimSequence->GetOutermost(), AnimSequence, *FilePath, SaveArgs))
	{
		AppendUniqueMessage(LocalReport.Warnings, FString::Printf(TEXT("Failed to save updated animation package: %s"), *FilePath));
	}

	UE_LOG(LogTemp, Log, TEXT("[VMD Facial Append] Updated %s | MorphCurves=%d/%d Failed=%d MaxFrame=%d"),
		*AnimSequence->GetPathName(),
		WrittenMorphCurveCount,
		LocalReport.MatchedMorphTrackCount,
		FailedMorphCurveCount,
		LocalReport.MaxFrame);

	LocalReport.PackagePath = AnimSequence->GetOutermost()->GetName();
	LocalReport.AssetName = AnimSequence->GetName();
	if (OutReport)
	{
		*OutReport = LocalReport;
	}
	return WrittenMorphCurveCount > 0 && FailedMorphCurveCount < MorphCurveKeys.Num();
#else
	if (OutReport != nullptr)
	{
		AppendUniqueMessage(OutReport->Errors, TEXT("AppendVMDMorphCurvesToAnimSequence is editor-only."));
	}
	return false;
#endif
}

UAnimSequence* TMMDMeshBuilder::BuildVMDAnimation(const VMDData& VmdData, const FString& VMDFilePath)
{
	FMMDAnimationImportContext Context;
	Context.SourceVMDFilePath = VMDFilePath;

	FMMDAnimationImportSettings Settings;
	FMMDAnimationImportReport Report;
	AppendUniqueMessage(Report.Errors, TEXT("Legacy BuildVMDAnimation overload no longer has enough context. Pass a SkeletalMesh via FMMDAnimationImportContext."));
	(void)VmdData;
	(void)Settings;
	return nullptr;
}
#endif

