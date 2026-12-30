#include "ArenaEffectPreload.h"
#include "OpenUT2k4.h"
#include "ArenaArt.h"
#include "ArenaEmitters.h"
#include "ArenaINV_Monster.h"
#include "ArenaLevelBuilder.h"
#include "ArenaRuntimeContent.h"
#include "ArenaSPData.h"
#include "ArenaScriptEffects.h"
#include "ArenaUE2Effects.h"
#include "ArenaWeapon.h"
#include "ArenaWeaponHand.h"
#include "ArenaWeapons.h"
#include "ArenaWeaponsExtra.h"
#include "EngineUtils.h"
#include "Animation/AnimSequence.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Net/UE2NetModContent.h"
#include "Net/UE2NetModWeapons.h"
#include "UScript/ArenaUScript.h"
#include "UScript/UScriptBridge.h"
#include "UScript/UScriptCore.h"
#include "UScript/UScriptRuntime.h"

static TAutoConsoleVariable<int32> CVarPreload(TEXT("arena.PreloadEffects"), 1, TEXT("1: loads at the start of a match what its shots and explosions show; 0: when it is needed first"));

namespace ArenaEffectPreloadLocal
{
	/** What the classes name, in the order in which it is found. */
	struct FWalk
	{
		TSet<const FUSObject*> Seen;
		TSet<const FUSStruct*> Read;
		TArray<FUSClass*> Classes;
		TArray<FString> Pictures, Marks, Meshes, Bodies, Sounds;
		/** The class that is read, and whether what it names is seen when its effects are: a weapon also names its icons. */
		const FUSClass* Reader = nullptr;
		bool bShows = false;

		static bool IsA(const FUSClass& Class, std::initializer_list<const TCHAR*> Names)
		{
			for (const FUSClass* C = &Class; C; C = C->GetSuperClass())
			{
				for (const TCHAR* Name : Names)
				{
					if (C->Name == Name)
					{
						return true;
					}
				}
			}
			return false;
		}

		/** Not what takes part in the game, nor the interface: these are reached by the classes to begin with only. */
		static bool IsFollowed(const FUSClass& Class)
		{
			if (IsA(Class, { TEXT("Actor") }))
			{
				return IsA(Class, { TEXT("Vehicle") }) || !IsA(Class, { TEXT("Pawn"), TEXT("Controller"), TEXT("Inventory"), TEXT("Pickup"), TEXT("Info"), TEXT("NavigationPoint"), TEXT("HUD"), TEXT("Mover"),
					TEXT("Triggers"), TEXT("Menu"), TEXT("LocalMessage") });
			}
			return IsA(Class, { TEXT("WeaponFire"), TEXT("DamageType"), TEXT("xPawnGibGroup"), TEXT("xPawnSoundGroup") });
		}

		void Add(FUSObject* O)
		{
			if (O && O->Class && IsA(*O->Class, { TEXT("Material") }) && IsA(*Reader, { TEXT("Projector") }))
			{
				Marks.AddUnique(O->GetPathName());
				return;
			}
			bool bKnown = true;
			if (O && O->Class && (bShows || !IsA(*O->Class, { TEXT("Material"), TEXT("StaticMesh"), TEXT("Mesh"), TEXT("SkeletalMesh"), TEXT("VertMesh") })))
			{
				Seen.Add(O, &bKnown);
			}
			if (bKnown)
			{
				return;
			}
			if ((O->Flags & USF_Field) && O->Class->Name == TEXT("Class"))
			{
				if (FUSClass* Class = static_cast<FUSClass*>(O); Class->EnsureLoaded() && IsFollowed(*Class))
				{
					Classes.Add(Class);
				}
			}
			else if (IsA(*O->Class, { TEXT("Sound") }))
			{
				Sounds.Add(O->GetPathName());
			}
			else if (IsA(*O->Class, { TEXT("StaticMesh") }))
			{
				Meshes.Add(O->GetPathName());
			}
			else if (IsA(*O->Class, { TEXT("Mesh"), TEXT("SkeletalMesh"), TEXT("VertMesh") }))
			{
				Bodies.Add(O->GetPathName());
			}
			else if (IsA(*O->Class, { TEXT("Material") }))
			{
				Pictures.Add(O->GetPathName());
			}
		}

		void ReadCode(FUSStruct* Node, FUSClass* Class)
		{
			static const TCHAR* const General[] = { TEXT("Actor"), TEXT("Object"), TEXT("Pawn") };
			for (const TCHAR* Name : General)
			{
				if (Node->Outer && Node->Outer->Name == Name)
				{
					return;
				}
			}
			bool bKnown = false;
			Read.Add(Node, &bKnown);
			if (!bKnown)
			{
				USVM::ForEachCall(Node, Class, [](const USVM::FCallSite&) {}, [this](FUSObject* O) { Add(O); });
			}
		}

		void ReadClass(FUSClass* Class)
		{
			Reader = Class;
			bShows = IsA(*Class, { TEXT("Vehicle"), TEXT("DamageType") }) || (IsA(*Class, { TEXT("Actor") }) && !IsA(*Class, { TEXT("Inventory"), TEXT("Pawn"), TEXT("Info"), TEXT("NavigationPoint") }));
			for (const TPair<FName, FUSFunction*>& Function : Class->FuncMap)
			{
				ReadCode(Function.Value, Class);
			}
			for (const TPair<FName, FUSState*>& State : Class->StateMap)
			{
				ReadCode(State.Value, Class);
				for (const TPair<FName, FUSFunction*>& Function : State.Value->FuncMap)
				{
					ReadCode(Function.Value, Class);
				}
			}
			for (const FUSProperty* Property : Class->RefProps)
			{
				if (Class->Defaults.Num() >= Property->Offset + Property->GetSize())
				{
					Property->VisitReferences(Class->Defaults.GetData() + Property->Offset, [this](FUSObject* O) { Add(O); });
				}
			}
		}

		void Begin(const FString& Path)
		{
			FUSClass* Class = Path.IsEmpty() ? nullptr : FUSRuntime::Get().FindClass(Path);
			bool bKnown = true;
			if (Class && Class->EnsureLoaded())
			{
				Seen.Add(Class, &bKnown);
			}
			if (!bKnown)
			{
				Classes.Add(Class);
			}
		}

		bool Has(const FString& Path) const
		{
			return Classes.ContainsByPredicate([&Path](const FUSClass* Class) { return Class->GetPathName().Equals(Path, ESearchCase::IgnoreCase); });
		}

		void Run()
		{
			for (int32 i = 0; i < Classes.Num() && i < 2000; ++i)
			{
				ReadClass(Classes[i]);
			}
		}
	};

	/** The class that one of the map's markers names. */
	FString PathIn(const TSharedPtr<FJsonObject>& Marker, const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Class = nullptr;
		FString Path;
		return Marker && Marker->TryGetObjectField(Field, Class) && (*Class)->TryGetStringField(TEXT("path"), Path) ? Path : FString();
	}
}

void ArenaEffectPreload::Load(UWorld& World, const TArray<FString>& Roots)
{
	using namespace ArenaEffectPreloadLocal;
	if (CVarPreload.GetValueOnGameThread() == 0 || World.GetNetMode() == NM_DedicatedServer || !ArenaUE2Effects::IsAvailable() || !ArenaUScript::EnsureRuntime())
	{
		return;
	}
	const double Start = FPlatformTime::Seconds();
	FWalk Walk;
	for (const FString& Root : Roots)
	{
		if (const FUSClass* Class = FUSRuntime::Get().FindClass(Root); Class && FWalk::IsA(*Class, { TEXT("Weapon"), TEXT("WeaponAttachment"), TEXT("Projectile"), TEXT("Emitter"), TEXT("xEmitter"), TEXT("Vehicle"),
			TEXT("ONSWeapon"), TEXT("xPawn"), TEXT("Projector"), TEXT("Effects"), TEXT("DamageType") }))
		{
			Walk.Begin(Root);
		}
	}
	TArray<TSubclassOf<AArenaWeapon>> Weapons = ArenaWeaponList::AllWeapons();
	for (const TSubclassOf<AArenaWeapon>& Weapon : Weapons)
	{
		Walk.Begin(ArenaWeaponHand::UE2WeaponClass(Weapon));
	}
	Walk.Begin(TEXT("XGame.xPawn"));
	for (TActorIterator<AArenaLevelBuilder> It(&World); It; ++It)
	{
		for (const FArenaRawMarker& Base : It->GetRawMarkers(TEXT("weapon_bases")))
		{
			Walk.Begin(PathIn(Base.Json, TEXT("weapon_class")));
		}
		for (const FArenaRawMarker& Locker : It->GetRawMarkers(TEXT("weapon_lockers")))
		{
			const TArray<TSharedPtr<FJsonValue>>* Inside = nullptr;
			for (int32 i = 0; Locker.Json && Locker.Json->TryGetArrayField(TEXT("weapons"), Inside) && i < Inside->Num(); ++i)
			{
				Walk.Begin(PathIn((*Inside)[i]->AsObject(), TEXT("weapon_class")));
			}
		}
		for (const TCHAR* List : { TEXT("power_cores"), TEXT("power_nodes") })
		{
			for (const FArenaRawMarker& Node : It->GetRawMarkers(List))
			{
				Walk.Begin(TEXT("Onslaught.") + Node.Class);
			}
		}
		for (const FArenaRawMarker& Factory : It->GetRawMarkers(TEXT("vehicle_factories")))
		{
			const FString Vehicle = PathIn(Factory.Json, TEXT("vehicle_class"));
			Walk.Begin(Vehicle);
			Walk.Begin(ArenaSP::GetStockValue(Vehicle, TEXT("DefaultWeaponClassName")));
			for (const TCHAR* Package : { TEXT("Onslaught"), TEXT("OnslaughtFull"), TEXT("OnslaughtBP"), TEXT("UT2k4Assault"), TEXT("UT2k4AssaultFull") })
			{
				Walk.Begin(FString(Package) + TEXT(".") + Factory.Class); // (what is seen while it is built)
			}
		}
	}
	if (FString(World.URL.GetOption(TEXT("Mode="), TEXT(""))).Equals(TEXT("INV"), ESearchCase::IgnoreCase))
	{
		for (int32 i = 0; i < int32(EArenaINVMonsterType::Count); ++i)
		{
			Walk.Begin(ArenaINV::GetMonsterDef(EArenaINVMonsterType(i)).UE2Class);
			Walk.Begin(ArenaINV::GetMonsterDef(EArenaINVMonsterType(i)).Shot.UE2Class);
		}
		ArenaINV::Preload(World);
	}
	Walk.Run();
	const double Found = FPlatformTime::Seconds();
	for (const auto& [Paths, Kind] : { TPair<const TArray<FString>&, const TCHAR*>(Walk.Pictures, TEXT("")), TPair<const TArray<FString>&, const TCHAR*>(Walk.Marks, TEXT("")),
		TPair<const TArray<FString>&, const TCHAR*>(Walk.Meshes, TEXT("StaticMesh")),
		TPair<const TArray<FString>&, const TCHAR*>(Walk.Bodies, TEXT("SkeletalMesh")), TPair<const TArray<FString>&, const TCHAR*>(Walk.Sounds, TEXT("Sound")) })
	{
		for (const FString& Path : Paths)
		{
			UE2NetModContent::EnsureConverted(Path, Kind); // (what a mod brings along)
		}
	}
	const double Converted = FPlatformTime::Seconds();
	int32 NumEffects = 0;
	for (const FUSClass* Class : Walk.Classes)
	{
		if (FWalk::IsA(*Class, { TEXT("Emitter"), TEXT("xEmitter") }) && !(Class->ClassFlags & USFlags::CLASS_Abstract))
		{
			// one that is made and goes at once has loaded all it needs
			FArenaUE2ActorDesc Desc;
			if (ArenaUE2Effects::GetAnyClassDesc(Class->GetPathName(), Desc))
			{
				Desc.Location = FVector(0.0, 0.0, -900000.0);
				if (AArenaEmitter* Emitter = ArenaUE2Effects::SpawnEmitter(&World, Desc, 0.f))
				{
					Emitter->Destroy();
					++NumEffects;
				}
			}
		}
	}
	const double Shown = FPlatformTime::Seconds();
	for (const FString& Mark : Walk.Marks)
	{
		ArenaRuntimeContent::CreateProjectorMaterial(Mark, TEXT("M_ArenaMarkModulate"), GetTransientPackage());
	}
	for (const FString& Picture : Walk.Pictures)
	{
		ArenaRuntimeContent::LoadMaterialByObjectPath(Picture);
	}
	const double Painted = FPlatformTime::Seconds();
	for (const FString& Mesh : Walk.Meshes)
	{
		ArenaRuntimeContent::LoadStaticMeshByObjectPath(Mesh);
	}
	for (const FString& Body : Walk.Bodies)
	{
		ArenaArt::Load<USkeletalMesh>(UE2NetModWeapons::ArtPathOf(TEXT("SkeletalMeshes"), Body));
	}
	// the weapons in the player's hands
	Weapons.Append(ArenaWeaponList::ExtraWeapons());
	for (const TSubclassOf<AArenaWeapon>& Weapon : Weapons)
	{
		const FString Class = ArenaWeaponHand::UE2WeaponClass(Weapon);
		const ArenaArt::FWeaponArt* Art = ArenaArt::FindWeaponArt(Weapon);
		const ArenaWeaponHand::FClassic* Classic = Art && Walk.Has(Class) ? ArenaWeaponHand::FindClassic(Class, *Art, ArenaWeaponHand::GetViewParams(Weapon)) : nullptr;
		Art = Classic ? &Classic->Art : Art;
		if (Art && Art->FirstPersonMesh && Walk.Has(Class) && ArenaArt::Load<USkeletalMesh>(Art->FirstPersonMesh) && Art->AnimPrefix)
		{
			ArenaArt::Load<UAnimSequence>(FString(Art->AnimPrefix) + TEXT("Idle")); // (that loads all of them)
		}
	}
	const double Built = FPlatformTime::Seconds();
	for (const FString& Sound : Walk.Sounds)
	{
		ArenaRuntimeContent::LoadSoundByObjectPath(Sound);
	}
	const double Heard = FPlatformTime::Seconds();
	UE_LOG(LogOpenUT2k4, Log, TEXT("EffectPreload: %d classes read in %.2f s, their mods' content converted in %.2f s, %d effects in %.2f s, %d marks and %d pictures in %.2f s, %d meshes and %d bodies in %.2f s, %d sounds in %.2f s"), Walk.Classes.Num(), Found - Start, Converted - Found,
		NumEffects, Shown - Converted, Walk.Marks.Num(), Walk.Pictures.Num(), Painted - Shown, Walk.Meshes.Num(), Walk.Bodies.Num(), Built - Painted, Walk.Sounds.Num(), Heard - Built);
	if (UE_LOG_ACTIVE(LogOpenUT2k4, Verbose))
	{
		for (const FUSClass* Class : Walk.Classes) { UE_LOG(LogOpenUT2k4, Verbose, TEXT("EffectPreload: class %s"), *Class->GetPathName()); }
		for (const FString& Path : Walk.Meshes) { UE_LOG(LogOpenUT2k4, Verbose, TEXT("EffectPreload: mesh %s"), *Path); }
		for (const FString& Path : Walk.Bodies) { UE_LOG(LogOpenUT2k4, Verbose, TEXT("EffectPreload: body %s"), *Path); }
		for (const FString& Path : Walk.Sounds) { UE_LOG(LogOpenUT2k4, Verbose, TEXT("EffectPreload: sound %s"), *Path); }
		for (const FString& Path : Walk.Pictures) { UE_LOG(LogOpenUT2k4, Verbose, TEXT("EffectPreload: picture %s"), *Path); }
	}
}
