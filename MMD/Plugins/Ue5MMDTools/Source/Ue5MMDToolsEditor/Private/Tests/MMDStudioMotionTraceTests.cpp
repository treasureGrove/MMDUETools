#include "Animation/AnimSequence.h"
#include "AssetCompilingManager.h"
#include "Animation/MMDPhysicsPlaybackAnimInstance.h"
#include "Components/SkeletalMeshComponent.h"
#include "Editor.h"
#include "Engine/SkeletalMesh.h"
#include "HAL/FileManager.h"
#include "Import/MMDModelDataAsset.h"
#include "Import/TMMDMeshBuilder.h"
#include "Import/TVMDParser.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Physics/MMDPhysicsProfile.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonWriter.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDStudioMotionTraceTest, "Ue5MMDTools.Studio.Physics.MotionTrace",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDStudioMotionTraceTest::RunTest(const FString&)
{
	FString Path, MeshPath, AnimPath, VMDPath;
	const TCHAR* Args = FCommandLine::Get();
	if (!FParse::Value(Args, TEXT("-MMDMotionTrace="), Path)) return true;
	const bool bImportVMD = FParse::Value(Args, TEXT("-MMDMotionVMD="), VMDPath);
	if (!TestTrue(TEXT("需要绝对输出路径、角色和动作"), !Path.IsEmpty() && !FPaths::IsRelative(Path)
		&& FParse::Value(Args, TEXT("MMDStudioPhysicsPerf="), MeshPath)
		&& (bImportVMD || FParse::Value(Args, TEXT("MMDStudioPhysicsAnim="), AnimPath)))) return false;
	auto* Mesh = LoadObject<USkeletalMesh>(nullptr, *MeshPath);
	const auto* Meta = Mesh ? Mesh->GetAssetUserData<UMMDSkeletalMeshUserData>() : nullptr;
	const auto* Data = Meta ? Meta->ModelDataAsset.Get() : nullptr;
	TStrongObjectPtr<UAnimSequence> Imported;
	if (bImportVMD)
	{
		// 临时重算动作，避免覆盖已有资产或把旧 IK 烘焙当成本次导入结果。
		TVMDParser Parser;
		FMMDAnimationImportContext Context;
		FMMDAnimationImportSettings Settings;
		Settings.bTransientPreview = true;
		Settings.bBakeMMDIKToFK = true;
		if (!TestTrue(TEXT("解析原始 VMD 并绑定模型数据"), Data && Parser.ParseVMDFile(VMDPath)
			&& TMMDMeshBuilder::BuildAnimationImportContext(Mesh, nullptr, Data->SourcePMXFilePath, VMDPath, Context)
			&& Context.ModelDataAsset == Data)) return false;
		Imported.Reset(TMMDMeshBuilder::BuildVMDAnimation(Parser.VMDInfo, Context, Settings));
		if (!TestNotNull(TEXT("构建临时动作"), Imported.Get())) return false;
		// 等待动作压缩完成，防止同一次导出混用原始轨道与压缩轨道。
		UObject* Assets[] = {Imported.Get()};
		FAssetCompilingManager::Get().FinishCompilationForObjects(Assets);
		AnimPath = VMDPath;
	}
	auto* Animation = bImportVMD ? Imported.Get() : LoadObject<UAnimSequence>(nullptr, *AnimPath);
	if (!TestTrue(TEXT("对照需要同骨架动作、原始骨骼映射和刚体"), Data && !Data->Bones.IsEmpty() && !Data->Rigids.IsEmpty()
		&& Animation && Animation->GetSkeleton() == Mesh->GetSkeleton())) return false;
	const auto& Ref = Mesh->GetRefSkeleton();
	TArray<int32> PMXIndices;
	PMXIndices.Init(INDEX_NONE, Ref.GetNum());
	for (int32 I = 0; I < Data->Bones.Num(); ++I)
	{
		const int32 Index = Data->Bones[I].UEBoneIndex;
		if (!PMXIndices.IsValidIndex(Index) || PMXIndices[Index] != INDEX_NONE || Ref.GetBoneName(Index) != Data->Bones[I].UEBoneName)
		{
			AddError(FString::Printf(TEXT("PMX 骨骼 %d 的 UE 索引 %d 无法唯一匹配"), I, Index));
			return false;
		}
		PMXIndices[Index] = I;
	}
	TSet<int32> Driven;
	for (const auto& Body : Data->Rigids)
	{
		if (Body.PhysicsMode != 0 && Data->Bones.IsValidIndex(Body.RelatedBoneIndex))
			Driven.Add(Body.RelatedBoneIndex);
	}
	if (!TestFalse(TEXT("对照需要由物理驱动的骨骼"), Driven.IsEmpty())) return false;
	constexpr int32 FPS = 30;
	const int32 Last = FMath::RoundToInt(Animation->GetPlayLength() * FPS);
	if (!TestTrue(TEXT("片尾须落在 30 fps 的整帧上"), Last > 0 && FMath::Abs(Animation->GetPlayLength() * FPS - Last) < .001)) return false;
	TUniquePtr<FArchive> File(IFileManager::Get().CreateFileWriter(*Path, FILEWRITE_NoReplaceExisting));
	if (!TestTrue(TEXT("无法创建轨迹文件，请指定新文件"), File.IsValid())) return false;

	// 逐行写入 UTF-8，参考姿态为局部空间，播放姿态为组件空间。位置单位 cm，四元数顺序 XYZW。
	using FWriter = TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>;
	auto WriteLine = [&File](auto WriteFields)
	{
		FString Line;
		auto Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Line);
		Writer->WriteObjectStart();
		WriteFields(*Writer);
		Writer->WriteObjectEnd();
		if (!Writer->Close()) return false;
		Line.AppendChar(TEXT('\n'));
		FTCHARToUTF8 Utf8(*Line);
		File->Serialize((void*)Utf8.Get(), Utf8.Length());
		return !File->IsError();
	};
	auto WriteTransform = [](FWriter& Json, const FTransform& Bone)
	{
		const FVector T = Bone.GetTranslation();
		const FQuat Q = Bone.GetRotation();
		Json.WriteArrayStart();
		for (double Value : {T.X, T.Y, T.Z, Q.X, Q.Y, Q.Z, Q.W}) Json.WriteValue(Value);
		Json.WriteArrayEnd();
	};
	if (!WriteLine([&](FWriter& Json)
	{
		Json.WriteValue(TEXT("fps"), FPS);
		Json.WriteValue(TEXT("last"), Last);
		Json.WriteValue(TEXT("mesh"), MeshPath);
		Json.WriteValue(TEXT("animation"), AnimPath);
		Json.WriteValue(TEXT("gravity"), UMMDPhysicsProfile::DefaultGravity);
		Json.WriteValue(TEXT("floor"), UMMDPhysicsProfile::DefaultFloor);
		Json.WriteArrayStart(TEXT("bones"));
		for (int32 I = 0; I < Ref.GetNum(); ++I)
		{
			const int32 PMX = PMXIndices[I];
			Json.WriteObjectStart();
			Json.WriteValue(TEXT("index"), I);
			Json.WriteValue(TEXT("parent"), Ref.GetParentIndex(I));
			Json.WriteValue(TEXT("pmx"), PMX);
			Json.WriteValue(TEXT("driven"), Driven.Contains(PMX));
			Json.WriteValue(TEXT("name"), PMX == INDEX_NONE ? FString() : Data->Bones[PMX].NameJP);
			Json.WriteValue(TEXT("ue"), Ref.GetBoneName(I).ToString());
			Json.WriteIdentifierPrefix(TEXT("ref"));
			WriteTransform(Json, Ref.GetRefBonePose()[I]);
			Json.WriteObjectEnd();
		}
		Json.WriteArrayEnd();
	})) return false;

	for (bool bPhysics : {false, true})
	{
		TStrongObjectPtr<USkeletalMeshComponent> Component(NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient));
		ON_SCOPE_EXIT { Component->DestroyComponent(); };
		Component->SetDisablePostProcessBlueprint(true);
		Component->SetSkeletalMesh(Mesh);
		Component->RegisterComponentWithWorld(GEditor->GetEditorWorldContext().World());
		Component->SetComponentTickEnabled(false);
		Component->SetWorldTransform(FTransform::Identity);
		auto* Profile = UMMDPhysicsProfile::Create(Component.Get());
		Profile->Mesh = Mesh;
		Profile->Revision = FGuid::NewGuid();
		Component->AddAssetUserData(Profile);
		auto* Player = UMMDPhysicsPlaybackAnimInstance::PlayMMDAnimation(Component.Get(), Animation, false, bPhysics);
		if (!TestNotNull(TEXT("创建单次动作播放器"), Player)) return false;
		TArray<FTransform> DirectStart;
		if (bPhysics)
		{
			Component->TickAnimation(1.f / FPS, false);
			Component->RefreshBoneTransforms();
			DirectStart = Component->GetComponentSpaceTransforms();
			if (!TestTrue(TEXT("直接起播已求解"), Player->IsPhysicsInitialized() && DirectStart.Num() == Ref.GetNum())) return false;
			Player->SeekMMDAnimation(0.f);
			Player->SetPlaying(true);
		}
		for (int32 Frame = 0; Frame <= Last; ++Frame)
		{
			// 第零帧由播放器初始化刚体，之后连续播放，避免跳帧重建物理世界。
			Component->TickAnimation(Frame == 0 ? 0.f : 1.f / FPS, false);
			Component->RefreshBoneTransforms();
			const double Time = Player->GetCurrentTime();
			const auto& Pose = Component->GetComponentSpaceTransforms();
			if (Player->IsPhysicsInitialized() != bPhysics || !FMath::IsFinite(Time) || FMath::Abs(Time * FPS - Frame) > .001
				|| Pose.Num() != Ref.GetNum() || Pose.ContainsByPredicate([](const FTransform& T) { return !T.IsValid(); }))
			{
				AddError(FString::Printf(TEXT("动作采样异常，帧 %d，时间 %.9f，骨数 %d，物理 %d"), Frame, Time, Pose.Num(), Player->IsPhysicsInitialized()));
				return false;
			}
			if (bPhysics && Frame == 1)
			{
				for (int32 Index = 0; Index < Pose.Num(); ++Index)
				{
					if (Driven.Contains(PMXIndices[Index]) && !Pose[Index].Equals(DirectStart[Index], 1.e-8))
					{
						AddError(FString::Printf(TEXT("直接起播与从第零帧连续播放不一致，骨骼 %s"), *Ref.GetBoneName(Index).ToString()));
						return false;
					}
				}
			}
			if (!WriteLine([&](FWriter& Json)
			{
				Json.WriteValue(TEXT("physics"), bPhysics);
				Json.WriteValue(TEXT("frame"), Frame);
				Json.WriteValue(TEXT("time"), Time);
				Json.WriteArrayStart(TEXT("pose"));
				for (const auto& Bone : Pose) WriteTransform(Json, Bone);
				Json.WriteArrayEnd();
			})) return false;
		}
	}
	if (!TestTrue(TEXT("轨迹写入完成"), File->Close() && !File->IsError())) return false;
	AddInfo(FString::Printf(TEXT("MMDMotionTrace frames=0..%d bones=%d path=%s"), Last, Ref.GetNum(), *Path));
	return true;
}
#endif
