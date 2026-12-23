#include "ArenaConvLocalization.h"
#include "ArenaConverter.h"
#include "ArenaConvJson.h"
#include "../ArenaContent.h"
#include "../OpenUT2k4.h"

#include "HAL/FileManager.h"
#include "Misc/Paths.h"

namespace ArenaConvLocalizationLocal
{
	FString Dir(const FString& CacheDir)
	{
		return CacheDir / TEXT("localization");
	}

	FString IndexPath(const FString& CacheDir)
	{
		return Dir(CacheDir) / TEXT("index.json");
	}

}

bool ArenaConvLocalization::NeedsUpdate(const FString& CacheDir)
{
	FConvJson Index;
	return !FConvJson::LoadFile(ArenaConvLocalizationLocal::IndexPath(CacheDir), Index)
		|| int32(Index.GetNumber(TEXT("version"), 0)) < ArenaConverterVersions::LocalizationVersion;
}

int32 ArenaConvLocalization::CopyAll(const FString& InstallDir, const FString& CacheDir)
{
	using namespace ArenaConvLocalizationLocal;
	const TArray<FString> Dirs = ArenaContent::LocalizationDirectories(InstallDir);
	if (Dirs.IsEmpty() || CacheDir.IsEmpty())
	{
		return -1;
	}
	IFileManager& FM = IFileManager::Get();
	const FString Out = Dir(CacheDir);
	FM.MakeDirectory(*Out, true);
	TMap<FString, FString> Sources;
	for (const FString& Folder : Dirs)
	{
		TArray<FString> Found;
		FM.FindFiles(Found, *(Folder / TEXT("*")), true, false);
		Found.Sort();
		for (const FString& Name : Found)
		{
			const FString Key = Name.ToLower();
			if (Key.EndsWith(TEXT(".int")) || Key.EndsWith(TEXT(".ucl")) || Key.EndsWith(TEXT(".upl")))
			{
				// Preserve the runtime's search order for mods that ship a System override.
				Sources.FindOrAdd(Key, Folder / Name);
			}
		}
	}
	TArray<FString> Files;
	Sources.GetKeys(Files);
	Files.Sort();
	FConvJson Names = FConvJson::Array();
	int32 Count = 0;
	int32 Copied = 0;
	for (const FString& Key : Files)
	{
		const FString& Src = Sources.FindChecked(Key);
		const FString F = FPaths::GetCleanFilename(Src);
		const FString Dst = Out / F;
		const FDateTime SrcTime = FM.GetTimeStamp(*Src);
		if (!FM.FileExists(*Dst) || FM.GetTimeStamp(*Dst) < SrcTime || FM.FileSize(*Dst) != FM.FileSize(*Src))
		{
			if (FM.Copy(*Dst, *Src) != COPY_OK)
			{
				UE_LOG(LogOpenUT2k4, Warning, TEXT("Converter: cannot copy %s to the cache"), *Src);
				continue;
			}
			++Copied;
		}
		Names.Add(FConvJson(F));
		++Count;
	}
	FConvJson Index = FConvJson::Object();
	Index.Set(TEXT("version"), ArenaConverterVersions::LocalizationVersion);
	Index.Set(TEXT("files"), Names);
	if (!Index.SaveToFile(IndexPath(CacheDir), 1))
	{
		return -1;
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Converter: %d localization files in the cache (%d copied, version %d)"), Count, Copied,
		ArenaConverterVersions::LocalizationVersion);
	return Count;
}
