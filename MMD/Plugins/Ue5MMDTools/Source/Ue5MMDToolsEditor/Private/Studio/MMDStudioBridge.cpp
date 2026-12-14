#include "Studio/MMDStudioService.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"

namespace MMDStudio
{
namespace Bridge
{
	static FString Directory;
	static FTSTicker::FDelegateHandle Ticker;
	static bool bExecuting = false;

	static bool Publish(const FString& Target, const TSharedRef<FJsonObject>& Value)
	{
		FString Text;
		if (!FJsonSerializer::Serialize(Value, TJsonWriterFactory<>::Create(&Text))) return false;
		const FString Stage = Target + TEXT(".writing");
		return FFileHelper::SaveStringToFile(Text, *Stage, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)
			&& IFileManager::Get().Move(*Target, *Stage, false);
	}

	static bool Poll(float)
	{
		if (bExecuting || !IsInGameThread() || IsEngineExitRequested() || IsGarbageCollecting() || UE::IsSavingPackage()) return true;
		TGuardValue<bool> Guard(bExecuting, true);
		TArray<FString> Files;
		IFileManager& IO = IFileManager::Get();
		IO.FindFiles(Files, *(Directory / TEXT("*.request")), true, false);
		for (const FString& File : Files)
		{
			const FString Id = FPaths::GetBaseFilename(File);
			FGuid Guid;
			if (!FGuid::ParseExact(Id, EGuidFormats::Digits, Guid)) continue;
			const FString Path = Directory / File;
			const FString Running = Directory / (Id + TEXT(".running"));
			const FString Response = Directory / (Id + TEXT(".json"));
			if (!IO.Move(*Running, *Path, false)) continue;
			FString Body, Action, Error;
			TSharedPtr<FJsonObject> Request;
			TSharedRef<FJsonObject> Reply = MakeShared<FJsonObject>();
			TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
			const TSharedPtr<FJsonObject>* Args = nullptr;
			double Deadline = 0;
			bool bSuccess = false;
			if (IO.FileSize(*Running) > 65536 || !FFileHelper::LoadFileToString(Body, *Running)
				|| !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Body), Request) || !Request.IsValid()
				|| !Request->TryGetStringField(TEXT("action"), Action) || !Request->TryGetObjectField(TEXT("args"), Args)
				|| !Request->TryGetNumberField(TEXT("deadline"), Deadline)) Error = TEXT("无效的工作台请求。");
			else if (Deadline <= FDateTime::UtcNow().ToUnixTimestamp()) Error = TEXT("请求已过期。");
			else bSuccess = Execute(Action, **Args, *Result, Error);
			Reply->SetBoolField(TEXT("ok"), bSuccess);
			Reply->SetObjectField(TEXT("result"), Result);
			if (!bSuccess) Reply->SetStringField(TEXT("error"), Error.IsEmpty() ? TEXT("工作台命令失败。") : Error);
			if (!Publish(Response, Reply)) UE_LOG(LogTemp, Warning, TEXT("MMD Studio 无法写入结果 %s"), *Response);
			IO.Delete(*Running);
			break;
		}
		return true;
	}
}

bool IsListening() { return Bridge::Ticker.IsValid(); }

bool Listen(bool bEnable)
{
	if (IsListening() == bEnable) return true;
	if (!bEnable)
	{
		FTSTicker::GetCoreTicker().RemoveTicker(Bridge::Ticker);
		Bridge::Ticker.Reset();
		IFileManager::Get().Delete(*(Bridge::Directory / TEXT("active.json")));
		IFileManager::Get().DeleteDirectory(*Bridge::Directory, false, false);
		return true;
	}
	// 每次启用使用独立目录，旧进程残留的操作永不回放。
	Bridge::Directory = FPaths::ProjectSavedDir() / TEXT("MMDStudio/Live") / FGuid::NewGuid().ToString(EGuidFormats::Digits);
	TSharedRef<FJsonObject> Session = MakeShared<FJsonObject>();
	Session->SetNumberField(TEXT("pid"), FPlatformProcess::GetCurrentProcessId());
	Session->SetStringField(TEXT("project"), FPaths::GetCleanFilename(FPaths::GetProjectFilePath()));
	if (!IFileManager::Get().MakeDirectory(*Bridge::Directory, true) || !Bridge::Publish(Bridge::Directory / TEXT("active.json"), Session)) return false;
	Bridge::Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&Bridge::Poll), .15f);
	return true;
}
void Shutdown() { Listen(false); }
}
