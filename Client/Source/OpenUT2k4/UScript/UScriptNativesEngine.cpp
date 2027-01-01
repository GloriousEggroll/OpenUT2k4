// UScript natives of Engine classes (Actor, LevelInfo, GameInfo, Controller, ...), bridged to the game world.
// Values are UE2 units; FUSGameWorld converts at the bridge.

#include "UScriptCore.h"
#if OPENUT2K4_USCRIPT_ENABLED
#include "UScriptRuntime.h"
#include "UScriptWorld.h"
#include "UScriptBridge.h"
#include "UScriptPresentation.h"
#include "../Convert/ArenaConvPackage.h"
#include "../ArenaCharacter.h"
#include "../ArenaDamage.h"
#include "../ArenaGameMode.h"
#include "../ArenaMarks.h"
#include "../ArenaPawnAnim.h"
#include "../ArenaProjectors.h"
#include "../ArenaRagdoll.h"
#include "../ArenaSounds.h"
#include "../ArenaUE2World.h"
#include "../ArenaWorldZones.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "CollisionQueryParams.h"
#include "GameFramework/Controller.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundBase.h"
#include "../ArenaRuntimeContent.h"
#include "../Net/UE2NetCDKey.h"
#include "../Net/UE2NetModContent.h"
#include "../Net/UE2NetModMenus.h"
#include "../Net/UE2NetPackageMap.h"
#include "Misc/SecureHash.h"
#include "Misc/Paths.h"
#include "Misc/Parse.h"

void USActors::SetBase(FUSObject* Actor, FUSObject* NewBase)
{
	FUSObject* const Old = USProps().Base.Get<FUSObject*>(Actor);
	static const FName Attached(TEXT("Attached"));
	const auto GetList = [](FUSObject* Of) -> FUSScriptArray*
	{
		const FUSProperty* P = Of && Of->Data && (Of->Flags & USF_Actor) ? Of->FindProperty(Attached) : nullptr;
		return P && P->Type == EUSType::Array && P->Inner && P->Inner->ElementSize == int32(sizeof(FUSObject*)) ? reinterpret_cast<FUSScriptArray*>(Of->Data + P->Offset) : nullptr;
	};
	if (FUSScriptArray* List = GetList(Old))
	{
		// (those that are gone leave an empty place)
		FUSObject** Items = reinterpret_cast<FUSObject**>(List->Data);
		int32 Num = 0;
		for (int32 i = 0; i < List->Num; ++i)
		{
			if (Items[i] && Items[i] != Actor)
			{
				Items[Num++] = Items[i];
			}
		}
		List->Num = Num;
	}
	USProps().Base.Set<FUSObject*>(Actor, NewBase);
	if (FUSScriptArray* List = GetList(NewBase))
	{
		if (List->Num >= List->Max)
		{
			List->Max = List->Num + 4;
			List->Data = static_cast<uint8*>(FMemory::Realloc(List->Data, List->Max * sizeof(FUSObject*), 16));
		}
		reinterpret_cast<FUSObject**>(List->Data)[List->Num++] = Actor;
	}
}

namespace
{
	FORCEINLINE FUSObject* Live(FUSObject* O) { return (O && !O->IsPendingKill()) ? O : nullptr; }

	/** The script world of an object (FUSGameWorld when it lives in a game world). */
	FUSGameWorld* GW(FUSObject* O)
	{
		return (O && O->World) ? O->World->AsGameWorld() : nullptr;
	}

	UWorld* UW(FUSObject* O)
	{
		FUSGameWorld* W = GW(O);
		return W ? W->GetUWorld() : (O && O->World ? O->World->GetPresentationWorld() : nullptr);
	}

	bool IsClass(FUSObject* O)
	{
		return O && (O->Flags & USF_Field) && O->Class && O->Class->Name == TEXT("Class");
	}

	FUSVector Loc(FUSObject* O) { return USProps().Location.Get<FUSVector>(O); }

	// ObjectPool is script on 3369 and native on 3374. Keep the actual Objects
	// array in the reflected instance so script reads and collection see it.
	static FUSScriptArray* PoolObjects(FUSObject* Self)
	{
		FUSProperty* P = Self && Self->Data ? Self->FindProperty(TEXT("Objects")) : nullptr;
		return P && P->Type == EUSType::Array && P->Inner && P->Inner->Type == EUSType::Object
			&& P->Inner->ElementSize == sizeof(FUSObject*) ? reinterpret_cast<FUSScriptArray*>(Self->Data + P->Offset) : nullptr;
	}

	US_NATIVE(AllocateObject)
	{
		USP_GET_OBJECT(ClassObj); USP_FINISH;
		FUSScriptArray* Pool = PoolObjects(Self);
		if (Result) US_RESULT(FUSObject*) = nullptr;
		if (!Pool || !IsClass(ClassObj)) return;
		FUSObject** Items = reinterpret_cast<FUSObject**>(Pool->Data);
		// The patched engine reuses the most recently freed object of this class.
		for (int32 I = Pool->Num - 1; I >= 0; --I)
		{
			FUSObject* Obj = Items[I];
			if (!Obj || Obj->IsPendingKill() || Obj->Class != ClassObj) continue;
			--Pool->Num;
			FMemory::Memmove(Items + I, Items + I + 1, sizeof(FUSObject*) * (Pool->Num - I));
			Items[Pool->Num] = nullptr;
			if (Result) US_RESULT(FUSObject*) = Obj;
			return;
		}
		FUSObject* Obj = USVM::ConstructScriptObject(Self, Stack, ClassObj, Self->Outer);
		if (Result) US_RESULT(FUSObject*) = Obj;
	}

	US_NATIVE(FreeObject)
	{
		USP_GET_OBJECT(Obj); USP_FINISH;
		FUSScriptArray* Pool = PoolObjects(Self);
		if (!Obj)
		{
			USVM::ScriptWarn(&Stack, TEXT("ObjectPool.FreeObject: Tried to free None object."));
			return;
		}
		if (!Pool || Pool->Num >= (1 << 24)) return;
		if (Pool->Num == Pool->Max)
		{
			Pool->Max = FMath::Clamp(Pool->Max * 2, 4, 1 << 24);
			Pool->Data = static_cast<uint8*>(FMemory::Realloc(Pool->Data, sizeof(FUSObject*) * Pool->Max, 16));
		}
		reinterpret_cast<FUSObject**>(Pool->Data)[Pool->Num++] = Obj;
	}

	US_NATIVE(ShrinkPool)
	{
		USP_FINISH;
		if (FUSScriptArray* Pool = PoolObjects(Self))
		{
			FMemory::Free(Pool->Data);
			*Pool = FUSScriptArray();
		}
	}

	/** Runs an actor iterator over these. */
	void IterateOver(const TArray<FUSObject*>& Actors, FUSFrame& Stack, FUSObject** Out, FUSClass* BaseClass, TFunctionRef<bool(FUSObject*)> Filter)
	{
		int32 I = 0;
		USRunIterator(Stack, [&]() -> bool
		{
			while (I < Actors.Num())
			{
				FUSObject* A = Actors[I++];
				if (Live(A) && (!BaseClass || A->IsA(BaseClass)) && Filter(A))
				{
					*Out = A;
					return true;
				}
			}
			*Out = nullptr;
			return false;
		});
	}

	/** The same over a snapshot of the world's actors. */
	void IterateActors(FUSObject* Self, FUSFrame& Stack, FUSObject** Out, FUSClass* BaseClass, TFunctionRef<bool(FUSObject*)> Filter)
	{
		FUSWorld* W = Self ? Self->World : nullptr;
		TArray<FUSObject*> Snapshot;
		if (FUSGameWorld* G = GW(Self))
		{
			Snapshot = G->GetActors();
		}
		else if (W)
		{
			FUSObject* Level = (Self->Flags & USF_Actor) ? USProps().Level.Get<FUSObject*>(Self) : nullptr;
			for (FUSObject* O : W->GetObjects())
			{
				if ((O->Flags & USF_Actor) && (!Level || USProps().Level.Get<FUSObject*>(O) == Level))
				{
					Snapshot.Add(O);
				}
			}
		}
		IterateOver(Snapshot, Stack, Out, BaseClass, Filter);
	}

	/** Actor.bTraceWater: its traces end at water too. */
	bool IsWaterTraced(const FUSObject* Self)
	{
		static const FName Name(TEXT("bTraceWater"));
		const FUSProperty* P = Self && Self->Data ? Self->FindProperty(Name) : nullptr;
		return P && *reinterpret_cast<const uint32*>(Self->Data + P->Offset) != 0;
	}

	FCollisionQueryParams TraceParams(FUSObject* Self, bool bComplex)
	{
		FCollisionQueryParams Params(SCENE_QUERY_STAT(UScriptTrace), bComplex);
		if (FUSGameWorld* G = GW(Self))
		{
			if (AActor* Ignore = G->GetLinkedActor(Self))
			{
				Params.AddIgnoredActor(Ignore);
			}
		}
		else if (const AActor* Native = Self && Self->World ? Self->World->GetPresentationActor(Self) : nullptr)
		{
			TArray<AActor*> Riders;
			Native->GetAttachedActors(Riders, true, true);
			Params.AddIgnoredActor(Native);
			Params.AddIgnoredActors(Riders);
		}
		return Params;
	}

	/**
	 * The players in the way of a trace, when nothing was met before: Hit is that of the rest then (bMet: it has one). Who traces is not in his own way, nor
	 * is who has him (the one that holds a weapon), nor who does not want to be met.
	 */
	bool MeetPlayers(FUSObject* Self, const FVector& From, const FVector& To, const FVector& Extent, bool bMet, FHitResult& Hit)
	{
		FUSGameWorld* G = GW(Self);
		TArray<const AActor*, TInlineAllocator<8>> Own;
		for (FUSObject* O = Self; O && Own.Num() < 8; O = USProps().Owner.Get<FUSObject*>(O))
		{
			Own.Add(G ? G->GetLinkedActor(O) : Self->World->GetPresentationActor(O));
		}
		const TCHAR* const Flag = Extent.IsZero() ? TEXT("bBlockZeroExtentTraces") : TEXT("bBlockNonZeroExtentTraces");
		double Time = 1.0;
		FVector Normal;
		const AArenaCharacter* Player = ArenaDamage::TracePlayers(UW(Self), From, To, Extent, [&](const AArenaCharacter& Who)
		{
			static const FName Pawn(TEXT("Pawn"));
			FUSObject* O = Own.Contains(&Who) ? nullptr : G ? G->ProxyForPawn(const_cast<AArenaCharacter*>(&Who), false) : Self->World->GetHitActor(&Who);
			return Own.Contains(&Who) || (O && O->IsA(Pawn) && USValues::Read<uint32>(O, Flag, 1u) == 0);
		}, false, Time, Normal);
		if (!Player || (bMet && Hit.Time <= Time))
		{
			return bMet;
		}
		// (it says a thousandth of the way less; PlaceOf takes half a unit off)
		Hit = FHitResult(const_cast<AArenaCharacter*>(Player), nullptr, FMath::Lerp(From, To, FMath::Max(Time - 0.001, 0.0)) + (To - From).GetSafeNormal() * 0.5 * ArenaUE2World::Scale, Normal);
		Hit.Time = float(Time);
		return true;
	}

	/** Without bActors it meets the level alone. */
	bool LineTrace(FUSObject* Self, const FUSVector& Start, const FUSVector& End, FHitResult& Hit, bool bActors, bool bForMaterial = false)
	{
		const UWorld* World = UW(Self);
		if (!World)
		{
			return false;
		}
		const FVector From = USUnits::FromUE2(Start), To = USUnits::FromUE2(End);
		FCollisionQueryParams Params = TraceParams(Self, true);
		Params.bReturnFaceIndex = bForMaterial;
		for (TActorIterator<AArenaCharacter> It(World); It && bActors; ++It)
		{
			Params.AddIgnoredActor(*It);
		}
		// (one that ends right on a surface has not met it)
		const bool bMet = (bActors ? ArenaDamage::TraceShot(World, From, To, Params, Hit) : ArenaDamage::TraceLevel(World, From, To, Params, Hit))
			&& (Hit.bStartPenetrating || FVector::DistSquared(Hit.ImpactPoint, To) > FMath::Square(0.01));
		if (bMet)
		{
			// (PlaceOf takes half a unit off)
			Hit.ImpactPoint = FVector(Hit.ImpactPoint) - (To - From).GetSafeNormal() * (ArenaDamage::GetLineGap(Hit) - 0.5 * ArenaUE2World::Scale);
		}
		return bActors ? MeetPlayers(Self, From, To, FVector::ZeroVector, bMet, Hit) : bMet;
	}

	/** The same with an Extent: a box that does not turn, against what stops cameras. Without bActors it meets the level alone. */
	bool BoxTrace(FUSObject* Self, const FUSVector& Start, const FUSVector& End, const FUSVector& Extent, bool bActors, FHitResult& Hit)
	{
		UWorld* World = UW(Self);
		if (!World)
		{
			return false;
		}
		const FVector Half = Extent.ToFVector().GetAbs() * ArenaUE2World::Scale, From = USUnits::FromUE2(Start), To = USUnits::FromUE2(End);
		FCollisionQueryParams Params = TraceParams(Self, false);
		TArray<AActor*> Known;
		double Time = 1.0;
		FVector Normal = FVector::ZeroVector;
		AActor* InWay = !GW(Self) && Self->World ? Self->World->FindInWay(Self, From, To, Half, Known, Time, Normal) : nullptr;
		Params.AddIgnoredActors(Known);
		// (HitLocation is the middle of the box; PlaceOf takes half a unit off)
		const FVector More = (To - From).GetSafeNormal() * 0.5 * ArenaUE2World::Scale;
		bool bMet = ArenaDamage::TraceBox(World, From, To, Half, Params, Hit, bActors, Self->Class ? Self->Class->GetPathName() : FString());
		Hit.ImpactPoint = Hit.Location + More;
		if (bActors && InWay && (!bMet || Time < Hit.Time))
		{
			Hit = FHitResult(InWay, nullptr, FMath::Lerp(From, To, Time) + More, Normal);
			Hit.Time = float(Time);
			bMet = true;
		}
		return bActors ? MeetPlayers(Self, From, To, Half, bMet, Hit) : bMet;
	}
}

namespace USEngineNatives
{
	US_NATIVE(GetStatsIdentifier)
	{
		USP_GET_OBJECT(Controller);
		USP_FINISH;
		// GameStats uses three tab-separated fields. Only our local controller
		// has a login identity on this client. Keep stats credentials in the connection.
		const bool bLocal = Controller && Controller->World && Controller->World->GetLocalPlayerController() == Controller;
		US_RESULT(FString) = bLocal ? UE2NetCDKey::ComputeAuthHash() + TEXT("\t\t") : FString(TEXT("\t\t"));
	}

	void GetPlayerIDHash(FUSObject*, FUSFrame& Stack, void* Result)
	{
		USP_FINISH;
		const FString AuthHash = UE2NetCDKey::ComputeAuthHash();
		US_RESULT(FString) = FMD5::HashAnsiString(*(FString(TEXT("1230asadkgjk358dmvmbjt6838320yjkdhnchjg4958")) + AuthHash)).ToLower();
	}

	static void AppendMd5Int(FMD5& Md5, uint32 Value)
	{
		Md5.Update(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
	}

	static FString PackageGuidString(const FConvPackage& Package)
	{
		if (!Package.Buf() || Package.Version < 68 || Package.BufSize() < 52)
		{
			return FString();
		}
		uint32 Guid[4];
		FMemory::Memcpy(Guid, Package.Buf() + 36, sizeof(Guid));
		return FString::Printf(TEXT("%08X%08X%08X%08X"), Guid[0], Guid[1], Guid[2], Guid[3]);
	}

	// A UE2 file command starts in the virtual System directory. A configured
	// search path can end in a slash and a caller can add a second one.
	// Accept redundant separators and "." only. Never resolve parent traversals
	// against the host, including absolute paths and UNC names.
	static bool NormalizeGameRequest(FString& Path)
	{
		Path.ReplaceInline(TEXT("\\"), TEXT("/"), ESearchCase::CaseSensitive);
		if (Path.IsEmpty() || Path.Len() > 255 || Path.StartsWith(TEXT("/")) || Path.EndsWith(TEXT("/"))
			|| Path.Contains(TEXT(":")) || Path.Contains(TEXT("\""))) return false;
		if (!Path.Contains(TEXT("/"))) return Path != TEXT(".") && Path != TEXT("..");
		TArray<FString> Parts;
		Path.ParseIntoArray(Parts, TEXT("/"), true);
		Parts.Remove(TEXT("."));
		if (Parts.Num() == 1 && Parts[0] != TEXT(".."))
		{
			Path = TEXT("../System/") + Parts[0];
			return true;
		}
		if (Parts.Num() != 3 || Parts[0] != TEXT("..") || Parts[1] == TEXT("..") || Parts[2] == TEXT("..")) return false;
		Path = FString::Join(Parts, TEXT("/"));
		return true;
	}

	static FString SecurityFilePath(const FString& RequestedPath, FUSRuntime& Runtime)
	{
		FString Normalized = RequestedPath;
		if (!NormalizeGameRequest(Normalized)) return {};
		// File queries open a filename relative to System. Only a package
		// query searches all folders and supplies the extension.
		if (!Normalized.Contains(TEXT("/"))) Normalized = TEXT("../System/") + Normalized;
		// A downloaded script may request this operation. Only read files indexed as game packages.
		const FString Base = FPaths::GetBaseFilename(Normalized);
		const FString Extension = FPaths::GetExtension(Normalized, true);
		if (Extension.IsEmpty()) return {};
		if (Normalized.Equals(TEXT("../System/Packages.md5"), FUSRuntime::FilePathCase))
		{
			const FUSLinker* Database = Runtime.GetValidationPackage();
			if (!Database || !Database->Pkg) return {};
			FUE2PackageHeader Header;
			const FString& Path = Database->Pkg->PathOnDisk;
			return UE2ReadPackageHeader(Path, Header) ? Path : FString();
		}
		if (Extension.Equals(TEXT(".uxx"), ESearchCase::IgnoreCase))
		{
			FGuid Guid;
			if (!UE2GuidFromString(Base, Guid) || !Guid.IsValid()) return FString();
			for (const FUSLinker* L : Runtime.GetLoadedLinkers())
			{
				if (!L || !L->Pkg || !FUSRuntime::IsGamePackage(L->Pkg->PathOnDisk)) continue;
				const FString& Path = L->Pkg->PathOnDisk;
				if (!Normalized.Equals(FUSRuntime::GamePackagePath(Path), FUSRuntime::FilePathCase)) continue;
				FUE2PackageHeader Header;
				return UE2ReadPackageHeader(Path, Header) && Header.Guid == Guid ? Path : FString();
			}
			return FString();
		}
		// FindPackageFile prefers the live linker over any shadowed copy.
		const FString Indexed = Runtime.FindPackageFile(Base);
		if (!FUSRuntime::IsGamePackage(Indexed) || !Normalized.Equals(FUSRuntime::GamePackagePath(Indexed), FUSRuntime::FilePathCase))
		{
			return FString();
		}
		FUE2PackageHeader Header;
		return UE2ReadPackageHeader(Indexed, Header) ? Indexed : FString();
	}

	static FString ReadGameFileDigest(const FString& Request)
	{
		const FString Path = SecurityFilePath(Request, FUSRuntime::Get());
		if (Path.IsEmpty()) return {};
		TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Path));
		if (!Reader || Reader->TotalSize() <= 0) return {};
		// Stream large maps and textures without a second package-sized allocation.
		const FMD5Hash Digest = FMD5Hash::HashFileFromArchive(Reader.Get());
		return Digest.IsValid() && !Reader->IsError() ? BytesToHex(Digest.GetBytes(), Digest.GetSize()).ToLower() : FString();
	}

	static FConvPackage* FindSecurityPackage(FUSRuntime& Runtime, const FString& PackageName)
	{
		const FName Wanted(*PackageName);
		for (FUSLinker* Linker : Runtime.GetLoadedLinkers())
		{
			if (Linker && Linker->Pkg && Linker->PackageName == Wanted)
			{
				return Linker->Pkg;
			}
		}
		return nullptr;
	}

	static void ReadPackageValidation(FUSRuntime& Runtime, TArray<TPair<FString, FString>>& OutEntries)
	{
		FUSLinker* Linker = Runtime.GetValidationPackage();
		if (!Linker || !Linker->Pkg) return;
		FConvPackage& Database = *Linker->Pkg;
		for (int32 ExportIndex : Database.ExportsOfClass({ TEXT("PackageCheckInfo") }))
		{
			FConvObject* Record = Database.GetObject(ExportIndex);
			if (!Record)
			{
				continue;
			}
			FConvReader Reader = Record->NativeReader();
			const FString Guid = Reader.FString_();
			// UE2 serializes a TArray length as AR_INDEX, even when its elements are strings.
			const int32 Count = Reader.Index();
			if (Reader.bError || Count < 0 || Count > 4096)
			{
				continue;
			}
			for (int32 Index = 0; Index < Count && !Reader.bError; ++Index)
			{
				const FString AllowedId = Reader.FString_();
				if (!Reader.bError)
				{
					OutEntries.Emplace(Guid, AllowedId);
				}
			}
		}
	}

	static FString QuickPackageMd5(const FConvPackage& Package)
	{
		const uint8* Bytes = Package.Buf();
		if (!Bytes || Package.BufSize() < 56 || Package.Version < 68)
		{
			return FString();
		}
		uint32 Header[13];
		FMemory::Memcpy(Header, Bytes, sizeof(Header));
		if (Header[3] > uint32(Package.Names.Num()))
		{
			return FString();
		}
		FMD5 Md5;
		for (int32 I : { 0, 1, 2, 3, 4, 5, 6, 7, 8 })
		{
			AppendMd5Int(Md5, Header[I]);
		}
		for (int32 I = 0; I < 4; ++I)
		{
			uint32 GuidPart;
			FMemory::Memcpy(&GuidPart, Bytes + 36 + I * 4, 4);
			AppendMd5Int(Md5, GuidPart);
		}
		FConvReader Summary(Bytes, 52, Package.BufSize());
		const int32 NumGenerations = Summary.I32();
		if (NumGenerations < 0 || NumGenerations > 4096 || 56LL + int64(NumGenerations) * 8 > Package.BufSize())
		{
			return FString();
		}
		for (int32 I = 0; I < NumGenerations; ++I)
		{
			AppendMd5Int(Md5, Summary.U32());
			AppendMd5Int(Md5, Summary.U32());
		}
		FConvReader Names(Bytes, Header[4], Package.BufSize());
		for (int32 I = 0; I < int32(Header[3]); ++I)
		{
			Names.FString_();
			const uint32 Flags = Names.U32();
			if (Names.bError)
			{
				return FString();
			}
			AppendMd5Int(Md5, Flags);
			const FString& Name = Package.Names[I];
			for (int32 J = 0; J < 2; ++J)
			{
				const uint16 Ch = J < Name.Len() ? uint16(Name[J]) : 0;
				Md5.Update(reinterpret_cast<const uint8*>(&Ch), sizeof(Ch));
			}
		}
		uint8 Digest[16];
		Md5.Final(Digest);
		FString Out;
		for (uint8 B : Digest)
		{
			Out += FString::Printf(TEXT("%02x"), B);
		}
		return Out;
	}

	static FString QuickPackageMd5FromDisk(const FConvPackage& Package, FString* OutGuid = nullptr)
	{
		if (Package.PathOnDisk.IsEmpty())
		{
			return FString();
		}
		FConvPackage DiskPackage(Package.PathOnDisk, Package.Manager);
		FString Error;
		if (!DiskPackage.Open(Error)) return {};
		// A file can be updated while its previous generation is still mapped.
		// Both parts of a disk query must describe the same open file.
		if (OutGuid) *OutGuid = PackageGuidString(DiskPackage);
		return QuickPackageMd5(DiskPackage);
	}

	static FUSFunction* FindLoadedSecurityFunction(const FUSRuntime& Runtime, const FString& Path)
	{
		int32 Dot = INDEX_NONE;
		Path.FindLastChar(TEXT('.'), Dot);
		const FName Name(*Path.Mid(Dot + 1), FNAME_Find);
		if (Name.IsNone())
		{
			return nullptr;
		}

		// UE2 iterates existing objects. Even GetExport with loading disabled creates shells.
		constexpr uint32 Required = USF_Field | USF_Loaded;
		for (FUSObject* Obj : Runtime.GetMetadata())
		{
			if (Obj && Obj->Name == Name && (Obj->Flags & Required) == Required
				&& !(Obj->Flags & (USF_LoadFailed | USF_PendingKill))
				&& Obj->Class && Obj->Class->Name == TEXT("Function")
				&& Obj->GetPathName().Equals(Path, ESearchCase::IgnoreCase))
			{
				return static_cast<FUSFunction*>(Obj);
			}
		}
		return nullptr;
	}

	static FString SerializedFunctionMd5(FUSFunction* Function)
	{
		if (!Function || Function->Script.IsEmpty())
		{
			return FString();
		}
		const FString Digest = FMD5::HashBytes(Function->Script.GetData(), Function->Script.Num());
		return Digest.ToLower();
	}

	static bool IsValidSecurityCallback(const FUSFunction& Callback)
	{
		if (!(Callback.Flags & USF_Loaded) || (Callback.Flags & USF_LoadFailed)
			|| Callback.Parms.Num() != 2 || Callback.ReturnProperty || Callback.ParmsSize > Callback.PropertiesSize)
		{
			return false;
		}

		// ServerCallback(int, string) is positional. An override may rename either argument.
		const FUSProperty* Type = Callback.Parms[0];
		const FUSProperty* Data = Callback.Parms[1];
		return Type && Data && Type->Type == EUSType::Int && Data->Type == EUSType::Str
			&& !((Type->PropertyFlags | Data->PropertyFlags) & USFlags::CPF_OutParm)
			&& Type->ArrayDim == 1 && Data->ArrayDim == 1
			&& Type->ElementSize == sizeof(int32) && Data->ElementSize == sizeof(FString)
			&& Type->Offset >= 0 && Type->Offset % alignof(int32) == 0
			&& int64(Type->Offset) + Type->ElementSize <= Data->Offset && Data->Offset % alignof(FString) == 0
			&& int64(Data->Offset) + Data->ElementSize <= Callback.ParmsSize;
	}

	void SecurityNativePerform(FUSObject* Self, FUSFrame& Stack, void*)
	{
		USP_GET_INT(SecType);
		USP_GET_STR(Param1);
		USP_GET_STR(Param2);
		USP_FINISH;

		FString Data;
		bool bSuccess = false;
		if (SecType == 2)
		{
			Data = ReadGameFileDigest(Param1);
			bSuccess = !Data.IsEmpty();
			if (!bSuccess) Data = TEXT("File was not found");
		}
		else if (SecType == 1)
		{
			Data = SerializedFunctionMd5(FindLoadedSecurityFunction(FUSRuntime::Get(), Param1));
			bSuccess = !Data.IsEmpty();
			if (!bSuccess)
			{
				Data = TEXT("Function Not Found");
			}
		}
		else if (SecType == 0 || SecType == 5 || SecType == 6)
		{
			FUSRuntime& Runtime = FUSRuntime::Get();
			FConvPackage* Package = FindSecurityPackage(Runtime, Param1);
			if (Package)
			{
				if (SecType == 6)
				{
					Data = PackageGuidString(*Package);
					bSuccess = !Data.IsEmpty();
				}
				else if (SecType == 0)
				{
					Data = QuickPackageMd5FromDisk(*Package);
					bSuccess = !Data.IsEmpty();
				}
				else
				{
					Data = QuickPackageMd5(*Package);
					bSuccess = !Data.IsEmpty();
				}
			}
			if (!bSuccess)
			{
				Data = TEXT("Package Not Loaded");
			}
		}
		else if (SecType == 3 || SecType == 4)
		{
			// UE2 keeps the last reported index. Op 3 restarts at the first package,
			// and op 4 concatenates all remaining names in one callback.
			static int32 CurrentLinker = 0;
			const TArray<FUSLinker*>& Linkers = FUSRuntime::Get().GetLoadedLinkers();
			if (SecType == 3) CurrentLinker = 0;
			const int32 Start = SecType == 3 ? 0 : CurrentLinker + 1;
			for (int32 I = Start; I < Linkers.Num(); ++I)
			{
				const FUSLinker* Linker = Linkers[I];
				if (!Linker || !Linker->Pkg || !Linker->PackageObject) continue;
				Data += Linker->PackageObject->GetName();
				CurrentLinker = I;
				if (SecType == 3) break;
			}
			bSuccess = true;
		}
		else
		{
			Data = FString::Printf(TEXT("Unsupported security operation %d"), SecType);
		}

		FUSFunction* Callback = USVM::FindFunction(Self, TEXT("ServerCallback"));
		if (!Callback || !Self->World)
		{
			UE_LOG(LogUScript, Warning, TEXT("%s: Security.NativePerform cannot report result for operation %d"), *Stack.Describe(), SecType);
			return;
		}
		if (!IsValidSecurityCallback(*Callback))
		{
			UE_LOG(LogUScript, Warning, TEXT("%s: Security.ServerCallback requires (int, string)"), *Stack.Describe());
			return;
		}
		FUSParms Args(Callback);
		Args.Int(bSuccess && SecType != 5 && SecType != 6 ? SecType : 255).Str(Data).Call(Self);
	}

	void SecurityLocalPerform(FUSObject* Self, FUSFrame& Stack, void*)
	{
		USP_GET_INT(SecType);
		USP_GET_STR(Param1);
		USP_GET_STR(Param2);
		USP_GET_ARRAY_REF(Results, ResultsProp);
		USP_FINISH;
		TArray<FString> Values;
		FUSRuntime& Runtime = FUSRuntime::Get();
		if (SecType == 1)
		{
			const FString Hash = SerializedFunctionMd5(FindLoadedSecurityFunction(Runtime, Param1));
			if (!Hash.IsEmpty()) Values.Add(Hash);
		}
		else if (SecType == 2)
		{
			FString Hash = ReadGameFileDigest(Param1);
			if (!Hash.IsEmpty()) Values.Add(MoveTemp(Hash));
		}
		else if (SecType == 3)
		{
			for (FUSLinker* Linker : Runtime.GetLoadedLinkers())
			{
				FConvPackage* Package = Linker ? Linker->Pkg : nullptr;
				if (Package)
				{
					const FString Hash = QuickPackageMd5(*Package);
					const FString Guid = PackageGuidString(*Package);
					if (!Hash.IsEmpty() && !Guid.IsEmpty())
					{
						bool bLinksToCode = false;
						for (int32 Index = 0; Index < Package->Exports.Num(); ++Index)
						{
							if (Package->ExportClassName(Index).Equals(TEXT("Function"), ESearchCase::IgnoreCase))
							{
								bLinksToCode = true;
								break;
							}
						}
						Values.Add(FString::Printf(TEXT("%s:%s:%s:%d"), *Linker->PackageName.ToString(), *Guid, *Hash, int32(bLinksToCode)));
					}
				}
			}
		}
		else if (SecType == 0 || SecType == 5 || SecType == 6)
		{
			FConvPackage* Package = FindSecurityPackage(Runtime, Param1);
			if (Package)
			{
				if (SecType == 6)
				{
					const FString Guid = PackageGuidString(*Package);
					if (!Guid.IsEmpty())
					{
						Values.Add(Guid);
					}
				}
				else if (SecType == 0)
				{
					FString Guid;
					const FString Hash = QuickPackageMd5FromDisk(*Package, &Guid);
					if (!Hash.IsEmpty() && !Guid.IsEmpty()) Values.Add(Guid + Hash);
				}
				else
				{
					const FString Hash = QuickPackageMd5(*Package);
					if (!Hash.IsEmpty()) Values.Add(Hash);
				}
			}
		}
		else if (SecType == 4 || SecType == 7)
		{
			TArray<TPair<FString, FString>> Entries;
			ReadPackageValidation(Runtime, Entries);
			if (SecType == 4)
			{
				for (const TPair<FString, FString>& Entry : Entries)
				{
					Values.Add(Entry.Key + TEXT(":") + Entry.Value);
				}
			}
			else
			{
				FConvPackage* Package = FindSecurityPackage(Runtime, Param1);
				const FString Guid = Package ? PackageGuidString(*Package) : FString();
				if (!Guid.IsEmpty())
				{
					for (const TPair<FString, FString>& Entry : Entries)
					{
						if (Entry.Key.Equals(Guid, ESearchCase::IgnoreCase))
						{
							Values.Add(Entry.Value);
						}
					}
				}
			}
		}
		else if (SecType == 100)
		{
			// UInput exposes the complete alias array, including unused slots.
			// Read the same device properties as GetPropertyText.
			FUSObject* Device = FUSWorld::ForCall(Self, Stack).GetInputDevice();
			FUSProperty* Array = Device && Device->Data ? Device->FindProperty(TEXT("Aliases")) : nullptr;
			FUSStruct* Entry = Array && Array->Type == EUSType::Struct ? Array->Struct : nullptr;
			FUSProperty* Name = Entry ? Entry->FindPropertyByName(TEXT("Alias")) : nullptr;
			FUSProperty* Command = Entry ? Entry->FindPropertyByName(TEXT("Command")) : nullptr;
			if (Name && Command && Name->Type == EUSType::Name && Command->Type == EUSType::Str)
			{
				for (int32 I = 0; I < Array->ArrayDim; ++I)
				{
					const uint8* Slot = Device->Data + Array->Offset + I * Array->ElementSize;
					FString& Line = Values.AddDefaulted_GetRef();
					Name->ExportText(Line, Slot + Name->Offset, true);
					Line += TEXT(" = [");
					Command->ExportText(Line, Slot + Command->Offset, true);
					Line += TEXT("]");
				}
			}
		}
		else if (SecType == 101)
		{
			UE2NetModMenus::GetInputBindings(UW(Self), Values);
		}
		if (ResultsProp && ResultsProp->Type == EUSType::Array)
		{
			ResultsProp->DestroySingle(&ResultsTemp);
			ResultsProp->DestroySingle(Results);
		}
		else if (Results->Data)
		{
			for (int32 I = 0; I < Results->Num; ++I) reinterpret_cast<FString*>(Results->Data)[I].~FString();
			FMemory::Free(Results->Data);
			*Results = FUSScriptArray();
		}
		if (!Values.IsEmpty())
		{
			Results->Data = static_cast<uint8*>(FMemory::Malloc(sizeof(FString) * Values.Num(), 16));
			Results->Num = Results->Max = Values.Num();
			for (int32 I = 0; I < Values.Num(); ++I) new (reinterpret_cast<FString*>(Results->Data) + I) FString(Values[I]);
		}
	}

	US_NATIVE(InitWeaponFires)
	{
		USP_FINISH;
		FUSProperty* Modes = Self && Self->Data ? Self->FindProperty(TEXT("FireMode")) : nullptr;
		if (!Modes || Modes->Type != EUSType::Object) return;
		for (int32 I = 0; I < Modes->ArrayDim; ++I)
		{
			FUSObject* Mode = *reinterpret_cast<FUSObject**>(Self->Data + Modes->Offset + I * Modes->ElementSize);
			if (Live(Mode) && Mode->IsA(TEXT("WeaponFire"))) Mode->InitExecution();
		}
	}

	// ---- spawning / destruction ----
	US_NATIVE(Spawn)
	{
		USP_GET_OBJECT(ClassObj);
		USP_GET_OBJECT_OPTX(SpawnOwner, nullptr);
		USP_GET_NAME_OPTX(SpawnTag, NAME_None);
		USP_GET_VECTOR_OPTX(SpawnLocation, Loc(Self));
		USP_GET_ROTATOR_OPTX(SpawnRotation, USProps().Rotation.Get<FUSRotator>(Self));
		USP_FINISH;
		FUSObject* Spawned = nullptr;
		if (IsClass(ClassObj) && Self && Self->World)
		{
			Spawned = Self->World->SpawnActor(static_cast<FUSClass*>(ClassObj), Live(SpawnOwner), SpawnTag, &SpawnLocation, &SpawnRotation, Self);
		}
		US_RESULT(FUSObject*) = Spawned;
	}

	US_NATIVE(Destroy)
	{
		USP_FINISH;
		US_RESULT(uint32) = (Self && Self->World && Self->World->DestroyActor(Self)) ? 1u : 0u;
	}

	US_NATIVE(ActorError)
	{
		USP_GET_STR(S);
		USP_FINISH;
		UE_LOG(LogUScript, Warning, TEXT("%s: Error: %s (actor destroyed)"), *Stack.Describe(), *S);
		if (Self && Self->World)
		{
			Self->World->DestroyActor(Self);
		}
	}

	US_NATIVE(SetTimer)
	{
		USP_GET_FLOAT(Rate);
		USP_GET_UBOOL(bLoop);
		USP_FINISH;
		FUSEngineProps& P = USProps();
		P.TimerCounter.Set<float>(Self, 0.f);
		P.TimerRate.Set<float>(Self, Rate);
		P.bTimerLoop.Set<uint32>(Self, bLoop ? 1u : 0u);
	}

	// ---- latent ----
	US_NATIVE(Sleep)
	{
		USP_GET_FLOAT(Seconds);
		USP_FINISH;
		if (Self && Self->StateFrame)
		{
			Self->StateFrame->LatentAction = USLatent::Sleep;
			Self->StateFrame->LatentFloat = Seconds;
		}
	}
	US_NATIVE(FinishAnim)
	{
		USP_GET_INT_OPTX(Channel, 0);
		USP_FINISH;
		if (USPresentation::IBody* const Body = Self && Self->World && Self->StateFrame ? Self->World->GetAnimBody(Self) : nullptr)
		{
			if (Body->AwaitEnd(Channel))
			{
				Self->StateFrame->LatentAction = USLatent::FinishAnim;
				Self->StateFrame->LatentFloat = float(Channel);
			}
			return;
		}
		// (measured in UT2004: with nothing playing the script goes on at once)
		if (const USPresentation::FAnim* const Anim = Self && Self->StateFrame ? USPresentation::FindAnim(Self) : nullptr; Anim && Anim->bPlaying && !Anim->bLoop)
		{
			Self->StateFrame->LatentAction = USLatent::FinishAnim;
			Self->StateFrame->LatentFloat = 0.f;
		}
	}
	US_NATIVE(FinishInterpolation)
	{
		USP_FINISH;
		if (Self && Self->StateFrame)
		{
			Self->StateFrame->LatentAction = USLatent::FinishInterpolation;
			Self->StateFrame->LatentFloat = 0.f;
		}
	}

	// ---- movement / placement ----
	US_NATIVE(SetLocation)
	{
		USP_GET_VECTOR(NewLoc);
		USP_FINISH;
		FUSGameWorld* G = GW(Self);
		AActor* A = G ? G->GetLinkedActor(Self) : nullptr;
		bool bOk = true;
		if (A)
		{
			bOk = A->SetActorLocation(USUnits::FromUE2(NewLoc), false, nullptr, ETeleportType::TeleportPhysics);
		}
		if (bOk)
		{
			USProps().Location.Set<FUSVector>(Self, NewLoc);
		}
		US_RESULT(uint32) = bOk ? 1u : 0u;
	}
	US_NATIVE(SetRotation)
	{
		USP_GET_ROTATOR(NewRot);
		USP_FINISH;
		FUSGameWorld* G = GW(Self);
		if (AActor* A = G ? G->GetLinkedActor(Self) : nullptr)
		{
			A->SetActorRotation(USUnits::FromUE2(NewRot));
		}
		USProps().Rotation.Set<FUSRotator>(Self, NewRot);
		US_RESULT(uint32) = 1u;
	}
	US_NATIVE(Move)
	{
		USP_GET_VECTOR(Delta);
		USP_FINISH;
		FUSVector L = Loc(Self) + Delta;
		FUSGameWorld* G = GW(Self);
		if (AActor* A = G ? G->GetLinkedActor(Self) : nullptr)
		{
			A->SetActorLocation(USUnits::FromUE2(L), true);
			L = USUnits::ToUE2(A->GetActorLocation());
		}
		USProps().Location.Set<FUSVector>(Self, L);
		US_RESULT(uint32) = 1u;
	}
	US_NATIVE(SetPhysics)
	{
		USP_GET_BYTE(NewPhysics);
		USP_FINISH;
		USProps().Physics.Set<uint8>(Self, NewPhysics);
		if (NewPhysics == 0)
		{
			USProps().Velocity.Set<FUSVector>(Self, FUSVector()); // (measured in UT2004: PHYS_None stops it)
		}
	}
	US_NATIVE(SetOwner)
	{
		USP_GET_OBJECT(NewOwner);
		USP_FINISH;
		USProps().SetActorOwner(Self, Live(NewOwner));
	}
	FUSProperty* ActorProp(const TCHAR* Name)
	{
		FUSClass* A = FUSRuntime::Get().ActorClass;
		return A ? A->FindPropertyByName(FName(Name)) : nullptr;
	}
	template <typename T>
	void SetActorValue(FUSObject* Self, const TCHAR* Name, const T& V)
	{
		static TMap<FName, FUSProperty*> Cache;
		FUSProperty*& P = Cache.FindOrAdd(FName(Name));
		if (!P)
		{
			P = ActorProp(Name);
		}
		if (P && Self && Self->Data && (Self->Flags & USF_Actor) && P->ElementSize >= int32(sizeof(T)))
		{
			*reinterpret_cast<T*>(Self->Data + P->Offset) = V;
		}
	}
	US_NATIVE(SetBase)
	{
		USP_GET_OBJECT(NewBase);
		USP_GET_VECTOR_OPTX(Floor, FUSVector(0, 0, 1));
		USP_FINISH;
		NewBase = Live(NewBase);
		if (!Self || NewBase == Self)
		{
			return;
		}
		USActors::SetBase(Self, NewBase);
		if (NewBase && (NewBase->Flags & USF_Actor))
		{
			// it stays where it is, and goes along from there
			const FUSEngineProps& P = USProps();
			const FTransform Carrier(USUnits::FromUE2(P.Rotation.Get<FUSRotator>(NewBase)), USUnits::FromUE2(Loc(NewBase)));
			const FTransform Own = FTransform(USUnits::FromUE2(P.Rotation.Get<FUSRotator>(Self)), USUnits::FromUE2(Loc(Self))).GetRelativeTransform(Carrier);
			SetActorValue<FUSVector>(Self, TEXT("RelativeLocation"), USUnits::ToUE2(Own.GetLocation()));
			SetActorValue<FUSRotator>(Self, TEXT("RelativeRotation"), USUnits::ToUE2(Own.Rotator()));
			SetActorValue<FName>(Self, TEXT("AttachmentBone"), NAME_None);
		}
	}
	/** They move together: one of them is based on the other, or both are on a third. */
	US_NATIVE(IsJoinedTo)
	{
		USP_GET_OBJECT(Other);
		USP_FINISH;
		const auto CarrierOf = [](FUSObject* O)
		{
			for (int32 i = 0; O && i < 32; ++i)
			{
				FUSObject* Base = Live(USProps().Base.Get<FUSObject*>(O));
				if (!Base || Base == USProps().Level.Get<FUSObject*>(O))
				{
					break;
				}
				O = Base;
			}
			return O;
		};
		Other = Live(Other);
		US_RESULT(uint32) = Self && Other && CarrierOf(Self) == CarrierOf(Other) ? 1 : 0;
	}
	US_NATIVE(SetCollision)
	{
		USP_GET_UBOOL_OPTX(bCol, false);
		USP_GET_UBOOL_OPTX(bBlockAct, false);
		USP_GET_UBOOL_OPTX(bBlockPl, false);
		USP_FINISH;
		if (FUSProperty* P = Self ? Self->FindProperty(TEXT("bCollideActors")) : nullptr)
		{
			*reinterpret_cast<uint32*>(Self->Data + P->Offset) = bCol ? 1u : 0u;
		}
		if (FUSProperty* P = Self ? Self->FindProperty(TEXT("bBlockActors")) : nullptr)
		{
			*reinterpret_cast<uint32*>(Self->Data + P->Offset) = bBlockAct ? 1u : 0u;
		}
	}
	US_NATIVE(SetCollisionSize)
	{
		USP_GET_FLOAT(R);
		USP_GET_FLOAT(H);
		USP_FINISH;
		USProps().CollisionRadius.Set<float>(Self, R);
		USProps().CollisionHeight.Set<float>(Self, H);
		US_RESULT(uint32) = 1u;
	}
	US_NATIVE(SetDrawScale)
	{
		USP_GET_FLOAT(S);
		USP_FINISH;
		USProps().DrawScale.Set<float>(Self, S);
	}

	// ---- traces ----
	/** What a trace of UE2 calls the place of a hit: half a unit before the surface, on its way. */
	FUSVector PlaceOf(const FVector& Hit, const FUSVector& Start, const FUSVector& End)
	{
		const FVector From = Start.ToFVector();
		const FVector Way = (End.ToFVector() - From).GetSafeNormal();
		return FUSVector(From + Way * FMath::Max(FVector::DotProduct(USUnits::ToUE2(Hit).ToFVector() - From, Way) - 0.5, 0.0));
	}
	US_NATIVE(Trace)
	{
		USP_GET_VECTOR_REF(HitLocation);
		USP_GET_VECTOR_REF(HitNormal);
		USP_GET_VECTOR(TraceEnd);
		USP_GET_VECTOR_OPTX(TraceStart, Loc(Self));
		USP_GET_UBOOL_OPTX(bTraceActors, false);
		USP_GET_VECTOR_OPTX(Extent, FUSVector());
		USP_GET_OBJECT_REF(Material);
		USP_FINISH;
		FHitResult Hit;
		FUSObject* HitActor = nullptr;
		*HitLocation = *HitNormal = FUSVector(); // (what it leaves there if it hits nothing)
		const bool bBox = !Extent.ToFVector().IsNearlyZero(), bForMaterial = Material != &MaterialTemp;
		if (bForMaterial)
		{
			*Material = nullptr;
		}
		if (bBox ? BoxTrace(Self, TraceStart, TraceEnd, Extent, bTraceActors != 0, Hit) : LineTrace(Self, TraceStart, TraceEnd, Hit, bTraceActors != 0, bForMaterial))
		{
			if (bForMaterial && Self->World)
			{
				*Material = Self->World->GetHitMaterial(Hit);
			}
			*HitLocation = PlaceOf(Hit.ImpactPoint, TraceStart, TraceEnd);
			*HitNormal = FUSVector(Hit.ImpactNormal);
			if (FUSGameWorld* G = GW(Self))
			{
				FUSObject* Proxy = Hit.GetActor() ? G->ProxyForPawn(Cast<APawn>(Hit.GetActor()), false) : nullptr;
				HitActor = Proxy ? Proxy : G->Level;
			}
			else
			{
				HitActor = Self->World->GetHitActor(Hit.GetActor());
			}
		}
		FVector Place, Normal;
		FUSObject* LevelInfo = USProps().Level.Get<FUSObject*>(Self);
		const UArenaWorldZoneSubsystem* Zones = LevelInfo && IsWaterTraced(Self) ? UArenaWorldZoneSubsystem::Get(UW(Self)) : nullptr;
		if (const AActor* Water = Zones ? Zones->TraceWater(USUnits::FromUE2(TraceStart), HitActor ? Hit.ImpactPoint : USUnits::FromUE2(TraceEnd), Place, Normal) : nullptr)
		{
			*HitLocation = PlaceOf(Place, TraceStart, TraceEnd);
			*HitNormal = FUSVector(Normal);
			HitActor = Self->World->GetWater(*Water, LevelInfo);
		}
		US_RESULT(FUSObject*) = HitActor;
	}
	US_NATIVE(TraceThisActor)
	{
		USP_GET_VECTOR_REF(HitLocation);
		USP_GET_VECTOR_REF(HitNormal);
		USP_GET_VECTOR(TraceEnd);
		USP_GET_VECTOR(TraceStart);
		USP_GET_VECTOR_OPTX(Extent, FUSVector());
		USP_FINISH;
		// (true: the line misses it) what stands for it in the game, or its cylinder
		const FVector Start = USUnits::FromUE2(TraceStart), End = USUnits::FromUE2(TraceEnd);
		FHitResult Hit;
		bool bHit = false;
		if (FUSGameWorld* G = GW(Self))
		{
			const AActor* Native = G->GetLinkedActor(Self);
			bHit = Native && Native->ActorLineTraceSingle(Hit, Start, End, ECC_Visibility, FCollisionQueryParams(SCENE_QUERY_STAT(UScriptTraceThisActor), true));
		}
		else if (const UArenaWorldZoneSubsystem* Zones = Self->IsA(TEXT("PhysicsVolume")) || Self->IsA(TEXT("FluidSurfaceInfo")) ? UArenaWorldZoneSubsystem::Get(UW(Self)) : nullptr)
		{
			FVector Place, Normal;
			const AActor* Water = Zones->TraceWater(Start, End, Place, Normal);
			bHit = Water && Self->World->GetWater(*Water, USProps().Level.Get<FUSObject*>(Self)) == Self;
			Hit.ImpactPoint = Place;
			Hit.ImpactNormal = Normal;
		}
		if (!bHit)
		{
			const FVector Center = USUnits::FromUE2(Loc(Self));
			const double Radius = USProps().CollisionRadius.Get<float>(Self) * ArenaUE2World::Scale, Height = USProps().CollisionHeight.Get<float>(Self) * ArenaUE2World::Scale;
			const FBox Box(Center - FVector(Radius, Radius, Height), Center + FVector(Radius, Radius, Height));
			FVector Place, Normal;
			float Time = 0.f;
			bHit = Radius > 0.0 && FMath::LineExtentBoxIntersection(Box, Start, End, FVector::ZeroVector, Place, Normal, Time);
			Hit.ImpactPoint = Place;
			Hit.ImpactNormal = Normal;
		}
		if (bHit)
		{
			*HitLocation = PlaceOf(Hit.ImpactPoint, TraceStart, TraceEnd);
			*HitNormal = FUSVector(Hit.ImpactNormal);
		}
		US_RESULT(uint32) = bHit ? 0u : 1u;
	}
	US_NATIVE(FastTrace)
	{
		USP_GET_VECTOR(TraceEnd);
		USP_GET_VECTOR_OPTX(TraceStart, Loc(Self));
		USP_FINISH;
		// UE2: world geometry only
		UWorld* World = UW(Self);
		FHitResult Hit;
		const bool bHit = World && World->LineTraceSingleByObjectType(Hit, USUnits::FromUE2(TraceStart), USUnits::FromUE2(TraceEnd),
			FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionQueryParams(SCENE_QUERY_STAT(UScriptFastTrace), true));
		US_RESULT(uint32) = bHit && FVector::DistSquared(Hit.ImpactPoint, USUnits::FromUE2(TraceEnd)) > FMath::Square(0.01) ? 0u : 1u;
	}

	// ---- iterators ----
	US_NATIVE(AllActors)
	{
		USP_GET_OBJECT(BaseClass);
		USP_GET_OBJECT_REF(Out);
		USP_GET_NAME_OPTX(MatchTag, NAME_None);
		USP_FINISH;
		IterateActors(Self, Stack, Out, IsClass(BaseClass) ? static_cast<FUSClass*>(BaseClass) : nullptr,
			[&](FUSObject* A) { return MatchTag == NAME_None || USProps().Tag.Get<FName>(A) == MatchTag; });
	}
	US_NATIVE(DynamicActors)
	{
		USP_GET_OBJECT(BaseClass);
		USP_GET_OBJECT_REF(Out);
		USP_GET_NAME_OPTX(MatchTag, NAME_None);
		USP_FINISH;
		IterateActors(Self, Stack, Out, IsClass(BaseClass) ? static_cast<FUSClass*>(BaseClass) : nullptr,
			[&](FUSObject* A) { return !USProps().bStatic.Get<uint32>(A) && (MatchTag == NAME_None || USProps().Tag.Get<FName>(A) == MatchTag); });
	}
	US_NATIVE(ChildActors)
	{
		USP_GET_OBJECT(BaseClass);
		USP_GET_OBJECT_REF(Out);
		USP_FINISH;
		IterateActors(Self, Stack, Out, IsClass(BaseClass) ? static_cast<FUSClass*>(BaseClass) : nullptr,
			[&](FUSObject* A) { return USProps().Owner.Get<FUSObject*>(A) == Self; });
	}
	US_NATIVE(BasedActors)
	{
		USP_GET_OBJECT(BaseClass);
		USP_GET_OBJECT_REF(Out);
		USP_FINISH;
		IterateActors(Self, Stack, Out, IsClass(BaseClass) ? static_cast<FUSClass*>(BaseClass) : nullptr,
			[&](FUSObject* A) { return USProps().Base.Get<FUSObject*>(A) == Self; });
	}
	/** Pawn.AllInventory (3374): what the pawn carries of a class, along the chain of Actor.Inventory. */
	US_NATIVE(AllInventory)
	{
		USP_GET_OBJECT(BaseClass);
		USP_GET_OBJECT_REF(Out);
		USP_FINISH;
		static const FName Chain(TEXT("Inventory"));
		TArray<FUSObject*> Items;
		for (const FUSObject* From = Self; From && From->Data && Items.Num() < 1000;)
		{
			const FUSProperty* P = From->FindProperty(Chain);
			FUSObject* Item = P ? *reinterpret_cast<FUSObject* const*>(From->Data + P->Offset) : nullptr;
			if (!Item || Items.Contains(Item))
			{
				break;
			}
			Items.Add(Item);
			From = Item;
		}
		IterateOver(Items, Stack, Out, IsClass(BaseClass) ? static_cast<FUSClass*>(BaseClass) : nullptr, [](FUSObject*) { return true; });
	}
	US_NATIVE(TouchingActors)
	{
		USP_GET_OBJECT(BaseClass);
		USP_GET_OBJECT_REF(Out);
		USP_FINISH;
		IterateActors(Self, Stack, Out, nullptr, [&](FUSObject* A) { return false; });
	}
	static void RadiusIter(FUSObject* Self, FUSFrame& Stack, bool bVisible, bool bColliding)
	{
		USP_GET_OBJECT(BaseClass);
		USP_GET_OBJECT_REF(Out);
		USP_GET_FLOAT_OPTX(Radius, 0.f);
		USP_GET_VECTOR_OPTX(Center, Loc(Self));
		USP_GET_UBOOL_OPTX(bIgnoreHidden, false);
		USP_FINISH;
		// (as on our script server, where it is measured: Around in ArenaScriptServerNatives.cpp)
		const bool bAll = Radius == 0.f && bVisible && !bColliding;
		IterateActors(Self, Stack, Out, IsClass(BaseClass) ? static_cast<FUSClass*>(BaseClass) : nullptr, [&](FUSObject* A)
		{
			const float Reach = Radius + (bColliding ? 0.f : USProps().CollisionRadius.Get<float>(A));
			if (!bAll && (Loc(A) - Center).SizeSquared() >= Reach * Reach)
			{
				return false;
			}
			if (bColliding && !USProps().bStatic.Get<uint32>(A) && A->FindProperty(TEXT("bCollideActors"))
				&& !*reinterpret_cast<uint32*>(A->Data + A->FindProperty(TEXT("bCollideActors"))->Offset))
			{
				return false;
			}
			if (bIgnoreHidden && USProps().bHidden.Get<uint32>(A))
			{
				return false;
			}
			if (bVisible)
			{
				FHitResult Hit;
				return !LineTrace(Self, Center, Loc(A), Hit, false);
			}
			return true;
		});
	}
	US_NATIVE(RadiusActors) { RadiusIter(Self, Stack, false, false); }
	US_NATIVE(VisibleActors) { RadiusIter(Self, Stack, true, false); }
	US_NATIVE(VisibleCollidingActors) { RadiusIter(Self, Stack, true, true); }
	US_NATIVE(CollidingActors) { RadiusIter(Self, Stack, false, true); }
	US_NATIVE(ZoneActors)
	{
		USP_GET_OBJECT(BaseClass);
		USP_GET_OBJECT_REF(Out);
		USP_FINISH;
		IterateActors(Self, Stack, Out, IsClass(BaseClass) ? static_cast<FUSClass*>(BaseClass) : nullptr, [&](FUSObject* A) { return true; });
	}

	// ---- controller list ----
	US_NATIVE(AddController)
	{
		USP_FINISH;
		if (Self && Self->World)
		{
			Self->World->LinkController(Self, true);
		}
	}
	US_NATIVE(RemoveController)
	{
		USP_FINISH;
		if (Self && Self->World)
		{
			Self->World->LinkController(Self, false);
		}
	}
	US_NATIVE(AllControllers)
	{
		USP_GET_OBJECT(BaseClass);
		USP_GET_OBJECT_REF(Out);
		USP_FINISH;
		const FUSEngineProps& P = USProps();
		TArray<FUSObject*> All;
		for (FUSObject* C = P.ControllerList.Get<FUSObject*>(P.Level.Get<FUSObject*>(Self)); C && All.Num() < 1024; C = P.NextController.Get<FUSObject*>(C))
		{
			All.Add(C);
		}
		IterateOver(All, Stack, Out, IsClass(BaseClass) ? static_cast<FUSClass*>(BaseClass) : nullptr, [](FUSObject*) { return true; });
	}
	US_NATIVE(LineOfSightTo)
	{
		USP_GET_OBJECT(Other);
		USP_FINISH;
		// (a player without a pawn sees from where his view is; no eyes are counted there)
		FUSObject* const Pawn = USProps().ControllerPawn.Get<FUSObject*>(Self);
		FUSObject* const Viewer = Live(Pawn) ? Pawn : USValues::Read<FUSObject*>(Self, TEXT("ViewTarget"));
		uint32 bSees = 0;
		if (Live(Other) && Live(Viewer))
		{
			FUSVector Eyes;
			if (FUSFunction* const Function = Viewer == Pawn ? USVM::FindFunction(Pawn, TEXT("EyePosition")) : nullptr)
			{
				FUSParms Parms(Function);
				Parms.Call(Pawn);
				Eyes = Parms.ReturnAddr() ? *reinterpret_cast<const FUSVector*>(Parms.ReturnAddr()) : Eyes;
			}
			const FUSEngineProps& P = USProps();
			const FVector From = USUnits::FromUE2(Loc(Viewer));
			bSees = ArenaDamage::SeesPawn(From + USUnits::FromUE2(Eyes), From, USUnits::FromUE2(Loc(Other)), P.CollisionRadius.Get<float>(Other) * ArenaUE2World::Scale,
				P.CollisionHeight.Get<float>(Other) * ArenaUE2World::Scale, [Viewer](const FVector& A, const FVector& B)
			{
				FHitResult Hit;
				return !LineTrace(Viewer, USUnits::ToUE2(A), USUnits::ToUE2(B), Hit, false);
			}) ? 1u : 0u;
		}
		US_RESULT(uint32) = bSees;
	}
	US_NATIVE(LatentMoveDone)
	{
		USSkipNativeParms(Stack);
	}

	// ---- info ----
	static const FUSWorld::FClientLevel* ClientLevel(FUSObject* Self)
	{
		return Self && Self->World ? Self->World->GetClientLevel() : nullptr;
	}
	US_NATIVE(GetEntryLevel)
	{
		USP_FINISH;
		const auto* Travel = ClientLevel(Self);
		US_RESULT(FUSObject*) = Travel ? Travel->Entry : nullptr;
	}
	US_NATIVE(GetServerNetworkAddress)
	{
		USP_FINISH;
		const auto* Travel = ClientLevel(Self);
		US_RESULT(FString) = Travel ? Travel->RemoteAddress : FString();
	}
	US_NATIVE(GetURLMap)
	{
		USP_GET_UBOOL_OPTX(bIncludeOptions, false);
		USP_FINISH;
		FUSGameWorld* G = GW(Self);
		const auto* Travel = ClientLevel(Self);
		US_RESULT(FString) = Travel ? Travel->Map : G ? G->MapName : FString();
		if (bIncludeOptions && G && G->Game)
		{
			US_RESULT(FString) += TEXT("?Game=") + G->Game->Class->GetPathName();
		}
	}
	// (what is private in the login stays there: a server's script gets nothing for that)
	US_NATIVE(GetUrlOption)
	{
		USP_GET_STR(Option);
		USP_FINISH;
		const auto* Travel = ClientLevel(Self);
		US_RESULT(FString) = Travel ? Travel->Player.FindRef(Option) : FString();
	}
	US_NATIVE(GetURLProtocol) { USP_FINISH; US_RESULT(FString) = TEXT("ut2004"); }
	US_NATIVE(GetLocalURL)
	{
		USP_FINISH;
		if (const auto* Travel = ClientLevel(Self))
		{
			const FString Port = Travel->Port == 7777 ? FString() : FString::Printf(TEXT(":%d"), Travel->Port);
			US_RESULT(FString) = Self == Travel->Entry ? FString(TEXT("Entry")) : Travel->Host + Port + TEXT("/") + Travel->Map;
			return;
		}
		FUSGameWorld* G = GW(Self);
		US_RESULT(FString) = G ? FString::Printf(TEXT("%s?Game=%s"), *G->MapName, G->Game ? *G->Game->Class->GetPathName() : TEXT("")) : FString();
	}
	US_NATIVE(GetAddressURL)
	{
		USP_FINISH;
		const auto* Travel = ClientLevel(Self);
		US_RESULT(FString) = Travel && Self != Travel->Entry ? FString::Printf(TEXT("%s:%d"), *Travel->Host, Travel->Port) : FString(TEXT(":7777"));
	}
	// These engine queries also work in the standalone VM, before there is a viewport or HUD.
	static bool RunInputQuery(const FString& Verb, const FString& Rest, FString& Out, FUSWorld& World, FUSObject* Self)
	{
		const bool bKeyName = Verb == TEXT("KEYNAME") || Verb == TEXT("LOCALIZEDKEYNAME");
		const bool bByName = Verb == TEXT("KEYNUMBER") || Verb == TEXT("KEYBINDING");
		const bool bCount = Verb == TEXT("COUNTBINDINGTOKEY");
		const bool bFind = Verb == TEXT("FINDKEYBINDS");
		if (!bKeyName && !bByName && !bCount && !bFind && Verb != TEXT("BINDINGTOKEY")) return false;
		Out.Reset();
		FUSRuntime& RT = FUSRuntime::Get();
		FUSObject* Device = World.GetInputDevice();
		if (!Self || !Device || !Device->Data || !RT.InputKeys || !World.GetViewport()) return true;
		// A plain Actor sends commands directly to the engine. Only a
		// controller with a local viewport (or an interaction) reaches UInput.
		if (!Self->IsA(TEXT("Interaction")))
		{
			FUSPropRef Player;
			if (!Self->IsA(TEXT("PlayerController")) || !Player.Resolve(Self->Class, TEXT("Player"))
				|| Player.Prop->Type != EUSType::Object || Player.Get<FUSObject*>(Self) != World.GetViewport()) return true;
		}
		const auto& Keys = RT.InputKeys->Names;
		const auto& Fields = RT.BindingProperties;
		if (bKeyName)
		{
			const int32 Key = FCString::Atoi(*Rest);
			if (!Fields.IsValidIndex(Key)) return true;
			Out = Keys[Key].ToString().RightChop(3);
			FString Localized;
			if (Verb == TEXT("LOCALIZEDKEYNAME") && RT.GetLocalized(TEXT("Engine"), TEXT("KeyNames"), Out, Localized)
				&& !Localized.IsEmpty() && Localized != TEXT("UNKNOWN"))
			{
				Out = MoveTemp(Localized);
			}
			return true;
		}
		auto Binding = [Device, &Fields](int32 Key) -> FString
		{
			const FUSProperty* P = Fields[Key];
			return P && P->Outer == Device->Class ? *reinterpret_cast<const FString*>(Device->Data + P->Offset) : FString();
		};
		if (bByName)
		{
			const int32 Key = Keys.IndexOfByKey(FName(*(FString(TEXT("IK_")) + Rest), FNAME_Find));
			if (!Fields.IsValidIndex(Key)) return true;
			if (Verb == TEXT("KEYNUMBER")) Out = FString::FromInt(Key);
			else
			{
				World.RefreshInputBindings();
				Out = Binding(Key);
			}
			return true;
		}
		const TCHAR* Text = *Rest;
		const FString Command = FParse::Token(Text, true);
		if (Command.IsEmpty()) return true;
		World.RefreshInputBindings();
		TArray<FString> Matches;
		for (int32 I = 0; I < Fields.Num(); ++I)
		{
			const FString Value = Binding(I);
			if (bFind)
			{
				if (Value.StartsWith(Command, ESearchCase::IgnoreCase)) Matches.AddUnique(Value);
			}
			else if (Value.Equals(Command, ESearchCase::IgnoreCase))
			{
				Matches.Add(Keys[I].ToString().RightChop(3));
			}
		}
		Out = bCount ? FString::FromInt(Matches.Num()) : FString::Join(Matches, TEXT(","));
		return true;
	}

	static bool RunEngineQuery(const FString& InCmd, FString& Out, FUSObject* Self, FUSFrame& Stack)
	{
		FString Verb, Rest;
		const FString Cmd = InCmd.TrimStartAndEnd();
		if (!Cmd.Split(TEXT(" "), &Verb, &Rest))
		{
			Verb = Cmd;
		}
		Rest.TrimStartAndEndInline();
		if (RunInputQuery(Verb, Rest, Out, FUSWorld::ForCall(Self, Stack), Self)) return true;
		auto FindClassNamed = [](const FString& Name) -> FUSClass*
		{
			FUSRuntime& RT = FUSRuntime::Get();
			FUSClass* C = Name.Contains(TEXT(".")) ? RT.FindClass(Name) : RT.FindLoadedClass(FName(*Name));
			return C && C->EnsureLoaded() && C->Defaults.Num() >= C->PropertiesSize ? C : nullptr;
		};
		if (Verb.Equals(TEXT("obj"), ESearchCase::IgnoreCase) && Rest.Equals(TEXT("garbage"), ESearchCase::IgnoreCase))
		{
			FUSWorld::ForCall(Self, Stack).RequestGarbageCollection();
			return true;
		}
		if (Verb.Equals(TEXT("obj"), ESearchCase::IgnoreCase) && Rest.Equals(TEXT("linkers"), ESearchCase::IgnoreCase))
		{
			// UE2's FStringOutputDevice concatenates records. Use the virtual game filenames and
			// the storage actually used by our loader. This VM has no UE2 FLazyLoader objects.
			Out = TEXT("Linkers:");
			for (const FUSLinker* Linker : FUSRuntime::Get().GetLoadedLinkers())
			{
				const FConvPackage* P = Linker ? Linker->Pkg : nullptr;
				if (!P || (Linker != FUSRuntime::Get().GetValidationPackage() && !FUSRuntime::IsGamePackage(P->PathOnDisk))) continue;
				SIZE_T NameBytes = 0;
				for (const FString& Name : P->Names)
				{
					NameBytes += Name.GetAllocatedSize();
				}
				FUE2PackageHeader Header;
				UE2ParsePackageHeader(P->Buf(), P->BufSize(), Header);
				Out += FString::Printf(TEXT("%s (Package %s): Names=%d (%dK/%dK) Imports=%d (%dK) Exports=%d (%dK) Gen=%d Lazy=0"),
					*FUSRuntime::GamePackagePath(P->PathOnDisk), *Linker->PackageName.ToString(),
					P->Names.Num(), int32(P->Names.GetAllocatedSize() / 1024), int32(NameBytes / 1024),
					P->Imports.Num(), int32(P->Imports.GetAllocatedSize() / 1024),
					P->Exports.Num(), int32(P->Exports.GetAllocatedSize() / 1024), Header.Generations.Num());
			}
			return true;
		}
		if (Verb.Equals(TEXT("dir"), ESearchCase::IgnoreCase))
		{
			// A UE2 search path such as ../System/*.u addresses a virtual package directory.
			// Only compare against our index, never pass a script pattern to the filesystem.
			Out.Reset();
			if (!NormalizeGameRequest(Rest))
			{
				return true;
			}
			FString Folder = TEXT("System");
			if (Rest.Contains(TEXT("/")))
			{
				FString Path;
				if (!Rest.Split(TEXT("/"), &Path, &Rest, ESearchCase::CaseSensitive, ESearchDir::FromEnd) ||
					!Path.RemoveFromStart(TEXT("../")) || Path.IsEmpty() || Path.Contains(TEXT("/")) || Path.Contains(TEXT("..")))
				{
					return true;
				}
				Folder = MoveTemp(Path);
			}
			if (Rest.IsEmpty() || Rest.Contains(TEXT(".."))) return true;
			// The UE5 executable directory isn't part of the UE2 game filesystem.
			TArray<FString> Files = FUSRuntime::Get().GetPackageFilenames(Folder, Rest);
			Files.Sort();
#if PLATFORM_LINUX
			// UT2004's Unix file manager returns matches in both passes of DIR.
			for (const FString& File : Files)
			{
				Out += TEXT("[") + File + TEXT("]");
			}
#endif
			for (const FString& File : Files)
			{
				Out += File;
			}
			return true;
		}
		if (Verb.Equals(TEXT("get"), ESearchCase::IgnoreCase))
		{
			const TCHAR* Text = *Rest;
			const FString Target = FParse::Token(Text, true);
			const FString PropName = FParse::Token(Text, true);
			if (FUSClass* C = FindClassNamed(Target))
			{
				if (FUSProperty* P = C->FindPropertyByName(FName(*PropName)))
				{
					FUSWorld& World = FUSWorld::ForCall(Self, Stack);
					FUSObject* Device = World.GetInputDevice();
					const uint8* Data = C->Defaults.GetData();
					if (Device && Device->Class == C && Device->Data && P->Outer == C)
					{
						World.RefreshInputBindings();
						Data = Device->Data;
					}
					P->ExportText(Out, Data + P->Offset, true);
				}
				else
				{
					Out = TEXT("Unrecognized property ") + PropName;
				}
			}
			else
			{
				Out = TEXT("Unrecognized class ") + Target;
			}
			return true;
		}
		return false;
	}

	/** What script gives the console: its world may know what to do, else it asks the engine for something or is for a server's code. */
	static bool RunCommand(const FString& Cmd, FString& Out, FUSObject* Self, FUSFrame& Stack)
	{
		const FUSRuntime& RT = FUSRuntime::Get();
		return (Self && Self->World && Self->World->RunConsoleCommand(Self, Cmd, Out)) || RunEngineQuery(Cmd, Out, Self, Stack) || (RT.ConsoleCommandHook && RT.ConsoleCommandHook(Self, Cmd, Out));
	}

	US_NATIVE(ConsoleCommand)
	{
		USP_GET_STR(Cmd);
		USP_GET_UBOOL_OPTX(bLog, false);
		USP_FINISH;
		FString Out;
		Cmd.LeftInline(1000);
		if (RunCommand(Cmd, Out, Self, Stack))
		{
			// Commands redirected to the log do not also return console text.
			US_RESULT(FString) = bLog ? FString() : Out;
			return;
		}
		UE_LOG(LogUScript, Log, TEXT("%s: ConsoleCommand \"%s\" (ignored)"), *Stack.Describe(), *Cmd);
		US_RESULT(FString) = FString();
	}
	US_NATIVE(SetNetSpeed)
	{
		USP_GET_INT(BytesPerSecond);
		USP_FINISH;
		FString Out;
		RunCommand(FString::Printf(TEXT("netspeed %d"), BytesPerSecond), Out, Self, Stack);
	}
	/** Interaction.ConsoleCommand (bool: handled): an interaction's command (a mod's console or menu interaction). */
	US_NATIVE(InteractionConsoleCommand)
	{
		USP_GET_STR(Cmd);
		USP_FINISH;
		FString Out;
		Cmd.LeftInline(1000);
		if (RunCommand(Cmd, Out, Self, Stack))
		{
			US_RESULT(uint32) = 1u;
			return;
		}
		UE_LOG(LogUScript, Log, TEXT("%s: ConsoleCommand \"%s\" (ignored)"), *Stack.Describe(), *Cmd);
		US_RESULT(uint32) = 0u;
	}
	US_NATIVE(ParseKillMessage)
	{
		USP_GET_STR(KillerName);
		USP_GET_STR(VictimName);
		USP_GET_STR(Message);
		USP_FINISH;
		US_RESULT(FString) = Message.Replace(TEXT("%k"), *KillerName).Replace(TEXT("%o"), *VictimName);
	}
	/** A letter 27, and the colour as three more; none of them is 0. */
	US_NATIVE(MakeColorCode)
	{
		USP_GET_STRUCT(FUSColor, Color);
		USP_FINISH;
		FString Code;
		Code.AppendChar(TCHAR(27));
		for (const uint8 Part : { Color.R, Color.G, Color.B })
		{
			Code.AppendChar(TCHAR(FMath::Max<uint8>(Part, 1)));
		}
		US_RESULT(FString) = MoveTemp(Code);
	}
	US_NATIVE(StripColor)
	{
		USP_GET_STR(Text);
		USP_FINISH;
		for (int32 At; Text.FindChar(TCHAR(27), At);)
		{
			Text.RemoveAt(At, FMath::Min(4, Text.Len() - At));
		}
		US_RESULT(FString) = MoveTemp(Text);
	}
	/** Who stands still goes forwards. */
	US_NATIVE(Get4WayDirection)
	{
		USP_FINISH;
		const FVector Velocity = USUnits::FromUE2(USProps().Velocity.Get<FUSVector>(Self)) / ArenaUE2World::Scale;
		US_RESULT(int32) = Velocity.SizeSquared2D() < 1.0 ? 0 : FArenaPawnAnim::GetWay(USUnits::FromUE2(USProps().Rotation.Get<FUSRotator>(Self)).UnrotateVector(Velocity));
	}
	US_NATIVE(GetNetworkNumber) { USP_FINISH; US_RESULT(FString) = TEXT("127.0.0.1"); }
	US_NATIVE(GetCacheEntry)
	{
		USP_GET_INT(Index);
		USP_GET_STR_REF(Guid);
		USP_GET_STR_REF(Filename);
		USP_FINISH;
		US_RESULT(uint32) = FUSRuntime::Get().GetCacheEntry(Index, *Guid, *Filename) ? 1u : 0u;
	}
	US_NATIVE(GetPhysicsVolume)
	{
		USP_GET_VECTOR(L);
		USP_FINISH;
		US_RESULT(FUSObject*) = USProps().PhysicsVolumeAt(Self, USUnits::FromUE2(L));
	}

	// ---- colours ----
	static FUSColor ClampColor(int32 R, int32 G, int32 B, int32 A)
	{
		FUSColor C;
		C.R = uint8(FMath::Clamp(R, 0, 255)); C.G = uint8(FMath::Clamp(G, 0, 255)); C.B = uint8(FMath::Clamp(B, 0, 255)); C.A = uint8(FMath::Clamp(A, 0, 255));
		return C;
	}
	US_NATIVE(Add_ColorColor) { USP_GET_STRUCT(FUSColor, A); USP_GET_STRUCT(FUSColor, B); USP_FINISH; US_RESULT(FUSColor) = ClampColor(A.R + B.R, A.G + B.G, A.B + B.B, A.A + B.A); }
	US_NATIVE(Subtract_ColorColor) { USP_GET_STRUCT(FUSColor, A); USP_GET_STRUCT(FUSColor, B); USP_FINISH; US_RESULT(FUSColor) = ClampColor(A.R - B.R, A.G - B.G, A.B - B.B, A.A - B.A); }
	US_NATIVE(Multiply_ColorFloat) { USP_GET_STRUCT(FUSColor, A); USP_GET_FLOAT(F); USP_FINISH; US_RESULT(FUSColor) = ClampColor(int32(A.R * F), int32(A.G * F), int32(A.B * F), int32(A.A * F)); }
	US_NATIVE(Multiply_FloatColor) { USP_GET_FLOAT(F); USP_GET_STRUCT(FUSColor, A); USP_FINISH; US_RESULT(FUSColor) = ClampColor(int32(A.R * F), int32(A.G * F), int32(A.B * F), int32(A.A * F)); }

	// ---- sound ----
	static float SoundDuration(FUSObject* Sound)
	{
		// USoundGroup uses one of its sounds, which are no property of it, and UProceduralSound the currently
		// rendered pitch. Bound malformed or cyclic references in custom assets.
		float Rate = 1.f;
		for (int32 Depth = 0; Sound && Depth < 32; ++Depth)
		{
			if (!FUSRuntime::Get().MaterializePlaceholder(Sound) || !Sound->IsA(TEXT("Sound"))) return 0.f;
			FUSPropRef Field;
			if (Sound->IsA(TEXT("SoundGroup")))
			{
				const USoundBase* Group = ArenaRuntimeContent::LoadSoundByObjectPath(Sound->GetPathName());
				return Group ? FMath::Max(0.f, Group->GetDuration()) / Rate : 0.f;
			}
			else if (Sound->IsA(TEXT("ProceduralSound")))
			{
				if (Field.Resolve(Sound->Class, TEXT("RenderedPitchModification")) && Field.Prop->Type == EUSType::Float)
				{
					Rate *= Field.Get<float>(Sound);
					if (!FMath::IsFinite(Rate) || Rate <= SMALL_NUMBER) return 0.f;
				}
				if (!Field.Resolve(Sound->Class, TEXT("BaseSound")) || Field.Prop->Type != EUSType::Object) return 0.f;
				Sound = Field.Get<FUSObject*>(Sound);
			}
			else
			{
				if (Field.Resolve(Sound->Class, TEXT("Duration")) && Field.Prop->Type == EUSType::Float)
				{
					const float Seconds = Field.Get<float>(Sound);
					if (Seconds > 0.f && FMath::IsFinite(Seconds)) return Seconds / Rate;
				}
				const USoundBase* Wave = ArenaRuntimeContent::LoadSoundByObjectPath(Sound->GetPathName());
				return Wave ? FMath::Max(0.f, Wave->GetDuration()) / Rate : 0.f;
			}
		}
		return 0.f;
	}

	US_NATIVE(GetSoundDuration)
	{
		USP_GET_OBJECT(Sound); USP_FINISH;
		US_RESULT(float) = SoundDuration(Sound);
	}

	/** A float of Engine.Actor. */
	float GetActorFloat(const FUSObject* Self, const TCHAR* Name)
	{
		const FUSProperty* P = Self && Self->Data ? Self->FindProperty(FName(Name)) : nullptr;
		return P && P->Type == EUSType::Float ? *reinterpret_cast<const float*>(Self->Data + P->Offset) : 0.f;
	}

	/** Actor.PlaySound, PlayOwnedSound. bAttenuates: what it does unless it is told otherwise (bAttenuate, FUSWorld::HearsUpClose). */
	void PlayIts(FUSObject* Self, FUSFrame& Stack, bool bAttenuates)
	{
		USP_GET_OBJECT(Sound);
		USP_GET_BYTE_OPTX(Slot, 0);
		USP_GET_FLOAT_OPTX(Volume, GetActorFloat(Self, TEXT("TransientSoundVolume")));
		USP_GET_UBOOL_OPTX(bNoOverride, false);
		USP_GET_FLOAT_OPTX(Radius, GetActorFloat(Self, TEXT("TransientSoundRadius")));
		USP_GET_FLOAT_OPTX(Pitch, 1.f);
		USP_GET_UBOOL_OPTX(bAttenuate, bAttenuates);
		USP_FINISH;
		UWorld* World = UW(Self);
		if (!Sound || !World)
		{
			return;
		}
		{
			// each sound's first play is logged (which sounds a mod's code plays: Freon's thaw, BW's weapons ...)
			static TSet<FString> Played;
			const FString Path = Sound->GetPathName();
			if (!Played.Contains(Path) && Played.Num() < 4096)
			{
				Played.Add(Path);
				UE_LOG(LogUScript, Log, TEXT("UScript: %s plays %s"), *Self->GetName(), *Path);
			}
		}
		if (USoundBase* S = ArenaRuntimeContent::LoadSoundByObjectPath(Sound->GetPathName()))
		{
			FUSGameWorld* G = GW(Self);
			AActor* A = G ? G->GetLinkedActor(Self) : nullptr;
			FVector L = A ? A->GetActorLocation() : USUnits::FromUE2(Loc(Self));
			if (!G && Self->World)
			{
				Self->World->GetPresentationLocation(Self, L);
			}
			ArenaSounds::Play(World, S, L, Volume, Radius, Pitch, Self->World && Self->World->HearsUpClose(*Self, bAttenuate), { USActors::GetVoice(*Self), ArenaSounds::ESlot(Slot), bNoOverride });
		}
	}

	US_NATIVE(PlaySound) { PlayIts(Self, Stack, true); }
	US_NATIVE(PlayOwnedSound) { PlayIts(Self, Stack, false); }

	// ---- Projector: what it throws onto the level (UArenaProjectorSubsystem) ----

	/** The marks of projectors that have not let go of them. */
	TMap<const FUSObject*, TPair<TWeakObjectPtr<UArenaProjectorSubsystem>, int32>>& ProjectorMarks()
	{
		static TMap<const FUSObject*, TPair<TWeakObjectPtr<UArenaProjectorSubsystem>, int32>> Marks;
		return Marks;
	}

	void DropProjectorMark(const FUSObject* Projector)
	{
		TPair<TWeakObjectPtr<UArenaProjectorSubsystem>, int32> Mark;
		if (ProjectorMarks().RemoveAndCopyValue(Projector, Mark) && Mark.Key.IsValid())
		{
			Mark.Key->RemoveMark(Mark.Value);
		}
	}

	template <typename T>
	T GetValue(const FUSObject* O, const TCHAR* Name, const T& Default)
	{
		const FUSProperty* P = O && O->Data ? O->FindProperty(FName(Name)) : nullptr;
		return P && P->ElementSize >= int32(sizeof(T)) ? *reinterpret_cast<const T*>(O->Data + P->Offset) : Default;
	}

	US_NATIVE(AttachProjector)
	{
		USP_GET_FLOAT_OPTX(FadeInTime, 0.f);
		USP_FINISH;
		DropProjectorMark(Self);
		UWorld* World = UW(Self);
		UArenaProjectorSubsystem* Projectors = World ? UArenaProjectorSubsystem::Get(World) : nullptr;
		const FUSObject* Texture = GetValue<FUSObject*>(Self, TEXT("ProjTexture"), nullptr);
		if (!Projectors || !Texture)
		{
			return;
		}
		const auto Flag = [Self](const TCHAR* Name) { return GetValue<uint32>(Self, Name, 0u) != 0; };
		FArenaMark Mark;
		Mark.Texture = Texture->GetPathName();
		UE2NetModContent::EnsureConverted(Mark.Texture, FString()); // (a mod's own)
		if (const FUSObject* Gradient = Flag(TEXT("bGradient")) ? GetValue<FUSObject*>(Self, TEXT("GradientTexture"), nullptr) : nullptr)
		{
			Mark.Gradient = Gradient->GetPathName();
		}
		Mark.Frame = FTransform(USUnits::FromUE2(USProps().Rotation.Get<FUSRotator>(Self)), USUnits::FromUE2(Loc(Self)));
		Mark.DrawScale = GetValue<float>(Self, TEXT("DrawScale"), 1.f);
		Mark.Fov = GetValue<int32>(Self, TEXT("FOV"), 0);
		Mark.Trace = GetValue<int32>(Self, TEXT("MaxTraceDistance"), 1000);
		Mark.FrameOp = GetValue<uint8>(Self, TEXT("FrameBufferBlendingOp"), 1);
		Mark.MaterialOp = GetValue<uint8>(Self, TEXT("MaterialBlendingOp"), 0);
		Mark.bBsp = Flag(TEXT("bProjectBSP"));
		Mark.bTerrain = Flag(TEXT("bProjectTerrain"));
		Mark.bMeshes = Flag(TEXT("bProjectStaticMesh"));
		Mark.bClipBsp = Flag(TEXT("bClipBSP"));
		Mark.bClipMeshes = Flag(TEXT("bClipStaticMesh"));
		Mark.bOnUnlit = Flag(TEXT("bProjectOnUnlit"));
		Mark.bOnAlpha = Flag(TEXT("bProjectOnAlpha"));
		Mark.bBackfaces = Flag(TEXT("bProjectOnBackfaces"));
		Mark.bDynamicAttach = Flag(TEXT("bDynamicAttach"));
		Mark.bWholeMeshes = !Flag(TEXT("bStatic"));
		Mark.ProjectTag = GetValue<FName>(Self, TEXT("ProjectTag"), NAME_None);
		Mark.FadeIn = FadeInTime;
		if (const int32 Id = Projectors->AddMark(Mark))
		{
			ProjectorMarks().Add(Self, { Projectors, Id });
		}
	}

	US_NATIVE(DetachProjector)
	{
		USP_GET_UBOOL_OPTX(bForce, false);
		USP_FINISH;
		DropProjectorMark(Self);
	}

	US_NATIVE(AbandonProjector)
	{
		USP_GET_FLOAT_OPTX(Lifetime, 0.f);
		USP_FINISH;
		TPair<TWeakObjectPtr<UArenaProjectorSubsystem>, int32> Mark;
		if (ProjectorMarks().RemoveAndCopyValue(Self, Mark) && Mark.Key.IsValid())
		{
			Mark.Key->LeaveMark(Mark.Value, Lifetime);
		}
	}

	// ---- presentation (props script reads back; drawn by whatever shows the actor) ----
	US_NATIVE(SetDrawType)
	{
		USP_GET_BYTE(NewType);
		USP_FINISH;
		SetActorValue<uint8>(Self, TEXT("DrawType"), NewType);
	}
	US_NATIVE(SetStaticMesh)
	{
		USP_GET_OBJECT(NewMesh);
		USP_FINISH;
		SetActorValue<FUSObject*>(Self, TEXT("StaticMesh"), NewMesh);
	}
	US_NATIVE(LinkMesh)
	{
		USP_GET_OBJECT(NewMesh);
		USP_GET_UBOOL_OPTX(bKeepAnim, false);
		USP_FINISH;
		SetActorValue<FUSObject*>(Self, TEXT("Mesh"), NewMesh);
	}
	US_NATIVE(SetDrawScale3D)
	{
		USP_GET_VECTOR(NewScale);
		USP_FINISH;
		SetActorValue<FUSVector>(Self, TEXT("DrawScale3D"), NewScale);
	}
	US_NATIVE(SetRelativeLocation)
	{
		USP_GET_VECTOR(NewLoc);
		USP_FINISH;
		SetActorValue<FUSVector>(Self, TEXT("RelativeLocation"), NewLoc);
		US_RESULT(uint32) = 1u;
	}
	US_NATIVE(SetRelativeRotation)
	{
		USP_GET_ROTATOR(NewRot);
		USP_FINISH;
		SetActorValue<FUSRotator>(Self, TEXT("RelativeRotation"), NewRot);
		US_RESULT(uint32) = 1u;
	}
	US_NATIVE(AttachToBone)
	{
		USP_GET_OBJECT(Attachment);
		USP_GET_NAME(BoneName);
		USP_FINISH;
		Attachment = Live(Attachment);
		if (Attachment && (Attachment->Flags & USF_Actor) && Self)
		{
			USActors::SetBase(Attachment, Self);
			SetActorValue<FName>(Attachment, TEXT("AttachmentBone"), BoneName);
		}
		US_RESULT(uint32) = Attachment ? 1u : 0u;
	}
	US_NATIVE(DetachFromBone)
	{
		USP_GET_OBJECT(Attachment);
		USP_FINISH;
		Attachment = Live(Attachment);
		const bool bOurs = Attachment && USProps().Base.Get<FUSObject*>(Attachment) == Self;
		if (bOurs)
		{
			USActors::SetBase(Attachment, nullptr);
			SetActorValue<FName>(Attachment, TEXT("AttachmentBone"), NAME_None);
		}
		US_RESULT(uint32) = bOurs ? 1u : 0u;
	}
	struct FUSCoords
	{
		FUSVector Origin, XAxis, YAxis, ZAxis;
	};
	/** The bone's transform where the actor is shown, else the actor's own place. */
	FTransform BoneTransform(FUSObject* Self, FName Bone)
	{
		FTransform T;
		if (!(Self && Self->World && Self->World->GetPresentationBone(Self, Bone, T)))
		{
			T = FTransform(USUnits::FromUE2(USProps().Rotation.Get<FUSRotator>(Self)), USUnits::FromUE2(Loc(Self)));
		}
		return T;
	}
	US_NATIVE(GetBoneCoords)
	{
		USP_GET_NAME(BoneName);
		USP_FINISH;
		const FTransform T = BoneTransform(Self, BoneName);
		FUSCoords C;
		C.Origin = USUnits::ToUE2(T.GetLocation());
		C.XAxis = FUSVector(T.GetUnitAxis(EAxis::X));
		C.YAxis = FUSVector(T.GetUnitAxis(EAxis::Y));
		C.ZAxis = FUSVector(T.GetUnitAxis(EAxis::Z));
		if (Result)
		{
			*static_cast<FUSCoords*>(Result) = C;
		}
	}
	US_NATIVE(GetBoneRotation)
	{
		USP_GET_NAME(BoneName);
		USP_GET_INT_OPTX(Space, 0);
		USP_FINISH;
		US_RESULT(FUSRotator) = USUnits::ToUE2(BoneTransform(Self, BoneName).Rotator());
	}
	/**
	 * Of the bones with names of their own (attach aliases) the one that is nearest to a ray, which starts at Place and goes on without an
	 * end; without a direction the nearest to that place. The distance it reports is always 0. (Measured, all of it.)
	 */
	US_NATIVE(GetClosestBone)
	{
		USP_GET_VECTOR(Place);
		USP_GET_VECTOR(Ray);
		USP_GET_FLOAT_REF(Distance);
		USP_GET_NAME_OPTX(BiasBone, NAME_None);
		USP_GET_FLOAT_OPTX(BiasDistance, 0.f);
		USP_FINISH;
		*Distance = 0.f;
		TArray<TPair<FName, FVector>> Bones;
		FName Nearest;
		if (Self && Self->World && Self->World->GetPresentationBones(Self, Bones))
		{
			const FVector From = USUnits::FromUE2(Place), Dir = FVector(Ray.X, Ray.Y, Ray.Z).GetSafeNormal();
			double Best = UE_BIG_NUMBER;
			for (const TPair<FName, FVector>& Bone : Bones)
			{
				const FVector To = Bone.Value - From;
				if (const double Off = (To - FMath::Max(To | Dir, 0.0) * Dir).SizeSquared(); Off < Best)
				{
					Best = Off;
					Nearest = Bone.Key;
				}
			}
		}
		US_RESULT(FName) = Nearest;
	}
	US_NATIVE(HasAnim)
	{
		USP_GET_NAME(Sequence);
		USP_FINISH;
		const USPresentation::IBody* Body = USPresentation::FindBody(Self);
		US_RESULT(uint32) = (Body ? Body->Has(Sequence) : Self && Self->World && Self->World->HasPresentationAnim(Self, Sequence)) ? 1u : 0u;
	}
	US_NATIVE(EmitterKill)
	{
		USP_FINISH;
		if (Self && Self->World)
		{
			Self->World->KillEmitter(Self);
		}
	}

	/** On a ParticleEmitter: the calls come from its actor's script (Emitter.SpawnParticle, Trigger, Reset), which knows whose it is, or from another's. */
	void CallParticles(FUSObject* Self, const FUSObject* Emitter, USPresentation::FEmitterCall::EKind Kind, int32 Num = 0)
	{
		static const FName EmitterKind(TEXT("Emitter"));
		Emitter = Emitter && Emitter->IsA(EmitterKind) ? Emitter : Self ? Self->Outer : nullptr;
		FUSProperty* P = Emitter && Emitter->Data && (Emitter->Flags & USF_Actor) ? Emitter->FindProperty(TEXT("Emitters")) : nullptr;
		if (!P || P->Type != EUSType::Array || !P->Inner || P->Inner->Type != EUSType::Object)
		{
			return;
		}
		const FUSScriptArray& All = *reinterpret_cast<const FUSScriptArray*>(Emitter->Data + P->Offset);
		for (int32 i = 0; i < All.Num && All.Data; ++i)
		{
			if (*reinterpret_cast<FUSObject* const*>(All.Data + i * P->Inner->ElementSize) == Self)
			{
				USPresentation::AddCall(Emitter, { Kind, i, Num });
				return;
			}
		}
	}
	US_NATIVE(ParticlesSpawn)
	{
		USP_GET_INT(Amount);
		USP_FINISH;
		CallParticles(Self, Stack.Object, USPresentation::FEmitterCall::EKind::Spawn, Amount);
	}
	US_NATIVE(ParticlesTrigger)
	{
		USP_FINISH;
		CallParticles(Self, Stack.Object, USPresentation::FEmitterCall::EKind::Trigger);
	}
	US_NATIVE(ParticlesReset)
	{
		USP_FINISH;
		CallParticles(Self, Stack.Object, USPresentation::FEmitterCall::EKind::Reset);
	}
	US_NATIVE(ParticlesResetTrail)
	{
		USP_FINISH;
		CallParticles(Self, Stack.Object, USPresentation::FEmitterCall::EKind::ResetTrail);
	}

	void PlaySequence(FUSObject* Self, FName Sequence, float Rate, float Tween, int32 Channel, bool bLoop, void* Result)
	{
		bool bHas = true;
		if (USPresentation::IBody* Body = USPresentation::FindBody(Self))
		{
			bHas = Body->Play(Channel, Sequence, Rate, Tween, bLoop);
		}
		else if (Channel == 0)
		{
			USPresentation::SetAnim(Self, Sequence, Rate, Tween, bLoop, false);
		}
		US_RESULT(uint32) = bHas ? 1u : 0u;
	}
	US_NATIVE(PlayMusic)
	{
		USP_GET_STR(Song);
		USP_GET_FLOAT_OPTX(Fade, 0.f);
		USP_FINISH;
		US_RESULT(int32) = Self && Self->World ? Self->World->PlayMusic(Song, Fade) : 0;
	}
	US_NATIVE(StopMusic)
	{
		USP_GET_INT(Song);
		USP_GET_FLOAT_OPTX(Fade, 0.f);
		USP_FINISH;
		if (Self && Self->World && Song != 0)
		{
			Self->World->StopMusic(Song, Fade);
		}
	}
	US_NATIVE(StopAllMusic)
	{
		USP_GET_FLOAT_OPTX(Fade, 0.f);
		USP_FINISH;
		if (Self && Self->World)
		{
			Self->World->StopMusic(0, Fade);
		}
	}
	US_NATIVE(PlayAnim)
	{
		USP_GET_NAME(Sequence);
		USP_GET_FLOAT_OPTX(Rate, 1.f);
		USP_GET_FLOAT_OPTX(TweenTime, 0.f);
		USP_GET_INT_OPTX(Channel, 0);
		USP_FINISH;
		PlaySequence(Self, Sequence, Rate, TweenTime, Channel, false, Result);
	}
	US_NATIVE(LoopAnim)
	{
		USP_GET_NAME(Sequence);
		USP_GET_FLOAT_OPTX(Rate, 1.f);
		USP_GET_FLOAT_OPTX(TweenTime, 0.f);
		USP_GET_INT_OPTX(Channel, 0);
		USP_FINISH;
		PlaySequence(Self, Sequence, Rate, TweenTime, Channel, true, Result);
	}
	/** It only goes over to the first frame. (Of what is not a body of several channels nobody has needed that.) */
	US_NATIVE(TweenAnim)
	{
		USP_GET_NAME(Sequence);
		USP_GET_FLOAT(Time);
		USP_GET_INT_OPTX(Channel, 0);
		USP_FINISH;
		USPresentation::IBody* Body = USPresentation::FindBody(Self);
		US_RESULT(uint32) = Body && Body->Play(Channel, Sequence, 0.f, Time, false) ? 1u : 0u;
	}
	US_NATIVE(AnimBlendParams)
	{
		USP_GET_INT(Stage);
		USP_GET_FLOAT_OPTX(BlendAlpha, 0.f);
		USP_GET_FLOAT_OPTX(InTime, 0.f);
		USP_GET_FLOAT_OPTX(OutTime, 0.f);
		USP_GET_NAME_OPTX(BoneName, NAME_None);
		USP_GET_UBOOL_OPTX(bGlobalPose, false);
		USP_FINISH;
		if (USPresentation::IBody* Body = USPresentation::FindBody(Self))
		{
			Body->Blend(Stage, BlendAlpha, InTime, OutTime, BoneName);
		}
	}
	US_NATIVE(AnimBlendToAlpha)
	{
		USP_GET_INT(Stage);
		USP_GET_FLOAT(TargetAlpha);
		USP_GET_FLOAT(TimeInterval);
		USP_FINISH;
		if (USPresentation::IBody* Body = USPresentation::FindBody(Self))
		{
			Body->BlendTo(Stage, TargetAlpha, TimeInterval);
		}
	}
	US_NATIVE(GetAnimParams)
	{
		USP_GET_INT(Channel);
		USP_GET_REF(FName, OutSeqName);
		USP_GET_REF(float, OutAnimFrame);
		USP_GET_REF(float, OutAnimRate);
		USP_FINISH;
		*OutSeqName = NAME_None;
		*OutAnimFrame = *OutAnimRate = 0.f;
		if (const USPresentation::IBody* Body = USPresentation::FindBody(Self))
		{
			Body->GetParams(Channel, *OutSeqName, *OutAnimFrame, *OutAnimRate);
		}
	}
	US_NATIVE(StopAnimating)
	{
		USP_GET_UBOOL_OPTX(bClearAllButBase, false);
		USP_FINISH;
		if (USPresentation::IBody* Body = USPresentation::FindBody(Self))
		{
			Body->Stop(bClearAllButBase != 0);
			return;
		}
		const USPresentation::FAnim* A = USPresentation::FindAnim(Self);
		USPresentation::SetAnim(Self, A ? A->Sequence : NAME_None, 0.f, 0.f, false, true);
	}
	/** Time: a share of the sequence, or with UnitFlag 1 the number of a frame. */
	US_NATIVE(SetAnimFrame)
	{
		USP_GET_FLOAT(Time);
		USP_GET_INT_OPTX(Channel, 0);
		USP_GET_INT_OPTX(UnitFlag, 0);
		USP_FINISH;
		if (USPresentation::IBody* Body = USPresentation::FindBody(Self))
		{
			Body->SetFrame(Channel, Time, UnitFlag == 1);
		}
		else if (Channel == 0)
		{
			USPresentation::SetAnimFrame(Self, Time, UnitFlag == 1);
		}
	}
	/** (Nothing is known of an actor that nobody shows.) */
	US_NATIVE(IsAnimating)
	{
		USP_GET_INT_OPTX(Channel, 0);
		USP_FINISH;
		const USPresentation::IBody* Body = USPresentation::FindBody(Self);
		US_RESULT(uint32) = (Body ? Body->IsPlaying(Channel) : Channel == 0 && USPresentation::IsAnimating(Self)) ? 1u : 0u;
	}
	US_NATIVE(IsTweening)
	{
		USP_GET_INT(Channel);
		USP_FINISH;
		const USPresentation::IBody* const Body = USPresentation::FindBody(Self);
		US_RESULT(uint32) = Body && Body->IsTweening(Channel) ? 1u : 0u;
	}
	US_NATIVE(FreezeAnimAt)
	{
		USP_GET_FLOAT(Time);
		USP_GET_INT_OPTX(Channel, 0);
		USP_FINISH;
		if (USPresentation::IBody* const Body = USPresentation::FindBody(Self))
		{
			Body->Freeze(Channel, Time);
		}
	}
	US_NATIVE(AnimStopLooping)
	{
		USP_GET_INT_OPTX(Channel, 0);
		USP_FINISH;
		if (USPresentation::IBody* const Body = USPresentation::FindBody(Self))
		{
			Body->StopLooping(Channel);
		}
	}
	/** So long the actions of a filmed scene take. */
	US_NATIVE(GetTotalSceneTime)
	{
		USP_FINISH;
		float Seconds = 0.f;
		for (const FUSObject* Action : USValues::ReadObjects(Self, FName(TEXT("Actions"))))
		{
			Seconds += USValues::Read<float>(Action, TEXT("Duration"));
		}
		US_RESULT(float) = Seconds;
	}
	/** Backwards: where the bone's axes were is what the rotation says (measured on a Cicada). Space: all of UT2004's code turns bones in their own frame, 0. */
	US_NATIVE(SetBoneRotation)
	{
		USP_GET_NAME(BoneName);
		USP_GET_ROTATOR_OPTX(BoneTurn, FUSRotator(0, 0, 0));
		USP_GET_INT_OPTX(Space, 0);
		USP_GET_FLOAT_OPTX(Alpha, 1.f);
		USP_FINISH;
		USPresentation::TurnBone(Self, BoneName, FQuat::Slerp(FQuat::Identity, USUnits::FromUE2(BoneTurn).Quaternion().Inverse(), FMath::Clamp(double(Alpha), 0.0, 1.0)));
	}

	// ---- StreamBase (music player paths) ----
	US_NATIVE(GetPathSeparator) { USP_FINISH; US_RESULT(FString) = TEXT("/"); }
	US_NATIVE(IsCaseSensitive) { USP_FINISH; US_RESULT(uint32) = PLATFORM_LINUX ? 1u : 0u; }
	US_NATIVE(Multiply_StrStr) { USP_GET_STR(A); USP_GET_STR(B); USP_FINISH; US_RESULT(FString) = A.IsEmpty() ? B : (A.EndsWith(TEXT("/")) ? A + B : A + TEXT("/") + B); }
	US_NATIVE(MultiplyEqual_StrStr)
	{
		USP_GET_STR_REF(A); USP_GET_STR(B); USP_FINISH;
		*A = A->IsEmpty() ? B : (A->EndsWith(TEXT("/")) ? *A + B : *A + TEXT("/") + B);
		US_RESULT(FString) = *A;
	}

	// ---- presentation (no visual effect for script actors yet): consume parameters quietly ----
	US_NATIVE(Quiet) { USSkipNativeParms(Stack); }
	US_NATIVE(ReturnFalse) { USSkipNativeParms(Stack); if (Result) { US_RESULT(uint32) = 0; } }
	/** Any player sees it: it has been drawn a moment ago. */
	US_NATIVE(PlayerCanSeeMe)
	{
		USP_FINISH;
		const FUSEngineProps& P = USProps();
		FUSObject* Level = P.Level.Get<FUSObject*>(Self);
		US_RESULT(uint32) = Level && P.TimeSeconds.Get<float>(Level) - USValues::Read<float>(Self, TEXT("LastRenderTime"), -1000.f) < 0.5f ? 1u : 0u;
	}
	// ---- a limp body (ArenaRagdoll) ----
	USkeletalMeshComponent* RagdollOf(FUSObject* Self) { return Self && Self->World ? Self->World->GetPresentationRagdoll(Self) : nullptr; }

	/** A parameter of the type InterpCurve: its points. */
	ArenaRagdoll::FCurve GetCurve(FUSFrame& Stack)
	{
		alignas(16) uint8 Curve[64] = {};
		US_STEP_PARM(Curve);
		const FUSScriptArray& Points = *reinterpret_cast<const FUSScriptArray*>(Curve);
		const ArenaRagdoll::FCurve Out = Points.Data && Points.Num > 0 ? ArenaRagdoll::FCurve(reinterpret_cast<const FVector2f*>(Points.Data), Points.Num) : ArenaRagdoll::FCurve();
		FMemory::Free(Points.Data);
		return Out;
	}
	US_NATIVE(KAddBoneLifter)
	{
		USP_GET_NAME(Bone);
		const ArenaRagdoll::FCurve Speed = GetCurve(Stack);
		USP_GET_FLOAT(Friction);
		const ArenaRagdoll::FCurve Softness = GetCurve(Stack);
		USP_FINISH;
		if (USkeletalMeshComponent* Body = RagdollOf(Self))
		{
			ArenaRagdoll::Lift(*Body, Bone, Speed, Friction, Softness);
		}
	}
	US_NATIVE(KRemoveLifterFromBone)
	{
		USP_GET_NAME(Bone);
		USP_FINISH;
		if (USkeletalMeshComponent* Body = Bone.IsNone() ? nullptr : RagdollOf(Self))
		{
			ArenaRagdoll::LetDown(*Body, Bone);
		}
	}
	US_NATIVE(KRemoveAllBoneLifters)
	{
		USP_FINISH;
		if (USkeletalMeshComponent* Body = RagdollOf(Self))
		{
			ArenaRagdoll::LetDown(*Body, NAME_None);
		}
	}
	US_NATIVE(KSetActorGravScale)
	{
		USP_GET_FLOAT(Share);
		USP_FINISH;
		if (USkeletalMeshComponent* Body = RagdollOf(Self))
		{
			ArenaRagdoll::SetGravity(*Body, Share);
		}
	}
	US_NATIVE(KSetBlockKarma)
	{
		USP_GET_UBOOL(bBlock);
		USP_FINISH;
		if (USkeletalMeshComponent* Body = bBlock ? nullptr : RagdollOf(Self))
		{
			ArenaRagdoll::PassThroughAll(*Body);
		}
	}

	US_NATIVE(SetBoneScale)
	{
		USP_GET_INT(Slot);
		USP_GET_FLOAT_OPTX(Scale, 1.f);
		USP_GET_NAME_OPTX(Bone, NAME_None);
		USP_FINISH;
		if (Bone == FName(TEXT("head")) && Scale > 0.f)
		{
			USProps().HeadScale.Set<float>(Self, Scale);
		}
		else if (Self->World)
		{
			Self->World->SetPresentationBoneScale(Self, Bone, Scale);
		}
	}

	/**
	 * ONSWeapon.LimitPitch(Pitch, ForwardRotation, WeaponYaw): how far up and down one can look with a gun, on a vehicle that is turned like
	 * that. Both limits, PitchUpLimit and PitchDownLimit, move by -Roll sin(a) + Pitch (1 + cos(a) - sin(a)) / 2, where a is the yaw at which
	 * the gun stands now (CurrentAim: with a slow turret they follow the view later), or the given one. (Measured on a slope, in eight
	 * directions each, with five kinds of seats; what is left over is less than a twentieth of a degree.)
	 */
	US_NATIVE(LimitPitch)
	{
		USP_GET_INT(Pitch);
		USP_GET_ROTATOR(Forward);
		USP_GET_INT_OPTX(WeaponYaw, USValues::Read<FUSRotator>(Self, TEXT("CurrentAim"), FUSRotator()).Yaw);
		USP_FINISH;
		const auto Signed = [](int32 V) { return int32(int16(V & 65535)); };
		const int32 Up = USValues::Read<int32>(Self, TEXT("PitchUpLimit"), 0), Down = USValues::Read<int32>(Self, TEXT("PitchDownLimit"), 0);
		int32 Now = Signed(Pitch);
		if (Down - Up < 65536 && Down > Up)
		{
			const double A = Signed(WeaponYaw) * UE_DOUBLE_PI / 32768.0;
			const double Tilt = -Signed(Forward.Roll) * FMath::Sin(A) + Signed(Forward.Pitch) * (1.0 + FMath::Cos(A) - FMath::Sin(A)) / 2.0;
			Now = FMath::Clamp(Now, FMath::Min(Down - 65536 + int32(Tilt), Up + int32(Tilt)), Up + int32(Tilt));
		}
		US_RESULT(int32) = Now & 65535;
	}
}

void USRegisterBridgeOverrides();

void USNatives::RegisterEngine()
{
	USRegisterBridgeOverrides();
	RegisterCanvas();
	RegisterGUI();
	using namespace USEngineNatives;
	static const FUSNativeEntry Entries[] = {
		{ TEXT("ObjectPool"), TEXT("AllocateObject"), &AllocateObject },
		{ TEXT("ObjectPool"), TEXT("FreeObject"), &FreeObject },
		{ TEXT("ObjectPool"), TEXT("Shrink"), &ShrinkPool },
		{ TEXT("Security"), TEXT("NativePerform"), &SecurityNativePerform },
		{ TEXT("Security"), TEXT("LocalPerform"), &SecurityLocalPerform },
		{ TEXT("PlayerController"), TEXT("GetPlayerIDHash"), &GetPlayerIDHash },
		{ TEXT("GameStats"), TEXT("GetStatsIdentifier"), &GetStatsIdentifier },
		{ TEXT("PlayerController"), TEXT("GetEntryLevel"), &GetEntryLevel },
		{ TEXT("PlayerController"), TEXT("GetServerNetworkAddress"), &GetServerNetworkAddress },
		{ TEXT("Actor"), TEXT("Spawn"), &Spawn }, { TEXT("Actor"), TEXT("Destroy"), &Destroy }, { TEXT("Actor"), TEXT("Error"), &ActorError },
		{ TEXT("Actor"), TEXT("SetTimer"), &SetTimer }, { TEXT("Actor"), TEXT("Sleep"), &Sleep }, { TEXT("Actor"), TEXT("FinishAnim"), &FinishAnim },
		{ TEXT("Actor"), TEXT("FinishInterpolation"), &FinishInterpolation },
		{ TEXT("Actor"), TEXT("SetLocation"), &SetLocation }, { TEXT("Actor"), TEXT("SetRotation"), &SetRotation }, { TEXT("Actor"), TEXT("Move"), &Move },
		{ TEXT("Actor"), TEXT("SetPhysics"), &SetPhysics }, { TEXT("Actor"), TEXT("SetOwner"), &SetOwner }, { TEXT("Actor"), TEXT("SetBase"), &SetBase }, { TEXT("Actor"), TEXT("IsJoinedTo"), &IsJoinedTo },
		{ TEXT("Actor"), TEXT("SetCollision"), &SetCollision }, { TEXT("Actor"), TEXT("SetCollisionSize"), &SetCollisionSize },
		{ TEXT("Actor"), TEXT("SetDrawScale"), &SetDrawScale },
		{ TEXT("Actor"), TEXT("Trace"), &Trace }, { TEXT("Actor"), TEXT("FastTrace"), &FastTrace },
		{ TEXT("Actor"), TEXT("TraceThisActor"), &TraceThisActor },
		// (damage is the business of the game itself, not of the code that runs for its looks)
		{ TEXT("Projectile"), TEXT("HurtRadius"), &Quiet },
		{ TEXT("Projector"), TEXT("AttachProjector"), &AttachProjector }, { TEXT("Projector"), TEXT("DetachProjector"), &DetachProjector },
		{ TEXT("Projector"), TEXT("AbandonProjector"), &AbandonProjector },
		{ TEXT("Projector"), TEXT("AttachActor"), &Quiet }, { TEXT("Projector"), TEXT("DetachActor"), &Quiet },
		{ TEXT("Actor"), TEXT("AllActors"), &AllActors }, { TEXT("Actor"), TEXT("DynamicActors"), &DynamicActors },
		{ TEXT("Actor"), TEXT("ChildActors"), &ChildActors }, { TEXT("Actor"), TEXT("BasedActors"), &BasedActors },
		{ TEXT("Pawn"), TEXT("AllInventory"), &AllInventory },
		{ TEXT("Actor"), TEXT("TouchingActors"), &TouchingActors }, { TEXT("Actor"), TEXT("RadiusActors"), &RadiusActors },
		{ TEXT("Actor"), TEXT("VisibleActors"), &VisibleActors }, { TEXT("Actor"), TEXT("VisibleCollidingActors"), &VisibleCollidingActors },
		{ TEXT("Actor"), TEXT("CollidingActors"), &CollidingActors }, { TEXT("ZoneInfo"), TEXT("ZoneActors"), &ZoneActors },
		{ TEXT("Controller"), TEXT("AddController"), &AddController }, { TEXT("Controller"), TEXT("RemoveController"), &RemoveController },
		{ TEXT("Actor"), TEXT("AllControllers"), &AllControllers }, { TEXT("SceneManager"), TEXT("GetTotalSceneTime"), &GetTotalSceneTime },
		{ TEXT("Controller"), TEXT("LineOfSightTo"), &LineOfSightTo }, { TEXT("Controller"), TEXT("MoveTo"), &LatentMoveDone },
		{ TEXT("Controller"), TEXT("MoveToward"), &LatentMoveDone }, { TEXT("Controller"), TEXT("FinishRotation"), &LatentMoveDone },
		{ TEXT("Controller"), TEXT("WaitForLanding"), &LatentMoveDone },
		{ TEXT("Actor"), TEXT("GetURLMap"), &GetURLMap }, { TEXT("LevelInfo"), TEXT("GetLocalURL"), &GetLocalURL },
		{ TEXT("LevelInfo"), TEXT("GetAddressURL"), &GetAddressURL }, { TEXT("Actor"), TEXT("ConsoleCommand"), &ConsoleCommand },
		{ TEXT("PlayerController"), TEXT("ConsoleCommand"), &ConsoleCommand }, { TEXT("Interaction"), TEXT("ConsoleCommand"), &InteractionConsoleCommand },
		{ TEXT("GameInfo"), TEXT("ParseKillMessage"), &ParseKillMessage },
		{ TEXT("GameInfo"), TEXT("MakeColorCode"), &MakeColorCode }, { TEXT("GameInfo"), TEXT("StripColor"), &StripColor },
		{ TEXT("Pawn"), TEXT("Get4WayDirection"), &Get4WayDirection }, { TEXT("PlayerController"), TEXT("SetNetSpeed"), &SetNetSpeed },
		{ TEXT("Actor"), TEXT("GetUrlOption"), &GetUrlOption }, { TEXT("PlayerController"), TEXT("GetURLProtocol"), &GetURLProtocol },
	 { TEXT("GameInfo"), TEXT("GetNetworkNumber"), &GetNetworkNumber },
		{ TEXT("LevelInfo"), TEXT("GetPhysicsVolume"), &GetPhysicsVolume },
		{ TEXT("Actor"), TEXT("GetCacheEntry"), &GetCacheEntry },
		{ TEXT("Actor"), TEXT("Add_ColorColor"), &Add_ColorColor }, { TEXT("Actor"), TEXT("Subtract_ColorColor"), &Subtract_ColorColor },
		{ TEXT("Actor"), TEXT("Multiply_ColorFloat"), &Multiply_ColorFloat }, { TEXT("Actor"), TEXT("Multiply_FloatColor"), &Multiply_FloatColor },
		{ TEXT("Actor"), TEXT("SetBoneScale"), &SetBoneScale }, { TEXT("ONSWeapon"), TEXT("LimitPitch"), &LimitPitch },
		{ TEXT("Actor"), TEXT("GetBoneCoords"), &GetBoneCoords }, { TEXT("Actor"), TEXT("GetBoneRotation"), &GetBoneRotation },
		{ TEXT("Actor"), TEXT("GetClosestBone"), &GetClosestBone },
		{ TEXT("Emitter"), TEXT("Kill"), &EmitterKill }, { TEXT("Actor"), TEXT("KSetStayUprightParams"), &Quiet },
		{ TEXT("ParticleEmitter"), TEXT("SpawnParticle"), &ParticlesSpawn }, { TEXT("ParticleEmitter"), TEXT("Trigger"), &ParticlesTrigger },
		{ TEXT("ParticleEmitter"), TEXT("Reset"), &ParticlesReset }, { TEXT("TrailEmitter"), TEXT("ResetTrail"), &ParticlesResetTrail },
		{ TEXT("Actor"), TEXT("KSetStayUpright"), &Quiet },
		{ TEXT("Actor"), TEXT("KAddBoneLifter"), &KAddBoneLifter }, { TEXT("Actor"), TEXT("KRemoveLifterFromBone"), &KRemoveLifterFromBone },
		{ TEXT("Actor"), TEXT("KRemoveAllBoneLifters"), &KRemoveAllBoneLifters }, { TEXT("Actor"), TEXT("KSetActorGravScale"), &KSetActorGravScale },
		{ TEXT("Actor"), TEXT("KSetBlockKarma"), &KSetBlockKarma },
		// (the pose is our native pawn's: xPawn.AssignInitialPose's BoneRefresh after its bone setup does nothing here)
		{ TEXT("Actor"), TEXT("BoneRefresh"), &Quiet },
		// presentation / physics details without an effect on script logic yet
		{ TEXT("Actor"), TEXT("GetSoundDuration"), &GetSoundDuration },
		{ TEXT("Actor"), TEXT("PlaySound"), &PlaySound }, { TEXT("Actor"), TEXT("PlayOwnedSound"), &PlayOwnedSound }, { TEXT("Actor"), TEXT("DemoPlaySound"), &Quiet },
		{ TEXT("Actor"), TEXT("MakeNoise"), &Quiet }, { TEXT("Actor"), TEXT("PlayAnim"), &PlayAnim }, { TEXT("Actor"), TEXT("LoopAnim"), &LoopAnim },
		{ TEXT("Actor"), TEXT("TweenAnim"), &TweenAnim }, { TEXT("Actor"), TEXT("GetAnimParams"), &GetAnimParams }, { TEXT("Actor"), TEXT("IsAnimating"), &IsAnimating }, { TEXT("Actor"), TEXT("HasAnim"), &HasAnim },
		{ TEXT("Actor"), TEXT("SetAnimFrame"), &SetAnimFrame },
		{ TEXT("Actor"), TEXT("StopAnimating"), &StopAnimating }, { TEXT("Actor"), TEXT("AnimBlendParams"), &AnimBlendParams }, { TEXT("Actor"), TEXT("AnimBlendToAlpha"), &AnimBlendToAlpha },
		{ TEXT("Actor"), TEXT("SetDrawType"), &SetDrawType }, { TEXT("Actor"), TEXT("SetStaticMesh"), &SetStaticMesh }, { TEXT("Actor"), TEXT("LinkMesh"), &LinkMesh },
		{ TEXT("Actor"), TEXT("LinkSkelAnim"), &Quiet }, { TEXT("Actor"), TEXT("IsTweening"), &IsTweening }, { TEXT("Actor"), TEXT("FreezeAnimAt"), &FreezeAnimAt }, { TEXT("Actor"), TEXT("AnimStopLooping"), &AnimStopLooping }, { TEXT("Actor"), TEXT("SetDrawScale3D"), &SetDrawScale3D }, { TEXT("Actor"), TEXT("SetBoneRotation"), &SetBoneRotation },
		{ TEXT("Actor"), TEXT("SetBoneDirection"), &Quiet }, { TEXT("Actor"), TEXT("SetBoneLocation"), &Quiet }, { TEXT("Actor"), TEXT("Clock"), &Quiet },
		{ TEXT("Actor"), TEXT("UnClock"), &Quiet }, { TEXT("Actor"), TEXT("DrawDebugLine"), &Quiet }, { TEXT("Actor"), TEXT("DrawDebugSphere"), &Quiet },
		{ TEXT("Actor"), TEXT("DrawStayingDebugLine"), &Quiet }, { TEXT("Actor"), TEXT("ClearStayingDebugLines"), &Quiet },
		{ TEXT("Actor"), TEXT("KAddImpulse"), &Quiet }, { TEXT("Actor"), TEXT("KWake"), &Quiet },
		{ TEXT("Actor"), TEXT("PlayMusic"), &PlayMusic }, { TEXT("Actor"), TEXT("StopMusic"), &StopMusic }, { TEXT("Actor"), TEXT("StopAllMusic"), &StopAllMusic },
		{ TEXT("Actor"), TEXT("PlayFeedbackEffect"), &Quiet }, { TEXT("Actor"), TEXT("StopFeedbackEffect"), &Quiet },
		{ TEXT("Actor"), TEXT("PlayerCanSeeMe"), &PlayerCanSeeMe }, { TEXT("Actor"), TEXT("AttachToBone"), &AttachToBone },
		{ TEXT("Actor"), TEXT("DetachFromBone"), &DetachFromBone }, { TEXT("Actor"), TEXT("AutonomousPhysics"), &Quiet }, { TEXT("Actor"), TEXT("MoveSmooth"), &ReturnFalse },
		{ TEXT("Actor"), TEXT("SetRelativeLocation"), &SetRelativeLocation }, { TEXT("Actor"), TEXT("SetRelativeRotation"), &SetRelativeRotation },
		{ TEXT("Actor"), TEXT("AddToPackageMap"), &Quiet }, { TEXT("Actor"), TEXT("ResetStaticFilterState"), &Quiet },
		{ TEXT("LevelInfo"), TEXT("IsEntry"), &ReturnFalse }, { TEXT("LevelInfo"), TEXT("IsDemoBuild"), &ReturnFalse },
		{ TEXT("LevelInfo"), TEXT("DetailChange"), &Quiet }, { TEXT("LevelInfo"), TEXT("IsSoftwareRendering"), &ReturnFalse },
		{ TEXT("LevelInfo"), TEXT("IsPendingConnection"), &ReturnFalse }, { TEXT("LevelInfo"), TEXT("UpdateDistanceFogLOD"), &Quiet },
		{ TEXT("LevelInfo"), TEXT("ForceLoadTexture"), &Quiet }, { TEXT("Pickup"), TEXT("AddToNavigation"), &Quiet },
		{ TEXT("Pickup"), TEXT("RemoveFromNavigation"), &Quiet }, { TEXT("Weapon"), TEXT("InitWeaponFires"), &InitWeaponFires },
		{ TEXT("Volume"), TEXT("Encompasses"), &ReturnFalse }, { TEXT("Pawn"), TEXT("ReachedDestination"), &ReturnFalse },
		{ TEXT("Controller"), TEXT("CanSee"), &ReturnFalse }, { TEXT("Controller"), TEXT("InLatentExecution"), &ReturnFalse },
		{ TEXT("Controller"), TEXT("StopWaiting"), &Quiet }, { TEXT("PlayerController"), TEXT("ClientTravel"), &Quiet },
		{ TEXT("PlayerController"), TEXT("ResetKeyboard"), &Quiet }, { TEXT("PlayerController"), TEXT("SetViewTarget"), &Quiet },
		{ TEXT("GameInfo"), TEXT("SavePackage"), &ReturnFalse },
		{ TEXT("StreamBase"), TEXT("GetPathSeparator"), &GetPathSeparator }, { TEXT("StreamBase"), TEXT("IsCaseSensitive"), &IsCaseSensitive },
		{ TEXT("StreamBase"), TEXT("Multiply_StrStr"), &Multiply_StrStr }, { TEXT("StreamBase"), TEXT("MultiplyEqual_StrStr"), &MultiplyEqual_StrStr },
	};
	Register(Entries, UE_ARRAY_COUNT(Entries));
}

namespace USPresentationLocal
{
	TMap<const FUSObject*, USPresentation::FAnim>& Anims()
	{
		static TMap<const FUSObject*, USPresentation::FAnim> M;
		return M;
	}
	TMap<const FUSObject*, TMap<FName, FQuat>>& Turns()
	{
		static TMap<const FUSObject*, TMap<FName, FQuat>> M;
		return M;
	}
	TMap<const FUSObject*, TArray<USPresentation::FEmitterCall>>& Calls()
	{
		static TMap<const FUSObject*, TArray<USPresentation::FEmitterCall>> M;
		return M;
	}
}

const USPresentation::FAnim* USPresentation::FindAnim(const FUSObject* Actor)
{
	return USPresentationLocal::Anims().Find(Actor);
}

void USPresentation::SetAnim(const FUSObject* Actor, FName Sequence, float Rate, float Tween, bool bLoop, bool bStopped)
{
	if (!Actor)
	{
		return;
	}
	FAnim& A = USPresentationLocal::Anims().FindOrAdd(Actor);
	A.Sequence = Sequence;
	A.Rate = Rate;
	A.Tween = Tween;
	A.bLoop = bLoop;
	A.bStopped = bStopped;
	A.bPlaying = A.bFollowed && !bStopped && Rate > 0.f;
	++A.Serial;
}

void USPresentation::SetAnimFrame(const FUSObject* Actor, float Frame, bool bIsNumber)
{
	if (FAnim* A = USPresentationLocal::Anims().Find(Actor))
	{
		A->Frame = Frame;
		A->bFrameIsNumber = bIsNumber;
		++A->FrameSerial;
	}
}

void USPresentation::FollowAnim(const FUSObject& Actor, bool bPlaying)
{
	FAnim& A = USPresentationLocal::Anims().FindOrAdd(&Actor);
	A.bFollowed = true;
	A.bPlaying = bPlaying;
}

bool USPresentation::IsAnimating(const FUSObject* Actor)
{
	const FAnim* A = USPresentationLocal::Anims().Find(Actor);
	return A && A->bPlaying;
}

const TMap<FName, FQuat>* USPresentation::FindTurns(const FUSObject* Actor)
{
	return USPresentationLocal::Turns().Find(Actor);
}

void USPresentation::TurnBone(const FUSObject* Actor, FName Bone, const FQuat& Turn)
{
	if (Actor && !Bone.IsNone())
	{
		USPresentationLocal::Turns().FindOrAdd(Actor).Add(Bone, Turn);
	}
}

USPresentation::IBody* USPresentation::FindBody(FUSObject* Actor)
{
	static const FName Pawn(TEXT("Pawn"));
	const AArenaCharacter* Native = Actor && Actor->World && Actor->IsA(Pawn) ? Cast<AArenaCharacter>(Actor->World->GetPresentationActor(Actor)) : nullptr;
	return Native ? Native->GetBodyAnim() : Actor && Actor->World ? Actor->World->GetAnimBody(Actor) : nullptr;
}

void USPresentation::AddCall(const FUSObject* Emitter, const FEmitterCall& Call)
{
	TArray<FEmitterCall>& Calls = USPresentationLocal::Calls().FindOrAdd(Emitter);
	if (Calls.Num() < 256) // (nobody may take them)
	{
		Calls.Add(Call);
	}
}

TArray<USPresentation::FEmitterCall> USPresentation::TakeCalls(const FUSObject* Emitter)
{
	TArray<FEmitterCall> Calls;
	USPresentationLocal::Calls().RemoveAndCopyValue(Emitter, Calls);
	return Calls;
}

void USPresentation::Forget(const FUSObject* Actor)
{
	USPresentationLocal::Anims().Remove(Actor);
	USPresentationLocal::Turns().Remove(Actor);
	USPresentationLocal::Calls().Remove(Actor);
	USEngineNatives::DropProjectorMark(Actor);
}

#endif // OPENUT2K4_USCRIPT_ENABLED
