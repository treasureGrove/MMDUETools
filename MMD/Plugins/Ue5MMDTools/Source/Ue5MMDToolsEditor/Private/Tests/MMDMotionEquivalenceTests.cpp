#if WITH_DEV_AUTOMATION_TESTS
#include "Animation/AnimSequence.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDModelDataAsset.h"
#include "Import/TMMDMeshBuilder.h"
#include "Misc/AutomationTest.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/StrongObjectPtr.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDMotionEquivalenceTest, "Ue5MMDTools.Import.MotionEquivalence",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDMotionEquivalenceTest::RunTest(const FString& Parameters)
{
	FString Directory, Vmd;
	if (!FParse::Value(FCommandLine::Get(), TEXT("MMDImportBaseline="), Directory))
	{
		AddInfo(TEXT("指定 MMDImportBaseline 与 MMDStudioTestVMD 可对照之前导出的动作。"));
		return true;
	}
	Directory = FPaths::ConvertRelativePathToFull(Directory);
	FPaths::NormalizeDirectoryName(Directory);
	const FString Name = FPaths::GetCleanFilename(Directory);
	const FString Root = TEXT("/Game/MMDModels/") + Name + TEXT("/");
	if (!TestTrue(TEXT("仅挂载 Saved 中独立测试输出"), FPaths::IsUnderDirectory(Directory,
		FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("StudioTests/Import")))
		&& FPackageName::IsValidLongPackageName(Root + TEXT("Model/Test")) && !FPackageName::MountPointExists(Root)
		&& !FPaths::DirectoryExists(FPackageName::LongPackageNameToFilename(Root)))) return false;
	if (!TestTrue(TEXT("传入原始 VMD"), FParse::Value(FCommandLine::Get(), TEXT("MMDStudioTestVMD="), Vmd)
		&& FPaths::FileExists(Vmd))) return false;
	TArray<FString> Assets;
	IFileManager::Get().FindFiles(Assets, *(Directory / TEXT("Animation/*.uasset")), true, false);
	if (!TestEqual(TEXT("基准中有且仅有一个动作"), Assets.Num(), 1)) return false;
	struct FMount
	{
		FString Root, Directory;
		~FMount() { FPackageName::UnRegisterMountPoint(Root, Directory); }
	} Mount{Root, Directory + TEXT("/")};
	FPackageName::RegisterMountPoint(Mount.Root, Mount.Directory);
	const FString AnimName = FPaths::GetBaseFilename(Assets[0]);
	TStrongObjectPtr<UAnimSequence> Original(LoadObject<UAnimSequence>(nullptr, *(Root + TEXT("Animation/") + AnimName + TEXT(".") + AnimName)));
	TStrongObjectPtr<USkeletalMesh> Mesh(LoadObject<USkeletalMesh>(nullptr, *(Root + TEXT("Model/") + Name + TEXT(".") + Name)));
	if (!TestTrue(TEXT("读回原版动作和模型"), Original.IsValid() && Mesh.IsValid() && Original->GetSkeleton() == Mesh->GetSkeleton())) return false;
	auto* Meta = Mesh->GetAssetUserData<UMMDSkeletalMeshUserData>();
	if (!TestTrue(TEXT("存在模型数据"), Meta && Meta->ModelDataAsset)) return false;
	const FString Pmx = Meta->ModelDataAsset->SourcePMXFilePath;
	TVMDParser Parser;
	FMMDAnimationImportContext Context;
	FMMDAnimationImportSettings Settings;
	Settings.bTransientPreview = true;
	if (!TestTrue(TEXT("按原始素材重建临时动作"), Parser.ParseVMDFile(Vmd)
		&& TMMDMeshBuilder::BuildAnimationImportContext(Mesh.Get(), TMMDMeshBuilder::GetOrParsePMXData(Pmx), Pmx, Vmd, Context))) return false;
	TStrongObjectPtr<UAnimSequence> Current(TMMDMeshBuilder::BuildVMDAnimation(Parser.VMDInfo, Context, Settings));
	if (!TestTrue(TEXT("临时动作可求值"), Current.IsValid() && Current->GetDataModel() && Original->GetDataModel())) return false;
	const IAnimationDataModel& A = *Original->GetDataModel();
	const IAnimationDataModel& B = *Current->GetDataModel();
	TestEqual(TEXT("帧数"), A.GetNumberOfFrames(), B.GetNumberOfFrames());
	TestTrue(TEXT("时间基"), A.GetFrameRate() == B.GetFrameRate());
	TArray<FName> Tracks, Actual;
	A.GetBoneTrackNames(Tracks);
	B.GetBoneTrackNames(Actual);
	Tracks.Sort(FNameLexicalLess());
	Actual.Sort(FNameLexicalLess());
	if (!TestTrue(TEXT("轨道名称和数量相同"), Tracks == Actual && !Tracks.IsEmpty())) return false;
	int64 Count = 0;
	for (const FName Track : Tracks)
	{
		TArray<FTransform> Before, After;
		A.GetBoneTrackTransforms(Track, Before);
		B.GetBoneTrackTransforms(Track, After);
		if (!TestEqual(Track.ToString(), Before.Num(), After.Num())) return false;
		for (int32 Index = 0; Index < Before.Num(); ++Index)
		{
			if (!Before[Index].Equals(After[Index], 0.0))
			{
				AddError(FString::Printf(TEXT("轨道 %s 第 %d 帧不一致"), *Track.ToString(), Index));
				return false;
			}
		}
		Count += Before.Num();
	}
	TestEqual(TEXT("曲线总数"), A.GetNumberOfFloatCurves(), B.GetNumberOfFloatCurves());
	for (const FFloatCurve& OriginalCurve : A.GetFloatCurves())
	{
		const FFloatCurve* Match = B.GetFloatCurves().FindByPredicate([&](const FFloatCurve& C){ return C.GetName() == OriginalCurve.GetName(); });
		TestTrue(OriginalCurve.GetName().ToString(), Match && OriginalCurve.FloatCurve == Match->FloatCurve);
	}
	AddInfo(FString::Printf(TEXT("逐帧对照 %d 轨道，%lld 个局部变换，%d 条表情曲线。"), Tracks.Num(), Count, A.GetNumberOfFloatCurves()));
	return true;
}
#endif
