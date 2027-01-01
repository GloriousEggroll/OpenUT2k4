// UScript package loading: script classes, functions, states, properties, bytecode and defaultproperties
// from UE2.5 packages (see Docs/UnrealScript.md for the verified format).

#include "UScriptRuntime.h"
#if OPENUT2K4_USCRIPT_ENABLED
#include "../ArenaContent.h"
#include "../ArenaRuntimeAudio.h"
#include "../Convert/ArenaConvArchive.h"
#include "../Convert/ArenaConvPackage.h"
#include "../Convert/ArenaConvScripts.h"
#include "../Net/UE2NetDownload.h"
#include "../Net/UE2NetPackageMap.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY(LogUScript);

namespace
{
	// Only these package types are mounted for the script VM. Host configuration, saved
	// games and arbitrary files in a user-supplied mod directory stay outside this view.
	const TCHAR* const GameExtensions[] = { TEXT(".u"), TEXT(".ut2"), TEXT(".utx"), TEXT(".uax"), TEXT(".umx"), TEXT(".usx"), TEXT(".ukx") };

	enum class EFieldKind : uint8 { Other, Class, Function, State, Struct, Enum, Const, Property, TextBuffer };

	EFieldKind KindOfClassName(const FString& Cn)
	{
		if (Cn == TEXT("Class")) return EFieldKind::Class;
		if (Cn == TEXT("Function")) return EFieldKind::Function;
		if (Cn == TEXT("State")) return EFieldKind::State;
		if (Cn == TEXT("Struct")) return EFieldKind::Struct;
		if (Cn == TEXT("Enum")) return EFieldKind::Enum;
		if (Cn == TEXT("Const")) return EFieldKind::Const;
		if (Cn == TEXT("TextBuffer")) return EFieldKind::TextBuffer;
		if (Cn.EndsWith(TEXT("Property"))) return EFieldKind::Property;
		return EFieldKind::Other;
	}

	EUSType TypeOfPropertyClass(const FString& Cn)
	{
		if (Cn == TEXT("ByteProperty")) return EUSType::Byte;
		if (Cn == TEXT("IntProperty")) return EUSType::Int;
		if (Cn == TEXT("BoolProperty")) return EUSType::Bool;
		if (Cn == TEXT("FloatProperty")) return EUSType::Float;
		if (Cn == TEXT("ObjectProperty")) return EUSType::Object;
		if (Cn == TEXT("ClassProperty")) return EUSType::Class;
		if (Cn == TEXT("NameProperty")) return EUSType::Name;
		if (Cn == TEXT("StrProperty")) return EUSType::Str;
		if (Cn == TEXT("StructProperty")) return EUSType::Struct;
		if (Cn == TEXT("ArrayProperty")) return EUSType::Array;
		if (Cn == TEXT("DelegateProperty")) return EUSType::Delegate;
		if (Cn == TEXT("PointerProperty")) return EUSType::Pointer;
		return EUSType::None;
	}

	/** Structs stored as raw binary in tagged properties (UE2 "immutable" natives). */
	bool IsBinaryStructName(FName N)
	{
		static const FName Names[] = { TEXT("Vector"), TEXT("Rotator"), TEXT("Color"), TEXT("Plane"), TEXT("Sphere"), TEXT("Quat"),
			TEXT("Scale"), TEXT("Box"), TEXT("Coords"), TEXT("Range"), TEXT("RangeVector"), TEXT("Guid"), TEXT("Vector2D"),
			TEXT("IntPoint"), TEXT("ADrop") };
		for (const FName& X : Names)
		{
			if (X == N)
			{
				return true;
			}
		}
		return false;
	}

	/** Size of a struct in UE2 binary serialisation (only valid for flat numeric structs). */
	int32 BinaryStructSize(const FUSStruct* S)
	{
		int32 Size = 0;
		for (const FUSProperty* P : S->AllProps)
		{
			int32 E = 0;
			switch (P->Type)
			{
			case EUSType::Byte: E = 1; break;
			case EUSType::Int: case EUSType::Float: case EUSType::Bool: E = 4; break;
			case EUSType::Struct: E = P->Struct ? BinaryStructSize(P->Struct) : -1; break;
			default: E = -1; break;
			}
			if (E < 0)
			{
				return -1;
			}
			Size += E * P->ArrayDim;
		}
		return Size;
	}

	void AppendU32(TArray<uint8>& Out, uint32 V) { Out.Append(reinterpret_cast<const uint8*>(&V), 4); }
	void AppendU16(TArray<uint8>& Out, uint16 V) { Out.Append(reinterpret_cast<const uint8*>(&V), 2); }

	/** Skips a tagged property list (object headers of non-class exports). */
	bool SkipTaggedProps(FConvReader& R, const FUSLinker* L)
	{
		for (int32 Guard = 0; Guard < 100000 && !R.bError; ++Guard)
		{
			const FName N = L->NameAt(R.Index());
			if (R.bError)
			{
				return false;
			}
			if (N == NAME_None)
			{
				return true;
			}
			const uint8 Info = R.U8();
			const int32 Type = Info & 0x0F;
			const int32 SizeCode = (Info >> 4) & 7;
			if (Type == 10)
			{
				R.Index();
			}
			int32 Size = 0;
			switch (SizeCode)
			{
			case 0: Size = 1; break;
			case 1: Size = 2; break;
			case 2: Size = 4; break;
			case 3: Size = 12; break;
			case 4: Size = 16; break;
			case 5: Size = R.U8(); break;
			case 6: Size = R.U16(); break;
			default: Size = R.I32(); break;
			}
			if ((Info & 0x80) && Type != 3)
			{
				const uint8 B = R.U8();
				if (B & 0x80)
				{
					R.Skip((B & 0x40) ? 3 : 1);
				}
			}
			if (Type != 3)
			{
				R.Skip(Size);
			}
		}
		return !R.bError;
	}
}

// =============================================================================================
// FUSLinker
// =============================================================================================

FUSLinker::FUSLinker(FUSRuntime* InRuntime, FConvPackage* InPkg)
	: Runtime(InRuntime), Pkg(InPkg)
{
	PackageName = FName(*InPkg->Name);
	Names.Reserve(InPkg->Names.Num());
	for (const FString& N : InPkg->Names)
	{
		Names.Add(FName(*N));
	}
	Exports.SetNumZeroed(InPkg->Exports.Num());
	Imports.SetNumZeroed(InPkg->Imports.Num());
	ImportResolved.SetNumZeroed(InPkg->Imports.Num());
	PackageObject = Runtime->GetPackageObject(PackageName);
	Class = Runtime->GetIntrinsicClass(TEXT("LinkerLoad"));
	Outer = Runtime->GetTransientPackage();
	Name = FName(*FString::Printf(TEXT("LinkerLoad%d"), Runtime->GetLoadedLinkers().Num()));
	Flags = USF_Linker;
	ObjectFlags = USFlags::RF_Transient;
	Runtime->AddMetadata(this);
	// Keep a stable load-order cache index for Actor.GetCacheEntry. Only
	// mounted packages under this client's cache root can contribute, and
	// the filename must agree with the GUID in the bytes actually opened.
	if (FUSRuntime::IsGamePackage(InPkg->PathOnDisk))
	{
		const FString Path = FUSRuntime::GamePackagePath(InPkg->PathOnDisk);
		FUE2PackageHeader Header;
		if (Path.EndsWith(TEXT(".uxx")) && UE2ParsePackageHeader(InPkg->Buf(), InPkg->BufSize(), Header)
			&& Header.Guid.IsValid() && UE2GuidToString(Header.Guid) == FPaths::GetBaseFilename(Path))
		{
			const FString Guid = UE2GuidToString(Header.Guid);
			if (!Runtime->CachedFiles.ContainsByPredicate([&](const auto& Entry) { return Entry.Key == Guid; }))
			{
				Runtime->CachedFiles.Emplace(Guid, FPaths::GetCleanFilename(InPkg->PathOnDisk));
			}
		}
	}
}

bool FUSLinker::ReferencesObject(const FUSObject* Target) const
{
	if (PackageObject == Target) return true;
	if (Target->Flags & USF_Linker)
	{
		for (const FUSLinker* Source : SourceLinkers)
		{
			if (Source == Target) return true;
		}
	}
	return false;
}

FUSObject* FUSLinker::IndexToObject(int32 PackageIndex, bool bLoad)
{
	if (PackageIndex > 0)
	{
		return GetExport(PackageIndex - 1, bLoad);
	}
	if (PackageIndex < 0)
	{
		FUSObject* Obj = GetImport(-PackageIndex - 1);
		if (bLoad && Obj && (Obj->Flags & USF_Field))
		{
			FUSField* F = static_cast<FUSField*>(Obj);
			if (F->Linker)
			{
				F->Linker->LoadField(F);
			}
		}
		return Obj;
	}
	return nullptr;
}

FUSObject* FUSLinker::GetExport(int32 Ei, bool bLoad)
{
	if (!Exports.IsValidIndex(Ei))
	{
		return nullptr;
	}
	if (!Exports[Ei])
	{
		SetExportObject(Ei, CreateExport(Ei));
	}
	FUSObject* Obj = Exports[Ei];
	if (bLoad && Obj && (Obj->Flags & USF_Field))
	{
		LoadField(static_cast<FUSField*>(Obj));
	}
	return Obj;
}

FUSObject* FUSLinker::CreateExport(int32 Ei)
{
	const FConvExport& E = Pkg->Exports[Ei];
	const FString ClassName = E.ClassIndex == 0 ? FString(TEXT("Class")) : Pkg->RefName(E.ClassIndex);
	const EFieldKind Kind = KindOfClassName(ClassName);
	FUSObject* Obj = nullptr;
	switch (Kind)
	{
	case EFieldKind::Class: Obj = new FUSClass(); break;
	case EFieldKind::Function: Obj = new FUSFunction(); break;
	case EFieldKind::State: Obj = new FUSState(); break;
	case EFieldKind::Struct: Obj = new FUSStruct(); break;
	case EFieldKind::Enum: Obj = new FUSEnum(); break;
	case EFieldKind::Const: Obj = new FUSConst(); break;
	case EFieldKind::Property:
	{
		FUSProperty* P = new FUSProperty();
		P->Type = TypeOfPropertyClass(ClassName);
		Obj = P;
		break;
	}
	default: break;
	}
	if (!Obj)
	{
		// Non-script object (texture, sound, level actor ...): a placeholder shared by path.
		FUSClass* ObjClass = nullptr;
		if (Kind != EFieldKind::TextBuffer && E.ClassIndex != 0)
		{
			ObjClass = static_cast<FUSClass*>(IndexToObject(E.ClassIndex));
			if (ObjClass && !(ObjClass->Flags & USF_Field))
			{
				ObjClass = nullptr;
			}
		}
		FUSObject* P = Runtime->GetPlaceholder(Pkg->ExportPath(Ei), ObjClass ? ObjClass : Runtime->GetIntrinsicClass(*ClassName));
		P->ObjectFlags = E.Flags & USFlags::RF_LoadMask;
		P->InitIdentityFields();
		return P;
	}
	Obj->Name = FName(*E.Name);
	Obj->Flags |= USF_Field;
	Obj->ObjectFlags = (E.Flags & USFlags::RF_LoadMask) | USFlags::RF_NeedLoad | USFlags::RF_NeedPostLoad;
	Obj->Class = Runtime->GetIntrinsicClass(*ClassName);
	FUSField* F = static_cast<FUSField*>(Obj);
	SetExportObject(Ei, F); // before resolving the outer (cycles)
	Obj->Outer = E.PackageIndex != 0 ? IndexToObject(E.PackageIndex) : PackageObject;
	Runtime->AddMetadata(Obj);
	return Obj;
}

FUSObject* FUSLinker::GetImport(int32 Ii)
{
	if (!Imports.IsValidIndex(Ii))
	{
		return nullptr;
	}
	if (ImportResolved[Ii])
	{
		return Imports[Ii];
	}
	ImportResolved[Ii] = true;
	const FConvImport& Im = Pkg->Imports[Ii];
	if (Im.PackageIndex == 0)
	{
		Imports[Ii] = Runtime->GetContentPackage(FName(*Im.Name));
		if (FUSLinker* L = Runtime->Linkers.FindRef(Imports[Ii]->Name)) SourceLinkers.Add(L);
		return Imports[Ii];
	}
	// outermost package and the path below it
	TArray<FString, TInlineAllocator<8>> Parts;
	int32 ImportIndex = -Ii - 1;
	FString Top;
	for (int32 Guard = 0; Guard < 64 && ImportIndex < 0; ++Guard)
	{
		const int32 ParentIndex = -(ImportIndex + 1);
		if (!Pkg->Imports.IsValidIndex(ParentIndex)) return nullptr;
		const FConvImport& X = Pkg->Imports[ParentIndex];
		if (X.PackageIndex == 0)
		{
			Top = X.Name;
			break;
		}
		Parts.Insert(X.Name, 0);
		ImportIndex = X.PackageIndex;
	}
	if (Top.IsEmpty()) return nullptr;
	const FString RelPath = FString::Join(Parts, TEXT("."));
	FUSObject* Result = nullptr;
	const EFieldKind Kind = KindOfClassName(Im.ClassName);
	const bool bScriptField = Kind != EFieldKind::Other && Kind != EFieldKind::TextBuffer;
	if (bScriptField)
	{
		FString Err;
		bool bPackageLoaded = false;
		if (FUSLinker* L = Runtime->LoadPackage(FName(*Top), &Err))
		{
			bPackageLoaded = true;
			const int32 Ei = L->FindExport(RelPath, Im.ClassName);
			if (Ei != INDEX_NONE)
			{
				Result = L->GetExport(Ei);
			}
			else if (Kind == EFieldKind::Class)
			{
				Result = L->FindNativeClass(FName(*RelPath));
			}
			if (Result) SourceLinkers.Add(L);
		}
		// classes without script (Core's, and C++-only classes such as Engine.Font or Engine.Viewport, which have no
		// export in their package) are intrinsic
		if (!Result && Kind == EFieldKind::Class && (bPackageLoaded || Top.Equals(TEXT("Core"), ESearchCase::IgnoreCase)))
		{
			Result = Runtime->GetIntrinsicClass(FName(*Im.Name));
		}
		if (!Result)
		{
			Errors.AddUnique(FString::Printf(TEXT("missing import %s %s.%s"), *Im.ClassName, *Top, *RelPath));
		}
	}
	else
	{
		// The renderer supplies the asset itself. Keep its real package, export flags and
		// import relationship available to the VM even when the visual uses converted data.
		FUSClass* ObjClass = nullptr;
		if (Kind != EFieldKind::TextBuffer)
		{
			ObjClass = Runtime->FindClass(Im.ClassPackage + TEXT(".") + Im.ClassName);
			if (!ObjClass)
			{
				ObjClass = Runtime->GetIntrinsicClass(FName(*Im.ClassName));
			}
		}
		if (Im.ClassName == TEXT("Package"))
		{
			ObjClass = Runtime->GetIntrinsicClass(TEXT("Package"));
		}
		Result = Runtime->GetPlaceholder(Top + TEXT(".") + RelPath, ObjClass);
		if (FUSLinker* L = Runtime->Linkers.FindRef(FName(*Top)))
		{
			const int32 Ei = L->FindExport(RelPath, Im.ClassName);
			if (Ei != INDEX_NONE)
			{
				SourceLinkers.Add(L);
				if (!L->Exports[Ei])
				{
					Result->ObjectFlags = L->Pkg->Exports[Ei].Flags & USFlags::RF_LoadMask;
					Result->InitIdentityFields();
					L->SetExportObject(Ei, Result);
				}
			}
		}
	}
	Imports[Ii] = Result;
	return Result;
}

int32 FUSLinker::FindExport(const FString& RelPath, const FString& ClassName) const
{
	const int32 Ei = Pkg->FindExport(RelPath, ClassName);
	if (Ei < 0)
	{
		return INDEX_NONE;
	}
	const FString Cn = Pkg->Exports[Ei].ClassIndex == 0 ? FString(TEXT("Class")) : Pkg->RefName(Pkg->Exports[Ei].ClassIndex);
	if (!ClassName.IsEmpty() && !Cn.Equals(ClassName, ESearchCase::IgnoreCase))
	{
		return INDEX_NONE;
	}
	return Ei;
}

int32 FUSLinker::FindDynamicExport(FName Leaf, FUSClass* RequiredClass)
{
	if (Leaf.IsNone() || !RequiredClass) return INDEX_NONE;
	if (ExportsByName.IsEmpty())
	{
		ExportsByName.Reserve(Pkg->Exports.Num());
		for (int32 I = 0; I < Pkg->Exports.Num(); ++I)
		{
			ExportsByName.Add(FName(*Pkg->Exports[I].Name), I);
		}
	}
	// UE2 checks exact classes in the export hash first. Its subclass
	// fallback walks the original export table in file order.
	TArray<int32, TInlineAllocator<4>> Candidates;
	ExportsByName.MultiFind(Leaf, Candidates, true);
	for (int32 I = Candidates.Num() - 1; I >= 0; --I)
	{
		const int32 Ei = Candidates[I];
		if (FName(*Pkg->ExportClassName(Ei)) == RequiredClass->Name && GetExportClass(Ei) == RequiredClass)
		{
			return Ei;
		}
	}
	for (int32 Ei : Candidates)
	{
		if (FUSClass* C = GetExportClass(Ei); C && C->IsChildOf(RequiredClass)) return Ei;
	}
	return INDEX_NONE;
}

bool FUSLinker::IsTopLevelClass(int32 Ei) const
{
	return Pkg->Exports.IsValidIndex(Ei) && Pkg->Exports[Ei].ClassIndex == 0 && Pkg->Exports[Ei].PackageIndex == 0 && Pkg->Exports[Ei].Size > 0;
}

int32 FUSLinker::FindClassExport(FName ClassName) const
{
	return FindExport(ClassName.ToString(), TEXT("Class"));
}

FUSClass* FUSLinker::FindNativeClass(FName ClassName)
{
	if (PackageName == TEXT("Core"))
	{
		FUSClass* C = Runtime->Intrinsics.FindRef(ClassName);
		return C && C->Outer == PackageObject ? C : nullptr;
	}
	// These UE2 types have native class registrations and no script export.
	// C++ adapters implement their script-visible inheritance and references.
	struct FNativeType
	{
		FName Package, Name;
		const TCHAR* Parent;
		uint32 Flags;
	};
	constexpr uint32 NetworkFlags = USFlags::CLASS_Transient | USFlags::CLASS_Config;
	static const FNativeType Types[] = {
		{ TEXT("Engine"), TEXT("Client"), nullptr, USFlags::CLASS_Abstract },
		{ TEXT("Engine"), TEXT("Input"), TEXT("Core.Subsystem"), USFlags::CLASS_Transient | USFlags::CLASS_Config },
		{ TEXT("Engine"), TEXT("Viewport"), TEXT("Engine.Player"), USFlags::CLASS_Abstract },
		{ TEXT("Engine"), TEXT("LevelBase"), nullptr, USFlags::CLASS_Abstract },
		{ TEXT("Engine"), TEXT("Level"), TEXT("Engine.LevelBase"), 0 },
		// UE2 serializes these types as imports from Engine even though their
		// declarations are native. Preserve the package and inheritance when
		// the data for an instance is supplied by the content converter.
		{ TEXT("Engine"), TEXT("Primitive"), nullptr, 0 },
		{ TEXT("Engine"), TEXT("Mesh"), TEXT("Engine.Primitive"), 0 },
		{ TEXT("Engine"), TEXT("LodMesh"), TEXT("Engine.Mesh"), USFlags::CLASS_SafeReplace },
		{ TEXT("Engine"), TEXT("SkeletalMesh"), TEXT("Engine.LodMesh"), USFlags::CLASS_SafeReplace },
		{ TEXT("Engine"), TEXT("VertMesh"), TEXT("Engine.LodMesh"), 0 },
		{ TEXT("Engine"), TEXT("MeshInstance"), TEXT("Engine.Primitive"), 0 },
		{ TEXT("Engine"), TEXT("LodMeshInstance"), TEXT("Engine.MeshInstance"), USFlags::CLASS_Transient },
		{ TEXT("Engine"), TEXT("SkeletalMeshInstance"), TEXT("Engine.LodMeshInstance"), USFlags::CLASS_Transient },
		{ TEXT("Engine"), TEXT("VertMeshInstance"), TEXT("Engine.LodMeshInstance"), USFlags::CLASS_Transient },
		{ TEXT("Engine"), TEXT("MeshAnimation"), nullptr, USFlags::CLASS_SafeReplace },
		{ TEXT("Engine"), TEXT("StaticMesh"), TEXT("Engine.Primitive"), USFlags::CLASS_SafeReplace | USFlags::CLASS_CollapseCategories },
		{ TEXT("Engine"), TEXT("StaticMeshInstance"), nullptr, 0 },
		{ TEXT("Engine"), TEXT("Model"), TEXT("Engine.Primitive"), 0 },
		{ TEXT("Engine"), TEXT("ConvexVolume"), TEXT("Engine.Primitive"), 0 },
		{ TEXT("Engine"), TEXT("FluidSurfacePrimitive"), TEXT("Engine.Primitive"), 0 },
		{ TEXT("Engine"), TEXT("TerrainPrimitive"), TEXT("Engine.Primitive"), 0 },
		{ TEXT("Engine"), TEXT("TerrainSector"), nullptr, 0 },
		{ TEXT("Engine"), TEXT("KMeshProps"), nullptr, 0 },
		{ TEXT("Engine"), TEXT("Polys"), nullptr, USFlags::CLASS_RuntimeStatic },
		{ TEXT("Engine"), TEXT("Font"), nullptr, 0 },
		{ TEXT("Engine"), TEXT("RenderResource"), nullptr, USFlags::CLASS_Abstract },
		{ TEXT("Engine"), TEXT("VertexStreamBase"), TEXT("Engine.RenderResource"), USFlags::CLASS_Abstract },
		{ TEXT("Engine"), TEXT("VertexBuffer"), TEXT("Engine.VertexStreamBase"), 0 },
		{ TEXT("Engine"), TEXT("IndexBuffer"), TEXT("Engine.RenderResource"), 0 },
		{ TEXT("Engine"), TEXT("AudioSubsystem"), TEXT("Core.Subsystem"), USFlags::CLASS_Config },
		{ TEXT("Engine"), TEXT("RenderDevice"), TEXT("Core.Subsystem"), USFlags::CLASS_Abstract | USFlags::CLASS_Config },
		{ TEXT("Engine"), TEXT("PendingLevel"), nullptr, USFlags::CLASS_Abstract },
		{ TEXT("Engine"), TEXT("PackageCheckInfo"), nullptr, 0 },
		{ TEXT("Engine"), TEXT("NetDriver"), TEXT("Core.Subsystem"), NetworkFlags | USFlags::CLASS_Abstract },
		{ TEXT("Engine"), TEXT("NetConnection"), TEXT("Engine.Player"), NetworkFlags | USFlags::CLASS_Abstract },
		{ TEXT("Engine"), TEXT("PackageMapLevel"), TEXT("Core.PackageMap"), USFlags::CLASS_Transient },
		{ TEXT("IpDrv"), TEXT("TcpNetDriver"), TEXT("Engine.NetDriver"), NetworkFlags },
		{ TEXT("IpDrv"), TEXT("TcpipConnection"), TEXT("Engine.NetConnection"), NetworkFlags },
	};
	const FNativeType* Type = nullptr;
	for (const FNativeType& Entry : Types)
	{
		if (Entry.Package == PackageName && Entry.Name == ClassName) { Type = &Entry; break; }
	}
	if (!Type) return nullptr;

	// Imports, casts and lookups by path must share a single class. UViewport
	// is a UPlayer within UClient, and ULevel derives from ULevelBase.
	FUSClass* C = Runtime->GetIntrinsicClass(ClassName);
	if (C->DefaultObject)
	{
		return C;
	}
	const bool bViewport = ClassName == TEXT("Viewport");
	FUSClass* Parent = Type->Parent ? Runtime->FindClass(Type->Parent) : Runtime->ObjectClass();
	if (!Parent || !Parent->IsLoaded())
	{
		return nullptr;
	}
	C->Outer = PackageObject;
	C->SuperField = Parent;
	C->ClassWithin = bViewport ? Runtime->FindClass(TEXT("Engine.Client")) : Runtime->ObjectClass();
	C->ClassFlags = Type->Flags;
	C->FuncMap = Parent->FuncMap;
	C->StateMap = Parent->StateMap;
	if (ClassName == TEXT("Input")) RegisterInputFields(C);
	LinkStruct(C);
	C->Defaults.SetNumZeroed(C->PropertiesSize);
	Parent->CopyValue(C->Defaults.GetData(), Parent->Defaults.GetData());
	CreateDefaultObject(C);
	return C;
}

// Engine-native classes register their own fields instead of loading them from script exports.
static FUSProperty* AddNativeField(FUSRuntime& RT, FUSStruct* Owner, FName Name, EUSType Type, FName Kind, int32 Size, FUSProperty* Container = nullptr)
{
	FUSProperty* P = new FUSProperty();
	P->Name = Name;
	P->Class = RT.GetIntrinsicClass(Kind);
	P->Flags = USF_Field | USF_Loaded | USF_Intrinsic;
	P->ObjectFlags = USFlags::RF_Public;
	P->PropertyFlags = USFlags::CPF_Const;
	P->Type = Type;
	P->ElementSize = Size;
	if (Container)
	{
		P->Outer = Container;
		Container->Inner = P;
	}
	else
	{
		P->Outer = Owner;
		P->Next = Owner->Children;
		Owner->Children = P;
	}
	RT.AddMetadata(P);
	return P;
}

void FUSLinker::RegisterInputFields(FUSClass* Input)
{
	// UInput::StaticInitInput registers these at runtime. Our input system
	// owns the bindings. Do not import commands from another engine's INI.
	FUSObject* Keys = Runtime->FindObject(TEXT("Engine.Interactions.EInputKey"));
	if (!Keys || !(Keys->Flags & USF_Field) || !Keys->Class || Keys->Class->Name != TEXT("Enum")) return;
	Runtime->InputKeys = static_cast<FUSEnum*>(Keys);
	// Enhanced Input has no UE2 command aliases. Its legacy alias slots
	// therefore stay empty, with the original Alias/Command structure.
	FUSStruct* Alias = new FUSStruct();
	Alias->Name = TEXT("Alias");
	Alias->Class = Runtime->GetIntrinsicClass(TEXT("Struct"));
	Alias->Flags = USF_Field | USF_Loaded | USF_Intrinsic;
	Alias->Outer = Input;
	Alias->Next = Input->Children;
	Input->Children = Alias;
	Runtime->AddMetadata(Alias);
	// Field order matters: Core.Object.GetPropertyText renders a struct in declaration (chain) order, and
	// AddNativeField prepends to Owner->Children. Retail UT2004 declares this struct as { string Command; name Alias; },
	// so GetPropertyText must emit (Command="...",Alias=...) in that order. Mods that parse Engine.Input.Aliases
	// (e.g. AntiTCC's input monitor) depend on Command-first. Add Alias first, then Command, so the chain is
	// [Command -> Alias] and the rendered text matches retail.
	AddNativeField(*Runtime, Alias, TEXT("Alias"), EUSType::Name, TEXT("NameProperty"), sizeof(FName));
	AddNativeField(*Runtime, Alias, TEXT("Command"), EUSType::Str, TEXT("StrProperty"), sizeof(FString));
	LinkStruct(Alias);
	FUSProperty* Slots = AddNativeField(*Runtime, Input, TEXT("Aliases"), EUSType::Struct, TEXT("StructProperty"), Alias->PropertiesSize);
	Slots->Struct = Alias;
	Slots->ArrayDim = 40;

	const TArray<FName>& KeyNames = Runtime->InputKeys->Names;
	Runtime->BindingProperties.SetNumZeroed(FMath::Min(255, KeyNames.Num()));
	for (int32 I = 0; I < Runtime->BindingProperties.Num(); ++I)
	{
		if (KeyNames[I].IsNone()) continue;
		const FName Key(*KeyNames[I].ToString().RightChop(3)); // IK_ prefix
		Runtime->BindingProperties[I] = AddNativeField(*Runtime, Input, Key.IsNone() ? FName(TEXT("StrProperty0")) : Key,
			EUSType::Str, TEXT("StrProperty"), sizeof(FString));
	}
}

void FUSLinker::InitCoreClasses()
{
	// Native metadata classes have no class exports. Class contexts (C.static
	// and C.default) still need the inherited Object defaults and identity.
	FUSClass* Base = Runtime->ObjectClass();
	for (const auto& Pair : Runtime->Intrinsics)
	{
		FUSClass* Type = Pair.Value;
		if (Type->Outer != PackageObject || Type->DefaultObject || Type->Name == TEXT("System")
			|| Type->PropertiesSize != Base->PropertiesSize) continue;
		Type->ClassWithin = Base;
		Type->Defaults.SetNumZeroed(Type->PropertiesSize);
		Base->CopyValue(Type->Defaults.GetData(), Base->Defaults.GetData());
		CreateDefaultObject(Type);
	}

	// UE2 registers these fields in USystem::StaticConstructor rather than Core.u.
	FUSClass* Parent = Runtime->FindClass(TEXT("Core.Subsystem"));
	if (!Parent) return;
	FUSClass* C = Runtime->GetIntrinsicClass(TEXT("System"));
	C->SuperField = Parent;
	C->ClassWithin = Runtime->ObjectClass();
	C->ClassFlags = USFlags::CLASS_Config;
	C->FuncMap = Parent->FuncMap;
	C->StateMap = Parent->StateMap;
	FUSProperty* Paths = AddNativeField(*Runtime, C, TEXT("Paths"), EUSType::Array, TEXT("ArrayProperty"), sizeof(FUSScriptArray));
	AddNativeField(*Runtime, C, TEXT("StrProperty0"), EUSType::Str, TEXT("StrProperty"), sizeof(FString), Paths);
	FUSProperty* CachePath = AddNativeField(*Runtime, C, TEXT("CachePath"), EUSType::Str, TEXT("StrProperty"), sizeof(FString));
	// The VM mounts downloaded packages by GUID. Their physical files retain the
	// package names and original extensions needed by the content converter.
	FUSProperty* CacheExt = AddNativeField(*Runtime, C, TEXT("CacheExt"), EUSType::Str, TEXT("StrProperty"), sizeof(FString));
	AddNativeField(*Runtime, C, TEXT("PurgeCacheDays"), EUSType::Int, TEXT("IntProperty"), sizeof(int32));
	LinkStruct(C);
	C->Defaults.SetNumZeroed(C->PropertiesSize);
	Parent->CopyValue(C->Defaults.GetData(), Parent->Defaults.GetData());
	TArray<FString> Patterns;
	for (const TCHAR* Ext : GameExtensions)
	{
		Patterns.Add(FUSRuntime::GamePackagePath(FString(TEXT("*")) + Ext));
	}
	const FUSScriptArray Source{reinterpret_cast<uint8*>(Patterns.GetData()), Patterns.Num(), Patterns.Num()};
	Paths->CopySingle(C->Defaults.GetData() + Paths->Offset, &Source);
	*reinterpret_cast<FString*>(C->Defaults.GetData() + CachePath->Offset) = TEXT("../NetCache");
	*reinterpret_cast<FString*>(C->Defaults.GetData() + CacheExt->Offset) = TEXT(".uxx");
	CreateDefaultObject(C);

	FUSObject* System = new FUSObject();
	System->Name = TEXT("System0");
	System->Class = C;
	System->Outer = Runtime->GetTransientPackage();
	System->ObjectFlags = USFlags::RF_Transient;
	System->Data = static_cast<uint8*>(FMemory::Malloc(C->PropertiesSize, 16));
	FMemory::Memzero(System->Data, C->PropertiesSize);
	C->CopyValue(System->Data, C->Defaults.GetData());
	System->InitIdentityFields();
	Runtime->AddMetadata(System);
}

bool FUSLinker::LoadField(FUSField* Field)
{
	if (!Field)
	{
		return false;
	}
	if (Field->Flags & (USF_Loaded | USF_Loading | USF_Intrinsic))
	{
		return (Field->Flags & USF_LoadFailed) == 0;
	}
	if (Field->Linker != this)
	{
		return Field->Linker ? Field->Linker->LoadField(Field) : false;
	}
	Field->Flags |= USF_Loading;
	bool bOk = true;
	if (FUSClass* C = (Field->Class && Field->Class->Name == TEXT("Class")) ? static_cast<FUSClass*>(Field) : nullptr)
	{
		bOk = LoadClassBody(C);
	}
	else
	{
		const FName Cn = Field->Class ? Field->Class->Name : NAME_None;
		FConvReader R = Pkg->ExportReader(Field->ExportIndex);
		const FConvExport& E = Pkg->Exports[Field->ExportIndex];
		if (E.Flags & USFlags::RF_HasStack)
		{
			const int32 Node = R.Index();
			R.Index();
			R.U64();
			R.I32();
			if (Node != 0)
			{
				R.Index();
			}
		}
		bOk = SkipTaggedProps(R, this);
		if (bOk)
		{
			if (Cn == TEXT("Function") || Cn == TEXT("State") || Cn == TEXT("Struct"))
			{
				bOk = LoadStruct(static_cast<FUSStruct*>(Field), R);
			}
			else if (Cn == TEXT("Enum"))
			{
				FUSEnum* En = static_cast<FUSEnum*>(Field);
				En->SuperField = static_cast<FUSField*>(IndexToObject(R.Index()));
				En->Next = static_cast<FUSField*>(IndexToObject(R.Index()));
				const int32 N = R.Index();
				for (int32 i = 0; i < N && !R.bError; ++i)
				{
					En->Names.Add(NameAt(R.Index()));
				}
				bOk = !R.bError;
			}
			else if (Cn == TEXT("Const"))
			{
				FUSConst* Co = static_cast<FUSConst*>(Field);
				Co->SuperField = static_cast<FUSField*>(IndexToObject(R.Index()));
				Co->Next = static_cast<FUSField*>(IndexToObject(R.Index()));
				Co->Value = R.FString_();
				bOk = !R.bError;
			}
			else if (Field->Class && Field->Class->Name.ToString().EndsWith(TEXT("Property")))
			{
				// LoadProperty re-reads from the start
				bOk = LoadProperty(static_cast<FUSProperty*>(Field));
			}
		}
		if (R.bError)
		{
			bOk = false;
			Errors.Add(FString::Printf(TEXT("%s: %s"), *Field->GetPathName(), *R.Error));
		}
	}
	Field->Flags &= ~USF_Loading;
	Field->Flags |= USF_Loaded;
	if (!bOk)
	{
		Field->Flags |= USF_LoadFailed;
	}
	else
	{
		// The VM reads the body and finishes linking the field in the same call.
		Field->ObjectFlags &= ~(USFlags::RF_NeedLoad | USFlags::RF_NeedPostLoad);
		Field->ObjectFlags |= USFlags::RF_DebugSerialize | USFlags::RF_DebugPostLoad;
	}
	return bOk;
}

bool FUSLinker::LoadProperty(FUSProperty* P)
{
	FConvReader R = Pkg->ExportReader(P->ExportIndex);
	if (!SkipTaggedProps(R, this))
	{
		return false;
	}
	P->SuperField = static_cast<FUSField*>(IndexToObject(R.Index()));
	P->Next = static_cast<FUSField*>(IndexToObject(R.Index()));
	const uint32 Dim = R.U32();
	P->ArrayDim = FMath::Max<int32>(1, int32(Dim & 0xFFFF));
	P->PropertyFlags = R.U32();
	P->Category = NameAt(R.Index());
	if (P->PropertyFlags & USFlags::CPF_Net)
	{
		P->RepOffset = R.U16();
	}
	switch (P->Type)
	{
	case EUSType::Byte:
		P->Enum = static_cast<FUSEnum*>(IndexToObject(R.Index(), true));
		P->ElementSize = 1;
		break;
	case EUSType::Int: case EUSType::Float: case EUSType::Bool:
		P->ElementSize = 4;
		break;
	case EUSType::Object:
		P->PropertyClass = static_cast<FUSClass*>(IndexToObject(R.Index()));
		P->ElementSize = sizeof(FUSObject*);
		break;
	case EUSType::Class:
		P->PropertyClass = static_cast<FUSClass*>(IndexToObject(R.Index()));
		P->MetaClass = static_cast<FUSClass*>(IndexToObject(R.Index()));
		P->ElementSize = sizeof(FUSObject*);
		break;
	case EUSType::Name:
		P->ElementSize = sizeof(FName);
		break;
	case EUSType::Str:
		P->ElementSize = sizeof(FString);
		break;
	case EUSType::Pointer:
		P->ElementSize = sizeof(void*);
		break;
	case EUSType::Delegate:
		P->DelegateFunction = static_cast<FUSFunction*>(IndexToObject(R.Index()));
		P->ElementSize = sizeof(FUSDelegate);
		break;
	case EUSType::Array:
	{
		P->Inner = static_cast<FUSProperty*>(IndexToObject(R.Index(), true));
		P->ElementSize = sizeof(FUSScriptArray);
		if (!P->Inner || P->Inner->Type == EUSType::None || (P->Inner->Flags & USF_LoadFailed))
		{
			Errors.Add(FString::Printf(TEXT("%s: bad array inner"), *P->GetPathName()));
			return false;
		}
		break;
	}
	case EUSType::Struct:
	{
		FUSObject* S = IndexToObject(R.Index(), true);
		P->Struct = (S && (S->Flags & USF_Field)) ? static_cast<FUSStruct*>(S) : nullptr;
		if (!P->Struct || (P->Struct->Flags & USF_LoadFailed))
		{
			Errors.Add(FString::Printf(TEXT("%s: missing struct"), *P->GetPathName()));
			return false;
		}
		P->ElementSize = P->Struct->PropertiesSize;
		break;
	}
	default:
		Errors.Add(FString::Printf(TEXT("%s: unsupported property type %s"), *P->GetPathName(), *P->Class->GetName()));
		return false;
	}
	return !R.bError;
}

bool FUSLinker::LoadStruct(FUSStruct* S, FConvReader& R)
{
	const int32 SuperIdx = R.Index();
	const int32 NextIdx = R.Index();
	R.Index(); // ScriptText
	const int32 ChildIdx = R.Index();
	S->FriendlyName = NameAt(R.Index());
	R.I32(); // UE2.5 struct flags (0)
	S->Line = R.I32();
	R.I32(); // TextPos
	const int32 ScriptSize = R.I32();
	if (R.bError)
	{
		return false;
	}
	S->SuperField = static_cast<FUSField*>(IndexToObject(SuperIdx));
	S->Next = static_cast<FUSField*>(IndexToObject(NextIdx));
	S->Children = static_cast<FUSField*>(IndexToObject(ChildIdx));
	if (!SerializeScript(R, S, ScriptSize))
	{
		Errors.Add(FString::Printf(TEXT("%s: bad bytecode"), *S->GetPathName()));
		return false;
	}
	const FName Cn = S->Class->Name;
	if (Cn == TEXT("Function"))
	{
		FUSFunction* F = static_cast<FUSFunction*>(S);
		F->iNative = R.U16();
		F->OperPrecedence = R.U8();
		F->FunctionFlags = R.U32();
		if (F->FunctionFlags & USFlags::FUNC_Net)
		{
			F->RepOffset = R.U16();
		}
	}
	else if (Cn == TEXT("State") || Cn == TEXT("Class"))
	{
		FUSState* St = static_cast<FUSState*>(S);
		St->ProbeMask = R.U64();
		St->IgnoreMask = R.U64();
		St->LabelTableOffset = R.U16();
		St->StateFlags = R.U32();
	}
	if (R.bError)
	{
		return false;
	}
	// super first (layout), then the children
	if (S->SuperField && (S->SuperField->Flags & USF_Field))
	{
		if (Cn == TEXT("Class"))
		{
			static_cast<FUSClass*>(S->SuperField)->EnsureLoaded();
		}
		else if (S->SuperField->Linker)
		{
			S->SuperField->Linker->LoadField(S->SuperField);
		}
	}
	bool bOk = true;
	int32 Guard = 0;
	for (FUSField* C = S->Children; C && Guard < 100000; C = C->Next, ++Guard)
	{
		if (!(C->Flags & USF_Field))
		{
			break;
		}
		if (C->Linker && !C->Linker->LoadField(C))
		{
			if (C->Class && C->Class->Name.ToString().EndsWith(TEXT("Property")))
			{
				bOk = false;
			}
		}
	}
	return LinkStruct(S) && bOk;
}

bool FUSLinker::LinkStruct(FUSStruct* S)
{
	const FName Cn = S->Class->Name;
	const bool bInherit = (Cn == TEXT("Struct") || Cn == TEXT("Class"));
	int32 Offset = 0;
	S->MinAlignment = 1;
	S->AllProps.Reset();
	S->CtorProps.Reset();
	S->RefProps.Reset();
	S->PropertyMap.Reset();
	if (bInherit)
	{
		if (FUSStruct* Super = S->GetSuperStruct())
		{
			Offset = Super->PropertiesSize;
			S->MinAlignment = Super->MinAlignment;
			S->AllProps = Super->AllProps;
			S->CtorProps = Super->CtorProps;
			S->RefProps = Super->RefProps;
			S->PropertyMap = Super->PropertyMap;
		}
	}
	FUSFunction* Func = Cn == TEXT("Function") ? static_cast<FUSFunction*>(S) : nullptr;
	int32 Guard = 0;
	for (FUSField* C = S->Children; C && Guard < 100000; C = C->Next, ++Guard)
	{
		if (!(C->Flags & USF_Field) || !C->Class || !C->Class->Name.ToString().EndsWith(TEXT("Property")))
		{
			continue;
		}
		FUSProperty* P = static_cast<FUSProperty*>(C);
		if (P->ElementSize <= 0)
		{
			continue;
		}
		const int32 Align = P->GetAlignment();
		Offset = Align > 1 ? (Offset + Align - 1) & ~(Align - 1) : Offset;
		P->Offset = Offset;
		Offset += P->GetSize();
		S->MinAlignment = FMath::Max(S->MinAlignment, Align);
		S->AllProps.Add(P);
		if (P->NeedsDestruct())
		{
			S->CtorProps.Add(P);
		}
		if (P->HasReferences())
		{
			S->RefProps.Add(P);
		}
		S->PropertyMap.Add(P->Name, P);
		if (Func && (P->PropertyFlags & USFlags::CPF_Parm))
		{
			if (P->PropertyFlags & USFlags::CPF_ReturnParm)
			{
				Func->ReturnProperty = P;
				Func->ReturnValueOffset = P->Offset;
			}
			else
			{
				Func->Parms.Add(P);
				Func->NumParms = uint8(Func->Parms.Num());
			}
			Func->ParmsSize = Offset;
		}
	}
	S->PropertiesSize = (Offset + S->MinAlignment - 1) & ~(S->MinAlignment - 1);
	return true;
}

// ---------------------------------------------------------------------------------------------
// Bytecode
// ---------------------------------------------------------------------------------------------

bool FUSLinker::ScriptReferences(const FUSStruct* Owner, const FUSObject* Target) const
{
	// In UE2 a reference archive visits object operands even in functions that
	// have never run. ResolveRef would preload the owning class while iterating
	// metadata. Match lazy entries against the existing export/import tables.
	for (int32 I = Owner->FirstScriptRef; I < Owner->EndScriptRef; ++I)
	{
		const FUSRuntime::FRef& Ref = Runtime->Refs[I];
		if (Ref.Obj == Target) return true;
		if (Ref.Linker != this) continue;
		if (Ref.Index > 0)
		{
			if (Exports.IsValidIndex(Ref.Index - 1) && Exports[Ref.Index - 1] == Target) return true;
		}
		else if (Ref.Index < 0)
		{
			const int32 Ii = -(Ref.Index + 1);
			if (!Imports.IsValidIndex(Ii)) continue;
			if (Imports[Ii] == Target) return true;
			const FConvImport& Im = Pkg->Imports[Ii];
			if (!ImportResolved[Ii] && Target->Class && Target->Name == *Im.Name && Target->Class->Name == *Im.ClassName
				&& Pkg->RefPath(Ref.Index).Equals(Target->GetPathName(), ESearchCase::IgnoreCase)) return true;
		}
	}
	return false;
}

bool FUSLinker::SerializeScript(FConvReader& R, FUSStruct* Owner, int32 ScriptSize)
{
	Owner->Script.Reset();
	// SerializeExpr only appends lazy object refs. No nested loads occur here.
	Owner->FirstScriptRef = Owner->EndScriptRef = Runtime->Refs.Num();
	if (ScriptSize <= 0)
	{
		return true;
	}
	Owner->Script.Reserve(ScriptSize + 1);
	int32 Guard = 0;
	while (Owner->Script.Num() < ScriptSize && !R.bError && Guard++ < 1000000)
	{
		if (!SerializeExpr(R, Owner->Script, 0))
		{
			return false;
		}
	}
	Owner->EndScriptRef = Runtime->Refs.Num();
	return !R.bError && Owner->Script.Num() == ScriptSize;
}

bool FUSLinker::SerializeExpr(FConvReader& R, TArray<uint8>& Out, int32 Depth)
{
	if (Depth > 512 || R.bError)
	{
		return false;
	}
	auto Obj = [&]() { AppendU32(Out, uint32(Runtime->AddRef(this, R.Index()))); };
	auto Nm = [&]() { AppendU32(Out, uint32(Runtime->AddName(NameAt(R.Index())))); };
	auto B = [&]() { Out.Add(R.U8()); };
	auto W = [&]() { AppendU16(Out, R.U16()); };
	auto I = [&]() { AppendU32(Out, R.U32()); };
	auto E = [&]() { return SerializeExpr(R, Out, Depth + 1); };
	auto Parms = [&]() -> bool
	{
		for (int32 G = 0; G < 256 && !R.bError; ++G)
		{
			if (R.Pos < R.End && R.Buf[R.Pos] == USToken::EndFunctionParms)
			{
				Out.Add(R.U8());
				return true;
			}
			if (!E())
			{
				return false;
			}
		}
		return false;
	};

	const uint8 T = R.U8();
	Out.Add(T);
	using namespace USToken;
	switch (T)
	{
	case LocalVariable: case InstanceVariable: case DefaultVariable: case NativeParm: case ObjectConst:
		Obj();
		return true;
	case Return: case GotoLabel: case EatString: case BoolVariable: case DynArrayLength:
		return E();
	case Switch:
		B();
		return E();
	case Jump:
		W();
		return true;
	case JumpIfNot:
		W();
		return E();
	case Stop: case Nothing: case EndFunctionParms: case Self: case IntZero: case IntOne: case True: case False:
	case NoObject: case IteratorPop: case IteratorNext: case EndOfScript:
		return true;
	case Assert:
		W();
		return E();
	case Case:
	{
		const uint16 Off = R.U16();
		AppendU16(Out, Off);
		return Off == 0xFFFF ? true : E();
	}
	case LabelTable:
		for (int32 G = 0; G < 4096 && !R.bError; ++G)
		{
			const FName L = NameAt(R.Index());
			AppendU32(Out, uint32(Runtime->AddName(L)));
			I();
			if (L == NAME_None)
			{
				return true;
			}
		}
		return false;
	case Let: case LetBool: case DynArrayElement: case ArrayElement: case LetDelegate:
		return E() && E();
	case USToken::New:
		return E() && E() && E() && E();
	case ClassContext: case Context:
		if (!E())
		{
			return false;
		}
		W();
		B();
		return E();
	case MetaCast: case DynamicCast: case StructMember:
		Obj();
		return E();
	case Skip:
		W();
		return E();
	case VirtualFunction: case GlobalFunction:
		Nm();
		return Parms();
	case FinalFunction:
		Obj();
		return Parms();
	case IntConst:
		I();
		return true;
	case FloatConst:
		I();
		return true;
	case StringConst:
		for (int32 G = 0; G < 65536 && !R.bError; ++G)
		{
			const uint8 C = R.U8();
			Out.Add(C);
			if (C == 0)
			{
				return true;
			}
		}
		return false;
	case UnicodeStringConst:
		for (int32 G = 0; G < 65536 && !R.bError; ++G)
		{
			const uint16 C = R.U16();
			AppendU16(Out, C);
			if (C == 0)
			{
				return true;
			}
		}
		return false;
	case NameConst: case DelegateProperty:
		Nm();
		return true;
	case RotationConst: case VectorConst:
		I(); I(); I();
		return true;
	case ByteConst: case IntConstByte:
		B();
		return true;
	case Iterator:
		if (!E())
		{
			return false;
		}
		W();
		return true;
	case StructCmpEq: case StructCmpNe:
		Obj();
		return E() && E();
	case PrimitiveCast:
		B();
		return E();
	case DynArrayInsert: case DynArrayRemove:
		return E() && E() && E();
	case DelegateFunction:
		Obj();
		Nm();
		return Parms();
	default:
		break;
	}
	if (T >= ExtendedNative && T < FirstNative)
	{
		B();
		return Parms();
	}
	if (T >= FirstNative)
	{
		return Parms();
	}
	R.Fail(FString::Printf(TEXT("unknown token 0x%02X"), T));
	return false;
}

// ---------------------------------------------------------------------------------------------
// Classes and defaults
// ---------------------------------------------------------------------------------------------

namespace
{
	struct FDefaultsReader
	{
		FUSLinker* L;
		FConvReader& R;
		// Instance data may refer to actors in this particular world. Their
		// lifetimes are shorter than the runtime's shared package metadata.
		const TMap<int32, FUSObject*>* WorldExports = nullptr;

		FUSObject* ReadReference()
		{
			const int32 Index = R.Index();
			if (Index > 0 && WorldExports)
			{
				if (FUSObject* const* Found = WorldExports->Find(Index - 1)) return *Found;
			}
			return L->IndexToObject(Index);
		}

		bool ReadItemBinary(FUSProperty* P, uint8* Addr)
		{
			switch (P->Type)
			{
			case EUSType::Byte: *Addr = R.U8(); return true;
			case EUSType::Int: case EUSType::Float: case EUSType::Bool: R.Raw(Addr, 4); return true;
			case EUSType::Name: *reinterpret_cast<FName*>(Addr) = L->NameAt(R.Index()); return true;
			case EUSType::Object: case EUSType::Class: *reinterpret_cast<FUSObject**>(Addr) = ReadReference(); return true;
			case EUSType::Str: *reinterpret_cast<FString*>(Addr) = R.FString_(); return true;
			case EUSType::Struct: return ReadStruct(P->Struct, Addr, -1);
			case EUSType::Delegate:
			{
				// UE2 UDelegateProperty: the object (in class defaults the class itself, in a subobject the subobject or
				// its owner's class; FUSWorld::ConstructObject and USGUI::InstanceSubobjects bind those to the instance)
				// and the function name
				FUSDelegate* D = reinterpret_cast<FUSDelegate*>(Addr);
				D->Object = ReadReference();
				D->FunctionName = L->NameAt(R.Index());
				return true;
			}
			default: return false;
			}
		}

		bool ReadStructBinary(FUSStruct* S, uint8* Addr)
		{
			for (FUSProperty* P : S->AllProps)
			{
				for (int32 i = 0; i < P->ArrayDim; ++i)
				{
					if (!ReadItemBinary(P, Addr + P->Offset + i * P->ElementSize))
					{
						return false;
					}
				}
			}
			return !R.bError;
		}

		/** A struct value: binary for the native structs (when the size matches), else nested tagged properties. */
		bool ReadStruct(FUSStruct* S, uint8* Addr, int32 Size)
		{
			if (!S)
			{
				return false;
			}
			if (IsBinaryStructName(S->Name))
			{
				const int32 BinSize = BinaryStructSize(S);
				if (BinSize > 0 && (Size < 0 || Size == BinSize))
				{
					return ReadStructBinary(S, Addr);
				}
			}
			return ReadTagged(S, Addr);
		}

		bool ReadArray(FUSProperty* P, uint8* Addr, int64 End)
		{
			FUSScriptArray* A = reinterpret_cast<FUSScriptArray*>(Addr);
			P->DestroySingle(Addr);
			const int32 Count = R.Index();
			if (R.bError || Count < 0 || Count > 1000000 || Count > End - R.Pos || !P->Inner)
			{
				return false;
			}
			FUSProperty* Inner = P->Inner;
			const int32 ES = Inner->ElementSize;
			if (ES <= 0 || int64(Count) * ES > 64 * 1024 * 1024) return false;
			if (Count > 0)
			{
				A->Data = static_cast<uint8*>(FMemory::Malloc(int64(Count) * ES, 16));
				FMemory::Memzero(A->Data, int64(Count) * ES);
				A->Num = A->Max = Count;
			}
			for (int32 i = 0; i < Count && !R.bError && R.Pos <= End; ++i)
			{
				if (!ReadItemBinary(Inner, A->Data + int64(i) * ES))
				{
					return false;
				}
			}
			return !R.bError;
		}

		bool ReadTagged(FUSStruct* Owner, uint8* Data)
		{
			for (int32 Guard = 0; Guard < 100000; ++Guard)
			{
				const FName PName = L->NameAt(R.Index());
				if (R.bError)
				{
					return false;
				}
				if (PName == NAME_None)
				{
					return true;
				}
				const uint8 Info = R.U8();
				const int32 Type = Info & 0x0F;
				const int32 SizeCode = (Info >> 4) & 7;
				const bool bArrayFlag = (Info & 0x80) != 0;
				if (Type == 10)
				{
					R.Index();
				}
				int32 Size = 0;
				switch (SizeCode)
				{
				case 0: Size = 1; break;
				case 1: Size = 2; break;
				case 2: Size = 4; break;
				case 3: Size = 12; break;
				case 4: Size = 16; break;
				case 5: Size = R.U8(); break;
				case 6: Size = R.U16(); break;
				default: Size = R.I32(); break;
				}
				int32 ArrayIndex = 0;
				if (bArrayFlag && Type != 3)
				{
					const uint8 B0 = R.U8();
					if ((B0 & 0x80) == 0)
					{
						ArrayIndex = B0;
					}
					else if ((B0 & 0xC0) == 0x80)
					{
						ArrayIndex = ((B0 & 0x7F) << 8) | R.U8();
					}
					else
					{
						const uint8 B1 = R.U8(), B2 = R.U8(), B3 = R.U8();
						ArrayIndex = ((B0 & 0x3F) << 24) | (B1 << 16) | (B2 << 8) | B3;
					}
				}
				if (R.bError)
				{
					return false;
				}
				const int64 Start = R.Pos;
				if (Size < 0 || (Type != 3 && Size > R.Remaining())) return false;
				int64 ValueEnd = Type == 3 ? Start : Start + Size;
				FUSProperty* P = Owner->FindPropertyByName(PName);
				if (P && ArrayIndex >= 0 && ArrayIndex < P->ArrayDim)
				{
					uint8* Addr = Data + P->Offset + ArrayIndex * P->ElementSize;
					if (Type == 3)
					{
						if (P->Type == EUSType::Bool)
						{
							*reinterpret_cast<uint32*>(Addr) = bArrayFlag ? 1u : 0u;
						}
					}
					else
					{
						// (a list of structs can be longer than what is written as its size: 106 bytes where 102 are stated, for the links of
						// ONS-Torlan's cores. So its content says where it ends)
						const bool bByContent = P->Type == EUSType::Array && P->Inner && P->Inner->Type == EUSType::Struct;
						FConvReader Sub(R.Buf, Start, bByContent ? R.End : FMath::Min<int64>(ValueEnd, R.End));
						FDefaultsReader SubReader{ L, Sub, WorldExports };
						bool bOk = true;
						switch (P->Type)
						{
						case EUSType::Struct: bOk = SubReader.ReadStruct(P->Struct, Addr, Size); break;
						case EUSType::Array: bOk = SubReader.ReadArray(P, Addr, bByContent ? R.End : ValueEnd); break;
						case EUSType::Bool: if (Size == 4) { Sub.Raw(Addr, 4); } break;
						default: bOk = SubReader.ReadItemBinary(P, Addr); break;
						}
						if (bByContent && bOk && !Sub.bError)
						{
							ValueEnd = FMath::Max<int64>(ValueEnd, Sub.Pos);
						}
						if (!bOk || Sub.bError)
						{
							UE_LOG(LogUScript, Verbose, TEXT("defaults: cannot read %s of %s"), *PName.ToString(), *Owner->GetPathName());
						}
					}
				}
				R.Pos = ValueEnd;
				if (R.Pos > R.End)
				{
					return R.Fail(TEXT("property past end"));
				}
			}
			return false;
		}
	};
}

FUSClass* FUSLinker::GetExportClass(int32 Ei)
{
	if (!Pkg->Exports.IsValidIndex(Ei) || Pkg->Exports[Ei].ClassIndex == 0)
	{
		return nullptr;
	}
	FUSObject* C = IndexToObject(Pkg->Exports[Ei].ClassIndex);
	return (C && (C->Flags & USF_Field) && C->Class && C->Class->Name == TEXT("Class")) ? static_cast<FUSClass*>(C) : nullptr;
}

FString FUSLinker::GetExportName(int32 Ei) const
{
	return Pkg->Exports.IsValidIndex(Ei) ? Pkg->Exports[Ei].Name : FString();
}

void FUSLinker::SetExportObject(int32 Ei, FUSObject* Obj)
{
	if (Exports.IsValidIndex(Ei))
	{
		if (Obj)
		{
			Obj->Linker = this;
			Obj->ExportIndex = Ei;
		}
		Exports[Ei] = Obj;
	}
}

void FUSLinker::DetachExportObject(const FUSObject* Obj)
{
	if (Exports.IsValidIndex(Obj->ExportIndex) && Exports[Obj->ExportIndex] == Obj)
	{
		Exports[Obj->ExportIndex] = nullptr;
	}
}

bool FUSLinker::LoadInstanceProperties(int32 Ei, FUSObject* Obj, const TMap<int32, FUSObject*>* WorldExports)
{
	if (!Obj || !Obj->Data || !Obj->Class || !Pkg->Exports.IsValidIndex(Ei))
	{
		return false;
	}
	FConvReader R = Pkg->ExportReader(Ei);
	if (Pkg->Exports[Ei].Flags & USFlags::RF_HasStack)
	{
		const int32 Node = R.Index();
		R.Index();
		R.U64();
		R.I32();
		if (Node != 0)
		{
			R.Index();
		}
	}
	FDefaultsReader DR{ this, R, WorldExports };
	return DR.ReadTagged(Obj->Class, Obj->Data);
}

bool FUSLinker::ReadOwnDefaults(const FUSClass* C, uint8* Data)
{
	if (!C || C->DefaultsAt < 0 || !Pkg || !Pkg->Exports.IsValidIndex(C->ExportIndex))
	{
		return false;
	}
	FConvReader R = Pkg->ExportReader(C->ExportIndex);
	R.Pos = C->DefaultsAt;
	FDefaultsReader DR{ this, R };
	return DR.ReadTagged(const_cast<FUSClass*>(C), Data);
}

bool FUSLinker::LoadClassBody(FUSClass* C)
{
	FConvReader R = Pkg->ExportReader(C->ExportIndex);
	const FConvExport& E = Pkg->Exports[C->ExportIndex];
	if (E.Flags & USFlags::RF_HasStack)
	{
		const int32 Node = R.Index();
		R.Index();
		R.U64();
		R.I32();
		if (Node != 0)
		{
			R.Index();
		}
	}
	if (!LoadStruct(C, R))
	{
		C->LoadError = FString::Printf(TEXT("cannot load %s (%s)"), *C->GetPathName(), Errors.Num() ? *Errors.Last() : TEXT("bad data"));
		return false;
	}
	FUSClass* Super = C->GetSuperClass();
	if (Super && (Super->Flags & USF_LoadFailed))
	{
		C->LoadError = FString::Printf(TEXT("superclass %s failed: %s"), *Super->GetPathName(), *Super->LoadError);
		return false;
	}
	C->ClassFlags = R.U32();
	R.Skip(16);
	const int32 NumDeps = R.Index();
	for (int32 i = 0; i < NumDeps && !R.bError; ++i)
	{
		// FDependency::Class is an object reference. Creating its class shell is
		// enough here, including when a pair of classes depend on one another.
		FUSObject* Dep = IndexToObject(R.Index());
		if (Dep && (Dep->Flags & USF_Field) && Dep->Class && Dep->Class->Name == TEXT("Class"))
		{
			C->Dependencies.Add(static_cast<FUSClass*>(Dep));
		}
		R.I32();
		R.U32();
	}
	const int32 NumImports = R.Index();
	for (int32 i = 0; i < NumImports && !R.bError; ++i)
	{
		R.Index();
	}
	C->ClassWithin = static_cast<FUSClass*>(IndexToObject(R.Index()));
	C->ConfigName = NameAt(R.Index());
	FUSRuntime::Get().NoteConfigFile(*C);
	const int32 NumHide = R.Index();
	for (int32 i = 0; i < NumHide && !R.bError; ++i)
	{
		R.Index();
	}
	if (R.bError)
	{
		C->LoadError = FString::Printf(TEXT("%s: %s"), *C->GetPathName(), *R.Error);
		return false;
	}

	// function and state scopes
	if (Super)
	{
		C->FuncMap = Super->FuncMap;
		C->StateMap = Super->StateMap;
		C->bHasTick = Super->bHasTick;
	}
	int32 Guard = 0;
	for (FUSField* F = C->Children; F && Guard < 100000; F = F->Next, ++Guard)
	{
		if (!F->Class)
		{
			continue;
		}
		const FName Cn = F->Class->Name;
		if (Cn == TEXT("Function"))
		{
			FUSFunction* Fn = static_cast<FUSFunction*>(F);
			C->FuncMap.Add(Fn->Name, Fn);
			if (Fn->Name == TEXT("Tick") && !(Fn->FunctionFlags & USFlags::FUNC_Native))
			{
				C->bHasTick = true;
			}
		}
		else if (Cn == TEXT("State"))
		{
			C->StateMap.Add(F->Name, static_cast<FUSState*>(F));
		}
	}
	// state function maps: super state's scope + own functions
	TFunction<void(FUSState*, int32)> BuildState = [&](FUSState* St, int32 Depth)
	{
		if (St->Flags & USF_Transient || Depth > 32)
		{
			return;
		}
		St->Flags |= USF_Transient; // "built" marker for states
		St->FuncMap.Reset();
		if (FUSState* SuperState = static_cast<FUSState*>(St->SuperField))
		{
			if (SuperState->Class && SuperState->Class->Name == TEXT("State"))
			{
				if (SuperState->Linker)
				{
					SuperState->Linker->LoadField(SuperState);
				}
				BuildState(SuperState, Depth + 1);
				St->FuncMap = SuperState->FuncMap;
			}
		}
		int32 G = 0;
		for (FUSField* F = St->Children; F && G < 100000; F = F->Next, ++G)
		{
			if (F->Class && F->Class->Name == TEXT("Function"))
			{
				St->FuncMap.Add(F->Name, static_cast<FUSFunction*>(F));
			}
		}
	};
	for (TPair<FName, FUSState*>& KV : C->StateMap)
	{
		BuildState(KV.Value, 0);
	}

	// native bindings for this class's functions (class scope and states)
	auto BindNatives = [&](FUSStruct* Scope)
	{
		int32 G = 0;
		for (FUSField* F = Scope->Children; F && G < 100000; F = F->Next, ++G)
		{
			if (!F->Class || F->Class->Name != TEXT("Function"))
			{
				continue;
			}
			FUSFunction* Fn = static_cast<FUSFunction*>(F);
			if (!(Fn->FunctionFlags & USFlags::FUNC_Native))
			{
				// script functions the bridge replaces with C++ in our own games (PlayerController.ClientMessage -> our HUD)
				if (Scope == C)
				{
					if (FUSNativeFunc Override = USNatives::Find(C->Name, Fn->Name))
					{
						Fn->InOwnGames = MakeUnique<FUSFunction>();
						FUSFunction& Ours = *Fn->InOwnGames;
						Ours.Class = Fn->Class;
						Ours.Name = Fn->Name;
						Ours.Outer = Fn->Outer;
						Ours.SuperField = Fn->SuperField;
						Ours.PropertiesSize = Fn->PropertiesSize;
						Ours.MinAlignment = Fn->MinAlignment;
						Ours.FriendlyName = Fn->FriendlyName;
						Ours.AllProps = Fn->AllProps;
						Ours.CtorProps = Fn->CtorProps;
						Ours.RefProps = Fn->RefProps;
						Ours.PropertyMap = Fn->PropertyMap;
						Ours.FunctionFlags = Fn->FunctionFlags | USFlags::FUNC_Native;
						Ours.RepOffset = Fn->RepOffset;
						Ours.NumParms = Fn->NumParms;
						Ours.ParmsSize = Fn->ParmsSize;
						Ours.ReturnValueOffset = Fn->ReturnValueOffset;
						Ours.ReturnProperty = Fn->ReturnProperty;
						Ours.Parms = Fn->Parms;
						Ours.Func = Override;
						// natives called from C++ read their parameters from a NativeParm script
						for (FUSProperty* Parm : Fn->Parms)
						{
							Ours.Script.Add(USToken::NativeParm);
							const uint32 Ref = uint32(Runtime->AddRefObject(Parm));
							Ours.Script.Append(reinterpret_cast<const uint8*>(&Ref), 4);
						}
						Ours.Script.Add(USToken::Nothing);
						Ours.Script.Add(USToken::EndOfScript);
					}
				}
				continue;
			}
			Fn->Func = USNatives::Find(C->Name, Fn->Name);
			if (Fn->iNative != 0)
			{
				Runtime->NativeDecls[Fn->iNative] = Fn;
				if (Fn->Func)
				{
					USVM::GNatives[Fn->iNative] = Fn->Func;
				}
			}
			if (USNatives::IsOnlyOnServers(Fn->Func))
			{
				USNatives::Declare(Fn->Func, Fn);
				Runtime->NoteMissingNative(Fn);
			}
			else if (!Fn->Func)
			{
				Runtime->NoteMissingNative(Fn);
			}
		}
	};
	BindNatives(C);
	for (FUSField* F = C->Children; F; F = F->Next)
	{
		if (F->Class && F->Class->Name == TEXT("State"))
		{
			BindNatives(static_cast<FUSStruct*>(F));
		}
	}

	// defaults: superclass defaults, then the class's tagged defaultproperties
	C->Defaults.SetNumZeroed(FMath::Max(C->PropertiesSize, 1));
	if (Super && Super->Defaults.Num() > 0)
	{
		for (FUSProperty* P : Super->AllProps)
		{
			P->CopyComplete(C->Defaults.GetData() + P->Offset, Super->Defaults.GetData() + P->Offset);
		}
	}
	{
		C->DefaultsAt = R.Pos;
		FDefaultsReader DR{ this, R };
		if (!DR.ReadTagged(C, C->Defaults.GetData()))
		{
			UE_LOG(LogUScript, Verbose, TEXT("%s: defaultproperties incomplete (%s)"), *C->GetPathName(), *R.Error);
		}
	}

	// config (player's ini, read only) and localized text (.int)
	for (FUSProperty* P : C->AllProps)
	{
		if (P->PropertyFlags & USFlags::CPF_Config)
		{
			Runtime->ImportConfig(P, FUSRuntime::GetConfigSection(C, P), C->Defaults.GetData());
		}
		if (P->PropertyFlags & USFlags::CPF_Localized)
		{
			FString Value;
			// static arrays: one key per element ("Messages[3]=...")
			if (P->ArrayDim > 1)
			{
				for (int32 i = 0; i < P->ArrayDim; ++i)
				{
					FString Elem;
					if (Runtime->GetLocalized(PackageName.ToString(), C->GetName(), FString::Printf(TEXT("%s[%d]"), *P->GetName(), i), Elem))
					{
						uint8* ElemAddr = C->Defaults.GetData() + P->Offset + i * P->ElementSize;
						if (P->Type == EUSType::Str)
						{
							*reinterpret_cast<FString*>(ElemAddr) = Elem;
						}
						else
						{
							const TCHAR* In = *Elem;
							P->ImportText(In, ElemAddr);
						}
					}
				}
			}
			else if (Runtime->GetLocalized(PackageName.ToString(), C->GetName(), P->GetName(), Value))
			{
				if (P->Type == EUSType::Array && P->Inner && P->Inner->Type == EUSType::Str && Value.StartsWith(TEXT("(")))
				{
					// ("A & B","C",...): split at top-level commas, quotes removed (the text may hold any character)
					TArray<FString> Items;
					FString Cur;
					bool bQuote = false;
					const FString Body = Value.Mid(1, Value.EndsWith(TEXT(")")) ? Value.Len() - 2 : Value.Len() - 1);
					for (int32 i = 0; i < Body.Len(); ++i)
					{
						const TCHAR Ch = Body[i];
						if (Ch == TEXT('\\') && bQuote && i + 1 < Body.Len())
						{
							Cur.AppendChar(Body[++i]);
							continue;
						}
						if (Ch == TEXT('"'))
						{
							bQuote = !bQuote;
							continue;
						}
						if (Ch == TEXT(',') && !bQuote)
						{
							Items.Add(Cur);
							Cur.Reset();
							continue;
						}
						Cur.AppendChar(Ch);
					}
					if (!Cur.IsEmpty() || Items.Num() > 0)
					{
						Items.Add(Cur);
					}
					FUSScriptArray* A = reinterpret_cast<FUSScriptArray*>(C->Defaults.GetData() + P->Offset);
					P->DestroySingle(A);
					FMemory::Memzero(A, sizeof(FUSScriptArray));
					const int32 ES = P->Inner->ElementSize;
					A->Data = static_cast<uint8*>(FMemory::Malloc(FMath::Max<int64>(1, int64(Items.Num()) * ES), 16));
					FMemory::Memzero(A->Data, int64(Items.Num()) * ES);
					A->Num = A->Max = Items.Num();
					for (int32 i = 0; i < Items.Num(); ++i)
					{
						*reinterpret_cast<FString*>(A->Data + int64(i) * ES) = Items[i];
					}
				}
				else if (P->Type == EUSType::Str)
				{
					// as written (ImportText of the unquoted value would drop leading spaces: " entered the game.")
					*reinterpret_cast<FString*>(C->Defaults.GetData() + P->Offset) = Value;
				}
				else
				{
					const TCHAR* In = *Value;
					P->ImportText(In, C->Defaults.GetData() + P->Offset);
				}
			}
		}
	}

	CreateDefaultObject(C);

	if (C->Name == TEXT("Actor") && PackageName == TEXT("Engine"))
	{
		Runtime->ActorClass = C;
	}
	else if (C->Name == TEXT("Pawn") && PackageName == TEXT("Engine"))
	{
		Runtime->PawnClass = C;
	}
	else if (C->Name == TEXT("Controller") && PackageName == TEXT("Engine"))
	{
		Runtime->ControllerClass = C;
	}
	return true;
}

void FUSLinker::CreateDefaultObject(FUSClass* C)
{
	FUSObject* DO = new FUSObject();
	DO->Class = C;
	DO->Flags = USF_ClassDefault;
	DO->Data = C->Defaults.GetData();
	// UE2 InitClassDefaultObject sets only the class in the Object header. Inherited
	// defaults may still refer to the parent class until this point.
	if (DO->Data && C->Defaults.Num() >= C->PropertiesSize)
	{
		DO->InitIdentityFields();
	}
	C->DefaultObject = DO;
	Runtime->AddMetadata(DO);
}

bool FUSClass::EnsureLoaded()
{
	if (Flags & USF_Loaded)
	{
		return (Flags & USF_LoadFailed) == 0;
	}
	if (Flags & (USF_Loading | USF_Intrinsic))
	{
		return true;
	}
	if (!Linker)
	{
		return false;
	}
	const bool bOk = Linker->LoadField(this);
	if (!bOk)
	{
		if (LoadError.IsEmpty())
		{
			LoadError = FString::Printf(TEXT("cannot load %s"), *GetPathName());
		}
		UE_LOG(LogUScript, Warning, TEXT("%s"), *LoadError);
	}
	return bOk;
}

// =============================================================================================
// FUSRuntime
// =============================================================================================

FUSRuntime& FUSRuntime::Get()
{
	static FUSRuntime* Instance = new FUSRuntime();
	return *Instance;
}

FUSRuntime::~FUSRuntime()
{
	delete Packages;
}

bool FUSRuntime::Initialize(const FString& InGameDir, const FString& Install, FString& OutError)
{
	if (Packages)
	{
		return true;
	}
	if (InGameDir.IsEmpty() || !FPaths::DirectoryExists(InGameDir))
	{
		OutError = TEXT("no UT2004 install found (the script runtime loads Core/Engine from it)");
		return false;
	}
	GameDir = InGameDir;
	ExtraFolders.Reset();
	TArray<FString> Matches;
	Packages = new FConvPackageManager(InGameDir, &Matches);
	if (!Install.IsEmpty() && !FPaths::IsSamePath(Install, InGameDir))
	{
		ExtraFolders.Add(Install);
		TArray<FString> OriginalMatches;
		FConvPackageManager Original(Install, &OriginalMatches);
		if (ArenaConvScripts::CanRefresh(Install))
		{
			// Resolve Paths before loading even Core. Only substitute a cached
			// script when the winning file actually came from System.
			for (auto& File : Original.FileIndex)
			{
				if (!File.Value.EndsWith(TEXT(".u")) ||
					!FPaths::IsSamePath(FPaths::GetPath(File.Value), Original.GameDir / TEXT("System"))) continue;
				const FString* Copy = Packages->FileIndex.Find(File.Key);
				if (Copy && Copy->EndsWith(TEXT(".u")) &&
					FPaths::IsSamePath(FPaths::GetPath(*Copy), Packages->GameDir / TEXT("System"))) File.Value = *Copy;
			}
			Packages->FileIndex = MoveTemp(Original.FileIndex);
			Matches = MoveTemp(OriginalMatches);
		}
		else
		{
			// A moved install may only have media left. Keep the coherent
			// script set in the cache and supplement it with mounted media.
			TArray<FString> Additional;
			Original.FileIndex.GenerateValueArray(Additional);
			Additional.RemoveAll([](const FString& Path) { return !IsGamePackage(Path) || Path.EndsWith(TEXT(".u")); });
			Packages->AddPackageFiles(Additional);
			Matches.Append(OriginalMatches.FilterByPredicate([](const FString& Path) { return !Path.EndsWith(TEXT(".u")); }));
		}
	}
	GameFiles.MountInstall(Matches, Packages->FileIndex);
	USVM::Init();
	CreateIntrinsics();
	AddName(NAME_None);
	Refs.AddDefaulted(); // index 0 = None
	FString Err;
	FUSLinker* Core = LoadPackage(TEXT("Core"), &Err);
	if (!Core)
	{
		OutError = FString::Printf(TEXT("cannot load Core.u: %s"), *Err);
		delete Packages;
		Packages = nullptr;
		return false;
	}
	const int32 Ei = Core->FindClassExport(TEXT("Object"));
	CoreObject = Ei != INDEX_NONE ? static_cast<FUSClass*>(Core->GetExport(Ei)) : nullptr;
	if (!CoreObject || !CoreObject->EnsureLoaded())
	{
		OutError = TEXT("Core.Object could not be loaded");
		return false;
	}
	for (TPair<FName, FUSClass*>& KV : Intrinsics)
	{
		if (KV.Value != CoreObject && !KV.Value->SuperField)
		{
			KV.Value->SuperField = CoreObject;
			KV.Value->FuncMap = CoreObject->FuncMap;
			KV.Value->PropertiesSize = CoreObject->PropertiesSize;
			KV.Value->AllProps = CoreObject->AllProps;
			KV.Value->PropertyMap = CoreObject->PropertyMap;
		}
	}
	// Native metadata classes have no class exports in Core.u. Preserve their UE2
	// inheritance for IsA, ClassIsChildOf and the typed object iterator.
	GetIntrinsicClass(TEXT("Struct"))->SuperField = GetIntrinsicClass(TEXT("Field"));
	GetIntrinsicClass(TEXT("State"))->SuperField = GetIntrinsicClass(TEXT("Struct"));
	GetIntrinsicClass(TEXT("Class"))->SuperField = GetIntrinsicClass(TEXT("State"));
	GetIntrinsicClass(TEXT("Function"))->SuperField = GetIntrinsicClass(TEXT("Struct"));
	GetIntrinsicClass(TEXT("LinkerLoad"))->SuperField = GetIntrinsicClass(TEXT("Linker"));
	GetIntrinsicClass(TEXT("LinkerSave"))->SuperField = GetIntrinsicClass(TEXT("Linker"));
	GetIntrinsicClass(TEXT("PackageMap"))->ClassFlags = USFlags::CLASS_Transient;
	GetIntrinsicClass(TEXT("Language"))->ClassFlags = USFlags::CLASS_Abstract | USFlags::CLASS_Transient;
	GetIntrinsicClass(TEXT("Factory"))->ClassFlags = USFlags::CLASS_Abstract;
	GetIntrinsicClass(TEXT("TextBufferFactory"))->SuperField = GetIntrinsicClass(TEXT("Factory"));
	GetIntrinsicClass(TEXT("Exporter"))->ClassFlags = USFlags::CLASS_Abstract;
	GetIntrinsicClass(TEXT("ObjectExporterT3D"))->SuperField = GetIntrinsicClass(TEXT("Exporter"));
	for (const TCHAR* N : { TEXT("Property"), TEXT("Const"), TEXT("Enum") })
	{
		GetIntrinsicClass(N)->SuperField = GetIntrinsicClass(TEXT("Field"));
	}
	for (const TPair<FName, FUSClass*>& KV : Intrinsics)
	{
		if (KV.Key != TEXT("Property") && KV.Key.ToString().EndsWith(TEXT("Property")))
		{
			KV.Value->SuperField = Intrinsics.FindRef(TEXT("Property"));
		}
	}
	GetIntrinsicClass(TEXT("ClassProperty"))->SuperField = GetIntrinsicClass(TEXT("ObjectProperty"));
	Core->InitCoreClasses();
	// The early 3374 previews (9 and 17) left the iterator output unchanged.
	// Preview 23 introduced AllPackageFiles and restored retail AllObjects behavior.
	bPreserveAllObjectsOutput = !CoreObject->FindFunction(TEXT("AllPackageFiles")) && UE2LocalProtocolVersion() == 3374;
	UE_LOG(LogUScript, Log, TEXT("UScript runtime: %s (Core.Object %d bytes)"), *GameDir, CoreObject->PropertiesSize);
	return true;
}

void FUSRuntime::AddPackageFiles(const TArray<FString>& Files)
{
	if (!Packages)
	{
		return;
	}
	TArray<FString> Pkgs;
	for (const FString& F : Files)
	{
		if (FPaths::GetExtension(F).Equals(TEXT("int"), ESearchCase::IgnoreCase))
		{
			ExtraIntFiles.Add(FPaths::GetCleanFilename(F).ToLower(), F);
		}
		else
		{
			Pkgs.Add(F);
		}
	}
	Packages->AddPackageFiles(Pkgs, nullptr);
	for (const FString& File : Pkgs) GameFiles.AddFile(File);
	// Failed imports are cached in both the file manager and the VM. A later
	// network download can supply a package that was missing during startup.
	for (const FString& File : Pkgs)
	{
		const FName Key(*FPaths::GetBaseFilename(File), FNAME_Find);
		if (FUSLinker** Existing = Linkers.Find(Key); Existing && !*Existing)
		{
			Linkers.Remove(Key);
		}
	}
}

void FUSRuntime::CreateIntrinsics()
{
	static const TCHAR* IntrinsicNames[] = { TEXT("Class"), TEXT("Function"), TEXT("State"), TEXT("Struct"), TEXT("Enum"), TEXT("Const"),
		TEXT("ByteProperty"), TEXT("IntProperty"), TEXT("BoolProperty"), TEXT("FloatProperty"), TEXT("ObjectProperty"),
		TEXT("ClassProperty"), TEXT("NameProperty"), TEXT("StrProperty"), TEXT("StructProperty"), TEXT("ArrayProperty"),
		TEXT("DelegateProperty"), TEXT("PointerProperty"), TEXT("Package"), TEXT("TextBuffer"), TEXT("Field"), TEXT("Property"),
		TEXT("Linker"), TEXT("LinkerLoad"), TEXT("LinkerSave"), TEXT("PackageMap"),
		TEXT("FixedArrayProperty"), TEXT("MapProperty"), TEXT("Language"), TEXT("Factory"),
		TEXT("TextBufferFactory"), TEXT("Exporter"), TEXT("ObjectExporterT3D") };
	for (const TCHAR* N : IntrinsicNames)
	{
		GetIntrinsicClass(N);
	}
	// Core is created before the Package metaclass exists.
	GetPackageObject(TEXT("Core"))->Class = GetIntrinsicClass(TEXT("Package"));
}

FUSClass* FUSRuntime::GetIntrinsicClass(FName ClassName)
{
	if (FUSClass** Hit = Intrinsics.Find(ClassName))
	{
		return *Hit;
	}
	FUSClass* C = new FUSClass();
	C->Name = ClassName;
	C->Flags = USF_Field | USF_Loaded | USF_Intrinsic;
	C->ObjectFlags = USFlags::RF_Public | USFlags::RF_Standalone | USFlags::RF_Transient | USFlags::RF_Native;
	C->Outer = GetPackageObject(TEXT("Core"));
	C->SuperField = CoreObject;
	if (CoreObject)
	{
		C->FuncMap = CoreObject->FuncMap;
		C->PropertiesSize = CoreObject->PropertiesSize;
		C->AllProps = CoreObject->AllProps;
		C->PropertyMap = CoreObject->PropertyMap;
	}
	Intrinsics.Add(ClassName, C);
	// metaclass of every class is "Class" (itself included)
	C->Class = Intrinsics.FindRef(TEXT("Class"));
	if (!C->Class)
	{
		C->Class = C;
	}
	AddMetadata(C);
	return C;
}

FUSObject* FUSRuntime::GetPackageObject(FName PackageName)
{
	if (FUSObject** Hit = PackageObjects.Find(PackageName))
	{
		return *Hit;
	}
	FUSObject* P = new FUSObject();
	P->Name = PackageName;
	P->Flags = USF_Placeholder;
	// CreatePackage exposes top-level packages publicly. The transient root is created separately.
	P->ObjectFlags = PackageName == TEXT("Package") ? 0u : USFlags::RF_Public;
	PackageObjects.Add(PackageName, P);
	P->Class = Intrinsics.FindRef(TEXT("Package"));
	AddMetadata(P);
	return P;
}

FUSObject* FUSRuntime::GetContentPackage(FName PackageName)
{
	if (FUSLinker* L = Linkers.FindRef(PackageName)) return L->PackageObject;
	if (IsGamePackage(FindPackageFile(PackageName.ToString())))
	{
		if (FUSLinker* L = LoadPackage(PackageName)) return L->PackageObject;
	}
	// An install containing only converted content can still supply the asset.
	return GetPackageObject(PackageName);
}

// A nested asset can belong to an exported package group or a class
// (e.g. xPawn.PawnKParams). Loading a child resolves that outer too.
static FUSObject* ResolveExportOuter(FUSRuntime& RT, const FString& Path)
{
	FString Package, Relative;
	if (!Path.Split(TEXT("."), &Package, &Relative)) return RT.GetContentPackage(FName(*Path));
	const FName PackageName(*Package);
	RT.GetContentPackage(PackageName);
	if (FUSLinker* L = RT.Linkers.FindRef(PackageName))
	{
		const int32 Owner = L->FindExport(Relative, TEXT("Class"));
		if (L->IsTopLevelClass(Owner)) return L->GetExport(Owner);
		const int32 Group = L->FindExport(Relative, TEXT("Package"));
		if (Group != INDEX_NONE) return L->GetExport(Group);
	}
	return nullptr;
}

FUSObject* FUSRuntime::GetPlaceholder(const FString& PathName, FUSClass* ObjClass)
{
	const FString Key = PathName.ToLower();
	if (FUSObject* Hit = Placeholders.FindRef(Key))
	{
		// made as the outer of another placeholder (a font's page textures are inside the font): now its class is known
		if (ObjClass && Hit->Class && Hit->Class->Name == TEXT("Package") && ObjClass->Name != TEXT("Package"))
		{
			Hit->Class = ObjClass;
			Hit->InitIdentityFields();
		}
		// A downloaded package may have become available since a content-only
		// lookup. Reuse the existing child and resolve its actual outer.
		FUSObject* Group = Hit->Outer;
		if (Group && Group->Outer && !Group->Linker && Group->Class && Group->Class->Name == TEXT("Package"))
		{
			if (FUSObject* Resolved = ResolveExportOuter(*this, Group->GetPathName()))
			{
				Hit->Outer = Resolved;
				Hit->InitIdentityFields();
			}
		}
		return Hit;
	}
	FString Outer, Leaf;
	FUSObject* OuterObj = nullptr;
	if (PathName.Split(TEXT("."), &Outer, &Leaf, ESearchCase::IgnoreCase, ESearchDir::FromEnd))
	{
		OuterObj = ResolveExportOuter(*this, Outer);
		if (!OuterObj) OuterObj = GetPlaceholder(Outer, GetIntrinsicClass(TEXT("Package")));
	}
	else
	{
		Leaf = PathName;
	}
	FUSObject* P = new FUSObject();
	P->Name = FName(*Leaf);
	P->Outer = OuterObj;
	P->Class = ObjClass ? ObjClass : CoreObject;
	P->Flags = USF_Placeholder;
	Placeholders.Add(Key, P);
	AddMetadata(P);
	return P;
}

// USound and its two compound subclasses serialize their native fields
// after the tagged properties. The data is useful even with audio disabled.
static void ReadSoundFields(FUSObject* Obj)
{
	auto Set = [Obj](const TCHAR* Name, EUSType Type, auto Value)
	{
		FUSPropRef Field;
		if (Field.Resolve(Obj->Class, Name) && Field.Prop->Type == Type && Field.Prop->ElementSize == sizeof(Value))
		{
			Field.Set(Obj, Value);
		}
	};
	Set(TEXT("Duration"), EUSType::Float, -1.f);
	FUSLinker* L = Obj->Linker;
	if (!L || !L->Pkg || !L->Pkg->Exports.IsValidIndex(Obj->ExportIndex)) return;
	FConvReader R = L->Pkg->ExportReader(Obj->ExportIndex);
	FDefaultsReader Properties{ L, R };
	if (!Properties.ReadTagged(Obj->Class, Obj->Data)) return;
	if (Obj->IsA(TEXT("SoundGroup")))
	{
		FUSProperty* Sounds = Obj->FindProperty(TEXT("Sounds"));
		if (L->Pkg->Licensee >= 27 && Sounds && Sounds->Type == EUSType::Array
			&& Sounds->Inner && Sounds->Inner->Type == EUSType::Object)
		{
			Properties.ReadArray(Sounds, Obj->Data + Sounds->Offset, R.End);
		}
		return;
	}
	if (Obj->IsA(TEXT("ProceduralSound")))
	{
		Set(TEXT("Likelihood"), EUSType::Float, R.F32());
		Set(TEXT("BaseSound"), EUSType::Object, Properties.ReadReference());
		for (const TCHAR* Key : { TEXT("PitchModification"), TEXT("VolumeModification"), TEXT("PitchVariance"), TEXT("VolumeVariance") })
		{
			Set(Key, EUSType::Float, R.F32());
		}
		Set(TEXT("RenderedPitchModification"), EUSType::Float, 1.f);
		Set(TEXT("RenderedVolumeModification"), EUSType::Float, 1.f);
		return;
	}
	const FName Format = L->NameAt(R.Index());
	if (L->Pkg->Licensee >= 2) Set(TEXT("Likelihood"), EUSType::Float, R.F32());
	int64 Offset = 0, Length = 0;
	if (!R.LazyBytesSpan(L->Pkg->Version > 61, Offset, Length) || Length < 0 || Length > MAX_int32) return;
	Set(TEXT("FileType"), EUSType::Name, Format);
	Set(TEXT("OriginalSize"), EUSType::Int, int32(Length));
	const float Duration = ArenaRuntimeAudio::WaveDuration(MakeArrayView(L->Pkg->Buf() + Offset, int32(Length)));
	Set(TEXT("Duration"), EUSType::Float, Duration);
}

bool FUSRuntime::MaterializePlaceholder(FUSObject* Obj)
{
	if (!Obj || Obj->Data || !(Obj->Flags & USF_Placeholder) || !Obj->Class || (Obj->Class->Flags & USF_Intrinsic) || !Obj->Class->EnsureLoaded()
		|| Obj->Class->PropertiesSize <= 0)
	{
		return Obj && Obj->Data;
	}
	FUSClass* C = Obj->Class;
	Obj->Data = static_cast<uint8*>(FMemory::Malloc(C->PropertiesSize, 16));
	FMemory::Memzero(Obj->Data, C->PropertiesSize);
	if (C->Defaults.Num() >= C->PropertiesSize)
	{
		for (FUSProperty* P : C->AllProps)
		{
			P->CopyComplete(Obj->Data + P->Offset, C->Defaults.GetData() + P->Offset);
		}
	}
	if (Obj->IsA(TEXT("Sound"))) ReadSoundFields(Obj);
	else if (Obj->Linker && Obj->IsA(TEXT("Material")))
	{
		// GetPropertyText and script field reads need the dimensions, format,
		// sampler settings and references saved in this specific export.
		Obj->Linker->LoadInstanceProperties(Obj->ExportIndex, Obj);
	}
	else if (Obj->Linker && Obj->Outer && (Obj->Outer->Flags & USF_Field))
	{
		// An object of a class's defaults (default.Emitters[0].SizeScale, KParams.KMass): what the class saved for it.
		Obj->Linker->LoadInstanceProperties(Obj->ExportIndex, Obj);
	}
	if (PlaceholderInit)
	{
		PlaceholderInit(Obj);
	}
	Obj->InitIdentityFields();
	return true;
}

void FUSRuntime::AddMetadata(FUSObject* Obj)
{
	Obj->Index = Metadata.Num();
	Metadata.Add(Obj);
	if (Obj->Outer && !Obj->Name.IsNone() && (!(Obj->Flags & USF_Field) || !Obj->Outer->Outer))
		SharedNames.Add(Obj->Name, Obj);
}

void FUSRuntime::FinishLoadingFields(const TSet<FName>& PackageNames, int32& NextMetadata)
{
	// UE2 EndLoad preloads objects created while resolving references. Only
	// follow fields already requested from these packages. Reading a body
	// can append more fields and reallocate Metadata during this loop.
	while (NextMetadata < Metadata.Num())
	{
		FUSObject* O = Metadata[NextMetadata++];
		if (!(O->Flags & USF_Field) || !(O->ObjectFlags & USFlags::RF_NeedLoad)
			|| (O->Flags & (USF_Loaded | USF_Loading | USF_LoadFailed))
			|| !O->Linker || !PackageNames.Contains(O->Linker->PackageName)) continue;
		if (!O->Linker->LoadField(static_cast<FUSField*>(O)))
		{
			UE_LOG(LogUScript, Warning, TEXT("Could not finish loading a referenced field in %s"), *O->Linker->GetName());
		}
	}
}

bool FUSRuntime::HasMetadataName(const FUSObject* Outer, FName Name) const
{
	for (auto It = SharedNames.CreateConstKeyIterator(Name); It; ++It)
		if (It.Value()->Outer == Outer) return true;
	return false;
}

FConvPackage* FUSRuntime::OpenContent(const FString& Package) const
{
	return Packages ? Packages->LoadPackage(Package) : nullptr;
}

FUSLinker* FUSRuntime::LoadPackage(FName PackageName, FString* OutError)
{
	if (FUSLinker** Hit = Linkers.Find(PackageName))
	{
		return *Hit;
	}
	if (!Packages)
	{
		if (OutError)
		{
			*OutError = TEXT("runtime not initialised");
		}
		return nullptr;
	}
	FConvPackage* Pkg = Packages->LoadPackage(PackageName.ToString());
	if (!Pkg)
	{
		if (OutError)
		{
			*OutError = FString::Printf(TEXT("package %s not found"), *PackageName.ToString());
		}
		Linkers.Add(PackageName, nullptr);
		return nullptr;
	}
	FUSLinker* L = new FUSLinker(this, Pkg);
	OwnedLinkers.Add(L);
	Linkers.Add(PackageName, L);
	return L;
}

FUSLinker* FUSRuntime::LoadPackageFile(const FString& Path, FString* OutError)
{
	const FName PackageName(*FPaths::GetBaseFilename(Path));
	if (FUSLinker** Hit = Linkers.Find(PackageName))
	{
		if (*Hit)
		{
			return *Hit;
		}
	}
	if (!Packages)
	{
		return nullptr;
	}
	FConvPackage* Pkg = Packages->OpenFile(Path);
	if (!Pkg)
	{
		if (OutError)
		{
			*OutError = FString::Printf(TEXT("cannot open %s"), *Path);
		}
		return nullptr;
	}
	FUSLinker* L = new FUSLinker(this, Pkg);
	OwnedLinkers.Add(L);
	Linkers.Add(PackageName, L);
	return L;
}

void FUSRuntime::LoadValidationPackage()
{
	if (ValidationPackage) return;
	// UGameEngine::Init loads this ordinary package of PackageCheckInfo
	// records before connecting. Only accept this installation file, never
	// another package called "Packages" from a mod or a network download.
	FString Path = GameDir / TEXT("System/Packages.md5");
	for (const FString& Folder : ExtraFolders)
	{
		if (IFileManager::Get().FileExists(*Path)) break;
		Path = Folder / TEXT("System/Packages.md5");
	}
	if (!IFileManager::Get().FileExists(*Path)) return;
	FUSLinker* Database = LoadPackageFile(Path);
	if (!Database || !Database->Pkg || !FPaths::IsSamePath(Database->Pkg->PathOnDisk, Path)) return;
	ValidationPackage = Database;
	for (int32 Index : Database->Pkg->ExportsOfClass({ TEXT("PackageCheckInfo") }))
	{
		Database->GetExport(Index);
	}
}

FString FUSRuntime::FindPackageFile(const FString& PackageName) const
{
	if (const FUSLinker* L = Linkers.FindRef(FName(*PackageName, FNAME_Find)); L && L->Pkg)
	{
		return L->Pkg->PathOnDisk;
	}
	return Packages ? Packages->FindFile(PackageName) : FString();
}

FString FUSRuntime::GamePackagePath(const FString& Filename)
{
	const FString Directory = FPaths::GetPath(Filename);
	FGuid Guid;
	if (UE2GuidFromString(FPaths::GetCleanFilename(Directory), Guid) && Guid.IsValid())
	{
		const FString Kind = FPaths::GetPath(Directory);
		const FString Base = UE2NetDownload::GetNetCacheDir();
		if (FPaths::IsSamePath(Kind, Base / TEXT("scripts")) || FPaths::IsSamePath(Kind, Base / TEXT("packages")))
		{
			return FString(TEXT("../NetCache")) / (UE2GuidToString(Guid) + TEXT(".uxx"));
		}
	}
	const FString Folder = ArenaConvArchive::FolderForExtension(FPaths::GetExtension(Filename, true));
	const FString Leaf = FPaths::GetCleanFilename(Filename);
	return Folder.IsEmpty() ? Leaf : FString(TEXT("..")) / Folder / Leaf;
}

bool FUSRuntime::IsGamePackage(const FString& Filename)
{
	const FString Extension = FPaths::GetExtension(Filename, true);
	for (const TCHAR* Ext : GameExtensions)
	{
		if (Extension.Equals(Ext, ESearchCase::IgnoreCase)) return true;
	}
	return false;
}

bool FUSRuntime::GetCacheEntry(int32 Index, FString& Guid, FString& Filename) const
{
	Guid.Reset();
	Filename.Reset();
	if (!CachedFiles.IsValidIndex(Index)) return false;
	Guid = CachedFiles[Index].Key;
	Filename = CachedFiles[Index].Value;
	return true;
}

void FUSGameFiles::MountInstall(const TArray<FString>& Matches, const TMap<FString, FString>& Resolved)
{
	// Preserve duplicate matches, even when two Paths entries point to the same
	// directory. DIR uses the chosen spelling of a case-variant script.
	ByLeaf.Reset();
	SearchLeaves.Reset(Matches.Num());
	for (const FString& Path : Matches)
	{
		if (!FUSRuntime::IsGamePackage(Path) || FUSRuntime::GamePackagePath(Path).EndsWith(TEXT(".uxx"))) continue;
		const FString& Leaf = SearchLeaves.Add_GetRef(FPaths::GetCleanFilename(Path));
		const FString* Winner = Resolved.Find(FPaths::GetBaseFilename(Leaf).ToLower());
		const bool bSameLeaf = Winner && FPaths::GetCleanFilename(*Winner).Equals(Leaf, ESearchCase::IgnoreCase);
		ByLeaf.FindOrAdd(Leaf.ToLower(), bSameLeaf ? *Winner : Path);
	}
}

void FUSGameFiles::AddFile(const FString& Path)
{
	if (!FUSRuntime::IsGamePackage(Path) || FUSRuntime::GamePackagePath(Path).EndsWith(TEXT(".uxx"))) return;
	const FString Leaf = FPaths::GetCleanFilename(Path);
	const FString Key = Leaf.ToLower();
	if (ByLeaf.Contains(Key)) return;
	ByLeaf.Add(Key, Path);
	SearchLeaves.Add(Leaf);
}

TArray<FString> FUSGameFiles::Names(const FString& FileExt, const FString& Prefix) const
{
	TArray<FString> NamesFound;
	// Both arguments are literal filters. Never use script text as a path.
	for (const FString& Leaf : SearchLeaves)
	{
		if (!FileExt.IsEmpty() && !FPaths::GetExtension(Leaf).Equals(FileExt, ESearchCase::IgnoreCase)) continue;
		FString Name = FPaths::GetBaseFilename(Leaf);
		if (!Prefix.IsEmpty() && !Name.StartsWith(Prefix, ESearchCase::IgnoreCase)) continue;
		NamesFound.Add(MoveTemp(Name));
	}
	return NamesFound;
}

TArray<FString> FUSRuntime::GetPackageFilenames(const FString& GameFolder, const FString& Pattern) const
{
	TArray<FString> Filenames;
	if (GameFolder.Equals(TEXT("NetCache"), FilePathCase))
	{
		// Only expose the manifest of mounted packages. Never enumerate the host cache.
		for (const FUSLinker* Linker : OwnedLinkers)
		{
			if (!Linker || !Linker->Pkg || !IsGamePackage(Linker->Pkg->PathOnDisk)) continue;
			const FString Leaf = FPaths::GetCleanFilename(GamePackagePath(Linker->Pkg->PathOnDisk));
			if (!Leaf.EndsWith(TEXT(".uxx")) || !Leaf.MatchesWildcard(Pattern, ESearchCase::IgnoreCase)) continue;
			FUE2PackageHeader Header;
			if (UE2ReadPackageHeader(Linker->Pkg->PathOnDisk, Header) && UE2GuidToString(Header.Guid) == FPaths::GetBaseFilename(Leaf))
			{
				Filenames.AddUnique(Leaf);
			}
		}
		return Filenames;
	}
	// DIR matches the leaf pattern case-insensitively, after locating the
	// directory. Only the installed validation database is mounted as .md5.
	if (GameFolder.Equals(TEXT("System"), FilePathCase) && ValidationPackage && ValidationPackage->Pkg)
	{
		const FString& Path = ValidationPackage->Pkg->PathOnDisk;
		const FString Leaf = FPaths::GetCleanFilename(Path);
		FUE2PackageHeader Header;
		if (Leaf.MatchesWildcard(Pattern, ESearchCase::IgnoreCase) && UE2ReadPackageHeader(Path, Header))
		{
			Filenames.Add(Leaf);
		}
	}
	if (Packages)
	{
		// Match the virtual directory against fixed UE2 search paths. No part of a
		// script's query is passed to the platform filesystem.
		for (const TCHAR* Ext : GameExtensions)
		{
			if (!GameFolder.Equals(ArenaConvArchive::FolderForExtension(Ext), FilePathCase)) continue;
			for (const auto& File : GameFiles.ByLeaf)
			{
				if (!File.Value.EndsWith(Ext, ESearchCase::IgnoreCase)) continue;
				const FString Filename = FPaths::GetCleanFilename(File.Value);
				if (!Filename.MatchesWildcard(Pattern, ESearchCase::IgnoreCase)) continue;
				FUE2PackageHeader Header;
				if (UE2ReadPackageHeader(File.Value, Header))
				{
					Filenames.Add(Filename);
				}
			}
			break;
		}
	}
	return Filenames;
}

FUSClass* FUSRuntime::FindClass(const FString& Name, FString* OutError)
{
	const FString PathName = ResolveObjectName(Name);
	if (PathName.IsEmpty()) return nullptr;
	FString PkgName, ClassName;
	if (!PathName.Split(TEXT("."), &PkgName, &ClassName))
	{
		if (FUSClass* C = FindLoadedClass(FName(*PathName)))
		{
			return C;
		}
		if (OutError)
		{
			*OutError = FString::Printf(TEXT("bad class name %s"), *PathName);
		}
		return nullptr;
	}
	FUSLinker* L = LoadPackage(FName(*PkgName), OutError);
	if (!L)
	{
		return nullptr;
	}
	const int32 Ei = L->FindClassExport(FName(*ClassName));
	if (Ei == INDEX_NONE)
	{
		if (FUSClass* C = L->FindNativeClass(FName(*ClassName)))
		{
			return C;
		}
		if (OutError)
		{
			*OutError = FString::Printf(TEXT("class %s not found"), *PathName);
		}
		return nullptr;
	}
	FUSClass* C = static_cast<FUSClass*>(L->GetExport(Ei));
	if (!C || !C->EnsureLoaded())
	{
		if (OutError)
		{
			*OutError = C ? C->LoadError : FString::Printf(TEXT("class %s not loadable"), *PathName);
		}
		return nullptr;
	}
	return C;
}

FUSClass* FUSRuntime::FindLoadedClass(FName ClassName) const
{
	for (const TPair<FName, FUSLinker*>& KV : Linkers)
	{
		if (!KV.Value)
		{
			continue;
		}
		const int32 Ei = KV.Value->FindClassExport(ClassName);
		if (Ei != INDEX_NONE)
		{
			FUSClass* C = static_cast<FUSClass*>(KV.Value->GetExport(Ei));
			if (C && C->EnsureLoaded())
			{
				return C;
			}
		}
	}
	if (FUSClass* const* I = Intrinsics.Find(ClassName))
	{
		return *I;
	}
	return nullptr;
}

FUSObject* FUSRuntime::FindObject(const FString& Name, FUSClass* RequiredClass)
{
	const FString PathName = ResolveObjectName(Name);
	FString PkgName, Rest;
	if (!PathName.Split(TEXT("."), &PkgName, &Rest))
	{
		return nullptr;
	}
	FUSLinker* L = LoadPackage(FName(*PkgName));
	if (!L)
	{
		return nullptr;
	}
	const FString ClassName = (RequiredClass && RequiredClass->Name == TEXT("Class")) ? FString(TEXT("Class")) : FString();
	const int32 Ei = L->FindExport(Rest, ClassName);
	if (Ei == INDEX_NONE)
	{
		return (!RequiredClass || ClassName == TEXT("Class")) ? L->FindNativeClass(FName(*Rest)) : nullptr;
	}
	FUSObject* O = L->GetExport(Ei, true);
	if (O && O->Class && O->Class->Name == TEXT("Class"))
	{
		static_cast<FUSClass*>(O)->EnsureLoaded();
	}
	return O;
}

int32 FUSRuntime::AddName(FName Name)
{
	if (const int32* Hit = NameLookup.Find(Name))
	{
		return *Hit;
	}
	const int32 I = Names.Add(Name);
	NameLookup.Add(Name, I);
	return I;
}

int32 FUSRuntime::AddRef(FUSLinker* Linker, int32 PackageIndex)
{
	if (PackageIndex == 0)
	{
		return 0;
	}
	FRef R;
	R.Linker = Linker;
	R.Index = PackageIndex;
	return Refs.Add(R);
}

int32 FUSRuntime::AddRefObject(FUSObject* Obj)
{
	if (!Obj)
	{
		return 0;
	}
	if (const int32* Hit = RefLookup.Find(Obj))
	{
		return *Hit;
	}
	FRef R;
	R.Obj = Obj;
	const int32 I = Refs.Add(R);
	RefLookup.Add(Obj, I);
	return I;
}

FUSObject* FUSRuntime::ResolveRef(int32 Index)
{
	if (!Refs.IsValidIndex(Index) || Index == 0)
	{
		return nullptr;
	}
	if (!Refs[Index].Obj && Refs[Index].Linker)
	{
		// loading can add references (Refs may reallocate), so the entry is looked up again afterwards
		FUSObject* O = Refs[Index].Linker->IndexToObject(Refs[Index].Index, true);
		// Map exports can be rebound across travel. Keep their reference indirect.
		if (O && O->World) return O;
		// fields used by code need their owning class loaded (offsets, function scopes)
		if (O && (O->Flags & USF_Field))
		{
			for (FUSObject* Outer = O; Outer; Outer = Outer->Outer)
			{
				if (Outer->Class && Outer->Class->Name == TEXT("Class") && (Outer->Flags & USF_Field))
				{
					static_cast<FUSClass*>(Outer)->EnsureLoaded();
					break;
				}
			}
		}
		FRef& R = Refs[Index];
		R.Obj = O;
		R.Linker = nullptr;
	}
	return Refs[Index].Obj;
}

void FUSRuntime::NoteMissingNative(FUSFunction* Function)
{
	const FUSClass* Owner = Function->GetOwnerClass();
	const FString Key = FString::Printf(TEXT("%s.%s"), Owner ? *Owner->GetName() : TEXT("?"), *Function->GetName());
	MissingNatives.Add(Key);
	MissingNativesByPackage.FindOrAdd(Function->GetPackageName().ToString().ToLower()).Add(Key);
}

// ---------------------------------------------------------------------------------------------
// ini / int files (read only)
// ---------------------------------------------------------------------------------------------

FUSRuntime::FIniFile* FUSRuntime::LoadIni(const FString& Path)
{
	if (FIniFile* Hit = IniFiles.Find(Path))
	{
		return Hit->bLoaded ? Hit : nullptr;
	}
	FIniFile& F = IniFiles.Add(Path);
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		return nullptr;
	}
	F.bLoaded = true;
	TArray<FString> Lines;
	Text.ParseIntoArrayLines(Lines);
	TMap<FString, TArray<FString>>* Section = nullptr;
	for (FString& Line : Lines)
	{
		Line.TrimStartAndEndInline();
		if (Line.IsEmpty() || Line.StartsWith(TEXT(";")))
		{
			continue;
		}
		if (Line.StartsWith(TEXT("[")) && Line.EndsWith(TEXT("]")))
		{
			Section = &F.Sections.FindOrAdd(Line.Mid(1, Line.Len() - 2).ToLower());
			continue;
		}
		int32 Eq;
		if (Section && Line.FindChar(TEXT('='), Eq))
		{
			Section->FindOrAdd(Line.Left(Eq).TrimEnd().ToLower()).Add(Line.Mid(Eq + 1).TrimStart());
		}
	}
	return &F;
}

void FUSRuntime::NoteConfigFile(const FUSClass& Class)
{
	static const FName System(TEXT("System")), User(TEXT("User"));
	if (!Class.ConfigName.IsNone() && Class.ConfigName != System && Class.ConfigName != User)
	{
		OwnConfigFiles.Add(Class.GetPathName().ToLower(), Class.ConfigName);
	}
}

FString FUSRuntime::UserConfigFile()
{
	return FPaths::ProjectSavedDir() / TEXT("UE2Config") / TEXT("User.ini");
}

void FUSLinker::VisitLoadedClasses(TFunctionRef<void(FUSClass*)> Visit) const
{
	for (FUSObject* O : Exports)
	{
		if (O && (O->Flags & USF_Field) && O->Class && O->Class->Name == TEXT("Class") && static_cast<FUSClass*>(O)->Defaults.Num() > 0)
		{
			Visit(static_cast<FUSClass*>(O));
		}
	}
}

FString FUSRuntime::GetConfigSection(const FUSClass* Class, const FUSProperty* P)
{
	if (P->PropertyFlags & USFlags::CPF_GlobalConfig)
	{
		for (const FUSObject* O = P->Outer; O; O = O->Outer)
		{
			if (O->Class && O->Class->Name == TEXT("Class"))
			{
				return O->GetPathName();
			}
		}
	}
	return Class->GetPathName();
}

bool FUSRuntime::ImportConfig(const FUSProperty* P, const FString& Section, uint8* Data, EConfigSource Source)
{
	uint8* Addr = Data + P->Offset;
	TArray<FString> Values;
	if (P->ArrayDim > 1)
	{
		bool bAny = false;
		for (int32 i = 0; i < P->ArrayDim; ++i)
		{
			if (GetConfigValue(Section, FString::Printf(TEXT("%s[%d]"), *P->GetName(), i), Values, Source) && Values.Num())
			{
				const TCHAR* In = *Values.Last();
				P->ImportText(In, Addr + i * P->ElementSize);
				bAny = true;
			}
		}
		return bAny;
	}
	if (!GetConfigValue(Section, P->GetName(), Values, Source) || Values.IsEmpty())
	{
		return false;
	}
	if (P->Type != EUSType::Array)
	{
		const TCHAR* In = *Values.Last();
		P->ImportText(In, Addr);
		return true;
	}
	P->DestroySingle(Addr);
	FUSScriptArray* A = reinterpret_cast<FUSScriptArray*>(Addr);
	const int32 ES = P->Inner->ElementSize;
	A->Data = static_cast<uint8*>(FMemory::Malloc(int64(Values.Num()) * ES, 16));
	FMemory::Memzero(A->Data, int64(Values.Num()) * ES);
	A->Num = A->Max = Values.Num();
	for (int32 i = 0; i < Values.Num(); ++i)
	{
		const TCHAR* In = *Values[i];
		P->Inner->ImportText(In, A->Data + int64(i) * ES);
	}
	return true;
}

namespace UScriptConfigLocal
{
	/** A property's value as the keys and values of an ini section. */
	void Export(const FUSProperty* P, const uint8* Data, TMap<FString, TArray<FString>>& Section)
	{
		const uint8* Addr = Data + P->Offset;
		if (P->Type == EUSType::Array && P->Inner)
		{
			const FUSScriptArray& A = *reinterpret_cast<const FUSScriptArray*>(Addr);
			TArray<FString>& V = Section.FindOrAdd(P->GetName().ToLower());
			V.Reset();
			for (int32 i = 0; i < A.Num && A.Data; ++i)
			{
				P->Inner->ExportText(V.AddDefaulted_GetRef(), A.Data + i * P->Inner->ElementSize, true);
			}
			return;
		}
		for (int32 i = 0; i < P->ArrayDim; ++i)
		{
			FString T;
			P->ExportText(T, Addr + i * P->ElementSize, true);
			const FString Key = P->ArrayDim > 1 ? FString::Printf(TEXT("%s[%d]"), *P->GetName(), i) : P->GetName();
			Section.FindOrAdd(Key.ToLower()) = { T };
		}
	}

	/** Whether a property has a value in an ini section; bRemove: not any more. */
	bool Has(const FUSProperty* P, TMap<FString, TArray<FString>>& Section, bool bRemove)
	{
		bool bAny = false;
		for (int32 i = 0; i < P->ArrayDim; ++i)
		{
			const FString Key = (P->ArrayDim > 1 ? FString::Printf(TEXT("%s[%d]"), *P->GetName(), i) : P->GetName()).ToLower();
			bAny |= bRemove ? Section.Remove(Key) > 0 : Section.Contains(Key);
		}
		return bAny;
	}
}

void FUSRuntime::SaveConfig(FUSClass* Class, const uint8* Data)
{
	if (!Class || !Data)
	{
		return;
	}
	TArray<FUSProperty*> Shared;
	FIniFile* F = LoadIni(UserConfigFile());
	if (!F)
	{
		F = &IniFiles.FindOrAdd(UserConfigFile()); // the first save makes it
		F->bLoaded = true;
	}
	for (FUSProperty* P : Class->AllProps)
	{
		if (!(P->PropertyFlags & USFlags::CPF_Config))
		{
			continue;
		}
		if (P->PropertyFlags & USFlags::CPF_GlobalConfig)
		{
			Shared.Add(P);
		}
		if (Class->Defaults.Num() >= Class->PropertiesSize && Class->Defaults.GetData() != Data)
		{
			P->CopyComplete(Class->Defaults.GetData() + P->Offset, Data + P->Offset);
		}
		UScriptConfigLocal::Export(P, Data, F->Sections.FindOrAdd(GetConfigSection(Class, P).ToLower()));
	}
	ShareConfig(Shared, Data);
	WriteUserConfig(F);
}

void FUSRuntime::ShareConfig(TConstArrayView<FUSProperty*> Properties, const uint8* Data)
{
	if (Properties.IsEmpty())
	{
		return;
	}
	for (const TPair<FName, FUSLinker*>& KV : Linkers)
	{
		if (!KV.Value)
		{
			continue; // (there is no such package)
		}
		KV.Value->VisitLoadedClasses([&](FUSClass* C)
		{
			for (FUSProperty* P : Properties)
			{
				const FUSClass* Declares = static_cast<const FUSClass*>(P->Outer);
				if (C->Defaults.Num() >= C->PropertiesSize && C->Defaults.GetData() != Data && C->IsChildOf(Declares))
				{
					P->CopyComplete(C->Defaults.GetData() + P->Offset, Data + P->Offset);
				}
			}
		});
	}
}

void FUSRuntime::ResetConfig(FUSClass* Class, const FString& Name)
{
	if (!Class || !Class->EnsureLoaded() || Class->Defaults.Num() < Class->PropertiesSize)
	{
		return;
	}
	// what is compiled into the packages, from the first class on
	TArray<FUSClass*> Chain;
	for (FUSClass* C = Class; C; C = C->GetSuperClass())
	{
		Chain.Add(C);
	}
	TArray<uint8> Values;
	Values.SetNumZeroed(FMath::Max(Class->PropertiesSize, 1));
	for (int32 i = Chain.Num() - 1; i >= 0; --i)
	{
		if (Chain[i]->Linker)
		{
			Chain[i]->Linker->ReadOwnDefaults(Chain[i], Values.GetData());
		}
	}
	// (all of the files first: the table must not move any more)
	const FString System = GameDir / TEXT("System");
	for (const FString& File : { System / TEXT("Default.ini"), System / TEXT("DefUser.ini"), System / TEXT("UT2004.ini"), System / TEXT("User.ini"), UserConfigFile() })
	{
		LoadIni(File);
	}
	FIniFile& Own = IniFiles.FindOrAdd(UserConfigFile());
	FIniFile* Played[] = { LoadIni(System / TEXT("UT2004.ini")), LoadIni(System / TEXT("User.ini")) };
	TArray<FUSProperty*> Shared;
	bool bWrite = false;
	for (FUSProperty* P : Class->AllProps)
	{
		if (!(P->PropertyFlags & USFlags::CPF_Config) || (!Name.IsEmpty() && !P->GetName().Equals(Name, ESearchCase::IgnoreCase)))
		{
			continue;
		}
		const FString Section = GetConfigSection(Class, P);
		ImportConfig(P, Section, Values.GetData(), EConfigSource::Defaults);
		if (TMap<FString, TArray<FString>>* S = Own.Sections.Find(Section.ToLower()))
		{
			bWrite |= UScriptConfigLocal::Has(P, *S, true);
		}
		for (FIniFile* F : Played)
		{
			// (what a player's own UT2004 has saved is still there: ours must say otherwise)
			TMap<FString, TArray<FString>>* S = F ? F->Sections.Find(Section.ToLower()) : nullptr;
			if (S && UScriptConfigLocal::Has(P, *S, false))
			{
				UScriptConfigLocal::Export(P, Values.GetData(), Own.Sections.FindOrAdd(Section.ToLower()));
				bWrite = true;
			}
		}
		P->CopyComplete(Class->Defaults.GetData() + P->Offset, Values.GetData() + P->Offset);
		if (P->PropertyFlags & USFlags::CPF_GlobalConfig)
		{
			Shared.Add(P);
		}
	}
	ShareConfig(Shared, Values.GetData());
	for (const FUSProperty* P : Class->AllProps)
	{
		P->DestroyComplete(Values.GetData() + P->Offset);
	}
	if (bWrite)
	{
		Own.bLoaded = true;
		WriteUserConfig(&Own);
	}
}

void FUSRuntime::SetUserConfigValue(const FString& Section, const FString& Key, const FString& Value)
{
	FIniFile* F = LoadIni(UserConfigFile());
	if (!F)
	{
		F = &IniFiles.FindOrAdd(UserConfigFile());
		F->bLoaded = true;
	}
	TMap<FString, TArray<FString>>& S = F->Sections.FindOrAdd(Section.ToLower());
	if (Value.IsEmpty())
	{
		S.Remove(Key.ToLower());
	}
	else
	{
		S.FindOrAdd(Key.ToLower()) = { Value };
	}
	WriteUserConfig(F);
}

TMap<FString, FString> FUSRuntime::GetUserConfigSection(const FString& Section)
{
	TMap<FString, FString> Out;
	if (FIniFile* F = LoadIni(UserConfigFile()))
	{
		if (const TMap<FString, TArray<FString>>* S = F->Sections.Find(Section.ToLower()))
		{
			for (const TPair<FString, TArray<FString>>& KV : *S)
			{
				if (KV.Value.Num())
				{
					Out.Add(KV.Key, KV.Value.Last());
				}
			}
		}
	}
	return Out;
}

void FUSRuntime::WriteUserConfig(FIniFile* F)
{
	// written whole (section and key names as kept: lower case, which UE2 reads case-insensitively too)
	FString Out;
	for (const TPair<FString, TMap<FString, TArray<FString>>>& Sec : F->Sections)
	{
		Out += TEXT("[") + Sec.Key + TEXT("]\n");
		for (const TPair<FString, TArray<FString>>& KV : Sec.Value)
		{
			for (const FString& V : KV.Value)
			{
				Out += KV.Key + TEXT("=") + V + TEXT("\n");
			}
		}
		Out += TEXT("\n");
	}
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(UserConfigFile()), true);
	FFileHelper::SaveStringToFile(Out, *UserConfigFile());
}

FString FUSRuntime::ResolveObjectName(const FString& Name)
{
	const bool bSystem = Name.StartsWith(TEXT("ini:"), ESearchCase::IgnoreCase);
	if (!bSystem && !Name.StartsWith(TEXT("usr:"), ESearchCase::IgnoreCase)) return Name;
	int32 Dot = INDEX_NONE;
	if (Name.Len() >= 1024 || !Name.FindLastChar(TEXT('.'), Dot) || Dot <= 4 || Dot + 1 >= Name.Len()) return {};
	TArray<FString> Values;
	if (!GetConfigValue(Name.Mid(4, Dot - 4), Name.Mid(Dot + 1), Values, bSystem ? EConfigSource::System : EConfigSource::User)
		|| Values.IsEmpty()) return {};
	// This API resolves object references. No filename, nested config reference,
	// arbitrary console command or unqualified string can be returned to a script.
	const FString Path = Values[0].TrimStartAndEnd();
	if (Path.Len() >= 1024 || !Path.Contains(TEXT(".")) || Path.StartsWith(TEXT("."))
		|| Path.EndsWith(TEXT(".")) || Path.Contains(TEXT(".."))) return {};
	for (TCHAR C : Path)
	{
		if (!FChar::IsAlnum(C) && C != TEXT('_') && C != TEXT('-') && C != TEXT('.')) return {};
	}
	return Path;
}

bool FUSRuntime::GetConfigValue(const FString& Section, const FString& Key, TArray<FString>& OutValues, EConfigSource Source)
{
	auto Read = [&](const FString& File)
	{
		if (FIniFile* F = LoadIni(File))
		{
			if (const TMap<FString, TArray<FString>>* S = F->Sections.Find(Section.ToLower()))
			{
				if (const TArray<FString>* V = S->Find(Key.ToLower()))
				{
					OutValues = *V;
					return true;
				}
			}
		}
		return false;
	};
	const FString System = GameDir / TEXT("System");
	if (Source == EConfigSource::Defaults)
	{
		return Read(System / TEXT("Default.ini")) || Read(System / TEXT("DefUser.ini"));
	}
	// a mod's class with settings in a file of its own ("config(MyMod)": MyMod.ini); what has been changed in the game comes first
	if (const FName* const Own = OwnConfigFiles.Find(Section.ToLower()))
	{
		const FString Leaf = Own->ToString() + TEXT(".ini");
		if (Read(UserConfigFile()) || Read(System / Leaf))
		{
			return true;
		}
		for (const FString& Folder : ExtraFolders)
		{
			if (Read(Folder / TEXT("System") / Leaf))
			{
				return true;
			}
		}
	}
	return (Source != EConfigSource::System && Read(UserConfigFile()))
		|| (Source != EConfigSource::User && (Read(System / TEXT("UT2004.ini")) || Read(System / TEXT("Default.ini"))))
		|| (Source != EConfigSource::System && (Read(System / TEXT("User.ini")) || Read(System / TEXT("DefUser.ini"))));
}

bool FUSRuntime::GetLocalized(const FString& Package, const FString& Section, const FString& Key, FString& OutValue)
{
	// the content cache's copy of the stock file first (<cache>/localization, ArenaConvLocalization.h), then the install
	FString Path = ArenaContent::FindLocalizationFile(Package + TEXT(".int"));
	if (Path.IsEmpty())
	{
		Path = GameDir / TEXT("System") / (Package + TEXT(".int"));
	}
	if (!FPaths::FileExists(Path))
	{
		if (const FString* Extra = ExtraIntFiles.Find((Package + TEXT(".int")).ToLower()))
		{
			Path = *Extra;
		}
	}
	if (!FPaths::FileExists(Path))
	{
		for (const FString& Folder : ExtraFolders)
		{
			TArray<FString> Found;
			IFileManager::Get().FindFilesRecursive(Found, *Folder, *(Package + TEXT(".int")), true, false);
			if (Found.Num())
			{
				Path = Found[0];
				break;
			}
		}
	}
	FIniFile* F = LoadIni(Path);
	if (!F)
	{
		return false;
	}
	const TMap<FString, TArray<FString>>* S = F->Sections.Find(Section.ToLower());
	const TArray<FString>* V = S ? S->Find(Key.ToLower()) : nullptr;
	if (!V || V->Num() == 0)
	{
		return false;
	}
	OutValue = V->Last();
	// .int values are usually quoted
	if (OutValue.Len() >= 2 && OutValue.StartsWith(TEXT("\"")) && OutValue.EndsWith(TEXT("\"")))
	{
		OutValue = OutValue.Mid(1, OutValue.Len() - 2);
	}
	return true;
}
#endif // OPENUT2K4_USCRIPT_ENABLED
