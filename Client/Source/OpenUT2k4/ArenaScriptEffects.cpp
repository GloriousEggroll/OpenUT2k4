#include "ArenaScriptEffects.h"

#include "ArenaAS_Turret.h"
#include "ArenaArtVehicles.h"
#include "ArenaEmitters.h"
#include "ArenaCharacter.h"
#include "ArenaCharacterMovement.h"
#include "ArenaHits.h"
#include "ArenaINV_Monster.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaPlaceView.h"
#include "ArenaRagdoll.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaSounds.h"
#include "ArenaSPData.h"
#include "ArenaUE2Looks.h"
#include "ArenaUE2World.h"
#include "ArenaUserSettings.h"
#include "ArenaWeaponActors.h"
#include "ArenaVehicleDrive.h"
#include "ArenaWorldZones.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/HitResult.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Net/UE2NetActors.h"
#include "Net/UE2NetScriptMovement.h"
#include "Net/UE2NetScriptVisuals.h"
#include "Net/UE2ServerWorld.h"
#include "UScript/ArenaUScript.h"
#include "UScript/UScriptBridge.h"
#include "UScript/UScriptCore.h"
#include "UScript/UScriptPresentation.h"
#include "UScript/UScriptRuntime.h"
#include "UScript/UScriptWorld.h"
#include "OpenUT2k4.h"

namespace ArenaScriptEffectsLocal
{
	TAutoConsoleVariable<int32> CVarEnabled(TEXT("arena.ScriptEffects"), 1, TEXT("Hit effects by UT2004's own script code (0: ours)."));

	// ENetMode, ENetRole, EPhysics
	constexpr uint8 UE2_NM_Standalone = 0, UE2_NM_ListenServer = 2, UE2_NM_Client = 3;
	constexpr uint8 UE2_ROLE_SimulatedProxy = 2, UE2_ROLE_Authority = 4;
	constexpr uint8 UE2_PHYS_None = 0;
	constexpr uint8 UE2_PHYS_KarmaRagDoll = 14;

	/** So many script errors, and a class is not run any more. */
	constexpr int32 MaxErrors = 3;

	using USValues::Put;
	using USValues::PutText;
	using USValues::Read;
}

using namespace ArenaScriptEffectsLocal;

/** What shows a pawn or a vehicle. A vehicle is for UT2004 where that is. */
static USceneComponent* GetBodyOf(const AActor& Pawn)
{
	if (const ACharacter* Character = Cast<ACharacter>(&Pawn))
	{
		return Character->GetMesh();
	}
	if (const AArenaONS_VehicleWreck* Wreck = Cast<AArenaONS_VehicleWreck>(&Pawn))
	{
		return Wreck->Mesh;
	}
	const UMeshComponent* Body = ArenaUE2Looks::VehicleBodyOf(Pawn);
	return Body ? const_cast<UMeshComponent*>(Body) : Pawn.GetRootComponent();
}
/** The script world of the effects. */
class UArenaScriptEffects::FScripts : public FUSWorld
{
public:
	explicit FScripts(UWorld& InWorld) : World(&InWorld), Visuals(&InWorld)
	{
		bMakeNames = false; // (names stay in the name table for good)
		Visuals.StandsFor = [this](FUSObject* O)
		{
			// (a turret, and what it has made of itself: its base, its swivel)
			FUSObject* Owner = USProps().Owner.Get<FUSObject*>(O);
			return const_cast<AActor*>(Turrets.Contains(O) ? GetNative(O) : Turrets.Contains(Owner) ? GetNative(Owner) : nullptr);
		};
	}

	/** Makes the level and the player's controller. False: there are no script packages. */
	bool Init()
	{
		if (!ArenaUScript::EnsureRuntime())
		{
			return false;
		}
		USProps().Resolve();
		const FUSEngineProps& P = USProps();
		FUSRuntime& RT = FUSRuntime::Get();
		FUSObject* Package = RT.GetTransientPackage();
		XLevel = ConstructObject(RT.FindClass(TEXT("Engine.Level")), Package, TEXT("MyLevel"));
		Level = ConstructObject(RT.FindClass(TEXT("Engine.LevelInfo")), Package, TEXT("LevelInfo0"));
		Volume = ConstructObject(RT.FindClass(TEXT("Engine.DefaultPhysicsVolume")), Package, TEXT("DefaultPhysicsVolume0"));
		Player = ConstructObject(RT.FindClass(TEXT("Engine.PlayerController")), Package, TEXT("PlayerController0"));
		if (!XLevel || !Level || !Volume || !Player)
		{
			return false;
		}
		for (FUSObject* O : { Level, Volume, Player })
		{
			P.Level.Set<FUSObject*>(O, Level);
			P.XLevel.Set<FUSObject*>(O, XLevel);
			P.SetInitialVolume(O, Volume);
		}
		bOnline = ArenaUE2World::IsUE2NetWorld(World.Get());
		P.NetMode.Set<uint8>(Level, bOnline ? UE2_NM_Client : World->GetNetMode() == NM_Standalone ? UE2_NM_Standalone : UE2_NM_ListenServer);
		P.TimeDilation.Set<float>(Level, 1.1f);
		P.bBegunPlay.Set<uint32>(Level, 1u);
		// the volumes of the map whose kind matters to an effect (they are found by their names: FUSEngineProps::PhysicsVolumeAt)
		for (TActorIterator<AArenaPhysicsVolume> It(World.Get()); It; ++It)
		{
			if (It->UE2Name.IsEmpty() || (!It->bWaterVolume && !It->bNoDecals))
			{
				continue;
			}
			if (FUSObject* Own = ConstructObject(RT.FindClass(It->bWaterVolume ? TEXT("Engine.WaterVolume") : TEXT("Engine.PhysicsVolume")), Package, FName(*It->UE2Name)))
			{
				P.Level.Set<FUSObject*>(Own, Level);
				P.XLevel.Set<FUSObject*>(Own, XLevel);
				P.SetInitialVolume(Own, Own);
				Put<uint32>(Own, TEXT("bWaterVolume"), It->bWaterVolume ? 1u : 0u);
				Put<uint32>(Own, TEXT("bNoDecals"), It->bNoDecals ? 1u : 0u);
			}
		}
		return true;
	}

	// ---- FUSWorld ----
	virtual FUSObject* GetLocalPlayerController() override { return Player; }
	virtual UWorld* GetPresentationWorld() override { return World.Get(); }
	virtual bool GetPresentationLocation(FUSObject* Actor, FVector& OutLocation) override
	{
		const AActor* Native = GetNative(Actor);
		OutLocation = Native ? Native->GetActorLocation() : OutLocation;
		return Native != nullptr;
	}
	virtual const AActor* GetPresentationActor(FUSObject* Actor) override
	{
		const FGunBody* Gun = Guns.Find(Actor);
		return Gun ? (Gun->Body.IsValid() ? Gun->Body->GetOwner() : nullptr) : GetNative(Actor);
	}
	virtual FUSObject* GetHitActor(const AActor* Native) override
	{
		if (IsPawn(Native))
		{
			return GetPawn(Native);
		}
		Put<uint8>(Level, TEXT("SurfaceType"), uint8(ArenaHits::GetSurface(Native))); // (the level stands for all that is in it)
		return Level;
	}
	virtual bool GetPresentationBone(FUSObject* Actor, FName Bone, FTransform& OutTransform) override
	{
		if (Actor && Actor == HeldGun)
		{
			OutTransform = FTransform(Muzzle);
			return true;
		}
		const USceneComponent* Body = GetShownBody(Actor);
		if (!Body)
		{
			return false;
		}
		OutTransform = ArenaRuntimeSkeletal::GetBoneFrame(*Body, Bone);
		return true;
	}
	virtual bool GetPresentationBones(FUSObject* Actor, TArray<TPair<FName, FVector>>& OutBones) override
	{
		const USkeletalMeshComponent* Body = Cast<USkeletalMeshComponent>(GetShownBody(Actor));
		if (USkeletalMesh* Mesh = Body ? Body->GetSkeletalMeshAsset() : nullptr)
		{
			for (const USkeletalMeshSocket* Socket : Mesh->GetMeshOnlySocketList())
			{
				OutBones.Emplace(Socket->SocketName, Body->GetSocketLocation(Socket->SocketName));
			}
		}
		return OutBones.Num() > 0;
	}

	virtual void SetPresentationBoneScale(FUSObject* Actor, FName Bone, float Scale) override
	{
		USkeletalMeshComponent* Body = Scale == 0.f && Pawns.FindKey(Actor) ? Cast<USkeletalMeshComponent>(GetBody(Actor)) : nullptr;
		if (Body)
		{
			Torn.FindOrAdd(Actor).AddUnique(Bone);
			ArenaRagdoll::TearOff(*Body, Bone);
		}
	}

	virtual FUSObject* SpawnActor(FUSClass* Class, FUSObject* Owner, FName Tag, const FUSVector* Location, const FUSRotator* Rotation, FUSObject* Spawner) override
	{
		FActor Actor;
		Actor.Location = Location ? USUnits::FromUE2(*Location) : FVector::ZeroVector;
		FUSObject* O = MakeEffect(Class, Actor);
		if (!O)
		{
			return nullptr;
		}
		const FUSEngineProps& P = USProps();
		if (Rotation)
		{
			P.Rotation.Set<FUSRotator>(O, *Rotation);
		}
		P.SetActorOwner(O, Owner);
		P.Instigator.Set<FUSObject*>(O, Spawner ? P.Instigator.Get<FUSObject*>(Spawner) : nullptr);
		Begin(O);
		if (O->IsPendingKill())
		{
			return nullptr;
		}
		if (!Tag.IsNone())
		{
			P.Tag.Set<FName>(O, Tag);
		}
		return O;
	}

	virtual bool DestroyActor(FUSObject* Actor) override
	{
		const FUSEngineProps& P = USProps();
		if (!Actor || Actor->IsPendingKill() || Actor == Level || Actor == Player || Actor == Volume || (Actor != Closing && GetNative(Actor)))
		{
			return false;
		}
		// (what is a server's stays until the server says that it is gone)
		if (Actor != Closing && Held.FindKey(Actor) && P.Role.Get<uint8>(Actor) < UE2_ROLE_Authority && !Read<uint32>(Actor, TEXT("bNetTemporary"), 0u))
		{
			Refused = Actor;
			return false;
		}
		if (P.bPendingDelete.Get<uint32>(Actor))
		{
			return true;
		}
		P.bPendingDelete.Set<uint32>(Actor, 1u);
		USActors::CallEvent(Actor, TEXT("EndState"));
		USActors::CallEvent(Actor, TEXT("Destroyed"));
		P.NotifyOwner(Actor, TEXT("LostChild"));
		P.bDeleteMe.Set<uint32>(Actor, 1u);
		Remove(Actor);
		return true;
	}

	virtual void KillEmitter(FUSObject* Emitter) override
	{
		Put<uint32>(Emitter, TEXT("AutoDestroy"), 1u);
		USPresentation::AddCall(Emitter, { USPresentation::FEmitterCall::EKind::Kill });
	}

	// ---- effects ----
	bool RunProjectile(const FActor& Actor, EHappens What, const FVector& Normal, const AActor* Other, bool bGoesOn, int32& InOutHeld, FAfter* After)
	{
		FUSClass* Class = FindClass(Actor.Class);
		static const FName Projectile(TEXT("Projectile"));
		if (!Class || !Class->GetDefaultObject()->IsA(Projectile))
		{
			return false;
		}
		Refresh();
		FUSObject* O = Held.FindRef(InOutHeld);
		if (!O)
		{
			O = Make(Class, Actor);
			if (!O)
			{
				return false;
			}
			InOutHeld = ++LastHeld;
			Held.Add(InOutHeld, O);
			// (BioGlob: some of its functions are its state's)
			Guard(O, [O]() { USActors::CallEvent(O, TEXT("SetInitialState")); });
		}
		else
		{
			MoveTo(O, Actor.Location);
		}
		// (on a server's game its code does what a client's does, in a game of ours all of it; one that goes on would throw others)
		USProps().Role.Set<uint8>(O, bOnline || bGoesOn ? UE2_ROLE_SimulatedProxy : UE2_ROLE_Authority);
		const FUSState* Before = O->StateFrame ? O->StateFrame->StateNode : nullptr;
		FAfter Now;
		if (What == EHappens::Gone)
		{
			Destroy(O);
			Now.bEnds = Now.bGone = true;
		}
		else
		{
			Guard(O, [&]() { Now = Happen(*O, Actor, What, Normal, Other ? GetHitActor(Other) : nullptr, *Level); });
		}
		if (After)
		{
			*After = Now;
		}
		if (O->IsPendingKill())
		{
			InOutHeld = 0; // (Remove took it out of the list)
		}
		else if (!bGoesOn)
		{
			Held.Remove(InOutHeld);
			InOutHeld = 0;
			// (RedeemerProjectile: its state Dying goes on for a while)
			if (O->StateFrame && O->StateFrame->Code && O->StateFrame->StateNode != Before)
			{
				Actors.Add(O);
			}
			else
			{
				Remove(O);
			}
		}
		Settle();
		++NumRun;
		return true;
	}

	void Drop(int32& InOutHeld)
	{
		if (const FKept* Effect = Kept.Find(InOutHeld))
		{
			Destroy(Effect->Object);
			CleanupDestroyed();
		}
		else if (FUSObject* O = Held.FindRef(InOutHeld))
		{
			if (Guns.Contains(O))
			{
				Destroy(O); // (with what it wears)
			}
			else
			{
				for (FUSObject* Fixed : FixedTo(O))
				{
					Destroy(Fixed);
				}
				Remove(O);
			}
			CleanupDestroyed();
		}
		InOutHeld = 0;
	}

	TArray<FUSObject*> FixedTo(const FUSObject* O) const
	{
		return Actors.FilterByPredicate([O](FUSObject* Other) { return USProps().Base.Get<FUSObject*>(Other) == O; });
	}

	void MoveTo(FUSObject* O, const FVector& Location)
	{
		const FUSEngineProps& P = USProps();
		const FUSVector New = USUnits::ToUE2(Location), Way = New - P.Location.Get<FUSVector>(O);
		P.Location.Set<FUSVector>(O, New);
		for (FUSObject* Fixed : FixedTo(O))
		{
			P.Location.Set<FUSVector>(Fixed, P.Location.Get<FUSVector>(Fixed) + Way);
		}
	}

	FUSObject* FindHeld(int32 InHeld) const { return Held.FindRef(InHeld); }

	void SetValue(FUSObject* O, FName Property, const FString& Value)
	{
		PutText(O, Property, Value);
	}

	bool RunGun(const FGun& Gun, EFires What, int32& InOutHeld, const FVector& Normal, const AActor* Other)
	{
		static const FName Weapon(TEXT("ONSWeapon"));
		FUSClass* Class = Gun.Body ? FindClass(Gun.Class) : nullptr;
		if (!Class || !Class->GetDefaultObject()->IsA(Weapon))
		{
			return false;
		}
		FUSObject* O = Held.FindRef(InOutHeld);
		if (!O && What == EFires::Stop)
		{
			return true;
		}
		Refresh();
		const FUSEngineProps& P = USProps();
		if (!O)
		{
			FActor Actor;
			Actor.Location = Gun.Body->GetComponentLocation();
			Actor.Instigator = Gun.Vehicle;
			Actor.Values = Gun.Values;
			O = Make(Class, Actor);
			if (!O)
			{
				return false;
			}
			InOutHeld = ++LastHeld;
			Held.Add(InOutHeld, O);
			Guns.Add(O).Body = Gun.Body;
			// (it does what a client's does: with the game's own role it would shoot)
			P.Role.Set<uint8>(O, UE2_ROLE_SimulatedProxy);
			P.SetActorOwner(O, P.Instigator.Get<FUSObject*>(O));
			Aim(*O, Gun);
			Guard(O, [O]() { USActors::BeginPlay(O); });
		}
		Aim(*O, Gun);
		Put<uint8>(O, TEXT("Team"), uint8(FMath::Clamp(Gun.Team, 0, 255)));
		if (What == EFires::Hit)
		{
			Call(O, TEXT("SpawnHitEffects"), [&](FUSParms& Parms) { Parms.Object(GetHitActor(Other)).Vector(USUnits::ToUE2(Gun.Target)).Vector(FUSVector(Normal)); });
		}
		else if (What == EFires::Charge)
		{
			Call(O, TEXT("OwnerEffects"), nullptr);
			Put<FUSObject*>(O, TEXT("AmbientSound"), Read<FUSObject*>(O, TEXT("ChargeUpSound"), Read<FUSObject*>(O, TEXT("ChargingSound"), nullptr)));
		}
		else if (What == EFires::Charged)
		{
			Put<FUSObject*>(O, TEXT("AmbientSound"), Read<FUSObject*>(O, TEXT("ChargeLoop"), Read<FUSObject*>(O, TEXT("ChargedLoop"), nullptr)));
		}
		else if (What == EFires::Release)
		{
			Put<uint32>(O, TEXT("bHoldingFire"), 0u);
			Put<FUSObject*>(O, TEXT("AmbientSound"), nullptr);
			Call(O, TEXT("FlashMuzzleFlash"), nullptr);
			Call(O, TEXT("PlaySound"), [&](FUSParms& Parms)
			{
				Parms.Object(Read<FUSObject*>(O, TEXT("FireSoundClass"), nullptr)).Byte(0).Float(Read<float>(O, TEXT("FireSoundVolume"), 160.f) / 255.f).Bool(false)
					.Float(Read<float>(O, TEXT("FireSoundRadius"), 300.f)).Float(Gun.Pitch).Bool(false);
			});
		}
		else if (What == EFires::Stop)
		{
			Put<uint32>(O, TEXT("bHoldingFire"), 0u);
			Call(O, TEXT("ClientStopFire"), [](FUSParms& Parms) { Parms.Object(nullptr).Bool(false); });
			Put<FUSObject*>(O, TEXT("AmbientSound"), nullptr); // (CeaseFire)
		}
		else if (What != EFires::Ready)
		{
			const bool bAlt = What == EFires::AltShot;
			Put<uint32>(O, TEXT("bIsAltFire"), bAlt ? 1u : 0u);
			Put<FUSVector>(O, TEXT("LastHitLocation"), USUnits::ToUE2(Gun.Target));
			Call(O, TEXT("OwnerEffects"), nullptr);
			// (Fire and SpawnProjectile do that, which are not for clients)
			if (Read<uint32>(O, bAlt ? TEXT("bAmbientAltFireSound") : TEXT("bAmbientFireSound"), 0u))
			{
				Put<FUSObject*>(O, TEXT("AmbientSound"), Read<FUSObject*>(O, bAlt ? TEXT("AltFireSoundClass") : TEXT("FireSoundClass"), nullptr));
			}
		}
		if (FGunBody* Shown = Guns.Find(O))
		{
			FUE2NetScriptVisuals::Play(O, Shown->Hum, Shown->Body.Get());
		}
		Settle();
		++NumRun;
		return true;
	}

	bool TellGun(const FGun& Gun, FName Function, int32& InOutHeld)
	{
		if (!RunGun(Gun, EFires::Ready, InOutHeld, FVector::ZeroVector, nullptr))
		{
			return false;
		}
		FUSObject* const O = Held.FindRef(InOutHeld);
		if (!O)
		{
			return false;
		}
		const FUSEngineProps& P = USProps();
		P.Role.Set<uint8>(O, UE2_ROLE_Authority);
		Call(O, Function, nullptr);
		P.Role.Set<uint8>(O, UE2_ROLE_SimulatedProxy);
		if (FGunBody* Shown = Guns.Find(O))
		{
			FUE2NetScriptVisuals::Play(O, Shown->Hum, Shown->Body.Get());
		}
		Settle();
		return true;
	}

	bool Explode(const AActor& Vehicle, bool bGone, bool* bHides)
	{
		static const FName Onslaught(TEXT("ONSVehicle")), Assault(TEXT("ASVehicle")), Turret(TEXT("ONSStationaryWeaponPawn"));
		Refresh();
		FUSObject* O = IsPawn(&Vehicle) ? GetPawn(&Vehicle) : nullptr;
		if (!O || Errors.FindRef(O->Class) >= MaxErrors)
		{
			return false;
		}
		if (O->IsA(Onslaught))
		{
			Call(O, TEXT("ClientVehicleExplosion"), [bGone](FUSParms& Parms) { Parms.Bool(bGone); });
		}
		else if (O->IsA(Assault))
		{
			Call(O, TEXT("Explode"), [O](FUSParms& Parms) { Parms.Vector(USProps().Location.Get<FUSVector>(O)).Vector(FUSVector(0.f, 0.f, 1.f)); }); // (PlayDying)
		}
		else if (O->IsA(Turret))
		{
			Put<uint32>(O, TEXT("bClientTrigger"), 1u);
			Call(O, TEXT("ClientTrigger"), nullptr);
		}
		else
		{
			return false;
		}
		if (bHides)
		{
			*bHides = USProps().bHidden.Get<uint32>(O) != 0;
		}
		Settle();
		++NumRun;
		return true;
	}

	bool RunTurret(const AArenaAS_Turret& Turret, ETurret What, const FHitResult* Hit)
	{
		FUSObject* O = FindTurret(Turret);
		if (What == ETurret::Gone || !FindClass(Turret.GetTurretDesc().ClassPath))
		{
			if (O)
			{
				DropTurret(O);
				CleanupDestroyed();
			}
			return false;
		}
		Refresh();
		O = O ? O : StartTurret(Turret);
		if (!O)
		{
			return false;
		}
		FUSObject* Gun = Turrets.FindRef(O);
		const auto Flash = [this, Gun](uint8 Count)
		{
			// (Weapon.IncrementFlashCount, ZeroFlashCount)
			Put<uint8>(Gun, TEXT("FiringMode"), 0);
			Put<uint8>(Gun, TEXT("FlashCount"), Count);
			Call(Gun, TEXT("ThirdPersonEffects"), nullptr);
		};
		switch (What)
		{
		case ETurret::Shot:
			if (Hit && !Cast<ACharacter>(Hit->GetActor()))
			{
				// (InstantFire.DoTrace: players bleed, that is all. A trace of UE2 ends half a unit before what it meets)
				const FVector Way = (Hit->TraceEnd - Hit->TraceStart).GetSafeNormal();
				const FVector End = Hit->bBlockingHit ? FVector(Hit->ImpactPoint) - Way * 0.5 * ArenaUE2World::Scale : FVector(Hit->TraceEnd);
				Call(Gun, TEXT("UpdateHit"), [&](FUSParms& Parms)
				{
					Parms.Object(Hit->bBlockingHit ? GetHitActor(Hit->GetActor()) : nullptr).Vector(USUnits::ToUE2(End))
						.Vector(FUSVector(Hit->bBlockingHit ? FVector(Hit->ImpactNormal) : FVector::ZeroVector));
				});
			}
			Flash(uint8(Read<uint8>(Gun, TEXT("FlashCount"), 0) + 1));
			break;
		case ETurret::Stop:
			Flash(0);
			break;
		case ETurret::Charge:
			Call(Gun, TEXT("PlayCharge"), nullptr);
			break;
		case ETurret::Release:
			Call(Gun, TEXT("PlayRelease"), nullptr);
			break;
		case ETurret::Hold:
		case ETurret::LetGo:
		{
			// LinkFire.ModeTick, FM_Turret_AltFire_Shield.DoFireEffect, their StopFiring
			const FArenaASTurretDesc::FHeld& Mode = Turret.GetTurretDesc().Held;
			const bool bOn = What == ETurret::Hold;
			const int32 Which = FMath::Min(FArenaLinkFire::GetLinks(Turret), Mode.Hums.Num() - 1);
			PutText(O, TEXT("AmbientSound"), bOn && Which >= 0 ? Mode.Hums[Which] : FString(TEXT("None")));
			Put<uint8>(O, TEXT("SoundVolume"), bOn && Mode.HumVolume ? Mode.HumVolume : Read<uint8>(O->Class->GetDefaultObject(), TEXT("SoundVolume"), 128));
			Put<uint32>(Read<FUSObject*>(Gun, TEXT("ShieldEffect3rd"), nullptr), TEXT("bHidden"), bOn ? 0u : 1u);
			break;
		}
		case ETurret::Parry:
			Call(Gun, TEXT("SetBrightness"), [](FUSParms& Parms) { Parms.Int(100).Bool(true); });
			break;
		case ETurret::Open:
		case ETurret::Close:
			// (as a client hears of it)
			Put<uint32>(O, TEXT("bActive"), What == ETurret::Open ? 1u : 0u);
			Call(O, TEXT("PostNetReceive"), nullptr);
			break;
		case ETurret::Dies:
			Call(O, TEXT("PlayDying"), [O](FUSParms& Parms) { Parms.Object(nullptr).Vector(USProps().Location.Get<FUSVector>(O)); });
			DropTurret(O);
			break;
		default:
			break;
		}
		Settle();
		++NumRun;
		return true;
	}

	bool ShowsTurret(const AArenaAS_Turret& Turret) const { return FindTurret(Turret) != nullptr; }

	bool IsTurretSettled(const AArenaAS_Turret& Turret) const
	{
		static const FName Active(TEXT("Active")), Sleeping(TEXT("Sleeping"));
		const FUSObject* O = FindTurret(Turret);
		const FUSState* State = O && O->StateFrame ? O->StateFrame->StateNode : nullptr;
		return State && State->Name == (Read<uint32>(O, TEXT("bActive"), 0u) ? Active : Sleeping);
	}

	void HitTurret(const AArenaAS_Turret& Turret, const FString& DamageType, const FVector* Shield)
	{
		FUSObject* O = FindTurret(Turret);
		if (!O)
		{
			return;
		}
		Refresh();
		const FUSEngineProps& P = USProps();
		FUSClass* Type = DamageType.IsEmpty() ? nullptr : FindKind(DamageType, TEXT("DamageType"));
		const FUSObject* Rules = Type ? Type->GetDefaultObject() : nullptr;
		FUSObject* Glow = Read<FUSObject*>(Rules, TEXT("DamageOverlayMaterial"), nullptr);
		if (Glow && Read<uint32>(O, TEXT("bShowDamageOverlay"), 0u))
		{
			Call(O, TEXT("SetOverlayMaterial"), [Glow, Rules](FUSParms& Parms) { Parms.Object(Glow).Float(Read<float>(Rules, TEXT("DamageOverlayTime"), 0.f)).Bool(true); });
		}
		if (Shield)
		{
			// (that is for the game itself to do)
			const FVector Way = (*Shield - Turret.GetActorLocation()).GetSafeNormal();
			P.Role.Set<uint8>(O, UE2_ROLE_Authority);
			Call(O, TEXT("DoShieldEffect"), [&](FUSParms& Parms) { Parms.Vector(USUnits::ToUE2(*Shield)).Vector(FUSVector(Way)); });
			P.Role.Set<uint8>(O, UE2_ROLE_SimulatedProxy);
		}
		Settle();
	}

	bool Drive(const AActor& Vehicle, const FArenaDrive& Now)
	{
		static const FName Kind(TEXT("Vehicle"));
		FUSObject* O = Pawns.FindRef(&Vehicle);
		FDriven* Known = O ? Driven.Find(O) : nullptr;
		if (!Known && Now.bDriving && IsPawn(&Vehicle))
		{
			O = O ? O : GetPawn(&Vehicle);
			Known = O && O->IsA(Kind) && Errors.FindRef(O->Class) < MaxErrors ? &Driven.Add(O) : nullptr;
		}
		if (Known)
		{
			Known->Now = Now;
		}
		return Known != nullptr;
	}

	const TMap<FName, FQuat>* GetTurns(const AActor& Vehicle) const
	{
		const FUSObject* O = Pawns.FindRef(&Vehicle);
		return O ? USPresentation::FindTurns(O) : nullptr;
	}

	/** Those that are driven, how, and what has been told them of that. */
	struct FDriven
	{
		FArenaDrive Now;
		FArenaVehicleDriver Driver;
		/** What it has made of its own in that time (not its explosion). */
		TArray<FUSObject*> Made;
	};

	void RunDriven(float DeltaSeconds)
	{
		TArray<FUSObject*> All;
		Driven.GenerateKeyArray(All);
		for (FUSObject* O : All)
		{
			const FArenaDrive& Now = Driven[O].Now;
			if (Now.bDriving && Now.bOurs)
			{
				Put<FUSObject*>(Player, TEXT("ViewTarget"), O);
				Put<uint32>(Player, TEXT("bBehindView"), Now.bFromInside ? 0u : 1u);
			}
			USProps().PawnController.Set<FUSObject*>(O, Now.bDriving && Now.bOurs ? Player : nullptr);
		}
		for (FUSObject* O : All)
		{
			const AActor* Native = GetNative(O);
			if (!Native || Errors.FindRef(O->Class) >= MaxErrors)
			{
				StopDriving(O);
				continue;
			}
			FDriven& Its = Driven[O];
			const int32 NumBefore = Fresh.Num();
			Its.Driver.Step(*O, Its.Now, *Native, DeltaSeconds, [this, O](const TCHAR* Event) { Call(O, Event, nullptr); });
			if (!Its.Driver.IsDriven())
			{
				Driven.Remove(O);
				continue;
			}
			Call(O, TEXT("Tick"), [DeltaSeconds](FUSParms& Parms) { Parms.Float(DeltaSeconds); });
			for (int32 i = NumBefore; i < Fresh.Num(); ++i)
			{
				Its.Made.Add(Fresh[i]);
			}
		}
	}

	/** Its own code can end that no more: nothing of what it showed stays. */
	void StopDriving(FUSObject* O)
	{
		if (FDriven Its; Driven.RemoveAndCopyValue(O, Its))
		{
			for (FUSObject* Own : Its.Made)
			{
				if (Actors.Contains(Own) && USProps().Owner.Get<FUSObject*>(Own) == O)
				{
					Destroy(Own);
				}
			}
		}
	}

	/** Vehicles that have lost some of their health: what is left (1: all), and what their DamagedEffect was told last. */
	struct FSmoke
	{
		float Share = 1.f, Speed = 0.f;
		bool bBurns = false;
	};

	void SetHealth(const AActor& Vehicle, float Share)
	{
		static const FName Kind(TEXT("ONSVehicle"));
		FUSObject* O = Pawns.FindRef(&Vehicle);
		if (Share < 1.f && !O && IsPawn(&Vehicle))
		{
			O = GetPawn(&Vehicle);
		}
		if (O && O->IsA(Kind))
		{
			Smokes.FindOrAdd(O).Share = Share;
		}
	}

	float GetFireDamage(const AActor& Vehicle) const
	{
		const FUSObject* O = Pawns.FindRef(&Vehicle);
		const FSmoke* Smoke = Smokes.Find(O);
		return Smoke && Smoke->bBurns ? Read<float>(O, TEXT("DamagedEffectFireDamagePerSec"), 0.75f) : 0.f;
	}

	void Bump(const AActor& Vehicle)
	{
		Refresh();
		FUSObject* O = IsPawn(&Vehicle) ? GetPawn(&Vehicle) : nullptr;
		const FUSScriptArray Sounds = Read<FUSScriptArray>(O, TEXT("ImpactDamageSounds"), FUSScriptArray());
		if (Sounds.Num > 1 && Sounds.Data)
		{
			FUSObject* Sound = reinterpret_cast<FUSObject* const*>(Sounds.Data)[FMath::RandHelper(Sounds.Num - 1)]; // (never the last, as there)
			const float Loud = 2.5f * Read<float>(O, TEXT("TransientSoundVolume"), 0.3f);
			Call(O, TEXT("PlaySound"), [Sound, Loud](FUSParms& Parms) { Parms.Object(Sound).Byte(0).Float(Loud); });
			if (Sound)
			{
				UE2ServerHooks::VehicleSound(Vehicle, Sound->GetPathName(), Loud);
			}
		}
	}

	FString GetVehicleName(const FString& Class)
	{
		FUSClass* Found = FindClass(Class);
		FUSObject* Default = Found ? Found->GetDefaultObject() : nullptr;
		return Default ? USValues::Read<FString>(Default, TEXT("VehicleNameString"), FString()) : FString();
	}

	bool GetWreckRules(const AActor& Vehicle, FWreckRules& Out)
	{
		static const FName Kind(TEXT("ONSVehicle")), Tracks(TEXT("ONSTreadCraft")), Rotors(TEXT("ONSChopperCraft"));
		const FUSObject* O = IsPawn(&Vehicle) ? GetPawn(&Vehicle) : nullptr;
		if (!O || !O->IsA(Kind))
		{
			return false;
		}
		const auto Range = [O](const TCHAR* Name) { return FVector2D(Read<FVector2f>(O, Name, FVector2f::ZeroVector)); };
		Out.Throw = Range(TEXT("DestructionLinearMomentum"));
		Out.Spin = Range(TEXT("DestructionAngularMomentum"));
		Out.Mass = FMath::Max(Read<float>(O, TEXT("VehicleMass"), Out.Mass), 0.1f);
		Out.Health = Read<float>(O, TEXT("HealthMax"), Out.Health);
		Out.LeastHealth = Read<float>(O, TEXT("DisintegrationHealth"), Out.LeastHealth);
		Out.Damage = Read<float>(O, TEXT("ExplosionDamage"), Out.Damage);
		Out.Radius = Read<float>(O, TEXT("ExplosionRadius"), Out.Radius);
		Out.Momentum = Read<float>(O, TEXT("ExplosionMomentum"), Out.Momentum);
		Out.ImpactSlowing = Read<float>(O, TEXT("ImpactDamageThreshold"), Out.ImpactSlowing);
		Out.ImpactDamage = Read<float>(O, TEXT("ImpactDamageMult"), Out.ImpactDamage);
		Out.ImpactTicks = int32(Read<float>(O, TEXT("ImpactDamageTicks"), float(Out.ImpactTicks)));
		Out.ImpactPause = Read<float>(O, TEXT("TimeBetweenImpactExplosions"), Out.ImpactPause);
		Out.TimeScale = Read<float>(Level, TEXT("KarmaTimeScale"), Out.TimeScale);
		Out.bTracks = O->IsA(Tracks);
		Out.bRotors = O->IsA(Rotors);
		if (FUSObject* Karma = Read<FUSObject*>(O, TEXT("KParams"), nullptr); Karma && FUSRuntime::Get().MaterializePlaceholder(Karma))
		{
			Out.LinearDamping = Read<float>(Karma, TEXT("KLinearDamping"), Out.LinearDamping);
			Out.AngularDamping = Read<float>(Karma, TEXT("KAngularDamping"), Out.AngularDamping);
			Out.GravityScale = Read<float>(Karma, TEXT("KActorGravScale"), Out.GravityScale);
			Out.MaxSpin = Read<float>(Karma, TEXT("KMaxAngularSpeed"), Out.MaxSpin);
			Out.ImpactSpeed = Read<float>(Karma, TEXT("KImpactThreshold"), Out.ImpactSpeed);
			if (const FUSProperty* P = Karma->Data ? Karma->FindProperty(TEXT("KInertiaTensor")) : nullptr; P && P->ArrayDim == 6)
			{
				const float* Tensor = reinterpret_cast<const float*>(Karma->Data + P->Offset); // xx, xy, xz, yy, yz, zz
				// (without bKNonSphericalInertia it is a ball's: see ArenaVehicleDrive)
				Out.Inertia = (Read<uint32>(Karma, TEXT("bKNonSphericalInertia"), 0u) ? FVector(Tensor[0], Tensor[3], Tensor[5]) : FVector(Tensor[5])).ComponentMax(FVector(0.01));
				Out.Inertia *= FMath::Square(FMath::Max(Read<float>(O, TEXT("DrawScale"), 1.f), 0.1f));
			}
		}
		return true;
	}

	bool GetVehicleRules(const AActor& Vehicle, FArenaVehicleRules& Out)
	{
		const FUSObject* const O = IsPawn(&Vehicle) ? GetPawn(&Vehicle) : nullptr;
		return O && ArenaVehicleDrive::ReadRules(*O, Out);
	}

	/** What the engine does with ONSVehicle.DamagedEffect, as measured. */
	void ShowSmoke(FUSObject* Vehicle, FSmoke& Smoke)
	{
		const TCHAR* const Effect = TEXT("DamagedEffect");
		FUSObject* Shown = Read<FUSObject*>(Vehicle, Effect, nullptr);
		if (Smoke.Share >= Read<float>(Vehicle, TEXT("DamagedEffectHealthSmokeFactor"), 0.5f))
		{
			if (Shown)
			{
				Put<FUSObject*>(Vehicle, Effect, nullptr);
				DestroyActor(Shown);
			}
			return;
		}
		const FUSEngineProps& P = USProps();
		if (!Shown)
		{
			FUSObject* Class = Read<FUSObject*>(Vehicle, TEXT("DamagedEffectClass"), nullptr);
			const FUSVector Offset = Read<FUSVector>(Vehicle, TEXT("DamagedEffectOffset"), FUSVector(0.f, 0.f, 0.f));
			const FUSVector At = P.Location.Get<FUSVector>(Vehicle);
			const FUSRotator Turn = P.Rotation.Get<FUSRotator>(Vehicle);
			const FUSVector There(FVector(At.X, At.Y, At.Z) + USUnits::FromUE2(Turn).RotateVector(FVector(Offset.X, Offset.Y, Offset.Z)));
			Shown = Class && (Class->Flags & USF_Field) ? SpawnActor(static_cast<FUSClass*>(Class), Vehicle, NAME_None, &There, &Turn, Vehicle) : nullptr;
			if (!Shown)
			{
				return;
			}
			Call(Shown, TEXT("SetBase"), [Vehicle](FUSParms& Parms) { Parms.Object(Vehicle); });
			Put<FUSObject*>(Vehicle, Effect, Shown);
			Smoke.bBurns = false;
			Smoke.Speed = 0.f;
		}
		const bool bBurns = Smoke.Share < Read<float>(Vehicle, TEXT("DamagedEffectHealthFireFactor"), 0.25f);
		const FUSVector Velocity = P.Velocity.Get<FUSVector>(Vehicle);
		const float Speed = float(FVector(Velocity.X, Velocity.Y, Velocity.Z).Size());
		if (bBurns != Smoke.bBurns || FMath::Abs(Speed - Smoke.Speed) > 250.f)
		{
			Smoke.bBurns = bBurns;
			Smoke.Speed = Speed;
			Call(Shown, TEXT("UpdateDamagedEffect"), [bBurns, Speed](FUSParms& Parms) { Parms.Bool(bBurns).Float(Speed); });
		}
	}

	bool Spawn(const FActor& Actor, TConstArrayView<FCall> Then)
	{
		FUSClass* Class = FindClass(Actor.Class);
		if (!Class)
		{
			return false;
		}
		Refresh();
		FUSObject* O = MakeEffect(Class, Actor);
		if (!O)
		{
			return false;
		}
		USProps().Role.Set<uint8>(O, Actor.bFromServer ? UE2_ROLE_SimulatedProxy : UE2_ROLE_Authority);
		Begin(O);
		for (const FCall& Next : Then)
		{
			if (O->IsPendingKill())
			{
				break;
			}
			Call(O, Next.Function, [&Next](FUSParms& Parms)
			{
				for (const FVector& V : Next.Vectors)
				{
					Parms.Vector(FUSVector(V));
				}
				for (const float Number : Next.Numbers)
				{
					Parms.Float(Number);
				}
			});
		}
		Settle();
		++NumRun;
		return true;
	}

	bool Keep(const FActor& Actor, int32& OutHeld, FTell&& Tell)
	{
		FUSClass* Class = FindClass(Actor.Class);
		if (!Class)
		{
			return false;
		}
		Refresh();
		if (!HeldGun)
		{
			FUSClass* Gun = FindClass(TEXT("XGame.xWeaponAttachment"));
			HeldGun = Gun ? Make(Gun, FActor()) : nullptr;
		}
		FUSObject* O = HeldGun ? MakeEffect(Class, Actor) : nullptr;
		if (!O)
		{
			return false;
		}
		USProps().Role.Set<uint8>(O, Actor.bAsGame ? UE2_ROLE_Authority : UE2_ROLE_SimulatedProxy);
		OutHeld = ++LastHeld;
		FKept& Effect = Kept.Add(OutHeld);
		Effect.Object = O;
		Effect.Tell = MoveTemp(Tell);
		TellKept(Effect);
		Begin(O);
		Settle();
		++NumRun;
		return true;
	}
	bool IsKept(int32 InHeld) const { return Kept.Contains(InHeld); }
	void LetGo(int32 InHeld)
	{
		if (FKept* Effect = Kept.Find(InHeld))
		{
			TellKept(*Effect);
			Effect->Tell = nullptr;
		}
	}

	bool Wound(const ACharacter& Victim, const FWound& Wound, FGlow& OutGlow)
	{
		FUSClass* Type = FindKind(Wound.DamageType, TEXT("DamageType"));
		FUSObject* O = Type ? PrepareVictim(Victim, Wound.Health, Wound.GibGroup) : nullptr;
		if (!O)
		{
			return false;
		}
		const FUSEngineProps& P = USProps();
		// (it takes the damage as the game's own does, not as the picture of a server's)
		P.Role.Set<uint8>(O, UE2_ROLE_Authority);
		Put<FUSObject*>(O, TEXT("OverlayMaterial"), nullptr);
		Call(O, TEXT("PlayHit"), [&](FUSParms& Parms)
		{
			Parms.Float(Wound.Damage).Object(IsPawn(Wound.Instigator) ? GetPawn(Wound.Instigator) : nullptr).Vector(USUnits::ToUE2(Wound.Location))
				.Object(Type).Vector(USUnits::ToUE2(Wound.Momentum));
		});
		if (Wound.Health <= 0.f && Read<uint32>(Type->GetDefaultObject(), TEXT("bAlwaysGibs"), 0u))
		{
			Put<int32>(O, TEXT("SimHitFxTicker"), Read<int32>(O, TEXT("HitFxTicker"), 0)); // (Burst comes before the pawn's next Tick)
		}
		ShowHitFX(O);
		P.Role.Set<uint8>(O, UE2_ROLE_SimulatedProxy);
		if (const FUSObject* Glow = Read<FUSObject*>(O, TEXT("OverlayMaterial"), nullptr))
		{
			OutGlow = { Glow->GetPathName(), Read<float>(O, TEXT("OverlayTimer"), 0.f) };
		}
		return true;
	}

	bool ShowHits(const ACharacter& Victim, TConstArrayView<FHitFX> Hits, float Health, const FString& GibGroup)
	{
		FUSObject* O = PrepareVictim(Victim, Health, GibGroup);
		int32 Num = 0;
		for (const FHitFX& Hit : Hits)
		{
			FUSClass* Type = O ? FindKind(Hit.DamageType, TEXT("DamageType")) : nullptr;
			uint8* Values[] = { GetHitFX(O, Num, TEXT("damtype")), GetHitFX(O, Num, TEXT("bone")), GetHitFX(O, Num, TEXT("rotDir")), GetHitFX(O, Num, TEXT("bSever")) };
			if (Type && Values[0] && Values[1] && Values[2] && Values[3])
			{
				*reinterpret_cast<uint32*>(Values[3]) = Hit.bSever ? 1u : 0u;
				*reinterpret_cast<FUSObject**>(Values[0]) = Type;
				*reinterpret_cast<FName*>(Values[1]) = Hit.Bone;
				*reinterpret_cast<FUSRotator*>(Values[2]) = USUnits::ToUE2(Hit.Turn);
				++Num;
			}
		}
		if (Num == 0)
		{
			return false;
		}
		Put<int32>(O, TEXT("SimHitFxTicker"), 0);
		Put<int32>(O, TEXT("HitFxTicker"), Num);
		// (one that has been killed is the client's own from then on (bTearOff): it runs code that is not simulated, too, as GetGibClass)
		const bool bDead = Health <= 0.f || Hits.ContainsByPredicate([](const FHitFX& Hit) { return Hit.bSever; });
		USProps().Role.Set<uint8>(O, bDead ? UE2_ROLE_Authority : UE2_ROLE_SimulatedProxy);
		ShowHitFX(O);
		USProps().Role.Set<uint8>(O, UE2_ROLE_SimulatedProxy);
		return true;
	}

	void HandOver(const AActor& From, const AActor& To)
	{
		FUSObject* O = nullptr;
		if (!Pawns.Contains(&To) && Pawns.RemoveAndCopyValue(&From, O))
		{
			Pawns.Add(&To, O);
			Place(O, To);
			USkeletalMeshComponent* Body = Cast<USkeletalMeshComponent>(GetBody(O));
			const TArray<FName>* Bones = Torn.Find(O);
			for (int32 i = 0; Body && Bones && i < Bones->Num(); ++i)
			{
				ArenaRagdoll::TearOff(*Body, (*Bones)[i]);
			}
		}
	}

	bool IsTorn(const AActor& Body) const
	{
		return Read<uint32>(Pawns.FindRef(&Body), TEXT("bGibbed"), 0u) != 0;
	}

	bool IsHidden(const AActor& Body) const
	{
		FUSObject* const O = Pawns.FindRef(&Body);
		return O && USProps().bHidden.Get<uint32>(O) != 0;
	}

	virtual USkeletalMeshComponent* GetPresentationRagdoll(FUSObject* Actor) override
	{
		const ACharacter* Pawn = Cast<ACharacter>(GetNative(Actor));
		return Pawn && Pawn->GetMesh() && ArenaRagdoll::IsLimp(*Pawn->GetMesh()) ? Pawn->GetMesh() : nullptr;
	}

	FBodyTimes GetBodyTimes(const ACharacter& Body)
	{
		FBodyTimes Out;
		FUSClass* Class = FindClass(GetClassOf(Body));
		const FUSObject* D = Class ? Class->GetDefaultObject() : nullptr;
		Out.Life = Read<float>(D, TEXT("RagdollLifeSpan"), Out.Life);
		Out.Dissolve = Read<float>(D, TEXT("DeResTime"), Out.Dissolve);
		return Out;
	}

	bool Dissolve(const ACharacter& Body, TArray<FString>& OutSkins)
	{
		FUSObject* O = PrepareVictim(Body, 0.f, FString());
		if (!O || !USVM::FindFunction(O, TEXT("StartDeRes")))
		{
			return false;
		}
		const FUSEngineProps& P = USProps();
		P.Role.Set<uint8>(O, UE2_ROLE_Authority); // (it is this client's own)
		P.PawnController.Set<FUSObject*>(O, nullptr);
		P.Physics.Set<uint8>(O, GetPresentationRagdoll(O) ? UE2_PHYS_KarmaRagDoll : UE2_PHYS_None);
		Call(O, TEXT("StartDeRes"), nullptr);
		Settle();
		++NumRun;
		if (!Read<uint32>(O, TEXT("bDeRes"), 0u))
		{
			return false;
		}
		const FUSScriptArray Skins = Read<FUSScriptArray>(O, TEXT("Skins"), FUSScriptArray());
		for (int32 i = 0; Skins.Data && i < Skins.Num; ++i)
		{
			const FUSObject* Skin = reinterpret_cast<FUSObject* const*>(Skins.Data)[i];
			OutSkins.Add(Skin ? Skin->GetPathName() : FString());
		}
		Dissolving.Add(O);
		return true;
	}

	uint8 Fade(const ACharacter& Body, float Life, float DeltaSeconds, TWeakObjectPtr<AArenaAmbientSound>& Hum)
	{
		FUSObject* O = Pawns.FindRef(&Body);
		if (!O || !Dissolving.Contains(O))
		{
			return 0;
		}
		Put<float>(O, TEXT("LifeSpan"), Life);
		Call(O, TEXT("TickDeRes"), [DeltaSeconds](FUSParms& Parms) { Parms.Float(DeltaSeconds); });
		FUE2NetScriptVisuals::Play(O, Hum, Body.GetMesh());
		return Read<uint8>(O, TEXT("AmbientGlow"), 0);
	}

	/** (what it made itself for that, its sparks, ends with it: Destroyed) */
	void EndDissolving(FUSObject* O)
	{
		if (O && Dissolving.Remove(O) > 0)
		{
			Call(O, TEXT("Destroyed"), nullptr);
		}
	}
	void EndDissolving(const ACharacter& Body) { EndDissolving(Pawns.FindRef(&Body)); }

	bool Burst(const ACharacter& Victim, const FString& DamageType, const FString& GibGroup)
	{
		FUSObject* O = PrepareVictim(Victim, 0.f, GibGroup);
		if (!O || !USVM::FindFunction(O, TEXT("SpawnGibs")))
		{
			return false;
		}
		FUSClass* Type = FindKind(DamageType.IsEmpty() ? FString(TEXT("Engine.Gibbed")) : DamageType, TEXT("DamageType"));
		const FUSEngineProps& P = USProps();
		P.Role.Set<uint8>(O, UE2_ROLE_Authority);
		Call(O, TEXT("SpawnGibs"), [&](FUSParms& Parms)
		{
			if (uint8* Turn = Parms.ParmAddr(0))
			{
				*reinterpret_cast<FUSRotator*>(Turn) = P.Rotation.Get<FUSRotator>(O);
			}
			Parms.Skip().Float(Read<float>(Type ? Type->GetDefaultObject() : nullptr, TEXT("GibPerterbation"), 0.06f));
		});
		P.Role.Set<uint8>(O, UE2_ROLE_SimulatedProxy);
		Settle();
		++NumRun;
		return true;
	}

	/** What stands for a pawn, of a class that can be run. Null: there is none. */
	FUSObject* GetFigure(const ACharacter& Pawn)
	{
		FUSObject* O = GetPawn(&Pawn);
		if (O && Errors.FindRef(O->Class) >= MaxErrors)
		{
			Pawns.Remove(&Pawn);
			Forget(O);
			O = GetPawn(&Pawn);
		}
		if (!O || Errors.FindRef(O->Class) >= MaxErrors)
		{
			return nullptr;
		}
		const AArenaCharacter* Figure = Cast<AArenaCharacter>(&Pawn);
		if (const ArenaSP::FPlayerRecord* Record = Figure ? Figure->GetRecord() : nullptr; Record && Records.FindRef(O) != Record)
		{
			// (SpeciesType.Setup)
			Records.Add(O, Record);
			const bool bFemale = Record->Sex.Equals(TEXT("Female"), ESearchCase::IgnoreCase);
			const FString Group = ArenaSP::GetStockValue(Record->Species, bFemale ? TEXT("FemaleSoundGroup") : TEXT("MaleSoundGroup"));
			Put<uint32>(O, TEXT("bIsFemale"), bFemale ? 1u : 0u);
			if (FUSClass* Sounds = Group.IsEmpty() ? nullptr : FindKind(Group, TEXT("xPawnSoundGroup")))
			{
				Put<FUSObject*>(O, TEXT("SoundGroupClass"), Sounds);
			}
		}
		return O;
	}

	void SetRole(FUSObject* O, bool bRules) { USProps().Role.Set<uint8>(O, bRules ? UE2_ROLE_Authority : UE2_ROLE_SimulatedProxy); }

	bool RunPawn(const ACharacter& Pawn, FName Function, TFunctionRef<void(FUSParms&)> Fill, bool bRules)
	{
		Refresh();
		FUSObject* O = GetFigure(Pawn);
		if (!O || !USVM::FindFunction(O, Function))
		{
			return false;
		}
		SetHeadVolume(O, Pawn);
		SetRole(O, bRules);
		Call(O, Function, [&Fill](FUSParms& Parms) { Fill(Parms); });
		SetRole(O, false);
		Settle();
		++NumRun;
		return true;
	}

	void TellPawn(const ACharacter& Pawn, const FArenaAnimNotify& Event, bool bRules)
	{
		Refresh();
		if (FUSObject* O = GetFigure(Pawn))
		{
			SetFeet(O, Pawn);
			SetRole(O, bRules);
			Guard(O, [&]() { USActors::AnimEvent(O, Event); });
			SetRole(O, false);
			Settle();
		}
	}

	void Step(const ACharacter& Pawn)
	{
		Refresh();
		if (FUSObject* O = GetFigure(Pawn))
		{
			SetFeet(O, Pawn);
			Call(O, TEXT("FootStepping"), [](FUSParms& Parms) { Parms.Int(0); });
			Settle();
		}
	}

	bool Cry(const ACharacter& Pawn, ECry What, float Loudness)
	{
		Refresh();
		FUSObject* O = GetFigure(Pawn);
		FUSFunction* F = O ? USVM::FindFunction(O, TEXT("GetSound")) : nullptr;
		if (!F)
		{
			return false;
		}
		const FUSObject* Sound = nullptr;
		SetRole(O, true);
		Guard(O, [&]()
		{
			FUSParms Parms(F);
			Parms.Byte(uint8(What)).Call(O);
			Sound = Parms.ReturnObject();
		});
		SetRole(O, false);
		if (Sound)
		{
			// (as xPawn.DoJump, PerformDodge and Landed do it)
			const bool bGrunts = What == ECry::Jump || What == ECry::DoubleJump || What == ECry::Dodge;
			ArenaSounds::Play(World.Get(), ArenaRuntimeContent::LoadSoundByObjectPath(Sound->GetPathName()), Pawn.GetActorLocation(),
				bGrunts ? Read<float>(O, TEXT("GruntVolume"), 0.18f) : Loudness, bGrunts ? 80.f : ArenaSounds::DefaultRadius, 1.f, HearsUpClose(*O),
				{ USActors::GetVoice(*O), bGrunts ? ArenaSounds::ESlot::Pain : ArenaSounds::ESlot::Interact, false });
		}
		return true;
	}

	void Strike(const ACharacter& Body, const FVector& At, const FVector& Speed, const FVector& Normal)
	{
		constexpr double Scale = ArenaUE2World::Scale;
		const FUSObject* Own = GetPawn(&Body);
		const FUSObject* Karma = Own ? Read<FUSObject*>(Own, TEXT("KParams"), nullptr) : nullptr;
		if (Speed.SizeSquared() <= FMath::Square(Read<float>(Karma, TEXT("KImpactThreshold"), 500.f) * Scale))
		{
			return;
		}
		Refresh();
		if (FUSObject* O = GetFigure(Body))
		{
			Place(O, Body);
			SetRole(O, true); // (a dead one is no picture of the server's any more: Actor.bTearOff)
			Call(O, TEXT("KImpact"), [&](FUSParms& Parms) { Parms.Object(nullptr).Vector(USUnits::ToUE2(At)).Vector(USUnits::ToUE2(-Speed)).Vector(FUSVector(Normal)); });
			SetRole(O, false);
			Settle();
		}
	}

	FGlow GetDeathGlow(const FString& DamageType)
	{
		FUSClass* Type = FindKind(DamageType, TEXT("DamageType"));
		const FUSObject* D = Type ? Type->GetDefaultObject() : nullptr;
		const FUSObject* Death = Read<FUSObject*>(D, TEXT("DeathOverlayMaterial"), nullptr);
		const FUSObject* Damage = Read<FUSObject*>(D, TEXT("DamageOverlayMaterial"), nullptr);
		if (Damage && Read<uint32>(D, TEXT("bSkeletize"), 0u))
		{
			return { Damage->GetPathName(), 4.f };
		}
		return Death ? FGlow{ Death->GetPathName(), Read<float>(D, TEXT("DeathOverlayTime"), 0.f) }
			: Damage && UArenaUserSettings::Get()->EffectsDetail > 0 ? FGlow{ Damage->GetPathName(), 2.f * Read<float>(D, TEXT("DamageOverlayTime"), 0.f) } : FGlow();
	}

	ArenaRagdoll::FThrow GetDeathThrow(const FString& DamageType)
	{
		ArenaRagdoll::FThrow Out;
		FUSClass* Type = FindKind(DamageType, TEXT("DamageType"));
		const FUSObject* D = Type ? Type->GetDefaultObject() : nullptr;
		if (Read<uint32>(D, TEXT("bKUseOwnDeathVel"), 0u))
		{
			Out.Speed = Read<float>(D, TEXT("KDeathVel"), Out.Speed);
			Out.Kick = Read<float>(D, TEXT("KDeathUpKick"), Out.Kick);
		}
		Out.bWholeMomentum = Read<uint32>(D, TEXT("bKUseTearOffMomentum"), 0u) != 0;
		Out.bNoPush = Read<uint32>(D, TEXT("bLeaveBodyEffect"), 0u) != 0;
		Out.bBursts = Read<uint32>(D, TEXT("bAlwaysGibs"), 0u) != 0;
		Out.TimeScale = Read<float>(Level, TEXT("KarmaTimeScale"), Out.TimeScale);
		return Out;
	}

	void Tick(float DeltaSeconds)
	{
		if (Actors.IsEmpty() && Guns.IsEmpty() && Smokes.IsEmpty() && Driven.IsEmpty())
		{
			return;
		}
		Refresh();
		RunDriven(DeltaSeconds);
		TArray<FUSObject*> AllTurrets;
		Turrets.GenerateKeyArray(AllTurrets);
		for (FUSObject* O : AllTurrets)
		{
			if (Errors.FindRef(O->Class) >= MaxErrors)
			{
				DropTurret(O); // (ours shows itself then)
			}
		}
		for (auto It = Smokes.CreateIterator(); It; ++It)
		{
			ShowSmoke(It.Key(), It.Value());
			if (!Read<FUSObject*>(It.Key(), TEXT("DamagedEffect"), nullptr))
			{
				It.RemoveCurrent();
			}
		}
		TArray<FUSObject*> AllGuns;
		Guns.GenerateKeyArray(AllGuns);
		for (FUSObject* O : AllGuns)
		{
			const USceneComponent* Body = GetBody(O);
			if (!Body)
			{
				Destroy(O);
				continue;
			}
			USProps().Location.Set<FUSVector>(O, USUnits::ToUE2(Body->GetComponentLocation()));
			USProps().Rotation.Set<FUSRotator>(O, USUnits::ToUE2(Body->GetComponentRotation()));
			Guard(O, [O, DeltaSeconds]() { USActors::Tick(O, DeltaSeconds); });
			if (FGunBody* Shown = Guns.Find(O))
			{
				FUE2NetScriptVisuals::Play(O, Shown->Hum, Shown->Body.Get());
			}
		}
		for (TPair<int32, FKept>& Effect : Kept)
		{
			TellKept(Effect.Value);
		}
		USActors::FRound Round;
		while (Round.Run(Actors, [this, DeltaSeconds](FUSObject* O)
		{
			FUSObject* Shooter = HoldGun(O);
			Guard(O, [O, DeltaSeconds]() { USActors::Tick(O, DeltaSeconds); });
			Put<FUSObject*>(Shooter, TEXT("WeaponAttachment"), nullptr);
			if (!O->IsPendingKill() && USActors::Age(O, DeltaSeconds) && !Turrets.Contains(O))
			{
				Guard(O, [this, O, DeltaSeconds]() { UE2NetScriptMovement::Move(O, DeltaSeconds, World.Get(), Level); });
			}
		}))
		{
		}
		Settle();
		Visuals.Sync(Actors, [this](FUSObject* O) { return GetBody(O); });
		for (const FUE2NetScriptVisuals::FAnimStep& Step : Visuals.TakeAnimSteps())
		{
			if (!Step.Actor->IsPendingKill())
			{
				Guard(Step.Actor, [&Step]() { Step.Tell(); });
			}
		}
		for (FUSObject* O : Visuals.TakeFinished())
		{
			DestroyActor(O);
		}
		CleanupDestroyed();
	}

	FString Describe() const
	{
		return FString::Printf(TEXT("%d effects run, %d script actors, %d projectiles held, %d objects; %s"), NumRun, Actors.Num(), Held.Num(), GetObjects().Num(), *Visuals.Describe());
	}

private:
	TWeakObjectPtr<UWorld> World;
	FUE2NetScriptVisuals Visuals;
	FUSObject* XLevel = nullptr;
	FUSObject* Level = nullptr;
	FUSObject* Volume = nullptr;
	FUSObject* Player = nullptr;
	/** The game is a UT2004 server's. */
	bool bOnline = false;
	/** The effects' actors, and those of them that came with the last code run. */
	TArray<FUSObject*> Actors, Fresh;
	/** Projectiles that go on: they wait here for what happens to them next. */
	TMap<int32, FUSObject*> Held;
	int32 LastHeld = 0;
	/** Effects that are told what they need in every frame, by what (empty: by nobody any more), and where their gun ends. */
	struct FKept
	{
		FUSObject* Object = nullptr;
		FTell Tell;
		FVector Muzzle = FVector::ZeroVector;
	};
	TMap<int32, FKept> Kept;
	/** The gun they come from. Whoever shoots holds it while their code runs, and its 'tip' is at Muzzle. */
	FUSObject* HeldGun = nullptr;
	FVector Muzzle = FVector::ZeroVector;
	/** The server is done with this one. */
	FUSObject* Closing = nullptr;
	/** Those of them that are guns, and what shows and sounds for them. */
	struct FGunBody
	{
		TWeakObjectPtr<USceneComponent> Body;
		TWeakObjectPtr<AArenaAmbientSound> Hum;
	};
	TMap<FUSObject*, FGunBody> Guns;
	TMap<FUSObject*, FSmoke> Smokes;
	TMap<FUSObject*, FDriven> Driven;
	/** Turrets that show themselves, and the attachments of their weapons (null: it has none). */
	TMap<FUSObject*, FUSObject*> Turrets;
	/** Pawns that effects belong to (a server's vehicles, which are no pawns here, too). */
	TMap<TWeakObjectPtr<const AActor>, FUSObject*> Pawns;
	/** Which of their bones are gone. */
	TMap<const FUSObject*, TArray<FName>> Torn;
	/** Which character each of them is. */
	TMap<const FUSObject*, const ArenaSP::FPlayerRecord*> Records;
	/** Any actor of the map that somebody stands on and that has a surface of its own. */
	FUSObject* Ground = nullptr;
	/** Bodies that dissolve (StartDeRes). */
	TSet<FUSObject*> Dissolving;
	/** Classes by their paths (null: none that can be run), and how often each failed. */
	TMap<FString, FUSClass*> Classes, Kinds;
	TMap<const FUSClass*, int32> Errors;
	int32 NumRun = 0;

	FUSClass* FindClass(const FString& Path)
	{
		FUSClass** Known = Classes.Find(Path);
		if (!Known)
		{
			FString Reason;
			FUSClass* Class = FUSRuntime::Get().FindClass(Path, &Reason);
			Known = &Classes.Add(Path, Class && Class->EnsureLoaded() && Class->IsChildOf(FUSRuntime::Get().ActorClass) ? Class : nullptr);
			if (!*Known)
			{
				UE_LOG(LogOpenUT2k4, Warning, TEXT("ScriptEffects: %s cannot be run: %s"), *Path, *Reason);
			}
		}
		return *Known && Errors.FindRef(*Known) < MaxErrors ? *Known : nullptr;
	}

	/** The same for a class that is no actor's (kinds of damage, sets of gibs). */
	FUSClass* FindKind(const FString& Path, const TCHAR* Base)
	{
		FUSClass** Known = Kinds.Find(Path);
		if (!Known)
		{
			FUSClass* Class = Path.IsEmpty() ? nullptr : FUSRuntime::Get().FindClass(Path);
			Known = &Kinds.Add(Path, Class && Class->EnsureLoaded() && Class->GetDefaultObject()->IsA(FName(Base)) ? Class : nullptr);
			if (!*Known)
			{
				UE_LOG(LogOpenUT2k4, Warning, TEXT("ScriptEffects: %s is no %s"), *Path, Base);
			}
		}
		return *Known;
	}

	void TellKept(FKept& Effect)
	{
		FArenaKeptEffect Now;
		if (!Effect.Tell || !Effect.Tell(Now))
		{
			Effect.Tell = nullptr;
			return;
		}
		FUSObject* O = Effect.Object;
		Effect.Muzzle = Now.Muzzle;
		USProps().Instigator.Set<FUSObject*>(O, IsPawn(Now.Shooter) ? GetPawn(Now.Shooter) : nullptr);
		for (const TPair<FName, FVector>& Place : Now.Places)
		{
			if (const FUSProperty* P = O->FindProperty(Place.Key); P && P->Type == EUSType::Struct && P->ElementSize == int32(sizeof(FUSVector)))
			{
				*reinterpret_cast<FUSVector*>(O->Data + P->Offset) = USUnits::ToUE2(Place.Value);
			}
		}
		for (const TPair<FName, int32>& Number : Now.Numbers)
		{
			const FUSProperty* P = O->FindProperty(Number.Key);
			uint8* At = P ? O->Data + P->Offset : nullptr;
			if (P && P->Type == EUSType::Byte)
			{
				*At = uint8(Number.Value);
			}
			else if (P && P->Type == EUSType::Bool)
			{
				*reinterpret_cast<uint32*>(At) = Number.Value != 0 ? 1u : 0u;
			}
			else if (P && P->Type == EUSType::Int)
			{
				*reinterpret_cast<int32*>(At) = Number.Value;
			}
		}
		for (const TPair<FName, bool>& Next : Now.Calls)
		{
			Call(O, Next.Key, [&Next](FUSParms& Parms) { Parms.Bool(Next.Value); });
		}
	}

	/** If that is an effect that is kept, its shooter holds its gun now, until the caller takes it away again. */
	FUSObject* HoldGun(FUSObject* O)
	{
		for (const TPair<int32, FKept>& Effect : Kept)
		{
			if (Effect.Value.Object == O)
			{
				FUSObject* Shooter = USProps().Instigator.Get<FUSObject*>(O);
				Muzzle = Effect.Value.Muzzle;
				Put<float>(HeldGun, TEXT("LastRenderTime"), TimeSeconds);
				Put<FUSObject*>(Shooter, TEXT("WeaponAttachment"), HeldGun);
				return Shooter;
			}
		}
		return nullptr;
	}

	/** What water there is at its eyes (Pawn.HeadVolume). */
	void SetHeadVolume(FUSObject* O, const ACharacter& Pawn)
	{
		const double Eyes = Read<float>(O, TEXT("BaseEyeHeight"), 38.f) * ArenaUE2World::Scale;
		USProps().HeadVolume.Set<FUSObject*>(O, USProps().PhysicsVolumeAt(Level, USUnits::FromUE2(USProps().Location.Get<FUSVector>(O)) + FVector(0.0, 0.0, Eyes)));
	}

	/** What a step goes by: where his feet are, on what, and in what water. */
	void SetFeet(FUSObject* O, const ACharacter& Pawn)
	{
		const FUSEngineProps& P = USProps();
		const AArenaCharacter* Figure = Cast<AArenaCharacter>(&Pawn);
		const FVector Middle = USUnits::FromUE2(P.Location.Get<FUSVector>(O));
		double Height = Figure ? Figure->GetHalfHeight() : Pawn.GetSimpleCollisionHalfHeight();
		const double Radius = P.CollisionRadius.Get<float>(O) * ArenaUE2World::Scale;
		const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(World.Get());
		const AActor* Water = Zones ? Zones->GetWaterTouched(Middle, FVector(Radius, Radius, Height)) : nullptr;
		TArray<FUSObject*, TInlineAllocator<1>> Touched;
		if (Water)
		{
			Touched.Add(GetWater(*Water, Level));
		}
		USValues::PutObjects(O, TEXT("Touching"), Touched);

		FHitResult Floor;
		const FCollisionQueryParams Params(SCENE_QUERY_STAT(ArenaStep), true, &Pawn);
		World->LineTraceSingleByChannel(Floor, Middle, Middle - FVector(0.0, 0.0, Height + 16.0 * ArenaUE2World::Scale), ECC_Visibility, Params);
		const AActor* On = Floor.bBlockingHit ? Floor.GetActor() : nullptr;
		if (On)
		{
			Height = FMath::Min(Height, double(Floor.Distance) - 1.0); // (where another one's feet are here is not that exact: never below the ground)
		}
		P.CollisionHeight.Set<float>(O, float(Height / ArenaUE2World::Scale));
		FUSObject* Base = Level;
		if (IsPawn(On))
		{
			Base = GetPawn(On);
		}
		else if (const int32 Surface = On ? ArenaHits::GetSurface(On) : 0)
		{
			// (an actor of the map with a surface of its own, StaticMeshActor.SurfaceType)
			Ground = Ground ? Ground : ConstructObject(FUSRuntime::Get().FindClass(TEXT("Engine.StaticMeshActor")), Level->Outer);
			Put<uint8>(Ground, TEXT("SurfaceType"), uint8(Surface));
			Base = Ground;
		}
		P.Base.Set<FUSObject*>(O, Base);
		if (Figure)
		{
			const UArenaCharacterMovement* Movement = Cast<UArenaCharacterMovement>(Figure->GetCharacterMovement());
			Put<uint32>(O, TEXT("bIsCrouched"), Figure->bIsCrouched ? 1u : 0u);
			Put<uint32>(O, TEXT("bIsWalking"), Movement && Movement->bUE2Walking ? 1u : 0u);
		}
	}

	/** What stands for a pawn that is hit. Null: its code cannot be run. */
	FUSObject* PrepareVictim(const ACharacter& Victim, float Health, const FString& GibGroup)
	{
		Refresh();
		FUSObject* O = GetFigure(Victim);
		if (!O)
		{
			return nullptr;
		}
		SetHeadVolume(O, Victim);
		Put<int32>(O, TEXT("Health"), FMath::CeilToInt32(Health));
		if (FUSClass* Group = FindKind(GibGroup, TEXT("xPawnGibGroup")))
		{
			Put<FUSObject*>(O, TEXT("GibGroupClass"), Group);
		}
		return O;
	}

	/** A value of one of the last hits a pawn keeps (xPawn.HitFX). */
	static uint8* GetHitFX(FUSObject* O, int32 Index, const TCHAR* Name)
	{
		const FUSProperty* All = O && O->Data ? O->FindProperty(TEXT("HitFX")) : nullptr;
		const FUSProperty* P = All && All->Struct && Index >= 0 && Index < All->ArrayDim ? All->Struct->FindPropertyByName(FName(Name)) : nullptr;
		return P ? O->Data + All->Offset + Index * All->ElementSize + P->Offset : nullptr;
	}

	/** Those that came since the last time. */
	void ShowHitFX(FUSObject* O)
	{
		Call(O, TEXT("ProcessHitFX"), nullptr);
		Settle();
		++NumRun;
	}

	/** Runs code of an actor, and remembers when it fails. */
	void Guard(FUSObject* O, TFunctionRef<void()> Run)
	{
		const FUSClass* Class = O->Class;
		const uint64 Aborts = USVM::GStatAborts;
		Run();
		if (USVM::GStatAborts != Aborts && ++Errors.FindOrAdd(Class) == MaxErrors)
		{
			UE_LOG(LogOpenUT2k4, Warning, TEXT("ScriptEffects: %s fails, it is not run any more"), *Class->GetPathName());
		}
	}

	void Call(FUSObject* O, FName Name, TFunction<void(FUSParms&)> Fill)
	{
		FUSFunction* F = O ? USVM::FindFunction(O, Name) : nullptr;
		if (!F)
		{
			return;
		}
		Guard(O, [&]()
		{
			FUSParms Parms(F);
			if (Fill)
			{
				Fill(Parms);
			}
			Parms.Call(O);
		});
	}

	/** An actor of a class as it is described, none of whose code ran yet. */
	FUSObject* Make(FUSClass* Class, const FActor& Actor)
	{
		FUSObject* O = ConstructObject(Class, Level->Outer);
		if (!O)
		{
			return nullptr;
		}
		const FUSEngineProps& P = USProps();
		P.Level.Set<FUSObject*>(O, Level);
		P.XLevel.Set<FUSObject*>(O, XLevel);
		P.Location.Set<FUSVector>(O, USUnits::ToUE2(Actor.Location));
		P.Rotation.Set<FUSRotator>(O, USUnits::ToUE2(Actor.Rotation));
		P.Velocity.Set<FUSVector>(O, USUnits::ToUE2(Actor.Velocity));
		P.SetInitialVolume(O, P.PhysicsVolumeAt(Level, Actor.Location));
		P.Tag.Set<FName>(O, Class->Name);
		P.Instigator.Set<FUSObject*>(O, IsPawn(Actor.Instigator) ? GetPawn(Actor.Instigator) : nullptr);
		Put<float>(O, TEXT("LastRenderTime"), float(Actor.LastSeen));
		Put<uint32>(O, TEXT("bGameRelevant"), 1u); // (no mutator here to ask: Actor.PreBeginPlay)
		for (const TPair<FName, FString>& Value : Actor.Values)
		{
			PutText(O, Value.Key, Value.Value);
		}
		return O;
	}

	/** The same for what the effects consist of. Whatever would take part in the game is not made. */
	FUSObject* MakeEffect(FUSClass* Class, const FActor& Actor)
	{
		if (!Class || !Class->EnsureLoaded() || (Class->ClassFlags & USFlags::CLASS_Abstract) || !Class->IsChildOf(FUSRuntime::Get().ActorClass))
		{
			return nullptr;
		}
		static const FName Others[] = { TEXT("Projectile"), TEXT("Pawn"), TEXT("Controller"), TEXT("Inventory"), TEXT("Pickup"), TEXT("Info"), TEXT("NavigationPoint"), TEXT("ShadowProjector") };
		for (const FName Other : Others)
		{
			if (Class->GetDefaultObject()->IsA(Other))
			{
				return nullptr;
			}
		}
		FUSObject* O = Make(Class, Actor);
		if (!O)
		{
			return nullptr;
		}
		USProps().Role.Set<uint8>(O, UE2_ROLE_Authority);
		USActors::InstanceSubobjects(O, TEXT("Emitters"));
		return O;
	}

	/** Its first events. */
	void Begin(FUSObject* O)
	{
		Actors.Add(O);
		Fresh.Add(O);
		Guard(O, [O]() { USActors::BeginPlay(O); });
	}

	void Remove(FUSObject* O)
	{
		Visuals.Forget(O);
		USActors::SetBase(O, nullptr);
		Actors.Remove(O);
		Fresh.Remove(O);
		if (const int32* Key = Held.FindKey(O))
		{
			Held.Remove(*Key);
		}
		for (auto It = Kept.CreateIterator(); It; ++It)
		{
			if (It.Value().Object == O)
			{
				It.RemoveCurrent();
			}
		}
		if (const FGunBody* Gun = Guns.Find(O))
		{
			if (Gun->Hum.IsValid())
			{
				Gun->Hum->Destroy();
			}
			Guns.Remove(O);
		}
		if (Turrets.Remove(O) > 0)
		{
			for (auto It = Pawns.CreateIterator(); It; ++It)
			{
				if (It.Value() == O)
				{
					It.RemoveCurrent();
				}
			}
		}
		for (TPair<FUSObject*, FUSObject*>& Turret : Turrets)
		{
			Turret.Value = Turret.Value == O ? nullptr : Turret.Value;
		}
		MarkPendingKill(O);
	}

	FUSObject* FindTurret(const AArenaAS_Turret& Turret) const
	{
		FUSObject* O = Pawns.FindRef(&Turret);
		return Turrets.Contains(O) ? O : nullptr;
	}

	/** What stands for a turret comes to life, and its weapon's attachment with it (Weapon.AttachToPawn). Null: it is none. */
	FUSObject* StartTurret(const AArenaAS_Turret& Turret)
	{
		static const FName Kind(TEXT("ASVehicle"));
		FUSObject* O = GetPawn(&Turret);
		if (!O || !O->IsA(Kind))
		{
			return nullptr;
		}
		Turrets.Add(O, nullptr);
		Put<FUSRotator>(O, TEXT("OriginalRotation"), USUnits::ToUE2(Turret.GetActorRotation()));
		Put<uint8>(O, TEXT("AmbientGlow"), Turret.GetTurretDesc().Glow[0]); // (ASVehicleFactory.VehicleAmbientGlow)
		Begin(O);
		const FString& Attachment = Turret.GetTurretDesc().AttachmentClass;
		FActor Actor;
		Actor.Location = Turret.GetActorLocation();
		Actor.Rotation = Turret.GetAim();
		Actor.Instigator = &Turret;
		if (FUSObject* Gun = Attachment.IsEmpty() ? nullptr : MakeEffect(FindClass(Attachment), Actor))
		{
			Turrets.Add(O, Gun);
			USProps().SetActorOwner(Gun, O);
			Begin(Gun);
			// (InitFor asks for the weapon, of which only its holder counts; a ball turret's gets its shield there)
			if (FUSObject* Weapon = ConstructObject(FindClass(TEXT("Engine.Inventory")), Level->Outer))
			{
				Put<FUSObject*>(Weapon, TEXT("Instigator"), O);
				Call(Gun, TEXT("InitFor"), [Weapon](FUSParms& Parms) { Parms.Object(Weapon); });
				MarkPendingKill(Weapon);
			}
			Call(Gun, TEXT("SetBase"), [O](FUSParms& Parms) { Parms.Object(O); });
		}
		return O;
	}

	void DropTurret(FUSObject* O)
	{
		Destroy(Turrets.FindRef(O));
		Destroy(O);
	}

	/** The game is done with what is held here. */
	void Destroy(FUSObject* O)
	{
		TGuardValue<FUSObject*> Guarded(Closing, O);
		DestroyActor(O);
	}

	/** It has nothing to do from now on but to be seen, until its time is over. */
	static bool IsIdle(FUSObject* O)
	{
		const FUSEngineProps& P = USProps();
		if (P.TimerRate.Get<float>(O) > 0.f || P.Physics.Get<uint8>(O) != UE2_PHYS_None || P.Base.Get<FUSObject*>(O)
			|| (O->StateFrame && (O->StateFrame->Code || O->StateFrame->LatentAction != USLatent::None)))
		{
			return false;
		}
		// (what Engine.Actor has of them is empty)
		for (const TCHAR* Name : { TEXT("Tick"), TEXT("Destroyed") })
		{
			const FUSFunction* F = USVM::FindFunction(O, FName(Name));
			if (F && F->GetOwnerClass() != FUSRuntime::Get().ActorClass)
			{
				return false;
			}
		}
		return true;
	}

	/** It is kept, and told in every frame what it needs (the ball's trail: where it is). */
	bool IsTold(const FUSObject* O) const
	{
		for (const TPair<int32, FKept>& Effect : Kept)
		{
			if (Effect.Value.Object == O)
			{
				return true;
			}
		}
		return false;
	}

	/** Another one's code can still change it. */
	bool IsKnown(const FUSObject* O) const
	{
		bool bKnown = false;
		for (const FUSObject* Other : GetObjects())
		{
			if (Other == O || Other->Outer == O || Other->IsPendingKill() || !Other->Data || !Other->Class)
			{
				continue;
			}
			for (const FUSProperty* P : Other->Class->RefProps)
			{
				P->VisitReferences(Other->Data + P->Offset, [O, &bKnown](const FUSObject* Ref) { bKnown |= Ref == O; });
			}
			if (bKnown)
			{
				return true;
			}
		}
		return false;
	}

	/** Shows what came with the last code run. What needs no script any more goes on without its script actor. */
	void Settle()
	{
		for (FUSObject* O : TArray<FUSObject*>(MoveTemp(Fresh)))
		{
			if (O->IsPendingKill())
			{
				continue;
			}
			const bool bShown = Visuals.Show(O, [this](FUSObject* Other) { return GetBody(Other); });
			if (!Turrets.Contains(O) && !IsTold(O) && IsIdle(O) && !IsKnown(O) && (!bShown || Visuals.Release(O)))
			{
				Actors.Remove(O);
				for (FUSObject* Own : GetObjects())
				{
					if (Own->Outer == O)
					{
						MarkPendingKill(Own);
					}
				}
				MarkPendingKill(O);
			}
		}
		Fresh.Reset();
		CleanupDestroyed();
	}

	/** What stood for a pawn or a vehicle does so no longer. */
	void Forget(FUSObject* O)
	{
		if (FSmoke Smoke; Smokes.RemoveAndCopyValue(O, Smoke))
		{
			Smoke.Share = 1.f;
			ShowSmoke(O, Smoke);
		}
		StopDriving(O);
		EndDissolving(O);
		Torn.Remove(O);
		Records.Remove(O);
		for (FUSObject* Own : GetObjects())
		{
			if (Own->Outer == O)
			{
				MarkPendingKill(Own);
			}
		}
		MarkPendingKill(O);
	}

	/** What the scripts may ask of the level and its player. */
	void Refresh()
	{
		UWorld* W = World.Get();
		if (!W)
		{
			return;
		}
		const FUSEngineProps& P = USProps();
		TimeSeconds = float(W->GetTimeSeconds());
		P.TimeSeconds.Set<float>(Level, TimeSeconds);
		P.TimeDilation.Set<float>(Level, W->GetWorldSettings()->TimeDilation);
		const int32 Detail = FMath::Clamp(UArenaUserSettings::Get()->EffectsDetail, 0, 2);
		Put<uint8>(Level, TEXT("DetailMode"), uint8(Detail));
		Put<float>(Level, TEXT("DecalStayScale"), float(Detail)); // (UT2004's menu, Decal Stay: Low, Normal, High are 0, 1, 2)
		TArray<FUSObject*> Orphans;
		for (auto It = Pawns.CreateIterator(); It; ++It)
		{
			if (const AActor* Pawn = It.Key().Get())
			{
				Place(It.Value(), *Pawn);
			}
			else if (Turrets.Contains(It.Value()))
			{
				Orphans.Add(It.Value());
			}
			else
			{
				FUSObject* O = It.Value();
				It.RemoveCurrent();
				Forget(O);
			}
		}
		for (FUSObject* O : Orphans)
		{
			DropTurret(O);
		}
		const APlayerController* PC = W->GetFirstPlayerController();
		if (!PC || !PC->PlayerCameraManager)
		{
			return;
		}
		const FVector Eye = PC->PlayerCameraManager->GetCameraLocation();
		const AActor* const Seen = AArenaPlaceView::GetWatched(W);
		FUSObject* Own = PC->GetPawn() ? GetPawn(PC->GetPawn()) : nullptr;
		P.Location.Set<FUSVector>(Player, USUnits::ToUE2(Eye));
		P.Rotation.Set<FUSRotator>(Player, USUnits::ToUE2(PC->PlayerCameraManager->GetCameraRotation()));
		P.ControllerPawn.Set<FUSObject*>(Player, Own);
		// (a turret of ours aims itself: with a player in control its code would do that, and look through the player's eyes)
		P.PawnController.Set<FUSObject*>(Own, Turrets.Contains(Own) ? nullptr : Player);
		Put<FUSObject*>(Player, TEXT("ViewTarget"), IsPawn(Seen) ? GetPawn(Seen) : Player);
		const AArenaCharacter* Self = Cast<AArenaCharacter>(PC->GetPawn());
		Put<uint32>(Player, TEXT("bBehindView"), Self && Seen == Self && !Self->IsViewedInFirstPerson() ? 1u : 0u);
		P.SetFogAt(Level, Eye);
	}

	static bool IsPawn(const AActor* Actor)
	{
		return Actor && (ArenaHits::IsPawn(Actor) || Actor->IsA<AUE2NetVehicle>() || Actor->IsA<AArenaONS_VehicleWreck>());
	}

	void Place(FUSObject* O, const AActor& Pawn)
	{
		const FUSEngineProps& P = USProps();
		const AArenaCharacter* const Figure = Cast<AArenaCharacter>(&Pawn);
		if (FUSObject* Now = Figure ? P.PhysicsVolumeOf(Level, Figure->GetVolume()) : P.PhysicsVolumeAt(Level, Pawn.GetActorLocation()); Now && Now != P.PhysicsVolume.Get<FUSObject*>(O))
		{
			P.PhysicsVolume.Set<FUSObject*>(O, Now);
			Call(O, TEXT("PhysicsVolumeChange"), [Now](FUSParms& Parms) { Parms.Object(Now); }); // (water puts out what burns)
		}
		const AArenaAS_Turret* Turret = Cast<AArenaAS_Turret>(&Pawn);
		FVector Location;
		FRotator Rotation;
		GetPlaceOf(Pawn, Location, Rotation);
		P.Location.Set<FUSVector>(O, USUnits::ToUE2(Location));
		P.Rotation.Set<FUSRotator>(O, USUnits::ToUE2(Rotation));
		P.Velocity.Set<FUSVector>(O, USUnits::ToUE2(Pawn.GetVelocity()));
		if (Turret)
		{
			Put<uint8>(O, TEXT("Team"), uint8(FMath::Clamp(Turret->GetTeam(), 0, 255)));
		}
		const AActor* Shown = Visuals.Find(O);
		Put<float>(O, TEXT("LastRenderTime"), float(GetLastSeen(Shown ? *Shown : Pawn)));
	}

	/** What stands for a pawn: it has its place, and its controller if that is the player's. */
	FUSObject* GetPawn(const AActor* Pawn)
	{
		if (FUSObject* const* Known = Pawns.Find(Pawn))
		{
			return *Known;
		}
		static const FName Kind(TEXT("Pawn"));
		FUSClass* Class = FindClass(GetClassOf(*Pawn));
		while (Class && Errors.FindRef(Class) >= MaxErrors)
		{
			Class = Class->GetSuperClass(); // (that of a mod fails: then it bleeds as what it comes from does)
		}
		if (!Class || !Class->GetDefaultObject()->IsA(Kind))
		{
			Class = FUSRuntime::Get().FindClass(Pawn->IsA<ACharacter>() ? TEXT("XGame.xPawn") : TEXT("Engine.Vehicle"));
		}
		FUSObject* O = ConstructObject(Class, Level->Outer);
		if (O)
		{
			const FUSEngineProps& P = USProps();
			P.Level.Set<FUSObject*>(O, Level);
			P.XLevel.Set<FUSObject*>(O, XLevel);
			P.Role.Set<uint8>(O, UE2_ROLE_SimulatedProxy);
			P.SetInitialVolume(O, Volume);
			P.Instigator.Set<FUSObject*>(O, O);
			Pawns.Add(Pawn, O);
			Place(O, *Pawn);
		}
		return O;
	}

	const AActor* GetNative(const FUSObject* O) const
	{
		for (const TPair<TWeakObjectPtr<const AActor>, FUSObject*>& Pair : Pawns)
		{
			if (Pair.Value == O)
			{
				return Pair.Key.Get();
			}
		}
		return nullptr;
	}

	/** What shows such an actor of the game. */
	USceneComponent* GetBody(const FUSObject* O) const
	{
		if (const FGunBody* Gun = Guns.Find(O))
		{
			return Gun->Body.Get();
		}
		const AActor* Pawn = Turrets.Contains(O) ? nullptr : GetNative(O);
		return Pawn ? GetBodyOf(*Pawn) : nullptr;
	}

	/** The same for those too that are shown here. */
	USceneComponent* GetShownBody(FUSObject* O) const
	{
		USceneComponent* Body = GetBody(O);
		return Body ? Body : Visuals.FindBody(O);
	}
};

// ---------------------------------------------------------------------------------------------
// UArenaScriptEffects
// ---------------------------------------------------------------------------------------------

UArenaScriptEffects* UArenaScriptEffects::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UArenaScriptEffects>() : nullptr;
}

bool UArenaScriptEffects::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

UArenaScriptEffects::FScripts* UArenaScriptEffects::GetScripts()
{
	if (CVarEnabled.GetValueOnGameThread() == 0 || GetWorld()->GetNetMode() == NM_DedicatedServer)
	{
		return nullptr;
	}
	if (!bTried)
	{
		bTried = true;
		const double Begin = FPlatformTime::Seconds();
		TSharedPtr<FScripts> Made = MakeShared<FScripts>(*GetWorld());
		if (Made->Init())
		{
			Scripts = Made;
		}
		UE_LOG(LogOpenUT2k4, Log, TEXT("ScriptEffects: %s (%.1f ms)"), Scripts ? TEXT("UT2004's own code runs") : TEXT("no script packages"), (FPlatformTime::Seconds() - Begin) * 1000.0);
	}
	return Scripts.Get();
}

bool UArenaScriptEffects::RunProjectile(const FActor& Projectile, EHappens What, const FVector& Normal, const AActor* Other, bool bGoesOn, int32& Held, FAfter* After)
{
	FScripts* S = Projectile.Class.IsEmpty() ? nullptr : GetScripts();
	return S && S->RunProjectile(Projectile, What, Normal, Other, bGoesOn, Held, After);
}

double UArenaScriptEffects::GetLastSeen(const AActor& Actor)
{
	double Last = -1000.0;
	Actor.ForEachComponent<UPrimitiveComponent>(false, [&Last](const UPrimitiveComponent* Comp)
	{
		Last = FMath::Max(Last, double(Comp->GetLastRenderTimeOnScreen()));
	});
	return Last;
}

UArenaScriptEffects::FAfter UArenaScriptEffects::Happen(FUSObject& Projectile, const FActor& Now, EHappens What, const FVector& Normal, FUSObject* Other, FUSObject& Level)
{
	const FUSEngineProps& P = USProps();
	FUSObject* O = &Projectile;
	const FUSVector N(Normal), Here = USUnits::ToUE2(Now.Location);
	P.Location.Set<FUSVector>(O, Here);
	P.Rotation.Set<FUSRotator>(O, USUnits::ToUE2(Now.Rotation));
	P.Velocity.Set<FUSVector>(O, USUnits::ToUE2(Now.Velocity));
	P.PhysicsVolume.Set<FUSObject*>(O, P.PhysicsVolumeAt(&Level, Now.Location));
	Put<float>(O, TEXT("LastRenderTime"), float(Now.LastSeen));
	const float Life = P.LifeSpan.Get<float>(O), Size = P.DrawScale.Get<float>(O);
	const FUSRotator Turn = P.Rotation.Get<FUSRotator>(O);
	O->World->Refused = nullptr;
	const auto Run = [O](const TCHAR* Name, TFunctionRef<void(FUSParms&)> Fill)
	{
		if (FUSFunction* F = USVM::FindFunction(O, FName(Name)))
		{
			FUSParms Parms(F);
			Fill(Parms);
			Parms.Call(O);
		}
	};
	switch (What)
	{
	case EHappens::Wall:
		Run(TEXT("HitWall"), [&](FUSParms& Parms) { Parms.Vector(N).Object(Other ? Other : &Level); });
		break;
	case EHappens::Touch:
		Run(TEXT("ProcessTouch"), [&](FUSParms& Parms) { Parms.Object(Other ? Other : &Level).Vector(Here); });
		break;
	case EHappens::Explode:
		Run(TEXT("Explode"), [&](FUSParms& Parms) { Parms.Vector(Here).Vector(N); });
		break;
	case EHappens::Land:
		Run(TEXT("Landed"), [&](FUSParms& Parms) { Parms.Vector(N); });
		break;
	case EHappens::BlowUp:
		Run(TEXT("BlowUp"), [&](FUSParms& Parms) { Parms.Vector(Here); });
		break;
	case EHappens::Timer:
		if (P.bTimerLoop.Get<uint32>(O) == 0)
		{
			P.TimerRate.Set<float>(O, 0.f);
		}
		P.TimerCounter.Set<float>(O, 0.f);
		Run(TEXT("Timer"), [](FUSParms&) {});
		break;
	case EHappens::Combo:
		Run(TEXT("SuperExplosion"), [](FUSParms&) {});
		break;
	case EHappens::Merge:
		Run(TEXT("MergeWithGlob"), [](FUSParms& Parms) { Parms.Int(1); });
		break;
	case EHappens::Gone:
		break;
	}
	FAfter After;
	After.bGone = O->IsPendingKill();
	After.bEnds = After.bGone || O->World->Refused == O;
	After.bRides = Other && Other != &Level && P.Base.Get<FUSObject*>(O) == Other;
	After.Velocity = USUnits::FromUE2(P.Velocity.Get<FUSVector>(O));
	After.Physics = P.Physics.Get<uint8>(O);
	After.bBounces = Read<uint32>(O, TEXT("bBounce"), 0u) != 0;
	if (const FUSRotator NewTurn = P.Rotation.Get<FUSRotator>(O); NewTurn != Turn)
	{
		After.Turn = USUnits::FromUE2(NewTurn);
	}
	if (const float NewSize = P.DrawScale.Get<float>(O); NewSize != Size)
	{
		After.DrawScale = NewSize;
	}
	const float NewLife = P.LifeSpan.Get<float>(O);
	After.LifeSpan = NewLife != Life ? NewLife : 0.f;
	const float Rate = P.TimerRate.Get<float>(O);
	After.Timer = Rate > 0.f ? FMath::Max(Rate - P.TimerCounter.Get<float>(O), 0.01f) : 0.f;
	return After;
}

void UArenaScriptEffects::Drop(int32& Held)
{
	if (Held != 0 && Scripts)
	{
		Scripts->Drop(Held);
	}
	Held = 0;
}

void UArenaScriptEffects::Carry(int32 Held, const FVector& Location)
{
	if (FUSObject* O = Held != 0 && Scripts ? Scripts->FindHeld(Held) : nullptr)
	{
		Scripts->MoveTo(O, Location);
	}
}

void UArenaScriptEffects::SetValue(int32 Held, FName Property, const FString& Value)
{
	if (FUSObject* O = Held != 0 && Scripts ? Scripts->FindHeld(Held) : nullptr)
	{
		Scripts->SetValue(O, Property, Value);
	}
}

bool UArenaScriptEffects::Spawn(const FActor& Actor, TConstArrayView<FCall> Then)
{
	FScripts* S = Actor.Class.IsEmpty() ? nullptr : GetScripts();
	return S && S->Spawn(Actor, Then);
}

bool UArenaScriptEffects::Keep(const FActor& Actor, int32& Held, FTell&& Tell)
{
	FScripts* S = Actor.Class.IsEmpty() ? nullptr : GetScripts();
	return S && S->Keep(Actor, Held, MoveTemp(Tell));
}

bool UArenaScriptEffects::IsKept(int32 Held) const
{
	return Held != 0 && Scripts && Scripts->IsKept(Held);
}

void UArenaScriptEffects::LetGo(int32& Held)
{
	if (Held != 0 && Scripts)
	{
		Scripts->LetGo(Held);
	}
	Held = 0;
}

bool UArenaScriptEffects::SpawnAt(const UObject* WorldContext, const FString& Class, const FVector& Location, const FRotator& Rotation, const AActor* Instigator)
{
	UArenaScriptEffects* Effects = Get(WorldContext);
	FActor Actor;
	Actor.Class = Class;
	Actor.Location = Location;
	Actor.Rotation = Rotation;
	Actor.Instigator = Instigator;
	return Effects && Effects->Spawn(Actor);
}

void UArenaScriptEffects::Aim(FUSObject& Gun, const FGun& Now)
{
	if (!Now.Body)
	{
		return;
	}
	const FUSEngineProps& P = USProps();
	const FQuat Turn = Now.Body->GetComponentQuat();
	P.Location.Set<FUSVector>(&Gun, USUnits::ToUE2(Now.Body->GetComponentLocation()));
	P.Rotation.Set<FUSRotator>(&Gun, USUnits::ToUE2(Turn.Rotator()));
	Put<FUSRotator>(&Gun, TEXT("CurrentAim"), USUnits::ToUE2(Turn.UnrotateVector(Now.Direction).Rotation()));
	Put<FUSVector>(&Gun, TEXT("CurrentHitLocation"), USUnits::ToUE2(Now.Target));
	Put<uint32>(&Gun, TEXT("bCorrectAim"), Now.bOnTarget ? 1u : 0u);
	if (const float Off = Now.Side != 0.0 ? Read<float>(&Gun, TEXT("DualFireOffset"), 0.f) : 0.f; Off != 0.f)
	{
		Put<float>(&Gun, TEXT("DualFireOffset"), FMath::Abs(Off) * float(Now.Side));
	}
}

bool UArenaScriptEffects::RunGun(const FGun& Gun, EFires What, int32& Held, const FVector& Normal, const AActor* Other)
{
	FScripts* S = Gun.Class.IsEmpty() ? nullptr : GetScripts();
	return S && S->RunGun(Gun, What, Held, Normal, Other);
}

bool UArenaScriptEffects::TellGun(const FGun& Gun, FName Function, int32& Held)
{
	FScripts* S = Gun.Class.IsEmpty() ? nullptr : GetScripts();
	return S && S->TellGun(Gun, Function, Held);
}

bool UArenaScriptEffects::Explode(const AActor& Vehicle, bool bGone, bool* bHides)
{
	FScripts* S = GetScripts();
	return S && S->Explode(Vehicle, bGone, bHides);
}

bool UArenaScriptEffects::Drive(const AActor& Vehicle, const FArenaDrive& Now)
{
	FScripts* S = Now.bDriving || Scripts ? GetScripts() : nullptr;
	return S && S->Drive(Vehicle, Now);
}

const TMap<FName, FQuat>* UArenaScriptEffects::GetTurns(const AActor& Vehicle) const
{
	return Scripts ? Scripts->GetTurns(Vehicle) : nullptr;
}

void UArenaScriptEffects::SetHealth(const AActor& Vehicle, float Share)
{
	if (FScripts* S = Share < 1.f || Scripts ? GetScripts() : nullptr)
	{
		S->SetHealth(Vehicle, Share);
	}
}

float UArenaScriptEffects::GetFireDamage(const AActor& Vehicle) const
{
	return Scripts ? Scripts->GetFireDamage(Vehicle) : 0.f;
}

void UArenaScriptEffects::Bump(const AActor& Vehicle)
{
	if (FScripts* S = GetScripts())
	{
		S->Bump(Vehicle);
	}
}

bool UArenaScriptEffects::GetWreckRules(const AActor& Vehicle, FWreckRules& Out)
{
	FScripts* S = GetScripts();
	return S && S->GetWreckRules(Vehicle, Out);
}

bool UArenaScriptEffects::GetVehicleRules(const AActor& Vehicle, FArenaVehicleRules& Out)
{
	FScripts* const S = GetScripts();
	return S && S->GetVehicleRules(Vehicle, Out);
}

FString UArenaScriptEffects::GetVehicleName(const FString& Class)
{
	FScripts* S = Class.IsEmpty() ? nullptr : GetScripts();
	return S ? S->GetVehicleName(Class) : FString();
}

bool UArenaScriptEffects::RunTurret(const AArenaAS_Turret& Turret, ETurret What, const FHitResult* Hit)
{
	FScripts* S = What == ETurret::Gone ? Scripts.Get() : GetScripts();
	return S && S->RunTurret(Turret, What, Hit);
}

bool UArenaScriptEffects::ShowsTurret(const AArenaAS_Turret& Turret) const
{
	return Scripts && Scripts->ShowsTurret(Turret);
}

bool UArenaScriptEffects::IsTurretSettled(const AArenaAS_Turret& Turret) const
{
	return Scripts && Scripts->IsTurretSettled(Turret);
}

void UArenaScriptEffects::HitTurret(const AArenaAS_Turret& Turret, const FString& DamageType, const FVector* Shield)
{
	if (Scripts)
	{
		Scripts->HitTurret(Turret, DamageType, Shield);
	}
}

FString UArenaScriptEffects::GetClassOf(const AActor& Pawn)
{
	const auto OfVehicle = [](EArenaONS_VehicleType Type)
	{
		const ArenaArtVehicles::FVehicleArt* Art = ArenaArtVehicles::Find(Type);
		return Art && Art->UE2Class ? Art->UE2Class : TEXT("Engine.Vehicle");
	};
	if (const AUE2NetVehicle* Net = Cast<AUE2NetVehicle>(&Pawn))
	{
		return Net->UE2Class;
	}
	if (const AArenaONS_Vehicle* Vehicle = Cast<AArenaONS_Vehicle>(&Pawn))
	{
		return OfVehicle(Vehicle->GetVehicleType());
	}
	if (const AArenaONS_VehicleWreck* Wreck = Cast<AArenaONS_VehicleWreck>(&Pawn))
	{
		return OfVehicle(Wreck->GetVehicleType());
	}
	if (const AArenaINV_Monster* Monster = Cast<AArenaINV_Monster>(&Pawn))
	{
		return Monster->GetDef().UE2Class;
	}
	if (const AUE2NetPawn* Net = Cast<AUE2NetPawn>(&Pawn); Net && !Net->UE2Class.IsEmpty())
	{
		return Net->UE2Class;
	}
	if (const AArenaAS_Turret* Turret = Cast<AArenaAS_Turret>(&Pawn))
	{
		return Turret->GetTurretDesc().ClassPath;
	}
	if (const AArenaONS_VehicleSeat* Seat = Cast<AArenaONS_VehicleSeat>(&Pawn))
	{
		const FArenaVehicleArms* const Arms = Seat->GetVehicle() ? &Seat->GetVehicle()->GetArms() : nullptr;
		return Arms && Arms->Seats.IsValidIndex(Seat->GetSeatIndex()) && !Arms->Seats[Seat->GetSeatIndex()].Class.IsEmpty() ? Arms->Seats[Seat->GetSeatIndex()].Class : TEXT("Onslaught.ONSWeaponPawn");
	}
	return Pawn.IsA<AArenaGuidedWarhead>() ? TEXT("XWeapons.RedeemerWarhead") : Pawn.IsA<ACharacter>() ? TEXT("XGame.xPawn") : TEXT("Engine.Vehicle");
}

void UArenaScriptEffects::GetPlaceOf(const AActor& Pawn, FVector& OutLocation, FRotator& OutRotation)
{
	const AArenaAS_Turret* const Turret = Cast<AArenaAS_Turret>(&Pawn);
	const AArenaCharacter* const Figure = Cast<AArenaCharacter>(&Pawn);
	const USceneComponent* const Body = Pawn.IsA<ACharacter>() ? nullptr : GetBodyOf(Pawn);
	OutLocation = Body ? Body->GetComponentLocation() : Figure ? Figure->GetPlace() : Pawn.GetActorLocation();
	OutRotation = Turret ? Turret->GetAim() : Body ? Body->GetComponentRotation() : Figure ? Figure->GetBodyRotation() : Pawn.GetActorRotation();
}

void UArenaScriptEffects::PlaceWarhead(FUSObject& Object, const AArenaGuidedWarhead& Warhead)
{
	const FUSEngineProps& P = USProps();
	const FVector& Velocity = Warhead.GetVelUU();
	const FRotator Way = Warhead.GetActorRotation();
	FUSRotator Lean = USUnits::ToUE2(FRotator(Way.Pitch, Way.Yaw, 0.0));
	Lean.Roll = FMath::RoundToInt32(Warhead.GetBankingDeg() * 65536.f / 360.f);
	P.Location.Set<FUSVector>(&Object, USUnits::ToUE2(Warhead.GetActorLocation()));
	P.Rotation.Set<FUSRotator>(&Object, Lean);
	P.Velocity.Set<FUSVector>(&Object, FUSVector(Velocity));
	Put<uint32>(&Object, TEXT("bStaticScreen"), Warhead.IsStaticScreen() ? 1u : 0u);
	const auto Part = [](FUSObject* Of, const TCHAR* Name)
	{
		FUSObject* const Its = Of && FUSRuntime::Get().MaterializePlaceholder(Of) ? Read<FUSObject*>(Of, Name) : nullptr;
		return Its && FUSRuntime::Get().MaterializePlaceholder(Its) ? Its : nullptr;
	};
	if (FUSObject* const Ring = Part(Part(&Object, TEXT("OuterScopeShader")), TEXT("Diffuse")); Ring && Ring->IsA(TEXT("TexRotator")))
	{
		FUSRotator Turned = Read<FUSRotator>(Ring, TEXT("Rotation"));
		Turned.Yaw = Lean.Roll;
		Put<FUSRotator>(Ring, TEXT("Rotation"), Turned);
	}
	if (FUSObject* const Strip = Part(Part(Part(&Object, TEXT("AltitudeFinalBlend")), TEXT("Material")), TEXT("Diffuse")); Strip && Strip->IsA(TEXT("VariableTexPanner")))
	{
		const float Most = Read<float>(&Object, TEXT("MaxAltitudePanRate"), 10.f);
		Put<float>(Strip, TEXT("PanRate"), FMath::Clamp(float(Velocity.Z) * Read<float>(&Object, TEXT("VelocityToAltitudePanRate"), 0.00175f), -Most, Most));
	}
}

bool UArenaScriptEffects::Wound(const ACharacter& Victim, const FWound& Wound, FGlow& OutGlow)
{
	FScripts* S = Wound.DamageType.IsEmpty() ? nullptr : GetScripts();
	return S && S->Wound(Victim, Wound, OutGlow);
}

FUSObject* UArenaScriptEffects::GetPawn(const ACharacter& Pawn)
{
	FScripts* S = GetScripts();
	return S ? S->GetFigure(Pawn) : nullptr;
}

bool UArenaScriptEffects::RunPawn(const ACharacter& Pawn, FName Function, TFunctionRef<void(FUSParms&)> Fill)
{
	FScripts* S = GetScripts();
	return S && S->RunPawn(Pawn, Function, Fill, false);
}

bool UArenaScriptEffects::RunPawn(const ACharacter& Pawn, FName Function)
{
	return RunPawn(Pawn, Function, [](FUSParms&) {});
}

bool UArenaScriptEffects::RunPawnAsGame(const ACharacter& Pawn, FName Function, TFunctionRef<void(FUSParms&)> Fill)
{
	FScripts* S = GetScripts();
	return S && S->RunPawn(Pawn, Function, Fill, true);
}

bool UArenaScriptEffects::RunPawnAsGame(const ACharacter& Pawn, FName Function)
{
	return RunPawnAsGame(Pawn, Function, [](FUSParms&) {});
}

void UArenaScriptEffects::TellPawn(const ACharacter& Pawn, const FArenaAnimNotify& Event, bool bAsGame)
{
	if (FScripts* S = GetScripts())
	{
		S->TellPawn(Pawn, Event, bAsGame);
	}
}

void UArenaScriptEffects::Strike(const ACharacter& Body, const FVector& At, const FVector& Speed, const FVector& Normal)
{
	if (FScripts* S = GetScripts())
	{
		S->Strike(Body, At, Speed, Normal);
	}
}

void UArenaScriptEffects::Step(const ACharacter& Pawn)
{
	if (FScripts* S = GetScripts())
	{
		S->Step(Pawn);
	}
}

bool UArenaScriptEffects::Cry(const ACharacter& Pawn, ECry What, float Volume)
{
	FScripts* S = GetScripts();
	return S && S->Cry(Pawn, What, Volume);
}

void UArenaScriptEffects::Gasp(const ACharacter& Pawn, float Breath)
{
	if (FUSObject* O = GetPawn(Pawn))
	{
		Put<float>(O, TEXT("BreathTime"), Breath);
		RunPawnAsGame(Pawn, TEXT("Gasp"));
	}
}

bool UArenaScriptEffects::ShowHits(const ACharacter& Victim, TConstArrayView<FHitFX> Hits, float Health, const FString& GibGroup)
{
	FScripts* S = Hits.IsEmpty() ? nullptr : GetScripts();
	return S && S->ShowHits(Victim, Hits, Health, GibGroup);
}

void UArenaScriptEffects::HandOver(const AActor& From, const AActor& To)
{
	if (Scripts)
	{
		Scripts->HandOver(From, To);
	}
}

ArenaRagdoll::FThrow UArenaScriptEffects::GetDeathThrow(const FString& DamageType)
{
	FScripts* S = DamageType.IsEmpty() ? nullptr : GetScripts();
	return S ? S->GetDeathThrow(DamageType) : ArenaRagdoll::FThrow();
}

bool UArenaScriptEffects::IsTorn(const AActor& Body) const
{
	return Scripts && Scripts->IsTorn(Body);
}

bool UArenaScriptEffects::IsHidden(const AActor& Body) const
{
	return Scripts && Scripts->IsHidden(Body);
}

UArenaScriptEffects::FBodyTimes UArenaScriptEffects::GetBodyTimes(const ACharacter& Body)
{
	FScripts* S = GetScripts();
	return S ? S->GetBodyTimes(Body) : FBodyTimes();
}

bool UArenaScriptEffects::Dissolve(const ACharacter& Body, TArray<FString>& OutSkins)
{
	FScripts* S = GetScripts();
	return S && S->Dissolve(Body, OutSkins);
}

uint8 UArenaScriptEffects::Fade(const ACharacter& Body, float Life, float DeltaSeconds, TWeakObjectPtr<AArenaAmbientSound>& Hum)
{
	return Scripts ? Scripts->Fade(Body, Life, DeltaSeconds, Hum) : 0;
}

void UArenaScriptEffects::EndDissolving(const ACharacter& Body)
{
	if (Scripts)
	{
		Scripts->EndDissolving(Body);
	}
}

bool UArenaScriptEffects::Burst(const ACharacter& Victim, const FString& DamageType, const FString& GibGroup)
{
	FScripts* S = GetScripts();
	return S && S->Burst(Victim, DamageType, GibGroup);
}

UArenaScriptEffects::FGlow UArenaScriptEffects::GetDeathGlow(const FString& DamageType)
{
	FScripts* S = DamageType.IsEmpty() ? nullptr : GetScripts();
	return S ? S->GetDeathGlow(DamageType) : FGlow();
}

FString UArenaScriptEffects::Describe() const
{
	return Scripts ? Scripts->Describe() : FString(TEXT("off"));
}

void UArenaScriptEffects::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (Scripts)
	{
		Scripts->Tick(DeltaTime);
	}
}

void UArenaScriptEffects::Deinitialize()
{
	Scripts.Reset();
	Super::Deinitialize();
}

TStatId UArenaScriptEffects::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UArenaScriptEffects, STATGROUP_Tickables);
}
