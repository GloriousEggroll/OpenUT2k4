#include "ArenaONS_Vehicle.h"
#include "ArenaSquads.h"
#include "ArenaKarmaHull.h"
#include "ArenaKarmaShape.h"
#include "ArenaProjectile.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaSounds.h"
#include "ArenaUE2Looks.h"
#include "ArenaAS_Turret.h"
#include "ArenaUE2Effects.h"
#include "ArenaViewShake.h"
#include "ArenaWorldZones.h"
#include "OpenUT2k4.h"
#include "ArenaONS_VehicleFactory.h"
#include "ArenaAS_Objective.h"
#include "ArenaBreakable.h"
#include "ArenaONS_PowerNode.h"
#include "ArenaRules_ONS.h"
#include "ArenaAssets.h"
#include "ArenaFX.h"
#include "ArenaHitBoxes.h"
#include "ArenaDamage.h"
#include "ArenaProjectile.h"
#include "ArenaCharacter.h"
#include "ArenaWeapon.h"
#include "ArenaGameMode.h"
#include "ArenaGameState.h"
#include "ArenaPlayerState.h"
#include "ArenaPlayerController.h"
#include "ArenaBotController.h"
#include "ArenaCommands.h"
#include "ArenaNavGraph.h"
#include "ArenaArt.h"
#include "ArenaArtVehicles.h"
#include "ArenaSPData.h"
#include "ArenaVehicleShots.h"
#include "ArenaMessages.h"
#include "ArenaRuntimeContent.h"
#include "ArenaScriptHUD.h"
#include "ArenaUE2World.h"
#include "ArenaVehicleDrive.h"
#include "Components/PoseableMeshComponent.h"
#include "Kismet/GameplayStatics.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "PhysicsEngine/BodyInstance.h"
#include "Physics/PhysicsInterfaceCore.h"
#include "Sound/SoundBase.h"
#include "Camera/CameraActor.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Camera/CameraComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/World.h"
#include "Engine/OverlapResult.h"
#include "EngineUtils.h"
#include "CollisionQueryParams.h"
#include "InputCoreTypes.h"
#include "Misc/CommandLine.h"
#include <algorithm>
#include "Net/UnrealNetwork.h"

// =============================================================================================
// Tuning tables
// =============================================================================================

namespace ArenaONSVeh
{
	/** Shows and plays the explosion of a vehicle or of its wreck. bGone: nothing is left of it. */
	void ShowExplosion(const AActor& Vehicle, const ArenaArtVehicles::FVehicleArt* Art, bool bGone)
	{
		UWorld* World = Vehicle.GetWorld();
		const FVector Loc = Vehicle.GetActorLocation();
		// ONSVehicle.ClientVehicleExplosion: view shake within ExplosionRadius (300 UU) x 2.5 (ShakeRotMag ... defaults)
		ArenaViewShake::ShakeViewersNear(World, Loc, 300.f * 2.f, 2.5f, ArenaViewShake::Blast());
		// (the vehicle's own code shows and plays the explosion)
		if (UArenaScriptEffects* Effects = UArenaScriptEffects::Get(&Vehicle); Effects && Effects->Explode(Vehicle, bGone))
		{
			return;
		}
		ArenaFX::SpawnExplosion(World, Loc, FLinearColor(1.f, 0.45f, 0.1f), 550.f, TEXT("Explosion.Rocket"));
		ArenaFX::SpawnExplosion(World, Loc + FVector(0.f, 0.f, 60.f), FLinearColor(1.f, 0.85f, 0.5f), 300.f, TEXT("Explosion.Grenade"));
		if (USoundBase* Sound = Art && Art->ExplodeSound ? ArenaArtVehicles::LoadSound(Art->ExplodeSound) : nullptr)
		{
			ArenaSounds::Play(World, Sound, Loc, 1.5f, 200.f);
		}
		else
		{
			ArenaAssets::PlaySoundAt(&Vehicle, TEXT("S_ExplosionBig"), Loc, 1.4f, 0.85f);
		}
	}

	/** What the explosion does to those near it (ONSVehicle.VehicleExplosion). */
	void HurtNear(AActor& Vehicle, const UArenaScriptEffects::FWreckRules& Rules, AController* Killer, const FString& KillName)
	{
		ArenaDamage::ApplyRadialDamage(Vehicle.GetWorld(), Vehicle.GetActorLocation(), Rules.Damage, Rules.Radius * ArenaUE2World::Scale, Rules.Momentum / 100.f * ArenaUE2World::Scale,
			Killer, &Vehicle, KillName, 1.f, &Vehicle, TEXT("Onslaught.DamTypeONSVehicleExplosion"));
	}

	/** Seats and one gun of ours, for a vehicle whose own classes are not there. */
	void AddArms(FArenaONS_VehicleSpec& S, int32 NumSeats, bool bInstant, float Interval, float Damage)
	{
		S.Arms.Seats.SetNum(NumSeats);
		FArenaVehicleGun& Gun = S.Arms.Guns.AddDefaulted_GetRef();
		Gun.Seat = NumSeats - 1;
		Gun.bInstant = bInstant;
		Gun.Interval[0] = Gun.Interval[1] = Interval;
		Gun.DamageLeast = Gun.DamageMost = Damage;
		Gun.PitchLeast = -20.f;
		Gun.PitchMost = 60.f;
		Gun.FireOffset = 200.f;
		S.Arms.Seats[Gun.Seat].Gun = 0;
	}

	TArray<FArenaONS_VehicleSpec> BuildSpecs()
	{
		TArray<FArenaONS_VehicleSpec> Specs;
		Specs.SetNum(int32(EArenaONS_VehicleType::Num));

		// ---- Wisp: light hover scout ----
		{
			FArenaONS_VehicleSpec& S = Specs[int32(EArenaONS_VehicleType::Wisp)];
			S.Name = TEXT("Wisp");
			S.Role = TEXT("Hover scout");
			S.Mode = EArenaONS_DriveMode::Hover;
			S.Mass = 350.f;
			S.HalfExtent = FVector(120.f, 62.f, 22.f);
			S.MaxHealth = 220.f;
			S.SuspensionPoints = { FVector(80.f, 48.f, -18.f), FVector(80.f, -48.f, -18.f), FVector(-80.f, 48.f, -18.f), FVector(-80.f, -48.f, -18.f) };
			S.RestLength = 80.f;
			S.WheelRadius = 0.f;
			S.RestCompression = 0.4f;
			S.DampingRatio = 0.5f;
			S.GravityScale = 1.3f;
			S.MaxSpeed = 2100.f;
			S.ReverseSpeed = 1000.f;
			S.Accel = 2400.f;
			S.LateralGrip = 3.2f;
			S.YawRate = 200.f;
			S.JumpSpeed = 900.f;
			S.CameraDistance = 520.f;
			S.CameraHeight = 170.f;
			S.RespawnTime = 15.f;
			S.BotArriveRadius = 700.f;
			S.RoadkillSpeed = 800.f;
			AddArms(S, 1, false, 0.2f, 20.f);
		}

		// ---- Dustrunner: 4-wheel buggy ----
		{
			FArenaONS_VehicleSpec& S = Specs[int32(EArenaONS_VehicleType::Dustrunner)];
			S.Name = TEXT("Dustrunner");
			S.Role = TEXT("Raider buggy");
			S.Mode = EArenaONS_DriveMode::Wheeled;
			S.Mass = 700.f;
			S.HalfExtent = FVector(150.f, 85.f, 28.f);
			S.MaxHealth = 300.f;
			S.SuspensionPoints = { FVector(105.f, 80.f, -20.f), FVector(105.f, -80.f, -20.f), FVector(-105.f, 80.f, -20.f), FVector(-105.f, -80.f, -20.f) };
			S.RestLength = 40.f;
			S.WheelRadius = 38.f;
			S.RestCompression = 0.45f;
			S.DampingRatio = 0.6f;
			S.GravityScale = 1.6f;
			S.MaxSpeed = 2600.f;
			S.ReverseSpeed = 900.f;
			S.Accel = 1700.f;
			S.Brake = 3200.f;
			S.LateralGrip = 7.f;
			S.YawRate = 115.f;
			S.CameraDistance = 560.f;
			S.CameraHeight = 170.f;
			S.RespawnTime = 15.f;
			S.BotArriveRadius = 800.f;
			AddArms(S, 1, false, 0.32f, 30.f);
		}

		// ---- Bulwark: heavy tank ----
		{
			FArenaONS_VehicleSpec& S = Specs[int32(EArenaONS_VehicleType::Bulwark)];
			S.Name = TEXT("Bulwark");
			S.Role = TEXT("Siege tank");
			S.Mode = EArenaONS_DriveMode::Tracked;
			S.Mass = 4000.f;
			S.HalfExtent = FVector(240.f, 150.f, 50.f);
			S.MaxHealth = 800.f;
			S.SuspensionPoints = { FVector(170.f, 120.f, -45.f), FVector(170.f, -120.f, -45.f), FVector(0.f, 120.f, -45.f), FVector(0.f, -120.f, -45.f),
				FVector(-170.f, 120.f, -45.f), FVector(-170.f, -120.f, -45.f) };
			S.RestLength = 45.f;
			S.WheelRadius = 25.f;
			S.RestCompression = 0.45f;
			S.DampingRatio = 0.7f;
			S.GravityScale = 1.6f;
			S.MaxSpeed = 1150.f;
			S.ReverseSpeed = 600.f;
			S.Accel = 900.f;
			S.Brake = 2000.f;
			S.LateralGrip = 10.f;
			S.YawRate = 55.f;
			S.CameraDistance = 900.f;
			S.CameraHeight = 300.f;
			S.RespawnTime = 30.f;
			S.BotArriveRadius = 2600.f;
			S.bBotStaysAtObjective = true;
			S.RoadkillSpeed = 450.f;
			// ONSHoverTank: bEnableProximityViewShake, ViewShakeRadius 600, ViewShakeOffsetMag (0.5, 0, 2), ViewShakeOffsetFreq 7
			S.ProximityShakeRadius = 600.f * 2.f;
			S.ProximityShakeOffsetMag = FVector(0.5f, 0.f, 2.f);
			S.ProximityShakeFreq = 7.f;
			AddArms(S, 1, false, 2.5f, 200.f);
		}

		// ---- Kestrel: flying gunship ----
		{
			FArenaONS_VehicleSpec& S = Specs[int32(EArenaONS_VehicleType::Kestrel)];
			S.Name = TEXT("Kestrel");
			S.Role = TEXT("Gunship");
			S.Mode = EArenaONS_DriveMode::Flyer;
			S.Mass = 900.f;
			S.HalfExtent = FVector(180.f, 70.f, 50.f);
			S.MaxHealth = 300.f;
			S.SuspensionPoints = { FVector(100.f, 55.f, -45.f), FVector(100.f, -55.f, -45.f), FVector(-100.f, 55.f, -45.f), FVector(-100.f, -55.f, -45.f) };
			S.RestLength = 35.f;
			S.WheelRadius = 0.f;
			S.RestCompression = 0.5f;
			S.DampingRatio = 0.7f;
			S.GravityScale = 1.3f;
			S.MaxSpeed = 2500.f;
			S.ReverseSpeed = 1100.f;
			S.Accel = 1900.f;
			S.VerticalSpeed = 1100.f;
			S.YawRate = 120.f;
			S.CameraDistance = 700.f;
			S.CameraHeight = 220.f;
			S.RespawnTime = 25.f;
			S.BotArriveRadius = 900.f;
			S.bBotStaysAtObjective = true;
			S.RoadkillSpeed = 1e9f;
			AddArms(S, 1, false, 0.2f, 25.f);
		}

		// ---- Caravan: transport with a passenger turret ----
		{
			FArenaONS_VehicleSpec& S = Specs[int32(EArenaONS_VehicleType::Caravan)];
			S.Name = TEXT("Caravan");
			S.Role = TEXT("Armoured transport");
			S.Mode = EArenaONS_DriveMode::Wheeled;
			S.Mass = 1500.f;
			S.HalfExtent = FVector(210.f, 100.f, 50.f);
			S.MaxHealth = 550.f;
			S.SuspensionPoints = { FVector(150.f, 95.f, -40.f), FVector(150.f, -95.f, -40.f), FVector(-150.f, 95.f, -40.f), FVector(-150.f, -95.f, -40.f) };
			S.RestLength = 45.f;
			S.WheelRadius = 48.f;
			S.RestCompression = 0.45f;
			S.DampingRatio = 0.65f;
			S.GravityScale = 1.6f;
			S.MaxSpeed = 2000.f;
			S.ReverseSpeed = 800.f;
			S.Accel = 1200.f;
			S.Brake = 2600.f;
			S.LateralGrip = 7.f;
			S.YawRate = 80.f;
			S.CameraDistance = 750.f;
			S.CameraHeight = 240.f;
			S.RespawnTime = 20.f;
			S.BotArriveRadius = 900.f;
			S.RoadkillSpeed = 650.f;
			AddArms(S, 2, true, 0.14f, 20.f);
		}
		return Specs;
	}

	/** Vehicle.NextWeapon, PrevWeapon: farther back or nearer. */
	void MoveCamera(const FString& Class, double& CameraGoal, int32 Way);

	FLinearColor TeamTint(int32 Team)
	{
		return (Team == 0 || Team == 1) ? ArenaTeam::Color(Team) : FLinearColor(0.8f, 0.8f, 0.75f);
	}

	FString CauserWeaponName(AActor* Causer)
	{
		if (const AArenaWeapon* W = Cast<AArenaWeapon>(Causer))
		{
			return W->WeaponName;
		}
		if (const AArenaProjectile* P = Cast<AArenaProjectile>(Causer))
		{
			return P->GetParams().WeaponName;
		}
		if (const AArenaONS_Vehicle* V = Cast<AArenaONS_Vehicle>(Causer))
		{
			return V->GetVehicleName();
		}
		return FString();
	}

	UArenaRules_ONS* GetRules(const UObject* Context)
	{
		UWorld* World = Context ? Context->GetWorld() : nullptr;
		AArenaGameMode* GM = World ? World->GetAuthGameMode<AArenaGameMode>() : nullptr;
		return GM ? Cast<UArenaRules_ONS>(GM->GetRules()) : nullptr;
	}

	bool IsPlayingPhase(const UObject* Context)
	{
		const UWorld* World = Context ? Context->GetWorld() : nullptr;
		const AArenaGameState* GS = World ? World->GetGameState<AArenaGameState>() : nullptr;
		return !GS || GS->IsPlaying();
	}

	bool CanDrivePhase(const UObject* Context)
	{
		const UWorld* World = Context ? Context->GetWorld() : nullptr;
		const AArenaGameState* GS = World ? World->GetGameState<AArenaGameState>() : nullptr;
		return !GS || GS->IsPlaying() || GS->Phase == EArenaMatchPhase::Countdown;
	}
}
using namespace ArenaONSVeh;

TFunction<bool(const APawn* Seat, AController* Controller, FArenaONS_VehicleInput& OutInput)> GArenaONSExternalInput;

const FArenaONS_VehicleSpec& AArenaONS_Vehicle::GetSpec(EArenaONS_VehicleType Type, bool bArtModel)
{
	static const TArray<FArenaONS_VehicleSpec> Specs = BuildSpecs();
	// Same tuning, with the size / suspension / camera / muzzles fitted to the imported or replacement model.
	static const TArray<FArenaONS_VehicleSpec> ArtSpecs = []()
	{
		TArray<FArenaONS_VehicleSpec> Out = BuildSpecs();
		for (int32 i = 0; i < Out.Num(); ++i)
		{
			if (const ArenaArtVehicles::FVehicleArt* Art = ArenaArtVehicles::Find(EArenaONS_VehicleType(i)))
			{
				ArenaArtVehicles::ApplyToSpec(*Art, Out[i]);
			}
		}
		return Out;
	}();
	if (int32(Type) >= Specs.Num())
	{
		// one that has been read from its class: that is what it is, and bots use it as they do ours that move like it
		static TMap<EArenaONS_VehicleType, TUniquePtr<FArenaONS_VehicleSpec>> Read;
		if (const TUniquePtr<FArenaONS_VehicleSpec>* const Known = Read.Find(Type))
		{
			return **Known;
		}
		if (const ArenaArtVehicles::FVehicleArt* const Art = ArenaArtVehicles::Find(Type))
		{
			const EArenaONS_VehicleType Like = Art->Mode == EArenaONS_DriveMode::Hover ? EArenaONS_VehicleType::Wisp : Art->Mode == EArenaONS_DriveMode::Tracked ? EArenaONS_VehicleType::Bulwark
				: Art->Mode == EArenaONS_DriveMode::Flyer ? EArenaONS_VehicleType::Kestrel : EArenaONS_VehicleType::Caravan;
			TUniquePtr<FArenaONS_VehicleSpec> New = MakeUnique<FArenaONS_VehicleSpec>(Specs[int32(Like)]);
			ArenaArtVehicles::ApplyToSpec(*Art, *New);
			New->Name = Art->Name;
			New->Mode = Art->Mode;
			const FString Class = Art->UE2Class, Shakes = ArenaSP::GetStockValue(Class, TEXT("ViewShakeOffsetMag"));
			New->ProximityShakeRadius = 0.f;
			if (Art->Mode == EArenaONS_DriveMode::Stands)
			{
				New->SuspensionPoints.Reset();
				New->WheelRadius = 0.f;
			}
			if (ArenaSP::GetStockValue(Class, TEXT("bEnableProximityViewShake")).ToBool())
			{
				New->ProximityShakeRadius = FCString::Atof(*ArenaSP::GetStockValue(Class, TEXT("ViewShakeRadius"))) * ArenaUE2World::Scale;
				New->ProximityShakeOffsetMag = FVector(FCString::Atod(*ArenaSP::StructField(Shakes, TEXT("X"))), FCString::Atod(*ArenaSP::StructField(Shakes, TEXT("Y"))), FCString::Atod(*ArenaSP::StructField(Shakes, TEXT("Z"))));
				New->ProximityShakeFreq = FCString::Atof(*ArenaSP::GetStockValue(Class, TEXT("ViewShakeOffsetFreq")));
			}
			return *Read.Add(Type, MoveTemp(New));
		}
	}
	const int32 Index = FMath::Clamp(int32(Type), 0, Specs.Num() - 1);
	return bArtModel ? ArtSpecs[Index] : Specs[Index];
}

const FArenaONS_VehicleSpec& AArenaONS_Vehicle::GetSpec(EArenaONS_VehicleType Type)
{
	return GetSpec(Type, ArenaArtVehicles::IsAvailable(Type));
}

FArenaVehicleState AArenaONS_Vehicle::GetState() const
{
	FArenaVehicleState Out;
	Out.bDriven = HasDriver() || ReplicatedDriver != nullptr;
	Out.Team = GetTeam();
	// (ONSWheeledCraft: the brake is on without throttle, also at rest, and against the way it rolls)
	const double Ahead = GetVelocity() | GetActorForwardVector();
	Out.bBrakes = FMath::Abs(Input.Throttle) < 0.01f || Input.Throttle * Ahead < -20.0;
	Out.bReverses = !Out.bBrakes && Input.Throttle < 0.f;
	return Out;
}

const UMeshComponent* AArenaONS_Vehicle::GetBodyMesh() const
{
	return ArtRig.Chassis;
}

bool AArenaONS_Vehicle::UsesArtModel() const
{
	if (ArtModelState < 0)
	{
		ArtModelState = ArenaArtVehicles::IsAvailable(VehicleType) ? 1 : 0;
	}
	return ArtModelState > 0;
}

FString AArenaONS_Vehicle::GetTypeName(EArenaONS_VehicleType Type)
{
	return GetSpec(Type).Name;
}

// =============================================================================================
// Shared helpers
// =============================================================================================

bool ArenaONS::HasDebugFlag(const TCHAR* Flag)
{
	return FParse::Param(FCommandLine::Get(), Flag);
}

int32 ArenaONS::TeamOfController(const AController* C)
{
	const AArenaPlayerState* PS = C ? C->GetPlayerState<AArenaPlayerState>() : nullptr;
	return PS ? PS->Team : AArenaAS_TurretController::TeamOf(C); // (an Assault turret's own controller)
}

AArenaONS_Vehicle* ArenaONS::GetRiddenVehicle(const AArenaCharacter* Char)
{
	if (!Char)
	{
		return nullptr;
	}
	AActor* Parent = Char->GetAttachParentActor();
	if (AArenaONS_Vehicle* V = Cast<AArenaONS_Vehicle>(Parent))
	{
		return V;
	}
	if (AArenaONS_VehicleSeat* S = Cast<AArenaONS_VehicleSeat>(Parent))
	{
		return S->GetVehicle();
	}
	return nullptr;
}

int32 ArenaONS::TeamOfCharacter(const AArenaCharacter* Char)
{
	if (!Char)
	{
		return ArenaTeam::None;
	}
	if (Char->GetController())
	{
		return Char->GetTeam();
	}
	if (const AArenaONS_Vehicle* V = GetRiddenVehicle(Char))
	{
		return V->GetTeam();
	}
	return Char->GetTeam();
}

AArenaONS_Vehicle* ArenaONS::GetControlledVehicle(const AController* C)
{
	APawn* P = C ? C->GetPawn() : nullptr;
	if (AArenaONS_Vehicle* V = Cast<AArenaONS_Vehicle>(P))
	{
		return V;
	}
	if (AArenaONS_VehicleSeat* S = Cast<AArenaONS_VehicleSeat>(P))
	{
		return S->GetVehicle();
	}
	return nullptr;
}

int32 ArenaONS::GetControlledSeat(const AController* C)
{
	APawn* P = C ? C->GetPawn() : nullptr;
	if (Cast<AArenaONS_Vehicle>(P))
	{
		return 0;
	}
	if (const AArenaONS_VehicleSeat* S = Cast<AArenaONS_VehicleSeat>(P))
	{
		return S->GetSeatIndex();
	}
	return -1;
}

void ArenaONS::HideRider(AArenaCharacter* Char, USceneComponent* AttachTo, const FVector& RelLocation, TMap<TWeakObjectPtr<AActor>, bool>& OutHidden)
{
	if (!Char || !AttachTo)
	{
		return;
	}
	Char->StopFire(0);
	Char->StopFire(1);
	Char->SetHum(); // (Pawn.StartDriving)
	if (UCharacterMovementComponent* Move = Char->GetCharacterMovement())
	{
		Move->StopMovementImmediately();
		Move->DisableMovement();
		Move->SetComponentTickEnabled(false);
	}
	OutHidden.Reset();
	TArray<AActor*> Attached;
	Char->GetAttachedActors(Attached, true, true);
	for (AActor* A : Attached)
	{
		if (A)
		{
			OutHidden.Add(A, A->IsHidden());
			A->SetActorHiddenInGame(true);
		}
	}
	Char->SetActorEnableCollision(false);
	Char->SetActorHiddenInGame(true);
	Char->AttachToComponent(AttachTo, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
	Char->SetActorRelativeLocation(RelLocation);
	Char->SetActorRelativeRotation(FRotator::ZeroRotator);
}

void ArenaONS::RestoreRider(AArenaCharacter* Char, const FVector& Location, float Yaw, const TMap<TWeakObjectPtr<AActor>, bool>& Hidden)
{
	if (!Char)
	{
		return;
	}
	Char->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
	Char->SetActorLocationAndRotation(Location, FRotator(0.f, Yaw, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
	Char->SetActorHiddenInGame(false);
	Char->SetActorEnableCollision(true);
	for (const TPair<TWeakObjectPtr<AActor>, bool>& Pair : Hidden)
	{
		if (AActor* A = Pair.Key.Get())
		{
			A->SetActorHiddenInGame(Pair.Value);
		}
	}
	if (UCharacterMovementComponent* Move = Char->GetCharacterMovement())
	{
		Move->SetComponentTickEnabled(true);
		Move->SetMovementMode(MOVE_Falling);
		Move->Velocity = FVector::ZeroVector;
	}
}

bool ArenaONS::KnowsExits(const FExit& From)
{
	return ArenaSP::GetStockValue(From.GetClass(), TEXT("bRelativeExitPos")).Equals(TEXT("False"), ESearchCase::IgnoreCase)
		|| !ArenaSP::GetStockArray(From.GetClass(), TEXT("ExitPositions")).IsEmpty();
}

bool ArenaONS::FindExit(const FExit& From, const AArenaCharacter& Who, FCollisionQueryParams Query, FVector& OutPlace)
{
	using ArenaUE2World::Scale;
	const UWorld* const World = Who.GetWorld();
	if (!World || !KnowsExits(From))
	{
		return false;
	}
	const FVector Half(ArenaTuning::CapsuleRadius, ArenaTuning::CapsuleRadius, ArenaTuning::CapsuleHalfHeight);
	Query.AddIgnoredActor(&Who);
	// (Actor.SetLocation: neither the level nor another pawn may be there)
	auto Take = [&](const FVector& Place)
	{
		const FCollisionShape Body = FCollisionShape::MakeCapsule(ArenaTuning::CapsuleRadius, ArenaTuning::CapsuleHalfHeight);
		const bool bFree = ArenaDamage::FitsBox(World, Place, Half, TEXT("XGame.xPawn")) && !World->OverlapBlockingTestByChannel(Place, FQuat::Identity, ECC_Pawn, Body, Query);
		OutPlace = bFree ? Place : OutPlace;
		return bFree;
	};
	FHitResult Wall;
	const FString& Class = From.GetClass();
	if (ArenaSP::GetStockValue(Class, TEXT("bRelativeExitPos")).Equals(TEXT("False"), ESearchCase::IgnoreCase))
	{
		// (KDriverEnter: where he got in, or not far from it)
		const FVector Entered = From.Entered + FVector(0.0, 0.0, 16.0 * Scale);
		bool bOut = Take(Entered);
		for (int32 i = 0; i < 10 && !bOut; ++i)
		{
			FVector Near = FMath::VRand() * 200.0 * Scale * FMath::Max(FMath::FRand(), 0.5f);
			Near.Z = Half.Z * FMath::FRand();
			bOut = Take(ArenaDamage::TraceBox(World, Entered, Entered + Near, Half, Query, Wall) ? Wall.Location : Entered + Near);
		}
		return bOut;
	}
	const bool bGunner = !From.Seat.IsEmpty();
	// (a Raptor wants twice the width)
	const FVector Box = !bGunner && ArenaSP::IsKindOf(Class, TEXT("Onslaught.ONSAttackCraft")) ? Half * FVector(2.0, 2.0, 1.0) : Half;
	auto Reach = [&](const FVector& Start, const FVector& End)
	{
		return !ArenaDamage::TraceBox(World, Start, End, Box, Query, Wall) && Take(End);
	};
	const FVector Up(0.0, 0.0, bGunner ? Half.Z * 0.5 : Half.Z);
	if (From.Velocity.Size() > 100.0 * Scale)
	{
		// one that moves lets him out to its side, where it won't run him over
		const double Radius = FCString::Atod(*ArenaSP::GetStockValue(From.Vehicle, TEXT("CollisionRadius"))) * Scale + (bGunner ? 0.0 : Half.X);
		const FVector Side = (From.Velocity ^ FVector::UpVector).GetSafeNormal() * Radius * (FMath::RandBool() ? 1.25 : -1.25);
		if (Reach(From.Location + Up, From.Location + Side + Up) || Reach(From.Location + Up, From.Location - Side + Up))
		{
			return true;
		}
	}
	TArray<FVector> Places;
	for (const FString& Text : ArenaSP::GetStockArray(Class, TEXT("ExitPositions")))
	{
		Places.Add_GetRef(FVector::ZeroVector).InitFromString(Text);
	}
	for (const FVector& Place : Places)
	{
		const FVector Lift = bGunner ? FVector::ZeroVector : FVector(0.0, 0.0, Places[0].Z != 0.0 ? Places[0].Z : 2.0 * Half.Z / Scale);
		const FVector Start = From.Location + (bGunner ? Up : Lift * Scale);
		if (Reach(Start, Start + From.Rotation.RotateVector((Place - Lift) * Scale)))
		{
			return true;
		}
	}
	return false;
}

FVector ArenaONS::FindExitLocation(const AArenaONS_Vehicle* Vehicle, const AActor* IgnoreActor)
{
	UWorld* World = Vehicle ? Vehicle->GetWorld() : nullptr;
	if (!World)
	{
		return FVector::ZeroVector;
	}
	const FArenaONS_VehicleSpec& S = Vehicle->GetSpec();
	const FVector Center = Vehicle->GetActorLocation();
	const FRotator YawRot(0.f, Vehicle->GetActorRotation().Yaw, 0.f);
	const FVector E = S.HalfExtent;
	const float HalfHeight = ArenaTuning::CapsuleHalfHeight;
	const float Radius = ArenaTuning::CapsuleRadius;

	FCollisionQueryParams QP(SCENE_QUERY_STAT(ArenaONSExit), false, Vehicle);
	Vehicle->AddIgnoredActors(QP);
	if (IgnoreActor)
	{
		QP.AddIgnoredActor(IgnoreActor);
	}

	const TArray<FVector> Offsets = {
		FVector(0.f, -(E.Y + Radius + 60.f), 0.f), FVector(0.f, E.Y + Radius + 60.f, 0.f),
		FVector(-(E.X + Radius + 60.f), 0.f, 0.f), FVector(E.X + Radius + 60.f, 0.f, 0.f),
		FVector(E.X * 0.6f, -(E.Y + Radius + 140.f), 0.f), FVector(-E.X * 0.6f, E.Y + Radius + 140.f, 0.f),
		FVector(0.f, -(E.Y + Radius + 260.f), 0.f), FVector(0.f, E.Y + Radius + 260.f, 0.f),
		FVector(-(E.X + Radius + 220.f), 0.f, 0.f)
	};
	const FCollisionShape Capsule = FCollisionShape::MakeCapsule(Radius, HalfHeight);
	for (const FVector& Off : Offsets)
	{
		FVector P = Center + YawRot.RotateVector(Off);
		// Must not pass through a wall from the vehicle centre.
		FHitResult Wall;
		if (World->LineTraceSingleByChannel(Wall, Center, P, ECC_Visibility, QP))
		{
			continue;
		}
		FHitResult Floor;
		const FVector Top = P + FVector(0.f, 0.f, 120.f);
		if (!World->LineTraceSingleByChannel(Floor, Top, P - FVector(0.f, 0.f, 600.f), ECC_Visibility, QP) || Floor.ImpactNormal.Z < 0.5f)
		{
			continue;
		}
		const FVector Stand = FVector(P.X, P.Y, Floor.ImpactPoint.Z + HalfHeight + 4.f);
		if (World->OverlapBlockingTestByChannel(Stand, FQuat::Identity, ECC_Pawn, Capsule, QP))
		{
			continue;
		}
		return Stand;
	}
	// Above the vehicle as a last resort.
	return Center + FVector(0.f, 0.f, E.Z + HalfHeight + 40.f);
}

// =============================================================================================
// AArenaONS_Vehicle: construction / setup
// =============================================================================================

AArenaONS_Vehicle::AArenaONS_Vehicle()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;
	bReplicates = true;
	SetReplicateMovement(true);
	SetCanBeDamaged(true);
	AutoPossessAI = EAutoPossessAI::Disabled;
	AutoPossessPlayer = EAutoReceiveInput::Disabled;
	AIControllerClass = nullptr;
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;

	Body = CreateDefaultSubobject<UBoxComponent>(TEXT("Body"));
	Body->SetBoxExtent(FVector(150.f, 85.f, 30.f));
	Body->SetCollisionObjectType(ECC_Vehicle); // (what blocks Karma blocks that)
	Body->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Body->SetCollisionResponseToAllChannels(ECR_Block);
	Body->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore); // (BuildArtModel, UpdateRoadkill)
	Body->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	Body->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	Body->SetCanEverAffectNavigation(false);
	Body->SetGenerateOverlapEvents(false);
	Body->BodyInstance.bUseCCD = true;
	Body->SetHiddenInGame(true);
	RootComponent = Body;

	VisualRoot = CreateDefaultSubobject<USceneComponent>(TEXT("VisualRoot"));
	VisualRoot->SetupAttachment(Body);

	TurretRoot = CreateDefaultSubobject<USceneComponent>(TEXT("TurretRoot"));
	TurretRoot->SetupAttachment(VisualRoot);
	BarrelRoot = CreateDefaultSubobject<USceneComponent>(TEXT("BarrelRoot"));
	BarrelRoot->SetupAttachment(TurretRoot);
	RearTurretRoot = CreateDefaultSubobject<USceneComponent>(TEXT("RearTurretRoot"));
	RearTurretRoot->SetupAttachment(VisualRoot);
	RearBarrelRoot = CreateDefaultSubobject<USceneComponent>(TEXT("RearBarrelRoot"));
	RearBarrelRoot->SetupAttachment(RearTurretRoot);

	SpringArm = CreateDefaultSubobject<USpringArmComponent>(TEXT("SpringArm"));
	SpringArm->SetupAttachment(Body);
	SpringArm->TargetArmLength = 600.f;
	SpringArm->bUsePawnControlRotation = true;
	SpringArm->bInheritRoll = false;
	SpringArm->bDoCollisionTest = false; // (UpdateCamera)
	SpringArm->SetUsingAbsoluteRotation(true);

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(SpringArm);
	Camera->bUsePawnControlRotation = false;
	Camera->SetFieldOfView(95.f);
}

FTransform AArenaONS_Vehicle::GetSpawnPlace(const UWorld& World, EArenaONS_VehicleType Type, const FTransform& Place)
{
	const ArenaArtVehicles::FVehicleArt* const Art = ArenaArtVehicles::IsAvailable(Type) ? ArenaArtVehicles::Find(Type) : nullptr;
	const FVector From = Place.GetLocation();
	FTransform Out(Place.GetRotation(), Art ? From - Place.GetRotation().RotateVector(Art->MeshOffset) : From);
	double Least = Out.GetLocation().Z - GetSpec(Type).HalfExtent.Z;
	if (Art && Art->Hull.Num())
	{
		FBox Hull(ForceInit);
		for (const FBox& Box : Art->Hull)
		{
			Hull += Box.TransformBy(Out);
		}
		Least = Hull.Min.Z;
	}
	const double Above = 100.0, Gap = GetSpec(Type).Mode == EArenaONS_DriveMode::Wheeled ? 34.0 : 4.0; // (its wheels are lower than its hull)
	FHitResult Floor;
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehiclePlace), false);
	if (World.LineTraceSingleByChannel(Floor, From + FVector(0.0, 0.0, Above), FVector(From.X, From.Y, Least - Gap), ECC_Vehicle, Query))
	{
		Out.AddToTranslation(FVector(0.0, 0.0, FMath::Max(Floor.ImpactPoint.Z + Gap - Least, 0.0)));
	}
	return Out;
}

void AArenaONS_Vehicle::InitVehicle(EArenaONS_VehicleType InType, int32 InTeam, AArenaONS_VehicleFactory* InFactory)
{
	VehicleType = InType;
	Team = InTeam;
	Factory = InFactory;
	ArtModelState = -1;
	const FArenaONS_VehicleSpec& S = GetSpec();
	Health = MaxHealth = S.MaxHealth;
	Body->SetBoxExtent(GetHullExtent());
	SpringArm->SetRelativeLocation(S.CameraLookAt);
	SpringArm->TargetOffset = FVector(0.f, 0.f, S.CameraHeight);
	const ArenaArtVehicles::FVehicleArt* const Art = ArenaArtVehicles::Find(InType);
	const FString Kept = Art ? ArenaSP::GetStockValue(Art->UE2Class, TEXT("TPCamDistance")) : FString();
	CameraDistance = CameraGoal = Kept.IsEmpty() ? S.CameraDistance : FCString::Atod(*Kept) * ArenaUE2World::Scale;
	SpringArm->TargetArmLength = float(CameraDistance);
	const FString Heals = Art ? ArenaSP::GetStockValue(Art->UE2Class, TEXT("LinkHealMult")) : FString();
	MapRules = FMapRules();
	MapRules.bUnlocks = !IsStand();
	if (!Heals.IsEmpty())
	{
		MapRules.LinkHeal = FCString::Atof(*Heals);
	}
}

void AArenaONS_Vehicle::SetMapRules(const FMapRules& New)
{
	MapRules = New;
	bLocked = New.bLocked;
	if (New.Health >= 1.f)
	{
		MaxHealth = New.Health;
	}
	Health = MaxHealth;
}

bool AArenaONS_Vehicle::Mend(int32 Amount, AController* Healer)
{
	if (!HasAuthority() || Health >= MaxHealth || Amount <= 0 || !Healer || !CanMend(ArenaONS::TeamOfController(Healer)))
	{
		return false;
	}
	Health = FMath::Min(FMath::FloorToFloat(Health + float(Amount) * MapRules.LinkHeal), MaxHealth);
	return true;
}

void AArenaONS_Vehicle::MoveCamera(int32 Way)
{
	if (GetMortarCamera())
	{
		// (ONSArtillery.NextWeapon, PrevWeapon)
		const int32 Gun = FindSpecial(FArenaVehicleGun::EKind::Mortar);
		SetMortarPower(FMath::Clamp(Guns[Gun].Power - 0.025f * Way, 0.f, 0.999f));
		return;
	}
	if (!IsStand())
	{
		ArenaONSVeh::MoveCamera(UArenaScriptEffects::GetClassOf(*this), CameraGoal, Way);
	}
}

void ArenaONSVeh::MoveCamera(const FString& Class, double& CameraGoal, int32 Way)
{
	constexpr double Step = 100.0;
	const FString Range = ArenaSP::GetStockValue(Class, TEXT("TPCamDistRange"));
	const auto Limit = [&Range](const TCHAR* Key, double Default)
	{
		const FString Text = ArenaSP::StructField(Range, Key);
		return Text.IsEmpty() ? Default : FCString::Atod(*Text);
	};
	const double Goal = FMath::Clamp(CameraGoal / ArenaUE2World::Scale + Way * Step, Limit(TEXT("Min"), 50.0), Limit(TEXT("Max"), 1500.0));
	CameraGoal = Goal * ArenaUE2World::Scale;
	ArenaSP::KeepStockNumber(Class, TEXT("TPCamDistance"), float(Goal));
}

void AArenaONS_Vehicle::UpdateCamera(float DeltaSeconds)
{
	constexpr double Speed = 500.0 * ArenaUE2World::Scale;
	if (IsStand())
	{
		// (bDesiredBehindView: its gunner looks out of it)
		CameraDistance = CameraGoal = 0.0;
		SpringArm->TargetArmLength = 0.f;
		SpringArm->TargetOffset = FVector::ZeroVector;
		SpringArm->SetWorldLocation(GetStandEye(GetViewRotation()));
		const APlayerController* const Viewer = Cast<APlayerController>(Controller);
		ShowCabin(Viewer && Viewer->IsLocalController());
		if (bCabin)
		{
			FitCabin();
		}
		return;
	}
	CameraDistance = FMath::FInterpConstantTo(CameraDistance, CameraGoal, double(DeltaSeconds), Speed);
	double Room = CameraDistance;
	if (const APlayerController* PC = Cast<APlayerController>(Controller); PC && PC->IsLocalController())
	{
		FHitResult Hit;
		FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleCamera), false, this);
		AddIgnoredActors(Query);
		const FVector LookAt = SpringArm->GetComponentLocation() + SpringArm->TargetOffset;
		Room = ArenaDamage::TraceBox(GetWorld(), LookAt, LookAt - GetViewRotation().Vector() * Room, FVector(40.0 * ArenaUE2World::Scale), Query, Hit, false, UArenaScriptEffects::GetClassOf(*this)) ? double(Hit.Distance) : Room;
	}
	SpringArm->TargetArmLength = float(Room);
}

void AArenaONS_Vehicle::BeginPlay()
{
	Super::BeginPlay();
	Body->SetBoxExtent(GetHullExtent());
	if (HasAuthority())
	{
		if (UArenaRules_ONS* Rules = ArenaONSVeh::GetRules(this))
		{
			Rules->RegisterVehicle(this);
		}
	}
	Guns.SetNum(GetArms().Guns.Num());
	GunOverlays.SetNum(Guns.Num());
	Buttons.SetNum(GetNumSeats());
	for (int32 i = 0; i < Guns.Num(); ++i)
	{
		Guns[i].Shield = GetArms().Guns[i].FirstShield;
		Guns[i].ShieldDown = GetWorld()->GetTimeSeconds();
	}
	BuildModel();
	if (HasAuthority())
	{
		for (int32 Seat = 1; Seat < GetNumSeats(); ++Seat)
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Params.Owner = this;
			AArenaONS_VehicleSeat* const Its = GetWorld()->SpawnActor<AArenaONS_VehicleSeat>(AArenaONS_VehicleSeat::StaticClass(), GetActorTransform(), Params);
			SeatPawns.Add(Its);
			if (Its)
			{
				Its->InitSeat(this, Seat);
			}
		}
		if (!IsStand())
		{
			StartKarma();
			PassVolumes();
		}
	}
	UpdateTeamLook();
	for (int32 i = 0; i < Guns.Num(); ++i)
	{
		ShowGun(i, UArenaScriptEffects::EFires::Ready);
	}
}

void AArenaONS_Vehicle::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this))
	{
		for (FArenaVehicleGunState& Gun : Guns)
		{
			Effects->Drop(Gun.Script);
			Effects->Drop(Gun.AimLaser);
		}
	}
	for (FArenaVehicleGunState& Gun : Guns)
	{
		if (AArenaMortarCamera* const Eye = Gun.Camera.Get())
		{
			Eye->ShotDown(); // (ONSArtillery.Destroyed)
		}
		if (AActor* const Shield = Gun.ShieldActor.Get())
		{
			Shield->Destroy();
		}
		if (Gun.Hum.IsValid())
		{
			Gun.Hum->Destroy();
		}
	}
	for (AArenaONS_VehicleSeat* const Seat : SeatPawns)
	{
		if (IsValid(Seat))
		{
			Seat->Destroy();
		}
	}
	SeatPawns.Reset();
	Super::EndPlay(EndPlayReason);
}

void AArenaONS_Vehicle::PossessedBy(AController* NewController)
{
	Super::PossessedBy(NewController);
	if (NewController)
	{
		const int32 T = ArenaONS::TeamOfController(NewController);
		if (T == 0 || T == 1)
		{
			Team = T;
		}
	}
	UpdateTeamLook();
}

void AArenaONS_Vehicle::UnPossessed()
{
	Super::UnPossessed();
}

float AArenaONS_Vehicle::GetHealthFraction() const
{
	return MaxHealth > 0.f ? FMath::Clamp(Health / MaxHealth, 0.f, 1.f) : 0.f;
}

FVector AArenaONS_Vehicle::GetHullExtent() const
{
	const ArenaArtVehicles::FVehicleArt* const Art = UsesArtModel() ? ArenaArtVehicles::Find(VehicleType) : nullptr;
	return Art && Art->Hull.Num() ? Art->Hull[0].GetExtent() : GetSpec().HalfExtent;
}

FVector AArenaONS_Vehicle::GetKarmaVelocity() const
{
	return Body && Body->IsSimulatingPhysics() ? Body->GetPhysicsLinearVelocity() / Karma.TimeScale : FVector::ZeroVector;
}

FVector AArenaONS_Vehicle::GetKarmaSpin() const
{
	return Body && Body->IsSimulatingPhysics() ? Body->GetPhysicsAngularVelocityInRadians() / Karma.TimeScale : FVector::ZeroVector;
}

float AArenaONS_Vehicle::GetSpeed() const
{
	return GetVelocity().Size();
}

FVector AArenaONS_Vehicle::GetPawnViewLocation() const
{
	return GetActorLocation() + FVector(0.f, 0.f, GetSpec().HalfExtent.Z + 60.f);
}

FRotator AArenaONS_Vehicle::GetViewRotation() const
{
	if (Controller && Controller->IsA<APlayerController>())
	{
		return Controller->GetControlRotation();
	}
	if (Controller)
	{
		return AIAimRotation;
	}
	return FRotator(-12.f, GetActorRotation().Yaw, 0.f);
}

void AArenaONS_Vehicle::PassVolumes()
{
	TArray<ECollisionChannel> Channels;
	TArray<AActor*> Volumes;
	AArenaBlockingVolume::GetPassing(*GetWorld(), UArenaScriptEffects::GetClassOf(*this), Channels, Volumes);
	PassedVolumes = TArray<TWeakObjectPtr<AActor>>(Volumes);
	TInlineComponentArray<UBoxComponent*> Boxes(this);
	for (UBoxComponent* const Box : Boxes)
	{
		for (const ECollisionChannel Channel : Channels)
		{
			Box->SetCollisionResponseToChannel(Channel, ECR_Ignore);
		}
	}
}

void AArenaONS_Vehicle::AddIgnoredActors(FCollisionQueryParams& Params) const
{
	Params.AddIgnoredActor(this);
	for (const TWeakObjectPtr<AActor>& Volume : PassedVolumes)
	{
		Params.AddIgnoredActor(Volume.Get());
	}
	for (const FArenaVehicleGunState& Gun : Guns)
	{
		if (const AActor* const Shield = Gun.ShieldActor.Get())
		{
			Params.AddIgnoredActor(Shield);
		}
	}
	if (AArenaCharacter* D = DriverChar.Get())
	{
		Params.AddIgnoredActor(D);
	}
	for (const AArenaONS_VehicleSeat* const Seat : SeatPawns)
	{
		if (Seat)
		{
			Params.AddIgnoredActor(Seat);
			if (Seat->GetRider())
			{
				Params.AddIgnoredActor(Seat->GetRider());
			}
		}
	}
}

// =============================================================================================
// Seats
// =============================================================================================

AArenaCharacter* AArenaONS_Vehicle::GetSeatCharacter(int32 Seat) const
{
	if (Seat == 0)
	{
		return DriverChar.Get();
	}
	return GetSeatPawn(Seat) ? GetSeatPawn(Seat)->GetRider() : nullptr;
}

AController* AArenaONS_Vehicle::GetSeatController(int32 Seat) const
{
	if (Seat == 0)
	{
		return GetController();
	}
	return GetSeatPawn(Seat) ? GetSeatPawn(Seat)->GetController() : nullptr;
}

bool AArenaONS_Vehicle::IsEmpty() const
{
	return !DriverChar.IsValid() && !SeatPawns.ContainsByPredicate([](const AArenaONS_VehicleSeat* Seat) { return Seat && Seat->GetRider(); });
}

int32 AArenaONS_Vehicle::GetFreeSeat() const
{
	if (!DriverChar.IsValid())
	{
		return 0;
	}
	const int32 Free = SeatPawns.IndexOfByPredicate([](const AArenaONS_VehicleSeat* Seat) { return Seat && !Seat->GetRider(); });
	return Free != INDEX_NONE ? Free + 1 : -1;
}

bool AArenaONS_Vehicle::CanBeEnteredBy(const AArenaCharacter* Char) const
{
	if (bWrecked || !Char || !Char->IsAlive() || !Char->GetController())
	{
		return false;
	}
	const int32 T = Char->GetTeam();
	if (T != Team)
	{
		// Enemies may only steal a vehicle that was already driven and is empty.
		if (bLocked || !IsEmpty() || IsStand())
		{
			return false;
		}
	}
	return GetFreeSeat() >= 0;
}

bool AArenaONS_Vehicle::EnterSeat(AArenaCharacter* Char, int32 Seat)
{
	AController* C = Char ? Char->GetController() : nullptr;
	UWorld* World = GetWorld();
	if (!HasAuthority() || !C || !World || bWrecked || !Char->IsAlive())
	{
		return false;
	}
	if (FlipOver(Char->GetActorForwardVector()))
	{
		return false; // (ONSVehicle.TryToDrive: he turns it over)
	}
	const float Now = World->GetTimeSeconds();
	const float Yaw = GetActorRotation().Yaw;
	if (Seat == 0)
	{
		if (DriverChar.IsValid())
		{
			return false;
		}
		ArenaONS::HideRider(Char, Body, FVector(0.f, 0.f, -40.f), DriverAttachedHidden);
		DriverChar = Char;
		ReplicatedDriver = Char;
		LastDriver = C;
		const int32 T = ArenaONS::TeamOfController(C);
		if (T == 0 || T == 1)
		{
			if (Team >= 0 && T != Team && Cast<APlayerController>(C))
			{
				// (Vehicle.PossessedBy: a person has stolen it)
				const FString Class = UArenaScriptEffects::GetClassOf(*this);
				if (const FString Word = ArenaSP::GetStockValue(Class, TEXT("StolenAnnouncement")); !Word.IsEmpty() && Word != TEXT("None"))
				{
					ArenaMessages::Call(World, ArenaMessages::FTo::One(C), TEXT("PlayRewardAnnouncement"), { ArenaMessages::FValue::Name(FName(*Word)), ArenaMessages::FValue::Byte(1) });
				}
				ArenaSounds::Play(World, ArenaRuntimeContent::LoadSoundByObjectPath(ArenaSP::GetStockValue(Class, TEXT("StolenSound"))), GetActorLocation(), 2.5f * ArenaSounds::DefaultVolume, 400.f);
			}
			Team = T;
		}
		bLocked = bLocked && !MapRules.bUnlocks;
		bWasDriven = true;
		EnterTime = Now;
		AIPath.Reset();
		AINextDestTime = 0.f;
		AINextRepathTime = 0.f;
		AIStuckCount = 0;
		AIStuckTime = 0.f;
		AIDriveStartTime = Now;
		AILastPos = GetActorLocation();
		AIProgressCheckTime = Now + 8.f;
		AIAimRotation = FRotator(-5.f, Yaw, 0.f);
		const FRotator Look = C->GetControlRotation();
		C->Possess(this);
		C->SetControlRotation(C->IsA<APlayerController>() ? Look : FRotator(-10.f, Yaw, 0.f)); // (in UT2004 a player goes on looking the same way)
		if (const AArenaGameMode* const Mode = World->GetAuthGameMode<AArenaGameMode>(); Mode && Mode->GetRules())
		{
			Mode->GetRules()->OnVehicleTaken(*this);
		}
		bDebugAutoDrive = Cast<APlayerController>(C) && ArenaONS::HasDebugFlag(TEXT("ONSAutoDrive"));
	}
	else if (AArenaONS_VehicleSeat* const SeatPawn = GetSeatPawn(Seat); SeatPawn && !SeatPawn->GetRider())
	{
		ArenaONS::HideRider(Char, SeatPawn->Root, FVector(0.f, 0.f, -60.f), SeatPawn->RiderAttachedHidden);
		SeatPawn->Rider = Char;
		SeatPawn->EnterTime = Now;
		if (IsEmpty())
		{
			Team = ArenaONS::TeamOfController(C);
		}
		bLocked = bLocked && !MapRules.bUnlocks;
		const FRotator Look = C->GetControlRotation();
		C->Possess(SeatPawn);
		C->SetControlRotation(C->IsA<APlayerController>() ? Look : FRotator(-5.f, Yaw, 0.f));
	}
	else
	{
		return false;
	}
	UpdateTeamLook();
	ArenaAssets::PlaySoundAt(this, TEXT("S_WeaponSwitch"), GetActorLocation(), 0.8f, 0.7f);
	if (Seat == 0 && ArtRig.IsValid())
	{
		PlayArtSound(ArtRig.Art->StartSound, GetActorLocation(), 1.f);
	}
	const APlayerState* PS = C->PlayerState;
	UE_LOG(LogOpenUT2k4, Log, TEXT("ONS: %s entered %s (seat %d, team %d)"), PS ? *PS->GetPlayerName() : TEXT("?"), *GetVehicleName(), Seat, Team);
	return true;
}

AArenaCharacter* AArenaONS_Vehicle::LeaveSeat(int32 Seat, bool bForced)
{
	if (!HasAuthority())
	{
		return nullptr;
	}
	AArenaCharacter* Char = GetSeatCharacter(Seat);
	AController* C = GetSeatController(Seat);
	if (!Char)
	{
		return nullptr;
	}
	ArenaONS::FExit From;
	From.Vehicle = UArenaScriptEffects::GetClassOf(*this);
	From.Seat = Seat > 0 && ArtRig.IsValid() ? GetArms().Seats[Seat].Class : FString();
	From.Velocity = Body ? Body->GetPhysicsLinearVelocity() : FVector::ZeroVector;
	UArenaScriptEffects::GetPlaceOf(*this, From.Location, From.Rotation);
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaONSExit), false, this);
	AddIgnoredActors(Query);
	FVector Exit;
	if (ArenaONS::FindExit(From, *Char, Query, Exit))
	{
		Exit.Z -= Char->GetRise();
	}
	else if (!bForced && ArenaONS::KnowsExits(From))
	{
		return nullptr; // (Vehicle.KDriverLeave: he stays in)
	}
	else
	{
		Exit = ArenaONS::FindExitLocation(this, Char);
	}
	const FRotator Look = C ? C->GetControlRotation() : GetActorRotation();
	const float Yaw = Look.Yaw;
	RestSeat(Seat);
	if (AArenaPlayerController* const Player = Cast<AArenaPlayerController>(C); Player && Player->IsLocalController())
	{
		Player->EndZoom();
	}

	if (Seat == 0)
	{
		if (ArtRig.IsValid() && !bWrecked)
		{
			PlayArtSound(ArtRig.Art->StopSound, GetActorLocation(), 1.f);
		}
		DriverChar.Reset();
		ReplicatedDriver = nullptr;
		ArenaONS::RestoreRider(Char, Exit, Yaw, DriverAttachedHidden);
		DriverAttachedHidden.Reset();
	}
	else if (AArenaONS_VehicleSeat* const SeatPawn = GetSeatPawn(Seat))
	{
		SeatPawn->Rider.Reset();
		ArenaONS::RestoreRider(Char, Exit, Yaw, SeatPawn->RiderAttachedHidden);
		SeatPawn->RiderAttachedHidden.Reset();
		if (AArenaBotController* const Bot = Cast<AArenaBotController>(C))
		{
			Bot->ClearTemporaryOrders();
		}
	}
	if (C)
	{
		C->Possess(Char);
		C->SetControlRotation(FRotator(C->IsA<APlayerController>() ? Look.Pitch : 0.0, Yaw, 0.0));
	}
	const APlayerState* PS = C ? C->PlayerState.Get() : nullptr;
	UE_LOG(LogOpenUT2k4, Log, TEXT("ONS: %s left %s (seat %d%s), at %s"), PS ? *PS->GetPlayerName() : TEXT("?"), *GetVehicleName(), Seat, bForced ? TEXT(", forced") : TEXT(""),
		*((Exit - From.Location) / ArenaUE2World::Scale).ToCompactString());
	if (UArenaRules_ONS* Rules = ArenaONSVeh::GetRules(this))
	{
		Rules->NotifyLeftVehicle(C, this, AIStuckCount > 3);
	}
	return Char;
}

bool AArenaONS_Vehicle::ChangeSeat(int32 From, int32 To)
{
	AArenaCharacter* const Who = GetSeatCharacter(From);
	AArenaCharacter* const Other = GetSeatCharacter(To);
	if (!HasAuthority() || !Who || From == To || To < 0 || To >= GetNumSeats() || NeedsFlip() || (Other && !Cast<AArenaBotController>(GetSeatController(To))))
	{
		return false;
	}
	if (Other)
	{
		LeaveSeat(To, true);
	}
	LeaveSeat(From, true);
	const bool bIn = EnterSeat(Who, To);
	if (!bIn)
	{
		EnterSeat(Who, From);
	}
	if (Other)
	{
		EnterSeat(Other, bIn ? From : To);
	}
	return bIn;
}

void AArenaONS_Vehicle::TurnOff()
{
	if (bWrecked || bTurnedOff)
	{
		return;
	}
	bTurnedOff = true;
	for (int32 Seat = 0; Seat < GetNumSeats(); ++Seat)
	{
		RestSeat(Seat);
	}
	const FRotator Aim = Input.AimRotation;
	Input = FArenaONS_VehicleInput();
	Input.AimRotation = Aim;
	if (Body)
	{
		Body->SetSimulatePhysics(false);
	}
}

void AArenaONS_Vehicle::EjectAll()
{
	for (int32 Seat = GetNumSeats() - 1; Seat >= 0; --Seat)
	{
		LeaveSeat(Seat, true);
	}
}

// =============================================================================================
// Damage
// =============================================================================================

float AArenaONS_Vehicle::TakeDamage(float DamageAmount, FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser)
{
	if (!HasAuthority() || bWrecked || DamageAmount <= 0.f || !ArenaONSVeh::IsPlayingPhase(this))
	{
		return 0.f;
	}
	// (only its driver can do something to it himself: its gunner is one of his team)
	const bool bSelf = EventInstigator && EventInstigator == GetController();
	if (EventInstigator && !bSelf && !bImpactDamage)
	{
		const int32 AttackerTeam = ArenaONS::TeamOfController(EventInstigator);
		if (AttackerTeam >= 0 && AttackerTeam == Team)
		{
			return 0.f; // no friendly fire on vehicles
		}
		// (Vehicle.bSpawnProtected; DeathMatch.ReduceDamage: what has just come cannot be hurt)
		const AArenaGameMode* const GM = GetWorld()->GetAuthGameMode<AArenaGameMode>();
		const float Protection = GM && GM->GetRules() ? GM->GetRules()->GetSpawnProtectionTime() : 0.f;
		if ((MapRules.bProtected && !bWasDriven) || GetGameTimeSinceCreation() < Protection)
		{
			return 0.f;
		}
	}
	// (whole numbers, as everywhere in UT2004)
	const FString Type = ArenaDamage::GetTypeDealt();
	float Dmg = FMath::FloorToFloat(DamageAmount);
	if (Type == TEXT("Onslaught.DamTypeHoverBikePlasma") && ArenaSP::IsKindOf(UArenaScriptEffects::GetClassOf(*this), TEXT("Onslaught.ONSHoverTank")))
	{
		Dmg = FMath::FloorToFloat(Dmg * 0.8f); // (ONSHoverTank.TakeDamage)
	}
	if (GetActorUpVector().Z < -0.5 && Type != TEXT("Onslaught.DamTypeONSVehicle"))
	{
		// (ONSVehicle.TakeDamage: one that lies on its back is lost with the next hit)
		const AArenaCharacter* const By = EventInstigator ? Cast<AArenaCharacter>(EventInstigator->GetPawn()) : nullptr;
		Dmg = Health * (By ? By->GetDamageScale() : 1.f);
	}
	Dmg = FMath::FloorToFloat(Dmg * ArenaDamage::GetVehicleScale(Type));
	Dmg = FMath::FloorToFloat(Dmg * ArenaDamage::GetSkillScale(EventInstigator, *this));
	if (Dmg <= 0.f)
	{
		return 0.f;
	}
	if (const int32 Gun = FindSpecial(FArenaVehicleGun::EKind::Shield); Gun != INDEX_NONE)
	{
		// ONSShockTank.TakeDamage
		const AArenaVehicleShield* const Shield = Cast<AArenaVehicleShield>(Guns[Gun].ShieldActor.Get());
		FVector Momentum, Place;
		if (Shield && Shield->IsUp() && ArenaDamage::GetPushDealt(Momentum, Place) && !Place.IsZero() && (ArenaSP::IsKindOf(Type, TEXT("Engine.WeaponDamageType")) || ArenaSP::IsKindOf(Type, TEXT("UnrealGame.VehicleDamageType")))
			&& Shield->IsBetween(Place, Place - Momentum.GetSafeNormal() * 2000.0 * ArenaUE2World::Scale))
		{
			return 0.f;
		}
	}
	Health -= Dmg;
	LastDamageType = Type;
	if (!bSelf && EventInstigator)
	{
		LastDamager = EventInstigator;
		LastDamageWeapon = ArenaONSVeh::CauserWeaponName(DamageCauser);
		LastDamageTime = GetWorld()->GetTimeSeconds();
		if (AArenaPlayerController* PC = Cast<AArenaPlayerController>(EventInstigator))
		{
			PC->NotifyHitEnemy(Dmg, false);
		}
	}
	for (int32 Seat = 0; Seat < GetNumSeats(); ++Seat)
	{
		if (AArenaPlayerController* PC = Cast<AArenaPlayerController>(GetSeatController(Seat)))
		{
			const FVector From = DamageCauser ? DamageCauser->GetActorLocation() : GetActorLocation();
			PC->NotifyTookDamage(From, Dmg);
			// (UnrealPlayer.NotifyTakeHit)
			if (UArenaScriptHUD* const Scripts = Health > 0.f ? UArenaScriptHUD::Get(this) : nullptr)
			{
				const APawn* const By = EventInstigator ? EventInstigator->GetPawn() : nullptr;
				Scripts->ShowHit(By ? By->GetActorLocation() : From, Dmg, LastDamageType);
			}
		}
	}
	if (Health <= 0.f)
	{
		AController* Killer = bSelf ? EventInstigator : (LastDamager.IsValid() ? LastDamager.Get() : EventInstigator);
		FString Weapon = ArenaONSVeh::CauserWeaponName(DamageCauser);
		Explode(Killer, Weapon);
	}
	else if (FVector Momentum, Place; ArenaDamage::GetPushDealt(Momentum, Place))
	{
		// (Vehicle.TakeDamage; ours is what it does to a player, who weighs 100)
		const FString Share = Type.IsEmpty() ? FString() : ArenaSP::GetStockValue(Type, TEXT("VehicleMomentumScaling"));
		Momentum *= 100.0 / ArenaUE2World::Scale * (Share.IsEmpty() ? 1.0 : FCString::Atod(*Share)) * Karma.Pushed;
		if (const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(this); Zones && GetActorLocation().Z > Zones->StallZ)
		{
			Momentum.Z = FMath::Min(Momentum.Z, 0.0);
		}
		Push(Momentum, Place);
	}
	return Dmg;
}

void AArenaONS_Vehicle::FellOutOfWorld(const UDamageType& DmgType)
{
	if (HasAuthority() && !bWrecked)
	{
		LastDamageType = TEXT("Engine.fell");
		Explode(LastDamager.Get(), TEXT("Fall"));
	}
}

void AArenaONS_Vehicle::Explode(AController* Killer, const FString& WeaponName)
{
	if (bWrecked || !HasAuthority())
	{
		return;
	}
	bWrecked = true;
	const float Left = FMath::Min(Health, 0.f);
	Health = 0.f;
	UWorld* World = GetWorld();
	const FVector Loc = GetActorLocation();
	const APlayerState* KPS = Killer ? Killer->PlayerState.Get() : nullptr;
	UE_LOG(LogOpenUT2k4, Log, TEXT("ONS: vehicle %s (team %d) destroyed by %s [%s] at %s%s"), *GetVehicleName(), Team, KPS ? *KPS->GetPlayerName() : TEXT("nobody"), *WeaponName,
		*Loc.ToCompactString(), HasDriver() ? TEXT(" (driven)") : TEXT(""));

	const FString KillName = WeaponName.IsEmpty() ? FString::Printf(TEXT("%s wreck"), *GetVehicleName()) : WeaponName;
	const AController* const Driver = MapRules.bEjects ? nullptr : GetSeatController(0);
	const FVector Velocity = Body ? Body->GetPhysicsLinearVelocity() : FVector::ZeroVector;
	AArenaPlayerController* Onlooker = nullptr;
	double From = 0.0;
	for (int32 Seat = GetNumSeats() - 1; Seat >= 0; --Seat)
	{
		AController* C = GetSeatController(Seat);
		const TOptional<FTransform> Sat = ArtRig.IsValid() && ArtRig.Riders.IsValidIndex(Seat) ? ArtRig.Riders[Seat].GetPlace() : TOptional<FTransform>();
		if (AArenaCharacter* Char = LeaveSeat(Seat, true))
		{
			if (MapRules.bEjects)
			{
				Char->ThrowOut();
				continue;
			}
			FArenaHitInfo Info;
			Info.WeaponName = KillName;
			Info.DamageType = LastDamageType;
			Info.Momentum = FVector(0.f, 0.f, 600.f);
			Char->KilledInside = UArenaScriptEffects::GetClassOf(*this);
			if (ArtRig.IsValid())
			{
				Char->KilledSeat = AArenaCharacter::FKilledSeat{ Sat, Velocity };
			}
			if (AArenaPlayerController* const Player = Cast<AArenaPlayerController>(C); Player && Player->IsLocalController())
			{
				Onlooker = Player;
				From = Seat == 0 ? CameraDistance : 0.0;
			}
			AController* KillCredit = Killer ? Killer : C;
			Char->ReceiveArenaDamage(10000.f, KillCredit, this, Info);
			if (Char->IsAlive())
			{
				Char->Suicide();
			}
		}
	}

	ArenaDamage::ScoreVehicle(*this, Team, Killer, Driver, MapRules.bEjects, MapRules.bScores);

	// (the wreck does the rest)
	AArenaONS_VehicleWreck* const Wreck = ArtRig.IsValid() && !IsStand() ? AArenaONS_VehicleWreck::SpawnFor(this, Left, Killer, KillName) : nullptr;
	if (Wreck && Onlooker)
	{
		// (Vehicle.SpectatorSpecialCalcView: his camera goes on as if he were still in it)
		Onlooker->SeeWreck(*Wreck, UArenaScriptEffects::GetClassOf(*this), SpringArm->GetRelativeLocation(), SpringArm->TargetOffset, From);
	}
	if (IsStand())
	{
		// ONSStationaryWeaponPawn.Dead
		ArenaONSVeh::ShowExplosion(*this, ArtRig.IsValid() ? ArtRig.Art : nullptr, false);
		ShowWrecked(true);
		const FString Gone = ArenaSP::GetStockValue(UArenaScriptEffects::GetClassOf(*this), TEXT("RespawnTime"));
		RestoreTime = World->GetTimeSeconds() + (Gone.IsEmpty() ? 30.0 : FCString::Atod(*Gone));
		return;
	}
	if (!Wreck)
	{
		ArenaONSVeh::HurtNear(*this, UArenaScriptEffects::FWreckRules(), Killer, KillName);
		ArenaONSVeh::ShowExplosion(*this, ArtRig.IsValid() ? ArtRig.Art : nullptr, false);
	}
	if (AArenaONS_VehicleFactory* F = Factory.Get())
	{
		F->NotifyVehicleDestroyed(this);
	}
	Destroy();
}

// =============================================================================================
// Tick
// =============================================================================================

void AArenaONS_Vehicle::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bWrecked)
	{
		if (RestoreTime > 0.0 && GetWorld()->GetTimeSeconds() >= RestoreTime)
		{
			Restore();
		}
		return;
	}
	if (bTurnedOff)
	{
		UpdateVisuals(DeltaSeconds);
		return;
	}
	UWorld* World = GetWorld();
	const float Now = World->GetTimeSeconds();
	// ONSVehicle proximity view shake (bOnlyViewShakeIfDriven: only while someone drives it)
	if (GetSpec().ProximityShakeRadius > 0.f && HasDriver() && PutUp != EPutUp::Yes && PutUp != EPutUp::Folds)
	{
		const FArenaONS_VehicleSpec& PS = GetSpec();
		ArenaViewShake::ProximityShake(World, this, GetActorLocation(), PS.ProximityShakeRadius, PS.ProximityShakeOffsetMag, PS.ProximityShakeFreq);
	}

	UpdateFire(DeltaSeconds);
	if (bWrecked)
	{
		return;
	}
	if (HasAuthority())
	{
		// Riders whose controller vanished (player left)
		if (DriverChar.IsValid() && !GetController())
		{
			RestSeat(0);
			DriverChar->Destroy();
			DriverChar.Reset();
			ReplicatedDriver = nullptr;
		}

		const FRotator PrevAim = Input.AimRotation;
		Input = FArenaONS_VehicleInput();
		Input.AimRotation = PrevAim;
		AController* C = GetController();
		if (C && ArenaONSVeh::CanDrivePhase(this))
		{
			APlayerController* PC = Cast<APlayerController>(C);
			if (!PC && GArenaONSExternalInput && GArenaONSExternalInput(this, C, Input))
			{
				// a remote player's input (hosting for UT2004 clients); the aim point from the view
				ConsumeMovementInputVector();
				AIAimRotation = Input.AimRotation; // (GetViewRotation)
				Input.AimPoint = TraceAimPoint(SpringArm->GetComponentLocation() + SpringArm->TargetOffset - Input.AimRotation.Vector() * CameraDistance, Input.AimRotation, 0);
			}
			else if (PC && !bDebugAutoDrive)
			{
				GatherPlayerInput(PC, DeltaSeconds);
			}
			else
			{
				GatherAIInput(C, DeltaSeconds);
			}
		}
		else
		{
			ConsumeMovementInputVector();
		}

		SteerSpecial(DeltaSeconds);
		SimulatePhysics(DeltaSeconds);
		UpdateWeapons(DeltaSeconds);
		TickSpecials(DeltaSeconds);
		if (bWrecked)
		{
			return;
		}
		if (!IsStand())
		{
			UpdateRoadkill(DeltaSeconds);
		}
		for (TActorIterator<AArenaBreakable> It(GetWorld()); It && !IsStand(); ++It)
		{
			// (before it gets there: nothing of the map holds it up)
			const FTransform Soon(GetActorQuat(), GetActorLocation() + GetVelocity() * DeltaSeconds);
			if (!It->IsBroken() && It->Reaches(Soon, Body->GetScaledBoxExtent()))
			{
				It->Encroach(*this);
			}
		}

		if (Input.bUse && C && Now - EnterTime > 0.6f)
		{
			LeaveSeat(0, false);
		}

		// Kill Z
		if (UArenaRules_ONS* Rules = ArenaONSVeh::GetRules(this))
		{
			if (GetActorLocation().Z < Rules->GetKillZ())
			{
				LastDamageType = TEXT("Engine.fell");
				Explode(LastDamager.Get(), TEXT("Fall"));
				return;
			}
		}
	}
	UpdateVisuals(DeltaSeconds);
	UpdateCamera(DeltaSeconds);
	TickArtShowcase();

	// Local camera FOV follows the user setting.
	if (AArenaPlayerController* LPC = Cast<AArenaPlayerController>(GetController()))
	{
		if (LPC->IsLocalController() && Camera)
		{
			Camera->SetFieldOfView(LPC->GetCameraFOV());
		}
	}
}

FVector AArenaONS_Vehicle::TraceAimPoint(const FVector& ViewLoc, const FRotator& ViewRot, int32 Seat) const
{
	UWorld* World = GetWorld();
	const FVector Dir = ViewRot.Vector();
	const FVector End = ViewLoc + Dir * (GetArms().Guns.IsValidIndex(GetGunOf(Seat)) ? GetArms().Guns[GetGunOf(Seat)].AimRange : 20000.f);
	FCollisionQueryParams QP(SCENE_QUERY_STAT(ArenaONSAim), false, this);
	AddIgnoredActors(QP);
	FHitResult Hit;
	if (World && World->LineTraceSingleByChannel(Hit, ViewLoc, End, ECC_Weapon, QP))
	{
		// Ignore hits closer than the vehicle itself (camera inside geometry)
		if (FVector::DotProduct(FVector(Hit.ImpactPoint) - GetActorLocation(), Dir) > 0.f)
		{
			return Hit.ImpactPoint;
		}
	}
	return End;
}

void AArenaONS_Vehicle::GatherPlayerInput(APlayerController* PC, float DeltaSeconds)
{
	const FVector Move = ConsumeMovementInputVector();
	if (const AArenaPlayerController* APC = Cast<AArenaPlayerController>(PC))
	{
		if (APC->IsPauseMenuOpen())
		{
			return;
		}
	}
	const FRotator Ctrl = PC->GetControlRotation();
	const FRotator YawRot(0.f, Ctrl.Yaw, 0.f);
	const FRotationMatrix M(YawRot);
	Input.Throttle = FMath::Clamp(FVector::DotProduct(Move, M.GetUnitAxis(EAxis::X)), -1.f, 1.f);
	Input.Steer = FMath::Clamp(FVector::DotProduct(Move, M.GetUnitAxis(EAxis::Y)), -1.f, 1.f);
	Input.bFire = PC->IsInputKeyDown(EKeys::LeftMouseButton) || PC->IsInputKeyDown(EKeys::Gamepad_RightTrigger);
	Input.bAltFire = PC->IsInputKeyDown(EKeys::RightMouseButton) || PC->IsInputKeyDown(EKeys::Gamepad_LeftTrigger);
	Input.bJump = PC->IsInputKeyDown(EKeys::SpaceBar) || PC->IsInputKeyDown(EKeys::Gamepad_FaceButton_Bottom);
	const bool bDown = PC->IsInputKeyDown(EKeys::C) || PC->IsInputKeyDown(EKeys::LeftControl) || PC->IsInputKeyDown(EKeys::Gamepad_RightThumbstick);
	Input.Rise = (Input.bJump ? 1.f : 0.f) - (bDown ? 1.f : 0.f);
	Input.bUse = PC->WasInputKeyJustPressed(EKeys::E) || PC->WasInputKeyJustPressed(EKeys::Gamepad_FaceButton_Left);
	Input.DesiredYaw = Ctrl.Yaw;
	Input.bHasDesiredYaw = true;
	Input.AimRotation = Ctrl;
	const FVector ViewLoc = Camera ? Camera->GetComponentLocation() : GetPawnViewLocation();
	Input.AimPoint = TraceAimPoint(ViewLoc, Ctrl, 0);
}

// =============================================================================================
// Physics
// =============================================================================================

void AArenaONS_Vehicle::StartKarma()
{
	UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this);
	bKarma = Effects && Effects->GetVehicleRules(*this, Karma);
	const ArenaArtVehicles::FVehicleArt* const Art = ArtRig.IsValid() ? ArtRig.Art : nullptr;
	if (!bKarma || !Art)
	{
		bKarma = false;
		UE_LOG(LogOpenUT2k4, Warning, TEXT("ONS: no rules to drive a %s by"), *GetVehicleName());
		return;
	}
	for (int32 i = 0; i < Karma.WheelBones.Num(); ++i)
	{
		// (SVehicleWheel.WheelPosition, which its engine gets that way)
		const FVector At = ArtRig.GetWheelPlace(Karma.WheelBones[i], Karma.WheelOffsets[i]);
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("ONS: %s wheel %d at %s"), *GetVehicleName(), i, *At.ToString());
		Karma.Karma.Wheels[i].Place = { At.X, At.Y, At.Z };
	}
	Solver.P = Karma.Karma;
	Solver.P.DrawScale = Art->Scale;
	Solver.Reset();
	WheelSpins.Init(0.f, Karma.WheelBones.Num());

	// the body that is moved: its boxes, its mass (100 for one of Karma's, as UE2 counts it when something is pushed), where that is, how hard it is to turn
	ArenaKarmaHull::AddParts(*Body, Art->Hull, Karma);
	WeighBody();
	Body->SetNotifyRigidBodyCollision(true);
	Body->OnComponentHit.AddUniqueDynamic(this, &AArenaONS_Vehicle::OnHullHit);
	for (const ArenaKarma::FParams::FWheel& Wheel : Solver.P.Wheels)
	{
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("ONS:   wheel at %.2f %.2f %.2f, radius %.1f"), Wheel.Place.X, Wheel.Place.Y, Wheel.Place.Z, Wheel.Radius);
	}
}

void AArenaONS_Vehicle::WeighBody()
{
	ArenaKarmaHull::Weigh(*Body, Karma, ArtRig.Art->MeshOffset);
}

void AArenaONS_Vehicle::SimulatePhysics(float DeltaSeconds)
{
	const UWorld* const World = GetWorld();
	if (!bKarma || !Body || !World || !Body->IsSimulatingPhysics() || DeltaSeconds <= 0.f)
	{
		return;
	}
	constexpr double Scale = ArenaUE2World::Scale;
	const double Now = World->GetTimeSeconds();
	const bool bDriven = GetController() != nullptr;
	const ArenaKarma::EKind Kind = Solver.P.Kind;

	// what stands still stays there until something moves it (Karma puts it to sleep, too)
	if (bAsleep && !bDriven && FlipLeft <= 0.f && !Body->IsAnyRigidBodyAwake())
	{
		return;
	}
	if (bAsleep || !Body->IsAnyRigidBodyAwake())
	{
		bAsleep = false;
		Body->WakeAllRigidBodies(); // (the little speed of one frame doesn't)
	}

	// (here, when what it lies on has pushed back)
	const FVector Moves = Body->GetPhysicsLinearVelocity();
	const bool bDozes = !Solver.IsKicked() && ArenaKarmaHull::Dozes(LastMoves, Moves, Body->GetPhysicsAngularVelocityInRadians(), Karma.TimeScale, DeltaSeconds);
	LastMoves = Moves;

	// ---- what pulls it: the gravity of where it is, and what slows it down there (PhysicsVolume.KExtraLinearDamping ...)
	const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(this);
	const FTransform Hull = Body->GetComponentTransform();
	const FVector Pull = Zones && Zones->HasVolumes() ? Zones->GetGravityAt(Hull.GetLocation()) : FVector(0.0, 0.0, World->GetGravityZ());
	FVector Gravity = Pull * (ArenaTuning::GravityScale * Karma.GravityScale / Scale);
	FVector Force = FVector::ZeroVector, Torque = FVector::ZeroVector;
	Solver.P.LinearDamping = Karma.Karma.LinearDamping;
	Solver.P.AngularDamping = Karma.Karma.AngularDamping;
	if (const AArenaPhysicsVolume* const Volume = Zones && Zones->HasVolumes() ? Zones->GetPhysicsVolumeAt(Hull.GetLocation()) : nullptr)
	{
		Solver.P.LinearDamping += FMath::Max(Volume->KExtraLinearDamping, 0.f);
		Solver.P.AngularDamping += FMath::Max(Volume->KExtraAngularDamping, 0.f);
		if (Volume->bWaterVolume)
		{
			Gravity *= 1.0 - GetSpec().KBuoyancy * Volume->KBuoyancy;
		}
	}

	// ---- its driver
	ArenaKarma::FInput Drive;
	Drive.bDriven = bDriven;
	Drive.Throttle = Input.Throttle;
	Drive.Steer = -Input.Steer;
	Drive.Rise = Input.bJump ? 1.0 : Input.Rise;
	Drive.ViewYaw = FMath::DegreesToRadians(Input.bHasDesiredYaw ? Input.DesiredYaw : Hull.Rotator().Yaw);
	if (Kind == ArenaKarma::EKind::Flying && Zones && Hull.TransformPosition(ArtRig.Art->MeshOffset).Z > Zones->StallZ)
	{
		Drive.Rise = -1.0;
	}
	if (Karma.JumpForce > 0.f)
	{
		// ONSHoverBike.CheckJumpDuck, KApplyForce
		const bool bTouches = std::find(Solver.Touching.begin(), Solver.Touching.end(), true) != Solver.Touching.end(), bWasDucking = bDucks;
		JumpLeft -= DeltaSeconds;
		bDucks = false;
		if (!bDriven)
		{
			JumpLeft = 0.f;
		}
		else if (JumpLeft <= 0.f && Drive.Rise > 0.0 && bTouches && !bWasDucking && Now - Karma.JumpDelay >= LastJumpTime)
		{
			LastJumpTime = float(Now);
			JumpLeft = Karma.JumpTime;
			bJustJumped = true;
		}
		else if (Drive.Rise < 0.0 || Input.bAltFire)
		{
			bDucks = true;
			JumpLeft = 0.f;
		}
		Force.Z += JumpLeft > 0.f ? Karma.JumpForce : 0.f;
		Force.Z -= bDucks ? Karma.DuckForce : 0.f;
	}
	const FVector Up = Hull.GetUnitAxis(EAxis::Z);
	if (FlipLeft > 0.f)
	{
		// SVehicle.KApplyForce
		FlipLeft -= DeltaSeconds;
		Torque = (FlipAxis ^ Up).GetSafeNormal() * (Karma.FlipTorque * FMath::Acos(FMath::Clamp(Up.Z, -1.0, 1.0)) / UE_DOUBLE_PI);
	}

	// ---- in steps that its springs can follow
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleGround), false, this);
	AddIgnoredActors(Query);
	ArenaKarmaHull::Step(*Body, Karma, Solver, ArtRig.Art->MeshOffset, Drive, { Gravity, Force, Torque }, Query, DeltaSeconds, &WheelSpins);
	const FVector Velocity = Body->GetPhysicsLinearVelocity(), Spin = Body->GetPhysicsAngularVelocityInRadians();
	TakeImpact(DeltaSeconds);

	StillFor = !bDriven && FlipLeft <= 0.f && bDozes ? StillFor + DeltaSeconds : 0.f;
	if (StillFor > 0.05f)
	{
		StillFor = 0.f;
		bAsleep = true;
		Body->SetPhysicsLinearVelocity(FVector::ZeroVector);
		Body->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
		Body->PutAllRigidBodiesToSleep();
	}
}

void AArenaONS_Vehicle::Push(const FVector& Impulse, const FVector& At)
{
	if (!bKarma || !Body || !Body->IsSimulatingPhysics() || Impulse.IsZero())
	{
		return;
	}
	ArenaKarmaHull::Push(*Body, Karma, Solver, Impulse, At.IsZero() ? nullptr : &At);
	bAsleep = false;
	Body->WakeAllRigidBodies();
}

void AArenaONS_Vehicle::OnHullHit(UPrimitiveComponent* HitComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	// ONSVehicle.KImpact, which comes for a speed of KImpactThreshold where the two meet
	const FVector Arm = FVector(Hit.ImpactPoint) - Body->GetCenterOfMass();
	const double Speed = FMath::Abs((LastVelocity + (LastSpin ^ Arm)) | FVector(Hit.ImpactNormal)) / (ArenaUE2World::Scale * Karma.TimeScale);
	if (Speed > Karma.ImpactSpeed)
	{
		ImpactTicksLeft = Karma.ImpactTicks;
	}
}

void AArenaONS_Vehicle::TakeImpact(float DeltaSeconds)
{
	const FVector Velocity = Body->GetPhysicsLinearVelocity();
	if (ImpactTicksLeft > 0)
	{
		--ImpactTicksLeft;
		const double Slowing = (Velocity - LastVelocity).Size() / (ArenaUE2World::Scale * FMath::Square(double(Karma.TimeScale)) * DeltaSeconds);
		if (Slowing > Karma.ImpactSlowing)
		{
			// ONSVehicle.TakeImpactDamage
			bImpactDamage = true;
			FArenaHitInfo Info;
			Info.DamageType = TEXT("Onslaught.DamTypeONSVehicle");
			ArenaDamage::ApplyDamage(this, float(int32(Slowing * Karma.ImpactDamage)), GetController(), this, Info);
			bImpactDamage = false;
			if (bWrecked)
			{
				return;
			}
			if (UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this))
			{
				Effects->Bump(*this);
			}
		}
	}
	LastVelocity = Velocity;
	LastSpin = Body->GetPhysicsAngularVelocityInRadians();
}

bool AArenaONS_Vehicle::NeedsFlip() const
{
	const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(this);
	const FVector Pull = Zones && Zones->HasVolumes() ? Zones->GetGravityAt(GetActorLocation()) : -FVector::UpVector;
	return (GetActorUpVector() | -Pull.GetSafeNormal(UE_SMALL_NUMBER, -FVector::UpVector)) < -0.5;
}

bool AArenaONS_Vehicle::FlipOver(const FVector& Way)
{
	if (FlipLeft > 0.f)
	{
		return true;
	}
	if (!NeedsFlip())
	{
		return false;
	}
	if (bKarma && Karma.bCanFlip)
	{
		FlipLeft = Karma.FlipTime;
		FlipAxis = FVector(Way.X, Way.Y, 0.0);
	}
	return true;
}

// =============================================================================================
// Weapons
// =============================================================================================

void AArenaONS_Vehicle::UpdateWeapons(float DeltaSeconds)
{
	// (those of the other seats: AArenaONS_VehicleSeat::Tick; what they do: ArenaVehicleFire.cpp)
	if (AController* const C = GetController())
	{
		RunSeat(0, C, Input.bFire, Input.bAltFire, Input.AimPoint, DeltaSeconds);
	}
	RunBlades();
}

void AArenaONS_Vehicle::UpdateRoadkill(float DeltaSeconds)
{
	const FVector Velocity = Body && Body->IsSimulatingPhysics() ? Body->GetPhysicsLinearVelocity() : FVector::ZeroVector;
	UWorld* const World = GetWorld();
	const FVector Seen = Velocity / (ArenaUE2World::Scale * Karma.TimeScale); // (Actor.Velocity)
	if (!bKarma || !World || bAsleep || Seen.SizeSquared() < 1.0 || !ArenaONSVeh::IsPlayingPhase(this))
	{
		return;
	}
	// whom it meets on its way in this frame (a little less than it is, for those that stand on it or right beside it)
	constexpr double Skin = 4.0;
	const FTransform Hull = Body->GetComponentTransform();
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleRunOver), false, this);
	AddIgnoredActors(Query);
	TArray<AArenaCharacter*, TInlineAllocator<8>> Met;
	for (const FBox& Box : ArtRig.Art->Hull)
	{
		TArray<FOverlapResult> Overlaps;
		World->OverlapMultiByObjectType(Overlaps, Hull.TransformPosition(Box.GetCenter()) + Velocity * DeltaSeconds, Hull.GetRotation(), FCollisionObjectQueryParams(ECC_Pawn),
			FCollisionShape::MakeBox((Box.GetExtent() - FVector(Skin)).ComponentMax(FVector(1.0))), Query);
		for (const FOverlapResult& O : Overlaps)
		{
			if (AArenaCharacter* const Who = Cast<AArenaCharacter>(O.GetActor()); Who && Who->IsAlive() && Who->GetActorEnableCollision())
			{
				Met.AddUnique(Who);
			}
		}
	}
	AController* const By = GetController() ? GetController() : LastDriver.Get();
	const FString Class = Met.IsEmpty() ? FString() : UArenaScriptEffects::GetClassOf(*this);
	const auto Hurt = [this, By, &Class](AArenaCharacter& Who, float Damage, const FVector& Momentum, const TCHAR* Type)
	{
		FArenaHitInfo Info;
		Info.WeaponName = GetVehicleName();
		Info.DamageType = ArenaSP::GetStockValue(Class, Type);
		Info.HitLocation = Who.GetPlace();
		Info.Momentum = Momentum;
		ArenaDamage::ApplyDamage(&Who, Damage, By, this, Info);
	};
	for (AArenaCharacter* const Who : Met)
	{
		// UE2 pushes them along; who cannot give way is crushed (Vehicle.EncroachingOn), who can is run into (RanInto)
		const FVector Before = Who->GetActorLocation();
		const FVector Way = (Velocity + ((Body->GetPhysicsAngularVelocityInRadians()) ^ (Before - Body->GetCenterOfMass()))) * DeltaSeconds;
		FHitResult Wall;
		Who->GetCapsuleComponent()->IgnoreActorWhenMoving(this, true);
		Who->AddActorWorldOffset(FVector(Way.X, Way.Y, FMath::Max(Way.Z, 0.0)), true, &Wall);
		Who->GetCapsuleComponent()->IgnoreActorWhenMoving(this, false);
		if (Wall.bBlockingHit && Seen.Size() >= 10.0)
		{
			Hurt(*Who, 10000.f, Seen * ArenaUE2World::Scale, TEXT("CrushedDamageType"));
			continue;
		}
		const double Speed = Seen.Size();
		FVector Momentum = Seen * 0.25;
		if (By && By != Who->GetController() && ArenaONS::TeamOfController(By) >= 0 && ArenaONS::TeamOfController(By) == Who->GetTeam())
		{
			Momentum += (Seen ^ FVector::UpVector).GetSafeNormal() * (Speed * 0.25);
		}
		ArenaSounds::Play(World, ArenaRuntimeContent::LoadSoundByObjectPath(ArenaSP::GetStockValue(Class, TEXT("RanOverSound"))), Before, 2.5f * ArenaSounds::DefaultVolume, 400.f);
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("ONS: %s runs into %s with %.0f"), *GetVehicleName(), *Who->GetName(), Speed);
		Hurt(*Who, float(int32(Speed * 0.075)), Momentum * ArenaUE2World::Scale, TEXT("RanOverDamageType"));
	}
}

// =============================================================================================
// AI driving
// =============================================================================================

bool AArenaONS_Vehicle::FindAITarget(int32 Seat, const AActor* Current, AActor*& OutTarget, FVector& OutAimPoint) const
{
	UWorld* World = GetWorld();
	OutTarget = nullptr;
	if (!World)
	{
		return false;
	}
	const FArenaONS_VehicleSpec& S = GetSpec();
	// Vehicle.SightRadius; that of a space fighter reaches further. A gun shoots as far as ONSWeapon.MaxRange
	const float Sight = (S.Mode == EArenaONS_DriveMode::Flyer && !ArenaONSVeh::GetRules(this) ? 25000.f : 15000.f) * ArenaUE2World::Scale;
	const FArenaVehicleGun* const Gun = GetArms().Guns.IsValidIndex(GetGunOf(Seat)) ? &GetArms().Guns[GetGunOf(Seat)] : nullptr;
	const float Range = Gun ? Gun->AimRange : Sight;
	// (an SPMA shoots at what its camera sees)
	const bool bMortar = Seat == 0 && FindSpecial(FArenaVehicleGun::EKind::Mortar) != INDEX_NONE;
	const float SiegeRange = bMortar ? 15000.f * ArenaUE2World::Scale : Range;
	const FVector Eye = GetActorLocation() + FVector(0.f, 0.f, S.HalfExtent.Z + 50.f);
	FCollisionQueryParams QP(SCENE_QUERY_STAT(ArenaONSAISight), false, this);
	AddIgnoredActors(QP);

	const UArenaSquads* const Squads = UArenaSquads::Get(World);
	const AArenaBotController* const Bot = Cast<AArenaBotController>(GetSeatController(Seat));
	const AArenaGameMode* const GM = World->GetAuthGameMode<AArenaGameMode>();
	UArenaGameRules* const ModeRules = GM ? GM->GetRules() : nullptr;
	float BestScore = -TNumericLimits<float>::Max();
	FVector BestPoint = FVector::ZeroVector;
	AActor* Best = nullptr;
	// DestroyableObjective.KillEnemyFirst: what it is to destroy comes before any enemy
	if (S.Mode != EArenaONS_DriveMode::Flyer && !ArenaONSVeh::GetRules(this) && ModeRules)
	{
		ModeRules->GetVehicleSiegeTarget(Team, Eye, SiegeRange, Best, BestPoint);
	}
	const AArenaAS_TurretController* const Automatic = Cast<AArenaAS_TurretController>(LastDamager.Get());
	const APawn* const Hurts = World->GetTimeSeconds() - LastDamageTime > 3.f ? nullptr : Automatic ? Automatic->Turret.Get() : LastDamager.IsValid() ? LastDamager->GetPawn() : nullptr;
	// SquadAI.FindNewEnemyFor: the greatest threat of those it sees
	const auto Consider = [&](APawn& Who, AActor& Its, const FVector& Point)
	{
		const float Dist = FVector::Dist(Eye, Point);
		// (who is not in its view does not count, unless it is near or does damage)
		const bool bKnown = &Its == Current || Dist < 1500.f * ArenaUE2World::Scale || (!Current && Hurts && (Hurts == &Who || Hurts == &Its));
		if (Dist > Sight || (!bKnown && Bot && S.Mode != EArenaONS_DriveMode::Flyer && (Bot->GetControlRotation().Vector() | (Point - Eye).GetSafeNormal()) < Bot->GetSightCos()))
		{
			return;
		}
		float Score = Squads && Bot && Bot->GetArenaPawn() ? Squads->AssessThreat(*Bot, Who, true, Current) : 1.f - Dist / Sight;
		const AArenaONS_Vehicle* const Flies = Cast<AArenaONS_Vehicle>(&Its);
		Score -= Gun && !Gun->IsInstant(0) && Flies && Flies->GetSpec().Mode == EArenaONS_DriveMode::Flyer ? 3.f : 0.f; // (ONSVehicle.ModifyThreat)
		if (Best && Score <= BestScore)
		{
			return;
		}
		FCollisionQueryParams Q2 = QP;
		Q2.AddIgnoredActor(&Its);
		Q2.AddIgnoredActor(&Who);
		FHitResult Hit;
		if (World->LineTraceSingleByChannel(Hit, Eye, Point, ECC_Visibility, Q2))
		{
			return;
		}
		BestScore = Score;
		BestPoint = Point;
		Best = &Its;
	};
	if (!Best)
	{
		for (TActorIterator<AArenaCharacter> It(World); It; ++It)
		{
			const int32 Theirs = It->IsAlive() ? ArenaONS::TeamOfCharacter(*It) : Team;
			if (Theirs >= 0 && Theirs != Team)
			{
				AArenaONS_Vehicle* const Ridden = ArenaONS::GetRiddenVehicle(*It);
				AActor& Its = Ridden ? static_cast<AActor&>(*Ridden) : static_cast<AActor&>(**It);
				Consider(**It, Its, Its.GetActorLocation());
			}
		}
		for (TActorIterator<AArenaAS_Turret> It(World); It; ++It)
		{
			if (!It->IsDestroyedTurret() && It->GetTeam() != Team)
			{
				Consider(**It, **It, It->GetTargetPoint());
			}
		}
	}
	if (!Best)
	{
		// Siege: an attackable node / core in range
		if (UArenaRules_ONS* Rules = ArenaONSVeh::GetRules(this))
		{
			for (AArenaONS_PowerNode* Node : Rules->GetNodes())
			{
				if (!Node || !Node->IsAttackableBy(Team))
				{
					continue;
				}
				const FVector Point = Node->GetAimPoint();
				const float Dist = FVector::Dist(Eye, Point);
				if (Dist > SiegeRange || (Best && Dist >= BestScore))
				{
					continue;
				}
				FCollisionQueryParams Q2 = QP;
				Q2.AddIgnoredActor(Node);
				FHitResult Hit;
				if (!bMortar && World->LineTraceSingleByChannel(Hit, Eye, Point, ECC_Visibility, Q2))
				{
					continue;
				}
				BestScore = Dist;
				BestPoint = Point;
				Best = Node;
			}
		}
	}
	if (!Best && S.Mode == EArenaONS_DriveMode::Flyer && !ArenaONSVeh::GetRules(this))
	{
		// other modes (Assault): the mode's targets for vehicles
		AActor* Siege = nullptr;
		FVector SiegePoint;
		if (ModeRules && ModeRules->GetVehicleSiegeTarget(Team, Eye, Range, Siege, SiegePoint))
		{
			Best = Siege;
			BestPoint = SiegePoint;
		}
	}
	if (!Best)
	{
		return false;
	}
	// Lead moving targets with the speed of what the gun of that seat shoots (AIInfo.bLeadTarget).
	FArenaProjectileParams Shot;
	if (Gun && !Gun->IsInstant(0) && AArenaProjectile::ReadClass(Gun->GetProjectile(0, Team), Shot))
	{
		const float Dist = FVector::Dist(Eye, BestPoint);
		// (one with a motor is slow at first)
		const float Takes = Shot.Acceleration > 0.f ? (Shot.MaxSpeed - Shot.Speed) / Shot.Acceleration : 0.f, Early = (Shot.Speed + 0.5f * Shot.Acceleration * Takes) * Takes;
		const float Time = Dist > Early ? Takes + (Dist - Early) / FMath::Max(Shot.Acceleration > 0.f ? Shot.MaxSpeed : Shot.Speed, 1.f)
			: (FMath::Sqrt(FMath::Square(Shot.Speed) + 2.f * Shot.Acceleration * Dist) - Shot.Speed) / Shot.Acceleration;
		BestPoint += Best->GetVelocity() * FMath::Min(Time, 1.5f);
	}
	OutTarget = Best;
	OutAimPoint = BestPoint;
	return true;
}

FVector AArenaONS_Vehicle::GetAISteerTarget()
{
	const FVector Loc = GetActorLocation();
	const float Now = GetWorld()->GetTimeSeconds();
	// on a road it goes from point to point (Pawn.ReachedDestination: their cylinders touch)
	const float LookAhead = bAIOnRoad ? (GetBotData().Body.Radius + 40.f) * ArenaUE2World::Scale : FMath::Max(GetSpec().Mode == EArenaONS_DriveMode::Hover ? 380.f : 480.f, GetVelocity().Size2D() * 0.35f);
	while (AIPath.IsValidIndex(AIPathIndex) && AIPathIndex < AIPath.Num() - 1 && FVector::Dist2D(Loc, AIPath[AIPathIndex]) < LookAhead)
	{
		++AIPathIndex;
	}
	// Orbit guard: no progress towards the current point for a while -> skip it (or repath at the end).
	if (AIPath.IsValidIndex(AIPathIndex))
	{
		const float D = FVector::Dist2D(Loc, AIPath[AIPathIndex]);
		if (AIPathIndex != AIOrbitIndex || D < AIOrbitBestDist - 150.f)
		{
			AIOrbitIndex = AIPathIndex;
			AIOrbitBestDist = D;
			AIOrbitTime = Now;
		}
		else if (Now - AIOrbitTime > 3.f)
		{
			AIOrbitTime = Now;
			if (AIPathIndex < AIPath.Num() - 1)
			{
				++AIPathIndex;
			}
			else
			{
				AINextRepathTime = 0.f;
			}
		}
	}
	if (AIPath.IsValidIndex(AIPathIndex))
	{
		return AIPath[AIPathIndex];
	}
	return AIDestination;
}

void AArenaONS_Vehicle::GatherAIInput(AController* C, float DeltaSeconds)
{
	UWorld* World = GetWorld();
	const float Now = World->GetTimeSeconds();
	const FArenaONS_VehicleSpec& S = GetSpec();
	UArenaRules_ONS* Rules = ArenaONSVeh::GetRules(this);
	const FVector Loc = GetActorLocation();
	const float CurYaw = GetActorRotation().Yaw;
	const bool bPlayerAutopilot = Cast<APlayerController>(C) != nullptr;
	if (bPlayerAutopilot)
	{
		ConsumeMovementInputVector();
	}

	// ---- destination ----
	if (Now >= AINextDestTime)
	{
		AINextDestTime = Now + 2.f;
		FVector Dest = Loc;
		AArenaONS_PowerNode* Node = nullptr;
		bool bAttack = false;
		bool bHasDest = Rules && Rules->GetDriveDestination(C, Loc, Dest, Node, bAttack);
		if (!Rules)
		{
			// other modes with our vehicles (Assault maps): the mode's destination for the driver
			const AArenaGameMode* GM = World->GetAuthGameMode<AArenaGameMode>();
			UArenaGameRules* ModeRules = GM ? GM->GetRules() : nullptr;
			FArenaDriveGoal Goal;
			bHasDest = ModeRules && ModeRules->GetVehicleDriveDestination(C, Loc, Goal);
			Dest = Goal.Place;
			AIGoal = Goal;
		}
		else
		{
			AIGoal = FArenaDriveGoal();
			AIGoal.bMayBail = true;
		}
		if (bHasDest)
		{
			if (FVector::DistSquared(Dest, AIDestination) > FMath::Square(300.f))
			{
				AIDestination = Dest;
				AIPath.Reset();
				AINextRepathTime = 0.f;
			}
		}
		AITargetNode = Node;
		bAIAttackNode = bAttack;
		if (!bPlayerAutopilot && !(!Rules && S.Mode == EArenaONS_DriveMode::Flyer))
		{
			DecideToLeave(*C);
		}
	}
	if (Now >= AINextRepathTime && S.Mode != EArenaONS_DriveMode::Flyer)
	{
		AINextRepathTime = Now + 5.f;
		RepathAI(AIDestination);
	}

	// ---- target / aim ----
	if (Now >= AINextTargetTime)
	{
		AINextTargetTime = Now + 0.3f;
		AActor* Target = nullptr;
		FVector Aim;
		if (FindAITarget(0, AITarget.Get(), Target, Aim))
		{
			AITarget = Target;
			AITargetAim = Aim;
		}
		else
		{
			AITarget.Reset();
		}
		if (AActor* const First = Rules && S.Mode != EArenaONS_DriveMode::Flyer ? GetBotPriority(*C, Cast<APawn>(AITarget.Get())) : nullptr; First && !IsStand())
		{
			const AArenaONS_PowerNode* const Its = Cast<AArenaONS_PowerNode>(First);
			AITarget = First;
			AITargetAim = Its ? Its->GetAimPoint() : First->GetActorLocation();
		}
	}
	const bool bHasTarget = AITarget.IsValid();
	// a flyer outside Onslaught (AS-MotherShip's space fighters) never gets out: there is nowhere to walk to
	const bool bSpaceFlyer = !Rules && S.Mode == EArenaONS_DriveMode::Flyer;
	const FVector Eye = GetPawnViewLocation();
	const FVector AimPoint = bHasTarget ? AITargetAim : Eye + FRotator(-4.f, CurYaw, 0.f).Vector() * 3000.f;
	const FRotator DesiredAim = (AimPoint - Eye).Rotation();
	AIAimRotation = FMath::RInterpTo(AIAimRotation, DesiredAim, DeltaSeconds, 5.f);
	Input.AimRotation = AIAimRotation;
	Input.AimPoint = Eye + AIAimRotation.Vector() * FVector::Dist(Eye, AimPoint);
	C->SetControlRotation(AIAimRotation);

	// ---- arrival / staying ----
	const float DistToDest = FVector::Dist2D(Loc, AIDestination);
	AArenaONS_PowerNode* Node = AITargetNode.Get();
	const int32 OwnGun = GetGunOf(0);
	const bool bStay = OwnGun != INDEX_NONE && bAIAttackNode && Node && Node->IsAttackableBy(Team);
	const float StayRange = S.Mode == EArenaONS_DriveMode::Flyer ? 2500.f : 3200.f;
	bool bHold = false;
	if (!Rules && S.Mode != EArenaONS_DriveMode::Flyer)
	{
		// (DestroyableObjective.TellBotHowToDisable: it stops where its gun reaches it)
		bHold = bHasTarget && OwnGun != INDEX_NONE && AITarget->IsA<AArenaAS_Objective>() && CanAttack(OwnGun, *C, *AITarget);
	}
	else if (bStay && S.Mode != EArenaONS_DriveMode::Flyer && GetArms().Guns[OwnGun].Kind != FArenaVehicleGun::EKind::Mortar)
	{
		// ONSPowerCore.TellBotHowToDisable
		if (Now >= AINextSightTime)
		{
			AINextSightTime = Now + 0.5f;
			bAINodeVisible = CanAttack(OwnGun, *C, *Node);
		}
		bHold = bAINodeVisible;
	}
	else if (bStay && Node && FVector::Dist(Loc, Node->GetActorLocation()) < StayRange)
	{
		if (Now >= AINextSightTime)
		{
			AINextSightTime = Now + 0.5f;
			FCollisionQueryParams SQ(SCENE_QUERY_STAT(ArenaONSNodeSight), false, this);
			AddIgnoredActors(SQ);
			SQ.AddIgnoredActor(Node);
			FHitResult Block;
			bAINodeVisible = !World->LineTraceSingleByChannel(Block, GetPawnViewLocation(), Node->GetAimPoint(), ECC_Visibility, SQ);
		}
		bHold = bAINodeVisible;
	}
	else if (Rules && !bPlayerAutopilot && Node && !bAIAttackNode && FVector::Dist(Loc, Node->GetActorLocation()) < 1200.0 * ArenaUE2World::Scale)
	{
		// SquadAI.CheckSquadObjectives: who defends is in position here, if he sees it
		if (Now >= AINextSightTime)
		{
			AINextSightTime = Now + 0.5f;
			FCollisionQueryParams SQ(SCENE_QUERY_STAT(ArenaONSNodeSight), false, this);
			AddIgnoredActors(SQ);
			SQ.AddIgnoredActor(Node);
			bAINodeVisible = ArenaDamage::IsFree(World, GetPawnViewLocation(), Node->GetAimPoint(), SQ);
		}
		bHold = bAINodeVisible;
	}
	else if (bPlayerAutopilot && DistToDest < S.BotArriveRadius)
	{
		// (the debug autopilot exercises the exit code)
		Input.bUse = true;
	}
	bAIHolds = bHold;

	// ---- steering ----
	const FVector SteerTarget = (S.Mode == EArenaONS_DriveMode::Flyer || bHold) ? (bHold && Node ? Node->GetActorLocation() : AIDestination) : GetAISteerTarget();
	const float TargetYaw = (SteerTarget - Loc).Rotation().Yaw;
	const float Delta = FMath::FindDeltaAngleDegrees(CurYaw, TargetYaw);
	const float AbsDelta = FMath::Abs(Delta);
	const float Speed2D = GetVelocity().Size2D();
	const bool bReversing = Now < AIReverseUntil;

	switch (S.Mode)
	{
	case EArenaONS_DriveMode::Wheeled:
	{
		Input.Steer = FMath::Clamp(Delta / 30.f, -1.f, 1.f);
		Input.Throttle = AbsDelta > 100.f ? 0.5f : (AbsDelta > 45.f ? 0.75f : 1.f);
		// Too fast to make the turn: brake.
		const float TurnRadius = Speed2D / FMath::DegreesToRadians(FMath::Max(10.f, S.YawRate));
		if (AbsDelta > 35.f && FVector::Dist2D(Loc, SteerTarget) < TurnRadius * 1.6f)
		{
			Input.Throttle = Speed2D > 500.f ? -0.7f : 0.45f;
		}
		if (DistToDest < S.BotArriveRadius * 2.f)
		{
			Input.Throttle *= 0.6f;
		}
		break;
	}
	case EArenaONS_DriveMode::Tracked:
		Input.Steer = FMath::Clamp(Delta / 20.f, -1.f, 1.f);
		Input.Throttle = AbsDelta < 35.f ? 1.f : 0.15f;
		break;
	case EArenaONS_DriveMode::Hover:
		Input.DesiredYaw = TargetYaw;
		Input.bHasDesiredYaw = true;
		Input.Throttle = AbsDelta < 50.f ? 1.f : 0.35f;
		break;
	case EArenaONS_DriveMode::Flyer:
	{
		Input.DesiredYaw = bHasTarget && bHold ? DesiredAim.Yaw : TargetYaw;
		Input.bHasDesiredYaw = true;
		if (!Rules)
		{
			// Other modes (Assault: AS-MotherShip's space fighters): fly straight at the destination in 3D (the mode gives
			// a spot with a clear shot at its target), climb only over what is ahead, never land; close to it, slow down,
			// level with the target and turn to face it so the guns bear (UT2004's space fighter bots strafe and fire)
			FCollisionQueryParams QS(SCENE_QUERY_STAT(ArenaONSSpace), false, this);
			AddIgnoredActors(QS);
			const float Dist3D = FVector::Dist(Loc, AIDestination);
			float WantZ = AIDestination.Z;
			Input.Throttle = FMath::Clamp(Dist3D / 1500.f, 0.15f, 1.f) * (AbsDelta < 45.f ? 1.f : 0.3f);
			FHitResult Block;
			const FVector Ahead3D = Loc + FRotator(0.f, CurYaw, 0.f).Vector() * 1600.f;
			if (World->LineTraceSingleByChannel(Block, Loc, Ahead3D, ECC_Visibility, QS))
			{
				WantZ = Loc.Z + 800.f;
				Input.Throttle *= 0.3f;
			}
			if (Dist3D < 1800.f && bHasTarget)
			{
				Input.DesiredYaw = DesiredAim.Yaw;
				Input.Throttle = FMath::Abs(FMath::FindDeltaAngleDegrees(CurYaw, DesiredAim.Yaw)) < 20.f ? 0.15f : 0.f;
				WantZ = FMath::Lerp(AIDestination.Z, AITargetAim.Z, 0.5f);
				// strafe side to side while the guns bear (no sitting still under the defenders' turrets)
				Input.Steer = FMath::Sin(Now * 0.9f + float(GetUniqueID() % 17u)) > 0.f ? 0.8f : -0.8f;
			}
			Input.Rise = FMath::Clamp((WantZ - Loc.Z) / 300.f, -1.f, 1.f);
			break;
		}
		const float Dist2D = FVector::Dist2D(Loc, SteerTarget);
		Input.Throttle = FMath::Clamp(Dist2D / 1500.f, 0.f, 1.f) * (AbsDelta < 45.f ? 1.f : 0.3f);
		// Altitude: stay well above the ground, climb over obstacles, land at the destination.
		float GroundZ = Loc.Z - 2000.f;
		FCollisionQueryParams QP(SCENE_QUERY_STAT(ArenaONSAlt), false, this);
		AddIgnoredActors(QP);
		FHitResult Hit;
		if (World->LineTraceSingleByChannel(Hit, Loc, Loc - FVector(0.f, 0.f, 5000.f), ECC_Visibility, QP))
		{
			GroundZ = Hit.ImpactPoint.Z;
		}
		float DesiredZ = FMath::Max(GroundZ + 750.f, AIDestination.Z + 600.f);
		const FVector Ahead = Loc + FRotator(0.f, CurYaw, 0.f).Vector() * 1600.f;
		if (World->LineTraceSingleByChannel(Hit, Loc, Ahead, ECC_Visibility, QP))
		{
			DesiredZ = Loc.Z + 800.f;
			Input.Throttle *= 0.3f;
		}
		if (!bHold && DistToDest < S.BotArriveRadius * 1.5f)
		{
			// Land only where the ground is at the objective's level (never into a chasm).
			if (GroundZ > AIDestination.Z - 250.f)
			{
				DesiredZ = GroundZ;
				Input.Throttle = FMath::Min(Input.Throttle, 0.25f);
			}
			else
			{
				DesiredZ = AIDestination.Z + 450.f;
			}
		}
		if (bHold)
		{
			Input.Throttle = 0.f;
			DesiredZ = FMath::Max(DesiredZ, GroundZ + 900.f);
		}
		Input.Rise = FMath::Clamp((DesiredZ - Loc.Z) / 300.f, -1.f, 1.f);
		break;
	}
	}
	if (S.Mode == EArenaONS_DriveMode::Stands)
	{
		ChooseFire(0, *C, AITarget.Get(), Input.AimPoint, Input.bFire, Input.bAltFire);
		return;
	}
	if (bHold && S.Mode != EArenaONS_DriveMode::Flyer)
	{
		// Turn to face it but don't advance (tank turret does the aiming)
		Input.Throttle = 0.f;
		if (S.Mode == EArenaONS_DriveMode::Hover)
		{
			Input.DesiredYaw = DesiredAim.Yaw;
		}
	}

	// ---- what its gun asks of it ----
	const bool bStays = StaysForSpecial(*C);
	if (bStays)
	{
		Input.Throttle = Input.Steer = 0.f;
		Input.bUse = false;
	}
	if (AIRise.IsSet() && bHold && Buttons[0].bWill[1] && S.Mode == EArenaONS_DriveMode::Flyer)
	{
		// ONSDualAttackCraft.Tick
		constexpr double Unit = ArenaUE2World::Scale;
		const FVector Velocity = GetKarmaVelocity() / Unit;
		FHitResult Floor;
		FCollisionQueryParams RQ(SCENE_QUERY_STAT(ArenaONSRise), false, this);
		AddIgnoredActors(RQ);
		Input.Rise = *AIRise;
		if (Input.Rise < 0.f && Velocity.Z < 0.0)
		{
			Input.Rise = Velocity.Z < -2000.0 ? -0.1f : Input.Rise;
			if (World->LineTraceSingleByObjectType(Floor, Loc, Loc - FVector(0.0, 0.0, 2000.0 * Unit), FCollisionObjectQueryParams(ECC_WorldStatic), RQ) && Floor.Distance / Unit / -Velocity.Z < 0.85)
			{
				Input.Rise = 1.f;
			}
		}
		else if (Input.Rise == 0.f && World->LineTraceTestByObjectType(Loc, Loc - FVector(0.0, 0.0, 300.0 * Unit), FCollisionObjectQueryParams(ECC_WorldStatic), RQ))
		{
			Input.Rise = FMath::Clamp(float(-Velocity.Z / 200.0), 0.f, 1.f);
		}
	}

	// ---- edge guard: don't drive off ledges / into chasms ----
	if (S.Mode != EArenaONS_DriveMode::Flyer && !bReversing && !bAIOnRoad && Input.Throttle > 0.f)
	{
		const FVector Vel = GetVelocity();
		const FVector Dir = Vel.Size2D() > 250.f ? Vel.GetSafeNormal2D() : GetActorForwardVector().GetSafeNormal2D();
		const FVector Side(-Dir.Y, Dir.X, 0.f);
		const float Near = S.HalfExtent.X + 110.f;
		const float Far = S.HalfExtent.X + FMath::Clamp(Vel.Size2D() * 0.5f, 200.f, 900.f);
		FCollisionQueryParams EQ(SCENE_QUERY_STAT(ArenaONSEdge), false, this);
		AddIgnoredActors(EQ);
		auto HasFloor = [&](const FVector& Probe)
		{
			FHitResult Floor;
			return World->LineTraceSingleByChannel(Floor, Probe + FVector(0.f, 0.f, 150.f), Probe - FVector(0.f, 0.f, 420.f), ECC_Visibility, EQ);
		};
		bool bNearEdge = false;
		bool bFarEdge = false;
		for (const float SideMul : { -1.f, 0.f, 1.f })
		{
			const FVector Lateral = Side * SideMul * S.HalfExtent.Y;
			bNearEdge |= !HasFloor(Loc + Dir * Near + Lateral);
			bFarEdge |= !HasFloor(Loc + Dir * Far + Lateral);
		}
		// Hover craft: keep off the walls (and out of wall openings).
		if (S.Mode == EArenaONS_DriveMode::Hover)
		{
			for (const float SideMul : { -1.f, 1.f })
			{
				FHitResult Wall;
				if (World->LineTraceSingleByChannel(Wall, Loc, Loc + Side * SideMul * (S.HalfExtent.Y + 130.f), ECC_Visibility, EQ))
				{
					Input.Steer = FMath::Clamp(Input.Steer - SideMul * 0.7f, -1.f, 1.f);
				}
			}
		}
		// Side drop-offs (narrow bridges): steer / strafe away from the open side.
		for (const float SideMul : { -1.f, 1.f })
		{
			const FVector SideProbe = Loc + Side * SideMul * (S.HalfExtent.Y + 140.f) + Dir * S.HalfExtent.X * 0.5f;
			if (!HasFloor(SideProbe))
			{
				Input.Steer = FMath::Clamp(Input.Steer - SideMul * 0.8f, -1.f, 1.f);
				if (S.Mode == EArenaONS_DriveMode::Hover)
				{
					Input.Throttle = FMath::Min(Input.Throttle, 0.6f);
				}
			}
		}
		if (bNearEdge)
		{
			// Right at the edge: back off and turn away.
			Input.Throttle = -1.f;
			Input.bJump = false;
			if (Speed2D < 250.f)
			{
				AIReverseUntil = Now + 1.f;
				AIReverseSteer = Delta > 0.f ? -1.f : 1.f;
				AIPath.Reset();
				AINextRepathTime = Now + 1.1f;
			}
		}
		else if (bFarEdge)
		{
			Input.Throttle = Speed2D > 400.f ? -0.8f : 0.3f;
			Input.bJump = false;
		}
	}

	// ---- stuck handling (ground) ----
	if (S.Mode != EArenaONS_DriveMode::Flyer)
	{
		if (bStays)
		{
			AIStuckTime = 0.f;
		}
		else if (bReversing)
		{
			Input.Throttle = -1.f;
			Input.Steer = AIReverseSteer;
			if (S.Mode == EArenaONS_DriveMode::Hover)
			{
				Input.Steer = AIReverseSteer;
				Input.bHasDesiredYaw = false;
			}
		}
		else if (FMath::Abs(Input.Throttle) > 0.3f && Speed2D < 140.f && Now - EnterTime > 2.f)
		{
			AIStuckTime += DeltaSeconds;
			if (AIStuckTime > 1.6f)
			{
				AIStuckTime = 0.f;
				++AIStuckCount;
				if (UE_LOG_ACTIVE(LogOpenUT2k4, Verbose))
				{
					FString Before;
					for (const double Way : { 1.0, -1.0 })
					{
						FCollisionQueryParams BQ(SCENE_QUERY_STAT(ArenaONSStuck), false, this);
						AddIgnoredActors(BQ);
						FHitResult By;
						const FVector Ahead = GetActorForwardVector() * Way * 100.0;
						Before += World->SweepSingleByChannel(By, Loc, Loc + Ahead, GetActorQuat(), ECC_Vehicle, FCollisionShape::MakeBox(S.HalfExtent * 0.98f), BQ)
							? FString::Printf(TEXT(" %s.%s at %.0f normal %s%s"), *GetNameSafe(By.GetActor()), *GetNameSafe(By.GetComponent()), By.Distance, *By.ImpactNormal.ToCompactString(), By.bStartPenetrating ? TEXT(" in it") : TEXT("")) : FString(TEXT(" nothing"));
						Before += Way > 0.0 ? TEXT(" ahead,") : TEXT(" behind");
					}
					UE_LOG(LogOpenUT2k4, Verbose, TEXT("Vehicle bot: %s doesn't move at %s:%s"), *GetVehicleName(), *(Loc / ArenaUE2World::Scale).ToCompactString(), *Before);
				}
				AIReverseUntil = Now + 1.3f;
				AIReverseSteer = Delta > 0.f ? -1.f : 1.f;
				AINextRepathTime = Now + 1.4f;
				AIPath.Reset();
			}
		}
		else
		{
			AIStuckTime = FMath::Max(0.f, AIStuckTime - DeltaSeconds);
		}
	}
	if (Now >= AIProgressCheckTime)
	{
		AIProgressCheckTime = Now + 8.f;
		if (bSpaceFlyer && FVector::Dist(Loc, AIDestination) < 1800.f)
		{
			AIStuckCount = 0; // holding at its firing spot
		}
		else if (!bHold && !bStays && FVector::Dist(Loc, AILastPos) < 400.f)
		{
			AIStuckCount += S.Mode == EArenaONS_DriveMode::Flyer ? 2 : 1;
		}
		AILastPos = Loc;
	}
	if (AIStuckCount >= 5 && bSpaceFlyer)
	{
		// hung up on the hull: climb clear for a while and pick the destination again
		AIStuckCount = 0;
		AISpaceClimbUntil = Now + 2.5f;
		AINextDestTime = 0.f;
	}
	if (bSpaceFlyer && Now < AISpaceClimbUntil)
	{
		Input.Rise = 1.f;
		Input.Throttle = -0.3f;
	}

	// ---- shooting ----
	ChooseFire(0, *C, AITarget.Get(), Input.AimPoint, Input.bFire, Input.bAltFire);

	if (Now >= AINextLogTime)
	{
		AINextLogTime = Now + 6.f;
		const APlayerState* PS = C->PlayerState;
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("Vehicle bot: %s at %s (%s) heads for %s, throttle %.2f, steer %.2f, reverses %d"), *GetVehicleName(), *(Loc / ArenaUE2World::Scale).ToCompactString(), *GetActorRotation().ToCompactString(),
			*(GetAISteerTarget() / ArenaUE2World::Scale).ToCompactString(), Input.Throttle, Input.Steer, Now < AIReverseUntil);
		UE_LOG(LogOpenUT2k4, Log, TEXT("ONS: %s driving %s: dist %.0f to %s, speed %.0f, path %d/%d, stuck %d%s%s"),
			PS ? *PS->GetPlayerName() : TEXT("?"), *GetVehicleName(), DistToDest, Node ? *Node->GetNodeName() : TEXT("(none)"), GetVelocity().Size(),
			AIPathIndex, AIPath.Num(), AIStuckCount, bHasTarget ? TEXT(", shooting") : TEXT(""), bHold ? TEXT(", holding") : TEXT(""));
		FString Loads;
		for (const auto& Wheel : Solver.Wheels)
		{
			Loads += FString::Printf(TEXT(" %.0f"), Wheel.Load);
		}
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("ONS:   at %s, up %s, throttle %.2f steer %.2f rise %.2f, touches %d, gear %d, rpm %.0f, loads%s, awake %d"), *Loc.ToCompactString(), *GetActorUpVector().ToCompactString(),
			Input.Throttle, Input.Steer, Input.Rise, Solver.bOnGround ? 1 : 0, Solver.Gear, Solver.Rpm, *Loads, Body->IsAnyRigidBodyAwake() ? 1 : 0);
	}
}

// =============================================================================================
// Visuals
// =============================================================================================

UStaticMeshComponent* AArenaONS_Vehicle::AddPart(USceneComponent* Parent, UStaticMesh* Mesh, const FVector& Loc, const FRotator& Rot, const FVector& SizeCm, UMaterialInterface* Material, bool bShadow)
{
	if (!Mesh || !Parent)
	{
		return nullptr;
	}
	UStaticMeshComponent* Part = NewObject<UStaticMeshComponent>(this);
	Part->SetMobility(EComponentMobility::Movable);
	Part->SetStaticMesh(Mesh);
	Part->SetupAttachment(Parent);
	Part->SetRelativeTransform(FTransform(Rot, Loc, SizeCm / 100.f));
	Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Part->SetCollisionResponseToAllChannels(ECR_Ignore);
	Part->SetGenerateOverlapEvents(false);
	Part->SetCanEverAffectNavigation(false);
	Part->SetCastShadow(bShadow);
	if (Material)
	{
		Part->SetMaterial(0, Material);
	}
	Part->RegisterComponent();
	Parts.Add(Part);
	return Part;
}

void AArenaONS_Vehicle::BuildModel()
{
	if (bModelBuilt)
	{
		return;
	}
	bModelBuilt = true;
	if (UsesArtModel() && BuildArtModel())
	{
		BuiltTeam = Team;
		return;
	}
	UStaticMesh* Cube = ArenaAssets::Cube();
	UStaticMesh* Cyl = ArenaAssets::Cylinder();
	UStaticMesh* Sphere = ArenaAssets::Sphere();
	UStaticMesh* Cone = ArenaAssets::Cone();
	const FLinearColor TeamCol = TeamTint(Team);
	const FRotator AlongX(-90.f, 0.f, 0.f); // cylinder / cone axis -> +X
	const FRotator AlongY(0.f, 0.f, 90.f);  // cylinder axis -> Y (wheels)

	auto Paint = [this, &TeamCol]() { return ArenaAssets::MakeSurface(this, FMath::Lerp(FLinearColor(0.42f, 0.43f, 0.45f), TeamCol, 0.4f), 0.45f, 0.5f); };
	auto Metal = [this]() { return ArenaAssets::MakeSurface(this, FLinearColor(0.12f, 0.12f, 0.13f), 0.4f, 0.85f); };
	auto Rubber = [this]() { return ArenaAssets::MakeSurface(this, FLinearColor(0.03f, 0.03f, 0.03f), 0.9f, 0.f); };
	auto Glass = [this]() { return ArenaAssets::MakeGlow(this, FLinearColor(0.35f, 0.7f, 1.f), 1.5f, 0.55f); };
	auto Glow = [this, &TeamCol](float I) { return ArenaAssets::MakeGlow(this, TeamCol, I); };

	auto P = [&](USceneComponent* Parent, UStaticMesh* Mesh, const FVector& L, const FRotator& R, const FVector& Sz, bool bPaint)
	{
		UStaticMeshComponent* C = AddPart(Parent, Mesh, L, R, Sz, bPaint ? Paint() : Metal());
		if (C && bPaint)
		{
			TeamPaintParts.Add(C);
		}
		return C;
	};
	auto G = [&](USceneComponent* Parent, UStaticMesh* Mesh, const FVector& L, const FRotator& R, const FVector& Sz, float I)
	{
		UStaticMeshComponent* C = AddPart(Parent, Mesh, L, R, Sz, Glow(I), false);
		if (C)
		{
			TeamGlowParts.Add(C);
		}
		return C;
	};
	auto Wheel = [&](const FVector& At, float Diameter, float Width)
	{
		USceneComponent* W = NewObject<USceneComponent>(this);
		W->SetupAttachment(VisualRoot);
		W->SetRelativeLocation(At);
		W->RegisterComponent();
		WheelRoots.Add(W);
		USceneComponent* Spin = NewObject<USceneComponent>(this);
		Spin->SetupAttachment(W);
		Spin->RegisterComponent();
		AddPart(Spin, Cyl, FVector::ZeroVector, AlongY, FVector(Diameter, Diameter, Width), Rubber());
		AddPart(Spin, Cube, FVector::ZeroVector, AlongY, FVector(Diameter * 0.75f, Diameter * 0.12f, Width + 2.f), Metal());
		UStaticMeshComponent* Hub = AddPart(Spin, Cyl, FVector::ZeroVector, AlongY, FVector(Diameter * 0.4f, Diameter * 0.4f, Width + 4.f), Glow(4.f), false);
		TeamGlowParts.Add(Hub);
	};

	switch (VehicleType)
	{
	case EArenaONS_VehicleType::Wisp:
	{
		P(VisualRoot, Cube, FVector(0.f, 0.f, 0.f), FRotator::ZeroRotator, FVector(210.f, 70.f, 24.f), true);
		P(VisualRoot, Cone, FVector(138.f, 0.f, 0.f), AlongX, FVector(66.f, 46.f, 80.f), true);
		for (const float SY : { -1.f, 1.f })
		{
			P(VisualRoot, Cyl, FVector(0.f, SY * 60.f, -6.f), AlongX, FVector(34.f, 34.f, 230.f), false);
			P(VisualRoot, Cone, FVector(128.f, SY * 60.f, -6.f), AlongX, FVector(34.f, 34.f, 36.f), false);
			G(VisualRoot, Cube, FVector(0.f, SY * 60.f, 12.f), FRotator::ZeroRotator, FVector(170.f, 6.f, 4.f), 8.f);
			P(VisualRoot, Cube, FVector(-95.f, SY * 26.f, 28.f), FRotator(0.f, 0.f, SY * -22.f), FVector(50.f, 6.f, 40.f), true);
			AddPart(VisualRoot, Cyl, FVector(120.f, SY * 40.f, -2.f), AlongX, FVector(10.f, 10.f, 50.f), Metal());
		}
		AddPart(VisualRoot, Sphere, FVector(-5.f, 0.f, 18.f), FRotator::ZeroRotator, FVector(80.f, 48.f, 32.f), Glass(), false);
		for (const FVector& Pt : GetSpec().SuspensionPoints)
		{
			UStaticMeshComponent* T = G(VisualRoot, Cyl, Pt + FVector(0.f, 0.f, -8.f), FRotator::ZeroRotator, FVector(40.f, 40.f, 4.f), 10.f);
			ThrusterParts.Add(T);
		}
		G(VisualRoot, Cyl, FVector(-112.f, 0.f, 2.f), FRotator(90.f, 0.f, 0.f), FVector(30.f, 30.f, 4.f), 12.f);
		break;
	}
	case EArenaONS_VehicleType::Dustrunner:
	{
		AddPart(VisualRoot, Cube, FVector(0.f, 0.f, -10.f), FRotator::ZeroRotator, FVector(290.f, 140.f, 18.f), Metal());
		P(VisualRoot, Cube, FVector(80.f, 0.f, 10.f), FRotator(-6.f, 0.f, 0.f), FVector(120.f, 150.f, 34.f), true);
		P(VisualRoot, Cube, FVector(-105.f, 0.f, 8.f), FRotator::ZeroRotator, FVector(80.f, 150.f, 30.f), true);
		AddPart(VisualRoot, Cube, FVector(-15.f, 0.f, 18.f), FRotator::ZeroRotator, FVector(50.f, 50.f, 30.f), Rubber());
		for (const float SX : { -1.f, 1.f })
		{
			for (const float SY : { -1.f, 1.f })
			{
				AddPart(VisualRoot, Cyl, FVector(SX * 35.f - 15.f, SY * 58.f, 52.f), FRotator::ZeroRotator, FVector(7.f, 7.f, 70.f), Metal());
			}
			AddPart(VisualRoot, Cyl, FVector(SX * 35.f - 15.f, 0.f, 88.f), AlongY, FVector(7.f, 7.f, 122.f), Metal());
		}
		for (const float SY : { -1.f, 1.f })
		{
			AddPart(VisualRoot, Cyl, FVector(-15.f, SY * 58.f, 88.f), AlongX, FVector(7.f, 7.f, 76.f), Metal());
			G(VisualRoot, Cube, FVector(0.f, SY * 76.f, 14.f), FRotator::ZeroRotator, FVector(270.f, 6.f, 5.f), 8.f);
			AddPart(VisualRoot, Sphere, FVector(150.f, SY * 50.f, 10.f), FRotator::ZeroRotator, FVector(16.f), ArenaAssets::MakeGlow(this, FLinearColor(1.f, 0.95f, 0.8f), 12.f), false);
			AddPart(VisualRoot, Cyl, FVector(150.f, SY * 30.f, 26.f), AlongX, FVector(9.f, 9.f, 60.f), Metal());
		}
		for (const FVector& Pt : GetSpec().SuspensionPoints)
		{
			Wheel(Pt + FVector(0.f, FMath::Sign(Pt.Y) * 8.f, -GetSpec().RestLength * 0.55f), 76.f, 34.f);
		}
		break;
	}
	case EArenaONS_VehicleType::Bulwark:
	{
		P(VisualRoot, Cube, FVector(0.f, 0.f, 0.f), FRotator::ZeroRotator, FVector(420.f, 250.f, 70.f), true);
		P(VisualRoot, Cube, FVector(215.f, 0.f, -8.f), FRotator(-28.f, 0.f, 0.f), FVector(80.f, 240.f, 50.f), true);
		P(VisualRoot, Cube, FVector(-205.f, 0.f, 0.f), FRotator::ZeroRotator, FVector(40.f, 220.f, 60.f), false);
		for (const float SY : { -1.f, 1.f })
		{
			AddPart(VisualRoot, Cube, FVector(0.f, SY * 150.f, -18.f), FRotator::ZeroRotator, FVector(490.f, 70.f, 80.f), Rubber());
			G(VisualRoot, Cube, FVector(0.f, SY * 186.f, 2.f), FRotator::ZeroRotator, FVector(440.f, 4.f, 6.f), 7.f);
			for (int32 i = 0; i < 5; ++i)
			{
				AddPart(VisualRoot, Cyl, FVector(-180.f + i * 90.f, SY * 187.f, -32.f), AlongY, FVector(46.f, 46.f, 8.f), Metal());
			}
			P(VisualRoot, Cube, FVector(0.f, SY * 150.f, 28.f), FRotator::ZeroRotator, FVector(470.f, 76.f, 12.f), true);
		}
		TurretRoot->SetRelativeLocation(FVector(-20.f, 0.f, 40.f));
		G(TurretRoot, Cyl, FVector(0.f, 0.f, 0.f), FRotator::ZeroRotator, FVector(236.f, 236.f, 5.f), 6.f);
		P(TurretRoot, Cube, FVector(0.f, 0.f, 26.f), FRotator::ZeroRotator, FVector(190.f, 170.f, 52.f), true);
		P(TurretRoot, Sphere, FVector(-10.f, 0.f, 50.f), FRotator::ZeroRotator, FVector(200.f, 170.f, 70.f), true);
		AddPart(TurretRoot, Cyl, FVector(-30.f, 40.f, 86.f), FRotator::ZeroRotator, FVector(40.f, 40.f, 12.f), Metal());
		BarrelRoot->SetRelativeLocation(FVector(80.f, 0.f, 36.f));
		AddPart(BarrelRoot, Cyl, FVector(160.f, 0.f, 0.f), AlongX, FVector(24.f, 24.f, 300.f), Metal());
		AddPart(BarrelRoot, Cyl, FVector(305.f, 0.f, 0.f), AlongX, FVector(38.f, 38.f, 34.f), Metal());
		G(BarrelRoot, Cyl, FVector(250.f, 0.f, 0.f), AlongX, FVector(28.f, 28.f, 8.f), 8.f);
		AddPart(BarrelRoot, Cyl, FVector(70.f, 42.f, -8.f), AlongX, FVector(9.f, 9.f, 90.f), Metal());
		break;
	}
	case EArenaONS_VehicleType::Kestrel:
	{
		P(VisualRoot, Sphere, FVector(0.f, 0.f, 0.f), FRotator::ZeroRotator, FVector(360.f, 120.f, 100.f), true);
		AddPart(VisualRoot, Sphere, FVector(95.f, 0.f, 28.f), FRotator::ZeroRotator, FVector(120.f, 80.f, 58.f), Glass(), false);
		P(VisualRoot, Cube, FVector(-20.f, 0.f, 0.f), FRotator::ZeroRotator, FVector(90.f, 420.f, 12.f), true);
		for (const float SY : { -1.f, 1.f })
		{
			AddPart(VisualRoot, Cyl, FVector(-10.f, SY * 210.f, 0.f), AlongX, FVector(32.f, 32.f, 130.f), Metal());
			AddPart(VisualRoot, Cone, FVector(65.f, SY * 210.f, 0.f), AlongX, FVector(32.f, 32.f, 30.f), Metal());
			UStaticMeshComponent* E = G(VisualRoot, Cyl, FVector(-78.f, SY * 210.f, 0.f), AlongX, FVector(28.f, 28.f, 6.f), 12.f);
			ThrusterParts.Add(E);
			AddPart(VisualRoot, Cyl, FVector(0.f, SY * 60.f, -62.f), AlongX, FVector(10.f, 10.f, 220.f), Metal());
			for (const float SX : { -1.f, 1.f })
			{
				AddPart(VisualRoot, Cube, FVector(SX * 60.f, SY * 55.f, -45.f), FRotator::ZeroRotator, FVector(6.f, 6.f, 34.f), Metal());
			}
			AddPart(VisualRoot, Cyl, FVector(55.f, SY * 95.f, -35.f), AlongX, FVector(22.f, 22.f, 70.f), Metal());
			G(VisualRoot, Cube, FVector(-20.f, SY * 150.f, 7.f), FRotator::ZeroRotator, FVector(60.f, 80.f, 2.f), 6.f);
		}
		P(VisualRoot, Cyl, FVector(-230.f, 0.f, 15.f), AlongX, FVector(40.f, 40.f, 200.f), false);
		P(VisualRoot, Cube, FVector(-310.f, 0.f, 62.f), FRotator(0.f, 0.f, 0.f), FVector(60.f, 8.f, 90.f), true);
		P(VisualRoot, Cube, FVector(-310.f, 0.f, 20.f), FRotator::ZeroRotator, FVector(40.f, 150.f, 8.f), true);
		UStaticMeshComponent* Main = G(VisualRoot, Cyl, FVector(-182.f, 0.f, 10.f), AlongX, FVector(60.f, 60.f, 8.f), 12.f);
		ThrusterParts.Add(Main);
		break;
	}
	case EArenaONS_VehicleType::Caravan:
	{
		P(VisualRoot, Cube, FVector(0.f, 0.f, 0.f), FRotator::ZeroRotator, FVector(400.f, 190.f, 60.f), true);
		P(VisualRoot, Cube, FVector(120.f, 0.f, 60.f), FRotator::ZeroRotator, FVector(130.f, 180.f, 66.f), true);
		AddPart(VisualRoot, Cube, FVector(187.f, 0.f, 66.f), FRotator(-20.f, 0.f, 0.f), FVector(8.f, 160.f, 44.f), Glass(), false);
		AddPart(VisualRoot, Cube, FVector(-60.f, 0.f, 36.f), FRotator::ZeroRotator, FVector(250.f, 170.f, 12.f), Metal());
		for (const float SY : { -1.f, 1.f })
		{
			P(VisualRoot, Cube, FVector(-60.f, SY * 90.f, 56.f), FRotator::ZeroRotator, FVector(250.f, 10.f, 30.f), true);
			G(VisualRoot, Cube, FVector(0.f, SY * 96.f, 10.f), FRotator::ZeroRotator, FVector(380.f, 4.f, 6.f), 8.f);
			AddPart(VisualRoot, Sphere, FVector(200.f, SY * 70.f, 10.f), FRotator::ZeroRotator, FVector(18.f), ArenaAssets::MakeGlow(this, FLinearColor(1.f, 0.95f, 0.8f), 12.f), false);
		}
		for (const FVector& Pt : GetSpec().SuspensionPoints)
		{
			Wheel(Pt + FVector(0.f, FMath::Sign(Pt.Y) * 10.f, -GetSpec().RestLength * 0.55f), 96.f, 40.f);
		}
		RearTurretRoot->SetRelativeLocation(FVector(-110.f, 0.f, 42.f));
		AddPart(RearTurretRoot, Cyl, FVector(0.f, 0.f, 10.f), FRotator::ZeroRotator, FVector(110.f, 110.f, 26.f), Metal());
		P(RearTurretRoot, Sphere, FVector(0.f, 0.f, 36.f), FRotator::ZeroRotator, FVector(90.f, 90.f, 60.f), true);
		G(RearTurretRoot, Cyl, FVector(0.f, 0.f, 24.f), FRotator::ZeroRotator, FVector(116.f, 116.f, 4.f), 6.f);
		RearBarrelRoot->SetRelativeLocation(FVector(0.f, 0.f, 46.f));
		for (const float SY : { -1.f, 1.f })
		{
			AddPart(RearBarrelRoot, Cyl, FVector(60.f, SY * 12.f, 0.f), AlongX, FVector(10.f, 10.f, 100.f), Metal());
		}
		AddPart(RearBarrelRoot, Cyl, FVector(55.f, 0.f, 10.f), AlongX, FVector(18.f, 18.f, 90.f), Metal());
		break;
	}
	default:
		break;
	}
	BuiltTeam = Team;
}

void AArenaONS_Vehicle::UpdateTeamLook()
{
	if (!bModelBuilt || BuiltTeam == Team)
	{
		return;
	}
	BuiltTeam = Team;
	if (ArtRig.IsValid())
	{
		ArtRig.SetTeam(Team);
		// ONSVehicle.TeamChanged
		if (IsStand())
		{
			return;
		}
		Overlay.Set(ArenaSP::GetStockValue(ArtRig.Art->UE2Class, TEXT("SpawnOverlay"), FMath::Max(Team, 0)), 1.5f, true, GetWorld()->GetTimeSeconds());
		return;
	}
	const FLinearColor TeamCol = TeamTint(Team);
	for (UStaticMeshComponent* C : TeamGlowParts)
	{
		if (UMaterialInstanceDynamic* MID = C ? Cast<UMaterialInstanceDynamic>(C->GetMaterial(0)) : nullptr)
		{
			MID->SetVectorParameterValue(TEXT("Color"), TeamCol);
		}
	}
	for (UStaticMeshComponent* C : TeamPaintParts)
	{
		if (UMaterialInstanceDynamic* MID = C ? Cast<UMaterialInstanceDynamic>(C->GetMaterial(0)) : nullptr)
		{
			MID->SetVectorParameterValue(TEXT("Color"), FMath::Lerp(FLinearColor(0.42f, 0.43f, 0.45f), TeamCol, 0.4f));
		}
	}
}

void AArenaONS_Vehicle::ShowHit(const FString& DamageType)
{
	// (Vehicle.TakeDamage: only the light ones show it)
	if (ArtRig.IsValid() && !DamageType.IsEmpty() && ArenaSP::GetStockValue(ArtRig.Art->UE2Class, TEXT("bShowDamageOverlay")).ToBool())
	{
		Overlay.Set(ArenaSP::GetStockValue(DamageType, TEXT("DamageOverlayMaterial")), FCString::Atof(*ArenaSP::GetStockValue(DamageType, TEXT("DamageOverlayTime"))), false,
			GetWorld()->GetTimeSeconds());
	}
}

void AArenaONS_Vehicle::UpdateOverlays()
{
	const double Now = GetWorld()->GetTimeSeconds();
	Overlay.Show(ArtRig.Chassis, Now);
	// ONSVehicle.KDriverEnter, ONSWeaponPawn.KDriverEnter: the guns of a rider with double damage
	for (int32 i = 0; i < GunOverlays.Num(); ++i)
	{
		const AArenaCharacter* const Rider = GetSeatCharacter(GetArms().Guns[i].Seat);
		if (const float Doubled = Rider ? Rider->GetDoubleDamageRemaining() : 0.f; Doubled > 0.f || GunOverlays[i].IsOn())
		{
			GunOverlays[i].Set(TEXT("XGameShaders.PlayerShaders.WeaponUDamageShader"), Doubled, true, Now);
		}
		if (UPoseableMeshComponent* const Its = ArtRig.GetGun(i))
		{
			GunOverlays[i].Show(Its, Now);
		}
	}
}

void AArenaONS_Vehicle::UpdateFire(float DeltaSeconds)
{
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this);
	if (!Effects)
	{
		return;
	}
	Effects->SetHealth(*this, GetHealthFraction());
	FireDamage += Effects->GetFireDamage(*this) * DeltaSeconds;
	if (HasAuthority() && FireDamage >= 1.f)
	{
		FireDamage -= 1.f;
		Health -= 1.f;
		if (Health <= 0.f)
		{
			Explode(LastDamager.Get(), LastDamageWeapon);
		}
	}
}

void AArenaONS_Vehicle::UpdateVisuals(float DeltaSeconds)
{
	UpdateTeamLook();
	UpdateOverlays();
	const FArenaONS_VehicleSpec& S = GetSpec();
	const FVector Vel = GetVelocity();
	const FTransform T = GetActorTransform();
	const FVector LocalVel = T.InverseTransformVectorNoScale(Vel);

	// Lean for hover / flyer visuals
	if (!bKarma && (S.Mode == EArenaONS_DriveMode::Hover || S.Mode == EArenaONS_DriveMode::Flyer))
	{
		const float Roll = FMath::Clamp(LocalVel.Y / S.MaxSpeed, -1.f, 1.f) * 14.f;
		const float Pitch = FMath::Clamp(-LocalVel.X / S.MaxSpeed, -1.f, 1.f) * (S.Mode == EArenaONS_DriveMode::Flyer ? 10.f : 4.f);
		const FRotator Cur = VisualRoot->GetRelativeRotation();
		VisualRoot->SetRelativeRotation(FMath::RInterpTo(Cur, FRotator(Pitch, 0.f, Roll), DeltaSeconds, 5.f));
		const float Thrust = HasDriver() ? 1.f : 0.35f;
		for (int32 i = 0; i < ThrusterParts.Num(); ++i)
		{
			if (UStaticMeshComponent* C = ThrusterParts[i])
			{
				const float Flicker = 0.85f + 0.15f * FMath::Sin(GetWorld()->GetTimeSeconds() * 30.f + i);
				const FVector Base = C->GetRelativeScale3D();
				C->SetRelativeScale3D(FVector(Base.X, Base.Y, 0.04f + 0.04f * Thrust * Flicker));
			}
		}
	}

	// Wheels: follow the suspension, spin with speed, front wheels steer
	if (WheelRoots.Num() > 0 && S.WheelRadius > 0.f)
	{
		WheelSpin = FMath::Fmod(WheelSpin + LocalVel.X * DeltaSeconds / (S.WheelRadius * 2.f * PI) * 360.f, 360.f);
		SteerVisual = FMath::FInterpTo(SteerVisual, Input.Steer * 28.f, DeltaSeconds, 8.f);
		for (int32 i = 0; i < WheelRoots.Num() && i < S.SuspensionPoints.Num(); ++i)
		{
			USceneComponent* W = WheelRoots[i];
			if (!W)
			{
				continue;
			}
			const FVector Pt = S.SuspensionPoints[i];
			const float Comp = S.RestLength * (1.f - S.RestCompression);
			W->SetRelativeLocation(FVector(Pt.X, Pt.Y + FMath::Sign(Pt.Y) * 8.f, Pt.Z - Comp));
			W->SetRelativeRotation(FRotator(0.f, Pt.X > 0.f ? SteerVisual : 0.f, 0.f));
			if (USceneComponent* Spin = W->GetNumChildrenComponents() > 0 ? W->GetChildComponent(0) : nullptr)
			{
				Spin->SetRelativeRotation(FRotator(-WheelSpin, 0.f, 0.f));
			}
		}
	}

	// The guns' aims: the server owns them, clients follow the replicated values.
	if (HasAuthority())
	{
		GunAims.SetNum(Guns.Num() * 2);
		for (int32 i = 0; i < Guns.Num(); ++i)
		{
			GunAims[i * 2] = FRotator::CompressAxisToShort(Guns[i].Yaw);
			GunAims[i * 2 + 1] = FRotator::CompressAxisToShort(Guns[i].Pitch);
		}
	}
	else
	{
		for (int32 i = 0; i < Guns.Num() && i * 2 + 1 < GunAims.Num(); ++i)
		{
			const auto Follow = [DeltaSeconds](double& Angle, uint16 Packed)
			{
				Angle = FRotator::NormalizeAxis(Angle + FRotator::NormalizeAxis(FRotator::DecompressAxisFromShort(Packed) - Angle) * FMath::Clamp(DeltaSeconds * 15.f, 0.f, 1.f));
			};
			Follow(Guns[i].Yaw, GunAims[i * 2]);
			Follow(Guns[i].Pitch, GunAims[i * 2 + 1]);
		}
	}

	if (ArtRig.IsValid())
	{
		FArenaVehicleArtPose Pose;
		Pose.DeltaSeconds = DeltaSeconds;
		SteerVisual = bKarma ? float(-Solver.Steering) : FMath::FInterpTo(SteerVisual, Input.Steer * 28.f, DeltaSeconds, 8.f);
		Pose.SteerDegrees = SteerVisual;
		Pose.WheelOffsets.SetNumZeroed(ArtRig.Art->Wheels.Num());
		Pose.WheelSpins.SetNumZeroed(ArtRig.Art->Wheels.Num());
		for (const ArenaArtVehicles::FWheel& Wheel : ArtRig.Art->Wheels)
		{
			if (const int32 i = bKarma ? Karma.WheelBones.IndexOfByKey(FName(Wheel.Bone)) : INDEX_NONE; i != INDEX_NONE)
			{
				Pose.WheelOffsets[Wheel.SuspensionIndex] = FMath::Min(float(Solver.Wheels[i].Suspension), Karma.RenderTravel) * ArenaUE2World::Scale;
				Pose.WheelSpins[Wheel.SuspensionIndex] = WheelSpins[i];
			}
		}
		Pose.Thrust = HasDriver() ? int32(FMath::Sign(Input.Throttle)) : 0;
		Pose.ForwardSpeed = LocalVel.X;
		Pose.YawRate = Body ? Body->GetPhysicsAngularVelocityInDegrees().Z : 0.f;
		for (const FArenaVehicleGunState& Gun : Guns)
		{
			Pose.Aims.Emplace(Gun.Yaw, Gun.Pitch);
		}
		for (const FArenaVehicleGunState& Gun : Guns)
		{
			Pose.GunAnims.Emplace(Gun.Anim, float(GetWorld()->GetTimeSeconds() - Gun.AnimSince) * Gun.AnimRate);
		}
		if (BodyAnim)
		{
			Pose.Anim = BodyAnim;
			Pose.AnimTime = float(GetWorld()->GetTimeSeconds() - BodyAnimSince);
		}
		if (BladesSince >= 0.0)
		{
			Pose.Anim = bBladesOut ? TEXT("RVArmExtend") : TEXT("RVArmRetract");
			Pose.AnimTime = float(GetWorld()->GetTimeSeconds() - BladesSince);
		}
		Pose.Lost = { bBladeBroken[0] ? FName(TEXT("CARRslider")) : FName(), bBladeBroken[1] ? FName(TEXT("CARLslider")) : FName() };
		ArtRig.UpdatePose(Pose);

		const bool bDriven = HasDriver() || ReplicatedDriver != nullptr;
		ArtRig.UpdateEngine(bDriven && !bTurnedOff, LocalVel.Size());
		ArtRig.SetRider(0, bDriven ? (ReplicatedDriver ? ReplicatedDriver.Get() : DriverChar.Get()) : nullptr);
		for (int32 Seat = 1; Seat < GetNumSeats(); ++Seat)
		{
			ArtRig.SetRider(Seat, GetSeatCharacter(Seat));
		}
	}

	// Turrets of the model of ours
	if (!ArtRig.IsValid() && Guns.Num() > 0)
	{
		const bool bRear = GetArms().Guns[0].Seat > 0;
		(bRear ? RearTurretRoot : TurretRoot)->SetRelativeRotation(FRotator(0.0, Guns[0].Yaw, 0.0));
		(bRear ? RearBarrelRoot : BarrelRoot)->SetRelativeRotation(FRotator(Guns[0].Pitch, 0.0, 0.0));
	}
	ShowDriving();
}

void AArenaONS_Vehicle::ShowDriving()
{
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this);
	if (!Effects)
	{
		return;
	}
	const APlayerController* PC = GetWorld()->GetFirstPlayerController();
	const FArenaONS_VehicleSpec& S = GetSpec();
	FArenaDrive Drive;
	Drive.bDriving = !bWrecked && (HasDriver() || ReplicatedDriver != nullptr);
	Drive.bOurs = PC && PC->GetPawn() == this;
	if (HasAuthority())
	{
		Drive.Thrust = Input.Throttle;
		Drive.Strafe = Input.Steer;
		Drive.Rise = S.Mode == EArenaONS_DriveMode::Flyer ? Input.Rise : 0.f;
	}
	else
	{
		// (the host does not tell)
		Drive.Thrust = FMath::Clamp(float(GetVelocity() | GetActorForwardVector()) / FMath::Max(S.MaxSpeed, 1.f), -1.f, 1.f);
	}
	Drive.Steering = SteerVisual;
	Drive.YawRate = Body ? float(Body->GetPhysicsAngularVelocityInDegrees().Z) : 0.f;
	Drive.bJumps = bJustJumped;
	Drive.Solved = bKarma && HasAuthority() ? &Solver : nullptr;
	bJustJumped = false;
	bScriptDrives = Effects->Drive(*this, Drive);
}

void AArenaONS_Vehicle::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AArenaONS_Vehicle, VehicleType);
	DOREPLIFETIME(AArenaONS_Vehicle, Team);
	DOREPLIFETIME(AArenaONS_Vehicle, Health);
	DOREPLIFETIME(AArenaONS_Vehicle, MaxHealth);
	DOREPLIFETIME(AArenaONS_Vehicle, bLocked);
	DOREPLIFETIME(AArenaONS_Vehicle, SeatPawns);
	DOREPLIFETIME(AArenaONS_Vehicle, ReplicatedDriver);
	DOREPLIFETIME(AArenaONS_Vehicle, GunAims);
}

// =============================================================================================
// Imported / replacement model
// =============================================================================================

FVector AArenaONS_Vehicle::GetBlastMiddle() const
{
	FVector Place;
	FRotator Turn;
	UArenaScriptEffects::GetPlaceOf(*this, Place, Turn);
	return Place + Turn.RotateVector(BlastMiddle);
}

bool AArenaONS_Vehicle::BuildArtModel()
{
	if (!ArtRig.Build(this, VisualRoot, VehicleType, Team))
	{
		return false;
	}
	if (ArenaHitBoxes::Attach(*ArtRig.Chassis, HitBoxes))
	{
		// (what it drives with is ours)
		Body->SetCollisionResponseToChannel(ECC_Weapon, ECR_Ignore);
		Body->SetCollisionResponseToChannel(ECC_Projectile, ECR_Ignore);
		for (UBoxComponent* const Part : HitBoxes)
		{
			ArenaHitBoxes::BlockPlayers(*Part);
		}
	}
	else
	{
		Body->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
	}
	const ArenaArtVehicles::FVehicleArt& Art = *ArtRig.Art;
	{
		FVector Place;
		FRotator Turn;
		UArenaScriptEffects::GetPlaceOf(*this, Place, Turn);
		FBox All(ForceInit);
		for (const UBoxComponent* const Part : HitBoxes)
		{
			All += FBox(-Part->GetUnscaledBoxExtent(), Part->GetUnscaledBoxExtent()).TransformBy(Part->GetComponentTransform().GetRelativeTransform(FTransform(Turn, Place)));
		}
		BlastMiddle = All.IsValid ? All.GetCenter() / FMath::Max(Art.Scale, 0.01f) : FVector::ZeroVector;
	}
	static TSet<EArenaONS_VehicleType> Logged;
	bool bKnown = false;
	Logged.Add(VehicleType, &bKnown);
	if (!bKnown)
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("ONS: %s uses model %s (%d gun meshes)"), *GetVehicleName(), Art.Mesh, ArtRig.Guns.Num());
		for (int32 i = 0; i < ArtRig.Chassis->GetNumMaterials(); ++i)
		{
			UE_LOG(LogOpenUT2k4, Log, TEXT("ONS:   slot %d material %s"), i, *GetPathNameSafe(ArtRig.Chassis->GetMaterial(i)));
		}
		for (const UPoseableMeshComponent* const Gun : ArtRig.Guns)
		{
			if (Gun)
			{
				UE_LOG(LogOpenUT2k4, Verbose, TEXT("ONS:   gun %s at %s"), *GetNameSafe(Gun->GetSkinnedAsset()), *VisualRoot->GetComponentTransform().InverseTransformPosition(Gun->GetComponentLocation()).ToCompactString());
			}
		}
	}
	return true;
}

void AArenaONS_Vehicle::TickArtShowcase()
{
	// Test harness: -ONSArtShowcase frames each vehicle type in turn (8 s each: rear quarter, then front quarter),
	// preferring one that is being driven, so -AutoScreenshot can check models, skins, wheels and turrets.
	if (!ArenaONS::HasDebugFlag(TEXT("ONSArtShowcase")))
	{
		return;
	}
	UWorld* World = GetWorld();
	APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	if (!PC)
	{
		return;
	}
	static TWeakObjectPtr<ACameraActor> Cam;
	static TWeakObjectPtr<AArenaONS_Vehicle> Shown;
	static float StartTime = -1.f;
	const float Now = World->GetTimeSeconds();
	if (StartTime < 0.f)
	{
		StartTime = Now;
	}
	const int32 Slot = int32((Now - StartTime) / 8.f);
	const EArenaONS_VehicleType Wanted = EArenaONS_VehicleType(Slot % int32(EArenaONS_VehicleType::Num));
	if (VehicleType != Wanted)
	{
		return;
	}
	// Alternate teams every full cycle; prefer a driven vehicle.
	const int32 WantedTeam = (Slot / int32(EArenaONS_VehicleType::Num)) % 2;
	auto Score = [WantedTeam](const AArenaONS_Vehicle* V) { return (V->GetTeam() == WantedTeam ? 2 : 0) + (V->HasDriver() ? 1 : 0); };
	AArenaONS_Vehicle* Cur = Shown.Get();
	const bool bCurOk = Cur && Cur->GetVehicleType() == Wanted && !Cur->IsDestroyedVehicle();
	if (!bCurOk || Score(this) > Score(Cur))
	{
		Shown = this;
		UE_LOG(LogOpenUT2k4, Log, TEXT("ONS: showcase %s (team %d, %s, art %d) at %s"), *GetVehicleName(), Team, HasDriver() ? TEXT("driven") : TEXT("parked"),
			UsesArtModel() ? 1 : 0, *GetActorLocation().ToCompactString());
	}
	if (Shown.Get() != this)
	{
		return;
	}
	if (!Cam.IsValid())
	{
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Cam = World->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform::Identity, P);
	}
	if (ACameraActor* C = Cam.Get())
	{
		const FArenaONS_VehicleSpec& S = GetSpec();
		const bool bFront = FMath::Fmod(Now - StartTime, 8.f) >= 4.f;
		// Eye = focus - view direction * distance: view yaw = hull yaw looks from behind.
		const float Dist = S.HalfExtent.Size() * 2.6f + 250.f;
		const float Yaw = GetActorRotation().Yaw + (bFront ? 215.f : 35.f);
		const FVector Focus = GetActorLocation();
		const FVector Eye = Focus + FRotator(-18.f, Yaw, 0.f).Vector() * -Dist;
		C->SetActorLocationAndRotation(Eye, (Focus - Eye).Rotation());
		if (PC->GetViewTarget() != C)
		{
			PC->SetViewTarget(C);
		}
	}
}

void AArenaONS_Vehicle::PlayArtSound(const TCHAR* Path, const FVector& Location, float Volume)
{
	if (USoundBase* Snd = ArenaArtVehicles::LoadSound(Path))
	{
		ArenaSounds::Play(GetWorld(), Snd, Location, Volume, 600.f);
	}
}

// =============================================================================================
// AArenaONS_VehicleWreck
// =============================================================================================

AArenaONS_VehicleWreck::AArenaONS_VehicleWreck()
{
	PrimaryActorTick.bCanEverTick = true;
	bReplicates = true;
	SetReplicateMovement(true);
	InitialLifeSpan = 9.f;

	Box = CreateDefaultSubobject<UBoxComponent>(TEXT("Box"));
	Box->SetBoxExtent(FVector(150.f, 85.f, 30.f));
	Box->SetCollisionObjectType(ECC_WorldDynamic); // (projectiles hit it)
	Box->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Box->SetCollisionResponseToAllChannels(ECR_Block);
	Box->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	Box->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	Box->ComponentTags.Add(ARENA_SHOT_BLOCKER_TAG);
	Box->BodyInstance.bUseCCD = true;
	Box->SetNotifyRigidBodyCollision(true);
	Box->SetCanEverAffectNavigation(false);
	Box->SetHiddenInGame(true);
	RootComponent = Box;

	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
	Mesh->SetupAttachment(Box);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCanEverAffectNavigation(false);
}

AArenaONS_VehicleWreck* AArenaONS_VehicleWreck::SpawnFor(AArenaONS_Vehicle* Vehicle, float Health, AController* Killer, const FString& WeaponName)
{
	UWorld* World = Vehicle ? Vehicle->GetWorld() : nullptr;
	const ArenaArtVehicles::FVehicleArt* Art = Vehicle ? ArenaArtVehicles::Find(Vehicle->GetVehicleType()) : nullptr;
	if (!World || !Vehicle->HasAuthority() || !Art || !Art->Wreck || !ArenaArt::Load<UStaticMesh>(Art->Wreck))
	{
		return nullptr;
	}
	const FTransform T = Vehicle->GetActorTransform();
	AArenaONS_VehicleWreck* W = World->SpawnActorDeferred<AArenaONS_VehicleWreck>(AArenaONS_VehicleWreck::StaticClass(), T, nullptr, nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!W)
	{
		return nullptr;
	}
	W->VehicleType = Vehicle->GetVehicleType();
	W->LaunchVelocity = Vehicle->GetVelocity();
	W->LastSpin = Vehicle->Body->GetPhysicsAngularVelocityInRadians();
	W->Killer = Killer;
	W->KillName = WeaponName;
	if (UArenaScriptEffects* Effects = UArenaScriptEffects::Get(Vehicle))
	{
		Effects->GetWreckRules(*Vehicle, W->Rules);
	}
	W->Health = int32(FMath::Min(Health, 0.f) * W->Rules.Health / FMath::Max(Vehicle->GetMaxHealth(), 1.f));
	W->FinishSpawning(T);
	return W;
}

void AArenaONS_VehicleWreck::BeginPlay()
{
	Super::BeginPlay();
	BuildWreck();
	if (HasAuthority())
	{
		// Its motion is that of UT2004's Karma, whose time runs slower than the game's: every speed and spin given there is less here.
		const float Time = Rules.TimeScale;
		UPhysicalMaterial* Surface = NewObject<UPhysicalMaterial>(this);
		ArenaKarmaHull::SetFriction(*Surface, 0.5f); // (KFriction of them all)
		Surface->Restitution = 0.f;
		Surface->bOverrideRestitutionCombineMode = true;
		Surface->RestitutionCombineMode = EFrictionCombineMode::Min;
		Box->SetPhysMaterialOverride(Surface);
		if (Shape)
		{
			ArenaKarmaHull::AddShape(*Box, *Shape, FVector(ArenaArtVehicles::Find(VehicleType)->Scale), Mesh->GetRelativeLocation());
		}
		Box->SetSimulatePhysics(true);
		Box->SetMassOverrideInKg(NAME_None, 2000.f, true);
		Box->SetEnableGravity(false); // (Tick)
		Box->SetLinearDamping(Rules.LinearDamping * Time);
		Box->SetAngularDamping(Rules.AngularDamping * Time);
		Box->SetPhysicsMaxAngularVelocityInRadians(Rules.MaxSpin * Time);
		Box->SetPhysicsLinearVelocity(LaunchVelocity);
		Box->SetPhysicsAngularVelocityInRadians(LastSpin);
		Box->OnComponentHit.AddDynamic(this, &AArenaONS_VehicleWreck::OnHit);
		LastVelocity = LaunchVelocity;
		if (UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this))
		{
			Effects->SetHealth(*this, 0.f);
		}
		Blast(FVector::UpVector, 1.f);
	}
}

void AArenaONS_VehicleWreck::Blast(const FVector& Way, float Share)
{
	ArenaONSVeh::HurtNear(*this, Rules, Killer.Get(), KillName);
	if (bGone)
	{
		return;
	}
	ArenaONSVeh::ShowExplosion(*this, ArenaArtVehicles::Find(VehicleType), false);
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("ONS: wreck explodes at %s, health %d"), *GetActorLocation().ToCompactString(), Health);
	const double Speed = Share * FMath::FRandRange(Rules.Throw.X, Rules.Throw.Y) / (100.0 * Rules.Mass);
	Box->AddImpulse(Way * Speed * Rules.TimeScale * ArenaUE2World::Scale, NAME_None, true);
	const FVector Turn = GetActorQuat().UnrotateVector(FMath::VRand() * Share * FMath::FRandRange(Rules.Spin.X, Rules.Spin.Y)) / (Rules.Inertia * Rules.Mass);
	const FVector Spin = Box->GetPhysicsAngularVelocityInRadians() + GetActorQuat().RotateVector(Turn) * Rules.TimeScale;
	Box->SetPhysicsAngularVelocityInRadians(Spin.GetClampedToMaxSize(Rules.MaxSpin * Rules.TimeScale));
}

void AArenaONS_VehicleWreck::OnHit(UPrimitiveComponent* HitComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	// ONSVehicle.KImpact, which comes for a speed of KImpactThreshold where the two meet
	const FVector Arm = FVector(Hit.ImpactPoint) - Box->GetCenterOfMass();
	const double Speed = (LastVelocity + (LastSpin ^ Arm)).Size() / (ArenaUE2World::Scale * Rules.TimeScale);
	if (Speed > Rules.ImpactSpeed)
	{
		ImpactNormal = FVector(Hit.ImpactNormal) * ((Hit.ImpactNormal | Arm) > 0.0 ? -1.0 : 1.0);
		ImpactTicksLeft = Rules.ImpactTicks;
	}
}

void AArenaONS_VehicleWreck::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!HasAuthority() || DeltaSeconds <= 0.f)
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this);
	const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(this);
	const FVector Gravity = Zones && Zones->HasVolumes() ? Zones->GetGravityAt(GetActorLocation()) : FVector(0.0, 0.0, GetWorld()->GetGravityZ());
	// Measured: tracks still hold a wreck up a little (400 to 750 of 855 units), and rotors, which have no gravity of their own
	// (KActorGravScale 0), let it fall with 562.
	const double Falls = Rules.bRotors ? 0.657 : Rules.bTracks ? 0.75 : Rules.GravityScale;
	Box->AddForce(Gravity * ArenaTuning::GravityScale * Falls * FMath::Square(double(Rules.TimeScale)), NAME_None, true);
	const AArenaPhysicsVolume* const Volume = Zones && Zones->HasVolumes() ? Zones->GetPhysicsVolumeAt(GetActorLocation()) : nullptr;
	Box->SetLinearDamping((Rules.LinearDamping + (Volume ? FMath::Max(Volume->KExtraLinearDamping, 0.f) : 0.f)) * Rules.TimeScale);
	Box->SetAngularDamping((Rules.AngularDamping + (Volume ? FMath::Max(Volume->KExtraAngularDamping, 0.f) : 0.f)) * Rules.TimeScale);
	if (bGone)
	{
		return; // (it flies on unseen, and who died in it looks after it)
	}

	// ONSVehicle.TakeImpactDamage
	const FVector Velocity = Box->GetPhysicsLinearVelocity();
	if (ImpactTicksLeft > 0)
	{
		--ImpactTicksLeft;
		const double Slowing = (Velocity - LastVelocity).Size() / (ArenaUE2World::Scale * FMath::Square(double(Rules.TimeScale)) * DeltaSeconds);
		if (Slowing > Rules.ImpactSlowing)
		{
			Health -= int32(Slowing * Rules.ImpactDamage);
			if (Effects)
			{
				Effects->Bump(*this);
			}
			if (Health < 0 && Now - LastBlast > Rules.ImpactPause)
			{
				Blast(ImpactNormal, 0.5f);
				LastBlast = Now;
			}
		}
	}
	LastVelocity = Velocity;
	LastSpin = Box->GetPhysicsAngularVelocityInRadians();
	UE_LOG(LogOpenUT2k4, VeryVerbose, TEXT("ONS: wreck t=%.4f at %s speed %s spin %.0f health %d"), Now, *GetActorLocation().ToCompactString(), *Velocity.ToCompactString(),
		FMath::RadiansToDegrees(LastSpin.Size()), Health);

	FireDamage += Effects ? Effects->GetFireDamage(*this) * DeltaSeconds : 0.f;
	if (FireDamage >= 1.f)
	{
		FireDamage -= 1.f;
		--Health;
	}
	if (Health <= Rules.LeastHealth)
	{
		// ONSVehicle in its state VehicleDisintegrated
		bGone = true;
		ArenaONSVeh::ShowExplosion(*this, ArenaArtVehicles::Find(VehicleType), true);
		if (Effects)
		{
			Effects->SetHealth(*this, 1.f);
		}
		Mesh->SetVisibility(false);
		SetLifeSpan(0.25f);
	}
}

float AArenaONS_VehicleWreck::TakeDamage(float DamageAmount, FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser)
{
	if (!HasAuthority() || bGone || DamageAmount <= 0.f)
	{
		return 0.f;
	}
	Health -= int32(DamageAmount);
	return DamageAmount;
}

void AArenaONS_VehicleWreck::BuildWreck()
{
	const ArenaArtVehicles::FVehicleArt* Art = ArenaArtVehicles::Find(VehicleType);
	UStaticMesh* WreckMesh = (Art && Art->Wreck) ? ArenaArt::Load<UStaticMesh>(Art->Wreck) : nullptr;
	if (!Art || !WreckMesh)
	{
		return;
	}
	Box->SetBoxExtent(Art->Hull.Num() ? Art->Hull[0].GetExtent() : Art->HalfExtent);
	Mesh->SetStaticMesh(WreckMesh);
	if (ArenaHitBoxes::MeetShots(*Mesh))
	{
		Box->SetCollisionResponseToChannel(ECC_Weapon, ECR_Ignore);
		Box->SetCollisionResponseToChannel(ECC_Projectile, ECR_Ignore);
	}
	Mesh->SetRelativeLocation(Art->MeshOffset);
	Mesh->SetRelativeScale3D(FVector(Art->Scale));
	Shape = FArenaKarmaShape::Find(FString(Art->Wreck).RightChop(int32(FCString::Strlen(TEXT("StaticMeshes/")))).Replace(TEXT("/"), TEXT(".")));
}

void AArenaONS_VehicleWreck::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AArenaONS_VehicleWreck, VehicleType);
}

// =============================================================================================
// AArenaONS_VehicleSeat
// =============================================================================================

AArenaONS_VehicleSeat::AArenaONS_VehicleSeat()
{
	PrimaryActorTick.bCanEverTick = true;
	bReplicates = true;
	SetCanBeDamaged(false);
	AutoPossessAI = EAutoPossessAI::Disabled;
	AutoPossessPlayer = EAutoReceiveInput::Disabled;
	AIControllerClass = nullptr;
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;
	SetActorEnableCollision(false);

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;

	SpringArm = CreateDefaultSubobject<USpringArmComponent>(TEXT("SpringArm"));
	SpringArm->SetupAttachment(Root);
	SpringArm->bUsePawnControlRotation = true;
	SpringArm->bInheritRoll = false;
	SpringArm->bDoCollisionTest = false; // (UpdateCamera)
	SpringArm->SetUsingAbsoluteRotation(true);

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(SpringArm);
	Camera->SetFieldOfView(95.f);
}

void AArenaONS_VehicleSeat::InitSeat(AArenaONS_Vehicle* InVehicle, int32 InSeatIndex)
{
	Vehicle = InVehicle;
	SeatIndex = InSeatIndex;
	const FArenaVehicleArms& Arms = Vehicle->GetArms();
	USceneComponent* const Chassis = Vehicle->ArtRig.IsValid() ? static_cast<USceneComponent*>(Vehicle->ArtRig.Chassis) : Vehicle->RearTurretRoot.Get();
	const FArenaVehicleSeat& Its = Arms.Seats[SeatIndex];
	AttachToComponent(Chassis, FAttachmentTransformRules::SnapToTargetNotIncludingScale, Vehicle->ArtRig.IsValid() ? ArenaRuntimeSkeletal::FindBone(*Chassis, Its.At) : NAME_None);
	SetActorScale3D(FVector::OneVector);
	SpringArm->TargetOffset = Its.CameraAbove;
	const FString Kept = ArenaSP::GetStockValue(Its.Class, TEXT("TPCamDistance"));
	CameraDistance = CameraGoal = Kept.IsEmpty() ? Its.CameraDistance : FCString::Atod(*Kept) * ArenaUE2World::Scale;
	SpringArm->TargetArmLength = float(CameraDistance);
}

void AArenaONS_VehicleSeat::MoveCamera(int32 Way)
{
	ArenaONSVeh::MoveCamera(UArenaScriptEffects::GetClassOf(*this), CameraGoal, Way);
}

void AArenaONS_VehicleSeat::UpdateCamera(float DeltaSeconds)
{
	// ONSWeaponPawn.SpecialCalcBehindView: from the bone that its gun is on
	const FRotator Look = GetViewRotation();
	CameraDistance = FMath::FInterpConstantTo(CameraDistance, CameraGoal, double(DeltaSeconds), 500.0 * ArenaUE2World::Scale);
	const FVector At = GetActorLocation() + Look.RotateVector(Vehicle->GetArms().Seats[SeatIndex].CameraLookAt);
	SpringArm->SetWorldLocation(At);
	double Room = CameraDistance;
	if (const APlayerController* PC = Cast<APlayerController>(Controller); PC && PC->IsLocalController())
	{
		FHitResult Hit;
		FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleCamera), false, this);
		Vehicle->AddIgnoredActors(Query);
		const FVector LookAt = At + SpringArm->TargetOffset;
		Room = ArenaDamage::TraceBox(GetWorld(), LookAt, LookAt - Look.Vector() * Room, FVector(40.0 * ArenaUE2World::Scale), Query, Hit, false, UArenaScriptEffects::GetClassOf(*this)) ? double(Hit.Distance) : Room;
	}
	SpringArm->TargetArmLength = float(Room);
}

FVector AArenaONS_VehicleSeat::GetPawnViewLocation() const
{
	return GetActorLocation() + FVector(0.f, 0.f, 60.f);
}

FRotator AArenaONS_VehicleSeat::GetViewRotation() const
{
	if (Controller && Controller->IsA<APlayerController>())
	{
		return Controller->GetControlRotation();
	}
	return AIAim;
}

void AArenaONS_VehicleSeat::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!HasAuthority() || !Vehicle || Vehicle->IsDestroyedVehicle())
	{
		return;
	}
	UWorld* World = GetWorld();
	const float Now = World->GetTimeSeconds();
	AController* C = GetController();
	if (Rider.IsValid() && !C)
	{
		Rider->Destroy();
		Rider.Reset();
		Vehicle->RestSeat(SeatIndex);
		return;
	}
	if (!C || Vehicle->bTurnedOff)
	{
		return;
	}
	UpdateCamera(DeltaSeconds);

	FRotator Aim = FRotator::ZeroRotator;
	FVector AimPoint;
	bool bFire = false;
	bool bAlt = false;
	bool bUse = false;
	FArenaONS_VehicleInput RemoteInput;
	if (!Cast<APlayerController>(C) && GArenaONSExternalInput && GArenaONSExternalInput(this, C, RemoteInput))
	{
		// a remote gunner (hosting for UT2004 clients)
		ConsumeMovementInputVector();
		Aim = AIAim = RemoteInput.AimRotation; // (GetViewRotation)
		AimPoint = Vehicle->TraceAimPoint(SpringArm->GetComponentLocation() + SpringArm->TargetOffset - Aim.Vector() * CameraDistance, Aim, SeatIndex);
		bFire = RemoteInput.bFire;
		bAlt = RemoteInput.bAltFire;
		bUse = RemoteInput.bUse;
	}
	else if (APlayerController* PC = Cast<APlayerController>(C))
	{
		ConsumeMovementInputVector();
		const AArenaPlayerController* APC = Cast<AArenaPlayerController>(PC);
		const bool bBlocked = APC && APC->IsPauseMenuOpen();
		Aim = PC->GetControlRotation();
		AimPoint = Vehicle->TraceAimPoint(Camera ? Camera->GetComponentLocation() : GetPawnViewLocation(), Aim, SeatIndex);
		if (!bBlocked)
		{
			bFire = PC->IsInputKeyDown(EKeys::LeftMouseButton) || PC->IsInputKeyDown(EKeys::Gamepad_RightTrigger);
			bAlt = PC->IsInputKeyDown(EKeys::RightMouseButton) || PC->IsInputKeyDown(EKeys::Gamepad_LeftTrigger);
			bUse = PC->WasInputKeyJustPressed(EKeys::E) || PC->WasInputKeyJustPressed(EKeys::Gamepad_FaceButton_Left);
		}
	}
	else
	{
		// Bot gunner: shoot whatever the vehicle AI would shoot.
		if (Now >= AINextTargetTime)
		{
			AINextTargetTime = Now + 0.3f;
			AActor* T = nullptr;
			FVector P;
			if (Vehicle->FindAITarget(SeatIndex, AITarget.Get(), T, P))
			{
				AITarget = T;
				AITargetAim = P;
			}
			else
			{
				AITarget.Reset();
			}
		}
		const FVector Eye = Vehicle->GetFirePlace(Vehicle->GetGunOf(SeatIndex));
		const FVector Target = AITarget.IsValid() ? AITargetAim : Eye + Vehicle->GetActorForwardVector() * 2000.f;
		AIAim = FMath::RInterpTo(AIAim, (Target - Eye).Rotation(), DeltaSeconds, 6.f);
		Aim = AIAim;
		AimPoint = Eye + AIAim.Vector() * FVector::Dist(Eye, Target);
		C->SetControlRotation(AIAim);
		Vehicle->ChooseFire(SeatIndex, *C, AITarget.Get(), AimPoint, bFire, bAlt);
		// Leave with the driver
		bUse = !Vehicle->HasDriver() && Now - EnterTime > 2.f;
	}

	Vehicle->RunSeat(SeatIndex, C, bFire, bAlt, AimPoint, DeltaSeconds);
	if (bUse && Now - EnterTime > 0.6f)
	{
		Vehicle->LeaveSeat(SeatIndex, false);
	}
	if (AArenaPlayerController* LPC = Cast<AArenaPlayerController>(C))
	{
		if (LPC->IsLocalController() && Camera)
		{
			Camera->SetFieldOfView(LPC->GetCameraFOV());
		}
	}
}

void AArenaONS_VehicleSeat::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AArenaONS_VehicleSeat, Vehicle);
}
