#include "ArenaConvScripts.h"
#include "ArenaConverter.h"
#include "ArenaConvJson.h"
#include "ArenaConvPackage.h"
#include "../Net/UE2NetPackageMap.h"
#include "../OpenUT2k4.h"

#include "HAL/FileManager.h"
#include "Misc/Crc.h"
#include "Misc/Paths.h"

namespace ArenaConvScriptsLocal
{
	FString IndexPath(const FString& CacheDir)
	{
		return ArenaConvScripts::GetDir(CacheDir) / TEXT("index.json");
	}

	/** A child folder whatever its case. */
	FString FindChild(const FString& Dir, const TCHAR* Child)
	{
		if (Dir.IsEmpty()) return {};
		if (IFileManager::Get().DirectoryExists(*(Dir / Child))) return Dir / Child;
		TArray<FString> Dirs;
		IFileManager::Get().FindFiles(Dirs, *(Dir / TEXT("*")), false, true);
		for (const FString& D : Dirs)
		{
			if (D.Equals(Child, ESearchCase::IgnoreCase))
			{
				return Dir / D;
			}
		}
		return FString();
	}

	const TCHAR* const ReleaseFiles[] = { TEXT("Core.u"), TEXT("Engine.u"), TEXT("IpDrv.u"),
		TEXT("XInterface.u"), TEXT("GUI2K4.u"), TEXT("Build.ini") };

	TMap<FString, FString> SystemFiles(const FString& Dir, TArray<FString>* Extras = nullptr)
	{
		TMap<FString, FString> Result;
		TArray<FString> Names;
		if (!Dir.IsEmpty()) IFileManager::Get().FindFiles(Names, *(Dir / TEXT("*")), true, false);
		Names.Sort([](const FString& A, const FString& B) { return FCString::Strcmp(*A, *B) < 0; });
		for (const FString& Name : Names)
		{
			if (!Name.EndsWith(TEXT(".u")) && !Name.Equals(TEXT("Build.ini"), ESearchCase::IgnoreCase)) continue;
			const FString Key = Name.ToLower();
			if (FString* Existing = Result.Find(Key))
			{
				const bool bReplace = ArenaConvScripts::PreferScript(Dir / Name, Dir / *Existing);
				if (Extras) Extras->Add(bReplace ? *Existing : Name);
				if (bReplace) *Existing = Name;
			}
			else Result.Add(Key, Name);
		}
		return Result;
	}

	FString FileIn(const FString& Dir, const FString& File)
	{
		if (Dir.IsEmpty()) return {};
		if (IFileManager::Get().FileExists(*(Dir / File))) return Dir / File;
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(Dir / TEXT("*")), true, false);
		for (const FString& Name : Files)
		{
			if (Name.Equals(File, ESearchCase::IgnoreCase)) return Dir / Name;
		}
		return {};
	}

	// OldUnreal preserves GUIDs when it adds a package generation. A release
	// timestamp can also predate the last local conversion. Compare the actual
	// contents of the main script packages for cache invalidation only.
	FString ScriptSet(const FString& System)
	{
		if (System.IsEmpty()) return {};
		const TMap<FString, FString> Files = SystemFiles(System);
		FString Stamp;
		TArray<uint8> Buffer;
		Buffer.SetNumUninitialized(65536);
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(ReleaseFiles); ++Index)
		{
			const TCHAR* File = ReleaseFiles[Index];
			const FString* Name = Files.Find(FString(File).ToLower());
			if (!Name)
			{
				if (Index < 2) return {}; // Core and Engine are required.
				// An install can lack the patch label or optional modules. Keep
				// their slots distinct from a short read or an older cached file.
				Stamp += TEXT("--------");
				continue;
			}
			TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*(System / *Name), FILEREAD_Silent));
			if (!Reader) return {};
			int64 Left = Reader->TotalSize();
			if (Left <= 0 || Left > 64 * 1024 * 1024) return {};
			uint32 Crc = 0;
			while (Left > 0)
			{
				const int32 Count = int32(FMath::Min<int64>(Left, Buffer.Num()));
				Reader->Serialize(Buffer.GetData(), Count);
				if (Reader->IsError()) return {};
				Crc = FCrc::MemCrc32(Buffer.GetData(), Count, Crc);
				Left -= Count;
			}
			Stamp += FString::Printf(TEXT("%08x"), Crc);
		}
		return Stamp;
	}

	TSet<FString> IndexedScripts(const FConvJson& Index, bool bExactCase = false)
	{
		TSet<FString> Names;
		if (const FConvJson* Files = Index.Find(TEXT("packages")))
		{
			for (const FConvJson& File : Files->A)
			{
				if (File.S.EndsWith(TEXT(".u")) || File.S.Equals(TEXT("Build.ini"), ESearchCase::IgnoreCase))
					Names.Add(bExactCase ? File.S : File.S.ToLower());
			}
		}
		return Names;
	}

	bool CopyIfNeeded(const FString& Src, const FString& Dst)
	{
		IFileManager& FM = IFileManager::Get();
		if (FM.FileExists(*Dst) && FM.FileSize(*Dst) == FM.FileSize(*Src) && FM.GetTimeStamp(*Dst) >= FM.GetTimeStamp(*Src))
		{
			return true;
		}
		if (FM.Copy(*Dst, *Src) != COPY_OK)
		{
			UE_LOG(LogOpenUT2k4, Warning, TEXT("Converter: cannot copy %s to the cache"), *Src);
			return false;
		}
		return true;
	}

	/** True when the package defines script classes (a Class export). */
	bool DefinesClasses(const FString& Path)
	{
		FConvPackage Pkg(Path, nullptr);
		FString Err;
		if (!Pkg.Open(Err))
		{
			return false;
		}
		for (const FConvExport& E : Pkg.Exports)
		{
			if (E.ClassIndex == 0)
			{
				return true;
			}
		}
		return false;
	}
}

FString ArenaConvScripts::GetDir(const FString& CacheDir)
{
	return CacheDir / TEXT("scripts");
}

FString ArenaConvScripts::SystemFile(const FString& GameDir, const FString& File)
{
	const FString Dir = ArenaConvScriptsLocal::FindChild(GameDir, TEXT("System"));
	if (!File.EndsWith(TEXT(".u")) && !File.Equals(TEXT("Build.ini"), ESearchCase::IgnoreCase))
		return ArenaConvScriptsLocal::FileIn(Dir, File);
	const FString Name = ArenaConvScriptsLocal::SystemFiles(Dir).FindRef(File.ToLower());
	return Name.IsEmpty() ? FString() : Dir / Name;
}

bool ArenaConvScripts::PreferScript(const FString& Candidate, const FString& Current)
{
	// Linux overlays can leave both e.g. XVoting.u (retail) and xVoting.u
	// (patched). Compare generations only within one conformed package.
	if (Candidate.EndsWith(TEXT(".u")))
	{
		FUE2PackageHeader A, B;
		if (UE2ReadPackageHeader(Candidate, A) && UE2ReadPackageHeader(Current, B)
			&& A.Guid.IsValid() && A.Guid == B.Guid && A.Generations.Num() != B.Generations.Num())
			return A.Generations.Num() > B.Generations.Num();
	}
	return Candidate.Compare(Current, ESearchCase::CaseSensitive) < 0;
}

bool ArenaConvScripts::CanRefresh(const FString& InstallDir)
{
	using namespace ArenaConvScriptsLocal;
	const FString Dir = FindChild(InstallDir, TEXT("System"));
	return !FileIn(Dir, TEXT("Core.u")).IsEmpty() && !FileIn(Dir, TEXT("Engine.u")).IsEmpty();
}

bool ArenaConvScripts::NeedsUpdate(const FString& CacheDir, const FString& InstallDir)
{
	using namespace ArenaConvScriptsLocal;
	FConvJson Index;
	if (CacheDir.IsEmpty() || !FConvJson::LoadFile(IndexPath(CacheDir), Index)
		|| int32(Index.GetNumber(TEXT("version"), 0)) < ArenaConverterVersions::ScriptsVersion) return true;
	const FString Saved = Index.GetString(TEXT("scriptSet"));
	const FString Cached = GetDir(CacheDir) / TEXT("System");
	if (Saved.IsEmpty() || Saved != ScriptSet(Cached)) return true;
	if (!CanRefresh(InstallDir)) return false;
	const FString Source = FindChild(InstallDir, TEXT("System"));
	if (Saved != ScriptSet(Source)) return true;
	const TSet<FString> Indexed = IndexedScripts(Index);
	const TMap<FString, FString> Installed = SystemFiles(Source);
	TArray<FString> Extras;
	const TMap<FString, FString> Copies = SystemFiles(Cached, &Extras);
	if (Installed.Num() != Indexed.Num() || Extras.Num()) return true;
	for (const auto& File : Installed)
	{
		const FString* Copy = Copies.Find(File.Key);
		if (!Copy || !Indexed.Contains(File.Key) ||
			IFileManager::Get().FileSize(*(Source / File.Value)) != IFileManager::Get().FileSize(*(Cached / *Copy))) return true;
	}
	return false;
}

FString ArenaConvScripts::ResolveGameDir(const FString& CacheDir, const FString& InstallDir)
{
	if (!HasScripts(CacheDir)) return InstallDir;
	// Support older caches when the game has been moved. While an update
	// is pending, load from the same installation that will populate the cache.
	if (CanRefresh(InstallDir) && NeedsUpdate(CacheDir, InstallDir)) return InstallDir;
	return GetDir(CacheDir);
}

bool ArenaConvScripts::HasScripts(const FString& CacheDir)
{
	if (CacheDir.IsEmpty() || !CanRefresh(GetDir(CacheDir))) return false;
	FConvJson Index;
	return !FConvJson::LoadFile(ArenaConvScriptsLocal::IndexPath(CacheDir), Index) || Index.GetNumber(TEXT("version"), -1) != 0;
}

bool ArenaConvScripts::CopyAll(const FString& InstallDir, const FString& CacheDir, const TAtomic<bool>* Cancel)
{
	using namespace ArenaConvScriptsLocal;
	IFileManager& FM = IFileManager::Get();
	const FString System = InstallDir.IsEmpty() ? FString() : FindChild(InstallDir, TEXT("System"));
	if (System.IsEmpty() || CacheDir.IsEmpty())
	{
		return false;
	}
	const FString OutSystem = GetDir(CacheDir) / TEXT("System");
	const FString OutMaps = GetDir(CacheDir) / TEXT("Maps");
	if (FPaths::IsSamePath(System, OutSystem) || (Cancel && Cancel->Load())) return false;
	const FString SourceSet = ScriptSet(System);
	if (SourceSet.IsEmpty()) return false;
	const TMap<FString, FString> Installed = SystemFiles(System);
	TArray<FString> Extras;
	const TMap<FString, FString> Copies = SystemFiles(OutSystem, &Extras);
	if (!FM.MakeDirectory(*OutSystem, true) || !FM.MakeDirectory(*OutMaps, true)) return false;
	FConvJson OldIndex;
	FConvJson::LoadFile(IndexPath(CacheDir), OldIndex);
	const TSet<FString> Managed = IndexedScripts(OldIndex, true);
	// Leave the previous ownership list intact on interruption, but never allow
	// a partial refresh to pass NeedsUpdate (even when switching back).
	OldIndex.Set(TEXT("version"), 0);
	if (!OldIndex.SaveToFile(IndexPath(CacheDir), 1)) return false;
	auto Preserve = [&](const FString& Name)
	{
		const FString Previous = FPaths::CreateTempFilename(*GetDir(CacheDir), *Name, TEXT(".previous"));
		return FM.Move(*Previous, *(OutSystem / Name), false);
	};
	for (const FString& Name : Extras)
		if (!Preserve(Name)) return false;
	FConvJson Packages = FConvJson::Array();
	FConvJson Maps = FConvJson::Array();
	int64 Bytes = 0;
	int32 NumPackages = 0, NumMaps = 0;
	TArray<FString> Files;
	Installed.GenerateValueArray(Files);
	for (const TCHAR* Ini : { TEXT("Default.ini"), TEXT("DefUser.ini"), TEXT("UT2004.ini"), TEXT("User.ini") })
	{
		const FString Path = FileIn(System, Ini);
		if (!Path.IsEmpty())
		{
			Files.Add(FPaths::GetCleanFilename(Path));
		}
	}
	Files.Sort();
	for (const FString& F : Files)
	{
		if (Cancel && Cancel->Load())
		{
			return false;
		}
		const bool bScript = F.EndsWith(TEXT(".u")) || F.Equals(TEXT("Build.ini"), ESearchCase::IgnoreCase);
		const FString* Existing = Copies.Find(F.ToLower());
		const FString Dest = OutSystem / (Existing ? *Existing : F);
		if (bScript)
		{
			// Refresh every release file, even an older file of exactly the same
			// length. Publish completed copies without truncating the current file.
			const FString Temp = FPaths::CreateTempFilename(*GetDir(CacheDir), *F, TEXT(".pending"));
			if (FM.Copy(*Temp, *(System / F)) != COPY_OK || FM.FileSize(*Temp) != FM.FileSize(*(System / F))
				|| (Existing && !Managed.Contains(*Existing) && !Preserve(*Existing))
				|| !FM.Move(*Dest, *Temp, true))
			{
				FM.Delete(*Temp);
				UE_LOG(LogOpenUT2k4, Warning, TEXT("Converter: cannot refresh %s from %s"), *Dest, *System);
				return false;
			}
		}
		if (bScript || CopyIfNeeded(System / F, Dest))
		{
			Packages.Add(FConvJson(FPaths::GetCleanFilename(Dest)));
			Bytes += FM.FileSize(*Dest);
			++NumPackages;
		}
	}
	// maps that carry their own script classes (the runtime loads them as packages)
	const FString MapsDir = FindChild(InstallDir, TEXT("Maps"));
	if (!MapsDir.IsEmpty())
	{
		TArray<FString> MapFiles;
		FM.FindFiles(MapFiles, *(MapsDir / TEXT("*.ut2")), true, false);
		MapFiles.Sort();
		for (const FString& M : MapFiles)
		{
			if (Cancel && Cancel->Load())
			{
				return false;
			}
			if (DefinesClasses(MapsDir / M))
			{
				if (!CopyIfNeeded(MapsDir / M, OutMaps / M)) return false;
				Maps.Add(FConvJson(M));
				Bytes += FM.FileSize(*(OutMaps / M));
				++NumMaps;
			}
		}
	}
	// Retire obsolete release files from an earlier conversion. Preserve them
	// outside the mounted directories and leave unindexed user files alone.
	for (const auto& Copy : Copies)
	{
		if (!Installed.Contains(Copy.Key) && Managed.Contains(Copy.Value) && !Preserve(Copy.Value)) return false;
	}
	FConvJson Index = FConvJson::Object();
	if ((Cancel && Cancel->Load()) || SourceSet != ScriptSet(OutSystem) || SourceSet != ScriptSet(System)) return false;
	Index.Set(TEXT("scriptSet"), FConvJson(SourceSet));
	Index.Set(TEXT("version"), ArenaConverterVersions::ScriptsVersion);
	Index.Set(TEXT("packages"), Packages);
	Index.Set(TEXT("maps"), Maps);
	if (!Index.SaveToFile(IndexPath(CacheDir), 1))
	{
		return false;
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Converter: script packages in the cache: %d files and %d maps with script classes (%.0f MB, version %d)"),
		NumPackages, NumMaps, double(Bytes) / (1024.0 * 1024.0), ArenaConverterVersions::ScriptsVersion);
	return true;
}
