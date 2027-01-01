#include "ArenaBakedLight.h"
#include "ArenaBeams.h"
#include "CoreMinimal.h"

#if !UE_BUILD_SHIPPING

#include "OpenUT2k4.h"
#include "ArenaRagdoll.h"
#include "ArenaAS_Turret.h"
#include "ArenaArtVehicles.h"
#include "ArenaAssets.h"
#include "ArenaCharacter.h"
#include "ArenaINV_Monster.h"
#include "ArenaINV_MonsterController.h"
#include "ArenaPawnAnim.h"
#include "ArenaDamage.h"
#include "ArenaDecorations.h"
#include "ArenaChat.h"
#include "ArenaFlag.h"
#include "ArenaGameMode.h"
#include "ArenaGameState.h"
#include "ArenaPickup.h"
#include "ArenaPlayerController.h"
#include "ArenaPlayerState.h"
#include "ArenaEmitters.h"
#include "ArenaFluid.h"
#include "ArenaProjectile.h"
#include "ArenaProjectileLook.h"
#include "ArenaMarks.h"
#include "ArenaProjectors.h"
#include "ArenaSoftMesh.h"
#include "ArenaSounds.h"
#include "ArenaTranslocator.h"
#include "ArenaONS_PowerNode.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaRules_AS.h"
#include "ArenaRules_ONS.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaScriptEffects.h"
#include "ArenaUE2Effects.h"
#include "ArenaUE2Looks.h"
#include "ArenaUE2World.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "ArenaWeaponPrefs.h"
#include "ArenaWorldZones.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/DamageEvents.h"
#include "ArenaUserSettings.h"
#include "ArenaViewShake.h"
#include "ArenaWeapon.h"
#include "ArenaWeaponEffects.h"
#include "ArenaWeapons.h"
#include "ArenaWeaponsExtra.h"
#include "AIController.h"
#include "Animation/AnimSequence.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/HUD.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "GameFramework/WorldSettings.h"
#include "Engine/GameViewportClient.h"
#include "GenericPlatform/GenericPlatformInputDeviceMapper.h"
#include "HAL/IConsoleManager.h"
#include "InputKeyEventArgs.h"
#include "Misc/FileHelper.h"
#include "TimerManager.h"
#include "UnrealClient.h"

/**
 * arena.UE2View <x> <y> <z> <pitch> <yaw> [roll] [fov]: a fixed camera at a UT2004 position, in UT2004's own units (what
 * its client shows for the same spot), without the HUD and the own player: for picture comparisons with the original.
 * The field of view is UT2004's (default 90, for 4:3; wider screens show more at the sides).
 */
static FAutoConsoleCommandWithWorldAndArgs GArenaUE2View(TEXT("arena.UE2View"),
	TEXT("Fixed camera in UT2004 units: <x> <y> <z> <pitch> <yaw> [roll] [fov] (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		if (!PC || Args.Num() < 5)
		{
			return;
		}
		auto Num = [&Args](int32 i) { return Args.IsValidIndex(i) ? FCString::Atod(*Args[i]) : 0.0; };
		const FVector Location = FVector(Num(0), Num(1), Num(2)) * ArenaUE2World::Scale;
		const FRotator Rotation = FRotator(Num(3), Num(4), Num(5)) * (360.0 / 65536.0);
		static const FName Tag(TEXT("ArenaReferenceCamera"));
		ACameraActor* Cam = nullptr;
		for (TActorIterator<ACameraActor> It(World); It && !Cam; ++It)
		{
			Cam = It->ActorHasTag(Tag) ? *It : nullptr;
		}
		if (!Cam)
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Cam = World->SpawnActor<ACameraActor>(Location, Rotation, Params);
			if (!Cam)
			{
				return;
			}
			Cam->Tags.Add(Tag);
		}
		Cam->SetActorLocationAndRotation(Location, Rotation);
		if (AArenaPlayerCameraManager* Manager = Cast<AArenaPlayerCameraManager>(PC->PlayerCameraManager))
		{
			Manager->ReferenceFOV43 = Args.Num() > 6 ? float(Num(6)) : 90.f;
		}
		Cam->GetCameraComponent()->SetConstraintAspectRatio(false);
		if (PC->GetViewTarget() != Cam)
		{
			PC->SetViewTarget(Cam);
		}
		PC->bAutoManageActiveCameraTarget = false;
		if (APawn* Own = PC->GetPawn())
		{
			Own->SetActorHiddenInGame(true);
		}
		if (PC->GetHUD())
		{
			PC->GetHUD()->bShowHUD = false;
		}
	}));

/** arena.UE2Node <name of the map's actor> <CoreStage> <team> [powered by red] [powered by blue]: an Onslaught node or core as a UT2004 server would set it. */
static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Body(TEXT("arena.UE2Body"),
	TEXT("What the own player sees: <x> <y> <z> <pitch> <yaw> of the eyes in UT2004 units, <part of a weapon class's name> [small 0|1], without the HUD (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		AArenaCharacter* Own = PC ? Cast<AArenaCharacter>(PC->GetPawn()) : nullptr;
		if (!Own || Args.Num() < 6)
		{
			return;
		}
		auto Num = [&Args](int32 i) { return FCString::Atod(*Args[i]); };
		if (Args.Num() > 6)
		{
			UArenaUserSettings::Get()->bSmallWeapons = Num(6) != 0.0; // (not saved)
		}
		if (AHUD* HUD = PC->GetHUD())
		{
			HUD->bShowHUD = false;
		}
		PC->SetViewTarget(Own);
		Own->GetCharacterMovement()->StopMovementImmediately();
		Own->GetCharacterMovement()->SetComponentTickEnabled(false); // (stay there)
		Own->SetActorLocation(FVector(Num(0), Num(1), Num(2)) * ArenaUE2World::Scale - FVector(0.0, 0.0, Own->BaseEyeHeight + Own->GetRise()));
		PC->SetControlRotation(FRotator(Num(3), Num(4), 0.0) * (360.0 / 65536.0));
		TArray<TSubclassOf<AArenaWeapon>> Classes = ArenaWeaponList::AllWeapons();
		Classes.Append(ArenaWeaponList::ExtraWeapons());
		Classes.Add(AWeap_Translocator::StaticClass());
		Classes.Add(AWeap_InstaRifle::StaticClass());
		for (const TSubclassOf<AArenaWeapon>& Class : Classes)
		{
			if (Class && Class->GetName().Contains(Args[5]))
			{
				Own->GiveWeapon(Class);
				Own->SwitchToWeapon(Own->FindWeapon(Class));
				UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Body: %s at %s"), *Class->GetName(), *Own->GetActorLocation().ToString());
				return;
			}
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Fire(TEXT("arena.UE2Fire"), TEXT("Own player's trigger: <mode 0|1> <1 pressed | 0 released> (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		if (AArenaCharacter* Own = PC ? Cast<AArenaCharacter>(PC->GetPawn()) : nullptr; Own && Args.Num() >= 2)
		{
			const uint8 Mode = uint8(FCString::Atoi(*Args[0]) & 1);
			FCString::Atoi(*Args[1]) ? Own->StartFire(Mode) : Own->StopFire(Mode);
			if (const AArenaWeapon* Gun = Own->GetCurrentWeapon())
			{
				UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Fire: %s, ammo %d, held %d %d, shield %d"), *Gun->GetName(), Gun->GetAmmoFor(Mode), Gun->IsFiring(0), Gun->IsFiring(1), Gun->IsShieldUp());
			}
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Flash(TEXT("arena.UE2Flash"),
	TEXT("What flashes with a shot, without the shot: <mode> of the own player's weapon, or <mode> <attachment class> [links] of the guns that players of arena.UE2Make hold (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		if (!World || Args.Num() == 0)
		{
			return;
		}
		const uint8 Mode = uint8(FCString::Atoi(*Args[0]) & 1);
		if (Args.Num() == 1)
		{
			const APlayerController* PC = World->GetFirstPlayerController();
			const AArenaCharacter* Own = PC ? Cast<AArenaCharacter>(PC->GetPawn()) : nullptr;
			if (UArenaViewEffects* Effects = Own && Own->GetCurrentWeapon() ? Own->GetCurrentWeapon()->GetViewEffects() : nullptr)
			{
				Effects->Fire(Mode);
			}
			return;
		}
		for (TActorIterator<AArenaCharacter> It(World); It; ++It)
		{
			if (UArenaHeldEffects* Effects = It->ActorHasTag(TEXT("ArenaReferenceActor")) ? UArenaHeldEffects::Of(*It) : nullptr)
			{
				Effects->Fire(Args[1], Mode, Args.Num() > 2 ? FCString::Atoi(*Args[2]) : 0);
				const FQuat Hand = It->GetMesh()->GetSocketQuaternion(TEXT("righthand")), Gun = It->GetThirdPersonWeapon() ? It->GetThirdPersonWeapon()->GetComponentQuat() : FQuat::Identity;
				UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Flash: hand X %s Y %s Z %s, gun X %s Y %s Z %s"), *Hand.GetAxisX().ToCompactString(), *Hand.GetAxisY().ToCompactString(), *Hand.GetAxisZ().ToCompactString(),
					*Gun.GetAxisX().ToCompactString(), *Gun.GetAxisY().ToCompactString(), *Gun.GetAxisZ().ToCompactString());
			}
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Beam(TEXT("arena.UE2Beam"),
	TEXT("A player of arena.UE2Make shoots a beam: <class of a shock or link beam> <end x> <y> <z> <normal x> <y> <z> [links] [link colour] [locked on] (UT2004 units, development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		if (!World || Args.Num() < 7)
		{
			return;
		}
		const auto Number = [&Args](int32 i) { return Args.IsValidIndex(i) ? FCString::Atod(*Args[i]) : 0.0; };
		for (TActorIterator<AArenaCharacter> It(World); It; ++It)
		{
			if (!It->ActorHasTag(TEXT("ArenaReferenceActor")))
			{
				continue;
			}
			ArenaBeams::FShot Shot;
			Shot.End = FVector(Number(1), Number(2), Number(3)) * ArenaUE2World::Scale;
			Shot.Normal = FVector(Number(4), Number(5), Number(6));
			Shot.Shooter = *It;
			if (!Args[0].Contains(TEXT("Link")))
			{
				ArenaBeams::Shoot(World, Args[0], Shot);
				continue;
			}
			AArenaLinkBeam::FState State;
			State.End = Shot.End;
			State.bHitSomething = !Shot.Normal.IsNearlyZero();
			State.Links = int32(Number(7));
			State.Color = int32(Number(8));
			State.bLockedOn = Number(9) != 0.0;
			AArenaLinkBeam::Make(World, Args[0], [State, Holder = TWeakObjectPtr<AArenaCharacter>(*It)](AArenaLinkBeam::FState& Out)
			{
				Out = State;
				Out.Holder = Holder.Get();
				return Out.Holder != nullptr;
			});
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Hit(TEXT("arena.UE2Hit"),
	TEXT("A hit effect by UT2004's own code: at|boom|touch|explode|land|bounce|blowup|combo|gone <class> <x,y,z> <pitch,yaw,roll> <normal x,y,z> [function to call with that place] [Property=Value ...], cast <class> <x,y,z> 0,0,0 <normal x,y,z> <x,y,z it is aimed at> [Property=Value ...]. at: the effect itself, cast: one that goes from there to another place (AimAt), the others: what happens to a projectile there, boom: it hits a wall (UT2004 units, development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		UArenaScriptEffects* Effects = UArenaScriptEffects::Get(World);
		if (!Effects || Args.Num() < 5)
		{
			return;
		}
		const auto Numbers = [&Args](int32 i)
		{
			TArray<FString> Parts;
			Args[i].ParseIntoArray(Parts, TEXT(","));
			return Parts.Num() == 3 ? FVector(FCString::Atod(*Parts[0]), FCString::Atod(*Parts[1]), FCString::Atod(*Parts[2])) : FVector::ZeroVector;
		};
		const FVector Turn = Numbers(3) * (360.0 / 65536.0), Normal = Numbers(4);
		const APlayerController* PC = World->GetFirstPlayerController();
		UArenaScriptEffects::FActor Actor;
		Actor.Class = Args[1];
		Actor.Location = Numbers(2) * ArenaUE2World::Scale;
		Actor.Rotation = FRotator(Turn.X, Turn.Y, Turn.Z);
		Actor.Velocity = Actor.Rotation.Vector() * 1000.0 * ArenaUE2World::Scale;
		Actor.Instigator = PC ? PC->GetPawn() : nullptr;
		UArenaScriptEffects::FCall Call;
		const bool bCast = Args[0] == TEXT("cast") && Args.Num() > 5;
		if (bCast)
		{
			Actor.Rotation = (Numbers(5) - Numbers(2)).Rotation();
			Call.Function = TEXT("AimAt");
			Call.Vectors = { Numbers(5), Normal };
		}
		for (int32 i = bCast ? 6 : 5; i < Args.Num(); ++i)
		{
			FString Name, Value;
			if (Args[i].Split(TEXT("="), &Name, &Value))
			{
				Actor.Values.Emplace(FName(*Name), Value);
			}
			else
			{
				Call.Function = FName(*Args[i]);
				Call.Vectors = { Numbers(2), Normal };
			}
		}
		const double Begin = FPlatformTime::Seconds();
		using EHappens = UArenaScriptEffects::EHappens;
		static const TMap<FString, EHappens> Kinds = { { TEXT("boom"), EHappens::Wall }, { TEXT("bounce"), EHappens::Wall }, { TEXT("touch"), EHappens::Touch }, { TEXT("explode"), EHappens::Explode },
			{ TEXT("land"), EHappens::Land }, { TEXT("blowup"), EHappens::BlowUp }, { TEXT("combo"), EHappens::Combo }, { TEXT("gone"), EHappens::Gone } };
		const EHappens* Kind = Kinds.Find(Args[0]);
		static int32 Held = 0;
		const bool bGoesOn = Args[0] == TEXT("land") || Args[0] == TEXT("bounce");
		const bool bRan = Kind ? Effects->RunProjectile(Actor, *Kind, Normal, nullptr, bGoesOn, Held) : Effects->Spawn(Actor, MakeConstArrayView(&Call, Call.Function.IsNone() ? 0 : 1));
		UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Hit: %s %s t=%.6f, %.3f ms: %s"), *Args[1], bRan ? TEXT("ran") : TEXT("did not run"), World->GetTimeSeconds(), (FPlatformTime::Seconds() - Begin) * 1000.0, *Effects->Describe());
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Wound(TEXT("arena.UE2Wound"),
	TEXT("A hit on the player model of arena.UE2Make as UT2004's own code shows it, which costs it nothing: <damage type> <damage> <x,y,z from its middle> <momentum x,y,z> [health left] [gib group] [animation it plays], own: on the own player instead (UT2004 units, development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& InArgs, UWorld* World)
	{
		TArray<FString> Args = InArgs;
		const bool bOwn = Args.Remove(TEXT("own")) > 0;
		UArenaScriptEffects* Effects = UArenaScriptEffects::Get(World);
		const APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		AArenaCharacter* Victim = bOwn && PC ? Cast<AArenaCharacter>(PC->GetPawn()) : nullptr;
		for (TActorIterator<AArenaCharacter> It(World); It && !bOwn; ++It)
		{
			Victim = It->ActorHasTag(TEXT("ArenaReferenceActor")) ? *It : Victim;
		}
		if (!Effects || !Victim || Args.Num() < 4)
		{
			return;
		}
		const auto Numbers = [&Args](int32 i)
		{
			TArray<FString> Parts;
			Args[i].ParseIntoArray(Parts, TEXT(","));
			return Parts.Num() == 3 ? FVector(FCString::Atod(*Parts[0]), FCString::Atod(*Parts[1]), FCString::Atod(*Parts[2])) : FVector::ZeroVector;
		};
		UArenaScriptEffects::FWound Wound;
		Wound.DamageType = Args[0];
		Wound.Damage = FCString::Atof(*Args[1]);
		Wound.Location = Victim->GetActorLocation() + Numbers(2) * ArenaUE2World::Scale;
		Wound.Momentum = Numbers(3) * ArenaUE2World::Scale;
		Wound.Health = Args.Num() > 4 ? FCString::Atof(*Args[4]) : 100.f;
		Wound.GibGroup = Args.Num() > 5 ? Args[5] : Victim->GetGibGroup();
		UArenaScriptEffects::FGlow Glow;
		const double Begin = FPlatformTime::Seconds();
		const bool bRan = Effects->Wound(*Victim, Wound, Glow);
		const double Seconds = FPlatformTime::Seconds() - Begin;
		if (!Glow.Material.IsEmpty())
		{
			Victim->SetOverlay(Glow.Material, Glow.Seconds);
		}
		if (UAnimSequence* Sequence = Args.Num() > 6 ? ArenaRuntimeSkeletal::LoadAnimation(Args[6]) : nullptr)
		{
			Victim->GetMesh()->PlayAnimation(Sequence, false);
		}
		UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Wound: %s %s on %s t=%.6f, %.3f ms, glows %s for %.2f s: %s"), *Args[0], bRan ? TEXT("ran") : TEXT("did not run"), *Victim->GetName(), World->GetTimeSeconds(), Seconds * 1000.0,
			*Glow.Material, Glow.Seconds, *Effects->Describe());
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Kill(TEXT("arena.UE2Kill"),
	TEXT("Real damage to the player model of arena.UE2Make: <damage type> <damage> <x,y,z from its middle> <speed it gives x,y,z> [own: to the own player] (UT2004 units, development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& InArgs, UWorld* World)
	{
		TArray<FString> Args = InArgs;
		const bool bOwn = Args.Remove(TEXT("own")) > 0;
		AArenaCharacter* Victim = bOwn && World->GetFirstPlayerController() ? Cast<AArenaCharacter>(World->GetFirstPlayerController()->GetPawn()) : nullptr;
		for (TActorIterator<AArenaCharacter> It(World); It && !bOwn; ++It)
		{
			Victim = It->ActorHasTag(TEXT("ArenaReferenceActor")) && It->IsAlive() ? *It : Victim;
		}
		if (!Victim || Args.Num() < 4)
		{
			return;
		}
		const auto Numbers = [&Args](int32 i)
		{
			TArray<FString> Parts;
			Args[i].ParseIntoArray(Parts, TEXT(","));
			return Parts.Num() == 3 ? FVector(FCString::Atod(*Parts[0]), FCString::Atod(*Parts[1]), FCString::Atod(*Parts[2])) * ArenaUE2World::Scale : FVector::ZeroVector;
		};
		FArenaHitInfo Info;
		Info.DamageType = Args[0];
		Info.HitLocation = Victim->GetActorLocation() + Numbers(2);
		Info.Momentum = Numbers(3);
		const APlayerController* PC = World->GetFirstPlayerController();
		Victim->ReceiveArenaDamage(FCString::Atof(*Args[1]), const_cast<APlayerController*>(PC), nullptr, Info);
		UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Kill: %s %s of %s: health %.0f"), *Args[0], *Args[1], *Victim->GetName(), Victim->Health);
	}));

/** The gun arena.UE2Gun holds the trigger of, or none. */
static int32 GArenaHeldGun = INDEX_NONE;
static void HoldGun(AArenaONS_Vehicle& Vehicle, int32 Gun)
{
	const FArenaVehicleGunState* const State = Vehicle.GetGunState(Gun);
	if (!State)
	{
		return;
	}
	const int32 Shots = State->Shots;
	const bool bHeld = GArenaHeldGun == Gun;
	Vehicle.RunSeat(Vehicle.GetArms().Guns[Gun].Seat, Vehicle.GetWorld()->GetFirstPlayerController(), bHeld, false, Vehicle.GetActorLocation() + Vehicle.GetActorForwardVector() * 1.0e6, Vehicle.GetWorld()->GetDeltaSeconds());
	if (!bHeld)
	{
		return;
	}
	if (State->Shots != Shots)
	{
		const UArenaScriptEffects* Effects = UArenaScriptEffects::Get(Vehicle.GetWorld());
		UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Gun: shot of %d t=%.6f: %s"), Gun, Vehicle.GetWorld()->GetTimeSeconds(), Effects ? *Effects->Describe() : TEXT("none"));
	}
	Vehicle.GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(&Vehicle, [&Vehicle, Gun] { HoldGun(Vehicle, Gun); }));
}

/** arena.UE2Gun drive <throttle> <steer> <rise> <jump>: what the driver of the vehicle of arena.UE2Make does, and its camera beside it. */
static FArenaONS_VehicleInput GArenaDriveInput;
static TWeakObjectPtr<AArenaONS_Vehicle> GArenaDriveVehicle;

static void DriveMadeVehicle(AArenaONS_Vehicle& Vehicle, const TArray<FString>& Args)
{
	const auto Num = [&Args](int32 i) { return Args.IsValidIndex(i) ? FCString::Atof(*Args[i]) : 0.f; };
	GArenaDriveInput = FArenaONS_VehicleInput();
	GArenaDriveInput.Throttle = Num(1);
	GArenaDriveInput.Steer = Num(2);
	GArenaDriveInput.Rise = Num(3);
	GArenaDriveInput.bJump = Num(4) > 0.f;
	GArenaDriveInput.AimRotation = Vehicle.GetActorRotation();
	GArenaDriveVehicle = &Vehicle;
	if (!GArenaONSExternalInput)
	{
		GArenaONSExternalInput = [](const APawn* Seat, AController* Controller, FArenaONS_VehicleInput& Out)
		{
			if (Seat != GArenaDriveVehicle.Get())
			{
				return false;
			}
			Out = GArenaDriveInput;
			return true;
		};
	}
}

/**
 * Drives vehicles of ours as UE2LookRig/phy has those of UT2004 driven, on a plane high above the map, and writes down how they move as it does there.
 * A line of the list: <name> <class> <height> <yaw,pitch,roll> <seconds>:<command>;... with in, out, d,<throttle>,<left>,<up>, look,<pitch>,<yaw>, push,<x>,<y>,<z>, end.
 */
struct FArenaDrivenTest
{
	FString Name;
	TArray<TPair<float, TArray<FString>>> Orders;
	int32 Next = 0;
	FArenaONS_VehicleInput Input;
	TWeakObjectPtr<AArenaCharacter> Driver;
	bool bLook = false;
	/** Which of its seats he is in, and what he shoots at. */
	int32 Seat = 0;
	TWeakObjectPtr<AArenaONS_Vehicle> Foe;
	float FoeHealth = 0.f;
	TWeakObjectPtr<AArenaCharacter> Man;
	int32 Lane = 0;
};
static TMap<TWeakObjectPtr<AArenaONS_Vehicle>, FArenaDrivenTest> GArenaDrivenTests;

static FAutoConsoleCommandWithWorldAndArgs GArenaDriveList(TEXT("arena.DriveList"),
	TEXT("arena.DriveList <file>: drives vehicles as UE2LookRig/phy does in UT2004, and logs how they move (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		TArray<FString> Lines;
		if (Args.IsEmpty() || !FFileHelper::LoadFileToStringArray(Lines, *Args[0]))
		{
			return;
		}
		const FVector Base(0.0, 0.0, 60000.0);
		if (UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(World))
		{
			Zones->StallZ = 1.0e6f; // (that is where the plane is)
		}
		constexpr double Lane = 4800.0;
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AStaticMeshActor* const Floor = World->SpawnActor<AStaticMeshActor>(Base - FVector(0.0, 0.0, 100.0 + 26.0 * ArenaUE2World::Scale), FRotator::ZeroRotator, Params);
		Floor->SetMobility(EComponentMobility::Movable);
		Floor->GetStaticMeshComponent()->SetStaticMesh(ArenaAssets::Cube());
		Floor->SetActorScale3D(FVector(6000.0, 6000.0, 2.0));
		int32 Row = 0;
		for (const FString& Line : Lines)
		{
			TArray<FString> Parts, Orders;
			if (Line.StartsWith(TEXT("#")) || Line.ParseIntoArrayWS(Parts) < 5)
			{
				continue;
			}
			FArenaDrivenTest Test;
			Test.Name = Parts[0];
			Parts[4].ParseIntoArray(Orders, TEXT(";"));
			for (const FString& Order : Orders)
			{
				FString At, What;
				Order.Split(TEXT(":"), &At, &What);
				TArray<FString> Words;
				What.ParseIntoArray(Words, TEXT(","));
				Test.Orders.Emplace(FCString::Atof(*At), Words);
			}
			const TOptional<EArenaONS_VehicleType> Type = ArenaArtVehicles::FindType(Parts[1]);
			const int32 At = Row++;
			Test.Lane = At;
			if (!Type.IsSet())
			{
				UE_LOG(LogOpenUT2k4, Warning, TEXT("DRV: there is no %s"), *Parts[1]);
				continue;
			}
			FVector Turned(FVector::ZeroVector);
			TArray<FString> Turn;
			Parts[3].ParseIntoArray(Turn, TEXT(","));
			const auto Degrees = [&Turn](int32 i) { return Turn.IsValidIndex(i) ? FCString::Atod(*Turn[i]) * 360.0 / 65536.0 : 0.0; };
			FRotator Rotation(Degrees(0), Degrees(1), Degrees(2)); // (written as the original has them: pitch, yaw, roll)
			FVector Place = Base + FVector(0.0, At * Lane, FCString::Atod(*Parts[2]) * ArenaUE2World::Scale);
			// x:y:z:yaw instead of a height: there, on the ground of the map
			if (TArray<FString> There; Parts[2].ParseIntoArray(There, TEXT(":")) == 4)
			{
				Place = FVector(FCString::Atod(*There[0]), FCString::Atod(*There[1]), FCString::Atod(*There[2])) * ArenaUE2World::Scale;
				Rotation.Yaw = FCString::Atod(*There[3]);
			}
			const ArenaArtVehicles::FVehicleArt* const Art = ArenaArtVehicles::Find(*Type);
			const FTransform Transform(Rotation, Place - Rotation.RotateVector(Art->MeshOffset));
			AArenaONS_Vehicle* const Vehicle = World->SpawnActorDeferred<AArenaONS_Vehicle>(AArenaONS_Vehicle::StaticClass(), Transform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
			Vehicle->InitVehicle(*Type, 0, nullptr);
			Vehicle->FinishSpawning(Transform);
			GArenaDrivenTests.Add(Vehicle, Test);
		}
		GArenaONSExternalInput = [](const APawn* Seat, AController* Controller, FArenaONS_VehicleInput& Out)
		{
			const AArenaONS_VehicleSeat* const Other = Cast<AArenaONS_VehicleSeat>(Seat);
			const FArenaDrivenTest* const Test = GArenaDrivenTests.Find(const_cast<AArenaONS_Vehicle*>(Other ? ToRawPtr(Other->GetVehicle()) : Cast<AArenaONS_Vehicle>(Seat)));
			if (!Test)
			{
				return false;
			}
			Out = Test->Input;
			return true;
		};
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateWeakLambda(World, [World, Params, Start = World->GetTimeSeconds(), Base](float)
		{
			const double Now = World->GetTimeSeconds() - Start;
			for (auto It = GArenaDrivenTests.CreateIterator(); It; ++It)
			{
				AArenaONS_Vehicle* const Vehicle = It.Key().Get();
				FArenaDrivenTest& Test = It.Value();
				if (!Vehicle)
				{
					UE_LOG(LogOpenUT2k4, Display, TEXT("DRVGONE %s t=%.3f"), *Test.Name, Now);
					It.RemoveCurrent();
					continue;
				}
				for (; Test.Next < Test.Orders.Num() && Test.Orders[Test.Next].Key <= Now; ++Test.Next)
				{
					const TArray<FString>& W = Test.Orders[Test.Next].Value;
					const auto Num = [&W](int32 i) { return W.IsValidIndex(i) ? FCString::Atod(*W[i]) : 0.0; };
					if (W[0] == TEXT("in"))
					{
						AArenaCharacter* const Driver = World->SpawnActor<AArenaCharacter>(AArenaCharacter::StaticClass(), Vehicle->GetActorTransform(), Params);
						World->SpawnActor<AAIController>(Params)->Possess(Driver);
						Test.Driver = Driver;
						const bool bIn = Vehicle->EnterSeat(Driver, 0);
						UE_LOG(LogOpenUT2k4, Display, TEXT("DRVIN %s %d"), *Test.Name, bIn ? 1 : 0);
					}
					else if (W[0] == TEXT("out"))
					{
						Vehicle->LeaveSeat(0, true);
					}
					else if (W[0] == TEXT("d"))
					{
						Test.Input.Throttle = float(Num(1));
						Test.Input.Steer = -float(Num(2));
						Test.Input.Rise = float(Num(3));
					}
					else if (W[0] == TEXT("look"))
					{
						Test.Input.bHasDesiredYaw = Test.bLook = true;
						Test.Input.DesiredYaw = float(Num(2) * 360.0 / 65536.0);
						Test.Input.AimRotation = FRotator(Num(1) * 360.0 / 65536.0, Num(2) * 360.0 / 65536.0, 0.0).GetNormalized();
					}
					else if (W[0] == TEXT("fire"))
					{
						(Num(1) > 0.0 ? Test.Input.bAltFire : Test.Input.bFire) = Num(2) > 0.0;
					}
					else if (W[0] == TEXT("seat"))
					{
						const bool bIn = Vehicle->ChangeSeat(Test.Seat, int32(Num(1)) - 1);
						Test.Seat = bIn ? int32(Num(1)) - 1 : Test.Seat;
						UE_LOG(LogOpenUT2k4, Display, TEXT("DRVSEAT %s %d"), *Test.Name, bIn ? 1 : 0);
					}
					else if (W[0] == TEXT("foe"))
					{
						const EArenaONS_VehicleType FoeType = ArenaArtVehicles::FindType(W[1]).Get(EArenaONS_VehicleType::Wisp);
						const ArenaArtVehicles::FVehicleArt* const Its = ArenaArtVehicles::Find(FoeType);
						const FTransform Place(Base + FVector(0.0, Test.Lane * Lane, 0.0) + FVector(Num(2), Num(3), Num(4)) * ArenaUE2World::Scale - Its->MeshOffset);
						AArenaONS_Vehicle* const Foe = World->SpawnActorDeferred<AArenaONS_Vehicle>(AArenaONS_Vehicle::StaticClass(), Place, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
						Foe->InitVehicle(FoeType, 1, nullptr);
						Foe->FinishSpawning(Place);
						Foe->Body->SetSimulatePhysics(false);
						Foe->SetActorTickEnabled(false);
						Test.Foe = Foe;
						Test.FoeHealth = Foe->GetHealth();
					}
					else if (W[0] == TEXT("man"))
					{
						// (somebody who stands there)
						FActorSpawnParameters Way;
						Way.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
						const FTransform Place(Base + FVector(0.0, Test.Lane * Lane, 0.0) + FVector(Num(1), Num(2), Num(3)) * ArenaUE2World::Scale);
						AArenaCharacter* const Man = World->SpawnActor<AArenaCharacter>(AArenaCharacter::StaticClass(), Place, Way);
						if (AAIController* const Its = Man ? World->SpawnActor<AAIController>(Way) : nullptr)
						{
							Its->Possess(Man);
						}
						Test.Man = Man;
					}
					else if (W[0] == TEXT("strike"))
					{
						// (strike,<damage>,<type>,<momentum>,<place from its middle>)
						FArenaHitInfo Info;
						Info.DamageType = W[2];
						Info.HitLocation = Vehicle->GetActorLocation() + FVector(Num(6), Num(7), Num(8)) * ArenaUE2World::Scale;
						Info.Momentum = FVector(Num(3), Num(4), Num(5)) / 100.0 * ArenaUE2World::Scale;
						ArenaDamage::ApplyDamage(Vehicle, float(Num(1)), nullptr, nullptr, Info);
					}
					else if (W[0] == TEXT("push"))
					{
						Vehicle->Push(FVector(Num(1), Num(2), Num(3)), FVector::ZeroVector);
					}
					else if (W[0] == TEXT("end"))
					{
						UE_LOG(LogOpenUT2k4, Display, TEXT("DRVEND %s"), *Test.Name);
						Vehicle->Destroy();
						if (Test.Foe.IsValid())
						{
							Test.Foe->Destroy();
						}
						break;
					}
				}
				if (!IsValid(Vehicle) || Vehicle->IsActorBeingDestroyed())
				{
					It.RemoveCurrent();
					continue;
				}
				if (AController* const Pilot = Vehicle->GetSeatController(Test.Seat); Pilot && Test.bLook)
				{
					Pilot->SetControlRotation(Test.Input.AimRotation);
				}
				const ArenaArtVehicles::FVehicleArt* const Art = ArenaArtVehicles::Find(Vehicle->GetVehicleType());
				const FVector At = (Vehicle->GetActorTransform().TransformPosition(Art->MeshOffset) - Base) / ArenaUE2World::Scale;
				const FQuat Q = Vehicle->GetActorQuat();
				const FVector V = Vehicle->Body->GetPhysicsLinearVelocity() / (ArenaUE2World::Scale * 0.9), S = Vehicle->Body->GetPhysicsAngularVelocityInRadians() / 0.9;
				UE_LOG(LogOpenUT2k4, Display, TEXT("DRV %s t=%.4f at %.2f,%.2f,%.2f q %.5f,%.5f,%.5f,%.5f v %.3f,%.3f,%.3f w %.4f,%.4f,%.4f hp %d lev 0 ka 0,0,0 kp 0,0,0"), *Test.Name, Now, At.X, At.Y, At.Z,
					Q.X, Q.Y, Q.Z, Q.W, V.X, V.Y, V.Z, S.X, S.Y, S.Z, int32(Vehicle->GetHealth()));
				const FVector Spot = Base + FVector(0.0, Test.Lane * Lane, 0.0);
				const auto Text = [](const FVector& X) { return FString::Printf(TEXT("%.2f,%.2f,%.2f"), X.X / ArenaUE2World::Scale, X.Y / ArenaUE2World::Scale, X.Z / ArenaUE2World::Scale); };
				for (int32 g = 0; const FArenaVehicleGunState* const G = Vehicle->GetGunState(g); ++g)
				{
					UE_LOG(LogOpenUT2k4, Display, TEXT("GUN %s t=%.4f %d %d %d %.4f %d %d %d %d %s %s"), *Test.Name, Now, g, FRotator::CompressAxisToShort(G->Pitch), FRotator::CompressAxisToShort(G->Yaw), G->Ready - World->GetTimeSeconds(),
						G->Shots, G->Hits, G->bOnTarget ? 1 : 0, G->bHeld ? 1 : 0, *Text(Vehicle->GetFirePlace(g) - Spot), *Text(G->LastHit - Spot));
				}
				if (Vehicle->Camera && Vehicle->SpringArm)
				{
					UE_LOG(LogOpenUT2k4, Display, TEXT("EYE %s t=%.4f %s arm %s %.1f looks %s aims at %s"), *Test.Name, Now, *Text(Vehicle->Camera->GetComponentLocation() - Spot), *Text(Vehicle->SpringArm->GetComponentLocation() - Spot),
						Vehicle->SpringArm->TargetArmLength / ArenaUE2World::Scale, *Vehicle->Camera->GetComponentRotation().ToCompactString(), *Text(Vehicle->GetDriverInput().AimPoint - Spot));
				}
				if (Test.Foe.IsValid() && Test.Foe->GetHealth() != Test.FoeHealth)
				{
					Test.FoeHealth = Test.Foe->GetHealth();
					UE_LOG(LogOpenUT2k4, Display, TEXT("FOE %s t=%.4f %d"), *Test.Name, Now, int32(Test.FoeHealth));
				}
				if (Test.Man.IsValid())
				{
					UE_LOG(LogOpenUT2k4, Display, TEXT("MAN %s t=%.4f %d %s %s"), *Test.Name, Now, int32(Test.Man->Health), *Text(Test.Man->GetActorLocation() - Spot), *Text(Test.Man->GetVelocity()));
				}
				if (const FArenaVehicleArtRig& Rig = Vehicle->GetArtRig(); Rig.IsValid() && Rig.Chassis->GetBoneIndex(TEXT("CarRShoulder")) != INDEX_NONE)
				{
					const auto Bone = [&](const TCHAR* Name) { return Text(Vehicle->GetArtRig().Chassis->GetSocketLocation(Name) - Vehicle->GetArtRig().Chassis->GetComponentLocation()); };
					UE_LOG(LogOpenUT2k4, Display, TEXT("BLADE %s t=%.4f %s %s %s %s %d %d"), *Test.Name, Now, *Bone(TEXT("CarRShoulder")), *Bone(TEXT("RightBladeDummy")), *Bone(TEXT("CarLShoulder")), *Bone(TEXT("LeftBladeDummy")),
						Vehicle->IsBladeBroken(0) ? 1 : 0, Vehicle->IsBladeBroken(1) ? 1 : 0);
				}
				for (TActorIterator<AArenaProjectile> Shot(World); Shot; ++Shot)
				{
					if (Shot->GetOwner() == Vehicle)
					{
						UE_LOG(LogOpenUT2k4, Display, TEXT("SHOT %s t=%.4f %d %s %s %s"), *Test.Name, Now, Shot->GetUniqueID(), *Shot->GetUE2Class(), *Text(Shot->GetActorLocation() - Spot), *Text(Shot->GetVelocity()));
					}
				}
			}
			if (GArenaDrivenTests.IsEmpty())
			{
				UE_LOG(LogOpenUT2k4, Display, TEXT("DRVDONE"));
				FPlatformMisc::RequestExit(false);
				return false;
			}
			return true;
		}));
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Gun(TEXT("arena.UE2Gun"),
	TEXT("The vehicle of arena.UE2Make: <index of its gun> <1 pressed | 0 released>: fires it straight ahead, hit <damage>, push <x,y,z>: with that speed, drive <throttle> <steer> <rise> <jump>, chase <x,y,z> [pitch] [yaw]: the camera of arena.UE2View goes along there, wreck: the end of it (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		for (TActorIterator<AArenaONS_Vehicle> It(World); It && Args.Num() > 0; ++It)
		{
			if (!It->ActorHasTag(TEXT("ArenaReferenceActor")) || It->IsDestroyedVehicle())
			{
				continue;
			}
			if (Args[0] == TEXT("wreck"))
			{
				GArenaHeldGun = INDEX_NONE;
				It->Explode(nullptr, FString());
				UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Gun: wreck t=%.6f"), World->GetTimeSeconds());
				return;
			}
			if (Args[0] == TEXT("hit") && Args.Num() > 1)
			{
				It->TakeDamage(FCString::Atof(*Args[1]), FDamageEvent(), nullptr, nullptr);
				UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Gun: hit t=%.6f, health %.0f"), World->GetTimeSeconds(), It->GetHealth());
				return;
			}
			if (TArray<FString> Way; Args[0] == TEXT("push") && Args.Num() > 1 && Args[1].ParseIntoArray(Way, TEXT(",")) == 3)
			{
				It->Body->SetPhysicsLinearVelocity(FVector(FCString::Atod(*Way[0]), FCString::Atod(*Way[1]), FCString::Atod(*Way[2])) * ArenaUE2World::Scale, true);
				return;
			}
			if (Args[0] == TEXT("seat") && Args.Num() > 3)
			{
				// (who sits there holds these buttons)
				static bool bHeld[8][2] = {};
				const int32 Seat = FMath::Clamp(FCString::Atoi(*Args[1]), 0, 7);
				static TWeakObjectPtr<AArenaONS_Vehicle> Runs[8];
				const bool bGoesOn = Runs[Seat] == *It;
				Runs[Seat] = *It;
				bHeld[Seat][0] = Args[2] == TEXT("1");
				bHeld[Seat][1] = Args[3] == TEXT("1");
				if (!bGoesOn)
				{
					FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateWeakLambda(*It, [Vehicle = *It, Seat](float Delta)
					{
						Vehicle->RunSeat(Seat, Vehicle->GetWorld()->GetFirstPlayerController(), bHeld[Seat][0], bHeld[Seat][1], Vehicle->GetActorLocation() + Vehicle->GetActorForwardVector() * 1.0e6, Delta);
						Vehicle->UpdateVisuals(Delta); // (its own ticks are off)
						return true;
					}));
				}
				return;
			}
			if (Args[0] == TEXT("drive"))
			{
				DriveMadeVehicle(**It, Args);
				return;
			}
			if (TArray<FString> Beside; Args[0] == TEXT("chase") && Args.Num() > 1 && Args[1].ParseIntoArray(Beside, TEXT(",")) == 3)
			{
				const FVector Offset = FVector(FCString::Atod(*Beside[0]), FCString::Atod(*Beside[1]), FCString::Atod(*Beside[2])) * ArenaUE2World::Scale;
				for (TActorIterator<ACameraActor> Cam(World); Cam; ++Cam)
				{
					if (Cam->ActorHasTag(TEXT("ArenaReferenceCamera")))
					{
						Cam->SetActorTickEnabled(false);
						FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateWeakLambda(*Cam, [Camera = *Cam, Vehicle = TWeakObjectPtr<AArenaONS_Vehicle>(*It), Offset](float)
						{
							if (Vehicle.IsValid())
							{
								const FVector Place = Vehicle->GetActorLocation() + FRotator(0.0, Vehicle->GetActorRotation().Yaw, 0.0).RotateVector(Offset);
								Camera->SetActorLocationAndRotation(Place, (Vehicle->GetActorLocation() - Place).Rotation());
							}
							return Vehicle.IsValid();
						}));
						return;
					}
				}
				return;
			}
			const int32 Gun = FCString::Atoi(*Args[0]);
			GArenaHeldGun = Args.Num() > 1 && Args[1] == TEXT("1") ? Gun : INDEX_NONE;
			if (GArenaHeldGun == Gun)
			{
				HoldGun(**It, Gun);
			}
			return;
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Turret(TEXT("arena.UE2Turret"),
	TEXT("The turret of arena.UE2Make: aim <x,y,z>, fire <1 pressed | 0 released>, altfire <1 | 0>, awake <1 | 0>: a sentinel opens or closes, hit <damage> [<kind of damage> [<x,y,z>]] (UT2004 units, development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		const auto Place = [&Args](int32 i)
		{
			TArray<FString> Parts;
			return Args.IsValidIndex(i) && Args[i].ParseIntoArray(Parts, TEXT(",")) == 3 ? FVector(FCString::Atod(*Parts[0]), FCString::Atod(*Parts[1]), FCString::Atod(*Parts[2])) * ArenaUE2World::Scale : FVector::ZeroVector;
		};
		static bool bFires = false, bAltFires = false;
		for (TActorIterator<AArenaAS_Turret> It(World); It && Args.Num() > 1; ++It)
		{
			if (!It->ActorHasTag(TEXT("ArenaReferenceActor")) || It->IsDestroyedTurret())
			{
				continue;
			}
			const bool bOn = Args[1] == TEXT("1");
			if (Args[0] == TEXT("aim"))
			{
				const FVector Mark = Place(1);
				It->SetOrders(&Mark, bFires, bAltFires);
			}
			else if (Args[0] == TEXT("fire") || Args[0] == TEXT("altfire"))
			{
				(Args[0] == TEXT("fire") ? bFires : bAltFires) = bOn;
				It->SetOrders(nullptr, bFires, bAltFires);
			}
			else if (Args[0] == TEXT("awake"))
			{
				It->Wake(bOn);
			}
			else if (Args[0] == TEXT("hit"))
			{
				FArenaHitInfo Info;
				Info.DamageType = Args.Num() > 2 ? Args[2] : FString();
				Info.HitLocation = Place(3);
				ArenaDamage::ApplyDamage(*It, FCString::Atof(*Args[1]), nullptr, nullptr, Info);
			}
			const UArenaScriptEffects* Effects = UArenaScriptEffects::Get(World);
			UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Turret: %s t=%.3f aim %s health %.0f, %s: %s"), *FString::Join(Args, TEXT(" ")), World->GetTimeSeconds(), *It->GetAim().ToCompactString(), It->GetHealth(),
				Effects && Effects->ShowsTurret(**It) ? TEXT("by its script") : TEXT("by ours"), Effects ? *Effects->Describe() : TEXT("none"));
			return;
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Glow(TEXT("arena.UE2Glow"),
	TEXT("Actor.SetOverlayMaterial on the player model of arena.UE2Make: <material> <seconds> [<skin for all of it>], udamage <seconds>: double damage, mutant <0|1>, combo <1 to 4>, own: on the own player (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		const APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		const bool bOwn = Args.Contains(TEXT("own"));
		for (TActorIterator<AArenaCharacter> It(World); It && Args.Num() > 1; ++It)
		{
			if (bOwn ? PC && PC->GetPawn() == *It : It->ActorHasTag(TEXT("ArenaReferenceActor")))
			{
				const double Begin = FPlatformTime::Seconds();
				if (Args[0] == TEXT("udamage"))
				{
					It->GiveDoubleDamage(FCString::Atof(*Args[1]));
					continue;
				}
				if (Args[0] == TEXT("mutant"))
				{
					It->SetMutated(FCString::Atoi(*Args[1]) != 0);
					continue;
				}
				if (Args[0] == TEXT("combo"))
				{
					It->Adrenaline = ArenaTuning::MaxAdrenaline;
					It->ActivateCombo(static_cast<EArenaCombo>(FMath::Clamp(FCString::Atoi(*Args[1]), 1, 4)));
					continue;
				}
				if (Args.Num() > 2 && !bOwn)
				{
					It->SetOverlay(FString(), 0.f, true);
					It->UpdateOverlay();
					for (int32 i = 0; i < It->GetMesh()->GetNumMaterials(); ++i)
					{
						It->GetMesh()->SetMaterial(i, ArenaRuntimeContent::LoadMaterialByObjectPath(Args[2]));
					}
				}
				It->SetOverlay(Args[0], FCString::Atof(*Args[1]), true);
				It->UpdateOverlay();
				UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Glow: %s for %s s t=%.6f, %.3f ms"), *Args[0], *Args[1], World->GetTimeSeconds(), (FPlatformTime::Seconds() - Begin) * 1000.0);
			}
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Limp(TEXT("arena.UE2Limp"),
	TEXT("What lines from above meet of each dead body, 5 units apart, to the log; <damage type>: such a shot from above instead (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		for (TActorIterator<AArenaCharacter> It(World); It; ++It)
		{
			if (!It->IsDead())
			{
				continue;
			}
			const FVector Middle = It->GetPlace();
			UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Limp: %s at %s limp %d speed %s"), *It->GetName(), *(Middle / ArenaUE2World::Scale).ToCompactString(), ArenaRagdoll::IsLimp(*It->GetMesh()),
				*(It->GetMesh()->GetPhysicsLinearVelocity() / ArenaUE2World::Scale).ToCompactString());
			for (int32 i = 0; i < 40 && Args.Num() > 0; ++i)
			{
				const FVector Down = Middle + FVector(FMath::FRandRange(-20.0, 20.0), FMath::FRandRange(-20.0, 20.0), -30.0) * ArenaUE2World::Scale, Up = Down + FVector(60.0, 0.0, 160.0) * ArenaUE2World::Scale;
				FHitResult Hit;
				if (ArenaDamage::TraceShot(World, Up, Down, FCollisionQueryParams(), Hit) && Hit.GetActor() == *It)
				{
					FArenaHitInfo Info;
					Info.DamageType = Args[0];
					Info.HitLocation = Hit.ImpactPoint;
					Info.Momentum = Down - Up;
					ArenaDamage::ApplyDamage(*It, 10.f, World->GetFirstPlayerController(), nullptr, Info);
					UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Limp: shot at %s, bone %s, speed then %s"), *(Hit.ImpactPoint / ArenaUE2World::Scale).ToCompactString(), *Hit.BoneName.ToString(),
						*(It->GetMesh()->GetPhysicsLinearVelocity(Hit.BoneName) / ArenaUE2World::Scale).ToCompactString());
					break;
				}
			}
			for (int32 X = -12; X <= 12 && Args.Num() == 0; ++X)
			{
				FString Row;
				for (int32 Y = -12; Y <= 12; ++Y)
				{
					const FVector Down = Middle + FVector(X * 5.0, Y * 5.0, -60.0) * ArenaUE2World::Scale;
					FHitResult Hit;
					const bool bHit = ArenaDamage::TraceShot(World, Down + FVector(0.0, 0.0, 160.0 * ArenaUE2World::Scale), Down, FCollisionQueryParams(), Hit);
					Row += Hit.GetActor() == *It ? TEXT("#") : bHit ? TEXT(".") : TEXT("-");
				}
				UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Limp: %s"), *Row);
			}
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Mark(TEXT("arena.UE2Mark"),
	TEXT("A mark on the level like a projector's of UT2004: <texture> <x,y,z> <pitch,yaw,roll> <DrawScale> <FOV> <MaxTraceDistance> <FadeInTime> <seconds it stays> <FrameBufferBlendingOp> [clip] (UT2004 units, development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		UArenaProjectorSubsystem* Projectors = UArenaProjectorSubsystem::Get(World);
		TArray<FString> Place, Turn;
		if (!Projectors || Args.Num() < 9 || Args[1].ParseIntoArray(Place, TEXT(",")) != 3 || Args[2].ParseIntoArray(Turn, TEXT(",")) != 3)
		{
			return;
		}
		FArenaMark Mark;
		Mark.Texture = Args[0];
		const FVector Angles = FVector(FCString::Atod(*Turn[0]), FCString::Atod(*Turn[1]), FCString::Atod(*Turn[2])) * (360.0 / 65536.0);
		Mark.Frame = FTransform(FRotator(Angles.X, Angles.Y, Angles.Z), FVector(FCString::Atod(*Place[0]), FCString::Atod(*Place[1]), FCString::Atod(*Place[2])) * ArenaUE2World::Scale);
		Mark.DrawScale = FCString::Atod(*Args[3]);
		Mark.Fov = FCString::Atod(*Args[4]);
		Mark.Trace = FCString::Atod(*Args[5]);
		Mark.FadeIn = FCString::Atof(*Args[6]);
		Mark.FrameOp = FCString::Atoi(*Args[8]);
		Mark.bClipBsp = true;
		Mark.bClipMeshes = Args.Num() > 9;
		const double Begin = FPlatformTime::Seconds();
		const int32 Id = Projectors->AddMark(Mark);
		Projectors->LeaveMark(Id, FCString::Atof(*Args[7]));
		UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Mark: %d t=%.6f, %.3f ms: %s"), Id, World->GetTimeSeconds(), (FPlatformTime::Seconds() - Begin) * 1000.0, *Projectors->DescribeMarks());
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2HitLog(TEXT("arena.UE2HitLog"), TEXT("Logs what the effects by UT2004's own code are doing (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		const UArenaScriptEffects* Effects = UArenaScriptEffects::Get(World);
		const UArenaProjectorSubsystem* Projectors = UArenaProjectorSubsystem::Get(World);
		UE_LOG(LogOpenUT2k4, Display, TEXT("UE2HitLog: t=%.3f %s; %s"), World ? World->GetTimeSeconds() : 0.0, Effects ? *Effects->Describe() : TEXT("none"), Projectors ? *Projectors->DescribeMarks() : TEXT("no marks"));
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Shield(TEXT("arena.UE2Shield"), TEXT("The shield about the players of arena.UE2Make: <team, or -1> <1 up | 0 down | 2 hit> [pitch of their view in UT2004 units] (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		for (TActorIterator<AArenaCharacter> It(World); It && Args.Num() >= 2; ++It)
		{
			if (UArenaHeldEffects* Effects = It->ActorHasTag(TEXT("ArenaReferenceActor")) ? UArenaHeldEffects::Of(*It) : nullptr)
			{
				const int32 What = FCString::Atoi(*Args[1]);
				if (AAIController* Look = Args.Num() > 2 ? Cast<AAIController>(It->GetController()) : nullptr)
				{
					Look->SetActorTickEnabled(false); // (it would look straight ahead)
					Look->SetControlRotation(FRotator(FCString::Atof(*Args[2]) * (360.0 / 65536.0), It->GetActorRotation().Yaw, 0.0));
				}
				Effects->HoldShield(UArenaHeldEffects::ShieldOf(FCString::Atoi(*Args[0])), What != 0);
				if (What == 2)
				{
					Effects->HitShield();
				}
			}
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Put(TEXT("arena.UE2Put"), TEXT("On the host of a game: every other player goes to <x> <y> <z> [<yaw>: bots stay there and look that way] (UT2004 units, development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		const APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		for (TActorIterator<AArenaCharacter> It(World); It && Args.Num() >= 3; ++It)
		{
			if (*It != (PC ? PC->GetPawn() : nullptr))
			{
				const FRotator Facing = Args.Num() > 3 ? FRotator(0.0, FCString::Atod(*Args[3]) * 360.0 / 65536.0, 0.0) : It->GetActorRotation();
				It->TeleportTo(FVector(FCString::Atod(*Args[0]), FCString::Atod(*Args[1]), FCString::Atod(*Args[2])) * ArenaUE2World::Scale, Facing);
				if (AController* Bot = Args.Num() > 3 ? It->GetController() : nullptr; Bot && !Bot->IsPlayerController())
				{
					It->GetCharacterMovement()->StopMovementImmediately();
					It->ConsumeMovementInputVector();
					It->StopFire(0);
					It->StopFire(1);
					Bot->StopMovement();
					Bot->SetControlRotation(Facing);
					Bot->SetActorTickEnabled(false);
				}
				UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Put: %s is at %s"), *It->GetName(), *(It->GetActorLocation() / ArenaUE2World::Scale).ToString());
			}
		}
	}));

namespace ArenaMonsterTest
{
	/** Puts monsters down that hunt the player, and logs in every frame what they do, as the test mutator does it in UT2004 (CamMon). */
	struct FLog
	{
		TWeakObjectPtr<UWorld> World;
		FTSTicker::FDelegateHandle Handle;
		TArray<TWeakObjectPtr<AArenaINV_Monster>> All;
		int32 Before = 0;

		static int32 Turn(double Degrees) { return FMath::RoundToInt32(FRotator::NormalizeAxis(Degrees) * 65536.0 / 360.0); }
		static FString Text(const FVector& V) { return FString::Printf(TEXT("%.2f,%.2f,%.2f"), V.X / ArenaUE2World::Scale, V.Y / ArenaUE2World::Scale, V.Z / ArenaUE2World::Scale); }

		bool Tick(float)
		{
			UWorld* const Its = World.Get();
			const APlayerController* const PC = Its ? Its->GetFirstPlayerController() : nullptr;
			AArenaCharacter* const P = PC ? Cast<AArenaCharacter>(PC->GetPawn()) : nullptr;
			if (!Its)
			{
				Handle.Reset();
				return false;
			}
			if (!P)
			{
				return true;
			}
			const double Now = Its->GetTimeSeconds();
			if (const int32 Health = int32(P->Health); Health != Before)
			{
				UE_LOG(LogOpenUT2k4, Display, TEXT("CAMHURT t=%.2f %d %d vel %s at %s"), Now, Before, Health, *Text(P->GetVelocity()), *Text(P->GetPlace()));
			}
			P->Health = P->Health < 150.f ? 999.f : P->Health;
			Before = int32(P->Health);
			for (const TWeakObjectPtr<AArenaINV_Monster>& Weak : All)
			{
				const AArenaINV_Monster* const M = Weak.Get();
				if (!M)
				{
					continue;
				}
				const UCharacterMovementComponent& Move = *M->GetCharacterMovement();
				const AArenaINV_MonsterController* const Mind = Cast<AArenaINV_MonsterController>(M->GetController());
				FName Anim;
				float Frame = 0.f, Rate = 0.f;
				if (M->GetBodyAnim())
				{
					M->GetBodyAnim()->GetParams(0, Anim, Frame, Rate);
				}
				const FRotator R = M->GetBodyRotation();
				FString Line = FString::Printf(TEXT("CAMMON t=%.2f %s loc %s rot %d %d vel %s phys %d anim %s %.2f %.2f shot %s dist %.2f hp %d"), Now, *FPaths::GetExtension(M->GetDef().UE2Class),
					*Text(M->GetPlace()), Turn(R.Yaw) & 65535, Turn(R.Pitch), *Text(M->GetVelocity()),
					Move.IsFlying() ? 4 : Move.IsFalling() ? 2 : Move.IsSwimming() ? 3 : Move.MovementMode == MOVE_None ? 0 : 1, *Anim.ToString(), Frame, Rate, M->IsAttacking() ? TEXT("True") : TEXT("False"),
					FVector::Dist(M->GetPlace(), P->GetPlace()) / ArenaUE2World::Scale, int32(M->Health));
				if (Mind)
				{
					const FVector Pushes = M->Drive * (M->GetDef().AccelRate * ArenaUE2World::Scale);
					Line += FString::Printf(TEXT(" state %s prep %s faces %s enemy %s desired %.2f 1.00 acc %s"), Mind->GetMode(), M->IsRooted() ? TEXT("True") : TEXT("False"), Mind->IsFacingEnemy() ? TEXT("True") : TEXT("False"),
						Mind->GetEnemy() == P ? TEXT("True") : TEXT("False"), Move.GetMaxSpeed() / ArenaUE2World::Scale / FMath::Max(1.f, M->IsInAir() ? M->GetDef().AirSpeed : M->GetGroundSpeed()), *Text(Pushes));
				}
				UE_LOG(LogOpenUT2k4, Display, TEXT("%s"), *Line);
			}
			return true;
		}

		void Put(UWorld& In, const FString& Kind, const FVector& Where, float Yaw, float Skill)
		{
			World = &In;
			if (!Handle.IsValid())
			{
				Handle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this, &FLog::Tick));
			}
			if (Kind == TEXT("clear"))
			{
				for (TActorIterator<AArenaINV_Monster> It(&In); It; ++It)
				{
					AController* const Mind = It->GetController();
					It->Destroy();
					if (Mind)
					{
						Mind->Destroy();
					}
				}
				All.Reset();
				return;
			}
			for (int32 i = 0; i < int32(EArenaINVMonsterType::Count); ++i)
			{
				const FArenaINVMonsterDef& Def = ArenaINV::GetMonsterDef(EArenaINVMonsterType(i));
				if (!Kind.Equals(Def.UE2Class, ESearchCase::IgnoreCase))
				{
					continue;
				}
				// (Where: the middle of its cylinder)
				const FTransform Place(FRotator(0.f, Yaw * 360.f / 65536.f, 0.f), Where * ArenaUE2World::Scale + FVector(0.0, 0.0, Def.CapsuleHalfHeight - Def.Height * ArenaUE2World::Scale));
				AArenaINV_Monster* const M = In.SpawnActorDeferred<AArenaINV_Monster>(AArenaINV_Monster::StaticClass(), Place, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
				M->InitMonster(EArenaINVMonsterType(i));
				M->FinishSpawning(Place);
				AArenaINV_MonsterController* const Mind = In.SpawnActor<AArenaINV_MonsterController>(AArenaINV_MonsterController::StaticClass(), Place);
				Mind->SetSkill(Skill);
				Mind->Possess(M);
				All.Add(M);
				M->OnLaunched.AddLambda([](AArenaProjectile& Its)
				{
					const UWorld* const Here = Its.GetWorld();
					const APlayerController* const PC = Here->GetFirstPlayerController();
					const AArenaCharacter* const P = PC ? Cast<AArenaCharacter>(PC->GetPawn()) : nullptr;
					const FRotator R = Its.GetVelocity().Rotation(), To = P ? (P->GetPlace() - Its.GetActorLocation()).Rotation() : FRotator::ZeroRotator;
					UE_LOG(LogOpenUT2k4, Display, TEXT("CAMSHT t=%.2f %s at %s vel %s rot %d %d aim %d,%d,0 by %s"), Here->GetTimeSeconds(), *FPaths::GetExtension(Its.GetUE2Class()), *Text(Its.GetActorLocation()),
						*Text(Its.GetVelocity()), Turn(R.Yaw) & 65535, Turn(R.Pitch), Turn(To.Pitch), Turn(To.Yaw), *GetNameSafe(Its.GetInstigator()));
				});
				UE_LOG(LogOpenUT2k4, Display, TEXT("CAMMON put t=%.2f %s skill %.2f turns %.0f %.0f"), In.GetTimeSeconds(), *FPaths::GetExtension(Def.UE2Class), Mind->GetSkill(), Mind->GetTurnRate(), Mind->GetTurnRate());
			}
		}
	};
	static FLog Log;
}

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Game(TEXT("arena.UE2Game"),
	TEXT("Something happens in an own game: cam now (the camera is written to the log) | heads now (so is where the heads are) | mon <class of UT2004> <x,y,z> <yaw> <skill> (a monster that hunts the player, and what it does is written to the log) | mon clear | place <x,y,z> <yaw> | look <pitch> <yaw> | adrenaline <n> | combo <1-4> | take <part of a UT2004 pickup class> | enter <part of a UT2004 vehicle or turret class> | leave now | time <seconds left> | push <x,y,z> (as a hit would, whoever is no bot) | round <team> | win <team or player number> | chat <player number> <Say|TeamSay> <text> (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		AArenaGameMode* const Mode = World ? World->GetAuthGameMode<AArenaGameMode>() : nullptr;
		AArenaGameState* const GS = World ? World->GetGameState<AArenaGameState>() : nullptr;
		APlayerController* const PC = World ? World->GetFirstPlayerController() : nullptr;
		if (!Mode || !GS || !PC || Args.Num() < 2)
		{
			return;
		}
		AArenaCharacter* const Own = Cast<AArenaCharacter>(PC->GetPawn());
		const FString& What = Args[0];
		const int32 Number = FCString::Atoi(*Args[1]);
		if (What == TEXT("adrenaline"))
		{
			AArenaCharacter::AwardAdrenaline(PC, float(Number));
		}
		else if (What == TEXT("cam"))
		{
			// (as the test mutator says it of the original)
			FVector Eye;
			FRotator Look;
			PC->GetPlayerViewPoint(Eye, Look);
			const AActor* const Seen = PC->GetViewTarget();
			const auto Turns = [](double Degrees) { return FMath::RoundToInt(FRotator::ClampAxis(Degrees) * 65536.0 / 360.0) & 65535; };
			const AArenaCharacter* const Figure = Cast<AArenaCharacter>(Seen);
			const FVector At = Figure ? Figure->GetPlace() / ArenaUE2World::Scale : Seen ? Seen->GetActorLocation() / ArenaUE2World::Scale : FVector::ZeroVector;
			Eye /= ArenaUE2World::Scale;
			UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Game: cam %.2f,%.2f,%.2f %d,%d,%d of %s at %.2f,%.2f,%.2f"), Eye.X, Eye.Y, Eye.Z, Turns(Look.Pitch), Turns(Look.Yaw), Turns(Look.Roll),
				*GetNameSafe(Seen), At.X, At.Y, At.Z);
		}
		else if (What == TEXT("push"))
		{
			TArray<FString> By;
			Args[1].ParseIntoArray(By, TEXT(","));
			for (TActorIterator<AArenaCharacter> It(World); It && By.Num() == 3; ++It)
			{
				if (It->GetController() && !It->GetController()->IsA<AAIController>())
				{
					It->AddVelocityUE2(FVector(FCString::Atod(*By[0]), FCString::Atod(*By[1]), FCString::Atod(*By[2])) * ArenaUE2World::Scale);
					UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Game: %s pushed by %s"), *It->GetName(), *Args[1]);
				}
			}
		}
		else if (What == TEXT("heads"))
		{
			for (TActorIterator<AArenaCharacter> It(World); It; ++It)
			{
				const FVector Place = It->GetPlace(), Head = (It->GetHeadLocation() - Place) / ArenaUE2World::Scale;
				UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Game: head of %s at %s: %.2f,%.2f,%.2f"), *It->GetName(), *(Place / ArenaUE2World::Scale).ToCompactString(), Head.X, Head.Y, Head.Z);
			}
		}
		else if (What == TEXT("mon"))
		{
			TArray<FString> At;
			if (Args.Num() > 4)
			{
				Args[2].ParseIntoArray(At, TEXT(","));
			}
			const FVector Where = At.Num() == 3 ? FVector(FCString::Atod(*At[0]), FCString::Atod(*At[1]), FCString::Atod(*At[2])) : FVector::ZeroVector;
			ArenaMonsterTest::Log.Put(*World, Args[1], Where, Args.Num() > 4 ? FCString::Atof(*Args[3]) : 0.f, Args.Num() > 4 ? FCString::Atof(*Args[4]) : 0.f);
		}
		else if (What == TEXT("veh") && Args.Num() > 5)
		{
			// (veh <0 Manta, 1 Scorpion, 2 Goliath, 3 Raptor, 4 Hellbender> <x,y,z> <yaw> <team> <health>)
			TArray<FString> At;
			Args[2].ParseIntoArray(At, TEXT(","));
			if (At.Num() == 3)
			{
				const FTransform Place(FRotator(0.0, FCString::Atod(*Args[3]) * 360.0 / 65536.0, 0.0),
					FVector(FCString::Atod(*At[0]), FCString::Atod(*At[1]), FCString::Atod(*At[2])) * ArenaUE2World::Scale);
				if (AArenaONS_Vehicle* const Car = World->SpawnActorDeferred<AArenaONS_Vehicle>(AArenaONS_Vehicle::StaticClass(), Place, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn))
				{
					Car->InitVehicle(EArenaONS_VehicleType(FMath::Clamp(Number, 0, 4)), FCString::Atoi(*Args[4]), nullptr);
					Car->FinishSpawning(Place);
					Car->TakeDamage(Car->GetMaxHealth() - FCString::Atof(*Args[5]), FDamageEvent(), nullptr, nullptr);
					UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Game: %s, health %.0f of %.0f"), *Car->GetVehicleName(), Car->GetHealth(), Car->GetMaxHealth());
				}
			}
		}
		else if (What == TEXT("ammo") && Own && Own->GetCurrentWeapon())
		{
			Own->GetCurrentWeapon()->AddAmmo(Number);
		}
		else if (What == TEXT("links"))
		{
			// in every frame from now on: what a link beam does to the vehicles and power nodes around
			static FDelegateHandle Each;
			FWorldDelegates::OnWorldPostActorTick.Remove(Each);
			Each = FWorldDelegates::OnWorldPostActorTick.AddLambda([Of = TWeakObjectPtr<UWorld>(World)](UWorld* Ticks, ELevelTick, float)
			{
				const APlayerController* const Player = Of.Get() == Ticks && Ticks ? Ticks->GetFirstPlayerController() : nullptr;
				const AArenaCharacter* const Its = Player ? Cast<AArenaCharacter>(Player->GetPawn()) : nullptr;
				if (!Its)
				{
					return;
				}
				constexpr double Near = 3000.0 * ArenaUE2World::Scale;
				FString Line = FString::Printf(TEXT("UE2Links t=%.3f"), Ticks->GetTimeSeconds());
				if (const AWeap_ArcLinker* const Gun = Cast<AWeap_ArcLinker>(Its->GetCurrentWeapon()))
				{
					Line += FString::Printf(TEXT(" ammo %d links %d linking %d"), Gun->GetAmmoFor(1), Gun->GetLinks(), Gun->IsBeamOfTeam() ? 1 : 0);
					AArenaLinkBeam::FState Beam;
					if (Gun->IsBeamFiring())
					{
						Gun->GetHeldBeam(1, Beam);
						Line += FString::Printf(TEXT(" beam %d %d %s locked %d hit %d end %s"), Beam.Color, Beam.Links, *GetNameSafe(Beam.Linked), Beam.bLockedOn ? 1 : 0, Beam.bHitSomething ? 1 : 0,
							*(Beam.End / ArenaUE2World::Scale).ToCompactString());
					}
				}
				for (TActorIterator<AArenaONS_Vehicle> It(Ticks); It; ++It)
				{
					if (FVector::Dist(It->GetActorLocation(), Its->GetActorLocation()) < Near)
					{
						Line += FString::Printf(TEXT(" car %s %.2f %.0f"), *It->GetVehicleName(), It->GetHealth(), It->GetMaxHealth());
					}
				}
				for (TActorIterator<AArenaONS_PowerNode> It(Ticks); It; ++It)
				{
					if (FVector::Dist(It->GetActorLocation(), Its->GetActorLocation()) < Near)
					{
						Line += FString::Printf(TEXT(" node %s %d %d %.2f"), *It->UE2SourceName, int32(It->GetStage()), It->GetTeam(), It->GetHealth());
					}
				}
				const APlayerState* const Card = Player->PlayerState;
				UE_LOG(LogOpenUT2k4, Display, TEXT("%s score %.2f"), *Line, Card ? Card->GetScore() : 0.f);
			});
		}
		else if (What == TEXT("look") && Args.Num() > 2)
		{
			PC->SetControlRotation(FRotator(FCString::Atod(*Args[1]), FCString::Atod(*Args[2]), 0.0) * (360.0 / 65536.0));
		}
		else if (What == TEXT("place") && Own && Args.Num() > 2)
		{
			TArray<FString> At;
			Args[1].ParseIntoArray(At, TEXT(","));
			if (At.Num() == 3)
			{
				const FRotator Facing(0.0, FCString::Atod(*Args[2]) * 360.0 / 65536.0, 0.0);
				Own->TeleportTo(FVector(FCString::Atod(*At[0]), FCString::Atod(*At[1]), FCString::Atod(*At[2])) * ArenaUE2World::Scale, Facing);
				PC->SetControlRotation(Facing);
			}
		}
		else if (What == TEXT("combo") && Own)
		{
			Own->ActivateCombo(static_cast<EArenaCombo>(FMath::Clamp(Number, 1, 4)));
		}
		else if (What == TEXT("take") && Own)
		{
			for (TActorIterator<AArenaPickup> It(World); It; ++It)
			{
				if (It->GetUE2Class().Contains(Args[1]) && It->IsAvailable())
				{
					Own->TeleportTo(It->GetActorLocation() + FVector(0.0, 0.0, 40.0), Own->GetActorRotation());
					UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Game: to %s"), *It->GetUE2Class());
					break;
				}
			}
		}
		else if (What == TEXT("enter") && Own)
		{
			// (the seat of the nearest vehicle, or the nearest turret, whose UT2004 class' name ends so)
			TArray<APawn*> Near;
			for (TActorIterator<APawn> It(World); It; ++It)
			{
				Near.Add(*It);
			}
			const FVector Here = Own->GetActorLocation();
			Near.Sort([&Here](const APawn& A, const APawn& B) { return FVector::DistSquared(A.GetActorLocation(), Here) < FVector::DistSquared(B.GetActorLocation(), Here); });
			for (APawn* const Its : Near)
			{
				AArenaONS_Vehicle* const Vehicle = Cast<AArenaONS_Vehicle>(Its);
				AArenaONS_VehicleSeat* const Seat = Cast<AArenaONS_VehicleSeat>(Its);
				AArenaAS_Turret* const Turret = Cast<AArenaAS_Turret>(Its);
				if ((Vehicle || Seat || Turret) && UArenaScriptEffects::GetClassOf(*Its).EndsWith(Args[1]))
				{
					if (Turret)
					{
						Turret->SetTeam(Own->GetTeam());
						Own->TeleportTo(Turret->GetActorLocation() + FVector(0.0, 0.0, 200.0), Own->GetActorRotation(), false, true);
					}
					const bool bIn = Vehicle ? Vehicle->EnterSeat(Own, 0) : Seat ? Seat->GetVehicle()->EnterSeat(Own, Seat->GetSeatIndex()) : Turret->EnterTurret(Own);
					UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Game: into %s: %s"), *UArenaScriptEffects::GetClassOf(*Its), bIn ? TEXT("yes") : TEXT("no"));
					if (bIn)
					{
						break;
					}
				}
			}
		}
		else if (What == TEXT("hit"))
		{
			AActor* const Its = ArenaONS::GetControlledVehicle(PC) ? static_cast<AActor*>(ArenaONS::GetControlledVehicle(PC)) : Cast<AArenaAS_Turret>(PC->GetPawn());
			if (Its)
			{
				Its->TakeDamage(Number, FDamageEvent(), nullptr, nullptr);
			}
		}
		else if (What == TEXT("leave"))
		{
			if (AArenaONS_Vehicle* const Vehicle = ArenaONS::GetControlledVehicle(PC))
			{
				Vehicle->LeaveSeat(ArenaONS::GetControlledSeat(PC), true);
			}
			else if (AArenaAS_Turret* const Turret = Cast<AArenaAS_Turret>(PC->GetPawn()))
			{
				Turret->LeaveTurret(true);
			}
		}
		else if (What == TEXT("time"))
		{
			GS->RemainingTime = Number;
		}
		else if (What == TEXT("round"))
		{
			if (UArenaRules_AS* const Assault = Cast<UArenaRules_AS>(Mode->GetRules()))
			{
				Assault->FinishAttack(Number == Assault->GetAttackingTeam());
				return;
			}
			if (UArenaRules_ONS* const Onslaught = Cast<UArenaRules_ONS>(Mode->GetRules()))
			{
				Onslaught->NotifyCoreDestroyed(Onslaught->GetCore(1 - Number), nullptr);
				return;
			}
			Mode->EndRound(Number, FString::Printf(TEXT("%s wins the round"), *ArenaTeam::Name(Number)), 7.f);
		}
		else if (What == TEXT("win"))
		{
			APlayerState* const Player = !GS->IsTeamGame() && GS->PlayerArray.IsValidIndex(Number) ? GS->PlayerArray[Number].Get() : nullptr;
			Mode->EndMatch(Player ? Player->GetPlayerName() : ArenaTeam::Name(Number), Player ? -1 : Number, Player);
		}
		else if (What == TEXT("chat") && Args.Num() > 3 && GS->PlayerArray.IsValidIndex(Number))
		{
			ArenaChat::ShowChat(Cast<AArenaPlayerController>(PC), GS->PlayerArray[Number], FString::Join(TArrayView<const FString>(Args).Slice(3, Args.Num() - 3), TEXT(" ")), Args[2] == TEXT("TeamSay"));
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2ShieldHit(TEXT("arena.UE2ShieldHit"), TEXT("Every raised shield of a shield gun takes a hit that costs nothing (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		for (TActorIterator<AArenaCharacter> It(World); It; ++It)
		{
			if (AWeap_Gauntlet* Gun = Cast<AWeap_Gauntlet>(It->GetCurrentWeapon()); Gun && Gun->IsShieldUp())
			{
				Gun->TakeShieldHit(20);
				UE_LOG(LogOpenUT2k4, Display, TEXT("UE2ShieldHit: %s"), *It->GetName());
			}
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2ViewEffects(TEXT("arena.UE2ViewEffects"), TEXT("Logs the effects on the own player's weapon (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		const APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		const AArenaCharacter* Own = PC ? Cast<AArenaCharacter>(PC->GetPawn()) : nullptr;
		const AArenaWeapon* Weapon = Own ? Own->GetCurrentWeapon() : nullptr;
		UE_LOG(LogOpenUT2k4, Display, TEXT("UE2ViewEffects: %s"), Weapon && Weapon->GetViewEffects() ? *Weapon->GetViewEffects()->Describe() : TEXT("none"));
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Ride(TEXT("arena.UE2Ride"),
	TEXT("Makes a vehicle of a class of UT2004 beside the player, who gets in: <class, such as OnslaughtBP.ONSShockTank> [<x> <y> <z> <yaw>, in UT2004 units], or log [<bone> ...]: where its guns point and its bones are (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
{
	const APlayerController* const PC = World ? World->GetFirstPlayerController() : nullptr;
	if (const AArenaONS_Vehicle* const Its = PC && Args.Num() && Args[0] == TEXT("log") ? Cast<AArenaONS_Vehicle>(PC->GetPawn()) : nullptr)
	{
		for (UPoseableMeshComponent* const Mesh : TInlineComponentArray<UPoseableMeshComponent*>(Its))
		{
			for (int32 i = 1; i < Args.Num(); ++i)
			{
				if (Mesh->GetBoneIndex(FName(*Args[i])) != INDEX_NONE)
				{
					// (as GetBoneCoords has it, in the vehicle's frame: phy/n/su.txt)
					const FVector At = Its->GetActorTransform().InverseTransformPositionNoScale(Mesh->GetBoneLocationByName(FName(*Args[i]), EBoneSpaces::WorldSpace)) / ArenaUE2World::Scale;
					const FRotationMatrix Turn(Mesh->GetBoneRotationByName(FName(*Args[i]), EBoneSpaces::WorldSpace));
					UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Ride: %s at %s x %s y %s"), *Args[i], *At.ToCompactString(), *Its->GetActorTransform().InverseTransformVectorNoScale(Turn.GetUnitAxis(EAxis::X)).ToCompactString(),
						*Its->GetActorTransform().InverseTransformVectorNoScale(Turn.GetUnitAxis(EAxis::Y)).ToCompactString());
				}
			}
		}
		for (int32 g = 0; g < Its->GetArms().Guns.Num(); ++g)
		{
			const FArenaVehicleGunState* const G = Its->GetGunState(g);
			const FTransform At = Its->GetGunFrame(g);
			UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Ride: gun %d: at %s, shoots from %s, frame %s, yaw %.2f, pitch %.2f, aims %s, on target %d, view %s"), g, *(Its->GetActorLocation() / ArenaUE2World::Scale).ToCompactString(),
				*(Its->GetFirePlace(g) / ArenaUE2World::Scale).ToCompactString(), *At.Rotator().ToCompactString(), G->Yaw, G->Pitch, *Its->GetGunAim(g).Rotation().ToCompactString(), G->bOnTarget ? 1 : 0, *PC->GetControlRotation().ToCompactString());
		}
		return;
	}
	AArenaCharacter* const Rider = PC ? Cast<AArenaCharacter>(PC->GetPawn()) : nullptr;
	const TOptional<EArenaONS_VehicleType> Type = Args.Num() ? ArenaArtVehicles::FindType(Args[0]) : TOptional<EArenaONS_VehicleType>();
	if (!Rider || !Type)
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("UE2Ride: %s"), Rider ? TEXT("no such vehicle") : TEXT("no player"));
		return;
	}
	const FTransform Place = Args.Num() < 5 ? FTransform(Rider->GetActorRotation(), Rider->GetActorLocation() + Rider->GetActorForwardVector() * 700.0 + FVector(0.0, 0.0, 250.0))
		: FTransform(FRotator(0.0, FCString::Atod(*Args[4]) * 360.0 / 65536.0, 0.0), FVector(FCString::Atod(*Args[1]), FCString::Atod(*Args[2]), FCString::Atod(*Args[3])) * ArenaUE2World::Scale);
	AArenaONS_Vehicle* const Vehicle = World->SpawnActorDeferred<AArenaONS_Vehicle>(AArenaONS_Vehicle::StaticClass(), Place, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	Vehicle->InitVehicle(*Type, Rider->GetTeam(), nullptr);
	Vehicle->FinishSpawning(Place);
	UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Ride: %s: %s"), *Args[0], Vehicle->EnterSeat(Rider, 0) ? TEXT("entered") : TEXT("refused"));
}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Key(TEXT("arena.UE2Key"), TEXT("Presses a key of the keyboard, mouse or gamepad and lets it go, or only one of the two: <key> [down|up], such as Escape (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
{
	UGameViewportClient* Client = World ? World->GetGameViewport() : nullptr;
	const FKey Key(Args.Num() ? FName(*Args[0]) : NAME_None);
	if (!Client || !Client->Viewport || !Key.IsValid())
	{
		return;
	}
	for (const EInputEvent Event : { IE_Pressed, IE_Released })
	{
		if (Args.Num() > 1 && (Args[1] == TEXT("down")) != (Event == IE_Pressed))
		{
			continue;
		}
		Client->InputKey(FInputKeyEventArgs(Client->Viewport, IPlatformInputDeviceMapper::Get().GetDefaultInputDevice(), Key, Event, FPlatformTime::Cycles64()));
	}
}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Sound(TEXT("arena.UE2Sound"),
	TEXT("Plays a sound at a place: <sound> <volume> <radius> <x> <y> <z> [<seconds of a loop, whose volume is 0-255>] (UE2 units, development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
{
	if (!World || Args.Num() < 6)
	{
		return;
	}
	const FVector At = FVector(FCString::Atod(*Args[3]), FCString::Atod(*Args[4]), FCString::Atod(*Args[5])) * ArenaUE2World::Scale;
	const float Volume = FCString::Atof(*Args[1]), Radius = FCString::Atof(*Args[2]);
	const bool bLoop = Args.Num() > 6;
	USoundBase* Sound = bLoop ? ArenaRuntimeContent::LoadLoopByObjectPath(Args[0]) : ArenaRuntimeContent::LoadSoundByObjectPath(Args[0]);
	UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Sound: %.4f s %s %s%s%s"), World->GetTimeSeconds(), *FString::Join(Args, TEXT(" ")), Sound ? TEXT("") : TEXT("(there is none) "),
		ArenaSounds::IsHidden(World, At) ? TEXT("hidden") : TEXT("open"), ArenaSounds::IsInGround(World, At) ? TEXT(" in the ground") : TEXT(""));
	if (AArenaAmbientSound* Loop = Sound && bLoop ? World->SpawnActor<AArenaAmbientSound>(AArenaAmbientSound::StaticClass(), FTransform(At)) : nullptr)
	{
		Loop->Setup(Sound, Radius, uint8(Volume), 64);
		Loop->SetLifeSpan(FCString::Atof(*Args[6]));
	}
	else if (Sound && !bLoop)
	{
		ArenaSounds::Play(World, Sound, At, Volume, Radius);
	}
}));

static FAutoConsoleCommand GArenaUE2Pref(TEXT("arena.UE2Pref"), TEXT("What Settings | Weapons has for a weapon, for now: <class of UT2004> <classic|swap|priority> <number> (development)"),
	FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
	{
		if (Args.Num() > 2)
		{
			ArenaWeaponPrefs::FPrefs Prefs = ArenaWeaponPrefs::Get(Args[0]);
			const int32 Value = FCString::Atoi(*Args[2]);
			if (Args[1] == TEXT("priority"))
			{
				Prefs.Priority = uint8(FMath::Clamp(Value, 0, 255));
			}
			else
			{
				(Args[1] == TEXT("swap") ? Prefs.bSwap : Prefs.bClassic) = Value != 0;
			}
			ArenaWeaponPrefs::Set(Args[0], Prefs, false);
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Slow(TEXT("arena.UE2Slow"), TEXT("How fast time goes: <factor> (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		if (World && Args.Num() > 0)
		{
			World->GetWorldSettings()->SetTimeDilation(FCString::Atof(*Args[0]));
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Node(TEXT("arena.UE2Node"), TEXT("An Onslaught node as a UT2004 server would set it."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		for (TActorIterator<AArenaONS_PowerNode> It(World); It && Args.Num() >= 3; ++It)
		{
			if (It->UE2SourceName.Equals(Args[0], ESearchCase::IgnoreCase))
			{
				// (in an own game: <name> give <team> | hurt <how much its health loses>)
				if (Args[1] == TEXT("give") || Args[1] == TEXT("hurt"))
				{
					Args[1] == TEXT("give") ? It->ForceOwner(FCString::Atoi(*Args[2])) : It->SetHealth(It->GetHealth() - FCString::Atof(*Args[2]));
					UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Node: %s %s %s, health %.0f"), *Args[0], *Args[1], *Args[2], It->GetHealth());
					continue;
				}
				const int32 Stage = FCString::Atoi(*Args[1]);
				const bool bRed = Args.IsValidIndex(3) && Args[3] == TEXT("1"), bBlue = Args.IsValidIndex(4) && Args[4] == TEXT("1"), bFree = Stage != 0 && Stage != 2;
				It->SetNetworkFlags(bRed, bBlue, bRed && bFree, bBlue && bFree);
				It->SetNetState(Stage == 0 || It->IsCore() ? EArenaONS_NodeState::Active : Stage == 2 ? EArenaONS_NodeState::Constructing : EArenaONS_NodeState::Neutral, FCString::Atoi(*Args[2]), 1000.f, 1000.f,
					Args.IsValidIndex(5) && Args[5] == TEXT("1"), EArenaONS_Stage(Stage));
				It->SetUnderAttack(Args.IsValidIndex(5) && Args[5] == TEXT("1"));
			}
		}
	}));

/** arena.UE2Flag <team> lie <x> <y> <z> <yaw> | hold | home: a flag as a UT2004 server would set it; hold: by a player model of arena.UE2Make. */
static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Flag(TEXT("arena.UE2Flag"), TEXT("A flag as a UT2004 server would set it: <team> lie <x> <y> <z> <yaw> | hold | home (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		for (TActorIterator<AArenaFlag> It(World); It && Args.Num() >= 2; ++It)
		{
			if (It->GetTeam() != FCString::Atoi(*Args[0]))
			{
				continue;
			}
			if (Args[1] == TEXT("lie") && Args.Num() >= 6)
			{
				It->SetActorRotation(FRotator(0.0, FCString::Atod(*Args[5]) * (360.0 / 65536.0), 0.0));
				It->SetNetState(EArenaFlagState::Dropped, nullptr, FVector(FCString::Atod(*Args[2]), FCString::Atod(*Args[3]), FCString::Atod(*Args[4])) * ArenaUE2World::Scale);
			}
			else if (Args[1] == TEXT("hold"))
			{
				for (TActorIterator<AArenaCharacter> Pawn(World); Pawn; ++Pawn)
				{
					if (Pawn->ActorHasTag(TEXT("ArenaReferenceActor")))
					{
						It->SetNetState(EArenaFlagState::Carried, *Pawn, FVector::ZeroVector);
					}
				}
			}
			else
			{
				It->SetNetState(EArenaFlagState::Home, nullptr, FVector::ZeroVector);
			}
		}
	}));

/**
 * arena.UE2Make pawn <x> <y> <z> <yaw> <mesh> <animation> [weapon class]: a player model that holds the first frame of an
 * animation, e.g. SkeletalMeshes/Jugg/JuggMaleA Animations/Jugg/JuggA_Idle_Rest Weap_RocketLauncher.
 * arena.UE2Make vehicle <x> <y> <z> <yaw> <type> [driven] [free]: a vehicle (EArenaONS_VehicleType); free: it can move (arena.UE2Gun drive).
 * arena.UE2Make turret <x> <y> <z> <yaw> <Pkg.Class> [team]: a turret of Assault, for arena.UE2Turret.
 * arena.UE2Make mesh <x> <y> <z> <yaw or pitch,yaw,roll> <Pkg.Group.Mesh> [scale or x,y,z] [skin,skin,...] [AmbientGlow or unlit] [UV2Mode] [UV2Texture] [MaxLights]:
 * a static mesh as a map actor, or a skeletal mesh in its reference pose (only the scale counts).
 * arena.UE2Make light <x> <y> <z> 0 <brightness,radius,hue,saturation> [LightEffect]: a light that appears in the game.
 * arena.UE2Make actor <x> <y> <z> <pitch,yaw,roll> <Pkg.Class> <package file or -> [Property=Value ...]: a class with a native one.
 * arena.UE2Make effect <x> <y> <z> <pitch,yaw,roll> <Pkg.Class> [package file or -] [skin or -] [End=x,y,z] [Velocity=x,y,z]: an emitter
 * class; End: xEmitter.mSpawnVecA.
 * arena.UE2Make sprite <x> <y> <z> 0 <Pkg.Texture> <ERenderStyle> [DrawScale] [x,y,z]: an actor with DrawType DT_Sprite.
 * arena.UE2Make clear [class].
 */
static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Fog(TEXT("arena.UE2Fog"),
	TEXT("Distance fog until the camera changes zones, in UT2004 units: <r> <g> <b> <start> <end> (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
{
	if (UArenaBakedLightSubsystem* Baked = UArenaBakedLightSubsystem::Get(World); Baked && Args.Num() >= 5)
	{
		Baked->SetFog(false, FLinearColor(FCString::Atof(*Args[0]) / 255.f, FCString::Atof(*Args[1]) / 255.f, FCString::Atof(*Args[2]) / 255.f, 1.f),
			FCString::Atof(*Args[3]) * 2.f, FCString::Atof(*Args[4]) * 2.f);
	}
}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Lights(TEXT("arena.UE2Lights"),
	TEXT("Logs the lights on the actors near a place in UT2004 units: <x> <y> <z> <within> [particles] (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
{
	if (const UArenaBakedLightSubsystem* Baked = UArenaBakedLightSubsystem::Get(World); Baked && Args.Num() >= 4)
	{
		Baked->LogLights(FVector(FCString::Atod(*Args[0]), FCString::Atod(*Args[1]), FCString::Atod(*Args[2])) * 2.0, FCString::Atod(*Args[3]) * 2.0);
	}
}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Projectors(TEXT("arena.UE2Projectors"), TEXT("The map's projectors: 0 hides them, 1 shows them (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
{
	if (UArenaProjectorSubsystem* Projectors = UArenaProjectorSubsystem::Get(World))
	{
		Projectors->ShowLevel(Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0);
	}
}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Sight(TEXT("arena.UE2Sight"),
	TEXT("Logs what stands between the camera and a place in UT2004 units: <x> <y> <z>, or what a shot or a particle meets on its way there: [from x y z] (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
{
	const APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	if (!PC || !PC->PlayerCameraManager || Args.Num() < 3)
	{
		return;
	}
	if (Args.Num() >= 6)
	{
		const auto Place = [&Args](int32 First) { return FVector(FCString::Atod(*Args[First]), FCString::Atod(*Args[First + 1]), FCString::Atod(*Args[First + 2])) * ArenaUE2World::Scale; };
		FCollisionQueryParams Line(SCENE_QUERY_STAT(ArenaSight), false);
		FHitResult Met;
		for (int32 i = 0; i < 8 && World->LineTraceSingleByChannel(Met, Place(3), Place(0), ECC_Weapon, Line); ++i)
		{
			UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Sight: it meets %s of %s at %s, normal %s%s"), *GetNameSafe(Met.GetComponent()), *GetNameSafe(Met.GetActor()),
				*(Met.Location / ArenaUE2World::Scale).ToCompactString(), *Met.ImpactNormal.ToCompactString(), Met.bStartPenetrating ? TEXT(", from the start") : TEXT(""));
			Line.AddIgnoredComponent(Met.GetComponent());
		}
		return;
	}
	const FVector Eye = PC->PlayerCameraManager->GetCameraLocation(), To = FVector(FCString::Atod(*Args[0]), FCString::Atod(*Args[1]), FCString::Atod(*Args[2])) * ArenaUE2World::Scale;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(ArenaSight), true);
	FHitResult Hit;
	for (int32 i = 0; i < 8 && World->LineTraceSingleByChannel(Hit, Eye, To, ECC_Weapon, Params); ++i)
	{
		UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Sight: %s of %s at %s, %.0f of %.0f"), *GetNameSafe(Hit.GetComponent()), *GetNameSafe(Hit.GetActor()),
			*(Hit.ImpactPoint / ArenaUE2World::Scale).ToCompactString(), Hit.Distance / ArenaUE2World::Scale, FVector::Dist(Eye, To) / ArenaUE2World::Scale);
		Params.AddIgnoredComponent(Hit.GetComponent());
	}
	UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Sight: the view target is %s, %.0f from the eye"), *GetNameSafe(PC->GetViewTarget()),
		PC->GetViewTarget() ? FVector::Dist(PC->GetViewTarget()->GetActorLocation(), Eye) / ArenaUE2World::Scale : 0.0);
}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Hitches(TEXT("arena.UE2Hitches"), TEXT("Logs every frame from now on that takes longer: <ms>, 0: none (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld*)
{
	static FTSTicker::FDelegateHandle Handle;
	FTSTicker::GetCoreTicker().RemoveTicker(Handle);
	const double Longest = Args.Num() > 0 ? FCString::Atod(*Args[0]) / 1000.0 : 0.0;
	if (Longest > 0.0)
	{
		Handle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Longest, Last = FPlatformTime::Seconds(), Num = 0](float) mutable
		{
			const double Now = FPlatformTime::Seconds();
			if (++Num; Num > 1 && Now - Last > Longest)
			{
				const UWorld* World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
				UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Hitch: %.1f ms before t=%.3f"), (Now - Last) * 1000.0, World ? World->GetTimeSeconds() : 0.0);
			}
			Last = Now;
			return true;
		}));
	}
}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Bones(TEXT("arena.UE2Bones"),
	TEXT("Logs the bones of dead bodies in UT2004 units, a line a frame, for so long: <seconds> (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
{
	const double End = World->GetTimeSeconds() + (Args.Num() > 0 ? FCString::Atod(*Args[0]) : 3.0);
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([End, Weak = TWeakObjectPtr<UWorld>(World)](float)
	{
		UWorld* Here = Weak.Get();
		if (!Here || Here->GetTimeSeconds() > End)
		{
			return false;
		}
		for (TActorIterator<ACharacter> It(Here); It; ++It)
		{
			const USkeletalMeshComponent* Body = It->GetMesh();
			if (!Body || !Body->IsSimulatingPhysics())
			{
				continue;
			}
			FString Line;
			for (const TPair<const TCHAR*, const TCHAR*>& Bone : { MakeTuple(TEXT("root"), TEXT("bip01")), MakeTuple(TEXT("pelvis"), TEXT("bip01-pelvis")), MakeTuple(TEXT("spine"), TEXT("bip01-spine2")),
				MakeTuple(TEXT("head"), TEXT("bip01-head")), MakeTuple(TEXT("lfoot"), TEXT("bip01-l-foot")), MakeTuple(TEXT("rfoot"), TEXT("bip01-r-foot")),
				MakeTuple(TEXT("lhand"), TEXT("bip01-l-hand")), MakeTuple(TEXT("rhand"), TEXT("bip01-r-hand")) })
			{
				const FVector Place = Body->GetBoneLocation(Bone.Value) / ArenaUE2World::Scale;
				Line += FString::Printf(TEXT(" %s %.3f,%.3f,%.3f"), Bone.Key, Place.X, Place.Y, Place.Z);
			}
			UE_LOG(LogOpenUT2k4, Display, TEXT("CAMBONE t=%.4f physics 14%s tear 0,0,0 of %s"), Here->GetTimeSeconds(), *Line, *It->GetName());
		}
		return true;
	}));
}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Event(TEXT("arena.UE2Event"), TEXT("Sends an event of the map: <name> (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
{
	if (UArenaEventSubsystem* Events = World ? World->GetSubsystem<UArenaEventSubsystem>() : nullptr; Events && Args.Num() > 0)
	{
		Events->TriggerEvent(FName(*Args[0]), nullptr, nullptr);
	}
}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Near(TEXT("arena.UE2Near"),
	TEXT("Logs what is drawn near a place in UT2004 units: <x> <y> <z> <within> (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
{
	for (TObjectIterator<UPrimitiveComponent> It; It && Args.Num() >= 4; ++It)
	{
		const double Within = FCString::Atod(*Args[3]);
		const FVector Place(FCString::Atod(*Args[0]), FCString::Atod(*Args[1]), FCString::Atod(*Args[2]));
		if (It->GetWorld() == World && It->IsVisible() && It->IsRegistered() && It->Bounds.SphereRadius < 4.0 * Within * ArenaUE2World::Scale
			&& FVector::Dist(It->Bounds.Origin / ArenaUE2World::Scale, Place) < Within)
		{
			const UMaterialInterface* Look = It->GetNumMaterials() > 0 ? It->GetMaterial(0) : nullptr;
			UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Near: %s of %s at %s, radius %.0f, %s"), *It->GetName(), *GetNameSafe(It->GetOwner()),
				*(It->Bounds.Origin / ArenaUE2World::Scale).ToCompactString(), It->Bounds.SphereRadius / ArenaUE2World::Scale, *GetPathNameSafe(Look));
		}
	}
}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Decorations(TEXT("arena.UE2Decorations"),
	TEXT("Lists what grows and lies on the terrains in a file, in UT2004 units: <file> (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
{
	TArray<FString> Lines;
	for (TObjectIterator<UArenaDecorationsComponent> It; It && Args.Num() > 0; ++It)
	{
		const FArenaDecorations* Grown = It->GetWorld() == World && It->IsRegistered() ? It->Get() : nullptr;
		for (const FArenaDecorations::FSector& Sector : Grown ? Grown->Sectors : TArray<FArenaDecorations::FSector>())
		{
			for (const FArenaDecorations::FRun& Run : Sector.Runs)
			{
				for (int32 i = 0; i < Run.Num; ++i)
				{
					const FArenaDecorations::FPiece& Piece = Grown->Pieces[Run.First + i];
					const FVector3f Place = Piece.Place / float(ArenaUE2World::Scale);
					Lines.Add(FString::Printf(TEXT("%s %d %d %d %d %.4f,%.4f,%.4f %d,%d,0 %.6f,%.6f,%.6f %d,%d,%d,%d"), *It->GetOwner()->GetName(), It->TranslucencySortPriority - ArenaUE2World::DrawDecorations,
						Grown->Layers[Run.Layer].Index, Sector.Number, i, Place.X, Place.Y, Place.Z, FMath::RoundToInt(Piece.Turn.Pitch * 65536.f / 360.f), FMath::RoundToInt(Piece.Turn.Yaw * 65536.f / 360.f),
						Piece.Scale.X, Piece.Scale.Y, Piece.Scale.Z, Piece.Color.R, Piece.Color.G, Piece.Color.B, Piece.Color.A));
				}
			}
		}
	}
	UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Decorations: %d pieces"), Lines.Num());
	if (Args.Num() > 0)
	{
		FFileHelper::SaveStringArrayToFile(Lines, *Args[0]);
	}
}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Emitters(TEXT("arena.UE2Emitters"),
	TEXT("Logs the emitters near a place in UT2004 units: <x> <y> <z> <within> [particles] (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
{
	for (TActorIterator<AArenaEmitter> It(World); It && Args.Num() >= 4; ++It)
	{
		if (FVector::Dist(It->GetActorLocation() / ArenaUE2World::Scale, FVector(FCString::Atod(*Args[0]), FCString::Atod(*Args[1]), FCString::Atod(*Args[2]))) < FCString::Atod(*Args[3]))
		{
			const USceneComponent* On = It->GetRootComponent() ? It->GetRootComponent()->GetAttachParent() : nullptr;
			UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Emitters: %s%s%s"), It->IsHidden() ? TEXT("hidden, ") : TEXT(""), On ? *FString::Printf(TEXT("on %s of %s: "), *On->GetName(), *GetNameSafe(On->GetOwner())) : TEXT(""),
				*It->Describe(Args.Num() > 4));
		}
	}
}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Pling(TEXT("arena.UE2Pling"),
	TEXT("arena.UE2Pling <x> <y> <z> <strength> <radius>: Pling on the nearest water surface or soft mesh (UE2 units)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		if (!World || Args.Num() < 5)
		{
			return;
		}
		const FVector Place = FVector(FCString::Atod(*Args[0]), FCString::Atod(*Args[1]), FCString::Atod(*Args[2])) * ArenaUE2World::Scale;
		UArenaMovingMeshComponent* Nearest = nullptr;
		for (TObjectIterator<UArenaMovingMeshComponent> It; It; ++It)
		{
			if (It->GetWorld() == World && (!Nearest || FVector::DistSquared(It->GetComponentLocation(), Place) < FVector::DistSquared(Nearest->GetComponentLocation(), Place)))
			{
				Nearest = *It;
			}
		}
		const float Strength = FCString::Atof(*Args[3]), Radius = FCString::Atof(*Args[4]);
		if (AArenaFluid* Fluid = Nearest ? Cast<AArenaFluid>(Nearest->GetOwner()) : nullptr)
		{
			Fluid->Pling(Place, Strength, Radius * ArenaUE2World::Scale);
		}
		else if (AArenaSoftMesh* Soft = Nearest ? Cast<AArenaSoftMesh>(Nearest->GetOwner()) : nullptr)
		{
			Soft->Pling(Place, Strength, Radius);
		}
		if (Nearest)
		{
			Nearest->ShowVertices();
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Softs(TEXT("arena.UE2Softs"),
	TEXT("arena.UE2Softs [steps] [vertex] [push]: the soft meshes, or the heights of the first one after so many steps from a push at a vertex."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		for (TActorIterator<AArenaSoftMesh> It(World); World && It; ++It)
		{
			const FArenaSoftBody& Body = It->Mesh->Body;
			if (Args.Num() >= 3)
			{
				FArenaSoftBody Copy = Body;
				Copy.Reset(FCString::Atoi(*Args[2]) < 0, [](const FArenaSoftBody::FVertex&) { return false; });
				const int32 Vertex = FMath::Clamp(FCString::Atoi(*Args[1]), 0, Copy.Vertices.Num() - 1);
				Copy.Push(Copy.Vertices[Vertex].Place, FCString::Atof(*Args[2]), 0.f);
				for (int32 i = FCString::Atoi(*Args[0]); i > 0; --i)
				{
					Copy.Step();
				}
				FString Heights;
				for (const float H : Copy.GetHeights())
				{
					Heights += FString::Printf(TEXT("%.5f "), H);
				}
				UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Softs: held %d heights %s"), Copy.NumHeld(), *Heights);
				return;
			}
			float Lowest = 0.f, Highest = 0.f;
			for (const float H : Body.GetHeights())
			{
				Lowest = FMath::Min(Lowest, H);
				Highest = FMath::Max(Highest, H);
			}
			UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Softs: %s at %s, %d vertices (%d held), %d triangles, %.3f to %.3f, material %s%s"), *It->GetName(), *(It->GetActorLocation() / ArenaUE2World::Scale).ToString(),
				Body.Vertices.Num(), Body.NumHeld(), Body.Indices.Num() / 3, Lowest, Highest, *ArenaRuntimeContent::GetSourcePath(It->Mesh->GetMaterial(0)), It->Mesh->WasRecentlyRendered(1.f) ? TEXT("") : TEXT(", unseen"));
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Fluids(TEXT("arena.UE2Fluids"),
	TEXT("arena.UE2Fluids [heights]: the water surfaces, with the heights UE2 would draw."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		for (TActorIterator<AArenaFluid> It(World); World && It; ++It)
		{
			const FArenaFluidGrid& Grid = It->Surface->Grid;
			float Lowest = 0.f, Highest = 0.f;
			FString Heights;
			for (const float H : Grid.Drawn())
			{
				Lowest = FMath::Min(Lowest, H);
				Highest = FMath::Max(Highest, H);
				if (Args.Num() > 0)
				{
					Heights += FString::Printf(TEXT("%.3f "), H);
				}
			}
			UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Fluids: t=%.3f (made %.3f, seen %.3f, moved for %.3f s) %s at %s, %d x %d %s, %.1f apart, %.3f to %.3f%s%s"), World->GetTimeSeconds(), World->GetTimeSeconds() - It->GetGameTimeSinceCreation(), It->Surface->GetLastRenderTimeOnScreen(), It->GetClock(), *It->GetName(), *(It->GetActorLocation() / ArenaUE2World::Scale).ToString(),
				Grid.Columns, Grid.Rows, Grid.bHexagonal ? TEXT("hexagonal") : TEXT("square"), Grid.Spacing, Lowest, Highest, It->Surface->bHiddenInGame ? TEXT(", hidden") : It->Surface->Sky.IsValid() ? TEXT(", in the sky") : It->Surface->WasRecentlyRendered(0.25f) ? TEXT("") : TEXT(", unseen"),
				Args.Num() > 0 ? *(TEXT(": ") + Heights) : TEXT(""));
		}
	}));

/** Turns what arena.UE2Make lets fly, until it stops. */
static void BendFlight(AArenaEmitter& Effect, const FVector& Bend, double Stop)
{
	UProjectileMovementComponent* Flight = Effect.FindComponentByClass<UProjectileMovementComponent>();
	if (!Flight)
	{
		return;
	}
	if (Effect.GetWorld()->GetTimeSeconds() >= Stop)
	{
		Flight->Velocity = FVector::ZeroVector;
		Effect.Kill();
		return;
	}
	Flight->Velocity += Bend * Effect.GetWorld()->GetDeltaSeconds();
	Effect.GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(&Effect, [&Effect, Bend, Stop] { BendFlight(Effect, Bend, Stop); }));
}

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Make(TEXT("arena.UE2Make"),
	TEXT("A still player model, a vehicle, an effect class, a projectile in flight or a mesh in UT2004 units: pawn|vehicle|effect|projectile|mesh <x> <y> <z> <yaw or pitch,yaw,roll> <model|class> [animation|package file|speed] [weapon|skin|links] (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		static const FName Tag(TEXT("ArenaReferenceActor"));
		if (!World || Args.Num() == 0)
		{
			return;
		}
		if (Args[0] == TEXT("clear"))
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (It->ActorHasTag(Tag) && (Args.Num() < 2 || It->GetClass()->GetName() == Args[1]))
				{
					It->Destroy();
				}
			}
			return;
		}
		if (Args.Num() < 6)
		{
			return;
		}
		const FVector Location = FVector(FCString::Atod(*Args[1]), FCString::Atod(*Args[2]), FCString::Atod(*Args[3])) * ArenaUE2World::Scale;
		TArray<FString> Turn;
		Args[4].ParseIntoArray(Turn, TEXT(","));
		const auto Degrees = [&Turn](int32 i)
		{
			return Turn.IsValidIndex(i) ? FCString::Atod(*Turn[i]) * (360.0 / 65536.0) : 0.0;
		};
		const FTransform Transform(Turn.Num() > 1 ? FRotator(Degrees(0), Degrees(1), Degrees(2)) : FRotator(0.0, Degrees(0), 0.0), Location);
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (Args[0] == TEXT("effect"))
		{
			ArenaUE2Effects::AddPackageFile(Args.Num() > 6 && Args[6] != TEXT("-") ? Args[6] : FString());
			if (AArenaEmitter* Effect = ArenaUE2Effects::SpawnEmitter(World, Args[5], Location, Transform.Rotator(), 0.f, Args.Num() > 7 && Args[7] != TEXT("-") ? Args[7] : FString()))
			{
				Effect->Tags.Add(Tag);
				FVector Bend = FVector::ZeroVector;
				double Stop = 0.0;
				for (int32 i = 8; i < Args.Num(); ++i)
				{
					FString Key, Value;
					TArray<FString> Numbers;
					if (!Args[i].Split(TEXT("="), &Key, &Value) || Value.ParseIntoArray(Numbers, TEXT(",")) != 3)
					{
						continue;
					}
					const FVector V = FVector(FCString::Atod(*Numbers[0]), FCString::Atod(*Numbers[1]), FCString::Atod(*Numbers[2])) * ArenaUE2World::Scale;
					if (Key == TEXT("End"))
					{
						Effect->SetEnd(V);
					}
					else if (Key == TEXT("Velocity"))
					{
						UProjectileMovementComponent* Flight = NewObject<UProjectileMovementComponent>(Effect);
						Flight->SetUpdatedComponent(Effect->GetRootComponent());
						Flight->ProjectileGravityScale = 0.f;
						Flight->bInitialVelocityInLocalSpace = false;
						Flight->Velocity = V;
						Flight->RegisterComponent();
					}
					else if (Key == TEXT("Bend")) // (an acceleration)
					{
						Bend = V;
					}
					else if (Key == TEXT("Stop")) // (the seconds after which it stands still and is killed)
					{
						Stop = V.X / ArenaUE2World::Scale;
					}
				}
				if (Stop > 0.0 || !Bend.IsZero())
				{
					Stop = Stop > 0.0 ? World->GetTimeSeconds() + Stop : UE_BIG_NUMBER;
					Effect->GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(Effect, [Effect, Bend, Stop] { BendFlight(*Effect, Bend, Stop); }));
				}
			}
			return;
		}
		if (Args[0] == TEXT("projectile"))
		{
			// it flies ahead at the speed of its class (or the one given), and hits nothing
			FArenaUE2ActorDesc Desc;
			AActor* Actor = ArenaUE2Effects::GetAnyClassDesc(Args[5], Desc) ? World->SpawnActor<AActor>(Params) : nullptr;
			if (Actor)
			{
				USceneComponent* Root = NewObject<USceneComponent>(Actor);
				Actor->SetRootComponent(Root);
				Root->RegisterComponent();
				Actor->SetActorTransform(Transform);
				Actor->Tags.Add(Tag);
				UProjectileMovementComponent* Flight = NewObject<UProjectileMovementComponent>(Actor);
				Flight->SetUpdatedComponent(Root);
				Flight->ProjectileGravityScale = 0.f;
				Flight->bInitialVelocityInLocalSpace = false;
				Flight->Velocity = Transform.GetUnitAxis(EAxis::X) * ((Args.Num() > 6 ? FCString::Atod(*Args[6]) : Desc.Props.Num(TEXT("Speed"))) * ArenaUE2World::Scale);
				Flight->RegisterComponent();
				UArenaProjectileLook::FShot Shot;
				Shot.bNet = true;
				Shot.Links = Args.Num() > 7 ? FCString::Atoi(*Args[7]) : 0;
				if (!UArenaProjectileLook::Create(*Actor, Args[5], Shot))
				{
					UE_LOG(LogOpenUT2k4, Warning, TEXT("UE2Make: %s has no look of its own"), *Args[5]);
				}
			}
			return;
		}
		if (Args[0] == TEXT("shot"))
		{
			// one of our own games: it flies, hits and hurts as its class says
			FArenaProjectileParams Shot;
			if (!AArenaProjectile::ReadClass(Args[5], Shot))
			{
				UE_LOG(LogOpenUT2k4, Warning, TEXT("UE2Make: %s is no projectile"), *Args[5]);
				return;
			}
			if (AArenaProjectile* Projectile = AArenaProjectile::Launch(Shot, Transform, nullptr, nullptr, World))
			{
				Projectile->Tags.Add(Tag);
			}
			return;
		}
		if (Args[0] == TEXT("sprite"))
		{
			AActor* Actor = World->SpawnActor<AActor>(Params);
			UArenaActorSpriteComponent* Sprite = Actor ? NewObject<UArenaActorSpriteComponent>(Actor) : nullptr;
			if (Sprite && Sprite->SetSprite(Args[5], Args.Num() > 6 ? FCString::Atoi(*Args[6]) : 1))
			{
				TArray<FString> Scale;
				(Args.Num() > 8 ? Args[8] : FString()).ParseIntoArray(Scale, TEXT(","));
				Actor->SetRootComponent(Sprite);
				Actor->Tags.Add(Tag);
				Sprite->RegisterComponent();
				Sprite->Show(Location, Args.Num() > 7 ? FCString::Atod(*Args[7]) : 1.0,
					Scale.Num() == 3 ? FVector(FCString::Atod(*Scale[0]), FCString::Atod(*Scale[1]), FCString::Atod(*Scale[2])) : FVector::OneVector);
			}
			return;
		}
		if (Args[0] == TEXT("actor"))
		{
			ArenaUE2Effects::AddPackageFile(Args.Num() > 6 && Args[6] != TEXT("-") ? Args[6] : FString());
			FArenaUE2ActorDesc Desc;
			UClass* Native = ArenaUE2Effects::GetClassDesc(Args[5], Desc) ? ArenaUE2World::FindClass(Desc.ClassChain) : nullptr;
			if (!Native)
			{
				UE_LOG(LogOpenUT2k4, Warning, TEXT("UE2Make: nothing native for %s"), *Args[5]);
				return;
			}
			const TSharedPtr<FJsonObject> Changes = MakeShared<FJsonObject>();
			for (int32 i = 7; i < Args.Num(); ++i)
			{
				FString Key, Value;
				Args[i].Split(TEXT("="), &Key, &Value);
				TArray<FString> Numbers;
				if (Value.ParseIntoArray(Numbers, TEXT(",")) > 1)
				{
					TArray<TSharedPtr<FJsonValue>> Vector;
					for (const FString& N : Numbers)
					{
						Vector.Add(MakeShared<FJsonValueNumber>(FCString::Atod(*N)));
					}
					Changes->SetArrayField(Key, Vector);
				}
				else if (Value == TEXT("True") || Value == TEXT("False"))
				{
					Changes->SetBoolField(Key, Value == TEXT("True"));
				}
				else if (Value.IsNumeric())
				{
					Changes->SetNumberField(Key, FCString::Atod(*Value));
				}
				else
				{
					Changes->SetStringField(Key, Value);
				}
			}
			Desc.Props = FArenaUE2Props::Merge(Desc.Props.Obj, Changes);
			Desc.Location = Location;
			Desc.Rotation = Transform.Rotator();
			Desc.DrawScale = float(Desc.Props.Num(TEXT("DrawScale"), 1.0));
			Desc.DrawScale3D = Desc.Props.Has(TEXT("DrawScale3D")) ? Desc.Props.Vec(TEXT("DrawScale3D")) : FVector::OneVector;
			if (const FString Skin = Desc.Props.Str(TEXT("Skin")); !Skin.IsEmpty())
			{
				Desc.Skins = { Skin };
			}
			const FTransform Place(Desc.Rotation, Location);
			if (AActor* Actor = World->SpawnActorDeferred<AActor>(Native, Place, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn))
			{
				Actor->Tags.Add(Tag);
				if (IArenaUE2Actor* Made = Cast<IArenaUE2Actor>(Actor))
				{
					Made->InitFromUE2(Desc);
				}
				Actor->FinishSpawning(Place, true);
			}
			return;
		}
		if (Args[0] == TEXT("monster"))
		{
			// <class of UT2004, "SkaarjPack.Krall">: without a will of its own
			for (int32 i = 0; i < int32(EArenaINVMonsterType::Count); ++i)
			{
				if (!Args[5].Equals(ArenaINV::GetMonsterDef(EArenaINVMonsterType(i)).UE2Class, ESearchCase::IgnoreCase))
				{
					continue;
				}
				if (AArenaINV_Monster* Monster = World->SpawnActorDeferred<AArenaINV_Monster>(AArenaINV_Monster::StaticClass(), Transform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn))
				{
					Monster->Tags.Add(Tag);
					Monster->AutoPossessAI = EAutoPossessAI::Disabled;
					Monster->InitMonster(EArenaINVMonsterType(i));
					Monster->FinishSpawning(Transform);
				}
			}
			return;
		}
		if (Args[0] == TEXT("light"))
		{
			TArray<FString> Values;
			Args[5].ParseIntoArray(Values, TEXT(","));
			AActor* Actor = World->SpawnActor<AActor>(Params);
			UArenaBakedLightSubsystem* Baked = UArenaBakedLightSubsystem::Get(World);
			if (Actor && Baked && Values.Num() >= 4)
			{
				USceneComponent* Place = NewObject<USceneComponent>(Actor);
				Actor->SetRootComponent(Place);
				Place->RegisterComponent();
				Actor->SetActorTransform(Transform);
				Actor->Tags.Add(Tag);
				FArenaUE2Light Light;
				Light.Type = FArenaUE2Light::EType::Steady;
				Light.Effect = FArenaUE2Light::ParseEffect(Args.Num() > 6 ? Args[6] : FString(TEXT("LE_None")));
				Light.Brightness = FCString::Atof(*Values[0]);
				Light.Radius = FCString::Atof(*Values[1]);
				Light.Hue = FCString::Atof(*Values[2]);
				Light.Saturation = FCString::Atof(*Values[3]);
				Baked->AddLight(Light, Location, Place);
			}
			return;
		}
		if (Args[0] == TEXT("mesh"))
		{
			const auto Arg = [&Args](int32 i, const TCHAR* Default) { return Args.IsValidIndex(i) && Args[i] != TEXT("-") ? Args[i] : FString(Default); };
			UStaticMesh* Mesh = ArenaRuntimeContent::LoadStaticMeshByObjectPath(Args[5]);
			if (USkeletalMesh* Skeletal = Mesh ? nullptr : ArenaRuntimeSkeletal::LoadSkeletalMeshByObjectPath(Args[5]))
			{
				if (AActor* Figure = World->SpawnActor<AActor>(Params))
				{
					USkeletalMeshComponent* Comp = NewObject<USkeletalMeshComponent>(Figure);
					Comp->SetSkeletalMeshAsset(Skeletal);
					Figure->SetRootComponent(Comp);
					Comp->RegisterComponent();
					Figure->SetActorTransform(Transform);
					Figure->SetActorScale3D(FVector(FCString::Atod(*Arg(6, TEXT("1")))));
					Figure->Tags.Add(Tag);
					TArray<FString> Names;
					Arg(7, TEXT("")).ParseIntoArray(Names, TEXT(","));
					for (int32 i = 0; i < Names.Num(); ++i)
					{
						if (UMaterialInterface* Material = Names[i] == TEXT("-") || Names[i] == TEXT("None") ? nullptr : ArenaRuntimeContent::LoadMaterialByObjectPath(Names[i]))
						{
							Comp->SetMaterial(i, Material);
						}
					}
					UArenaBakedLightSubsystem* Light = UArenaBakedLightSubsystem::Get(World);
					if (Light && Arg(8, TEXT("0")) == TEXT("unlit"))
					{
						Light->SetFullBright(Comp, EArenaSurfaceKind::Moving);
					}
				}
				return;
			}
			AStaticMeshActor* Actor = Mesh ? World->SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(), Transform, Params) : nullptr;
			if (!Actor)
			{
				return;
			}
			const TSharedRef<FJsonObject> Record = MakeShared<FJsonObject>(), Props = MakeShared<FJsonObject>();
			const bool bUnlit = Arg(8, TEXT("0")) == TEXT("unlit");
			TArray<FString> Names;
			Arg(7, TEXT("None")).ParseIntoArray(Names, TEXT(","));
			TArray<TSharedPtr<FJsonValue>> Skins;
			for (const FString& Name : Names)
			{
				Skins.Add(MakeShared<FJsonValueString>(Name == TEXT("-") ? FString(TEXT("None")) : Name));
			}
			Record->SetArrayField(TEXT("skins"), Skins);
			Record->SetBoolField(TEXT("unlit"), bUnlit);
			Record->SetNumberField(TEXT("ambient_glow"), bUnlit ? 0.0 : FCString::Atod(*Arg(8, TEXT("0"))));
			Props->SetBoolField(TEXT("bUnlit"), bUnlit);
			Props->SetBoolField(TEXT("bUseDynamicLights"), true);
			Props->SetNumberField(TEXT("UV2Mode"), FCString::Atod(*Arg(9, TEXT("0"))));
			Props->SetStringField(TEXT("UV2Texture"), Arg(10, TEXT("None")));
			Props->SetNumberField(TEXT("MaxLights"), FCString::Atod(*Arg(11, TEXT("4"))));
			Props->SetBoolField(TEXT("bLightingVisibility"), Arg(12, TEXT("1")) != TEXT("0"));
			Props->SetBoolField(TEXT("bDisableSorting"), Arg(13, TEXT("0")) != TEXT("0"));
			Record->SetObjectField(TEXT("properties"), Props);
			UStaticMeshComponent* Comp = Actor->GetStaticMeshComponent();
			Comp->SetMobility(EComponentMobility::Movable);
			Comp->SetStaticMesh(Mesh);
			TArray<FString> Scale;
			Arg(6, TEXT("1")).ParseIntoArray(Scale, TEXT(","));
			Actor->SetActorScale3D(FVector(FCString::Atod(*Scale[0]), FCString::Atod(*Scale[Scale.Num() > 2 ? 1 : 0]), FCString::Atod(*Scale[Scale.Num() > 2 ? 2 : 0])));
			Actor->Tags.Add(Tag);
			ArenaRuntimeContent::SetActorMaterials(*Comp, Record, Args[5]);
			if (UArenaBakedLightSubsystem* Light = UArenaBakedLightSubsystem::Get(World))
			{
				Light->LightActorMesh(Comp, Record, Args[5]);
			}
			return;
		}
		if (Args[0] == TEXT("turret"))
		{
			FArenaASTurretDesc Desc;
			if (!ArenaASTurret::DescribeFactory(FString(), Args[5], Desc))
			{
				UE_LOG(LogOpenUT2k4, Warning, TEXT("UE2Make: %s is no turret"), *Args[5]);
				return;
			}
			Desc.Team = Args.Num() > 6 ? FCString::Atoi(*Args[6]) : 0;
			if (AArenaAS_Turret* Turret = World->SpawnActorDeferred<AArenaAS_Turret>(AArenaAS_Turret::StaticClass(), Transform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn))
			{
				Turret->InitTurret(Desc);
				Turret->Tags.Add(Tag);
				Turret->FinishSpawning(Transform);
				Turret->SetOrders(nullptr, false);
			}
			return;
		}
		if (Args[0] == TEXT("vehicle"))
		{
			AArenaONS_Vehicle* Vehicle = World->SpawnActorDeferred<AArenaONS_Vehicle>(AArenaONS_Vehicle::StaticClass(), Transform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
			if (Vehicle)
			{
				Vehicle->InitVehicle(EArenaONS_VehicleType(FMath::Clamp(FCString::Atoi(*Args[5]), 0, int32(EArenaONS_VehicleType::Num) - 1)), 0, nullptr);
				Vehicle->Tags.Add(Tag);
				Vehicle->FinishSpawning(Transform);
				const bool bFree = Args.Last() == TEXT("free");
				if (bFree && Args.Num() < 8)
				{
					return;
				}
				// once it has settled on its springs; it stays there
				FTimerHandle Timer;
				World->GetTimerManager().SetTimer(Timer, FTimerDelegate::CreateWeakLambda(Vehicle, [Vehicle, Params, bFree, Place = Transform, bDriven = Args.Num() > 6]
				{
					UWorld* Here = Vehicle->GetWorld();
					AArenaCharacter* Driver = bDriven ? Here->SpawnActor<AArenaCharacter>(AArenaCharacter::StaticClass(), Vehicle->GetActorTransform(), Params) : nullptr;
					AAIController* Controller = Driver ? Here->SpawnActor<AAIController>(Params) : nullptr;
					if (Controller)
					{
						Driver->Tags.Add(Tag);
						Controller->Tags.Add(Tag);
						Controller->Possess(Driver);
						Vehicle->EnterSeat(Driver, 0);
					}
					if (bFree)
					{
						return;
					}
					Vehicle->SetActorTickEnabled(false);
					// (its mesh right there, as UE2 has it)
					const FTransform Frame = ArenaUE2Looks::VehicleFrameOf(*Vehicle), Wanted(Place.GetRotation(), Place.GetLocation());
					Vehicle->SetActorTransform(Vehicle->GetActorTransform().GetRelativeTransform(Frame) * Wanted, false, nullptr, ETeleportType::TeleportPhysics);
					if (UPrimitiveComponent* Root = Cast<UPrimitiveComponent>(Vehicle->GetRootComponent()))
					{
						Root->SetSimulatePhysics(false);
					}
					UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Make: vehicle at %s, %s"), *(Vehicle->GetActorLocation() / ArenaUE2World::Scale).ToString(), *Vehicle->GetActorRotation().ToString());
				}), 0.9f, false);
			}
			return;
		}
		AArenaCharacter* Pawn = World->SpawnActor<AArenaCharacter>(AArenaCharacter::StaticClass(), Transform, Params);
		if (!Pawn)
		{
			return;
		}
		Pawn->Tags.Add(Tag);
		// (a player model comes with a controller)
		if (AAIController* Controller = World->SpawnActor<AAIController>(Params))
		{
			Controller->Tags.Add(Tag);
			Controller->Possess(Pawn);
		}
		Pawn->GetCharacterMovement()->DisableMovement();
		if (UClass* Weapon = Args.Num() > 7 ? FindFirstObject<UClass>(*Args[7]) : nullptr; Weapon && Weapon->IsChildOf<AArenaWeapon>())
		{
			Pawn->GiveWeapon(Weapon);
			Pawn->SwitchToWeapon(Pawn->FindWeapon(Weapon));
		}
		// once its own model is there
		FTimerHandle Timer;
		World->GetTimerManager().SetTimer(Timer, FTimerDelegate::CreateWeakLambda(Pawn, [Pawn, Mesh = Args[5], Anim = Args.Num() > 6 ? Args[6] : FString()]
		{
			USkeletalMeshComponent* Body = Pawn->GetMesh();
			if (USkeletalMesh* Asset = ArenaRuntimeSkeletal::LoadSkeletalMesh(Mesh))
			{
				Body->EmptyOverrideMaterials();
				Body->SetSkeletalMeshAsset(Asset);
			}
			if (UAnimSequence* Sequence = ArenaRuntimeSkeletal::LoadAnimation(Anim))
			{
				Body->SetAnimationMode(EAnimationMode::AnimationSingleNode);
				Body->SetAnimation(Sequence);
				Body->SetPosition(0.f, false);
				Body->Stop();
			}
			Body->SetOwnerNoSee(false);
			Body->RefreshBoneTransforms();
			Pawn->SetOverlay(FString(), 0.f, true); // (the spawn protection)
			UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Make: root bone %s at %s from the actor"), *Body->GetBoneName(0).ToString(), *((Body->GetBoneLocation(Body->GetBoneName(0)) - Pawn->GetActorLocation()) / ArenaUE2World::Scale).ToString());
			UE_LOG(LogOpenUT2k4, Display, TEXT("UE2Make: %s at %s, body %s"), *GetNameSafe(Body->GetSkeletalMeshAsset()), *(Pawn->GetActorLocation() / ArenaUE2World::Scale).ToString(), *(Body->GetComponentLocation() / ArenaUE2World::Scale).ToString());
		}), 0.3f, false);
	}));

#endif
