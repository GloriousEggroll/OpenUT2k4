// UScript bridge: the script world of a game world (LevelInfo, shadow GameInfo, mutators, proxies of our actors)
// and the game hooks (ArenaUScriptHooks) that run UT2004 mutator / game rules script at the UT2004 call points.

#include "UScriptBridge.h"
#if OPENUT2K4_USCRIPT_ENABLED
#include "UScriptRuntime.h"
#include "UScriptPresentation.h"
#include "ArenaUScript.h"
#include "../ArenaGameMode.h"
#include "../ArenaCharacter.h"
#include "../ArenaPlayerState.h"
#include "../ArenaPickup.h"
#include "../ArenaPlaceView.h"
#include "../ArenaWeapons.h"
#include "../ArenaWeaponsExtra.h"
#include "../ArenaTranslocator.h"
#include "../ArenaTypes.h"
#include "../ArenaUE2World.h"
#include "../ArenaWorldZones.h"
#include "../ArenaZoneFog.h"
#include "../ArenaMessages.h"
#include "../ArenaPlayerController.h"
#include "ArenaScriptActor.h"
#include "../ArenaRuntimeContent.h"
#include "../ArenaRuntimeSkeletal.h"
#include "../ArenaMapPart.h"
#include "../Net/UE2NetScriptVisuals.h"
#include "Components/SkeletalMeshComponent.h"
#include "../ArenaSounds.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "PhysicsEngine/PhysicsSettings.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
	TMap<TWeakObjectPtr<UWorld>, TUniquePtr<FUSGameWorld>>& Worlds()
	{
		static TMap<TWeakObjectPtr<UWorld>, TUniquePtr<FUSGameWorld>> Map;
		return Map;
	}

	bool GCleanupRegistered = false;

	template <typename T> T* PropPtr(const FUSPropRef& R, FUSObject* O) { return R.Ptr<T>(O); }

	/** Our weapon <-> UT2004 weapon class names. */
	struct FWeaponMap { const TCHAR* UE2; TSubclassOf<AArenaWeapon> (*Ours)(); };
	const FWeaponMap* WeaponTable(int32& OutNum)
	{
		static const FWeaponMap Table[] = {
			{ TEXT("ShieldGun"), [] { return TSubclassOf<AArenaWeapon>(AWeap_Gauntlet::StaticClass()); } },
			{ TEXT("AssaultRifle"), [] { return TSubclassOf<AArenaWeapon>(AWeap_Carbine::StaticClass()); } },
			{ TEXT("BioRifle"), [] { return TSubclassOf<AArenaWeapon>(AWeap_GooLauncher::StaticClass()); } },
			{ TEXT("ShockRifle"), [] { return TSubclassOf<AArenaWeapon>(AWeap_PulseRifle::StaticClass()); } },
			{ TEXT("LinkGun"), [] { return TSubclassOf<AArenaWeapon>(AWeap_ArcLinker::StaticClass()); } },
			{ TEXT("Minigun"), [] { return TSubclassOf<AArenaWeapon>(AWeap_RotaryGun::StaticClass()); } },
			{ TEXT("FlakCannon"), [] { return TSubclassOf<AArenaWeapon>(AWeap_ShardCannon::StaticClass()); } },
			{ TEXT("RocketLauncher"), [] { return TSubclassOf<AArenaWeapon>(AWeap_RocketLauncher::StaticClass()); } },
			{ TEXT("SniperRifle"), [] { return TSubclassOf<AArenaWeapon>(AWeap_RailRifle::StaticClass()); } },
			{ TEXT("SuperShockRifle"), [] { return TSubclassOf<AArenaWeapon>(AWeap_InstaRifle::StaticClass()); } },
			{ TEXT("ZoomSuperShockRifle"), [] { return TSubclassOf<AArenaWeapon>(AWeap_ZoomInstaRifle::StaticClass()); } },
			{ TEXT("Redeemer"), [] { return TSubclassOf<AArenaWeapon>(AWeap_WarheadLauncher::StaticClass()); } },
			{ TEXT("Painter"), [] { return TSubclassOf<AArenaWeapon>(AWeap_OrbitalDesignator::StaticClass()); } },
			{ TEXT("ClassicSniperRifle"), [] { return TSubclassOf<AArenaWeapon>(AWeap_MarksmanRifle::StaticClass()); } },
			{ TEXT("ONSAVRiL"), [] { return TSubclassOf<AArenaWeapon>(AWeap_SeekerLauncher::StaticClass()); } },
			{ TEXT("ONSGrenadeLauncher"), [] { return TSubclassOf<AArenaWeapon>(AWeap_StickyLauncher::StaticClass()); } },
			{ TEXT("ONSMineLayer"), [] { return TSubclassOf<AArenaWeapon>(AWeap_CrawlerLayer::StaticClass()); } },
			{ TEXT("TransLauncher"), [] { return TSubclassOf<AArenaWeapon>(AWeap_Translocator::StaticClass()); } },
		};
		OutNum = UE_ARRAY_COUNT(Table);
		return Table;
	}

	const TCHAR* UE2WeaponName(TSubclassOf<AArenaWeapon> W)
	{
		int32 N;
		const FWeaponMap* T = WeaponTable(N);
		for (int32 i = 0; i < N; ++i)
		{
			if (T[i].Ours() == W)
			{
				return T[i].UE2;
			}
		}
		return nullptr;
	}

	TSubclassOf<AArenaWeapon> OurWeapon(const FString& UE2Name)
	{
		int32 N;
		const FWeaponMap* T = WeaponTable(N);
		for (int32 i = 0; i < N; ++i)
		{
			if (UE2Name.Equals(T[i].UE2, ESearchCase::IgnoreCase))
			{
				return T[i].Ours();
			}
		}
		if (UE2Name.Equals(TEXT("ONSPainter"), ESearchCase::IgnoreCase))
		{
			return AWeap_OrbitalDesignator::StaticClass();
		}
		if (UE2Name.Equals(TEXT("ONSGrenade"), ESearchCase::IgnoreCase)) // ONSGrenadePickup
		{
			return AWeap_StickyLauncher::StaticClass();
		}
		return nullptr;
	}

	const TCHAR* AmmoName(const TCHAR* Weapon)
	{
		static const TMap<FString, FString> M = {
			{ TEXT("AssaultRifle"), TEXT("AssaultAmmoPickup") }, { TEXT("BioRifle"), TEXT("BioAmmoPickup") },
			{ TEXT("ShockRifle"), TEXT("ShockAmmoPickup") }, { TEXT("LinkGun"), TEXT("LinkAmmoPickup") },
			{ TEXT("Minigun"), TEXT("MinigunAmmoPickup") }, { TEXT("FlakCannon"), TEXT("FlakAmmoPickup") },
			{ TEXT("RocketLauncher"), TEXT("RocketAmmoPickup") }, { TEXT("SniperRifle"), TEXT("SniperAmmoPickup") },
			{ TEXT("ClassicSniperRifle"), TEXT("ClassicSniperAmmoPickup") }, { TEXT("ONSAVRiL"), TEXT("ONSAVRiLAmmoPickup") },
			{ TEXT("ONSGrenadeLauncher"), TEXT("ONSGrenadeAmmoPickup") }, { TEXT("ONSMineLayer"), TEXT("ONSMineAmmoPickup") } };
		const FString* S = M.Find(Weapon);
		return S ? **S : nullptr;
	}

	/** UE2 pickup class path for one of our pickups. */
	FString UE2PickupClass(EArenaPickupType Type, TSubclassOf<AArenaWeapon> Weapon)
	{
		switch (Type)
		{
		case EArenaPickupType::HealthVial: return TEXT("XPickups.MiniHealthPack");
		case EArenaPickupType::HealthPack: return TEXT("XPickups.HealthPack");
		case EArenaPickupType::SuperHealth: return TEXT("XPickups.SuperHealthPack");
		case EArenaPickupType::ShieldSmall: return TEXT("XPickups.ShieldPack");
		case EArenaPickupType::ShieldLarge: return TEXT("XPickups.SuperShieldPack");
		case EArenaPickupType::DoubleDamage: return TEXT("XPickups.UDamagePack");
		case EArenaPickupType::Adrenaline: return TEXT("XPickups.AdrenalinePickup");
		case EArenaPickupType::Weapon:
			if (const TCHAR* W = UE2WeaponName(Weapon))
			{
				const FString Name(W);
				if (Name == TEXT("ONSGrenadeLauncher"))
				{
					return TEXT("Onslaught.ONSGrenadePickup");
				}
				const TCHAR* Pkg = Name.StartsWith(TEXT("ONS")) ? TEXT("Onslaught") : (Name == TEXT("ClassicSniperRifle") ? TEXT("UTClassic") : TEXT("XWeapons"));
				return FString::Printf(TEXT("%s.%sPickup"), Pkg, W);
			}
			return FString();
		case EArenaPickupType::Ammo:
			if (const TCHAR* W = UE2WeaponName(Weapon))
			{
				if (const TCHAR* A = AmmoName(W))
				{
					const FString Name(W);
					const TCHAR* Pkg = Name.StartsWith(TEXT("ONS")) ? TEXT("Onslaught") : (Name == TEXT("ClassicSniperRifle") ? TEXT("UTClassic") : TEXT("XWeapons"));
					return FString::Printf(TEXT("%s.%s"), Pkg, A);
				}
			}
			return FString();
		default:
			return FString();
		}
	}

	/** Our pickup for a UE2 pickup class (walks the class chain). */
	bool OurPickup(FUSClass* C, EArenaPickupType& OutType, TSubclassOf<AArenaWeapon>& OutWeapon)
	{
		for (int32 Guard = 0; C && Guard < 32; C = C->GetSuperClass(), ++Guard)
		{
			const FString N = C->GetName();
			struct FItem { const TCHAR* Name; EArenaPickupType Type; };
			static const FItem Items[] = {
				{ TEXT("MiniHealthPack"), EArenaPickupType::HealthVial }, { TEXT("SuperHealthPack"), EArenaPickupType::SuperHealth },
				{ TEXT("HealthPack"), EArenaPickupType::HealthPack }, { TEXT("SuperShieldPack"), EArenaPickupType::ShieldLarge },
				{ TEXT("ShieldPack"), EArenaPickupType::ShieldSmall }, { TEXT("UDamagePack"), EArenaPickupType::DoubleDamage },
				{ TEXT("AdrenalinePickup"), EArenaPickupType::Adrenaline } };
			for (const FItem& I : Items)
			{
				if (N.Equals(I.Name, ESearchCase::IgnoreCase))
				{
					OutType = I.Type;
					OutWeapon = nullptr;
					return true;
				}
			}
			if (N.EndsWith(TEXT("AmmoPickup")))
			{
				int32 Num;
				const FWeaponMap* T = WeaponTable(Num);
				for (int32 i = 0; i < Num; ++i)
				{
					const TCHAR* A = AmmoName(T[i].UE2);
					if (A && N.Equals(A, ESearchCase::IgnoreCase))
					{
						OutType = EArenaPickupType::Ammo;
						OutWeapon = T[i].Ours();
						return true;
					}
				}
			}
			if (N.EndsWith(TEXT("Pickup")))
			{
				if (TSubclassOf<AArenaWeapon> W = OurWeapon(N.LeftChop(6)))
				{
					OutType = EArenaPickupType::Weapon;
					OutWeapon = W;
					return true;
				}
			}
		}
		return false;
	}

	FUSObject* CallObjectFunction(FUSObject* Obj, const TCHAR* Name, TFunctionRef<void(FUSParms&)> Fill, TFunctionRef<void(FUSParms&)> Read)
	{
		FUSFunction* F = Obj ? USVM::FindFunction(Obj, Name) : nullptr;
		if (!F)
		{
			return nullptr;
		}
		FUSParms P(F);
		Fill(P);
		P.Call(Obj);
		Read(P);
		return Obj;
	}
}

// =============================================================================================
// Units
// =============================================================================================

FUSVector USUnits::ToUE2(const FVector& V) { return FUSVector(V * (1.0 / ArenaUE2World::Scale)); }
FVector USUnits::FromUE2(const FUSVector& V)
{
	const FVector Place = V.ToFVector() * ArenaUE2World::Scale;
	return Place.ContainsNaN() ? FVector::ZeroVector : Place; // (a script may have divided by zero)
}
FUSRotator USUnits::ToUE2(const FRotator& R)
{
	auto C = [](double Deg) { return int32(FMath::RoundToInt(Deg * 65536.0 / 360.0)) & 0xFFFF; };
	return FUSRotator(C(R.Pitch), C(R.Yaw), C(R.Roll));
}
FRotator USUnits::FromUE2(const FUSRotator& R)
{
	return FRotator(R.Pitch * (360.0 / 65536.0), R.Yaw * (360.0 / 65536.0), R.Roll * (360.0 / 65536.0));
}

// =============================================================================================
// Actors
// =============================================================================================

bool USActors::CallEvent(FUSObject* Obj, const TCHAR* Name)
{
	FUSFunction* F = Obj ? USVM::FindFunction(Obj, FName(Name)) : nullptr;
	if (!F || F->Parms.Num() > 0)
	{
		return false;
	}
	FUSParms Parms(F);
	Parms.Call(Obj);
	return true;
}

bool USActors::CallBound(FUSObject* Obj, const TCHAR* Delegate, TFunctionRef<void(FUSParms&)> Fill)
{
	// (UE2 names a delegate's variable __OnClick__Delegate)
	const FUSProperty* P = Obj && Obj->Data ? Obj->FindProperty(FName(*FString::Printf(TEXT("__%s__Delegate"), Delegate))) : nullptr;
	const FUSDelegate Bound = P && P->Type == EUSType::Delegate ? *reinterpret_cast<const FUSDelegate*>(Obj->Data + P->Offset) : FUSDelegate();
	FUSFunction* F = Bound.Object && Bound.Object->Data && !Bound.Object->IsPendingKill() && !Bound.FunctionName.IsNone() ? USVM::FindFunction(Bound.Object, Bound.FunctionName) : nullptr;
	if (!F)
	{
		return false;
	}
	FUSParms Parms(F);
	Fill(Parms);
	Parms.Call(Bound.Object);
	return true;
}

void USActors::BeginPlay(FUSObject* Actor)
{
	static const TCHAR* const Events[] = { TEXT("PreBeginPlay"), TEXT("BeginPlay"), TEXT("PostBeginPlay"), TEXT("SetInitialState"), TEXT("PostNetBeginPlay") };
	for (const TCHAR* Event : Events)
	{
		if (Actor->IsPendingKill())
		{
			break;
		}
		CallEvent(Actor, Event);
	}
}

bool USActors::TickTimer(FUSObject* Actor, float DeltaSeconds)
{
	const FUSEngineProps& P = USProps();
	float* Rate = P.TimerRate.Ptr<float>(Actor);
	float* Counter = P.TimerCounter.Ptr<float>(Actor);
	if (!Rate || !Counter || *Rate <= 0.f)
	{
		return false;
	}
	*Counter += DeltaSeconds;
	if (*Counter < *Rate)
	{
		return false;
	}
	*Counter -= *Rate * FMath::Max(1, int32(*Counter / *Rate)); // (once a frame, however often it would have gone off)
	if (!P.bTimerLoop.Get<uint32>(Actor))
	{
		*Rate = 0.f;
	}
	CallEvent(Actor, TEXT("Timer"));
	return true;
}

bool USActors::Tick(FUSObject* Actor, float DeltaSeconds)
{
	if (const FUSEngineProps& P = USProps(); P.OverlayMaterial.Get<FUSObject*>(Actor))
	{
		// what glows on it (SetOverlayMaterial) does so for that long
		const float Left = P.OverlayTimer.Get<float>(Actor) - DeltaSeconds;
		P.OverlayTimer.Set<float>(Actor, FMath::Max(Left, 0.f));
		if (Left <= 0.f)
		{
			P.OverlayMaterial.Set<FUSObject*>(Actor, nullptr);
		}
	}
	if (FUSFunction* F = Actor->Class->bHasTick ? USVM::FindFunction(Actor, TEXT("Tick")) : nullptr)
	{
		FUSParms Parms(F);
		Parms.Float(DeltaSeconds);
		Parms.Call(Actor);
	}
	USVM::ProcessState(Actor, DeltaSeconds);
	return !Actor->IsPendingKill() && TickTimer(Actor, DeltaSeconds);
}

bool USActors::Age(FUSObject* Actor, float DeltaSeconds)
{
	float* const Life = USProps().LifeSpan.Ptr<float>(Actor);
	if (!Life || *Life <= 0.f)
	{
		return true; // (0: for ever)
	}
	*Life -= DeltaSeconds;
	if (*Life > 0.f || !Actor->World)
	{
		return true;
	}
	Actor->World->DestroyActor(Actor);
	return !Actor->IsPendingKill();
}

bool USActors::FRound::Run(const TArray<FUSObject*>& Of, TFunctionRef<void(FUSObject*)> Do)
{
	int32 First = Of.Num();
	while (First > 0 && !Had.Contains(Of[First - 1]))
	{
		--First; // (who is new stands at the end)
	}
	constexpr int32 MaxRuns = 50; // (one that makes its like in its first Tick would go on for ever)
	if (First == Of.Num() || ++NumRuns > MaxRuns)
	{
		return false;
	}
	const int32 Begin = Had.Num();
	Had.Append(Of.GetData() + First, Of.Num() - First); // (the list itself changes meanwhile)
	for (int32 i = Begin; i < Had.Num(); ++i)
	{
		if (!Had[i]->IsPendingKill())
		{
			Do(Had[i]);
		}
	}
	return true;
}

void USActors::AnimEnd(FUSObject* Actor, int32 Channel)
{
	// (measured: who leads a pawn is told instead of it, if there is anything about that in its class or in the state it is in, and it doesn't
	// ignore it. Controller.bControlAnimations has no say in that)
	FUSObject* const Controller = USValues::Read<FUSObject*>(Actor, TEXT("Controller"));
	const FUSFunction* const Its = Controller && !Controller->IsPendingKill() ? USVM::FindFunction(Controller, TEXT("AnimEnd")) : nullptr;
	FUSObject* const Told = Its && (Its->FunctionFlags & USFlags::FUNC_Defined) != 0 && USVM::IsProbing(Controller, Its->Name) ? Controller : Actor;
	if (FUSFunction* F = USVM::FindFunction(Told, TEXT("AnimEnd")))
	{
		FUSParms Parms(F);
		Parms.Int(Channel);
		Parms.Call(Told);
	}
}

void USActors::AnimEvent(FUSObject* Actor, const FArenaAnimNotify& Event)
{
	const FArenaUE2Props& Its = Event.Props;
	FUSWorld* World = Actor->World;
	if (!World || Actor->IsPendingKill())
	{
		return;
	}
	const FUSEngineProps& P = USProps();
	if (Event.Class == TEXT("AnimNotify_Effect"))
	{
		// an effect on a bone, which it goes along with or not
		FUSClass* Class = FUSRuntime::Get().FindClass(*Its.Str(TEXT("EffectClass")));
		const FName Bone = Its.Name(TEXT("Bone"));
		const FVector Offset = Its.Vec(TEXT("OffsetLocation"));
		const FRotator Turn = Its.Rot(TEXT("OffsetRotation"));
		FTransform Place;
		if (!World->GetPresentationBone(Actor, Bone, Place))
		{
			Place = FTransform(USUnits::FromUE2(P.Rotation.Get<FUSRotator>(Actor)), USUnits::FromUE2(P.Location.Get<FUSVector>(Actor)));
		}
		Place = FTransform(Turn, Offset * ArenaUE2World::Scale) * Place;
		const FUSVector Location = USUnits::ToUE2(Place.GetLocation());
		const FUSRotator Rotation = USUnits::ToUE2(Place.Rotator());
		FUSObject* Effect = Class ? World->SpawnActor(Class, Actor, Its.Name(TEXT("Tag")), &Location, &Rotation, Actor) : nullptr;
		if (!Effect)
		{
			return;
		}
		const FVector Scale = Its.Has(TEXT("DrawScale3D")) ? Its.Vec(TEXT("DrawScale3D")) : FVector::OneVector;
		P.DrawScale.Set<float>(Effect, float(Its.Num(TEXT("DrawScale"), 1.0)));
		USValues::Put(Effect, TEXT("DrawScale3D"), FUSVector(Scale));
		FUSFunction* Attach = Its.Bool(TEXT("Attach")) && !Bone.IsNone() ? USVM::FindFunction(Actor, TEXT("AttachToBone")) : nullptr;
		if (Attach)
		{
			FUSParms(Attach).Object(Effect).Name(Bone).Call(Actor);
			USValues::Put(Effect, TEXT("RelativeLocation"), FUSVector(Offset));
			USValues::Put(Effect, TEXT("RelativeRotation"), USUnits::ToUE2(Turn));
		}
	}
	else if (Event.Class == TEXT("AnimNotify_DestroyEffect"))
	{
		const FName Tag = Its.Name(TEXT("DestroyTag"));
		const bool bParticlesGoOn = Its.Bool(TEXT("bExpireParticles"), true);
		TArray<FUSObject*> Gone;
		for (FUSObject* O : World->GetObjects())
		{
			if ((O->Flags & USF_Actor) && !O->IsPendingKill() && P.Tag.Get<FName>(O) == Tag && (P.Owner.Get<FUSObject*>(O) == Actor || P.Base.Get<FUSObject*>(O) == Actor))
			{
				Gone.Add(O);
			}
		}
		for (FUSObject* O : Gone)
		{
			if (bParticlesGoOn && O->IsA(FName(TEXT("Emitter"))))
			{
				World->KillEmitter(O);
			}
			else
			{
				World->DestroyActor(O);
			}
		}
	}
	else if (Event.Class == TEXT("AnimNotify_Sound"))
	{
		FVector At = USUnits::FromUE2(P.Location.Get<FUSVector>(Actor));
		World->GetPresentationLocation(Actor, At);
		ArenaSounds::PlayOfAnimation(World->GetPresentationWorld(), ArenaRuntimeContent::LoadSoundByObjectPath(Its.Str(TEXT("Sound"))), At,
			float(Its.Num(TEXT("Volume"), 1.0)), float(Its.Num(TEXT("Radius"))), World->HearsUpClose(*Actor));
	}
	else if (Event.Class == TEXT("AnimNotify_Trigger"))
	{
		if (FUSFunction* F = USVM::FindFunction(Actor, TEXT("TriggerEvent")))
		{
			FUSParms(F).Name(Its.Name(TEXT("EventName"))).Object(Actor).Object(Actor->IsA(FName(TEXT("Pawn"))) ? Actor : nullptr).Call(Actor);
		}
	}
	else if (Event.Class == TEXT("AnimNotify_Script"))
	{
		CallEvent(Actor, *Its.Name(TEXT("NotifyName")).ToString());
	}
}

namespace
{
	/** An actor's array of objects, null if it has none of that name. */
	const FUSScriptArray* GetObjects(const FUSObject* Actor, FName ArrayName, int32& OutStride)
	{
		const FUSProperty* P = Actor && Actor->Data ? Actor->FindProperty(ArrayName) : nullptr;
		if (!P || P->Type != EUSType::Array || !P->Inner || P->Inner->Type != EUSType::Object)
		{
			return nullptr;
		}
		OutStride = P->Inner->ElementSize;
		return reinterpret_cast<const FUSScriptArray*>(Actor->Data + P->Offset);
	}

	/** A class's inline object with the values its package saved, read once. */
	FUSObject* ReadSaved(FUSObject* Shell)
	{
		static TMap<const FUSObject*, FUSObject*> Read;
		if (!Shell || !Shell->Class || Shell->Data)
		{
			return Shell && Shell->Class ? Shell : nullptr;
		}
		if (FUSObject* const* Known = Read.Find(Shell))
		{
			return *Known;
		}
		FUSObject* Saved = FUSWorld::Transient().ConstructObject(Shell->Class, nullptr, NAME_None);
		FString Package, Path;
		Shell->GetPathName().Split(TEXT("."), &Package, &Path);
		const FUSRuntime& RT = FUSRuntime::Get();
		FUSLinker* const* Linker = RT.Linkers.Find(FName(*Package.ToLower()));
		Linker = Linker ? Linker : RT.Linkers.Find(FName(*Package));
		const int32 Export = Saved && Linker && *Linker ? (*Linker)->FindExport(Path, Shell->Class->GetName()) : INDEX_NONE;
		if (Export != INDEX_NONE)
		{
			(*Linker)->LoadInstanceProperties(Export, Saved);
		}
		return Read.Add(Shell, Saved);
	}
}

void USActors::InstanceSubobjects(FUSObject* Actor)
{
	for (const FUSProperty* const P : Actor && Actor->Class ? Actor->Class->AllProps : TArray<FUSProperty*>())
	{
		if (P->PropertyFlags & USFlags::CPF_ExportObject)
		{
			InstanceSubobjects(Actor, P->Name, Actor->Outer);
		}
	}
}

void USActors::InstanceSubobjects(FUSObject* Actor, FName Name, FUSObject* Outer)
{
	const FUSProperty* P = Actor && Actor->Data && Actor->World ? Actor->FindProperty(Name) : nullptr;
	int32 Stride = 0, Num = 1;
	uint8* First = P && P->Type == EUSType::Object ? Actor->Data + P->Offset : nullptr;
	if (const FUSScriptArray* Items = P ? GetObjects(Actor, Name, Stride) : nullptr)
	{
		First = Items->Data;
		Num = Items->Num;
	}
	for (int32 i = 0; First && i < Num; ++i)
	{
		FUSObject*& Item = *reinterpret_cast<FUSObject**>(First + i * Stride);
		const FUSObject* Saved = Item && Item->World != Actor->World ? ReadSaved(Item) : nullptr;
		FUSObject* Copy = Saved ? Actor->World->ConstructObject(Saved->Class, Outer ? Outer : Actor, NAME_None) : nullptr;
		if (!Copy)
		{
			continue;
		}
		for (const FUSProperty* Value : Saved->Class->AllProps)
		{
			Value->CopyComplete(Copy->Data + Value->Offset, Saved->Data + Value->Offset);
		}
		Copy->InitIdentityFields(); // (its own name and Outer again)
		Item = Copy;
	}
}

uint64 USActors::GetVoice(const FUSObject& Actor)
{
	// (another one may come to lie where it was: the name tells them apart)
	return ArenaSounds::ScriptActor | (uint64(UPTRINT(&Actor)) * 0x9E3779B97F4A7C15ull ^ GetTypeHash(Actor.Name));
}

FUSObject* USActors::GetSavedSubobject(const FUSObject* Actor, FName ArrayName, int32 Index)
{
	int32 Stride = 0;
	const FUSScriptArray* Items = Actor && Actor->Class ? GetObjects(Actor->Class->GetDefaultObject(), ArrayName, Stride) : nullptr;
	return Items && Items->Data && Index >= 0 && Index < Items->Num ? ReadSaved(*reinterpret_cast<FUSObject* const*>(Items->Data + Index * Stride)) : nullptr;
}

// =============================================================================================
// Properties
// =============================================================================================

void USValues::PutText(FUSObject* O, FName Name, const FString& Text)
{
	FString Key = Name.ToString(), Index;
	Key.Split(TEXT("["), &Key, &Index);
	const FUSProperty* P = O && O->Data ? O->FindProperty(FName(*Key)) : nullptr;
	const int32 i = FCString::Atoi(*Index);
	const TCHAR* In = *Text;
	if (P && P->Type != EUSType::Array && i >= 0 && i < P->ArrayDim)
	{
		P->ImportText(In, O->Data + P->Offset + i * P->ElementSize);
	}
}

FString USValues::ReadText(const FUSObject* O, const TCHAR* Name)
{
	const FUSProperty* const P = O && O->Data ? O->FindProperty(FName(Name)) : nullptr;
	return P && P->Type == EUSType::Str ? *reinterpret_cast<const FString*>(O->Data + P->Offset) : FString();
}

TArray<FUSObject*> USValues::ReadObjects(const FUSObject* O, FName Name)
{
	int32 Stride = 0;
	const FUSScriptArray* Items = GetObjects(O, Name, Stride);
	TArray<FUSObject*> Out;
	for (int32 i = 0; Items && Items->Data && i < Items->Num; ++i)
	{
		Out.Add(*reinterpret_cast<FUSObject* const*>(Items->Data + i * Stride));
	}
	return Out;
}

void USValues::PutObjects(FUSObject* O, FName Name, TConstArrayView<FUSObject*> Objects)
{
	int32 Stride = 0;
	FUSScriptArray* Items = const_cast<FUSScriptArray*>(GetObjects(O, Name, Stride));
	if (!Items || Stride != int32(sizeof(FUSObject*)))
	{
		return;
	}
	if (Objects.Num() > Items->Max)
	{
		Items->Data = static_cast<uint8*>(FMemory::Realloc(Items->Data, int64(Objects.Num()) * Stride, 16)); // (as the VM does: execLet)
		Items->Max = Objects.Num();
	}
	Items->Num = Objects.Num();
	FMemory::Memcpy(Items->Data, Objects.GetData(), int64(Objects.Num()) * Stride);
}

void USValues::PutLine(FUSObject* O, FName Name, const FString& Line)
{
	const FUSProperty* P = O && O->Data ? O->FindProperty(Name) : nullptr;
	if (!P || P->Type != EUSType::Array || !P->Inner || P->Inner->Type != EUSType::Str || P->Inner->ElementSize != int32(sizeof(FString)))
	{
		return;
	}
	FUSScriptArray* const Items = reinterpret_cast<FUSScriptArray*>(O->Data + P->Offset);
	if (Items->Num < 1)
	{
		if (Items->Max < 1)
		{
			Items->Data = static_cast<uint8*>(FMemory::Realloc(Items->Data, sizeof(FString), 16));
			Items->Max = 1;
		}
		new (Items->Data) FString();
		Items->Num = 1;
	}
	*reinterpret_cast<FString*>(Items->Data) = Line;
}

FUSEngineProps& USProps()
{
	static FUSEngineProps P;
	return P;
}

FString USGameClassOf(const FString& ModeId)
{
	static const TMap<FString, FString> Classes = {
		{ TEXT("DM"), TEXT("XGame.xDeathMatch") }, { TEXT("TDM"), TEXT("XGame.xTeamGame") }, { TEXT("CTF"), TEXT("XGame.xCTFGame") },
		{ TEXT("BR"), TEXT("XGame.xBombingRun") }, { TEXT("DOM"), TEXT("XGame.xDoubleDom") }, { TEXT("LMS"), TEXT("BonusPack.xLastManStandingGame") },
		{ TEXT("MUT"), TEXT("BonusPack.xMutantGame") }, { TEXT("INV"), TEXT("SkaarjPack.Invasion") }, { TEXT("AS"), TEXT("UT2k4Assault.ASGameInfo") },
		{ TEXT("ONS"), TEXT("Onslaught.ONSOnslaughtGame") } };
	const FString* const Class = Classes.Find(ModeId.ToUpper());
	return Class ? *Class : FString(TEXT("XGame.xDeathMatch"));
}

void FUSEngineProps::LinkController(FUSObject* LevelInfo, FUSObject* C, bool bAdd) const
{
	FUSObject** const Head = LevelInfo && C ? ControllerList.Ptr<FUSObject*>(LevelInfo) : nullptr;
	if (!Head)
	{
		return;
	}
	// unlink first (also used by add to avoid duplicates)
	FUSObject** Link = Head;
	for (int32 Guard = 0; *Link && Guard < 1024; ++Guard)
	{
		if (*Link == C)
		{
			*Link = NextController.Get<FUSObject*>(C);
			break;
		}
		Link = NextController.Ptr<FUSObject*>(*Link);
		if (!Link)
		{
			break;
		}
	}
	if (bAdd)
	{
		NextController.Set<FUSObject*>(C, *Head);
		*Head = C;
	}
}

void FUSEngineProps::NotifyOwner(FUSObject* Child, FName EventName) const
{
	FUSObject* Target = Owner.Get<FUSObject*>(Child);
	FUSFunction* F = Target && !Target->IsPendingKill() ? USVM::FindFunction(Target, EventName) : nullptr;
	if (F && F->Parms.Num() == 1 && F->Parms[0] && F->Parms[0]->Type == EUSType::Object)
	{
		FUSParms Params(F);
		Params.Object(Child).Call(Target);
	}
}

void FUSEngineProps::SetActorOwner(FUSObject* Actor, FUSObject* NewOwner) const
{
	// AActor::SetOwner sends both events even if the same owner was supplied.
	NotifyOwner(Actor, TEXT("LostChild"));
	if (!Actor || Actor->IsPendingKill()) return;
	Owner.Set<FUSObject*>(Actor, NewOwner);
	NotifyOwner(Actor, TEXT("GainedChild"));
}

void FUSEngineProps::UpdateNetOwner(FUSObject* Actor) const
{
	if (!Actor || !(Actor->Flags & USF_Actor)) return;
	bNetOwner.Set<uint32>(Actor, 0u);
	FUSObject* Top = Actor;
	// Bound the walk in case a mod creates a cycle in the owner chain.
	for (int32 Depth = 0; Depth < 1024; ++Depth)
	{
		if (!(Top->Flags & USF_Actor) || Top->IsPendingKill()) return;
		if (FUSObject* Next = Owner.Get<FUSObject*>(Top))
		{
			Top = Next;
			continue;
		}
		if (!Top->IsA(TEXT("PlayerController"))) return;
		FUSPropRef Player;
		if (!Player.Resolve(Top->Class, TEXT("Player")) || Player.Prop->Type != EUSType::Object) return;
		FUSObject* Local = Player.Get<FUSObject*>(Top);
		if (Local && Local->IsA(TEXT("Viewport"))) bNetOwner.Set<uint32>(Actor, 1u);
		return;
	}
}

void FUSEngineProps::SetInitialVolume(FUSObject* Actor, FUSObject* Volume) const
{
	PhysicsVolume.Set<FUSObject*>(Actor, Volume);
	if (Actor && Actor->IsA(TEXT("Pawn"))) HeadVolume.Set<FUSObject*>(Actor, Volume);
	const FUSProperty* Region = Actor ? Actor->FindProperty(TEXT("Region")) : nullptr;
	const FUSProperty* Zone = Region && Region->Struct ? Region->Struct->FindPropertyByName(TEXT("Zone")) : nullptr;
	if (Zone && Actor->Data) *reinterpret_cast<FUSObject**>(Actor->Data + Region->Offset + Zone->Offset) = Level.Get<FUSObject*>(Actor);
}

void FUSEngineProps::SetFogAt(FUSObject* LevelInfo, const FVector& Eye) const
{
	UWorld* Scene = LevelInfo && LevelInfo->World ? LevelInfo->World->GetPresentationWorld() : nullptr;
	const UArenaWorldZoneSubsystem* Zones = Scene ? Scene->GetSubsystem<UArenaWorldZoneSubsystem>() : nullptr;
	const AArenaZoneInfo* Zone = Zones ? Zones->GetZoneAt(Eye) : nullptr;
	const UArenaZoneFogSubsystem* OfLevel = Scene && !Zone ? Scene->GetSubsystem<UArenaZoneFogSubsystem>() : nullptr; // (zones without a ZoneInfo are the LevelInfo's)
	if (const FUSProperty* Fog = LevelInfo ? LevelInfo->FindProperty(TEXT("bDistanceFog")) : nullptr)
	{
		*reinterpret_cast<uint32*>(LevelInfo->Data + Fog->Offset) = (Zone && Zone->bDistanceFog) || (OfLevel && OfLevel->HasLevelFog()) ? 1u : 0u;
	}
	if (const FUSProperty* End = LevelInfo ? LevelInfo->FindProperty(TEXT("DistanceFogEnd")) : nullptr)
	{
		*reinterpret_cast<float*>(LevelInfo->Data + End->Offset) = Zone ? float(Zone->DistanceFogEnd / ArenaUE2World::Scale) : OfLevel ? OfLevel->GetLevelFogEnd() / float(ArenaUE2World::Scale) : 8000.f;
	}
}

FUSObject* FUSEngineProps::PhysicsVolumeAt(FUSObject* LevelInfo, const FVector& Point) const
{
	UWorld* Scene = LevelInfo && LevelInfo->World ? LevelInfo->World->GetPresentationWorld() : nullptr;
	const UArenaWorldZoneSubsystem* Zones = Scene ? Scene->GetSubsystem<UArenaWorldZoneSubsystem>() : nullptr;
	return PhysicsVolumeOf(LevelInfo, Zones ? Zones->GetPhysicsVolumeAt(Point) : nullptr);
}

FUSObject* FUSEngineProps::PhysicsVolumeOf(FUSObject* LevelInfo, const AArenaPhysicsVolume* Volume) const
{
	// A point outside the map's brushes belongs to this level's default
	// volume. The entry level and the playing level have different defaults.
	FUSWorld* World = LevelInfo ? LevelInfo->World : nullptr;
	FUSObject* Default = PhysicsVolume.Get<FUSObject*>(LevelInfo);
	if (!World || (World->GetClientLevel() && World->GetClientLevel()->Entry == LevelInfo)) return Default;
	if (Volume && !Volume->UE2Name.IsEmpty())
	{
		const FName Name(*Volume->UE2Name, FNAME_Find);
		for (FUSObject* O : World->GetObjects())
		{
			if (O && O->Name == Name && O->Outer == LevelInfo->Outer && !O->IsPendingKill() && O->IsA(TEXT("PhysicsVolume"))) return O;
		}
	}
	return Default;
}

void FUSEngineProps::Resolve()
{
	if (bResolved)
	{
		return;
	}
	FUSRuntime& RT = FUSRuntime::Get();
	FUSClass* Actor = RT.FindClass(TEXT("Engine.Actor"));
	FUSClass* LevelC = RT.FindClass(TEXT("Engine.LevelInfo"));
	FUSClass* GameInfo = RT.FindClass(TEXT("Engine.GameInfo"));
	FUSClass* Mutator = RT.FindClass(TEXT("Engine.Mutator"));
	FUSClass* GameRules = RT.FindClass(TEXT("Engine.GameRules"));
	FUSClass* Pawn = RT.FindClass(TEXT("Engine.Pawn"));
	FUSClass* Vehicle = RT.FindClass(TEXT("Engine.Vehicle"));
	FUSClass* TeamInfo = RT.FindClass(TEXT("Engine.TeamInfo"));
	FUSClass* XPawn = RT.FindClass(TEXT("XGame.xPawn"));
	FUSClass* UPawn = RT.FindClass(TEXT("UnrealGame.UnrealPawn"));
	FUSClass* Controller = RT.FindClass(TEXT("Engine.Controller"));
	FUSClass* PRI = RT.FindClass(TEXT("Engine.PlayerReplicationInfo"));
	FUSClass* PV = RT.FindClass(TEXT("Engine.PhysicsVolume"));
	FUSClass* Pickup = RT.FindClass(TEXT("Engine.Pickup"));
	FUSClass* WeaponPickup = RT.FindClass(TEXT("Engine.WeaponPickup"));
	FUSClass* Weapon = RT.FindClass(TEXT("Engine.Weapon"));

	Location.Resolve(Actor, TEXT("Location")); Rotation.Resolve(Actor, TEXT("Rotation")); Velocity.Resolve(Actor, TEXT("Velocity"));
	Acceleration.Resolve(Actor, TEXT("Acceleration")); Owner.Resolve(Actor, TEXT("Owner")); Tag.Resolve(Actor, TEXT("Tag"));
	Event.Resolve(Actor, TEXT("Event")); this->Level.Resolve(Actor, TEXT("Level")); Instigator.Resolve(Actor, TEXT("Instigator"));
	XLevel.Resolve(Actor, TEXT("XLevel"));
	bNetOwner.Resolve(Actor, TEXT("bNetOwner"));
	bPendingDelete.Resolve(Actor, TEXT("bPendingDelete"));
	Base.Resolve(Actor, TEXT("Base")); Physics.Resolve(Actor, TEXT("Physics")); bDeleteMe.Resolve(Actor, TEXT("bDeleteMe"));
	TimerRate.Resolve(Actor, TEXT("TimerRate")); TimerCounter.Resolve(Actor, TEXT("TimerCounter")); bTimerLoop.Resolve(Actor, TEXT("bTimerLoop"));
	Role.Resolve(Actor, TEXT("Role")); RemoteRole.Resolve(Actor, TEXT("RemoteRole")); CollisionRadius.Resolve(Actor, TEXT("CollisionRadius"));
	CollisionHeight.Resolve(Actor, TEXT("CollisionHeight")); bHidden.Resolve(Actor, TEXT("bHidden")); bStatic.Resolve(Actor, TEXT("bStatic"));
	bNoDelete.Resolve(Actor, TEXT("bNoDelete")); DrawScale.Resolve(Actor, TEXT("DrawScale")); PhysicsVolume.Resolve(Actor, TEXT("PhysicsVolume"));
	OverlayMaterial.Resolve(Actor, TEXT("OverlayMaterial")); OverlayTimer.Resolve(Actor, TEXT("OverlayTimer"));
	LifeSpan.Resolve(Actor, TEXT("LifeSpan")); bGameRelevant.Resolve(Actor, TEXT("bGameRelevant")); bScriptInitialized.Resolve(Actor, TEXT("bScriptInitialized"));

	TimeSeconds.Resolve(LevelC, TEXT("TimeSeconds")); Game.Resolve(LevelC, TEXT("Game")); ControllerList.Resolve(LevelC, TEXT("ControllerList"));
	PawnList.Resolve(LevelC, TEXT("PawnList")); NetMode.Resolve(LevelC, TEXT("NetMode")); TimeDilation.Resolve(LevelC, TEXT("TimeDilation"));
	DefaultGravity.Resolve(LevelC, TEXT("DefaultGravity")); LevelTitle.Resolve(LevelC, TEXT("Title")); GRI.Resolve(LevelC, TEXT("GRI"));
	bBegunPlay.Resolve(LevelC, TEXT("bBegunPlay"));

	BaseMutator.Resolve(GameInfo, TEXT("BaseMutator")); GameRulesModifiers.Resolve(GameInfo, TEXT("GameRulesModifiers"));
	GameReplicationInfo.Resolve(GameInfo, TEXT("GameReplicationInfo")); bTeamGame.Resolve(GameInfo, TEXT("bTeamGame"));
	GoalScore.Resolve(GameInfo, TEXT("GoalScore")); TimeLimit.Resolve(GameInfo, TEXT("TimeLimit")); MaxLives.Resolve(GameInfo, TEXT("MaxLives"));
	MutatorClass.Resolve(GameInfo, TEXT("MutatorClass")); bWeaponStay.Resolve(GameInfo, TEXT("bWeaponStay"));
	GameDifficulty.Resolve(GameInfo, TEXT("GameDifficulty")); bGameEnded.Resolve(GameInfo, TEXT("bGameEnded"));
	GameSpeed.Resolve(GameInfo, TEXT("GameSpeed"));

	NextMutator.Resolve(Mutator, TEXT("NextMutator")); MutatorFriendlyName.Resolve(Mutator, TEXT("FriendlyName"));
	NextGameRules.Resolve(GameRules, TEXT("NextGameRules"));

	Health.Resolve(Pawn, TEXT("Health")); HealthMax.Resolve(Pawn, TEXT("HealthMax")); SuperHealthMax.Resolve(Pawn, TEXT("SuperHealthMax"));
	PawnController.Resolve(Pawn, TEXT("Controller")); PawnPRI.Resolve(Pawn, TEXT("PlayerReplicationInfo")); NextPawn.Resolve(Pawn, TEXT("NextPawn"));
	JumpZ.Resolve(Pawn, TEXT("JumpZ")); GroundSpeed.Resolve(Pawn, TEXT("GroundSpeed")); AirSpeed.Resolve(Pawn, TEXT("AirSpeed"));
	WaterSpeed.Resolve(Pawn, TEXT("WaterSpeed")); AirControl.Resolve(Pawn, TEXT("AirControl")); MaxFallSpeed.Resolve(Pawn, TEXT("MaxFallSpeed"));
	DamageScaling.Resolve(Pawn, TEXT("DamageScaling"));
	HeadVolume.Resolve(Pawn, TEXT("HeadVolume"));
	if (XPawn)
	{
		MaxMultiJump.Resolve(XPawn, TEXT("MaxMultiJump")); MultiJumpBoost.Resolve(XPawn, TEXT("MultiJumpBoost"));
		MultiJumpRemaining.Resolve(XPawn, TEXT("MultiJumpRemaining"));
	}
	if (UPawn)
	{
		RequiredEquipment.Resolve(UPawn, TEXT("RequiredEquipment"));
		bCanDoubleJump.Resolve(UPawn, TEXT("bCanDoubleJump"));
	}
	HeadScale.Resolve(Pawn, TEXT("HeadScale"));
	ShieldStrength.Resolve(Pawn, TEXT("ShieldStrength"));
	bIsCrouched.Resolve(Pawn, TEXT("bIsCrouched")); CrouchHeight.Resolve(Pawn, TEXT("CrouchHeight")); DrivenVehicle.Resolve(Pawn, TEXT("DrivenVehicle"));
	bNoTeamBeacon.Resolve(Pawn, TEXT("bNoTeamBeacon")); bScriptPostRender.Resolve(Pawn, TEXT("bScriptPostRender"));
	VehicleTeam.Resolve(Vehicle, TEXT("Team")); bDriving.Resolve(Vehicle, TEXT("bDriving")); bTeamLocked.Resolve(Vehicle, TEXT("bTeamLocked"));
	VehicleBeacon.Resolve(Vehicle, TEXT("TeamBeaconTexture")); VehicleBeaconBorder.Resolve(Vehicle, TEXT("TeamBeaconBorderMaterial"));
	VehicleNoEntry.Resolve(Vehicle, TEXT("NoEntryTexture"));

	ControllerPawn.Resolve(Controller, TEXT("Pawn")); ControllerPRI.Resolve(Controller, TEXT("PlayerReplicationInfo"));
	NextController.Resolve(Controller, TEXT("NextController")); bIsPlayer.Resolve(Controller, TEXT("bIsPlayer"));
	bAdrenalineEnabled.Resolve(Controller, TEXT("bAdrenalineEnabled")); Adrenaline.Resolve(Controller, TEXT("Adrenaline"));
	PlayerReplicationInfoClass.Resolve(Controller, TEXT("PlayerReplicationInfoClass"));

	PlayerName.Resolve(PRI, TEXT("PlayerName")); Score.Resolve(PRI, TEXT("Score")); Deaths.Resolve(PRI, TEXT("Deaths"));
	PRITeam.Resolve(PRI, TEXT("Team")); PlayerID.Resolve(PRI, TEXT("PlayerID")); bBot.Resolve(PRI, TEXT("bBot")); Kills.Resolve(PRI, TEXT("Kills"));
	bOnlySpectator.Resolve(PRI, TEXT("bOnlySpectator")); TeamIndex.Resolve(TeamInfo, TEXT("TeamIndex"));
	Gravity.Resolve(PV, TEXT("Gravity"));
	InventoryType.Resolve(Pickup, TEXT("InventoryType"));
	if (Weapon)
	{
		PickupClass.Resolve(Weapon, TEXT("PickupClass"));
	}
	(void)WeaponPickup;
	bResolved = true;
}

// =============================================================================================
// FUSGameWorld
// =============================================================================================

FUSGameWorld::FUSGameWorld(UWorld* InWorld, AArenaGameMode* InGameMode)
	: World(InWorld), GameMode(InGameMode)
{
}

FUSGameWorld::~FUSGameWorld()
{
	for (TPair<FUSObject*, FUSActorLink*>& KV : Links)
	{
		delete KV.Value;
	}
	Links.Reset();
}

FUSGameWorld* FUSGameWorld::Find(const UWorld* InWorld)
{
	if (!InWorld)
	{
		return nullptr;
	}
	const TUniquePtr<FUSGameWorld>* W = Worlds().Find(TWeakObjectPtr<UWorld>(const_cast<UWorld*>(InWorld)));
	return W ? W->Get() : nullptr;
}

FUSGameWorld* FUSGameWorld::GetOrCreate(UWorld* InWorld, AArenaGameMode* GM, const FString& ModeId)
{
	if (FUSGameWorld* W = Find(InWorld))
	{
		return W;
	}
	if (!GCleanupRegistered)
	{
		GCleanupRegistered = true;
		FWorldDelegates::OnWorldCleanup.AddLambda([](UWorld* W, bool, bool)
		{
			if (TUniquePtr<FUSGameWorld>* Found = Worlds().Find(TWeakObjectPtr<UWorld>(W)))
			{
				if (Found->IsValid())
				{
					const FUSGameWorld& G = **Found;
					UE_LOG(LogUScript, Log, TEXT("UScript: world ended (%llu ticks, %.2f ms script in total, %.4f ms per tick; ModifyPlayer %d, NetDamage %d (health changed %d), ScoreKill %d, Timer %d, script health regen %d)"),
						G.TickCount, G.ScriptSeconds * 1000.0, G.TickCount ? G.ScriptSeconds * 1000.0 / G.TickCount : 0.0,
						G.Stats.ModifyPlayer, G.Stats.NetDamage, G.Stats.HealthChangedByRules, G.Stats.ScoreKill, G.Stats.Timers, G.Stats.HealthPushed);
				}
				Worlds().Remove(TWeakObjectPtr<UWorld>(W));
			}
		});
	}
	TUniquePtr<FUSGameWorld> New = MakeUnique<FUSGameWorld>(InWorld, GM);
	FString Err;
	if (!New->Init(ModeId, Err))
	{
		UE_LOG(LogUScript, Warning, TEXT("UScript: script world not available: %s"), *Err);
		return nullptr;
	}
	FUSGameWorld* Raw = New.Get();
	Worlds().Add(TWeakObjectPtr<UWorld>(InWorld), MoveTemp(New));
	return Raw;
}

FUSClass* FUSGameWorld::LoadClass(const TCHAR* Path)
{
	FString Err;
	FUSClass* C = FUSRuntime::Get().FindClass(Path, &Err);
	if (!C)
	{
		UE_LOG(LogUScript, Warning, TEXT("UScript: %s"), *Err);
	}
	return C;
}

bool FUSGameWorld::Init(const FString& ModeId, FString& OutError)
{
	if (!ArenaUScript::EnsureRuntime(&OutError))
	{
		return false;
	}
	FUSEngineProps& P = USProps();
	P.Resolve();
	// The native viewport class is registered before startup mutators can
	// look it up, even if no script player has been constructed yet.
	LoadClass(TEXT("Engine.Viewport"));
	if (World.IsValid() && World->GetNetMode() != NM_DedicatedServer)
	{
		LoadClass(TEXT("Engine.Input"));
		LocalClient = ConstructObject(LoadClass(TEXT("Engine.Client")));
	}
	FUSClass* LevelClass = LoadClass(TEXT("Engine.LevelInfo"));
	FUSClass* GameClass = LoadClass(*USGameClassOf(ModeId));
	if (!GameClass)
	{
		GameClass = LoadClass(TEXT("XGame.xDeathMatch"));
	}
	if (!LevelClass || !GameClass)
	{
		OutError = TEXT("stock Engine/XGame classes missing");
		return false;
	}
	if (AArenaGameMode* GM = GameMode.Get())
	{
		MapName = GM->GetLayoutId();
		MapName.RemoveFromStart(TEXT("Imported:"));
	}
	FUSRuntime& Runtime = FUSRuntime::Get();
	FUSObject* MapPackage = !MapName.IsEmpty() && Runtime.FindPackageFile(MapName).EndsWith(TEXT(".ut2"))
		? Runtime.GetContentPackage(FName(*MapName)) : Runtime.GetTransientPackage();
	FUSObject* XLevel = ConstructObject(LoadClass(TEXT("Engine.Level")), MapPackage, TEXT("MyLevel"));
	Level = ConstructObject(LevelClass, MapPackage, TEXT("LevelInfo0"));
	P.Level.Set<FUSObject*>(Level, Level);
	P.XLevel.Set<FUSObject*>(Level, XLevel);
	P.Role.Set<uint8>(Level, 4);
	P.NetMode.Set<uint8>(Level, 0);
	P.TimeSeconds.Set<float>(Level, 0.f);
	// the UE gravity of UE2's stock -950 (not the level's: a map's own gravity, e.g. BR-Skyline's -600, must not scale
	// a mutator's absolute value such as MutLowGrav's -300)
	BaseWorldGravityZ = UPhysicsSettings::Get()->DefaultGravityZ;

	Game = ConstructObject(GameClass, MapPackage, NAME_None);
	P.Level.Set<FUSObject*>(Game, Level);
	P.XLevel.Set<FUSObject*>(Game, XLevel);
	P.Role.Set<uint8>(Game, 4);
	P.Game.Set<FUSObject*>(Level, Game);
	if (AArenaGameMode* GM = GameMode.Get())
	{
		P.GoalScore.Set<int32>(Game, GM->GetGoalScore());
		P.TimeLimit.Set<int32>(Game, GM->GetTimeLimitMinutes());
		P.bTeamGame.Set<uint32>(Game, GM->IsTeamGame() ? 1u : 0u);
		P.GameDifficulty.Set<float>(Game, float(GM->GetBotSkill()));
	}
	// GameReplicationInfo
	if (FUSProperty* GRIClassProp = Game->FindProperty(TEXT("GameReplicationInfoClass")))
	{
		FUSClass* GRIClass = *reinterpret_cast<FUSClass**>(Game->Data + GRIClassProp->Offset);
		if (GRIClass && GRIClass->EnsureLoaded())
		{
			GRI = ConstructObject(GRIClass, MapPackage, NAME_None);
			P.Level.Set<FUSObject*>(GRI, Level);
			P.XLevel.Set<FUSObject*>(GRI, XLevel);
			P.GameReplicationInfo.Set<FUSObject*>(Game, GRI);
			P.GRI.Set<FUSObject*>(Level, GRI);
		}
	}
	if (FUSClass* DPV = LoadClass(TEXT("Engine.DefaultPhysicsVolume")))
	{
		DefaultPhysicsVolume = ConstructObject(DPV, MapPackage, NAME_None);
		P.Level.Set<FUSObject*>(DefaultPhysicsVolume, Level);
		P.XLevel.Set<FUSObject*>(DefaultPhysicsVolume, XLevel);
		P.PhysicsVolume.Set<FUSObject*>(Level, DefaultPhysicsVolume);
		P.PhysicsVolume.Set<FUSObject*>(DefaultPhysicsVolume, DefaultPhysicsVolume);
		FUSActorLink* L = new FUSActorLink();
		L->Kind = FUSActorLink::EKind::PhysicsVolume;
		if (FUSVector* G = P.Gravity.Ptr<FUSVector>(DefaultPhysicsVolume))
		{
			L->LastGravityZ = G->Z;
		}
		Links.Add(DefaultPhysicsVolume, L);
		DefaultPhysicsVolume->Link = L;
	}
	// UE2 finishes loading the map with a collection before InitGame.
	RequestGarbageCollection();
	CleanupDestroyed();
	bReady = true;

	// UT2004 GameInfo.InitGame: BaseMutator = Spawn(MutatorClass) (UnrealGame.DMMutator for the stock games)
	FString MutClassName = P.MutatorClass.Get<FString>(Game);
	if (MutClassName.IsEmpty())
	{
		MutClassName = TEXT("UnrealGame.DMMutator");
	}
	if (FUSClass* MC = LoadClass(*MutClassName))
	{
		FUSObject* Base = SpawnActor(MC, nullptr, NAME_None, nullptr, nullptr, Game);
		P.BaseMutator.Set<FUSObject*>(Game, Base);
	}
	UE_LOG(LogUScript, Log, TEXT("UScript: script world for %s (%s, base mutator %s)"), *ModeId, *GameClass->GetPathName(), *MutClassName);
	return true;
}

bool FUSGameWorld::AddMutator(const FString& ClassPath)
{
	if (!Game || MutatorNames.Contains(ClassPath))
	{
		return false;
	}
	FString Reason;
	FUSClass* C = FUSRuntime::Get().FindClass(ClassPath, &Reason);
	if (!C)
	{
		UE_LOG(LogUScript, Warning, TEXT("UScript: mutator %s not loaded: %s"), *ClassPath, *Reason);
		return false;
	}
	const double S0 = FPlatformTime::Seconds();
	FUSFunction* F = USVM::FindFunction(Game, TEXT("AddMutator"));
	if (!F)
	{
		return false;
	}
	FUSParms Parms(F);
	Parms.Str(ClassPath).Bool(true);
	Parms.Call(Game);
	ScriptSeconds += FPlatformTime::Seconds() - S0;
	// verify it is in the chain
	bool bFound = false;
	int32 Guard = 0;
	for (FUSObject* M = USProps().BaseMutator.Get<FUSObject*>(Game); M && Guard < 64; M = USProps().NextMutator.Get<FUSObject*>(M), ++Guard)
	{
		if (M->Class == C)
		{
			bFound = true;
		}
	}
	if (bFound)
	{
		MutatorNames.Add(ClassPath);
		UE_LOG(LogUScript, Log, TEXT("UScript: mutator %s active (%s)"), *ClassPath,
			*USProps().MutatorFriendlyName.Get<FString>(C->GetDefaultObject()));
	}
	else
	{
		// e.g. MutVampire installs a GameRules and destroys itself, as in UT2004
		UE_LOG(LogUScript, Log, TEXT("UScript: mutator %s ran (not in the mutator chain afterwards)"), *ClassPath);
	}
	MutatorNames.AddUnique(ClassPath);
	return true;
}

void FUSGameWorld::CallEvent(FUSObject* Obj, const TCHAR* EventName)
{
	if (!Obj || Obj->IsPendingKill())
	{
		return;
	}
	if (FUSFunction* F = USVM::FindFunction(Obj, EventName))
	{
		USVM::ProcessEvent(Obj, F, nullptr);
	}
}

void FUSGameWorld::BeginPlayEvents(FUSObject* A)
{
	CallEvent(A, TEXT("PreBeginPlay"));
	if (A->IsPendingKill()) { return; }
	CallEvent(A, TEXT("BeginPlay"));
	if (A->IsPendingKill()) { return; }
	CallEvent(A, TEXT("PostBeginPlay"));
	if (A->IsPendingKill()) { return; }
	CallEvent(A, TEXT("SetInitialState"));
	if (A->IsPendingKill()) { return; }
	CallEvent(A, TEXT("PostNetBeginPlay"));
}

FUSObject* FUSGameWorld::SpawnActor(FUSClass* Class, FUSObject* Owner, FName Tag, const FUSVector* Location, const FUSRotator* Rotation, FUSObject* Spawner)
{
	if (!Level) return nullptr;
	FUSRuntime& RT = FUSRuntime::Get();
	if (!Class || !Class->EnsureLoaded() || (Class->ClassFlags & USFlags::CLASS_Abstract) || !RT.ActorClass || !Class->IsChildOf(RT.ActorClass))
	{
		return nullptr;
	}
	FUSEngineProps& P = USProps();
	FUSObject* A = ConstructObject(Class, Level->Outer, NAME_None);
	if (!A)
	{
		return nullptr;
	}
	P.Level.Set<FUSObject*>(A, Level);
	P.XLevel.Set<FUSObject*>(A, P.XLevel.Get<FUSObject*>(Level));
	P.Tag.Set<FName>(A, Class->Name);
	if (Location)
	{
		P.Location.Set<FUSVector>(A, *Location);
	}
	if (Rotation)
	{
		P.Rotation.Set<FUSRotator>(A, *Rotation);
	}
	P.Role.Set<uint8>(A, 4);
	if (DefaultPhysicsVolume)
	{
		P.SetInitialVolume(A, DefaultPhysicsVolume);
	}
	P.SetActorOwner(A, Owner);
	if (A->IsPendingKill()) return nullptr;
	if (Spawner) P.Instigator.Set<FUSObject*>(A, P.Instigator.Get<FUSObject*>(Spawner));
	RecentSpawns.Add(A);
	// Pickups, weapons and other inventory are represented by our C++ actors: no script begin-play.
	static FUSClass* PickupClass = RT.FindClass(TEXT("Engine.Pickup"));
	static FUSClass* InventoryClass = RT.FindClass(TEXT("Engine.Inventory"));
	if ((PickupClass && Class->IsChildOf(PickupClass)) || (InventoryClass && Class->IsChildOf(InventoryClass)))
	{
		if (!Tag.IsNone()) P.Tag.Set<FName>(A, Tag);
		return A;
	}
	BeginPlayEvents(A);
	if (!A->IsPendingKill())
	{
		P.bScriptInitialized.Set<uint32>(A, 1u);
		if (!Tag.IsNone()) P.Tag.Set<FName>(A, Tag);
	}
	return A->IsPendingKill() ? nullptr : A;
}

bool FUSGameWorld::DestroyActor(FUSObject* A)
{
	if (!A || A->IsPendingKill())
	{
		return true;
	}
	FUSEngineProps& P = USProps();
	if (P.bStatic.Get<uint32>(A) || P.bNoDelete.Get<uint32>(A))
	{
		return false;
	}
	if (P.bPendingDelete.Get<uint32>(A)) return true;
	P.bPendingDelete.Set<uint32>(A, 1u);
	// proxies mirror game actors: their UT2004 Destroyed() (PawnDied, inventory cleanup ...) is the game's job
	if (!A->Link)
	{
		CallEvent(A, TEXT("EndState"));
		CallEvent(A, TEXT("Destroyed"));
		P.NotifyOwner(A, TEXT("LostChild"));
	}
	USActors::SetBase(A, nullptr);
	P.bDeleteMe.Set<uint32>(A, 1u);
	if (FUSActorLink* L = GetLink(A))
	{
		if (L->Kind == FUSActorLink::EKind::Controller)
		{
			LinkController(A, false);
		}
		else if (L->Kind == FUSActorLink::EKind::Pawn)
		{
			LinkPawn(A, false);
		}
	}
	RemoveProxy(A);
	MarkPendingKill(A);
	return true;
}

FUSObject* FUSGameWorld::MakeProxy(FUSClass* Class, AActor* Actor, FUSActorLink::EKind Kind)
{
	if (!Class || !Level)
	{
		return nullptr;
	}
	FUSObject* O = ConstructObject(Class, Level->Outer, NAME_None);
	if (!O)
	{
		return nullptr;
	}
	FUSEngineProps& P = USProps();
	P.Level.Set<FUSObject*>(O, Level);
	P.XLevel.Set<FUSObject*>(O, P.XLevel.Get<FUSObject*>(Level));
	P.Role.Set<uint8>(O, 4);
	P.Tag.Set<FName>(O, Class->Name);
	if (DefaultPhysicsVolume)
	{
		P.SetInitialVolume(O, DefaultPhysicsVolume);
	}
	FUSActorLink* L = new FUSActorLink();
	L->Kind = Kind;
	L->Actor = Actor;
	Links.Add(O, L);
	O->Link = L;
	if (Actor)
	{
		Proxies.Add(Actor, O);
	}
	return O;
}

void FUSGameWorld::RemoveProxy(FUSObject* Obj)
{
	FUSActorLink* L = nullptr;
	if (Links.RemoveAndCopyValue(Obj, L) && L)
	{
		if (L->Actor.IsValid())
		{
			Proxies.Remove(L->Actor);
		}
		else
		{
			for (auto It = Proxies.CreateIterator(); It; ++It)
			{
				if (It.Value() == Obj)
				{
					It.RemoveCurrent();
				}
			}
		}
		delete L;
	}
	Obj->Link = nullptr;
}

FUSActorLink* FUSGameWorld::GetLink(FUSObject* Obj) const
{
	FUSActorLink* const* L = Obj ? Links.Find(Obj) : nullptr;
	return L ? *L : nullptr;
}

AActor* FUSGameWorld::GetLinkedActor(FUSObject* Obj) const
{
	FUSActorLink* L = GetLink(Obj);
	return L ? L->Actor.Get() : nullptr;
}

bool FUSGameWorld::HearsUpClose(const FUSObject& Actor, bool bAttenuate) const
{
	// (its objects of players don't know what those look at)
	const AActor* const Seen = bAttenuate ? nullptr : AArenaPlaceView::GetWatched(World.Get());
	return Seen && (GetLinkedActor(const_cast<FUSObject*>(&Actor)) == Seen || GetLinkedActor(USValues::Read<FUSObject*>(&Actor, TEXT("Owner"), nullptr)) == Seen);
}

void FUSGameWorld::LinkController(FUSObject* C, bool bAdd)
{
	USProps().LinkController(Level, C, bAdd);
}

void FUSGameWorld::LinkPawn(FUSObject* Pawn, bool bAdd)
{
	FUSEngineProps& P = USProps();
	FUSObject** Head = P.PawnList.Ptr<FUSObject*>(Level);
	if (!Head || !P.NextPawn.Prop)
	{
		return;
	}
	FUSObject** Link = Head;
	for (int32 Guard = 0; *Link && Guard < 1024; ++Guard)
	{
		if (*Link == Pawn)
		{
			*Link = P.NextPawn.Get<FUSObject*>(Pawn);
			break;
		}
		Link = P.NextPawn.Ptr<FUSObject*>(*Link);
		if (!Link)
		{
			break;
		}
	}
	if (bAdd)
	{
		P.NextPawn.Set<FUSObject*>(Pawn, *Head);
		*Head = Pawn;
	}
}

FUSObject* FUSGameWorld::ProxyForPlayerState(APlayerState* PS, bool bCreate)
{
	if (!PS)
	{
		return nullptr;
	}
	if (FUSObject** Found = Proxies.Find(PS))
	{
		return *Found;
	}
	if (!bCreate)
	{
		return nullptr;
	}
	static FUSClass* PRIClass = nullptr;
	if (!PRIClass)
	{
		PRIClass = LoadClass(TEXT("XGame.xPlayerReplicationInfo"));
	}
	FUSObject* O = MakeProxy(PRIClass, PS, FUSActorLink::EKind::PlayerState);
	if (O)
	{
		USProps().PlayerID.Set<int32>(O, PS->GetPlayerId());
		Pull(O);
	}
	return O;
}

FUSObject* FUSGameWorld::ProxyForController(AController* C, bool bCreate)
{
	if (!C)
	{
		return nullptr;
	}
	if (FUSObject** Found = Proxies.Find(C))
	{
		return *Found;
	}
	if (!bCreate)
	{
		return nullptr;
	}
	static FUSClass* PlayerClass = nullptr;
	static FUSClass* BotClass = nullptr;
	if (!PlayerClass)
	{
		PlayerClass = LoadClass(TEXT("XGame.xPlayer"));
		BotClass = LoadClass(TEXT("XGame.xBot"));
	}
	const bool bHuman = C->IsA<APlayerController>();
	FUSObject* O = MakeProxy(bHuman ? PlayerClass : BotClass, C, FUSActorLink::EKind::Controller);
	if (!O)
	{
		return nullptr;
	}
	FUSEngineProps& P = USProps();
	P.bIsPlayer.Set<uint32>(O, 1u);
	if (LocalClient && bHuman && C->IsLocalPlayerController())
	{
		if (!GetViewport()) BindLocalViewport(ConstructObject(LoadClass(TEXT("Engine.Viewport")), LocalClient), nullptr);
		if (FUSObject* Viewport = GetViewport())
		{
			FUSPropRef Actor, Player;
			if (Actor.Resolve(Viewport->Class, TEXT("Actor")) && Player.Resolve(O->Class, TEXT("Player")))
			{
				Actor.Set<FUSObject*>(Viewport, O);
				Player.Set<FUSObject*>(O, Viewport);
			}
		}
	}
	FUSObject* PRI = ProxyForPlayerState(C->PlayerState);
	P.ControllerPRI.Set<FUSObject*>(O, PRI);
	if (PRI)
	{
		P.bBot.Set<uint32>(PRI, bHuman ? 0u : 1u);
	}
	LinkController(O, true);
	Pull(O);
	return O;
}

FUSObject* FUSGameWorld::ProxyForPawn(APawn* Pawn, bool bCreate)
{
	if (!Pawn)
	{
		return nullptr;
	}
	if (FUSObject** Found = Proxies.Find(Pawn))
	{
		return *Found;
	}
	if (!bCreate)
	{
		return nullptr;
	}
	static FUSClass* PawnClass = nullptr;
	if (!PawnClass)
	{
		PawnClass = LoadClass(TEXT("XGame.xPawn"));
	}
	FUSObject* O = MakeProxy(PawnClass, Pawn, FUSActorLink::EKind::Pawn);
	if (!O)
	{
		return nullptr;
	}
	FUSEngineProps& P = USProps();
	FUSActorLink* L = GetLink(O);
	L->LastMaxMultiJump = P.MaxMultiJump.Get<int32>(O);
	L->LastJumpZ = P.JumpZ.Get<float>(O);
	L->LastGroundSpeed = P.GroundSpeed.Get<float>(O);
	L->LastHeadScale = P.HeadScale.Get<float>(O, 1.f);
	LinkPawn(O, true);
	if (AController* C = Pawn->GetController())
	{
		FUSObject* CP = ProxyForController(C);
		P.PawnController.Set<FUSObject*>(O, CP);
		P.ControllerPawn.Set<FUSObject*>(CP, O);
		FUSObject* PRI = P.ControllerPRI.Get<FUSObject*>(CP);
		P.PawnPRI.Set<FUSObject*>(O, PRI);
		P.Instigator.Set<FUSObject*>(O, O);
	}
	Pull(O);
	return O;
}

void FUSGameWorld::Pull(FUSObject* Obj)
{
	FUSActorLink* L = GetLink(Obj);
	if (!L)
	{
		return;
	}
	FUSEngineProps& P = USProps();
	AActor* A = L->Actor.Get();
	switch (L->Kind)
	{
	case FUSActorLink::EKind::Pawn:
	{
		AArenaCharacter* Ch = Cast<AArenaCharacter>(A);
		if (!Ch || Ch->IsDead())
		{
			DestroyActor(Obj);
			return;
		}
		P.Location.Set<FUSVector>(Obj, USUnits::ToUE2(Ch->GetPlace()));
		P.Rotation.Set<FUSRotator>(Obj, USUnits::ToUE2(Ch->GetActorRotation()));
		P.Velocity.Set<FUSVector>(Obj, USUnits::ToUE2(Ch->GetVelocity()));
		const int32 H = FMath::CeilToInt(Ch->Health);
		P.Health.Set<int32>(Obj, H);
		L->LastHealth = H;
		P.ShieldStrength.Set<float>(Obj, Ch->Shield);
		L->LastShield = Ch->Shield;
		break;
	}
	case FUSActorLink::EKind::Controller:
	{
		AController* C = Cast<AController>(A);
		if (!C)
		{
			DestroyActor(Obj);
			return;
		}
		AArenaCharacter* Ch = Cast<AArenaCharacter>(C->GetPawn());
		FUSObject* PawnProxy = (Ch && !Ch->IsDead()) ? ProxyForPawn(Ch, false) : nullptr;
		P.ControllerPawn.Set<FUSObject*>(Obj, PawnProxy);
		if (Ch)
		{
			P.Adrenaline.Set<float>(Obj, Ch->Adrenaline);
		}
		break;
	}
	case FUSActorLink::EKind::PlayerState:
	{
		AArenaPlayerState* PS = Cast<AArenaPlayerState>(A);
		if (!PS)
		{
			DestroyActor(Obj);
			return;
		}
		P.PlayerName.Set<FString>(Obj, PS->GetPlayerName());
		P.Score.Set<float>(Obj, PS->GetScore());
		L->LastScore = PS->GetScore();
		P.Deaths.Set<float>(Obj, float(PS->Deaths));
		P.Kills.Set<int32>(Obj, PS->Kills);
		break;
	}
	default:
		break;
	}
}

void FUSGameWorld::Push(FUSObject* Obj)
{
	FUSActorLink* L = GetLink(Obj);
	if (!L || Obj->IsPendingKill())
	{
		return;
	}
	FUSEngineProps& P = USProps();
	AActor* A = L->Actor.Get();
	switch (L->Kind)
	{
	case FUSActorLink::EKind::Pawn:
	{
		AArenaCharacter* Ch = Cast<AArenaCharacter>(A);
		if (!Ch || Ch->IsDead())
		{
			return;
		}
		const int32 H = P.Health.Get<int32>(Obj);
		if (H != L->LastHealth)
		{
			Ch->Health = float(FMath::Max(H, 1));
			L->LastHealth = H;
			++Stats.HealthPushed;
		}
		UCharacterMovementComponent* Move = Ch->GetCharacterMovement();
		const FUSObject* Def = Obj->Class->DefaultObject;
		const int32 MJ = P.MaxMultiJump.Get<int32>(Obj);
		if (P.MaxMultiJump.Prop && MJ != L->LastMaxMultiJump)
		{
			Ch->JumpMaxCount = FMath::Clamp(1 + MJ, 1, 16);
			L->LastMaxMultiJump = MJ;
		}
		const float JZ = P.JumpZ.Get<float>(Obj);
		if (Move && JZ != L->LastJumpZ)
		{
			const float DefJZ = P.JumpZ.Get<float>(const_cast<FUSObject*>(Def), 340.f);
			Move->JumpZVelocity = ArenaTuning::JumpZ * (DefJZ > 0.f ? JZ / DefJZ : 1.f);
			L->LastJumpZ = JZ;
		}
		const float GS = P.GroundSpeed.Get<float>(Obj);
		if (Move && GS != L->LastGroundSpeed)
		{
			const float DefGS = P.GroundSpeed.Get<float>(const_cast<FUSObject*>(Def), 440.f);
			Move->MaxWalkSpeed = ArenaTuning::GroundSpeed * (DefGS > 0.f ? GS / DefGS : 1.f);
			L->LastGroundSpeed = GS;
		}
		const float Sh = P.ShieldStrength.Get<float>(Obj);
		if (Sh != L->LastShield)
		{
			Ch->Shield = FMath::Max(0.f, Sh);
			L->LastShield = Sh;
		}
		const float HS = P.HeadScale.Get<float>(Obj, 1.f);
		if (HS != L->LastHeadScale)
		{
			L->LastHeadScale = HS;
			extern void USApplyHeadScale(AArenaCharacter * Ch, float Scale);
			USApplyHeadScale(Ch, HS);
		}
		break;
	}
	case FUSActorLink::EKind::PlayerState:
	{
		AArenaPlayerState* PS = Cast<AArenaPlayerState>(A);
		const float S = P.Score.Get<float>(Obj);
		if (PS && S != L->LastScore)
		{
			PS->SetScore(S);
			L->LastScore = S;
		}
		break;
	}
	case FUSActorLink::EKind::ScriptActor:
	{
		const bool bHidden = P.bHidden.Get<uint32>(Obj) != 0;
		if (bHidden != L->bLastHidden)
		{
			L->bLastHidden = bHidden;
			if (AArenaScriptActor* Body = Cast<AArenaScriptActor>(A))
			{
				Body->SetScriptHidden(bHidden);
			}
			static int32 Shown = 0;
			if (!bHidden && Shown++ < 3)
			{
				UE_LOG(LogUScript, Log, TEXT("UScript: %s visible again (state %s)"), *Obj->GetName(),
					Obj->StateFrame && Obj->StateFrame->StateNode ? *Obj->StateFrame->StateNode->GetName() : TEXT("-"));
			}
		}
		const FUSVector Loc = P.Location.Get<FUSVector>(Obj);
		if (A && (Loc.X != L->LastLocation.X || Loc.Y != L->LastLocation.Y || Loc.Z != L->LastLocation.Z))
		{
			L->LastLocation = Loc;
			A->SetActorLocation(USUnits::FromUE2(Loc));
		}
		break;
	}
	case FUSActorLink::EKind::PhysicsVolume:
	{
		const FUSVector* G = P.Gravity.Ptr<FUSVector>(Obj);
		if (G && G->Z != L->LastGravityZ && Obj == DefaultPhysicsVolume)
		{
			L->LastGravityZ = G->Z;
			if (AWorldSettings* WS = World.IsValid() ? World->GetWorldSettings() : nullptr)
			{
				const float Base = BaseWorldGravityZ != 0.f ? BaseWorldGravityZ : -980.f;
				WS->bGlobalGravitySet = true;
				WS->GlobalGravityZ = Base * (G->Z / ArenaUE2World::UE2DefaultGravity);
				// a map's own gravity (bWorldGravitySet, e.g. BR-Skyline's DefaultPhysicsVolume) would hide GlobalGravityZ
				if (WS->bWorldGravitySet)
				{
					WS->WorldGravityZ = WS->GlobalGravityZ;
				}
				UE_LOG(LogUScript, Log, TEXT("UScript: world gravity %.0f (UE2 %.0f)"), WS->GlobalGravityZ, G->Z);
			}
		}
		break;
	}
	default:
		break;
	}
}

void FUSGameWorld::PullAll()
{
	TArray<FUSObject*> Keys;
	Links.GetKeys(Keys);
	for (FUSObject* O : Keys)
	{
		if (!O->IsPendingKill())
		{
			Pull(O);
		}
	}
}

void FUSGameWorld::PushAll()
{
	// Level.TimeDilation (GameInfo.SetGameSpeed)
	if (const float* TD = USProps().TimeDilation.Ptr<float>(Level))
	{
		if (LastTimeDilation == 0.f)
		{
			LastTimeDilation = *TD;
		}
		else if (*TD != LastTimeDilation && *TD > 0.f)
		{
			LastTimeDilation = *TD;
			if (AWorldSettings* WS = World.IsValid() ? World->GetWorldSettings() : nullptr)
			{
				WS->SetTimeDilation(*TD);
				UE_LOG(LogUScript, Log, TEXT("UScript: Level.TimeDilation %.2f"), *TD);
			}
		}
	}
	TArray<FUSObject*> Keys;
	Links.GetKeys(Keys);
	for (FUSObject* O : Keys)
	{
		Push(O);
	}
}

TArray<FUSObject*> FUSGameWorld::GetActors() const
{
	TArray<FUSObject*> Out;
	for (FUSObject* O : Objects)
	{
		if ((O->Flags & USF_Actor) && !O->IsPendingKill())
		{
			Out.Add(O);
		}
	}
	return Out;
}

void FUSGameWorld::Tick(float DeltaTime)
{
	if (!bReady)
	{
		return;
	}
	const double S0 = FPlatformTime::Seconds();
	++TickCount;
	FUSEngineProps& P = USProps();
	PullAll();
	if (float* T = P.TimeSeconds.Ptr<float>(Level))
	{
		*T += DeltaTime;
		TimeSeconds = *T;
	}
	// script actors only: proxies mirror game actors and do not run their own UT2004 behaviour
	USActors::FRound Round;
	while (Round.Run(GetActors(), [&](FUSObject* A)
	{
		if (A == Level || A == Game || A == GRI || (A->Link && !static_cast<FUSActorLink*>(A->Link)->bRunsScript))
		{
			return;
		}
		Stats.Timers += USActors::Tick(A, DeltaTime) ? 1 : 0;
		if (!A->IsPendingKill())
		{
			USActors::Age(A, DeltaTime);
		}
	}))
	{
	}
	PushAll();
	CleanupDestroyed();
	ScriptSeconds += FPlatformTime::Seconds() - S0;

	// test hook: -UScriptShootTest=<seconds> shoots every map script actor once with the shock beam
	static float ShootAt = -2.f;
	if (ShootAt == -2.f)
	{
		ShootAt = -1.f;
		FParse::Value(FCommandLine::Get(), TEXT("UScriptShootTest="), ShootAt);
	}
	if (ShootAt > 0.f && TimeSeconds >= ShootAt)
	{
		ShootAt = -1.f;
		extern void USShootTest(FUSGameWorld* W);
		USShootTest(this);
	}
}

// =============================================================================================
// Hooks (called by the game)
// =============================================================================================

void USApplyHeadScale(AArenaCharacter* Ch, float Scale)
{
	// xPawn.SetHeadScale: HeadScale, and SetBoneScale(4, HeadScale, 'head') (the character's anim instance scales the head bone)
	if (Ch)
	{
		Ch->HeadScale = FMath::Clamp(Scale, 0.1f, 8.f);
	}
	UE_LOG(LogUScript, Log, TEXT("UScript: %s head scale %.2f"), Ch ? *Ch->GetName() : TEXT("?"), Scale);
}

namespace
{
	FUSObject* BaseMutatorOf(FUSGameWorld* W)
	{
		return (W && W->Game) ? USProps().BaseMutator.Get<FUSObject*>(W->Game) : nullptr;
	}

	FUSObject* GameRulesOf(FUSGameWorld* W)
	{
		return (W && W->Game) ? USProps().GameRulesModifiers.Get<FUSObject*>(W->Game) : nullptr;
	}

	/** Mutator.CheckRelevance(Other) on the base mutator. */
	bool CheckRelevance(FUSGameWorld* W, FUSObject* Other)
	{
		FUSObject* Base = BaseMutatorOf(W);
		FUSFunction* F = Base ? USVM::FindFunction(Base, TEXT("CheckRelevance")) : nullptr;
		if (!F)
		{
			return true;
		}
		FUSParms P(F);
		P.Object(Other);
		P.Call(Base);
		return P.ReturnBool();
	}

	int32 GetLinkHealth(FUSGameWorld* W, FUSObject* Proxy)
	{
		FUSActorLink* L = W->GetLink(Proxy);
		return L ? L->LastHealth : 0;
	}

	/** True when the map package defines script classes (custom map scripts). */
	bool MapHasScriptClasses(const FString& MapName)
	{
		FString Err;
		if (!ArenaUScript::EnsureRuntime(&Err))
		{
			return false;
		}
		FUSLinker* L = FUSRuntime::Get().LoadPackage(FName(*MapName));
		if (!L)
		{
			return false;
		}
		for (int32 Ei = 0; Ei < L->NumExports(); ++Ei)
		{
			if (L->IsTopLevelClass(Ei))
			{
				return true;
			}
		}
		return false;
	}

	struct FScriptTimer
	{
		FUSGameWorld* W;
		double S0;
		explicit FScriptTimer(FUSGameWorld* In) : W(In), S0(FPlatformTime::Seconds()) {}
		~FScriptTimer() { W->ScriptSeconds += FPlatformTime::Seconds() - S0; }
	};
}

void ArenaUScriptHooks::InitGame(AArenaGameMode* GM, const FString& Options)
{
	if (!GM)
	{
		return;
	}
	FString Mutators = UGameplayStatics::ParseOption(Options, TEXT("Mutator"));
	if (Mutators.IsEmpty() || UGameplayStatics::HasOption(Options, TEXT("UE2Script"))) // (the script game server has them: FUSServerGame)
	{
		return;
	}
	FUSGameWorld* W = FUSGameWorld::GetOrCreate(GM->GetWorld(), GM, GM->GetModeId());
	if (!W)
	{
		return;
	}
	W->MapName = GM->GetLayoutId();
	W->MapName.RemoveFromStart(TEXT("Imported:"));
	TArray<FString> Names;
	Mutators.ParseIntoArray(Names, TEXT(","));
	for (FString& N : Names)
	{
		N.TrimStartAndEndInline();
		if (!N.IsEmpty())
		{
			W->AddMutator(N);
		}
	}
	FString Chain, RulesChain;
	int32 Guard = 0;
	for (FUSObject* M = BaseMutatorOf(W); M && Guard < 64; M = USProps().NextMutator.Get<FUSObject*>(M), ++Guard)
	{
		Chain += M->Class->GetName() + TEXT(" ");
	}
	Guard = 0;
	for (FUSObject* R = GameRulesOf(W); R && Guard < 64; R = USProps().NextGameRules.Get<FUSObject*>(R), ++Guard)
	{
		RulesChain += R->Class->GetName() + TEXT(" ");
	}
	UE_LOG(LogUScript, Log, TEXT("UScript: mutators [%s] game rules [%s]"), *Chain.TrimEnd(), *RulesChain.TrimEnd());
}

void ArenaUScriptHooks::LevelBuilt(AArenaGameMode* GM)
{
	if (!GM)
	{
		return;
	}
	FString MapName = GM->GetLayoutId();
	MapName.RemoveFromStart(TEXT("Imported:"));
	FUSGameWorld* W = FUSGameWorld::Find(GM->GetWorld());
	if (!W && !MapName.IsEmpty() && MapHasScriptClasses(MapName))
	{
		W = FUSGameWorld::GetOrCreate(GM->GetWorld(), GM, GM->GetModeId());
	}
	if (!W)
	{
		return;
	}
	W->MapName = MapName;
	FScriptTimer T(W);
	W->SpawnMapScriptActors(MapName);
	if (W->DefaultPhysicsVolume)
	{
		CheckRelevance(W, W->DefaultPhysicsVolume);
		W->Push(W->DefaultPhysicsVolume);
	}
}

bool ArenaUScriptHooks::FilterPickup(UWorld* World, const FVector& Location, EArenaPickupType& Type, TSubclassOf<AArenaWeapon>& WeaponClass)
{
	FUSGameWorld* W = FUSGameWorld::Find(World);
	if (!W)
	{
		return true;
	}
	const FString ClassPath = UE2PickupClass(Type, WeaponClass);
	FUSClass* C = ClassPath.IsEmpty() ? nullptr : FUSRuntime::Get().FindClass(ClassPath);
	if (!C)
	{
		return true;
	}
	FScriptTimer T(W);
	const FUSVector Loc = USUnits::ToUE2(Location);
	W->RecentSpawns.Reset();
	FUSObject* Proxy = W->SpawnActor(C, nullptr, NAME_None, &Loc, nullptr, nullptr);
	if (!Proxy)
	{
		return true;
	}
	W->RecentSpawns.Reset();
	const bool bKeep = CheckRelevance(W, Proxy) && !Proxy->IsPendingKill();
	bool bResult = bKeep;
	if (!bKeep)
	{
		for (FUSObject* S : W->RecentSpawns)
		{
			EArenaPickupType NewType;
			TSubclassOf<AArenaWeapon> NewWeapon;
			if (!S->IsPendingKill() && OurPickup(S->Class, NewType, NewWeapon))
			{
				UE_LOG(LogUScript, Verbose, TEXT("UScript: pickup %s replaced by %s"), *ClassPath, *S->Class->GetPathName());
				Type = NewType;
				WeaponClass = NewWeapon;
				bResult = true;
				break;
			}
		}
	}
	for (FUSObject* S : W->RecentSpawns)
	{
		W->DestroyActor(S);
	}
	W->RecentSpawns.Reset();
	W->DestroyActor(Proxy);
	return bResult;
}

void ArenaUScriptHooks::ModifyDefaultInventory(AController* Controller, TArray<TSubclassOf<AArenaWeapon>>& Weapons)
{
	FUSGameWorld* W = Controller ? FUSGameWorld::Find(Controller->GetWorld()) : nullptr;
	if (!W || !W->Game)
	{
		return;
	}
	FScriptTimer T(W);
	FUSRuntime& RT = FUSRuntime::Get();
	// UT2004: xPawn.RequiredEquipment + GameInfo.DefaultWeaponName; every inventory spawn passes CheckRelevance.
	TArray<TSubclassOf<AArenaWeapon>> Out;
	FUSObject* Base = BaseMutatorOf(W);
	auto TryWeaponClass = [&](FUSClass* C)
	{
		if (!C)
		{
			return;
		}
		FUSObject* Proxy = W->SpawnActor(C, nullptr, NAME_None, nullptr, nullptr, nullptr);
		if (!Proxy)
		{
			return;
		}
		if (CheckRelevance(W, Proxy) && !Proxy->IsPendingKill())
		{
			if (TSubclassOf<AArenaWeapon> Ours = OurWeapon(C->GetName()))
			{
				Out.AddUnique(Ours);
			}
		}
		W->DestroyActor(Proxy);
	};
	// UnrealPawn.AddDefaultInventory: CreateInventory(BaseMutator.GetInventoryClassOverride(RequiredEquipment[i]))
	FUSClass* PawnClass = RT.FindClass(TEXT("XGame.xPawn"));
	FUSObject* PawnDefaults = PawnClass ? PawnClass->GetDefaultObject() : nullptr;
	if (PawnDefaults && USProps().RequiredEquipment.Prop)
	{
		FUSProperty* RE = USProps().RequiredEquipment.Prop;
		for (int32 i = 0; i < RE->ArrayDim; ++i)
		{
			FString S = *reinterpret_cast<const FString*>(PawnDefaults->Data + RE->Offset + i * RE->ElementSize);
			if (S.IsEmpty())
			{
				continue;
			}
			if (FUSFunction* F = Base ? USVM::FindFunction(Base, TEXT("GetInventoryClassOverride")) : nullptr)
			{
				FUSParms P(F);
				P.Str(S);
				P.Call(Base);
				S = P.ReturnStr();
			}
			TryWeaponClass(RT.FindClass(S));
		}
	}
	// GameInfo.AddDefaultInventory: BaseMutator.GetDefaultWeapon()
	if (FUSFunction* F = Base ? USVM::FindFunction(Base, TEXT("GetDefaultWeapon")) : nullptr)
	{
		FUSParms P(F);
		P.Call(Base);
		FUSObject* C = P.ReturnObject();
		if (C && (C->Flags & USF_Field))
		{
			TryWeaponClass(static_cast<FUSClass*>(C));
		}
	}
	// DeathMatch.AddGameSpecificInventory: CreateInventory("XWeapons.TransLauncher") when AllowTransloc (a mutator such as
	// MutInstaGib can still turn it down in CheckRelevance)
	if (Weapons.Contains(TSubclassOf<AArenaWeapon>(AWeap_Translocator::StaticClass())))
	{
		TryWeaponClass(RT.FindClass(TEXT("XWeapons.TransLauncher")));
	}
	static int32 Reported = 0;
	if (Reported++ < 2)
	{
		FString Names;
		for (const TSubclassOf<AArenaWeapon>& Wc : Out)
		{
			Names += (*Wc ? Wc->GetName() : FString(TEXT("?"))) + TEXT(" ");
		}
		UE_LOG(LogUScript, Log, TEXT("UScript: default inventory after script: [%s]"), *Names.TrimEnd());
	}
	if (Out.Num() > 0)
	{
		Weapons = Out;
	}
}

void ArenaUScriptHooks::PawnSpawned(AArenaCharacter* Pawn)
{
	FUSGameWorld* W = Pawn ? FUSGameWorld::Find(Pawn->GetWorld()) : nullptr;
	if (!W)
	{
		return;
	}
	FScriptTimer T(W);
	FUSObject* Proxy = W->ProxyForPawn(Pawn);
	if (!Proxy)
	{
		return;
	}
	CheckRelevance(W, Proxy);
	if (FUSObject* Base = BaseMutatorOf(W))
	{
		if (FUSFunction* F = USVM::FindFunction(Base, TEXT("ModifyPlayer")))
		{
			FUSParms P(F);
			P.Object(Proxy);
			P.Call(Base);
		}
	}
	W->Push(Proxy);
	++W->Stats.ModifyPlayer;
	if (W->Stats.ModifyPlayer <= 2)
	{
		UE_LOG(LogUScript, Log, TEXT("UScript: ModifyPlayer(%s): MaxMultiJump=%d -> JumpMaxCount=%d, Health=%d, GroundSpeed=%.0f"), *Pawn->GetName(),
			USProps().MaxMultiJump.Get<int32>(Proxy), Pawn->JumpMaxCount, USProps().Health.Get<int32>(Proxy), USProps().GroundSpeed.Get<float>(Proxy));
	}
}

float ArenaUScriptHooks::ModifyDamage(float Damage, AController* Instigator, AArenaCharacter* Victim)
{
	FUSGameWorld* W = Victim ? FUSGameWorld::Find(Victim->GetWorld()) : nullptr;
	FUSObject* Rules = GameRulesOf(W);
	if (!Rules)
	{
		return Damage;
	}
	FScriptTimer T(W);
	FUSObject* VictimProxy = W->ProxyForPawn(Victim);
	FUSObject* InstProxy = Instigator ? W->ProxyForPawn(Instigator->GetPawn()) : nullptr;
	FUSFunction* F = USVM::FindFunction(Rules, TEXT("NetDamage"));
	if (!F || !VictimProxy)
	{
		return Damage;
	}
	W->Pull(VictimProxy);
	if (InstProxy)
	{
		W->Pull(InstProxy);
	}
	FUSParms P(F);
	const int32 D = FMath::RoundToInt(Damage);
	P.Int(D).Int(D).Object(VictimProxy).Object(InstProxy).Vector(USProps().Location.Get<FUSVector>(VictimProxy)).Vector(FUSVector());
	P.Object(FUSRuntime::Get().FindClass(TEXT("Engine.DamageType")));
	P.Call(Rules);
	++W->Stats.NetDamage;
	if (W->Stats.NetDamage <= 3)
	{
		UE_LOG(LogUScript, Log, TEXT("UScript: NetDamage(%d) on %s by %s: instigator health %d/%.0f pri %p/%p -> %d"), D, *VictimProxy->GetName(),
			InstProxy ? *InstProxy->GetName() : TEXT("None"), InstProxy ? USProps().Health.Get<int32>(InstProxy) : 0,
			InstProxy ? USProps().HealthMax.Get<float>(InstProxy) : 0.f, InstProxy ? USProps().PawnPRI.Get<FUSObject*>(InstProxy) : nullptr,
			USProps().PawnPRI.Get<FUSObject*>(VictimProxy), P.ReturnInt());
	}
	if (InstProxy)
	{
		const int32 Before = GetLinkHealth(W, InstProxy);
		W->Push(InstProxy);
		if (USProps().Health.Get<int32>(InstProxy) != Before)
		{
			++W->Stats.HealthChangedByRules;
			if (W->Stats.HealthChangedByRules <= 3)
			{
				UE_LOG(LogUScript, Log, TEXT("UScript: GameRules.NetDamage(%d) changed the instigator's health %d -> %d"), D, Before, USProps().Health.Get<int32>(InstProxy));
			}
		}
	}
	return float(P.ReturnInt());
}

void ArenaUScriptHooks::Killed(AController* Killer, AController* Victim, AArenaCharacter* VictimPawn)
{
	FUSGameWorld* W = Victim ? FUSGameWorld::Find(Victim->GetWorld()) : nullptr;
	if (!W)
	{
		return;
	}
	FScriptTimer T(W);
	FUSObject* K = Killer ? W->ProxyForController(Killer) : nullptr;
	FUSObject* V = W->ProxyForController(Victim);
	if (K)
	{
		W->Pull(K);
		W->Pull(USProps().ControllerPRI.Get<FUSObject*>(K));
	}
	W->Pull(USProps().ControllerPRI.Get<FUSObject*>(V));
	auto Call = [&](FUSObject* Target)
	{
		FUSFunction* F = Target ? USVM::FindFunction(Target, TEXT("ScoreKill")) : nullptr;
		if (F)
		{
			FUSParms P(F);
			P.Object(K).Object(V);
			P.Call(Target);
		}
	};
	Call(GameRulesOf(W));
	Call(BaseMutatorOf(W));
	++W->Stats.ScoreKill;
	if (K)
	{
		W->Push(USProps().ControllerPRI.Get<FUSObject*>(K));
	}
	W->Push(USProps().ControllerPRI.Get<FUSObject*>(V));
}

bool ArenaUScriptHooks::IsActive(const UWorld* World)
{
	return FUSGameWorld::Find(World) != nullptr;
}

// =============================================================================================
// Map script actors
// =============================================================================================

namespace
{
	/** Packages whose actor classes are UT2004's own (handled natively or not needed). */
	bool IsStockPackage(FName Pkg)
	{
		static const TSet<FName> Stock = { TEXT("Core"), TEXT("Engine"), TEXT("Editor"), TEXT("UnrealEd"), TEXT("Fire"), TEXT("IpDrv"),
			TEXT("UWeb"), TEXT("GamePlay"), TEXT("UnrealGame"), TEXT("XGame"), TEXT("XGame_rc"), TEXT("XEffects"), TEXT("XWeapons"),
			TEXT("XWeapons_rc"), TEXT("XPickups"), TEXT("XPickups_rc"), TEXT("XInterface"), TEXT("XAdmin"), TEXT("XWebAdmin"),
			TEXT("XVoting"), TEXT("GUI2K4"), TEXT("Onslaught"), TEXT("OnslaughtFull"), TEXT("OnslaughtBP"), TEXT("UT2k4Assault"),
			TEXT("UT2k4AssaultFull"), TEXT("Vehicles"), TEXT("BonusPack"), TEXT("SkaarjPack"), TEXT("SkaarjPack_rc"), TEXT("UTClassic"),
			TEXT("StreamlineFX"), TEXT("UTV2004c"), TEXT("UTV2004s"), TEXT("AssaultBP") };
		return Stock.Contains(Pkg);
	}

	/** UE2 damage type for one of our weapons / projectiles. */
	FUSClass* DamageTypeFor(AActor* Causer)
	{
		FString Name = TEXT("Engine.DamageType");
		const bool bProjectile = Causer && !Causer->IsA<AArenaWeapon>();
		AActor* WeaponActor = Causer;
		for (int32 Guard = 0; WeaponActor && !WeaponActor->IsA<AArenaWeapon>() && Guard < 4; ++Guard)
		{
			WeaponActor = WeaponActor->GetOwner();
		}
		if (WeaponActor && WeaponActor->IsA<AArenaWeapon>())
		{
			UClass* C = WeaponActor->GetClass();
			struct FMap { UClass* (*W)(); const TCHAR* Hit; const TCHAR* Proj; };
			static const FMap Map[] = {
				{ [] { return AWeap_PulseRifle::StaticClass(); }, TEXT("XWeapons.DamTypeShockBeam"), TEXT("XWeapons.DamTypeShockBall") },
				{ [] { return AWeap_InstaRifle::StaticClass(); }, TEXT("XWeapons.DamTypeSuperShockBeam"), TEXT("XWeapons.DamTypeSuperShockBeam") },
				{ [] { return AWeap_MarksmanRifle::StaticClass(); }, TEXT("UTClassic.DamTypeClassicSniper"), TEXT("UTClassic.DamTypeClassicSniper") },
				{ [] { return AWeap_RailRifle::StaticClass(); }, TEXT("XWeapons.DamTypeSniperShot"), TEXT("XWeapons.DamTypeSniperShot") },
				{ [] { return AWeap_Carbine::StaticClass(); }, TEXT("XWeapons.DamTypeAssaultBullet"), TEXT("XWeapons.DamTypeAssaultGrenade") },
				{ [] { return AWeap_RotaryGun::StaticClass(); }, TEXT("XWeapons.DamTypeMinigunBullet"), TEXT("XWeapons.DamTypeMinigunBullet") },
				{ [] { return AWeap_Gauntlet::StaticClass(); }, TEXT("XWeapons.DamTypeShieldImpact"), TEXT("XWeapons.DamTypeShieldImpact") },
				{ [] { return AWeap_ArcLinker::StaticClass(); }, TEXT("XWeapons.DamTypeLinkShaft"), TEXT("XWeapons.DamTypeLinkPlasma") },
				{ [] { return AWeap_RocketLauncher::StaticClass(); }, TEXT("XWeapons.DamTypeRocket"), TEXT("XWeapons.DamTypeRocket") },
				{ [] { return AWeap_ShardCannon::StaticClass(); }, TEXT("XWeapons.DamTypeFlakChunk"), TEXT("XWeapons.DamTypeFlakShell") },
				{ [] { return AWeap_GooLauncher::StaticClass(); }, TEXT("XWeapons.DamTypeBioGlob"), TEXT("XWeapons.DamTypeBioGlob") },
				{ [] { return AWeap_WarheadLauncher::StaticClass(); }, TEXT("XWeapons.DamTypeRedeemer"), TEXT("XWeapons.DamTypeRedeemer") },
				{ [] { return AWeap_OrbitalDesignator::StaticClass(); }, TEXT("XWeapons.DamTypeIonBlast"), TEXT("XWeapons.DamTypeIonBlast") },
				{ [] { return AWeap_SeekerLauncher::StaticClass(); }, TEXT("Onslaught.DamTypeONSAVRiLRocket"), TEXT("Onslaught.DamTypeONSAVRiLRocket") },
				{ [] { return AWeap_StickyLauncher::StaticClass(); }, TEXT("Onslaught.DamTypeONSGrenade"), TEXT("Onslaught.DamTypeONSGrenade") },
				{ [] { return AWeap_CrawlerLayer::StaticClass(); }, TEXT("Onslaught.DamTypeONSMine"), TEXT("Onslaught.DamTypeONSMine") },
				{ [] { return AWeap_Translocator::StaticClass(); }, TEXT("XWeapons.DamTypeTeleFrag"), TEXT("XWeapons.DamTypeTeleFrag") } };
			for (const FMap& M : Map)
			{
				if (C->IsChildOf(M.W()))
				{
					Name = bProjectile ? M.Proj : M.Hit;
					break;
				}
			}
		}
		FUSClass* DT = FUSRuntime::Get().FindClass(Name);
		return DT ? DT : FUSRuntime::Get().FindClass(TEXT("Engine.DamageType"));
	}

	AActor* GameActorOf(FUSGameWorld* W, FUSObject* O)
	{
		return O ? W->GetLinkedActor(O) : nullptr;
	}
}

FUSObject* FUSGameWorld::ObjectForActor(AActor* A) const
{
	if (!A)
	{
		return nullptr;
	}
	if (AArenaScriptActor* Body = Cast<AArenaScriptActor>(A))
	{
		return static_cast<FUSObject*>(Body->ScriptObject);
	}
	FUSObject* const* P = Proxies.Find(A);
	return P ? *P : nullptr;
}

int32 FUSGameWorld::SpawnMapScriptActors(const FString& InMapName)
{
	FUSRuntime& RT = FUSRuntime::Get();
	FUSLinker* L = RT.LoadPackage(FName(*InMapName));
	UWorld* UW = World.Get();
	if (!L || !UW || !RT.ActorClass)
	{
		return 0;
	}
	FUSEngineProps& P = USProps();
	// the map's LevelInfo is our Level
	for (int32 Ei = 0; Ei < L->NumExports(); ++Ei)
	{
		FUSClass* C = L->GetExportClass(Ei);
		if (C && C->Name == TEXT("LevelInfo"))
		{
			L->SetExportObject(Ei, Level);
		}
	}
	struct FNew { int32 Ei; FUSObject* Obj; };
	TArray<FNew> Created;
	TSet<FUSClass*> Skipped;
	for (int32 Ei = 0; Ei < L->NumExports(); ++Ei)
	{
		FUSClass* C = L->GetExportClass(Ei);
		if (!C || !C->EnsureLoaded() || !C->IsChildOf(RT.ActorClass) || IsStockPackage(C->GetPackageName()))
		{
			continue;
		}
		FString Reason;
		if (USGetClassSupport(C, Reason) != EUSClassSupport::RunsInVM)
		{
			// the game keeps its stand-in for the stock base class (pickups, movers, emitters ...)
			if (!Skipped.Contains(C))
			{
				Skipped.Add(C);
				UE_LOG(LogUScript, Log, TEXT("UScript: %s: %s"), *InMapName, *Reason);
			}
			continue;
		}
		FUSObject* A = ConstructObject(C, L->PackageObject, FName(*L->GetExportName(Ei)));
		if (!A)
		{
			continue;
		}
		L->SetExportObject(Ei, A);
		Created.Add({ Ei, A });
	}
	for (FNew& N : Created)
	{
		FUSObject* A = N.Obj;
		L->LoadInstanceProperties(N.Ei, A);
		P.Level.Set<FUSObject*>(A, Level);
		P.XLevel.Set<FUSObject*>(A, P.XLevel.Get<FUSObject*>(Level));
		P.Role.Set<uint8>(A, 4);
		if (DefaultPhysicsVolume)
		{
			P.SetInitialVolume(A, DefaultPhysicsVolume);
		}
		// the world module may have spawned a native stand-in for the base class: the script version replaces it
		if (AActor* Native = ArenaUE2World::FindActorByName(UW, A->GetName()))
		{
			Native->Destroy();
		}
		const FUSVector Loc = P.Location.Get<FUSVector>(A);
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AArenaScriptActor* Body = UW->SpawnActor<AArenaScriptActor>(AArenaScriptActor::StaticClass(), USUnits::FromUE2(Loc), FRotator::ZeroRotator, SP);
		if (Body)
		{
			bool bCollide = false;
			if (FUSProperty* CP = A->FindProperty(TEXT("bCollideActors")))
			{
				bCollide = *reinterpret_cast<uint32*>(A->Data + CP->Offset) != 0;
			}
			const float R = P.CollisionRadius.Get<float>(A) * ArenaUE2World::Scale;
			const float H = P.CollisionHeight.Get<float>(A) * ArenaUE2World::Scale;
			Body->SetupScript(P.Tag.Get<FName>(A), P.Event.Get<FName>(A), R, H, bCollide, true);
			// a script pickup replaces the stock-equivalent pickup the level builder placed for it
			if (A->IsA(FName(TEXT("Pickup"))))
			{
				for (TActorIterator<AArenaPickup> It(UW); It; ++It)
				{
					if (FVector::Dist(It->GetActorLocation(), Body->GetActorLocation()) < 120.f)
					{
						It->Destroy();
						break;
					}
				}
			}
			Body->ScriptObject = A;
			FUSActorLink* Link = new FUSActorLink();
			Link->Kind = FUSActorLink::EKind::ScriptActor;
			Link->Actor = Body;
			Link->bRunsScript = true;
			Link->LastLocation = Loc;
			Links.Add(A, Link);
			A->Link = Link;
			Proxies.Add(Body, A);
			ArenaUScriptHooks::ShowScriptActor(*Body);
		}
	}
	// UE2 level start: PreBeginPlay / BeginPlay / PostBeginPlay / SetInitialState for every placed actor
	for (FNew& N : Created)
	{
		if (!N.Obj->IsPendingKill())
		{
			BeginPlayEvents(N.Obj);
			P.bScriptInitialized.Set<uint32>(N.Obj, 1u);
		}
	}
	if (Created.Num())
	{
		TMap<FString, int32> ByClass;
		for (FNew& N : Created)
		{
			ByClass.FindOrAdd(N.Obj->Class->GetName())++;
		}
		FString List;
		for (const TPair<FString, int32>& KV : ByClass)
		{
			List += FString::Printf(TEXT("%s x%d "), *KV.Key, KV.Value);
		}
		UE_LOG(LogUScript, Log, TEXT("UScript: %s: %d map script actors [%s]"), *InMapName, Created.Num(), *List.TrimEnd());
	}
	return Created.Num();
}

void ArenaUScriptHooks::ScriptActorEvent(AActor* Body, AActor* Other, APawn* EventInstigator, int32 Kind)
{
	FUSGameWorld* W = Body ? FUSGameWorld::Find(Body->GetWorld()) : nullptr;
	FUSObject* Self = W ? W->ObjectForActor(Body) : nullptr;
	if (!Self || Self->IsPendingKill())
	{
		return;
	}
	FScriptTimer T(W);
	W->PullAll();
	FUSObject* OtherObj = W->ObjectForActor(Other);
	if (!OtherObj && Other && Other->IsA<APawn>())
	{
		OtherObj = W->ProxyForPawn(Cast<APawn>(Other));
	}
	FUSObject* InstObj = EventInstigator ? W->ProxyForPawn(EventInstigator) : nullptr;
	static const TCHAR* Names[] = { TEXT("Trigger"), TEXT("UnTrigger"), TEXT("Touch"), TEXT("UnTouch") };
	FUSFunction* F = USVM::FindFunction(Self, Names[FMath::Clamp(Kind, 0, 3)]);
	if (F)
	{
		FUSParms P(F);
		P.Object(OtherObj);
		if (Kind < 2)
		{
			P.Object(InstObj);
		}
		P.Call(Self);
	}
	W->PushAll();
}

void ArenaUScriptHooks::ShowScriptActor(AArenaScriptActor& Body)
{
	FUSGameWorld* W = FUSGameWorld::Find(Body.GetWorld());
	FUSObject* Self = W ? W->ObjectForActor(&Body) : nullptr;
	if (!Self || Self->IsPendingKill())
	{
		return;
	}
	const FUSEngineProps& P = USProps();
	constexpr uint8 Animated = 2, Static = 8; // (EDrawType)
	const uint8 DrawType = USValues::Read<uint8>(Self, TEXT("DrawType"));
	AArenaScriptActor::FShown Now;
	Now.bAnimated = DrawType == Animated;
	if (DrawType == Animated || DrawType == Static)
	{
		const FUSObject* Mesh = USValues::Read<FUSObject*>(Self, DrawType == Animated ? TEXT("Mesh") : TEXT("StaticMesh"));
		Now.Mesh = Mesh ? Mesh->GetPathName() : FString();
	}
	if (!Now.Mesh.IsEmpty())
	{
		Now.Skins = FUE2NetScriptVisuals::GetSkins(Self);
		const FVector Scale = USValues::Read<FUSVector>(Self, TEXT("DrawScale3D"), FUSVector(1.f, 1.f, 1.f)).ToFVector() * P.DrawScale.Get<float>(Self, 1.f);
		Now.Place = AArenaMapPart::MeshPlace(Body.GetActorLocation(), USUnits::FromUE2(P.Rotation.Get<FUSRotator>(Self)), FVector::ZeroVector, Scale,
			USValues::Read<FUSVector>(Self, TEXT("PrePivot")).ToFVector());
		Body.Look = FUE2NetScriptVisuals::GetLook(Self);
	}
	Body.SetScriptHidden(P.bHidden.Get<uint32>(Self) != 0);
	Body.Show(Now);

	USkeletalMeshComponent* const Mesh = Body.GetAnimated();
	if (!Mesh)
	{
		return;
	}
	ArenaRuntimeSkeletal::CoverPose(*Mesh);
	TArray<const FArenaAnimNotify*> Events;
	const bool bEnds = Body.Anim.Show(*Mesh, *Self, Body.AnimPrefix, [&Events](const FArenaAnimNotify& Event) { Events.Add(&Event); });
	if (Events.Num() > 0 || bEnds)
	{
		FScriptTimer T(W);
		W->PullAll();
		for (const FArenaAnimNotify* Event : Events)
		{
			USActors::AnimEvent(Self, *Event);
		}
		if (bEnds && !Self->IsPendingKill())
		{
			USActors::AnimEnd(Self);
		}
		W->PushAll();
	}
}

void ArenaUScriptHooks::ScriptActorDamage(AActor* Body, float Damage, AController* EventInstigator, AActor* DamageCauser)
{
	FUSGameWorld* W = Body ? FUSGameWorld::Find(Body->GetWorld()) : nullptr;
	FUSObject* Self = W ? W->ObjectForActor(Body) : nullptr;
	if (!Self || Self->IsPendingKill())
	{
		return;
	}
	FScriptTimer T(W);
	FUSObject* Inst = (EventInstigator && EventInstigator->GetPawn()) ? W->ProxyForPawn(EventInstigator->GetPawn()) : nullptr;
	if (FUSFunction* F = USVM::FindFunction(Self, TEXT("TakeDamage")))
	{
		FUSParms P(F);
		P.Int(FMath::RoundToInt(Damage)).Object(Inst).Vector(USProps().Location.Get<FUSVector>(Self)).Vector(FUSVector());
		P.Object(DamageTypeFor(DamageCauser));
		P.Call(Self);
		UE_LOG(LogUScript, Log, TEXT("UScript: %s.TakeDamage(%d, %s)"), *Self->GetName(), FMath::RoundToInt(Damage), DamageCauser ? *DamageCauser->GetName() : TEXT("None"));
	}
	W->PushAll();
}

// ---------------------------------------------------------------------------------------------
// Natives of the bridge, and what stands for script functions in our own games (registered like
// natives; the loader keeps both: FUSFunction::InOwnGames)
// ---------------------------------------------------------------------------------------------

namespace USBridgeOverrides
{
	FUSGameWorld* GWOf(FUSObject* O)
	{
		return (O && O->World) ? O->World->AsGameWorld() : nullptr;
	}

	void EventImpl(FUSObject* Self, FUSFrame& Stack, bool bTrigger)
	{
		USP_GET_NAME(EventName);
		USP_GET_OBJECT(Other);
		USP_GET_OBJECT(Instigator);
		USP_FINISH;
		if (!Self || !Self->World || EventName == NAME_None)
		{
			return;
		}
		FUSGameWorld* W = GWOf(Self);
		if (!W)
		{
			Self->World->SendEvent(Self, EventName, Other, Instigator, bTrigger);
			return;
		}
		UE_LOG(LogUScript, Log, TEXT("UScript: %s %s event '%s'"), *Self->GetName(), bTrigger ? TEXT("triggers") : TEXT("untriggers"), *EventName.ToString());
		// VM actors without a game body (mutators, rules ...) with that Tag
		for (FUSObject* A : W->GetActors())
		{
			if (!A->Link && A != Self && USProps().Tag.Get<FName>(A) == EventName)
			{
				if (FUSFunction* F = USVM::FindFunction(A, bTrigger ? TEXT("Trigger") : TEXT("UnTrigger")))
				{
					FUSParms P(F);
					P.Object(Other).Object(Instigator);
					P.Call(A);
				}
			}
		}
		// the game's event system: native world actors and map script actors (through their bodies)
		UWorld* UW = W->GetUWorld();
		if (UArenaEventSubsystem* Events = UW ? UArenaEventSubsystem::Get(UW) : nullptr)
		{
			AActor* OtherActor = GameActorOf(W, Other);
			APawn* InstPawn = Cast<APawn>(GameActorOf(W, Instigator));
			if (bTrigger)
			{
				Events->TriggerEvent(EventName, OtherActor, InstPawn);
			}
			else
			{
				Events->UntriggerEvent(EventName, OtherActor, InstPawn);
			}
		}
	}
	US_NATIVE(TriggerEvent) { EventImpl(Self, Stack, true); }
	US_NATIVE(UntriggerEvent) { EventImpl(Self, Stack, false); }

	/** What an argument of a message stands for in our game. */
	ArenaMessages::FValue ToValue(const FUSGameWorld& W, FUSObject* O)
	{
		using ArenaMessages::FValue;
		static const FName Info(TEXT("TeamInfo"));
		return !O ? FValue() : (O->Flags & USF_Field) || !O->World ? FValue::Asset(O->GetPathName())
			: O->IsA(Info) ? FValue::Team(USValues::Read<int32>(O, TEXT("TeamIndex"), 0)) : FValue::Actor(W.GetLinkedActor(O));
	}

	/** Hands the call to UT2004's HUD of the player (all: null), and to those who have joined. False: that HUD isn't there. */
	bool Forward(FUSGameWorld* W, FUSObject* ControllerProxy, const TCHAR* Function, TArray<ArenaMessages::FValue> Values)
	{
		const UWorld* const World = W ? W->GetUWorld() : nullptr;
		if (!ArenaMessages::IsUsed(World))
		{
			return false;
		}
		ArenaMessages::Call(World, ControllerProxy ? ArenaMessages::FTo::One(Cast<AController>(W->GetLinkedActor(ControllerProxy))) : ArenaMessages::FTo(), Function, Values);
		return true;
	}

	void ShowTo(FUSGameWorld* W, FUSObject* ControllerProxy, const FString& Text)
	{
		if (Text.IsEmpty() || !W)
		{
			return;
		}
		if (ControllerProxy)
		{
			if (AArenaPlayerController* PC = Cast<AArenaPlayerController>(W->GetLinkedActor(ControllerProxy)))
			{
				PC->AddCenterMessage(Text, FLinearColor::White, 3.f);
			}
			return;
		}
		if (AArenaGameMode* GM = W->GetGameMode())
		{
			GM->BroadcastCenterMessage(Text, FLinearColor::White, 3.f);
		}
	}

	US_NATIVE(ClientMessage)
	{
		USP_GET_STR(S);
		USP_GET_NAME_OPTX(Type, NAME_None);
		USP_GET_FLOAT_OPTX(Life, 0.f);
		USP_FINISH;
		using ArenaMessages::FValue;
		if (!Forward(GWOf(Self), Self, TEXT("ClientMessage"), { FValue::Text(S), FValue::Name(Type) }))
		{
			ShowTo(GWOf(Self), Self, S);
		}
	}

	/** PlayerController.ResetInput: UE2 clears the PlayerInput buttons and axes; ours is releasing the pressed keys. */
	US_NATIVE(ResetInput)
	{
		USP_FINISH;
		FUSGameWorld* W = GWOf(Self);
		if (APlayerController* PC = W ? Cast<APlayerController>(W->GetLinkedActor(Self)) : nullptr)
		{
			PC->FlushPressedKeys();
		}
	}

	/** PlayerController.ReceiveLocalizedMessage for one or for all. */
	bool ForwardLocalized(FUSGameWorld* W, FUSObject* ControllerProxy, FUSObject* MessageClass, int32 Switch, FUSObject* PRI1, FUSObject* PRI2, FUSObject* Opt)
	{
		using ArenaMessages::FValue;
		return W && MessageClass && Forward(W, ControllerProxy, TEXT("ReceiveLocalizedMessage"),
			{ FValue::Asset(MessageClass->GetPathName()), FValue::Int(Switch), ToValue(*W, PRI1), ToValue(*W, PRI2), ToValue(*W, Opt) });
	}

	FString LocalMessageString(FUSObject* MessageClass, int32 Switch, FUSObject* PRI1, FUSObject* PRI2, FUSObject* Opt)
	{
		FUSClass* C = (MessageClass && (MessageClass->Flags & USF_Field)) ? static_cast<FUSClass*>(MessageClass) : nullptr;
		FUSObject* DO = C ? C->GetDefaultObject() : nullptr;
		FUSFunction* F = DO ? USVM::FindFunction(DO, TEXT("GetString")) : nullptr;
		if (!F)
		{
			return FString();
		}
		FUSParms P(F);
		P.Int(Switch).Object(PRI1).Object(PRI2).Object(Opt);
		P.Call(DO);
		return P.ReturnStr();
	}

	US_NATIVE(ReceiveLocalizedMessage)
	{
		USP_GET_OBJECT(MessageClass);
		USP_GET_INT_OPTX(Switch, 0);
		USP_GET_OBJECT_OPTX(PRI1, nullptr);
		USP_GET_OBJECT_OPTX(PRI2, nullptr);
		USP_GET_OBJECT_OPTX(Opt, nullptr);
		USP_FINISH;
		if (!ForwardLocalized(GWOf(Self), Self, MessageClass, Switch, PRI1, PRI2, Opt))
		{
			ShowTo(GWOf(Self), Self, LocalMessageString(MessageClass, Switch, PRI1, PRI2, Opt));
		}
	}

	US_NATIVE(GetLocalPlayerController)
	{
		USP_FINISH;
		FUSGameWorld* W = GWOf(Self);
		if (!W)
		{
			US_RESULT(FUSObject*) = (Self && Self->World) ? Self->World->GetLocalPlayerController() : nullptr;
			return;
		}
		UWorld* UW = W->GetUWorld();
		APlayerController* PC = UW ? UW->GetFirstPlayerController() : nullptr;
		US_RESULT(FUSObject*) = PC ? W->ProxyForController(PC) : nullptr;
	}

	US_NATIVE(Broadcast)
	{
		USP_GET_OBJECT(Sender);
		USP_GET_STR(Msg);
		USP_GET_NAME_OPTX(Type, NAME_None);
		USP_FINISH;
		// (BroadcastHandler.Broadcast: in the name of the pawn or the controller it comes from)
		using ArenaMessages::FValue;
		FUSGameWorld* const W = GWOf(Self);
		const AActor* const From = W && Sender ? W->GetLinkedActor(Sender) : nullptr;
		const AController* const Player = Cast<AController>(From);
		const APawn* const Pawn = Cast<APawn>(From);
		const APlayerState* const Info = Player ? Player->PlayerState.Get() : Pawn ? Pawn->GetPlayerState() : nullptr;
		if (!Forward(W, nullptr, TEXT("TeamMessage"), { FValue::Actor(Info), FValue::Text(Msg), FValue::Name(Type) }))
		{
			ShowTo(W, nullptr, Msg);
		}
	}

	US_NATIVE(BroadcastLocalized)
	{
		USP_GET_OBJECT(Sender);
		USP_GET_OBJECT(MessageClass);
		USP_GET_INT_OPTX(Switch, 0);
		USP_GET_OBJECT_OPTX(PRI1, nullptr);
		USP_GET_OBJECT_OPTX(PRI2, nullptr);
		USP_GET_OBJECT_OPTX(Opt, nullptr);
		USP_FINISH;
		if (!ForwardLocalized(GWOf(Self), nullptr, MessageClass, Switch, PRI1, PRI2, Opt))
		{
			ShowTo(GWOf(Self), nullptr, LocalMessageString(MessageClass, Switch, PRI1, PRI2, Opt));
		}
	}
}

void USRegisterBridgeOverrides()
{
	using namespace USBridgeOverrides;
	static const FUSNativeEntry Entries[] = {
		{ TEXT("Actor"), TEXT("TriggerEvent"), &TriggerEvent }, { TEXT("Actor"), TEXT("UntriggerEvent"), &UntriggerEvent },
		{ TEXT("PlayerController"), TEXT("ClientMessage"), &ClientMessage },
		{ TEXT("PlayerController"), TEXT("ReceiveLocalizedMessage"), &ReceiveLocalizedMessage },
		{ TEXT("PlayerController"), TEXT("ResetInput"), &ResetInput },
		{ TEXT("LevelInfo"), TEXT("GetLocalPlayerController"), &GetLocalPlayerController },
		{ TEXT("GameInfo"), TEXT("Broadcast"), &Broadcast }, { TEXT("GameInfo"), TEXT("BroadcastLocalized"), &BroadcastLocalized },
	};
	USNatives::Register(Entries, UE_ARRAY_COUNT(Entries));
}

void USShootTest(FUSGameWorld* W)
{
	UWorld* UW = W->GetUWorld();
	APlayerController* PC = UW ? UW->GetFirstPlayerController() : nullptr;
	FUSObject* Inst = (PC && PC->GetPawn()) ? W->ProxyForPawn(PC->GetPawn()) : nullptr;
	FUSClass* DT = FUSRuntime::Get().FindClass(TEXT("XWeapons.DamTypeShockBeam"));
	int32 N = 0;
	for (FUSObject* A : W->GetActors())
	{
		FUSActorLink* L = W->GetLink(A);
		if (!L || L->Kind != FUSActorLink::EKind::ScriptActor)
		{
			continue;
		}
		if (FUSFunction* F = USVM::FindFunction(A, TEXT("TakeDamage")))
		{
			FUSParms P(F);
			P.Int(45).Object(Inst).Vector(USProps().Location.Get<FUSVector>(A)).Vector(FUSVector());
			P.Object(DT);
			P.Call(A);
			++N;
		}
	}
	W->PushAll();
	UE_LOG(LogUScript, Log, TEXT("UScript: shoot test hit %d script actors with DamTypeShockBeam (instigator %s)"), N, Inst ? *Inst->GetName() : TEXT("None"));
	// touch test: the player (at 50 health, no shield) touches every script pickup
	AArenaCharacter* Ch = PC ? Cast<AArenaCharacter>(PC->GetPawn()) : nullptr;
	if (!Ch || !Inst)
	{
		return;
	}
	for (FUSObject* A : W->GetActors())
	{
		FUSActorLink* L = W->GetLink(A);
		if (!L || L->Kind != FUSActorLink::EKind::ScriptActor || !A->IsA(FName(TEXT("Pickup"))))
		{
			continue;
		}
		Ch->Health = 50.f;
		Ch->Shield = 0.f;
		W->Pull(Inst);
		USProps().Location.Set<FUSVector>(Inst, USProps().Location.Get<FUSVector>(A)); // as if standing on it
		if (FUSFunction* F = USVM::FindFunction(A, TEXT("Touch")))
		{
			FUSParms P(F);
			P.Object(Inst);
			P.Call(A);
		}
		W->PushAll();
		const FName State = A->StateFrame && A->StateFrame->StateNode ? A->StateFrame->StateNode->Name : NAME_None;
		UE_LOG(LogUScript, Log, TEXT("UScript: touch test %s (%s): health 50 -> %.0f, shield 0 -> %.0f, state now %s, hidden %d"), *A->GetName(),
			*A->Class->GetName(), Ch->Health, Ch->Shield, *State.ToString(), USProps().bHidden.Get<uint32>(A));
	}
}

#endif // OPENUT2K4_USCRIPT_ENABLED
