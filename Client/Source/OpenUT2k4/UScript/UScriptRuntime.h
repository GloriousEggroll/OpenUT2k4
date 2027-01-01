#pragma once

#include "CoreMinimal.h"
#include "UScriptCore.h"

class FConvPackage;
class FConvPackageManager;
struct FConvReader;

/** Loads one package's script objects (UE2 ULinkerLoad). */
class FUSLinker final : public FUSObject
{
public:
	FUSLinker(FUSRuntime* InRuntime, FConvPackage* InPkg);

	FUSRuntime* Runtime = nullptr;
	FConvPackage* Pkg = nullptr;
	FName PackageName;
	FUSObject* PackageObject = nullptr;
	/** Package name table as FNames. */
	TArray<FName> Names;

	/** Object for a compact package index (>0 export, <0 import). Creates shells; loads field bodies when bLoad. */
	FUSObject* IndexToObject(int32 PackageIndex, bool bLoad = false);
	/** ULinker::Serialize retains the package root and the loaders supplying its imports. */
	bool ReferencesObject(const FUSObject* Target) const;
	/** Inspect serialized object operands without loading additional packages or executing script. */
	bool ScriptReferences(const FUSStruct* Owner, const FUSObject* Target) const;
	FUSObject* GetExport(int32 Ei, bool bLoad = false);
	FUSObject* GetImport(int32 Ii);
	/** Loads a field's body (class, struct, function, state, property, enum, const). */
	bool LoadField(FUSField* Field);
	/** Export index of a top-level class by name, or INDEX_NONE. */
	int32 FindClassExport(FName ClassName) const;
	/** A C++-only class of this package, absent from its script exports. */
	FUSClass* FindNativeClass(FName ClassName);
	/** Finish the native Core class defaults and build the process-wide System instance. */
	void InitCoreClasses();
	/** Export by relative path ("Group.Name") and class name. */
	int32 FindExport(const FString& RelPath, const FString& ClassName) const;
	/** DynamicLoadObject searches the top package by leaf name, including objects inside groups. */
	int32 FindDynamicExport(FName Leaf, FUSClass* RequiredClass);
	FName NameAt(int32 I) const { return Names.IsValidIndex(I) ? Names[I] : FName(); }
	int32 NumExports() const { return Exports.Num(); }
	/** Every class of it that is loaded by now. */
	void VisitLoadedClasses(TFunctionRef<void(FUSClass*)> Visit) const;
	/** True for exports that are top-level classes. */
	bool IsTopLevelClass(int32 Ei) const;
	/** Class object of an export (null for classes themselves or non-script classes). */
	FUSClass* GetExportClass(int32 Ei);
	FString GetExportName(int32 Ei) const;
	/** Makes references to export Ei resolve to Obj (map actors instantiated in a script world). */
	void SetExportObject(int32 Ei, FUSObject* Obj);
	void DetachExportObject(const FUSObject* Obj);
	/** Reads the export's saved properties (map actors) into an instance of its class. */
	bool LoadInstanceProperties(int32 Ei, FUSObject* Obj, const TMap<int32, FUSObject*>* WorldExports = nullptr);
	/** The default values a class sets itself, once more as its package has them (without ini files), over those in Data. */
	bool ReadOwnDefaults(const FUSClass* C, uint8* Data);

	/** Errors while loading (for diagnostics / CanRun). */
	TArray<FString> Errors;

private:
	FUSObject* CreateExport(int32 Ei);
	bool LoadStruct(FUSStruct* Struct, FConvReader& R);
	bool LoadProperty(FUSProperty* Prop);
	bool LoadClassBody(FUSClass* C);
	void CreateDefaultObject(FUSClass* C);
	void RegisterInputFields(FUSClass* Input);
	bool SerializeScript(FConvReader& R, FUSStruct* Owner, int32 ScriptSize);
	bool SerializeExpr(FConvReader& R, TArray<uint8>& Out, int32 Depth);
	bool LinkStruct(FUSStruct* Struct);
	TArray<FUSObject*> Exports;
	TArray<FUSObject*> Imports;
	TArray<bool> ImportResolved;
	TSet<FUSLinker*> SourceLinkers;
	TMultiMap<FName, int32> ExportsByName;
};

/** One resolved file per virtual leaf for DIR, every search path match for AllPackageFiles. */
struct FUSGameFiles
{
	TMap<FString, FString> ByLeaf;
	void MountInstall(const TArray<FString>& Matches, const TMap<FString, FString>& Resolved);
	void AddFile(const FString& Path);
	TArray<FString> Names(const FString& FileExt, const FString& Prefix) const;
private:
	TArray<FString> SearchLeaves;
};

/**
 * Process-wide UScript runtime: package/class cache, name and reference tables, native bindings.
 * Packages come from the player's UT2004 install (and UserContent); nothing is shipped.
 */
class FUSRuntime
{
public:
	static FUSRuntime& Get();
	~FUSRuntime();

	/** Opens the package search paths of a UT2004 install. Safe to call again (no-op when initialised). */
	bool Initialize(const FString& InGameDir, const FString& Install, FString& OutError);
	bool IsInitialized() const { return Packages != nullptr; }
	/** Extra package files (UserContent): "<Name>.int" files are used for localization. */
	void AddPackageFiles(const TArray<FString>& Files);
	const FString& GetGameDir() const { return GameDir; }
	/** Native iterator semantics of the mounted game packages. */
	bool PreservesAllObjectsOutput() const { return bPreserveAllObjectsOutput; }
	/** The original install when the runtime runs from the converted script cache. */
	const TArray<FString>& GetExtraFolders() const { return ExtraFolders; }

	/** Loads a package by name (no extension). Null when missing/unreadable (error in OutError). */
	FUSLinker* LoadPackage(FName PackageName, FString* OutError = nullptr);
	/** A package as it is on disk, for whoever reads the content in it (meshes). Null: there is none. */
	class FConvPackage* OpenContent(const FString& Package) const;
	/** Opens a package from a file path (maps, user packages). */
	FUSLinker* LoadPackageFile(const FString& Path, FString* OutError = nullptr);
	/** Mount the install's optional System/Packages.md5 as a UE2 package at game startup. */
	void LoadValidationPackage();
	FUSLinker* GetValidationPackage() const { return ValidationPackage; }
	/** "Package.Class" -> loaded class (null if missing / failed). */
	FUSClass* FindClass(const FString& PathName, FString* OutError = nullptr);
	/** "Package[.Group].Name" of any class, loading the package. */
	FUSObject* FindObject(const FString& PathName, FUSClass* RequiredClass = nullptr);
	/** Finds an already-loaded class by short name (any package). */
	FUSClass* FindLoadedClass(FName ClassName) const;

	// ---- tables used by bytecode ----
	int32 AddName(FName Name);
	FName GetName(int32 Index) const { return Names.IsValidIndex(Index) ? Names[Index] : FName(); }
	int32 AddRef(FUSLinker* Linker, int32 PackageIndex);
	int32 AddRefObject(FUSObject* Obj);
	FUSObject* ResolveRef(int32 Index);

	// ---- intrinsic classes ----
	FUSClass* GetIntrinsicClass(FName ClassName);
	FUSClass* ObjectClass() const { return CoreObject; }
	/** Engine classes (null until Engine is loaded). */
	FUSClass* ActorClass = nullptr;
	FUSClass* PawnClass = nullptr;
	FUSClass* ControllerClass = nullptr;
	/** Native Engine.Input fields are laid out using the installed EInputKey enum. */
	FUSEnum* InputKeys = nullptr;
	TArray<FUSProperty*> BindingProperties;

	/** Placeholder for a non-script object (texture, sound, mesh ...) by full path. */
	FUSObject* GetPlaceholder(const FString& PathName, FUSClass* ObjClass);
	/**
	 * Gives a placeholder whose class is a script class with properties (Engine.Texture, Shader ...) property memory from
	 * its class defaults, once, then lets PlaceholderInit fill what the game knows about the object (a texture's USize /
	 * VSize from the content cache). Called the first time script reads a variable of the placeholder.
	 */
	bool MaterializePlaceholder(FUSObject* Obj);
	/**
	 * Set by the game (Net/UE2NetScriptHUD): true when a content object (texture, font, sound ... "Pkg.Group.Name" of
	 * that UE2 class) exists in the player's content, so DynamicLoadObject / FindObject give its placeholder without
	 * opening the content package.
	 */
	TFunction<bool(const FString&, const FString&)> ContentObjectExists;
	/** Set by the game (Net/UE2NetScriptHUD): fills a materialized placeholder's values. */
	TFunction<void(FUSObject*)> PlaceholderInit;
	/** The package object (outermost) for a name. */
	FUSObject* GetPackageObject(FName PackageName);
	/** The outer of unowned objects, called "Package" by the 3374 runtime. */
	FUSObject* GetTransientPackage() { return GetPackageObject(TEXT("Package")); }
	/** Resolve a package used by a content reference, opening its export table when available. */
	FUSObject* GetContentPackage(FName PackageName);

	// ---- natives ----
	/** Declaration of native function by index (for missing natives / inference). */
	FUSFunction* NativeDecls[4096] = {};
	/** Records a native that is declared but not implemented ("Class.Function"). */
	void NoteMissingNative(FUSFunction* Function);
	const TSet<FString>& GetMissingNatives() const { return MissingNatives; }
	/** Missing natives per package name (lower case). */
	TMap<FString, TSet<FString>> MissingNativesByPackage;

	/** Registers a metadata object (owned by the runtime). */
	void AddMetadata(FUSObject* Obj);
	/** Complete referenced fields in the given packages. The cursor belongs to one load session. */
	void FinishLoadingFields(const TSet<FName>& PackageNames, int32& NextMetadata);
	/** Shared objects (including System0 and LinkerLoad instances) occupy names in a world too. */
	bool HasMetadataName(const FUSObject* Outer, FName Name) const;
	/** Loaded fields, classes, packages and shared objects. Script calls can append entries. */
	const TArray<FUSObject*>& GetMetadata() const { return Metadata; }

	/** All loaded linkers by lower-case package name. */
	TMap<FName, FUSLinker*> Linkers;
	/** Loaded linkers in package-open order, matching UE2's global loader list ordering. */
	const TArray<FUSLinker*>& GetLoadedLinkers() const { return OwnedLinkers; }
	/** UE2 cache.ini view of the mounted cache, in load order. */
	bool GetCacheEntry(int32 Index, FString& Guid, FString& Filename) const;
	/** Resolves a bare package name through UT2004.ini package paths. */
	FString FindPackageFile(const FString& PackageName) const;
	/** Filename under the UE2 search paths, relative to the virtual System directory. */
	static FString GamePackagePath(const FString& Filename);
	/** The Unix file manager resolves directory and file paths exactly. */
	static constexpr ESearchCase::Type FilePathCase = PLATFORM_LINUX ? ESearchCase::CaseSensitive : ESearchCase::IgnoreCase;
	/** Supported UE2 content extensions and their public filenames, without host paths. */
	static bool IsGamePackage(const FString& Filename);
	TArray<FString> GetPackageFilenames(const FString& GameFolder, const FString& Pattern) const;
	/** Snapshot the mounted game package names for Object.AllPackageFiles. */
	TArray<FString> GetPackageNames(const FString& FileExt, const FString& Prefix) const { return GameFiles.Names(FileExt, Prefix); }

	void NoteConfigFile(const FUSClass& Class);
	enum class EConfigSource { Combined, System, User, Defaults };
	/**
	 * Combined lookups check script overrides and both game ini files. ini: and usr: select a single source. Defaults: the files
	 * the game came with (Default.ini, DefUser.ini).
	 */
	bool GetConfigValue(const FString& Section, const FString& Key, TArray<FString>& OutValues,
		EConfigSource Source = EConfigSource::Combined);
	/** The ini section of a class's config property: the class's own, a globalconfig one's that of the class declaring it. */
	static FString GetConfigSection(const FUSClass* Class, const FUSProperty* P);
	/** A config property's value from the ini files into an object's values (Data). False: it has none there. */
	bool ImportConfig(const FUSProperty* P, const FString& Section, uint8* Data, EConfigSource Source = EConfigSource::Combined);
	/** Resolve UE2 ini:Section.Key and usr:Section.Key references to game object names only. */
	FString ResolveObjectName(const FString& Name);
	/**
	 * Object.SaveConfig / StaticSaveConfig: the config properties of Obj (or of the class defaults, Obj null) into our own
	 * per-user ini (<Saved>/UE2Config/User.ini, sections as UT2004's: the class path, globalconfig ones under the declaring
	 * class). The player's UT2004 install is never written. The class's own defaults become what was saved; those of a globalconfig
	 * property also in the class that declares it and in all that are derived from that one (measured).
	 */
	void SaveConfig(FUSClass* Class, const uint8* Data);
	/**
	 * Object.ResetConfig and StaticClearConfig (measured): the class's config values, or the one of that name, are again what they
	 * were before anything was saved: what the ini files the game came with have, else what is compiled into the package.
	 */
	void ResetConfig(FUSClass* Class, const FString& Name = FString());
	/** Our per-user ini (where SaveConfig writes). */
	static FString UserConfigFile();
	/** One value of our per-user ini (a mod's key bind ...): set, or removed when Value is empty. */
	void SetUserConfigValue(const FString& Section, const FString& Key, const FString& Value);
	/** Every key of a section of our per-user ini (lower case keys). */
	TMap<FString, FString> GetUserConfigSection(const FString& Section);
	/**
	 * Set by the game (Net/UE2NetScriptHUD): PlayerController / Actor.ConsoleCommand of script (a mod's "set input F5
	 * MyMenu", "mutate ...", a menu's "get <class> <property>"). True when handled (Out: the command's result text).
	 */
	TFunction<bool(FUSObject*, const FString&, FString&)> ConsoleCommandHook;
	/** Localized string from System/<Package>.int. */
	bool GetLocalized(const FString& Package, const FString& Section, const FString& Key, FString& OutValue);
	/** What that section of System/<Package>.int says about a property (all its elements), if it does, into the values at Data. */
	void ImportLocalized(const FUSProperty* P, const FString& Package, const FString& Section, uint8* Data);

private:
	FUSRuntime() = default;
	void CreateIntrinsics();
	struct FIniFile { TMap<FString, TMap<FString, TArray<FString>>> Sections; bool bLoaded = false; };
	FIniFile* LoadIni(const FString& Path);
	void WriteUserConfig(FIniFile* F);
	/** Values of globalconfig properties (from Data) into every loaded class that has them. */
	void ShareConfig(TConstArrayView<FUSProperty*> Properties, const uint8* Data);

	FString GameDir;
	bool bPreserveAllObjectsOutput = false;
	TArray<FString> ExtraFolders;
	/** Lower-case "<package>.int" -> file. */
	TMap<FString, FString> ExtraIntFiles;
	FUSGameFiles GameFiles;
	FConvPackageManager* Packages = nullptr;
	TArray<FName> Names;
	TMap<FName, int32> NameLookup;
	struct FRef
	{
		FUSObject* Obj = nullptr;
		FUSLinker* Linker = nullptr;
		int32 Index = 0;
	};
	TArray<FRef> Refs;
	TMap<FUSObject*, int32> RefLookup;
	TMap<FName, FUSClass*> Intrinsics;
	FUSClass* CoreObject = nullptr;
	TMap<FString, FUSObject*> Placeholders;
	TMap<FName, FUSObject*> PackageObjects;
	TArray<FUSObject*> Metadata;
	TMultiMap<FName, const FUSObject*> SharedNames;
	TArray<FUSLinker*> OwnedLinkers;
	TArray<TPair<FString, FString>> CachedFiles;
	FUSLinker* ValidationPackage = nullptr;
	TSet<FString> MissingNatives;
	TMap<FString, FIniFile> IniFiles;
	/** Sections ("mymod.mymutator") of classes whose settings are in a file of their own, and that file's name. */
	TMap<FString, FName> OwnConfigFiles;
	friend class FUSLinker;
};
