#pragma once

#include "CoreMinimal.h"

/**
 * UT2004's script code in the content cache, laid out like an install so the UnrealScript runtime (UScript/) can use
 * it as its game folder when the install is moved or deleted after the conversion:
 *   <cache>/scripts/System/<Pkg>.u            every script package of the install's System folder (about 31 MB)
 *   <cache>/scripts/System/<Name>.ini         Default.ini, DefUser.ini, UT2004.ini, User.ini, Build.ini (config, patch label)
 *   <cache>/scripts/Maps/<Map>.ut2            only the stock maps that define their own script classes
 *   <cache>/scripts/index.json                { "version", "scriptSet", "packages", "maps" }
 * The full converter copies them on every run; the custom content pass at startup (ArenaConvUserContent) copies them
 * into caches converted before (stage "Updating script packages") when NeedsUpdate() says so and an install is there.
 * Custom packages stay in the UserContent folder. Nothing of it is shipped (it is the player's own cache).
 */
namespace ArenaConvScripts
{
	/** <cache>/scripts */
	OPENUT2K4_API FString GetDir(const FString& CacheDir);
	/** Resolve an installed System file, including mixed-case names on Linux. */
	OPENUT2K4_API FString SystemFile(const FString& GameDir, const FString& File);
	/** Order case variants from one directory identically in the converter and live loader. */
	bool PreferScript(const FString& Candidate, const FString& Current);
	/** Content-only imports can omit the script runtime. */
	OPENUT2K4_API bool CanRefresh(const FString& InstallDir);
	/** A missing, incomplete or older script set can be recopied from the installation. */
	OPENUT2K4_API bool NeedsUpdate(const FString& CacheDir, const FString& InstallDir);
	/** Choose a single script source for the runtime and network version negotiation. */
	OPENUT2K4_API FString ResolveGameDir(const FString& CacheDir, const FString& InstallDir);
	/** True when <cache>/scripts has Core and Engine and no interrupted refresh. */
	OPENUT2K4_API bool HasScripts(const FString& CacheDir);
	/** Refreshes the script set and publishes its index only after the copy completes. */
	OPENUT2K4_API bool CopyAll(const FString& InstallDir, const FString& CacheDir, const TAtomic<bool>* Cancel = nullptr);
}
