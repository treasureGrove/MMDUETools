#pragma once

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"

namespace MMDStudioTest
{
struct FModelMount
{
	FString Root, Directory;

	~FModelMount()
	{
		if (!Root.IsEmpty()) FPackageName::UnRegisterMountPoint(Root, Directory);
	}

	bool Open(const FString& Mesh)
	{
		FString Fixture;
		if (!FParse::Value(FCommandLine::Get(), TEXT("MMDStudioLookFixture="), Fixture)) return true;
		Fixture = FPaths::ConvertRelativePathToFull(Fixture);
		FPaths::NormalizeDirectoryName(Fixture);
		const FString Prefix = TEXT("/Game/MMDModels/") + FPaths::GetCleanFilename(Fixture) + TEXT("/");
		// 不覆盖 Content 中已有的同名模型。
		if (!FPaths::IsUnderDirectory(Fixture, FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("StudioTests/Import")))
			|| !Mesh.StartsWith(Prefix) || FPackageName::MountPointExists(Prefix)
			|| FPaths::DirectoryExists(FPackageName::LongPackageNameToFilename(Prefix))) return false;
		Root = Prefix;
		Directory = Fixture + TEXT("/");
		FPackageName::RegisterMountPoint(Root, Directory);
		return true;
	}
};
}
#endif
