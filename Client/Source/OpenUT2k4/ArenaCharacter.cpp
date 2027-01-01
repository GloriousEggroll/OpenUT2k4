#include "ArenaCharacter.h"
#include "Net/UE2ServerWorld.h"
#include "ArenaSounds.h"
#include "ArenaUserSettings.h"
#include "ArenaMatchStats.h"
#include "ArenaSPData.h"
#include "ArenaViewShake.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeSkeletal.h"
#include "OpenUT2k4.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaAssets.h"
#include "ArenaWeapon.h"
#include "ArenaWeaponHand.h"
#include "ArenaWeaponPrefs.h"
#include "ArenaFlag.h"
#include "ArenaCarryable.h"
#include "ArenaDroppedWeapon.h"
#include "ArenaGameMode.h"
#include "ArenaGameRules.h"
#include "ArenaGameState.h"
#include "ArenaLocalMessages.h"
#include "ArenaMessages.h"
#include "ArenaPlaceView.h"
#include "ArenaPlayerState.h"
#include "ArenaPlayerController.h"
#include "ArenaBotController.h"
#include "ArenaArt.h"
#include "ArenaCharacterAnim.h"
#include "ArenaCharacterMovement.h"
#include "ArenaEmitters.h"
#include "ArenaFX.h"
#include "ArenaPawnAnim.h"
#include "ArenaRagdoll.h"
#include "ArenaScriptEffects.h"
#include "ArenaScriptHUD.h"
#include "ArenaTranslocator.h"
#include "ArenaUE2Effects.h"
#include "ArenaUE2World.h"
#include "ArenaWeaponEffects.h"
#include "ArenaWeapons.h"
#include "ArenaWorldZones.h"
#include "Camera/CameraComponent.h"
#include "Camera/CameraTypes.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Texture.h"
#include "Kismet/GameplayStatics.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "HAL/IConsoleManager.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PhysicsVolume.h"
#include "GameFramework/WorldSettings.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Engine/DamageEvents.h"
#include "TimerManager.h"
#include "UScript/UScriptCore.h"

namespace ArenaCharacterArt
{
	/** xPawn.ShieldHitMat: what glows on a body while armour or the spawn protection takes hits. */
	static const TCHAR* const ShieldGlow = TEXT("XGameShaders.PlayerShaders.PlayerShieldSh");
	/** Deaths below this health gib instead of ragdolling / playing the death animation. */
	static TAutoConsoleVariable<float> CVarGibHealth(
		TEXT("arena.GibHealth"), -60.f,
		TEXT("Deaths at or below this health gib the body (default -60; a high value gibs every death, for testing)."),
		ECVF_Cheat);

	static TAutoConsoleVariable<int32> CVarRagdolls(
		TEXT("arena.Ragdolls"), 1,
		TEXT("1 = player models ragdoll on death (physics asset built from the skeleton, ArenaRagdoll), 0 = death animations."),
		ECVF_Default);
	static TAutoConsoleVariable<int32> CVarBehindView(
		TEXT("arena.BehindView"), 0,
		TEXT("Debug camera: 1 = third person behind the viewed pawn, 2 = in front of it (to check player models)."),
		ECVF_Cheat);
	static TAutoConsoleVariable<int32> CVarDebugArt(
		TEXT("arena.DebugArt"), 0,
		TEXT("Debug: log player model bone positions and third-person weapon placement."),
		ECVF_Cheat);
	static TAutoConsoleVariable<float> CVarCycleWeapons(
		TEXT("arena.DebugCycleWeapons"), 0.f,
		TEXT("Debug: if > 0, the local player gets every weapon and switches to the next one every N seconds, firing once in between."),
		ECVF_Cheat);
}

AArenaCharacter::AArenaCharacter(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer.SetDefaultSubobjectClass<UArenaCharacterMovement>(ACharacter::CharacterMovementComponentName))
{
	PrimaryActorTick.bCanEverTick = true;

	UCapsuleComponent* Capsule = GetCapsuleComponent();
	Capsule->InitCapsuleSize(ArenaTuning::CapsuleRadius, ArenaTuning::CapsuleHalfHeight);
	Capsule->SetCollisionResponseToChannel(ECC_Weapon, ECR_Block);
	Capsule->SetCollisionResponseToChannel(ECC_Projectile, ECR_Block);
	Capsule->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);

	bUseControllerRotationYaw = true;
	bUseControllerRotationPitch = false;
	bUseControllerRotationRoll = false;
	BaseEyeHeight = ArenaTuning::EyeHeight;
	CrouchedEyeHeight = ArenaTuning::CrouchedEyeHeight;
	JumpMaxCount = 2;
	JumpMaxHoldTime = 0.f;

	// UE2 movement parameters: see UArenaCharacterMovement's constructor.
	UCharacterMovementComponent* Move = GetCharacterMovement();
	Move->GetNavAgentPropertiesRef().bCanCrouch = true;
	Move->GetNavAgentPropertiesRef().bCanJump = true;
	Move->GetNavAgentPropertiesRef().bCanSwim = true;
	Move->SetCrouchedHalfHeight(ArenaTuning::CrouchedHalfHeight);

	// Player model (optional art, see SetupSkeletalBody). ACharacter keeps the mesh at this offset when crouching.
	GetMesh()->SetVisibility(false);
	GetMesh()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	GetMesh()->SetRelativeLocation(FVector(0.0, 0.0, GetBodyOffset(ArenaTuning::CapsuleHalfHeight) + EvenRise));
	GetMesh()->SetRelativeRotation(FRotator::ZeroRotator);

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(Capsule);
	Camera->SetRelativeLocation(FVector(0.f, 0.f, ArenaTuning::EyeHeight));
	Camera->bUsePawnControlRotation = true;
	Camera->SetFieldOfView(100.f);

	WeaponRoot = CreateDefaultSubobject<USceneComponent>(TEXT("WeaponRoot"));
	WeaponRoot->SetupAttachment(Camera);

	BodyRoot = CreateDefaultSubobject<USceneComponent>(TEXT("BodyRoot"));
	BodyRoot->SetupAttachment(Capsule);
	BodyRoot->SetRelativeLocation(FVector(0.f, 0.f, -ArenaTuning::CapsuleHalfHeight));

	AutoPossessAI = EAutoPossessAI::Disabled;
	AIControllerClass = AArenaBotController::StaticClass();
}

void AArenaCharacter::BeginPlay()
{
	Super::BeginPlay();
	SpawnTime = GetWorld()->GetTimeSeconds();
	SpawnLocation = GetActorLocation();
	// Subclasses with their own body (Invasion monsters) fill BodyParts before this: no player model for them.
	bAllowPlayerModel = BodyParts.Num() == 0 && !bCustomBody;
	BuildBody();
	UpdateTeamColors();
	// xPawn.PlayTeleportEffect: ShieldHitMat for as long as the protection lasts
	const AArenaGameMode* GM = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	if (GM && GM->GetRules() && !bCustomBody && !bNetProxy && !ArenaUE2World::IsUE2NetWorld(GetWorld()) && HasSpawnProtection())
	{
		SetOverlay(ArenaCharacterArt::ShieldGlow, GM->GetRules()->GetSpawnProtectionTime());
	}
}

void AArenaCharacter::PossessedBy(AController* NewController)
{
	Super::PossessedBy(NewController);
	SetupSkeletalBody();
	if (!bHasStarted)
	{
		bHasStarted = true;
		// GameInfo.RestartPlayer: PlayTeleportEffect(true, true), and with that by the protection. A server sends it
		if (bCustomBody || bNetProxy || ArenaUE2World::IsUE2NetWorld(GetWorld()))
		{
		}
		else if (HasSpawnProtection())
		{
			ShowArrival(true);
		}
		else
		{
			ShowDeparture(GetActorLocation());
		}
	}
	if (Weapons.Num() == 0 && ArmsItself())
	{
		GiveDefaultInventory();
	}
	UpdateTeamColors();

	// The local player doesn't see its own body (first person), others do.
	const bool bLocalPlayer = NewController && NewController->IsLocalPlayerController();
	for (UStaticMeshComponent* Part : BodyParts)
	{
		if (Part)
		{
			Part->SetOwnerNoSee(bLocalPlayer);
		}
	}
}

void AArenaCharacter::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (CarriedFlag)
	{
		CarriedFlag->Drop(GetController());
		CarriedFlag = nullptr;
	}
	if (CarriedObject)
	{
		CarriedObject->Drop(GetController());
		CarriedObject = nullptr;
	}
	ClearInventory();
	SetHum();
	Super::EndPlay(EndPlayReason);
}

bool AArenaCharacter::Use()
{
	if (bDead || !HasAuthority())
	{
		return false;
	}
	AArenaGameMode* GM = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	return GM && GM->PlayerUse(GetController());
}

int32 AArenaCharacter::GetTeam() const
{
	if (const AArenaPlayerState* PS = GetPlayerState<AArenaPlayerState>())
	{
		return PS->Team;
	}
	return ArenaTeam::None;
}

// ---------------------------------------------------------------------------
// Body
// ---------------------------------------------------------------------------

void AArenaCharacter::BuildBody()
{
	if (BodyParts.Num() > 0 || bCustomBody)
	{
		return;
	}

	struct FPart
	{
		UStaticMesh* Mesh;
		FVector Loc;
		FRotator Rot;
		FVector Scale;
		int32 Mat; // 0 = armour (team), 1 = dark suit, 2 = visor glow
	};

	// Original armoured-runner silhouette built from primitives; pivot at the feet.
	const FPart Parts[] = {
		{ ArenaAssets::Cylinder(), FVector(0, -14, 26), FRotator::ZeroRotator, FVector(0.2f, 0.2f, 0.52f), 1 },   // left shin
		{ ArenaAssets::Cylinder(), FVector(0, 14, 26), FRotator::ZeroRotator, FVector(0.2f, 0.2f, 0.52f), 1 },    // right shin
		{ ArenaAssets::Cube(), FVector(6, -14, 8), FRotator::ZeroRotator, FVector(0.34f, 0.2f, 0.16f), 0 },        // left boot
		{ ArenaAssets::Cube(), FVector(6, 14, 8), FRotator::ZeroRotator, FVector(0.34f, 0.2f, 0.16f), 0 },         // right boot
		{ ArenaAssets::Cylinder(), FVector(0, -14, 72), FRotator::ZeroRotator, FVector(0.24f, 0.24f, 0.42f), 0 },  // left thigh
		{ ArenaAssets::Cylinder(), FVector(0, 14, 72), FRotator::ZeroRotator, FVector(0.24f, 0.24f, 0.42f), 0 },   // right thigh
		{ ArenaAssets::Cube(), FVector(0, 0, 98), FRotator::ZeroRotator, FVector(0.3f, 0.48f, 0.18f), 1 },         // hips
		{ ArenaAssets::Cube(), FVector(0, 0, 128), FRotator::ZeroRotator, FVector(0.36f, 0.52f, 0.46f), 0 },       // torso
		{ ArenaAssets::Cube(), FVector(12, 0, 136), FRotator::ZeroRotator, FVector(0.14f, 0.34f, 0.22f), 2 },      // chest light
		{ ArenaAssets::Sphere(), FVector(0, -34, 150), FRotator::ZeroRotator, FVector(0.26f, 0.26f, 0.22f), 0 },   // left shoulder
		{ ArenaAssets::Sphere(), FVector(0, 34, 150), FRotator::ZeroRotator, FVector(0.26f, 0.26f, 0.22f), 0 },    // right shoulder
		{ ArenaAssets::Cylinder(), FVector(0, -38, 118), FRotator::ZeroRotator, FVector(0.15f, 0.15f, 0.5f), 1 },  // left arm
		{ ArenaAssets::Cylinder(), FVector(10, 38, 124), FRotator(-60, 0, 0), FVector(0.15f, 0.15f, 0.5f), 1 },    // right arm (aiming)
		{ ArenaAssets::Cube(), FVector(36, 34, 128), FRotator::ZeroRotator, FVector(0.5f, 0.1f, 0.12f), 1 },       // held weapon
		{ ArenaAssets::Cylinder(), FVector(0, 0, 160), FRotator::ZeroRotator, FVector(0.14f, 0.14f, 0.12f), 1 },   // neck
		{ ArenaAssets::Sphere(), FVector(0, 0, 176), FRotator::ZeroRotator, FVector(0.3f, 0.28f, 0.32f), 0 },      // helmet
		{ ArenaAssets::Cube(), FVector(12, 0, 178), FRotator::ZeroRotator, FVector(0.1f, 0.24f, 0.08f), 2 },       // visor
	};

	for (const FPart& P : Parts)
	{
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
		C->SetStaticMesh(P.Mesh);
		C->SetupAttachment(BodyRoot);
		C->SetRelativeLocation(P.Loc);
		C->SetRelativeRotation(P.Rot);
		C->SetRelativeScale3D(P.Scale);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCanEverAffectNavigation(false);
		C->SetOwnerNoSee(IsLocallyControlled() && IsPlayerControlled());
		// A pawn possessed before BeginPlay (the first player pawn) already shows its player model: keep the
		// procedural body hidden (it stays the gib / no-art fallback).
		C->SetHiddenInGame(bSkeletalBody);
		C->ComponentTags.Add(*FString::FromInt(P.Mat));
		C->RegisterComponent();
		BodyParts.Add(C);
	}
}

void AArenaCharacter::UpdateTeamColors()
{
	ApplyBodySkin();
	if (BodyParts.Num() == 0)
	{
		return;
	}

	FLinearColor Armour;
	const int32 Team = GetTeam();
	if (Team == ArenaTeam::Red || Team == ArenaTeam::Blue)
	{
		Armour = ArenaTeam::Color(Team) * 0.7f;
	}
	else
	{
		// Free-for-all: a stable per-player hue
		const APlayerState* PS = GetPlayerState();
		const int32 Id = PS ? PS->GetPlayerId() : GetUniqueID();
		const float Hue = float((Id * 47) % 360);
		Armour = FLinearColor::MakeFromHSV8(uint8(Hue / 360.f * 255.f), 170, 200);
	}
	Armour.A = 1.f;

	TeamMaterials.Reset();
	UMaterialInstanceDynamic* ArmourMat = ArenaAssets::MakeSurface(this, Armour, 0.35f, 0.6f);
	UMaterialInstanceDynamic* SuitMat = ArenaAssets::MakeSurface(this, FLinearColor(0.04f, 0.04f, 0.05f), 0.5f, 0.2f);
	UMaterialInstanceDynamic* GlowMat = ArenaAssets::MakeSurface(this, Armour, 0.2f, 0.f, Armour * 6.f);
	TeamMaterials.Add(ArmourMat);
	TeamMaterials.Add(SuitMat);
	TeamMaterials.Add(GlowMat);

	for (UStaticMeshComponent* Part : BodyParts)
	{
		if (!Part)
		{
			continue;
		}
		const int32 MatIndex = Part->ComponentTags.Num() > 0 ? FCString::Atoi(*Part->ComponentTags[0].ToString()) : 0;
		Part->SetMaterial(0, TeamMaterials[FMath::Clamp(MatIndex, 0, 2)]);
	}
}

// ---------------------------------------------------------------------------
// Tick
// ---------------------------------------------------------------------------

void AArenaCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	TickArtDebug(DeltaSeconds);
	UpdateRise();
	TickViewUE2(DeltaSeconds);
	UpdateOverlay();
	if (!bDead && GetWeaponInHands() != ShownWeapon.Get())
	{
		UpdateThirdPersonWeapon();
		if (UArenaScriptEffects* Effects = BodyAnim && ShownWeapon.IsValid() ? UArenaScriptEffects::Get(this) : nullptr)
		{
			Effects->RunPawn(*this, TEXT("SetAnimAction"), [](FUSParms& Parms) { Parms.Name(TEXT("Weapon_Switch")); });
		}
	}
	if (bShootsOn && !(CurrentWeapon && (CurrentWeapon->IsFiring(0) || CurrentWeapon->IsFiring(1))))
	{
		StopShooting();
	}
	if (!bTurnedOff && BodyAnim)
	{
		BodyAnim->Tick(*this, DeltaSeconds);
	}

	if (bDead)
	{
		TickDead(DeltaSeconds);
		return;
	}

	const float Now = GetWorld()->GetTimeSeconds();

	// Falling through the floor at a spawn point: a big drop close to the spawn's XY. Running off the edge of a
	// raised spawn platform (several metres sideways first) is normal and not reported.
	if (!bReportedSpawnFall && Now - SpawnTime < 4.f && GetActorLocation().Z < SpawnLocation.Z - 400.f &&
		FVector::DistSquared2D(GetActorLocation(), SpawnLocation) < FMath::Square(250.f))
	{
		ReportSpawnFall(TEXT("dropped 4 m below spawn point"));
	}

	if (ActiveCombo != EArenaCombo::None)
	{
		// XGame.Combo.Tick: AdrenalineCost (100) drains over Duration, twice as fast while carrying a flag / ball
		const float Drain = DeltaSeconds * (IsCarryingObjective() ? 2.f : 1.f) * ArenaTuning::MaxAdrenaline / GetComboDuration(ActiveCombo);
		Adrenaline = FMath::Max(0.f, Adrenaline - Drain);
		if (ActiveCombo == EArenaCombo::Booster)
		{
			// ComboDefensive.Timer every 0.9 s: +5 health up to 199, then +5 shield
			BoosterAccum += DeltaSeconds;
			while (BoosterAccum >= 0.9f)
			{
				BoosterAccum -= 0.9f;
				GiveHealth(5.f, ArenaTuning::SuperHealthMax);
				if (Health >= ArenaTuning::SuperHealthMax)
				{
					AddShieldStrengthUE2(5);
				}
			}
		}
		if (Adrenaline <= 0.f)
		{
			ActivateCombo(EArenaCombo::None);
		}
	}

	// Combo input (xPlayer.PlayerTick): a key more than 0.35 s after the last one starts a new sequence
	if (TapHistory.Num() > 0 && Now - LastTapHistoryTime > 0.35f)
	{
		TapHistory.Reset();
	}
}

// ---------------------------------------------------------------------------
// Vitals / pickups
// ---------------------------------------------------------------------------

bool AArenaCharacter::GiveHealth(float Amount, float MaxAmount)
{
	if (bDead || Health >= MaxAmount)
	{
		return false;
	}
	Health = FMath::Min(Health + Amount, MaxAmount);
	return true;
}

bool AArenaCharacter::AddShieldStrengthUE2(int32 ShieldAmount)
{
	if (bDead)
	{
		return false;
	}
	// xPawn.AddShieldStrength / CanUseShield: up to ShieldStrengthMax 150; a 50 shield pack only tops the small
	// shield up to 50 (and at least sets the shield to 50).
	const float OldShield = Shield;
	Shield = FMath::Max(0.f, FMath::FloorToFloat(Shield));
	float Add = 0.f;
	if (Shield < ArenaTuning::MaxShield)
	{
		const float Amount = ShieldAmount == 50 ? 50.f - SmallShield : float(ShieldAmount);
		Add = FMath::Min(ArenaTuning::MaxShield, Shield + Amount) - Shield;
	}
	Shield += Add;
	if (ShieldAmount == 50)
	{
		SmallShield = 50.f;
		Shield = FMath::Max(Shield, 50.f);
	}
	return Shield != OldShield;
}

float AArenaCharacter::ShieldAbsorbUE2(float Damage)
{
	// xPawn.ShieldAbsorb: shield above 100 takes everything, the big shield part (above the small shield) 75%,
	// the small shield 50%.
	if (Shield <= 0.f)
	{
		return Damage;
	}
	SetOverlay(ArenaCharacterArt::ShieldGlow, 1.f);
	ArenaSounds::Play(GetWorld(), ArenaRuntimeContent::LoadSoundByObjectPath(TEXT("WeaponSounds.ArmorHit")), GetActorLocation(), 0.6f, 400.f, 1.f, false,
		{ this, ArenaSounds::ESlot::Pain });
	float Remaining = 0.f;
	if (Shield > 100.f)
	{
		const float Interval = Shield - 100.f;
		if (Interval >= Damage)
		{
			Shield -= Damage;
			return 0.f;
		}
		Shield = 100.f;
		Damage -= Interval;
	}
	if (Shield > SmallShield)
	{
		const float Interval = Shield - SmallShield;
		if (Interval >= 0.75f * Damage)
		{
			Shield -= 0.75f * Damage;
			if (Shield < SmallShield)
			{
				SmallShield = Shield;
			}
			return FMath::FloorToFloat(0.25f * Damage);
		}
		Shield = SmallShield;
		Damage -= Interval;
		Remaining = 0.33f * Interval;
		if (Remaining <= Damage)
		{
			return FMath::FloorToFloat(Damage);
		}
		Damage -= Remaining;
	}
	if (Shield >= 0.5f * Damage)
	{
		Shield -= 0.5f * Damage;
		SmallShield = Shield;
		return FMath::FloorToFloat(Remaining + 0.5f * Damage);
	}
	Damage -= Shield;
	Shield = 0.f;
	SmallShield = 0.f;
	return FMath::FloorToFloat(Damage + Remaining);
}

bool AArenaCharacter::GiveShield(float Amount, float MaxAmount)
{
	if (bDead || Shield >= MaxAmount)
	{
		return false;
	}
	Shield = FMath::Min(Shield + Amount, MaxAmount);
	return true;
}

void AArenaCharacter::AwardAdrenaline(float Amount)
{
	// Controller.AwardAdrenaline: Adrenaline = clamp(Adrenaline + Amount, 0, AdrenalineMax), also during a combo
	const AArenaGameMode* const Mode = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	if (bDead || !bAdrenalineEnabled || (Mode && Mode->GetRules() && !Mode->GetRules()->HasAdrenaline()))
	{
		return;
	}
	if (ActiveCombo != EArenaCombo::None || Amount < 0.f)
	{
		Adrenaline = FMath::Clamp(Adrenaline + Amount, 0.f, ArenaTuning::MaxAdrenaline);
		return;
	}
	GiveAdrenaline(Amount);
}

void AArenaCharacter::AwardAdrenaline(const AController* To, float Amount)
{
	AArenaCharacter* Body = To ? Cast<AArenaCharacter>(To->GetPawn()) : nullptr;
	if (To && !Body)
	{
		for (TActorIterator<AArenaCharacter> It(To->GetWorld()); It && !Body; ++It)
		{
			Body = It->RemoteController.Get() == To ? *It : nullptr;
		}
	}
	if (Body && !Body->bDead)
	{
		Body->AwardAdrenaline(Amount);
	}
	else if (AArenaPlayerState* const Info = To ? To->GetPlayerState<AArenaPlayerState>() : nullptr)
	{
		Info->KeptAdrenaline = FMath::Clamp(Info->KeptAdrenaline + Amount, 0.f, ArenaTuning::MaxAdrenaline);
	}
}

bool AArenaCharacter::GiveAdrenaline(float Amount)
{
	if (bDead || !bAdrenalineEnabled || Adrenaline >= ArenaTuning::MaxAdrenaline || ActiveCombo != EArenaCombo::None)
	{
		return false;
	}
	const bool bWasFull = Adrenaline >= ArenaTuning::MaxAdrenaline;
	Adrenaline = FMath::Min(Adrenaline + Amount, ArenaTuning::MaxAdrenaline);
	if (!bWasFull && Adrenaline >= ArenaTuning::MaxAdrenaline)
	{
		if (AArenaPlayerController* PC = Cast<AArenaPlayerController>(GetController()))
		{
			PC->AddCenterMessage(TEXT("Adrenaline full - combo ready"), FLinearColor(0.4f, 1.f, 0.3f), 2.f);
		}
		// (UnrealPlayer.AwardAdrenaline)
		using ArenaMessages::FValue;
		ArenaMessages::Call(GetWorld(), ArenaMessages::FTo::One(GetController()), TEXT("ClientDelayedAnnouncementNamed"), { FValue::Name(TEXT("Adrenalin")), FValue::Byte(15) });
	}
	return true;
}

void AArenaCharacter::GiveDoubleDamage(float Duration)
{
	// xPawn.EnableUDamage: UDamageTime = max(UDamageTime, now + 30) (a second pack restarts it, doesn't add)
	DoubleDamageEndTime = FMath::Max(DoubleDamageEndTime, GetWorld()->GetTimeSeconds() + Duration);
}

void AArenaCharacter::SetDoubleDamage(float Seconds)
{
	DoubleDamageEndTime = GetWorld()->GetTimeSeconds() + Seconds;
}

bool AArenaCharacter::HasDoubleDamage() const
{
	return GetWorld() && GetWorld()->GetTimeSeconds() < DoubleDamageEndTime;
}

float AArenaCharacter::GetDoubleDamageRemaining() const
{
	return GetWorld() ? FMath::Max(0.f, DoubleDamageEndTime - GetWorld()->GetTimeSeconds()) : 0.f;
}

float AArenaCharacter::GetDamageScale() const
{
	return HasDoubleDamage() ? 2.f : 1.f;
}

float AArenaCharacter::GetRefireScale() const
{
	// WeaponFire.StartBerserk: FireRate x 0.75
	return SuperBerserk > 1.f ? 1.f / SuperBerserk : IsBerserk() ? 0.75f : 1.f;
}

bool AArenaCharacter::IsBerserk() const
{
	return SuperBerserk <= 1.f && (ArenaUE2World::IsUE2NetWorld(GetWorld()) ? bNetBerserk : bMutated || ActiveCombo == EArenaCombo::Berserk);
}

bool AArenaCharacter::IsInvisible() const
{
	return !bDead && (ArenaUE2World::IsUE2NetWorld(GetWorld()) ? bNetInvisible : bMutated || ActiveCombo == EArenaCombo::Invisible);
}

void AArenaCharacter::SetMutated(bool bNow)
{
	if (bNow == bMutated)
	{
		return;
	}
	bMutated = bNow;
	bAdrenalineEnabled = !bNow;
	if (bNow)
	{
		Adrenaline = FMath::Min(Adrenaline, ArenaTuning::MaxAdrenaline - 1.f);
	}
	UpdateMovementForCombo();
}

void AArenaCharacter::UpdateInvisible()
{
	USkeletalMeshComponent* const Body = bSkeletalBody || bCustomBody ? GetMesh() : nullptr;
	UMaterialInterface* Skin = nullptr;
	if (Body && (IsInvisible() || SeenSkins.Num() > 0))
	{
		const FString Path = ArenaSP::GetStockValue(GlowsAsMutant() ? TEXT("BonusPack.xMutantPawn") : TEXT("XGame.xPawn"), TEXT("InvisMaterial"));
		Skin = Path.IsEmpty() ? nullptr : ArenaRuntimeContent::LoadMaterialByObjectPath(Path);
	}
	if (Skin && IsInvisible())
	{
		// (another skin may come while he is)
		SeenSkins.SetNum(FMath::Max(SeenSkins.Num(), Body->GetNumMaterials()));
		for (int32 i = 0; i < Body->GetNumMaterials(); ++i)
		{
			if (UMaterialInterface* const Its = Body->GetMaterial(i); Its != Skin)
			{
				if (Its != InvisibleSkin)
				{
					SeenSkins[i] = Its;
				}
				Body->SetMaterial(i, Skin);
			}
		}
		InvisibleSkin = Skin;
	}
	else if (SeenSkins.Num() > 0)
	{
		for (int32 i = 0; Body && i < SeenSkins.Num() && i < Body->GetNumMaterials(); ++i)
		{
			if (Body->GetMaterial(i) == InvisibleSkin)
			{
				Body->SetMaterial(i, SeenSkins[i]);
			}
		}
		SeenSkins.Reset();
		InvisibleSkin = nullptr;
	}
}

void AArenaCharacter::UpdateMutantGlow()
{
	USkeletalMeshComponent* const Body = bSkeletalBody || bCustomBody ? GetMesh() : nullptr;
	AArenaEmitter* Glow = MutantGlow.Get();
	if (!Body || bDead || !GlowsAsMutant())
	{
		if (Glow)
		{
			Glow->SetSkeleton(0, nullptr);
			Glow->Kill();
			MutantGlow = nullptr;
		}
		return;
	}
	// (xMutantPawn.TickFX)
	const FVector Place = GetPlace() - FVector(0.0, 0.0, 49.0 * ArenaUE2World::Scale);
	const FRotator Turn(0.0, GetActorRotation().Yaw - 90.0, 0.0);
	if (!Glow)
	{
		Glow = ArenaUE2Effects::SpawnEmitter(GetWorld(), TEXT("BonusPack.MutantGlow"), Place, Turn, 0.f);
		MutantGlow = Glow;
	}
	if (Glow)
	{
		Glow->SetActorLocationAndRotation(Place, Turn);
		Glow->SetSkeleton(0, Body);
		Glow->SetActorHiddenInGame(IsHidden() || IsViewedInFirstPerson()); // (bOwnerNoSee)
	}
}

void AArenaCharacter::ShowArrival(bool bStarts)
{
	UArenaScriptEffects::FActor Effect;
	Effect.Class = ArenaSP::GetStockValue(TEXT("XGame.xPawn"), TEXT("TransEffects"), GetTeam() > 0 ? 1 : 0);
	Effect.Location = GetActorLocation() + FVector(0.0, 0.0, 0.75 * GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
	Effect.Instigator = bStarts ? nullptr : this;
	Effect.bFromServer = true; // (its PostBeginPlay would look for its owner)
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this);
	if (!(Effects && Effects->Spawn(Effect)))
	{
		AArenaTransEffect::Spawn(GetWorld(), Effect.Location, GetTeam(), false);
		ArenaAssets::PlaySoundAt(this, TEXT("S_Respawn"), GetActorLocation(), 0.6f);
	}
}

void AArenaCharacter::ThrowOut()
{
	constexpr float EjectMomentum = 1000.f * float(ArenaUE2World::Scale);
	const float Way = FMath::FRandRange(0.f, UE_TWO_PI);
	LaunchCharacter(FVector(0.2f * FMath::Cos(Way), 0.2f * FMath::Sin(Way), 1.f) * EjectMomentum, true, true);
	SpawnTime = GetWorld()->GetTimeSeconds();
	bFiredSinceSpawn = false;
	ShowArrival(false);
}

void AArenaCharacter::ShowDeparture(const FVector& Before)
{
	const FString Class = ArenaSP::GetStockValue(TEXT("XGame.xPawn"), TEXT("TransOutEffect"), GetTeam() > 0 ? 1 : 0);
	if (!UArenaScriptEffects::SpawnAt(this, Class, Before, (GetActorLocation() - Before).Rotation(), this))
	{
		AArenaTransEffect::Spawn(GetWorld(), Before, GetTeam(), true);
	}
}

bool AArenaCharacter::HasSpawnProtection() const
{
	const AArenaGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AArenaGameMode>() : nullptr;
	const float Protection = GM && GM->GetRules() ? GM->GetRules()->GetSpawnProtectionTime() : ArenaTuning::SpawnProtectionTime;
	return !bFiredSinceSpawn && GetWorld() && GetWorld()->GetTimeSeconds() - SpawnTime < Protection;
}

// ---------------------------------------------------------------------------
// Weapons
// ---------------------------------------------------------------------------

void AArenaCharacter::GiveDefaultInventory()
{
	AArenaGameMode* GM = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	if (!GM)
	{
		return;
	}
	TArray<TSubclassOf<AArenaWeapon>> Defaults;
	GM->GetDefaultInventory(GetController(), Defaults);
	for (const TSubclassOf<AArenaWeapon>& WeaponClass : Defaults)
	{
		GiveWeapon(WeaponClass);
	}
	SwitchToBestWeapon();
}

AArenaWeapon* AArenaCharacter::FindWeapon(TSubclassOf<AArenaWeapon> WeaponClass) const
{
	for (AArenaWeapon* W : Weapons)
	{
		if (W && W->GetClass() == WeaponClass)
		{
			return W;
		}
	}
	return nullptr;
}

bool AArenaCharacter::GiveWeapon(TSubclassOf<AArenaWeapon> WeaponClass)
{
	if (bDead || !WeaponClass)
	{
		return false;
	}

	if (AArenaWeapon* Existing = FindWeapon(WeaponClass))
	{
		if (Existing->bInfiniteAmmo || Existing->Ammo >= Existing->MaxAmmo)
		{
			return false;
		}
		Existing->AddAmmo(Existing->AmmoPickupAmount);
		return true;
	}

	FActorSpawnParameters Params;
	Params.Owner = this;
	Params.Instigator = this;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AArenaWeapon* NewWeapon = GetWorld()->SpawnActor<AArenaWeapon>(WeaponClass, GetActorTransform(), Params);
	if (!NewWeapon)
	{
		return false;
	}
	Weapons.Add(NewWeapon);
	NewWeapon->GiveTo(this);

	if (int32* Pending = PendingAmmo.Find(WeaponClass.Get()))
	{
		NewWeapon->AddAmmo(*Pending);
		PendingAmmo.Remove(WeaponClass.Get());
	}

	// (Pawn.AddInventory: of those in the same group the better one comes first)
	Weapons.StableSort([this](const AArenaWeapon& A, const AArenaWeapon& B) { return A.Slot != B.Slot ? A.Slot < B.Slot : RateWeapon(A) > RateWeapon(B); });

	// Auto-switch to a better weapon unless we're holding fire
	const bool bHoldingFire = CurrentWeapon && (CurrentWeapon->IsFiring(0) || CurrentWeapon->IsFiring(1));
	if (!CurrentWeapon || (!bHoldingFire && RateWeapon(*NewWeapon) > RateWeapon(*CurrentWeapon)))
	{
		SwitchToWeapon(NewWeapon);
	}
	return true;
}

bool AArenaCharacter::GiveAmmo(TSubclassOf<AArenaWeapon> WeaponClass, int32 Amount)
{
	if (bDead || !WeaponClass)
	{
		return false;
	}
	if (AArenaWeapon* Existing = FindWeapon(WeaponClass))
	{
		if (Existing->bInfiniteAmmo || Existing->Ammo >= Existing->MaxAmmo)
		{
			return false;
		}
		const bool bWasEmpty = !Existing->HasAmmo();
		Existing->AddAmmo(Amount);
		if (bWasEmpty && CurrentWeapon && RateWeapon(*Existing) > RateWeapon(*CurrentWeapon))
		{
			SwitchToWeapon(Existing);
		}
		return true;
	}

	const AArenaWeapon* CDO = WeaponClass->GetDefaultObject<AArenaWeapon>();
	int32& Pending = PendingAmmo.FindOrAdd(WeaponClass.Get());
	if (Pending >= CDO->MaxAmmo)
	{
		return false;
	}
	Pending = FMath::Min(Pending + Amount, CDO->MaxAmmo);
	return true;
}

void AArenaCharacter::SwitchToWeapon(AArenaWeapon* Weapon)
{
	if (!Weapon || Weapon == CurrentWeapon || bDead)
	{
		return;
	}
	float PutDown = 0.f;
	if (CurrentWeapon)
	{
		PutDown = CurrentWeapon->GetTimeToPutDown();
		CurrentWeapon->Unequip();
	}
	CurrentWeapon = Weapon;
	// UE2: the old weapon's PutDownTime, then the new one's BringUpTime before it can fire
	CurrentWeapon->EquipDelay = PutDown;
	CurrentWeapon->Equip();
	for (uint8 Button = 0; Button < 2; ++Button)
	{
		if (bFireButton[Button])
		{
			StartFire(GetFireMode(Button)); // (as soon as it is up)
		}
	}
	if (IsPlayerControlled() && !CurrentWeapon->HasSelectSound())
	{
		ArenaAssets::PlaySoundAt(this, TEXT("S_WeaponSwitch"), GetActorLocation(), 0.5f);
	}
}

const AArenaWeapon* AArenaCharacter::GetWeaponInHands() const
{
	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	for (const AArenaWeapon* W : Weapons)
	{
		if (W && W != CurrentWeapon && W->GetPutDownEndTime() > Now)
		{
			return W;
		}
	}
	return CurrentWeapon;
}

void AArenaCharacter::SwitchToSlot(int32 Slot)
{
	// UE2 InventoryGroup: several weapons can share a group (rail / marksman rifle 9, rockets / seeker 8, ...); pressing
	// the key again cycles through them (Pawn.NextWeapon within the group)
	TArray<AArenaWeapon*> InSlot;
	for (AArenaWeapon* W : Weapons)
	{
		if (W && W->Slot == Slot && W->HasAmmo())
		{
			InSlot.Add(W);
		}
	}
	if (InSlot.Num() == 0)
	{
		return;
	}
	const int32 Cur = InSlot.IndexOfByKey(CurrentWeapon);
	SwitchToWeapon(InSlot[Cur == INDEX_NONE ? 0 : (Cur + 1) % InSlot.Num()]);
}

void AArenaCharacter::NextWeapon()
{
	if (Weapons.Num() < 2)
	{
		return;
	}
	const int32 Start = FMath::Max(0, Weapons.IndexOfByKey(CurrentWeapon));
	for (int32 i = 1; i < Weapons.Num(); ++i)
	{
		AArenaWeapon* W = Weapons[(Start + i) % Weapons.Num()];
		if (W && W->HasAmmo())
		{
			SwitchToWeapon(W);
			return;
		}
	}
}

void AArenaCharacter::PrevWeapon()
{
	if (Weapons.Num() < 2)
	{
		return;
	}
	const int32 Start = FMath::Max(0, Weapons.IndexOfByKey(CurrentWeapon));
	for (int32 i = 1; i < Weapons.Num(); ++i)
	{
		AArenaWeapon* W = Weapons[(Start - i + Weapons.Num()) % Weapons.Num()];
		if (W && W->HasAmmo())
		{
			SwitchToWeapon(W);
			return;
		}
	}
}

void AArenaCharacter::SwitchToBestWeapon()
{
	AArenaWeapon* Best = nullptr;
	for (AArenaWeapon* W : Weapons)
	{
		if (W && W->HasAmmo() && (!Best || RateWeapon(*W) > RateWeapon(*Best)))
		{
			Best = W;
		}
	}
	if (Best)
	{
		SwitchToWeapon(Best);
	}
}

bool AArenaCharacter::RemoveWeapon(AArenaWeapon* Weapon)
{
	if (!Weapon || Weapons.Remove(Weapon) == 0)
	{
		return false;
	}
	if (CurrentWeapon == Weapon)
	{
		Weapon->Unequip();
		CurrentWeapon = nullptr;
		if (!bDead)
		{
			SwitchToBestWeapon();
		}
		UpdateThirdPersonWeapon();
	}
	return true;
}

bool AArenaCharacter::ThrowWeapon()
{
	const AArenaGameMode* const GM = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	return !bDead && !bNetProxy && GM && CurrentWeapon && CurrentWeapon->CanBeThrown()
		&& !ArenaMessages::GetGameValue(GetWorld(), TEXT("bAllowWeaponThrowing")).Equals(TEXT("False"), ESearchCase::IgnoreCase) && TossWeapon(250.0);
}

bool AArenaCharacter::TossWeapon(double Lift)
{
	AArenaWeapon* const Weapon = CurrentWeapon;
	if (AWeap_GooLauncher* const Bio = Cast<AWeap_GooLauncher>(Weapon))
	{
		Bio->Ammo = FMath::Max(Bio->Ammo, 1); // (BioRifle.DropFrom)
	}
	if (!Weapon || !Weapon->CanBeDropped())
	{
		return false;
	}
	const FVector Look = GetViewRotation().Vector();
	const FVector Toss = Look * ((GetVelocity() | Look) + 500.0 * ArenaUE2World::Scale) + FVector(0.0, 0.0, Lift * ArenaUE2World::Scale);
	const FRotationMatrix Axes(FRotator(0.0, GetActorRotation().Yaw, 0.0));
	const double Radius = GetCapsuleComponent()->GetScaledCapsuleRadius();
	const FVector From = GetActorLocation() + Axes.GetUnitAxis(EAxis::X) * (0.8 * Radius) - Axes.GetUnitAxis(EAxis::Y) * (0.5 * Radius);
	if (!AArenaDroppedWeapon::Drop(*Weapon, From, Toss))
	{
		return false;
	}
	UE2ServerHooks::WeaponThrown(*this, *Weapon);
	StopFire(0);
	StopFire(1);
	RemoveWeapon(Weapon);
	Weapon->Destroy();
	return true;
}

void AArenaCharacter::PlayTaunt(FName Gesture)
{
	TauntShown = Gesture;
	++NumTaunts;
	if (UArenaScriptEffects* const Effects = BodyAnim ? UArenaScriptEffects::Get(this) : nullptr)
	{
		Effects->RunPawn(*this, TEXT("SetAnimAction"), [Gesture](FUSParms& Parms) { Parms.Name(Gesture); });
	}
}

void AArenaCharacter::DropCarried()
{
	if (CarriedFlag)
	{
		CarriedFlag->Drop(GetController());
	}
	else if (CarriedObject)
	{
		CarriedObject->Drop(GetController());
	}
}

void AArenaCharacter::StartFire(uint8 Mode)
{
	if (bDead || !CurrentWeapon)
	{
		return;
	}
	const AArenaGameState* GS = GetWorld()->GetGameState<AArenaGameState>();
	if (GS && !GS->IsPlaying())
	{
		return;
	}
	if (Overlay.IsOn() && HasSpawnProtection())
	{
		SetOverlay(FString(), 0.f, true); // (xPawn.DeactivateSpawnProtection)
	}
	bFiredSinceSpawn = true;
	CurrentWeapon->StartFire(Mode);
}

void AArenaCharacter::StopFire(uint8 Mode)
{
	if (CurrentWeapon)
	{
		CurrentWeapon->StopFire(Mode);
	}
}

void AArenaCharacter::UnPossessed()
{
	// (whoever leaves for a vehicle lets go of the buttons)
	bFireButton[0] = bFireButton[1] = false;
	Super::UnPossessed();
}

uint8 AArenaCharacter::GetFireMode(uint8 Button) const
{
	return CurrentWeapon && ArenaWeaponPrefs::SwapsFire(ArenaWeaponHand::UE2WeaponClass(CurrentWeapon->GetClass())) ? 1 - Button : Button;
}

void AArenaCharacter::PressFire(uint8 Button)
{
	bFireButton[Button] = true;
	StartFire(GetFireMode(Button));
}

void AArenaCharacter::ReleaseFire(uint8 Button)
{
	bFireButton[Button] = false;
	StopFire(GetFireMode(Button));
	if (!bFireButton[1 - Button])
	{
		StopFire(1 - GetFireMode(Button)); // (swapped since it was pressed)
	}
}

float AArenaCharacter::RateWeapon(const AArenaWeapon& Weapon) const
{
	const int32 Chosen = IsPlayerControlled() ? ArenaWeaponPrefs::GetPriority(ArenaWeaponHand::UE2WeaponClass(Weapon.GetClass())) : -1;
	return Chosen >= 0 ? float(Chosen) : Weapon.Priority;
}

void AArenaCharacter::ClearInventory()
{
	for (AArenaWeapon* W : Weapons)
	{
		if (W)
		{
			W->StopAllFire();
			W->Destroy();
		}
	}
	Weapons.Reset();
	CurrentWeapon = nullptr;
	UpdateThirdPersonWeapon();
}

// ---------------------------------------------------------------------------
// Movement: UT2004 rules (XGame.xPawn, UnrealGame.UnrealPlayer, Engine.Pawn / PlayerController / PlayerInput)
// ---------------------------------------------------------------------------

namespace ArenaMoveUE2
{
	/** UE2 EDoubleClickDir. */
	enum : uint8 { DClickNone = 0, DClickLeft = 1, DClickRight = 2, DClickForward = 3, DClickBack = 4, DClickActive = 5, DClickDone = 6 };

	uint8 FromDir(EArenaDir Dir)
	{
		switch (Dir)
		{
		case EArenaDir::Forward: return DClickForward;
		case EArenaDir::Back:    return DClickBack;
		case EArenaDir::Left:    return DClickLeft;
		default:                 return DClickRight;
		}
	}
}

UArenaCharacterMovement* AArenaCharacter::GetArenaMovement() const
{
	return Cast<UArenaCharacterMovement>(GetCharacterMovement());
}

void AArenaCharacter::OnDirectionTap(EArenaDir Dir)
{
	if (bDead)
	{
		return;
	}
	const float Now = GetWorld()->GetTimeSeconds();

	// Combo input when adrenaline is full
	if (Adrenaline >= ArenaTuning::MaxAdrenaline && ActiveCombo == EArenaCombo::None)
	{
		if (Now - LastTapHistoryTime > 0.35f)
		{
			TapHistory.Reset();
		}
		TapHistory.Add(Dir);
		LastTapHistoryTime = Now;
		if (TapHistory.Num() > 4)
		{
			TapHistory.RemoveAt(0);
		}
		if (TapHistory.Num() == 4)
		{
			using D = EArenaDir;
			auto Match = [this](D A, D B, D C, D E) { return TapHistory[0] == A && TapHistory[1] == B && TapHistory[2] == C && TapHistory[3] == E; };
			EArenaCombo Combo = EArenaCombo::None;
			if (Match(D::Forward, D::Forward, D::Forward, D::Forward)) Combo = EArenaCombo::Speed;
			else if (Match(D::Back, D::Back, D::Back, D::Back)) Combo = EArenaCombo::Booster;
			else if (Match(D::Right, D::Right, D::Left, D::Left)) Combo = EArenaCombo::Invisible;
			else if (Match(D::Forward, D::Forward, D::Back, D::Back)) Combo = EArenaCombo::Berserk;
			const AArenaGameMode* const Mode = GetWorld()->GetAuthGameMode<AArenaGameMode>();
			if (Combo != EArenaCombo::None && !(Mode && Mode->GetRules() && !Mode->GetRules()->AllowsCombo(Combo)))
			{
				TapHistory.Reset();
				ActivateCombo(Combo);
				// don't also dodge on this tap
				DoubleClickDir = DoubleClickDir == ArenaMoveUE2::DClickActive || DoubleClickDir == ArenaMoveUE2::DClickDone ? DoubleClickDir : ArenaMoveUE2::DClickNone;
				PendingTapEdges = 0;
				return;
			}
		}
	}

	// UE2 PlayerInput bEdge<Dir>: evaluated by CheckForDoubleClickMove before the next physics step.
	PendingTapEdges |= uint8(1u << ArenaMoveUE2::FromDir(Dir));
}

void AArenaCharacter::OnDodgeKey()
{
	if (!bDead)
	{
		bDodgeKeyPending = true;
	}
}

uint8 AArenaCharacter::CheckForDoubleClickMove(float DeltaTime)
{
	using namespace ArenaMoveUE2;
	const UArenaUserSettings* LocalSettings = IsLocallyControlled() && IsPlayerControlled() ? UArenaUserSettings::Get() : nullptr;
	const uint8 Edges = LocalSettings && !LocalSettings->bDoubleTapDodge ? 0 : PendingTapEdges;
	PendingTapEdges = 0;
	const bool bDodgeKey = bDodgeKeyPending;
	bDodgeKeyPending = false;

	uint8 Move = DoubleClickDir == DClickActive ? DClickActive : DClickNone;
	const UCharacterMovementComponent* CM = GetCharacterMovement();
	const float DoubleClickTime = LocalSettings
		? FMath::Clamp(LocalSettings->DodgeTapTime, UArenaUserSettings::MinDodgeTapTime, UArenaUserSettings::MaxDodgeTapTime)
		: ArenaTuning::DoubleTapTime;

	if (DoubleClickDir == DClickActive)
	{
		if (CM && CM->IsMovingOnGround())
		{
			DoubleClickTimer = 0.f;
			DoubleClickDir = DClickDone;
		}
	}
	else if (DoubleClickDir != DClickDone)
	{
		const uint8 OldDoubleClick = DoubleClickDir;
		DoubleClickDir = DClickNone;
		if (Edges & (1u << DClickForward))      DoubleClickDir = DClickForward;
		else if (Edges & (1u << DClickBack))    DoubleClickDir = DClickBack;
		else if (Edges & (1u << DClickLeft))    DoubleClickDir = DClickLeft;
		else if (Edges & (1u << DClickRight))   DoubleClickDir = DClickRight;

		if (DoubleClickDir == DClickNone)
		{
			DoubleClickDir = OldDoubleClick;
		}
		else if (DoubleClickDir != OldDoubleClick)
		{
			DoubleClickTimer = DoubleClickTime + 0.5f * DeltaTime;
		}
		else
		{
			Move = DoubleClickDir;
		}

		// Dodge key (no UT2004 equivalent): dodge now towards the held movement keys, same states as a double tap.
		if (bDodgeKey && Move == DClickNone)
		{
			const FVector Input = GetPendingMovementInputVector().IsNearlyZero() ? GetLastMovementInputVector() : GetPendingMovementInputVector();
			const FRotator Yaw(0.f, GetMovementYaw(), 0.f);
			const float F = FVector::DotProduct(Input, Yaw.Vector());
			const float R = FVector::DotProduct(Input, FRotationMatrix(Yaw).GetUnitAxis(EAxis::Y));
			uint8 Held = DClickNone;
			if (FMath::Abs(F) > UE_KINDA_SMALL_NUMBER || FMath::Abs(R) > UE_KINDA_SMALL_NUMBER)
			{
				Held = FMath::Abs(F) >= FMath::Abs(R) ? (F > 0.f ? DClickForward : DClickBack) : (R > 0.f ? DClickRight : DClickLeft);
			}
			if (Held != DClickNone)
			{
				DoubleClickDir = Held;
				DoubleClickTimer = DoubleClickTime;
				Move = Held;
			}
		}
	}

	if (DoubleClickDir == DClickDone)
	{
		DoubleClickTimer = FMath::Min(DoubleClickTimer - DeltaTime, 0.f);
		if (DoubleClickTimer < -ArenaTuning::DodgeCooldown)
		{
			DoubleClickDir = DClickNone;
			DoubleClickTimer = DoubleClickTime;
		}
	}
	else if (DoubleClickDir != DClickNone && DoubleClickDir != DClickActive)
	{
		DoubleClickTimer -= DeltaTime;
		if (DoubleClickTimer < 0.f)
		{
			DoubleClickDir = DClickNone;
			DoubleClickTimer = DoubleClickTime;
		}
	}
	return Move;
}

void AArenaCharacter::PreMovementUpdate(float DeltaTime)
{
	using namespace ArenaMoveUE2;
	UArenaCharacterMovement* CM = GetArenaMovement();
	if (bDead || !CM || !GetController())
	{
		PendingTapEdges = 0;
		bDodgeKeyPending = false;
		bPendingJump = false;
		return;
	}
	const bool bPlayer = IsPlayerControlled();
	CM->bUE2Walking = bPlayer && bWalkHeld;

	if (const FUE2StepInput* Replay = StepInputOverride)
	{
		// net play replay (UE2 MoveAutonomous with bUpdating): the saved move's inputs, no input processing
		CM->bUE2Walking = Replay->bRun;
		LastStepInput = *Replay;
		if (Replay->DoubleClickMove == DClickActive && CM->IsFalling())
		{
			DoubleClickDir = DClickActive;
		}
		else if (Replay->DoubleClickMove != DClickNone && Replay->DoubleClickMove < DClickActive)
		{
			static const EArenaDir ByDClick[5] = { EArenaDir::Forward, EArenaDir::Left, EArenaDir::Right, EArenaDir::Forward, EArenaDir::Back };
			if (Dodge(ByDClick[Replay->DoubleClickMove]))
			{
				DoubleClickDir = DClickActive;
			}
		}
		if (Replay->bDoubleJump)
		{
			DoDoubleJumpUE2();
		}
		else if (Replay->bPressedJump)
		{
			DoJumpUE2(true);
		}
		if (!CM->IsFalling())
		{
			if (Replay->bDuck && !bIsCrouched && !CM->bWantsToCrouch)
			{
				Crouch();
			}
			else if (!Replay->bDuck && (bIsCrouched || CM->bWantsToCrouch))
			{
				UnCrouch();
			}
		}
		return;
	}
	LastStepInput = FUE2StepInput();
	LastStepInput.bRun = bPlayer && bWalkHeld;
	LastStepInput.bDuck = bPlayer && bDuckHeld;

	if (bPlayer)
	{
		if (CM->IsSwimming())
		{
			// UE2 PlayerSwimming: no dodges; Jump / Duck are aUp +- (swim up / down).
			PendingTapEdges = 0;
			bDodgeKeyPending = false;
			bPendingJump = false;
			const float Up = (bJumpHeld ? 1.f : 0.f) - (bDuckHeld ? 1.f : 0.f);
			if (Up != 0.f)
			{
				AddMovementInput(FVector::UpVector, Up);
			}
			return;
		}

		// UE2 PlayerController.PlayerWalking.PlayerMove: CheckForDoubleClickMove(1.1 * DeltaTime / TimeDilation).
		const AWorldSettings* WS = GetWorld()->GetWorldSettings();
		const float Dilation = WS ? FMath::Max(WS->TimeDilation, 0.01f) : 1.f;
		const uint8 DoubleClickMove = CheckForDoubleClickMove(1.1f * DeltaTime / Dilation);
		LastStepInput.DoubleClickMove = DoubleClickMove;

		// UnrealPlayer.PlayerWalking.ProcessMove
		if (DoubleClickMove == DClickActive && CM->IsFalling())
		{
			DoubleClickDir = DClickActive;
		}
		else if (DoubleClickMove != DClickNone && DoubleClickMove < DClickActive)
		{
			static const EArenaDir ByDClick[5] = { EArenaDir::Forward, EArenaDir::Left, EArenaDir::Right, EArenaDir::Forward, EArenaDir::Back };
			if (Dodge(ByDClick[DoubleClickMove]))
			{
				DoubleClickDir = DClickActive;
			}
		}
	}

	// PlayerController.PlayerWalking.ProcessMove: jump, then crouch (only when not falling).
	if (bPendingJump)
	{
		bPendingJump = false;
		LastStepInput.bPressedJump = true;
		const int32 DoubleJumpsBefore = MoveRecord.DoubleJumps;
		DoJumpUE2();
		LastStepInput.bDoubleJump = MoveRecord.DoubleJumps != DoubleJumpsBefore;
	}
	if (bPlayer && !CM->IsFalling())
	{
		if (bDuckHeld)
		{
			if (!bIsCrouched && !CM->bWantsToCrouch)
			{
				Crouch();
			}
		}
		else if (bIsCrouched || CM->bWantsToCrouch)
		{
			UnCrouch();
		}
	}
}

void AArenaCharacter::Jump()
{
	if (bDead)
	{
		return;
	}
	bPendingJump = true;
	bJumpHeld = true;
}

void AArenaCharacter::StopJumping()
{
	bJumpHeld = false;
}

bool AArenaCharacter::CanDoubleJumpUE2() const
{
	const UCharacterMovementComponent* CM = GetCharacterMovement();
	return MultiJumpRemaining > 0 && CM && CM->IsFalling();
}

bool AArenaCharacter::DoDoubleJumpUE2()
{
	UCharacterMovementComponent* CM = GetCharacterMovement();
	if (bDead || !CM || bIsCrouched || CM->bWantsToCrouch)
	{
		return false;
	}
	if (!IsPlayerControlled())
	{
		MultiJumpRemaining -= 1;
	}
	CM->Velocity.Z = CM->JumpZVelocity + MultiJumpBoost;
	CM->SetMovementMode(MOVE_Falling);
	++JumpCurrentCount;
	RecordTakeoff();
	++MoveRecord.DoubleJumps;
	if (!StepInputOverride) // (what has been seen and heard already is only calculated once more)
	{
		if (UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this))
		{
			Effects->RunPawn(*this, TEXT("PlayDoubleJump"));
		}
		Cry(uint8(UArenaScriptEffects::ECry::DoubleJump), TEXT("S_Jump"));
	}
	return true;
}

bool AArenaCharacter::DoJumpUE2(bool bUpdating)
{
	UArenaCharacterMovement* CM = GetArenaMovement();
	if (bDead || !CM)
	{
		return false;
	}
	// xPawn.DoJump: the double jump needs |Velocity.Z| < 100 UU/s (near the apex of a jump or dodge).
	if (!bUpdating && CanDoubleJumpUE2() && FMath::Abs(CM->Velocity.Z) < ArenaTuning::DoubleJumpMaxVelZ && IsLocallyControlled())
	{
		DoDoubleJumpUE2();
		MultiJumpRemaining -= 1;
		return true;
	}
	// Pawn.DoJump (from the ground, or off a ladder)
	if (!bIsCrouched && !CM->bWantsToCrouch && (CM->IsMovingOnGround() || CM->IsOnLadder()))
	{
		CM->Velocity.Z = CM->bUE2Walking ? ArenaTuning::JumpZ : CM->JumpZVelocity;
		// A moving base (lift) adds its vertical speed.
		CM->Velocity.Z += CM->GetBaseVelocityUE2().Z;
		CM->SetMovementMode(MOVE_Falling);
		JumpCurrentCount = 1;
		RecordTakeoff();
		++MoveRecord.Jumps;
		if (!bUpdating)
		{
			Cry(uint8(UArenaScriptEffects::ECry::Jump), TEXT("S_Jump"));
		}
		return true;
	}
	return false;
}

bool AArenaCharacter::Dodge(EArenaDir DodgeDir)
{
	// xPawn.Dodge
	UCharacterMovementComponent* CM = GetCharacterMovement();
	if (bDead || !CM || bIsCrouched || CM->bWantsToCrouch || !(CM->IsMovingOnGround() || CM->IsFalling()))
	{
		return false;
	}
	const FRotator TurnRot(0.f, GetMovementYaw(), 0.f);
	const FVector X = TurnRot.Vector();
	const FVector Y = FRotationMatrix(TurnRot).GetUnitAxis(EAxis::Y);
	FVector Dir, Cross;
	switch (DodgeDir)
	{
	case EArenaDir::Forward: Dir = X;  Cross = Y; break;
	case EArenaDir::Back:    Dir = -X; Cross = Y; break;
	case EArenaDir::Left:    Dir = -Y; Cross = X; break;
	default:                 Dir = Y;  Cross = X; break;
	}
	const bool bWall = CM->IsFalling();
	if (bWall && (!bCanWallDodge || !HasWallDodgeSupport(Dir)))
	{
		return false;
	}
	if (!IsPlayerControlled())
	{
		Cross = FVector::ZeroVector;
	}
	return PerformDodgeUE2(Dir, Cross, bWall);
}

bool AArenaCharacter::DodgeWorld(const FVector& InWorldDir)
{
	UCharacterMovementComponent* CM = GetCharacterMovement();
	if (bDead || !CM || bIsCrouched || CM->bWantsToCrouch || !(CM->IsMovingOnGround() || CM->IsFalling()))
	{
		return false;
	}
	// AI dodges have no double-click state; keep them from chaining every frame.
	if (GetWorld()->GetTimeSeconds() - LastDodgeTime < ArenaTuning::DodgeCooldown)
	{
		return false;
	}
	const FVector Dir = InWorldDir.GetSafeNormal2D();
	if (Dir.IsNearlyZero())
	{
		return false;
	}
	const bool bWall = CM->IsFalling();
	if (bWall && (!bCanWallDodge || !HasWallDodgeSupport(Dir)))
	{
		return false;
	}
	return PerformDodgeUE2(Dir, FVector::ZeroVector, bWall);
}

bool AArenaCharacter::HasWallDodgeSupport(const FVector& Dir) const
{
	// xPawn.Dodge: Trace(TraceStart + Away * 32, TraceStart, extent 1) from the feet one collision radius out, on
	// the side away from the dodge; it must hit level geometry or a mover.
	const UCapsuleComponent* Cap = GetCapsuleComponent();
	const FVector Away = -Dir.GetSafeNormal2D();
	const FVector Start = GetActorLocation() - FVector(0.f, 0.f, Cap->GetScaledCapsuleHalfHeight()) + Away * Cap->GetScaledCapsuleRadius();
	const FVector End = Start + Away * ArenaTuning::WallDodgeTraceDist;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(ArenaWallDodge), false, this);
	FCollisionResponseParams RP(Cap->GetCollisionResponseToChannels());
	RP.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
	RP.CollisionResponse.SetResponse(ECC_Projectile, ECR_Ignore);
	RP.CollisionResponse.SetResponse(ECC_PhysicsBody, ECR_Ignore);
	FHitResult Hit;
	if (!GetWorld()->SweepSingleByChannel(Hit, Start, End, FQuat::Identity, Cap->GetCollisionObjectType(),
		FCollisionShape::MakeBox(FVector(2.f)), Q, RP))
	{
		return false;
	}
	return !Cast<APawn>(Hit.GetActor());
}

bool AArenaCharacter::PerformDodgeUE2(const FVector& Dir, const FVector& Cross, bool bWallDodge)
{
	UCharacterMovementComponent* CM = GetCharacterMovement();
	if (!CM)
	{
		return false;
	}
	FVector& Velocity = CM->Velocity;
	if (bWallDodge)
	{
		TakeFallingDamageUE2();
		if (bDead)
		{
			return false;
		}
		if (Velocity.Z < -DodgeSpeedZ * 0.5f)
		{
			Velocity.Z += DodgeSpeedZ * 0.5f;
		}
	}
	const float VelocityZ = Velocity.Z;
	// GroundSpeed: the pawn's current ground speed (speed combo / mutators included)
	Velocity = DodgeSpeedFactor * CM->MaxWalkSpeed * Dir + FVector::DotProduct(Velocity, Cross) * Cross;
	if (!bCanDodgeDoubleJump)
	{
		MultiJumpRemaining = 0;
	}
	// xPawn.PerformDodge tests the new (horizontal) velocity here, so without bCanBoostDodge the lift is always DodgeSpeedZ.
	if (bCanBoostDodge || Velocity.Z < -200.f)
	{
		Velocity.Z = VelocityZ + DodgeSpeedZ;
	}
	else
	{
		Velocity.Z = DodgeSpeedZ;
	}
	CM->SetMovementMode(MOVE_Falling);
	RecordTakeoff();
	++(bWallDodge ? MoveRecord.WallDodges : MoveRecord.Dodges);

	LastDodgeTime = GetWorld()->GetTimeSeconds();
	if (!StepInputOverride)
	{
		if (bWallDodge && BodyAnim)
		{
			BodyAnim->DodgeOff(*this, Dir);
		}
		Cry(uint8(UArenaScriptEffects::ECry::Dodge), TEXT("S_Dodge"));
	}
	return true;
}

void AArenaCharacter::TakeFallingDamageUE2()
{
	// Pawn.TakeFallingDamage: hurt when falling faster than MaxFallSpeed (water takes 100 UU/s off).
	const UCharacterMovementComponent* CM = GetCharacterMovement();
	if (!CM || bDead)
	{
		return;
	}
	const float VelZ = CM->Velocity.Z;
	if (VelZ >= -MaxFallSpeed)
	{
		return;
	}
	// Pawn.TakeFallingDamage: Controller.DamageShake(int(FMin(1, -Velocity.Z / MaxFallSpeed))): 1 beyond MaxFallSpeed
	ArenaViewShake::DamageShake(GetController(), 1);
	float EffectiveSpeed = VelZ;
	if (CM->GetPhysicsVolume() && CM->GetPhysicsVolume()->bWaterVolume)
	{
		EffectiveSpeed = FMath::Min(0.f, EffectiveSpeed + 200.f);
	}
	if (EffectiveSpeed < -MaxFallSpeed)
	{
		const int32 Damage = int32(-100.f * (EffectiveSpeed + MaxFallSpeed) / MaxFallSpeed);
		if (Damage > 0)
		{
			FArenaHitInfo Info;
			Info.WeaponName = TEXT("Fell");
			ReceiveArenaDamage(float(Damage), nullptr, nullptr, Info);
		}
	}
}

void AArenaCharacter::AddVelocityUE2(const FVector& NewVelocity)
{
	UCharacterMovementComponent* CM = GetCharacterMovement();
	if (bDead || !CM || NewVelocity.IsNearlyZero() || CM->MovementMode == MOVE_None)
	{
		return;
	}
	if (CM->IsMovingOnGround())
	{
		CM->SetMovementMode(MOVE_Falling);
	}
	FVector Add = NewVelocity;
	// Pawn.AddVelocity: rising faster than 380 UU/s already halves further lift.
	if (CM->Velocity.Z > 760.f && Add.Z > 0.f)
	{
		Add.Z *= 0.5f;
	}
	MoveRecord.PushVelocityBefore = CM->Velocity;
	CM->Velocity += Add;
	MoveRecord.PushVelocityAfter = CM->Velocity;
	++MoveRecord.Pushes;
}

FVector AArenaCharacter::TakeMomentumUE2(const FVector& Momentum, bool bSelf)
{
	// Pawn.TakeDamage: Momentum is MomentumTransfer / Mass (here in cm/s). A walking pawn gets at least 40% of it
	// upwards (DamageType.bExtraMomentumZ), self inflicted momentum is scaled by 0.6, then Pawn.AddVelocity.
	if (bDead || Momentum.IsNearlyZero())
	{
		return FVector::ZeroVector;
	}
	FVector Push = Momentum * (100.f / FMath::Max(GetUE2Mass(), 1.f));
	const UCharacterMovementComponent* CM = GetCharacterMovement();
	if (CM && CM->IsMovingOnGround())
	{
		Push.Z = FMath::Max(Push.Z, 0.4f * Push.Size());
	}
	if (bSelf)
	{
		Push *= 0.6f;
	}
	AddVelocityUE2(Push);
	return Push;
}

void AArenaCharacter::Landed(const FHitResult& Hit)
{
	Super::Landed(Hit);
	UCharacterMovementComponent* CM = GetCharacterMovement();
	const float ImpactSpeed = -CM->Velocity.Z;

	// Pawn.Landed
	TakeFallingDamageUE2();
	LastDamager = nullptr;
	// xPawn.Landed
	MultiJumpRemaining = GetMaxMultiJump();
	// Pawn.Landed: landing faster than 200 UU/s dips the view (PlayerController.bLandingShake)
	if (ImpactSpeed > 400.f && IsPlayerControlled())
	{
		bViewJustLanded = true;
	}
	ViewOldZ = GetActorLocation().Z;
	if (!bDead && !IsHidden() && !StepInputOverride)
	{
		Cry(uint8(UArenaScriptEffects::ECry::Land), TEXT("S_Land"), FMath::Min(1.f, 0.3f * ImpactSpeed / FMath::Max(CM->JumpZVelocity, 1.f)));
	}
	// UnrealPlayer.PlayerWalking.NotifyLanded: landing from a dodge stops you (10% of the speed is kept) and the
	// next dodge waits for the double-click timer.
	if (IsPlayerControlled())
	{
		if (DoubleClickDir == ArenaMoveUE2::DClickActive)
		{
			DoubleClickDir = ArenaMoveUE2::DClickDone;
			DoubleClickTimer = 0.f;
			CM->Velocity.X *= 0.1f;
			CM->Velocity.Y *= 0.1f;
		}
		else
		{
			DoubleClickDir = ArenaMoveUE2::DClickNone;
		}
	}
	MoveRecord.LandLocation = GetActorLocation() - FVector(0.f, 0.f, GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
	MoveRecord.LandVelocity = FVector(CM->Velocity.X, CM->Velocity.Y, 0.f);
	MoveRecord.LandImpactVelocity = FVector(CM->Velocity.X, CM->Velocity.Y, -ImpactSpeed);
}

void AArenaCharacter::OnStartCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust)
{
	Super::OnStartCrouch(HalfHeightAdjust, ScaledHalfHeightAdjust);
	// Pawn.StartCrouch: the eye keeps its world height, then smooths down to the crouched eye height.
	ViewEyeHeight += ScaledHalfHeightAdjust;
	ViewOldZ -= ScaledHalfHeightAdjust;
	ViewBaseEyeHeight = ArenaTuning::CrouchedEyeHeight;
}

void AArenaCharacter::OnEndCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust)
{
	Super::OnEndCrouch(HalfHeightAdjust, ScaledHalfHeightAdjust);
	ViewEyeHeight -= ScaledHalfHeightAdjust;
	ViewOldZ += ScaledHalfHeightAdjust;
	ViewBaseEyeHeight = ArenaTuning::EyeHeight;
}

void AArenaCharacter::TickViewUE2(float DeltaSeconds)
{
	if (!Camera)
	{
		return;
	}
	const UCharacterMovementComponent* CM = GetCharacterMovement();
	const float Z = GetActorLocation().Z + Rise;
	if (!bViewInit)
	{
		bViewInit = true;
		ViewOldZ = Z;
		ViewEyeHeight = ViewBaseEyeHeight;
	}
	if (!IsPlayerControlled() || bDead || !CM)
	{
		ViewOldZ = Z;
		Camera->SetRelativeLocation(FVector(0.0, 0.0, ViewEyeHeight + Rise));
		return;
	}
	const float Dt = FMath::Max(DeltaSeconds, 0.f);
	const float HalfHeight = GetCapsuleComponent()->GetScaledCapsuleHalfHeight();

	// Pawn.CheckBob (run before the eye update in UE2's PlayerMove)
	const FVector Y = FRotationMatrix(FRotator(0.f, GetMovementYaw(), 0.f)).GetUnitAxis(EAxis::Y);
	if (bViewJustLanded)
	{
		ViewBobTime = 0.f;
		ViewWalkBob = FVector::ZeroVector;
	}
	else if (CM->IsMovingOnGround())
	{
		const float Speed2D = CM->Velocity.Size();
		const float Before = ViewBobTime;
		ViewBobTime += Speed2D < 20.f ? 0.2f * Dt : Dt * (0.3f + 0.7f * Speed2D / FMath::Max(1.f, CM->MaxWalkSpeed));
		// UnrealPawn.CheckBob: twice in a turn of the bob he hears himself step
		const auto Steps = [](float Time) { return int32(0.5f * UE_PI + 9.f * Time / UE_PI); };
		UArenaScriptEffects* Effects = Speed2D >= 20.f && Steps(Before) != Steps(ViewBobTime) ? UArenaScriptEffects::Get(this) : nullptr;
		if (Effects && !bIsCrouched && !GetArenaMovement()->bUE2Walking && IsViewedInFirstPerson())
		{
			Effects->Step(*this);
		}
		ViewWalkBob = Y * ArenaTuning::ViewBob * Speed2D * FMath::Sin(8.f * ViewBobTime);
		ViewAppliedBob *= 1.f - FMath::Min(1.f, 16.f * Dt);
		ViewWalkBob.Z = ViewAppliedBob;
		if (Speed2D > 20.f)
		{
			ViewWalkBob.Z += 0.75f * ArenaTuning::ViewBob * Speed2D * FMath::Sin(16.f * ViewBobTime);
		}
	}
	else if (CM->IsSwimming())
	{
		ViewBobTime += Dt;
		const float Speed2D = CM->Velocity.Size2D();
		ViewWalkBob = Y * ArenaTuning::ViewBob * 0.5f * Speed2D * FMath::Sin(4.f * ViewBobTime);
		ViewWalkBob.Z = ArenaTuning::ViewBob * 1.5f * Speed2D * FMath::Sin(8.f * ViewBobTime);
	}
	else
	{
		ViewBobTime = 0.f;
		ViewWalkBob *= 1.f - FMath::Min(1.f, 8.f * Dt);
	}

	// Pawn.UpdateEyeHeight (UE2 units doubled: 15 UU = 30 cm, 35 UU = 70 cm, ...)
	const float MaxEyeHeight = HalfHeight + 70.f;
	if (FMath::Abs(Z - ViewOldZ) > 30.f)
	{
		bViewJustLanded = false;
		bViewLandRecovery = false;
	}
	if (!bViewJustLanded)
	{
		const float Smooth = FMath::Min(0.9f, 10.f * Dt);
		ViewLandBob *= 1.f - Smooth;
		if (CM->IsMovingOnGround())
		{
			// stairs / steps: keep the eye's world height and smooth towards the base eye height
			ViewEyeHeight = FMath::Clamp((ViewEyeHeight - Z + ViewOldZ) * (1.f - Smooth) + ViewBaseEyeHeight * Smooth, -0.5f * HalfHeight, MaxEyeHeight);
		}
		else
		{
			ViewEyeHeight = FMath::Min(ViewEyeHeight * (1.f - Smooth) + ViewBaseEyeHeight * Smooth, MaxEyeHeight);
		}
	}
	else if (bViewLandRecovery)
	{
		const float Smooth = FMath::Min(0.9f, 10.f * Dt);
		ViewEyeHeight = FMath::Min(ViewEyeHeight * (1.f - 0.6f * Smooth) + ViewBaseEyeHeight * 0.6f * Smooth, ViewBaseEyeHeight);
		ViewLandBob *= 1.f - Smooth;
		if (ViewEyeHeight >= ViewBaseEyeHeight - 2.f)
		{
			bViewJustLanded = false;
			bViewLandRecovery = false;
			ViewEyeHeight = ViewBaseEyeHeight;
		}
	}
	else
	{
		const float Smooth = FMath::Min(0.65f, 10.f * Dt);
		const float OldEye = ViewEyeHeight;
		ViewEyeHeight = FMath::Min(ViewEyeHeight * (1.f - 1.5f * Smooth), MaxEyeHeight);
		ViewLandBob += 0.03f * (OldEye - ViewEyeHeight);
		if (ViewEyeHeight < 0.25f * ViewBaseEyeHeight + 2.f || ViewLandBob > 6.f)
		{
			bViewLandRecovery = true;
			ViewEyeHeight = 0.25f * ViewBaseEyeHeight + 2.f;
		}
	}
	ViewOldZ = Z;

	// Pawn.EyePosition = EyeHeight + WalkBob (the camera follows the pawn's yaw: Y is its local right)
	Camera->SetRelativeLocation(FVector(0.0, FVector::DotProduct(ViewWalkBob, Y), ViewEyeHeight + ViewWalkBob.Z + Rise));
}

void AArenaCharacter::PlaceGun(const FRotator& View, const FVector& Shake)
{
	FVector Offset = Shake;
	if (const AArenaWeapon* Weapon = GetCurrentWeapon())
	{
		const ArenaWeaponHand::FViewParams& P = Weapon->GetNetStandIn().View ? *Weapon->GetNetStandIn().View : ArenaWeaponHand::GetViewParams(Weapon->GetClass());
		const double More = P.BobDamping - 1.0; // (Pawn.WeaponBob)
		Offset += ViewWalkBob * FVector(More, More, 0.55 * More) + FVector::UpVector * ViewLandBob;
	}
	WeaponRoot->SetRelativeLocation(View.UnrotateVector(Offset));
}

void AArenaCharacter::RecordTakeoff()
{
	MoveRecord.TakeoffLocation = GetActorLocation() - FVector(0.f, 0.f, GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
	MoveRecord.TakeoffVelocity = GetCharacterMovement()->Velocity;
	++MoveRecord.Takeoffs;
}

float AArenaCharacter::GetComboRemaining() const
{
	// remaining time at the current drain rate (UE2 combos end when the adrenaline runs out)
	return ActiveCombo == EArenaCombo::None ? 0.f : Adrenaline / ArenaTuning::MaxAdrenaline * GetComboDuration(ActiveCombo);
}

float AArenaCharacter::GetComboDuration(EArenaCombo Combo)
{
	// XGame.ComboSpeed Duration 16; ComboBerserk / ComboDefensive / ComboInvis: Combo default 30
	return Combo == EArenaCombo::Speed ? 16.f : 30.f;
}

void AArenaCharacter::ActivateCombo(EArenaCombo Combo)
{
	ActiveCombo = Combo;
	BoosterAccum = Combo == EArenaCombo::Booster ? 0.9f : 0.f;   // ComboDefensive.StartEffect calls Timer() at once
	if (Combo != EArenaCombo::None)
	{
		ComboEndTime = GetWorld()->GetTimeSeconds() + GetComboDuration(Combo);
		UArenaMatchStats::RecordCombo(GetWorld(), GetController());
		// xPlayer.ServerDoCombo, Combo.PostBeginPlay
		static const TCHAR* const Classes[] = { nullptr, TEXT("XGame.ComboSpeed"), TEXT("XGame.ComboDefensive"), TEXT("XGame.ComboInvis"), TEXT("XGame.ComboBerserk") };
		const TCHAR* const Class = Classes[static_cast<int32>(Combo)];
		ArenaMessages::Send(GetWorld(), TEXT("XGame.ComboMessage"), 0, nullptr, nullptr, ArenaMessages::FValue::Asset(Class), ArenaMessages::FTo::One(GetController()));
		if (USoundBase* const Sound = ArenaRuntimeContent::LoadSoundByObjectPath(ArenaSP::GetStockValue(Class, TEXT("ActivateSound"))))
		{
			ArenaSounds::Play(GetWorld(), Sound, GetActorLocation(), 2.f * ArenaSounds::DefaultVolume);
		}
		else
		{
			ArenaAssets::PlaySoundAt(this, TEXT("S_Combo"), GetActorLocation());
		}
		if (AArenaPlayerController* PC = Cast<AArenaPlayerController>(GetController()))
		{
			static const TCHAR* Names[] = { TEXT(""), TEXT("Speed"), TEXT("Booster"), TEXT("Invisible"), TEXT("Berserk") };
			PC->AddCenterMessage(FString::Printf(TEXT("%s!"), Names[static_cast<int32>(Combo)]), FLinearColor(0.4f, 1.f, 0.3f), 2.f);
		}
	}
	else
	{
		Adrenaline = 0.f;
	}
	UpdateMovementForCombo();
}

void AArenaCharacter::UpdateMovementForCombo()
{
	UCharacterMovementComponent* Move = GetCharacterMovement();
	const bool bSpeed = ActiveCombo == EArenaCombo::Speed;
	// XGame.ComboSpeed: GroundSpeed / AirSpeed / WaterSpeed / AirControl x1.4, JumpZ x1.5
	// (xMutantGame.SetMutant: all of them x1.5)
	const float Faster = bMutated ? 1.5f : bSpeed ? 1.4f : 1.f;
	Move->MaxWalkSpeed = ArenaTuning::GroundSpeed * Faster;
	Move->MaxSwimSpeed = ArenaTuning::WaterSpeed * Faster;
	Move->JumpZVelocity = ArenaTuning::JumpZ * (bMutated || bSpeed ? 1.5f : 1.f);
	Move->AirControl = ArenaTuning::AirControl * Faster;

	// (a body without the art of UT2004 has no skin to be invisible with)
	for (UStaticMeshComponent* Part : BodyParts)
	{
		if (Part)
		{
			Part->SetVisibility(!IsInvisible());
		}
	}
}

// ---------------------------------------------------------------------------
// Damage / death
// ---------------------------------------------------------------------------

FVector AArenaCharacter::GetHeadLocation() const
{
	constexpr double HeadHeight = 6.0 * ArenaUE2World::Scale;
	const USkeletalMeshComponent* const Body = bSkeletalBody ? GetMesh() : nullptr;
	const FName Bone = Body ? ArenaRuntimeSkeletal::FindBone(*Body, FName(TEXT("Bip01 Head"))) : NAME_None;
	if (Bone.IsNone())
	{
		return GetPlace() + FVector(0.0, 0.0, 0.7 * GetHalfHeight() + HeadHeight * (HeadScale - 1.f));
	}
	if (!Body->WasRecentlyRendered(0.1f))
	{
		TakePose();
	}
	const FTransform Head = Body->GetSocketTransform(Bone);
	return Head.GetLocation() + Head.GetUnitAxis(EAxis::X) * HeadHeight * HeadScale;
}

bool AArenaCharacter::CheckShieldReflect(const FVector& HitLocation, FVector& OutRefNormal, int32 AmmoDrain)
{
	AWeap_Gauntlet* ShieldGun = Cast<AWeap_Gauntlet>(CurrentWeapon);
	return ShieldGun && Health > 0.f && ShieldGun->CheckReflect(HitLocation, OutRefNormal, AmmoDrain);
}

bool AArenaCharacter::IsHeadshotUE2(const FVector& HitLocation, const FVector& RayDir, const FVector* HeadAt) const
{
	// Pawn.IsHeadShot: distance from the head centre to the segment HitLocation + Ray x 2 x (CollisionHeight +
	// CollisionRadius), compared with HeadRadius 9 UU (18 cm)
	const float Radius = GetHalfWidth(), HalfHeight = GetHalfHeight();
	const FVector Head = HeadAt ? *HeadAt : GetHeadLocation();
	const FVector M = RayDir.GetSafeNormal() * (2.f * HalfHeight + 2.f * Radius);
	FVector Diff = Head - HitLocation;
	const float T = FVector::DotProduct(M, Diff);
	if (T > 0.f)
	{
		const float DotMM = FVector::DotProduct(M, M);
		Diff -= (T < DotMM ? T / DotMM : 1.f) * M;
	}
	return Diff.Size() < GetHeadRadius() * HeadScale;
}

float AArenaCharacter::TakeDamage(float DamageAmount, FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser)
{
	FArenaHitInfo Info;
	Info.WeaponName = DamageCauser ? DamageCauser->GetName() : FString();
	return ReceiveArenaDamage(DamageAmount, EventInstigator, DamageCauser, Info);
}

float AArenaCharacter::ReceiveArenaDamage(float Damage, AController* InstigatorController, AActor* DamageCauser, const FArenaHitInfo& Info)
{
	if (bDead || Damage <= 0.f || bNetProxy)
	{
		return 0.f;
	}

	AArenaGameMode* GM = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	const bool bSelfDamage = InstigatorController && InstigatorController == GetController();
	// UE2 Pawn.TakeDamage: the current weapon adjusts the damage first (ShieldGun alt fire)
	FVector Momentum = Info.Momentum;
	const bool bFell = Info.WeaponName == TEXT("Fell");
	// What armour doesn't stop (drowning, the Redeemer, ion cannons ...) and what hits no particular place says the kind of damage
	const FString Type = ArenaDamage::GetDamageType(DamageCauser, Info);
	const auto Is = [&Type](const TCHAR* Flag) { return !ArenaSP::GetStockValue(Type, Flag).Equals(TEXT("False"), ESearchCase::IgnoreCase); };
	const bool bArmorStops = Info.WeaponName != TEXT("Drowned") && Is(TEXT("bArmorStops"));
	// ShieldGun.AdjustPlayerDamage skips damage armour doesn't stop (except falls) and the owner's own shield blast
	const bool bOwnShieldBlast = bSelfDamage && DamageCauser == CurrentWeapon;
	if (CurrentWeapon && (bFell || (bArmorStops && Is(TEXT("bLocationalHit")))) && !bOwnShieldBlast)
	{
		Damage = CurrentWeapon->AdjustPlayerDamage(Damage, InstigatorController, Info.HitLocation, Momentum, bFell);
	}
	if (GM)
	{
		Damage = GM->ModifyDamage(Damage, InstigatorController, this);
	}
	// (DeathMatch.ReduceDamage comes last, after the game's own rules, and every step makes a whole number)
	if (const float Share = ArenaDamage::GetSkillScale(InstigatorController, *this); Share != 1.f)
	{
		Damage = FMath::FloorToFloat(FMath::FloorToFloat(Damage) * Share);
	}

	// Momentum is applied even when damage is cancelled (e.g. team mates pushing, self boosts)
	const FVector OldVelocity = GetVelocity();
	const FVector Push = TakeMomentumUE2(Momentum, bSelfDamage);

	if (Damage <= 0.f)
	{
		return 0.f;
	}

	// UE2 damage is whole numbers; armour: xPawn.ShieldAbsorb
	Damage = FMath::FloorToFloat(Damage);
	if (bArmorStops && Damage > 0.f)
	{
		Damage = ShieldAbsorbUE2(Damage);
	}

	Health -= Damage;
	if (AArenaONS_Vehicle* const Vehicle = Health <= 0.f ? ArenaONS::GetRiddenVehicle(this) : nullptr)
	{
		Vehicle->RiderDied(*this); // (Vehicle.DriverDied)
	}
	LastHitTime = GetWorld()->GetTimeSeconds();
	VelocityBeforeHit = OldVelocity;
	LastHitMomentum = Push;
	LastHitPlace = Info.HitLocation.IsZero() ? GetActorLocation() : Info.HitLocation;
	LastDamageType = Type;
	if (InstigatorController && InstigatorController != GetController())
	{
		LastDamager = InstigatorController;
	}
	bLastHitHeadshot = Info.bHeadshot;
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("Damage: %s -> %s %d [%s]"), InstigatorController ? *UArenaScriptEffects::GetClassOf(InstigatorController->GetPawn() ? *InstigatorController->GetPawn() : *this) : TEXT("None"),
		*UArenaScriptEffects::GetClassOf(*this), int32(Damage), *LastDamageType);

	const FVector FromLocation = DamageCauser ? DamageCauser->GetActorLocation()
		: (InstigatorController && InstigatorController->GetPawn() ? InstigatorController->GetPawn()->GetActorLocation() : GetActorLocation());

	++HitCount;
	{
		FVector From = (FromLocation - GetActorLocation()).GetSafeNormal2D();
		if (From.IsNearlyZero())
		{
			From = Info.Momentum.IsNearlyZero() ? GetActorForwardVector() : -Info.Momentum.GetSafeNormal2D();
		}
		HitFromDir = From;
	}

	if (AArenaPlayerController* PC = Cast<AArenaPlayerController>(GetController()))
	{
		PC->NotifyTookDamage(FromLocation, Damage);
		if (UArenaScriptHUD* const Scripts = Health > 0.f ? UArenaScriptHUD::Get(this) : nullptr)
		{
			const APawn* const By = InstigatorController ? InstigatorController->GetPawn() : nullptr; // (UnrealPlayer.NotifyTakeHit)
			Scripts->ShowHit(By ? By->GetActorLocation() : LastHitPlace, Damage, LastDamageType);
		}
	}
	else if (AArenaBotController* Bot = Cast<AArenaBotController>(GetController()))
	{
		Bot->NotifyTookDamage(InstigatorController, FromLocation);
	}

	ShowWound(Damage, InstigatorController, DamageCauser, Info);
	if (Health > 0.f)
	{
		OnHurt(InstigatorController, Damage);
		// Pawn.TakeDamage -> Controller.NotifyTakeHit -> UnrealPlayer.DamageShake(actualDamage) (survived hits only)
		ArenaViewShake::DamageShake(GetController(), int32(Damage));
	}
	if (Health <= 0.f)
	{
		Die(InstigatorController, DamageCauser, Info.WeaponName);
	}
	else if (!bWoundShown && LastHitTime - LastHurtSoundTime > 0.3f)
	{
		LastHurtSoundTime = LastHitTime;
		ArenaAssets::PlaySoundAt(this, TEXT("S_Hurt"), GetActorLocation(), 0.8f);
	}
	return Damage;
}

void AArenaCharacter::ShowWound(float Damage, const AController* By, const AActor* Causer, const FArenaHitInfo& Info)
{
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this);
	bWoundShown = false;
	if (!Effects || Damage <= 0.f || KilledSeat.IsSet()) // (nothing has hit who dies with his vehicle)
	{
		return;
	}
	UArenaScriptEffects::FWound Wound;
	Wound.DamageType = ArenaDamage::GetDamageType(Causer, Info);
	Wound.Damage = Damage;
	Wound.Location = Info.HitLocation.IsZero() ? GetActorLocation() : Info.HitLocation;
	Wound.Momentum = Info.Momentum;
	Wound.Instigator = By ? By->GetPawn() : nullptr;
	Wound.Health = Health;
	Wound.GibGroup = GetGibGroup();
	UArenaScriptEffects::FGlow Glow;
	bWoundShown = Effects->Wound(*this, Wound, Glow);
	if (bWoundShown && !Glow.Material.IsEmpty())
	{
		SetOverlay(Glow.Material, Glow.Seconds);
	}
	if (Health <= 0.f)
	{
		Glow = Effects->GetDeathGlow(Wound.DamageType);
		if (!Glow.Material.IsEmpty())
		{
			SetOverlay(Glow.Material, Glow.Seconds, true);
		}
	}
}

void AArenaCharacter::StrikeBody(const FString& DamageType, const FVector& Way, const FVector& Location)
{
	if (bDead && GetMesh() && !Corpse.IsDissolving())
	{
		ArenaRagdoll::Strike(*GetMesh(), DamageType, Way, Location);
		if (ArenaSP::GetStockValue(DamageType, TEXT("bRagdollBullet")).ToBool())
		{
			Corpse.Prolong();
		}
		if (UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this))
		{
			if (const UArenaScriptEffects::FGlow Glow = Effects->GetDeathGlow(DamageType); !Glow.Material.IsEmpty())
			{
				SetOverlay(Glow.Material, Glow.Seconds, true);
			}
		}
	}
}

FString AArenaCharacter::GetGibGroup() const
{
	return ArenaRagdoll::GetGibGroup(static_cast<ArenaRagdoll::EGibKind>(GibKindValue));
}

void AArenaCharacter::SetOverlay(const FString& Material, float Seconds, bool bOverride)
{
	Overlay.Set(Material, Seconds, bOverride, GetWorld()->GetTimeSeconds());
}

void AArenaCharacter::SetWeaponOverlay(bool bView, const FString& Material, float Seconds)
{
	const double Now = GetWorld()->GetTimeSeconds();
	(bView ? WeaponOverlay : CarriedOverlay).Set(Material, Seconds, true, Now);
	if (!bView)
	{
		SecondOverlay.Set(Material, Seconds, true, Now); // (AssaultAttachment.SetOverlayMaterial)
	}
}

FString AArenaCharacter::GetWeaponGlow() const
{
	return IsInvisible() ? ArenaSP::GetStockValue(GlowsAsMutant() ? TEXT("BonusPack.xMutantPawn") : TEXT("XGame.xPawn"), TEXT("InvisMaterial"))
		: !bDead && GetDoubleDamageRemaining() > 0.f ? FString(TEXT("XGameShaders.PlayerShaders.WeaponUDamageShader")) : FString();
}

void AArenaCharacter::UpdateOverlay()
{
	UpdateInvisible();
	UpdateMutantGlow();
	const double Now = GetWorld()->GetTimeSeconds();
	Overlay.Show(bSkeletalBody || bCustomBody ? GetMesh() : nullptr, Now);
	// xPawn.SetWeaponOverlay (a server says it itself)
	const float Doubled = bDead ? 0.f : GetDoubleDamageRemaining();
	if (!ArenaUE2World::IsUE2NetWorld(GetWorld()) && (IsInvisible() || Doubled > 0.f || WeaponOverlay.IsOn() || CarriedOverlay.IsOn()))
	{
		const FString Material = GetWeaponGlow();
		const float Seconds = IsInvisible() ? 1.f : Doubled;
		WeaponOverlay.Set(Material, Seconds, true, Now);
		CarriedOverlay.Set(Material, Seconds, true, Now);
		SecondOverlay.Set(Material, Seconds, true, Now);
	}
	WeaponOverlay.Show(CurrentWeapon ? CurrentWeapon->GetViewMesh() : nullptr, Now);
	CarriedOverlay.Show(ThirdPersonWeapon, Now);
	SecondOverlay.Show(bHoldsSecond ? OffhandWeapon : nullptr, Now);
}

void AArenaCharacter::DieGibbed(AController* Killer, const FString& WeaponName)
{
	if (!bDead)
	{
		Health = FMath::Min(Health, -1000.f);
		bLastHitHeadshot = false;
		LastDamageType = ArenaLocalMessages::GetDamageType(WeaponName, false);
		Die(Killer, nullptr, WeaponName);
	}
}

void AArenaCharacter::Suicide(const TCHAR* DamageType)
{
	if (!bDead)
	{
		Health = 0.f;
		LastDamageType = DamageType;
		Die(GetController(), nullptr, TEXT("Suicide"));
	}
}

void AArenaCharacter::ReportSpawnFall(const TCHAR* Reason)
{
	bReportedSpawnFall = true;
	UWorld* World = GetWorld();
	FHitResult Floor;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(SpawnFallDiag), true, this);
	const bool bFloor = World->LineTraceSingleByChannel(Floor, SpawnLocation, SpawnLocation - FVector(0.f, 0.f, 400.f), ECC_Pawn, Q);
	const bool bOverlap = World->OverlapBlockingTestByChannel(SpawnLocation, FQuat::Identity, ECC_Pawn,
		FCollisionShape::MakeCapsule(ArenaTuning::CapsuleRadius, ArenaTuning::CapsuleHalfHeight), Q);
	const APlayerState* PS = GetPlayerState();
	UE_LOG(LogOpenUT2k4, Warning, TEXT("SpawnFall: %s %s (%s) %.2fs after spawn. Spawn=%s Now=%s Vel=%s Mode=%d FloorUnderSpawn=%s(%s dist=%.0f) SpawnOverlapsGeometry=%d"),
		PS ? *PS->GetPlayerName() : TEXT("?"), Reason, IsPlayerControlled() ? TEXT("human") : TEXT("bot"),
		World->GetTimeSeconds() - SpawnTime, *SpawnLocation.ToString(), *GetActorLocation().ToString(), *GetVelocity().ToString(),
		int32(GetCharacterMovement()->MovementMode.GetValue()),
		bFloor ? TEXT("yes") : TEXT("NO"), bFloor && Floor.GetComponent() ? *Floor.GetComponent()->GetName() : TEXT("-"),
		bFloor ? Floor.Distance : -1.f, bOverlap ? 1 : 0);
}

void AArenaCharacter::FellOutOfWorld(const UDamageType& DmgType)
{
	if (!bReportedSpawnFall && GetWorld()->GetTimeSeconds() - SpawnTime < 6.f)
	{
		ReportSpawnFall(TEXT("fell out of the world"));
	}
	if (!bDead)
	{
		Health = 0.f;
		LastDamageType = TEXT("Engine.fell");
		Die(nullptr, nullptr, TEXT("the void"));
	}
	SetActorHiddenInGame(true);
	SetLifeSpan(0.5f);
}

void AArenaCharacter::Die(AController* Killer, AActor* DamageCauser, const FString& WeaponName)
{
	// a mirror of a UT2004 server's pawn dies when the server says so (AUE2NetPawn::NetDie), never here: no local
	// scoring, kill line or rules (suicide, the void and kill volumes all end up here)
	if (bDead || bNetProxy)
	{
		return;
	}
	const FTransform* const Sat = KilledSeat.IsSet() ? KilledSeat->Place.GetPtrOrNull() : nullptr;
	if (Sat && GetMesh())
	{
		// (Vehicle.Destroyed_HandleDriver: he falls out of his seat as he sat there)
		if (BodyAnim)
		{
			BodyAnim->Play(0, TEXT("Vehicle_Driving"), 1.f, 0.f, true);
			TakePose();
		}
		SetActorLocation(Sat->GetLocation() - FVector(0.0, 0.0, GetBodyOffset(ArenaTuning::CapsuleHalfHeight)), false, nullptr, ETeleportType::TeleportPhysics);
		GetMesh()->SetWorldLocationAndRotation(Sat->GetLocation(), Sat->GetRotation(), false, nullptr, ETeleportType::TeleportPhysics);
	}
	bDead = true;
	SetHum();
	Health = FMath::Min(Health, 0.f);
	if (const AController* const Its = GetController() ? GetController() : RemoteController.Get())
	{
		// (Controller.PawnDied: a combo that was going on takes it all)
		AwardAdrenaline(Its, ActiveCombo == EArenaCombo::None ? Adrenaline : 0.f);
	}
	ActiveCombo = EArenaCombo::None;
	// Pawn.Died: who falls to his death after a hit has been killed by the one who hit him
	if ((!Killer || Killer == GetController()) && LastDamager.IsValid() && LastDamageType.Equals(TEXT("Engine.fell"), ESearchCase::IgnoreCase))
	{
		Killer = LastDamager.Get();
	}

	// Pawn.Died: the weapon in his hands falls down, not that of one who sat in a vehicle (Vehicle.bAllowWeaponToss)
	if (CurrentWeapon && HasAuthority() && !KilledSeat.IsSet())
	{
		CurrentWeapon->HolderDied();
		TossWeapon(200.0);
	}

	bDiedCarrying = CarriedFlag || CarriedObject;
	if (CarriedFlag)
	{
		CarriedFlag->Drop(GetController(), Killer);
		CarriedFlag = nullptr;
	}
	if (CarriedObject)
	{
		CarriedObject->Drop(Killer);
		CarriedObject = nullptr;
	}

	// a player flying a guided warhead still owns this body (UE2 keeps its PlayerReplicationInfo)
	AController* MyController = GetController() ? GetController() : RemoteController.Get();
	if (AArenaGameMode* GM = GetWorld()->GetAuthGameMode<AArenaGameMode>())
	{
		UArenaMatchStats::RecordKill(GetWorld(), Killer, MyController, WeaponName, bLastHitHeadshot);
		GM->Killed(Killer, MyController, this, WeaponName, bLastHitHeadshot);
	}

	ClearInventory();
	const bool bRecentHit = GetWorld()->GetTimeSeconds() - LastHitTime < 0.5f;

	// Collision: stop blocking players and shots
	UCapsuleComponent* Capsule = GetCapsuleComponent();
	Capsule->SetCollisionResponseToAllChannels(ECR_Ignore);
	Capsule->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Block);
	Capsule->SetCollisionResponseToChannel(ECC_WorldDynamic, ECR_Block);

	const FVector Velocity = GetVelocity();
	USkeletalMeshComponent* SkelMesh = GetMesh();
	// Pawn.Died: some kinds of damage leave nothing but gibs. Of the others the hit's own code has torn off what it would (ShowWound).
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this);
	const ArenaRagdoll::FThrow Throw = Effects && bRecentHit ? Effects->GetDeathThrow(KilledSeat.IsSet() ? FString(TEXT("Engine.DamRanOver")) : LastDamageType) : ArenaRagdoll::FThrow();
	const bool bGib = !KilledSeat.IsSet() && (Health <= -1000.f || Throw.bBursts || (!bWoundShown && Health <= ArenaCharacterArt::CVarGibHealth.GetValueOnGameThread()));
	const bool bVanishes = KilledSeat.IsSet() && KilledSeat->bGone && bSkeletalBody;
	// The killing blow's push is already in the velocity (TakeMomentumUE2 runs before the damage).
	const FVector KillMomentum = FVector::ZeroVector;
	if (BodyAnim)
	{
		BodyAnim->Stop(false);
	}
	if (bVanishes)
	{
	}
	else if (!Effects)
	{
		ArenaAssets::PlaySoundAt(this, TEXT("S_Death"), GetActorLocation());
	}
	else if (!bGib)
	{
		// (state Dying of Pawn. What is torn to pieces at once is heard by the code that does it)
		FTimerHandle Handle;
		GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this]()
		{
			if (UArenaScriptEffects* Its = UArenaScriptEffects::Get(this))
			{
				Its->RunPawnAsGame(*this, TEXT("PlayDyingSound"));
			}
		}), 0.2f, false);
	}

	if (bVanishes)
	{
		GetCharacterMovement()->DisableMovement();
		GetCharacterMovement()->StopMovementImmediately();
		SkelMesh->SetVisibility(false);
	}
	else if (HandleDeathBody(bGib, Velocity + KillMomentum))
	{
		// subclass body (Invasion monsters)
	}
	else if (bSkeletalBody && !bGib)
	{
		UCharacterMovementComponent* Move = GetCharacterMovement();
		// xPawn.PlayDyingAnimation: the model's own physics asset (a replacement model), else one built from its skeleton
		ArenaRagdoll::FBlow Blow;
		Blow.Throw = Throw;
		Blow.Velocity = Velocity;
		if (bRecentHit)
		{
			Blow.Velocity = GetWorld()->GetTimeSeconds() == LastHitTime ? VelocityBeforeHit : Velocity;
			Blow.Momentum = LastHitMomentum;
			Blow.Location = LastHitPlace;
		}
		if (KilledSeat.IsSet())
		{
			Blow.Velocity = KilledSeat->Velocity;
			Blow.Momentum = KilledSeat->Velocity * 0.25;
			Blow.Location = GetActorLocation();
		}
		if (ArenaRagdoll::Drop(*SkelMesh, GetActorLocation(), Blow))
		{
			Move->DisableMovement();
			Move->StopMovementImmediately();
			Capsule->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			UE_LOG(LogOpenUT2k4, Verbose, TEXT("%s ragdolls (push %s)"), *GetName(), *Blow.Momentum.ToCompactString());
		}
		else
		{
			// Death animation, holding its last frame. The capsule keeps falling to the floor on its own.
			if (BodyAnim)
			{
				BodyAnim->Die(*this, bRecentHit ? -HitFromDir : -GetActorForwardVector());
			}
			Move->bRunPhysicsWithNoController = true;
			Move->Velocity.X *= 0.35f;
			Move->Velocity.Y *= 0.35f;
			if (!Move->IsFalling())
			{
				Move->SetMovementMode(MOVE_Falling);
			}
		}
	}
	else
	{
		GetCharacterMovement()->DisableMovement();
		GetCharacterMovement()->StopMovementImmediately();

		// Gibs: UT2004's gib meshes for the model's species. Without them (no art) the procedural body breaks apart.
		const bool bArtGibs = bSkeletalBody && ((Effects && Effects->Burst(*this, Throw.bBursts ? LastDamageType : FString(), GetGibGroup()))
			|| ArenaRagdoll::SpawnGibs(GetWorld(), GetActorLocation(), Velocity + KillMomentum, static_cast<ArenaRagdoll::EGibKind>(GibKindValue)));
		if (bSkeletalBody)
		{
			SkelMesh->SetVisibility(false);
			if (!bArtGibs)
			{
				ArenaFX::SpawnExplosion(GetWorld(), GetActorLocation(), FLinearColor(0.6f, 0.05f, 0.03f), 60.f);
			}
		}
		for (UStaticMeshComponent* Part : BodyParts)
		{
			if (!Part)
			{
				continue;
			}
			if (bArtGibs)
			{
				Part->SetVisibility(false);
				continue;
			}
			Part->SetHiddenInGame(false);
			Part->SetVisibility(true);
			Part->SetOwnerNoSee(false);
			Part->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
			Part->SetCollisionProfileName(TEXT("PhysicsActor"));
			Part->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
			Part->SetCollisionResponseToChannel(ECC_Weapon, ECR_Ignore);
			Part->SetCollisionResponseToChannel(ECC_Projectile, ECR_Ignore);
			Part->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly);
			Part->SetSimulatePhysics(true);
			Part->SetPhysicsLinearVelocity(Velocity * 0.5f + FMath::VRand() * 250.f + FVector(0, 0, 200.f));
			Part->SetPhysicsAngularVelocityInDegrees(FMath::VRand() * 360.f);
		}
		if (!bArtGibs)
		{
			UE_LOG(LogOpenUT2k4, Log, TEXT("%s: procedural body breaks apart (%s)"), *GetName(), bSkeletalBody ? TEXT("no gib art") : TEXT("no player model art"));
		}
	}
	if (ThirdPersonWeapon)
	{
		ThirdPersonWeapon->SetVisibility(false);
	}
	HoldSecond(nullptr);

	ArenaRagdoll::DebugNotifyDeath(this, WeaponName + (bGib ? TEXT(", gibbed") : TEXT("")));
	DetachFromControllerPendingDestroy();
	if (AArenaPlayerController* PC = Cast<AArenaPlayerController>(MyController))
	{
		PC->SeeDeath(*this);
	}
	Corpse.bOwn = MyController && MyController->IsA<APlayerController>() && MyController->IsLocalController();
	if (GetNetMode() != NM_Standalone)
	{
		SetLifeSpan(14.f); // (what his player sees of it is for each one's own game to say: TickDead)
	}
}

AArenaPhysicsVolume* AArenaCharacter::GetVolume() const
{
	const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(this);
	return Zones ? Zones->GetPhysicsVolumeAt(GetPlace()) : nullptr;
}

FVector AArenaCharacter::GetPlace() const
{
	const USkeletalMeshComponent* Body = bDead ? GetMesh() : nullptr;
	const FBodyInstance* Pelvis = Body && Body->IsSimulatingPhysics() ? Body->GetBodyInstance() : nullptr;
	return Pelvis ? Pelvis->GetUnrealWorldTransform().GetLocation() : GetActorLocation() + FVector(0.0, 0.0, Rise);
}

FVector AArenaCharacter::GetPawnViewLocation() const
{
	return Super::GetPawnViewLocation() + FVector(0.0, 0.0, Rise);
}

void AArenaCharacter::UpdateRise()
{
	const UCharacterMovementComponent* const Move = GetCharacterMovement();
	if (!bStandsLow || bDead || !Move)
	{
		return;
	}
	double NewRise = Rise;
	if (Move->IsMovingOnGround() && Move->CurrentFloor.IsWalkableFloor()) // (in the air it stays as it was)
	{
		constexpr double Gap = 5.9 * ArenaUE2World::Scale, TerrainGap = 2.5 * ArenaUE2World::Scale, Most = 40.0 * ArenaUE2World::Scale;
		static const FName Terrain(TEXT("ArenaUE2Terrain"));
		const FHitResult& Floor = Move->CurrentFloor.HitResult;
		const FVector N = Floor.ImpactNormal, Off = Floor.ImpactPoint - GetActorLocation();
		const UArenaWorldZoneSubsystem* const Zones = Floor.GetActor() && Floor.GetActor()->ActorHasTag(Terrain) ? UArenaWorldZoneSubsystem::Get(GetWorld()) : nullptr;
		if (FHitResult Ground; Zones && Zones->MeetsTerrain(GetActorLocation(), GetActorLocation() - FVector(0.0, 0.0, GetHalfHeight() + Most), Ground))
		{
			// (what it walks on there is a copy that lies lower)
			NewRise = FMath::Clamp(Ground.ImpactPoint.Z - GetActorLocation().Z + GetHalfHeight() + TerrainGap, -Most, Most);
		}
		else
		{
			const double Below = Off.Z + (Off.X * N.X + Off.Y * N.Y) / N.Z; // (the floor right under its middle)
			NewRise = FMath::Clamp(Below + GetHalfHeight() + GetHalfWidth() * (FMath::Abs(N.X) + FMath::Abs(N.Y)) / N.Z + Gap, bCustomBody ? -Most : 0.0, Most);
		}
	}
	StandAt(NewRise);
}

void AArenaCharacter::StandAt(double NewRise)
{
	Rise = NewRise;
	if ((bSkeletalBody || bCustomBody) && !IsRiding())
	{
		const FVector Old = GetMesh()->GetRelativeLocation();
		const double Z = GetMeshHeight() + Rise;
		if (!FMath::IsNearlyEqual(Old.Z, Z, 0.05))
		{
			GetMesh()->SetRelativeLocation(FVector(Old.X, Old.Y, Z));
		}
	}
}

void AArenaCharacter::TickDead(float DeltaSeconds)
{
	if (GetMesh() && !bTurnedOff)
	{
		GetMesh()->OnComponentHit.AddUniqueDynamic(this, &AArenaCharacter::OnBodyHit);
		ArenaRagdoll::Fall(*GetMesh());
	}
	if (!bBodyGone && !IsRunningDedicatedServer() && !Corpse.Tick(*this, DeltaSeconds))
	{
		bBodyGone = true;
		SetActorHiddenInGame(true);
		if (GetNetMode() == NM_Standalone && !bNetProxy)
		{
			Destroy();
		}
	}
}

void AArenaCharacter::OnBodyHit(UPrimitiveComponent* Own, AActor* Other, UPrimitiveComponent* Theirs, FVector Impulse, const FHitResult& Hit)
{
	if (UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this))
	{
		Effects->Strike(*this, Hit.ImpactPoint, ArenaRagdoll::GetImpact(*GetMesh(), Hit), Hit.ImpactNormal);
	}
}

// ---------------------------------------------------------------------------
// Player model (optional imported / replacement art)
// ---------------------------------------------------------------------------

void AArenaCharacter::SetupSkeletalBody()
{
	if (!bAllowPlayerModel || bSkeletalBody || bDead)
	{
		return;
	}
	const APlayerState* PS = GetPlayerState();
	// a named character (single player rosters) first, else the pool's pick for the player id
	const ArenaArt::FCharacterModel* Model = PS ? ArenaArt::FindCharacterOverride(PS->GetPlayerName()) : nullptr;
	Record = Model ? ArenaSP::FindPlayer(PS->GetPlayerName()) : nullptr;
	if (!Model)
	{
		// the player's chosen character (?Character=, Settings > Player): its mesh and skin from the .upl record
		const AArenaPlayerState* APS = Cast<AArenaPlayerState>(PS);
		const FString Own = APS && !APS->CharacterName.IsEmpty() ? APS->CharacterName : PlacedCharacter;
		Record = Own.IsEmpty() ? nullptr : ArenaSP::FindPlayer(Own);
		Model = Record ? ArenaArt::FindCharacterModelForMesh(Record->Mesh, Record->BodySkin) : nullptr;
	}
	if (!Model)
	{
		Model = ArenaArt::PickCharacterModel(PS ? PS->GetPlayerId() : int32(GetUniqueID()));
		Record = nullptr;
	}
	Record = Record || !Model ? Record : ArenaSP::FindPlayerByLook(Model->Mesh, Model->BodySkin);
	USkeletalMesh* BodyMesh = Model ? ArenaArt::Load<USkeletalMesh>(Model->Mesh) : nullptr;
	if (!BodyMesh)
	{
		return; // keep the procedural body
	}

	USkeletalMeshComponent* SkelMesh = GetMesh();
	SkelMesh->SetSkeletalMeshAsset(BodyMesh);
	if (!Animate(Model->AnimPrefix))
	{
		// A model without its animations would T-pose: stay procedural.
		UE_LOG(LogOpenUT2k4, Warning, TEXT("Player model %s has no usable animations, using the procedural body"), Model->Mesh);
		return;
	}

	SkelMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SkelMesh->SetCanEverAffectNavigation(false);
	SkelMesh->SetGenerateOverlapEvents(false);
	// The first-person owner never sees its own body; everybody else (and spectators through other pawns) does.
	SkelMesh->SetOwnerNoSee(true);
	SkelMesh->SetCastShadow(true);
	SkelMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
	SkelMesh->SetVisibility(true);

	for (UStaticMeshComponent* Part : BodyParts)
	{
		if (Part)
		{
			Part->SetHiddenInGame(true);
		}
	}
	bSkeletalBody = true;
	BodySkinName = Model->BodySkin;
	// xBotGibGroup for the robots, xAlienGibGroup (green) for the aliens, xPawnGibGroup otherwise.
	{
		GibKindValue = uint8(ArenaRagdoll::GetGibKind(Model->Mesh));
	}
	AppliedSkinTeam = -100;
	ApplyBodySkin();
	UpdateThirdPersonWeapon();
	UE_LOG(LogOpenUT2k4, Log, TEXT("%s uses player model %s"), PS ? *PS->GetPlayerName() : *GetName(), *BodyMesh->GetPathName());
	if (ArenaCharacterArt::CVarDebugArt.GetValueOnGameThread() != 0)
	{
		SkelMesh->RefreshBoneTransforms();
		auto CS = [SkelMesh](const TCHAR* Bone) { return SkelMesh->GetBoneLocation(FName(Bone), EBoneSpaces::ComponentSpace).ToCompactString(); };
		UE_LOG(LogOpenUT2k4, Log, TEXT("ArtDebug %s: head %s ltoe %s lfoot %s rhand %s weapon %s"), *BodyMesh->GetName(), *CS(TEXT("bip01-head")), *CS(TEXT("bip01-l-toe0")),
			*CS(TEXT("bip01-l-foot")), *CS(TEXT("bip01-r-hand")), *CS(TEXT("bone_weapon")));
	}
}

void AArenaCharacter::ApplyBodySkin()
{
	if (!bSkeletalBody)
	{
		return;
	}
	// (one that the map has placed keeps the skins it has there, whatever team its script gives it)
	const int32 Team = PlacedCharacter.IsEmpty() ? GetTeam() : ArenaTeam::None;
	if (Team == AppliedSkinTeam)
	{
		return;
	}
	AppliedSkinTeam = Team;

	USkeletalMeshComponent* SkelMesh = GetMesh();
	// Body material slot: the one named like the body skin, else slot 0.
	int32 BodySlot = 0;
	for (int32 i = 0; i < SkelMesh->GetNumMaterials(); ++i)
	{
		const UMaterialInterface* M = SkelMesh->GetSkeletalMeshAsset() && SkelMesh->GetSkeletalMeshAsset()->GetMaterials().IsValidIndex(i)
			? SkelMesh->GetSkeletalMeshAsset()->GetMaterials()[i].MaterialInterface.Get() : nullptr;
		if (M && M->GetName().Contains(TEXT("Body")))
		{
			BodySlot = i;
			break;
		}
	}
	SkelMesh->SetMaterial(BodySlot, nullptr); // back to the mesh's own material
	SkelMesh->SetOverlayMaterial(nullptr);
	BodySkinMaterial = nullptr;

	// xPawn Skins[1]: the character record's face skin on meshes without a face material of their own (UE2 None)
	{
		const APlayerState* OwnerPS = GetPlayerState();
		const AArenaPlayerState* OwnerAPS = Cast<AArenaPlayerState>(OwnerPS);
		const ArenaSP::FPlayerRecord* Rec = OwnerAPS && !OwnerAPS->CharacterName.IsEmpty() ? ArenaSP::FindPlayer(OwnerAPS->CharacterName)
			: (OwnerPS && ArenaArt::FindCharacterOverride(OwnerPS->GetPlayerName()) ? ArenaSP::FindPlayer(OwnerPS->GetPlayerName())
			: PlacedCharacter.IsEmpty() ? nullptr : ArenaSP::FindPlayer(PlacedCharacter));
		if (Rec)
		{
			ArenaArt::ApplyFaceSkin(SkelMesh, Rec->FaceSkin, Team);
		}
	}

	if (Team != ArenaTeam::Red && Team != ArenaTeam::Blue)
	{
		// free for all: the character's own body skin when it is another one than the mesh's (named characters), else
		// the model's default skin
		{
			const APlayerState* OwnerPS = GetPlayerState();
			const AArenaPlayerState* OwnerAPS = Cast<AArenaPlayerState>(OwnerPS);
			if (!PlacedCharacter.IsEmpty() || (OwnerPS && (ArenaArt::FindCharacterOverride(OwnerPS->GetPlayerName()) || (OwnerAPS && !OwnerAPS->CharacterName.IsEmpty()))))
			{
				if (UTexture* Own = ArenaArt::LoadBodySkin(BodySkinName))
				{
					BodySkinMaterial = ArenaRuntimeContent::CreateMaterialInstance(SkelMesh->GetMaterial(BodySlot), SkelMesh);
					if (BodySkinMaterial)
					{
						SkelMesh->SetMaterial(BodySlot, BodySkinMaterial);
						ArenaRuntimeContent::SetMaterialTexture(*BodySkinMaterial, TEXT("Base"), Own);
					}
				}
			}
		}
		return;
	}
	// Team skins: <skin>_0 (red) / <skin>_1 (blue) as the "Base" texture of the imported material.
	UTexture* TeamTexture = ArenaArt::LoadBodySkin(FString::Printf(TEXT("%s_%d"), *BodySkinName, Team));
	if (TeamTexture)
	{
		// Always a new instance: with runtime content the mesh's own material is already a shared dynamic instance,
		// which CreateDynamicMaterialInstance would hand back (and this would re-skin every player using it).
		BodySkinMaterial = ArenaRuntimeContent::CreateMaterialInstance(SkelMesh->GetMaterial(BodySlot), SkelMesh);
		if (BodySkinMaterial)
		{
			SkelMesh->SetMaterial(BodySlot, BodySkinMaterial);
		}
		if (BodySkinMaterial)
		{
			ArenaRuntimeContent::SetMaterialTexture(*BodySkinMaterial, TEXT("Base"), TeamTexture);
			return;
		}
	}
	// No team texture (e.g. a replacement model): a faint team-coloured rim.
	if (UMaterialInstanceDynamic* Tint = ArenaAssets::MakeGlow(this, ArenaTeam::Color(Team), 0.6f, 0.25f))
	{
		SkelMesh->SetOverlayMaterial(Tint);
	}
}

void AArenaCharacter::UpdateThirdPersonWeapon()
{
	const AArenaWeapon* Weapon = GetWeaponInHands();
	ShownWeapon = Weapon;
	// a net mod weapon's art (its stand-in's, or a script weapon's own attachment: Net/UE2NetModWeapons.h), else ours
	const ArenaArt::FWeaponArt* Art = Weapon ? (Weapon->GetArt() ? Weapon->GetArt() : ArenaArt::FindWeaponArt(Weapon->GetClass())) : nullptr;
	Hold(GetAttachment(), Art && Art->bHeavy);

	USkeletalMesh* WeaponMesh = (bSkeletalBody && !bDead && Art && Art->ThirdPersonMesh) ? ArenaArt::Load<USkeletalMesh>(Art->ThirdPersonMesh) : nullptr;
	const AWeap_Carbine* DualRifle = Cast<AWeap_Carbine>(Weapon);
	if (WeaponMesh && DualRifle && DualRifle->IsDualMode())
	{
		// AssaultRifle.AttachToPawn: the game's side puts it there, by the model that is in use there; so who plays the classic one in an own game
		// has it elsewhere
		const bool bClassic = Weapon->GetClassic() && !ArenaUE2World::IsUE2NetWorld(GetWorld());
		HoldSecond(WeaponMesh, bClassic ? FVector(20.0, -10.0, -5.0) : FVector(40.0, -3.0, -7.0), bClassic ? FRotator(0.f, 180.f, 0.f) : FRotator(0.f, 0.f, 180.f), Art->HandScale);
	}
	else
	{
		HoldSecond(nullptr);
	}
	if (!WeaponMesh)
	{
		if (ThirdPersonWeapon)
		{
			ThirdPersonWeapon->SetVisibility(false);
		}
		return;
	}
	if (!ThirdPersonWeapon)
	{
		ThirdPersonWeapon = NewObject<USkeletalMeshComponent>(this, TEXT("ThirdPersonWeapon"));
		ThirdPersonWeapon->SetupAttachment(GetMesh(), TEXT("righthand"));
		ThirdPersonWeapon->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		ThirdPersonWeapon->SetGenerateOverlapEvents(false);
		ThirdPersonWeapon->SetCanEverAffectNavigation(false);
		ThirdPersonWeapon->SetOwnerNoSee(GetMesh()->bOwnerNoSee);
		ThirdPersonWeapon->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
		ThirdPersonWeapon->RegisterComponent();
	}
	if (ThirdPersonWeapon->GetSkeletalMeshAsset() != WeaponMesh)
	{
		ThirdPersonWeapon->SetSkeletalMeshAsset(WeaponMesh);
	}
	ThirdPersonWeapon->EmptyOverrideMaterials();
	const TArray<UMaterialInterface*>& TPSkins = Weapon->GetNetStandIn().ThirdPersonSkins;
	for (int32 i = 0; i < TPSkins.Num(); ++i)
	{
		if (TPSkins[i])
		{
			ThirdPersonWeapon->SetMaterial(i, TPSkins[i]);
		}
	}
	ArenaArt::PlaceInHand(*ThirdPersonWeapon, *Art, *GetMesh());
	ThirdPersonWeapon->SetVisibility(true);
	if (ArenaCharacterArt::CVarDebugArt.GetValueOnGameThread() != 0)
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("ArtDebug %s holds %s: socket %s world %s (actor %s) vis %d"), *GetName(), *WeaponMesh->GetName(),
			GetMesh()->DoesSocketExist(TEXT("righthand")) ? TEXT("ok") : TEXT("MISSING"), *ThirdPersonWeapon->GetComponentLocation().ToCompactString(),
			*GetActorLocation().ToCompactString(), ThirdPersonWeapon->IsVisible() ? 1 : 0);
	}
}

void AArenaCharacter::HoldSecond(USkeletalMesh* Gun, const FVector& Place, const FRotator& Rotation, double Scale)
{
	const FName Hand = Gun && GetMesh() ? ArenaRuntimeSkeletal::FindBone(*GetMesh(), TEXT("bip01 l hand")) : NAME_None;
	bHoldsSecond = !Hand.IsNone();
	if (!bHoldsSecond)
	{
		if (OffhandWeapon)
		{
			OffhandWeapon->SetVisibility(false);
		}
		return;
	}
	if (!OffhandWeapon)
	{
		OffhandWeapon = NewObject<USkeletalMeshComponent>(this, TEXT("OffhandWeapon"));
		OffhandWeapon->SetupAttachment(GetMesh(), Hand);
		OffhandWeapon->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		OffhandWeapon->SetGenerateOverlapEvents(false);
		OffhandWeapon->SetCanEverAffectNavigation(false);
		OffhandWeapon->SetOwnerNoSee(GetMesh()->bOwnerNoSee);
		OffhandWeapon->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
		OffhandWeapon->RegisterComponent();
	}
	if (OffhandWeapon->GetSkeletalMeshAsset() != Gun)
	{
		OffhandWeapon->SetSkeletalMeshAsset(Gun);
	}
	OffhandWeapon->SetRelativeLocationAndRotation(ArenaRuntimeSkeletal::GetAttachOffset(Place, *GetMesh(), true), Rotation);
	OffhandWeapon->SetRelativeScale3D(FVector(Scale));
	OffhandWeapon->SetVisibility(true);
}

TOptional<FRotator> AArenaCharacter::GetArmRotation() const
{
	if (!bHoldsSecond || bDead)
	{
		return {};
	}
	// where he looks as long as he shoots; AimAlpha gets smaller by twice itself a second, and from a half on it goes aside
	FRotator Out = GetBodyRotation();
	const double Aim = FMath::Exp(-2.0 * (GetWorld()->GetTimeSeconds() - ArmShotAt));
	Out.Yaw += FMath::Max(0.0, 1.0 - 2.0 * Aim) * 4500.0 * 360.0 / 65536.0;
	return Out;
}

double AArenaCharacter::GetBodyPitch() const
{
	const UCharacterMovementComponent* const Move = GetCharacterMovement();
	return Move && (Move->IsSwimming() || Move->IsFlying()) ? FRotator::NormalizeAxis(GetBaseAimRotation().Pitch) : 0.0;
}

uint8 AArenaCharacter::GetViewPitch() const
{
	return uint8(FMath::FloorToInt32(GetBaseAimRotation().Pitch * 65536.0 / 360.0 + 0.01) >> 8);
}

void AArenaCharacter::TakePose() const
{
	if (USkeletalMeshComponent* const Body = GetMesh(); Body && Body->IsRegistered() && BodyAnim && !bDead && !Body->bPauseAnims)
	{
		Body->TickAnimation(0.f, false);
		Body->RefreshBoneTransforms();
	}
}

bool AArenaCharacter::Animate(const FString& AnimPrefix, const FString& Kind)
{
	USkeletalMeshComponent* Mesh3P = GetMesh();
	const USkeletalMesh* Model = Mesh3P->GetSkeletalMeshAsset();
	BodyAnim = BodyAnim ? BodyAnim : MakeShared<FArenaPawnAnim>();
	if (Model && BodyAnim->SetAnims(AnimPrefix, Model->GetSkeleton(), Kind))
	{
		Mesh3P->SetAnimationMode(EAnimationMode::AnimationBlueprint);
		Mesh3P->SetAnimInstanceClass(UArenaCharacterAnimInstance::StaticClass());
		TakePose();
		return true;
	}
	BodyAnim.Reset();
	Mesh3P->SetAnimInstanceClass(nullptr);
	Mesh3P->SetSkeletalMeshAsset(nullptr);
	return false;
}

void AArenaCharacter::SetRecord(const FString& CharacterName)
{
	Record = ArenaSP::FindPlayer(CharacterName);
}

FString AArenaCharacter::GetAttachment() const
{
	const AArenaWeapon* Weapon = ShownWeapon.Get();
	const ArenaWeaponEffects::FRules* Rules = Weapon ? ArenaWeaponEffects::FindRules(*Weapon) : nullptr;
	return Rules ? Rules->Attachment : FString();
}

void AArenaCharacter::Hold(const FString& Attachment, bool bHeavy)
{
	const ArenaWeaponEffects::FHeldRules* Rules = Attachment.IsEmpty() ? nullptr : ArenaWeaponEffects::FindHeldRules(Attachment);
	if (BodyAnim)
	{
		BodyAnim->SetHeavy(Rules ? Rules->bHeavy : bHeavy);
	}
}

void AArenaCharacter::Shoot(const FString& Attachment, uint8 Mode)
{
	ArmShotAt = GetWorld()->GetTimeSeconds();
	const ArenaWeaponEffects::FHeldRules* Rules = Attachment.IsEmpty() ? nullptr : ArenaWeaponEffects::FindHeldRules(Attachment);
	UArenaScriptEffects* Effects = BodyAnim && Rules ? UArenaScriptEffects::Get(this) : nullptr;
	if (Effects)
	{
		bShootsOn |= Rules->bRapid[Mode != 0];
		Effects->RunPawn(*this, TEXT("StartFiring"), [&](FUSParms& Parms) { Parms.Bool(Rules->bHeavy).Bool(Rules->bRapid[Mode != 0]); });
	}
}

void AArenaCharacter::StopShooting()
{
	bShootsOn = false;
	if (UArenaScriptEffects* Effects = BodyAnim ? UArenaScriptEffects::Get(this) : nullptr)
	{
		Effects->RunPawn(*this, TEXT("StopFiring"));
	}
}

void AArenaCharacter::NotifyWeaponFired(uint8 Mode)
{
	++ShotCount;
	Shoot(GetAttachment(), Mode);
}

void AArenaCharacter::Cry(uint8 What, const TCHAR* Ours, float Volume)
{
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this);
	if (!Effects || !Effects->Cry(*this, UArenaScriptEffects::ECry(What), Volume))
	{
		ArenaAssets::PlaySoundAt(this, Ours, GetActorLocation(), 0.5f);
	}
}

bool AArenaCharacter::IsRiding() const
{
	return !bDead && GetCharacterMovement() && GetCharacterMovement()->MovementMode == MOVE_None;
}

float AArenaCharacter::GetGroundSpeed() const
{
	return GetCharacterMovement()->MaxWalkSpeed / float(ArenaUE2World::Scale);
}

float AArenaCharacter::GetHalfHeight() const
{
	return GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
}

bool AArenaCharacter::GetThirdPersonMuzzle(FVector& OutLocation) const
{
	if (!ThirdPersonWeapon || !ThirdPersonWeapon->IsVisible() || !ThirdPersonWeapon->GetSkeletalMeshAsset())
	{
		return false;
	}
	static const FName Tip(TEXT("tip"));
	if (ThirdPersonWeapon->DoesSocketExist(Tip))
	{
		OutLocation = ThirdPersonWeapon->GetSocketLocation(Tip);
		return true;
	}
	return false;
}

bool AArenaCharacter::IsViewedInFirstPerson() const
{
	if (ArenaCharacterArt::CVarBehindView.GetValueOnGameThread() != 0)
	{
		return false;
	}
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		const APlayerController* PC = It->Get();
		if (PC && PC->IsLocalController() && PC->GetViewTarget() == this)
		{
			return !IsSeenFromBehind(*PC);
		}
	}
	return false;
}

bool AArenaCharacter::IsViewTarget() const
{
	return AArenaPlaceView::GetWatched(GetWorld()) == this;
}

void AArenaCharacter::SetHum(const ArenaSounds::FHum& Now)
{
	Humming = Now;
	if (GetRootComponent() && (Hum.IsValid() || !Now.Sound.IsEmpty()))
	{
		AArenaAmbientSound::Play(Hum, *GetRootComponent(), Now);
	}
}

bool AArenaCharacter::IsSeenFromBehind(const APlayerController& Viewer) const
{
	const AArenaPlayerController* const Player = Cast<AArenaPlayerController>(&Viewer);
	return !bNetProxy && (bDead || Viewer.GetPawn() != this || (Player && Player->IsBehindView()));
}

void AArenaCharacter::CalcBehindView(APlayerController* Viewer, const FRotator& Look, bool bFallen, FMinimalViewInfo& OutResult)
{
	constexpr double Unit = ArenaUE2World::Scale, Radius = 25.0, Height = 44.0, CrouchHeight = 29.0;
	// (a fallen body is where its pelvis is)
	const FBodyInstance* const Pelvis = bFallen && bSkeletalBody && GetMesh()->IsSimulatingPhysics() ? GetMesh()->GetBodyInstance() : nullptr;
	// (PlayerCalcView: one's own living pawn isn't lifted when it crouches)
	const bool bLifted = bIsCrouched && !(Viewer && Viewer->GetPawn() == this);
	const FVector From = AArenaPlaceView::GetPivot(Pelvis ? Pelvis->GetUnrealWorldTransform().GetLocation() : GetActorLocation() + FVector(0.0, 0.0, Rise)) + FVector(0.0, 0.0, bLifted ? (Height - CrouchHeight) * Unit : 0.0);
	const double Distance = AArenaPlaceView::GetRoomBehind(*GetWorld(), From, Look, AArenaPlaceView::CameraDist * Radius * Unit, this);
	if (!bFallen || !bEyeKnown || Distance > (10.0 + FMath::Max(Radius, Height)) * Unit)
	{
		bEyeKnown = true;
		LastEye = From - Look.Vector() * Distance;
		LastLook = Look;
	}
	else if (Viewer)
	{
		Viewer->SetControlRotation(LastLook);
	}
	OutResult.Location = LastEye;
	OutResult.Rotation = LastLook;
	OutResult.bUseFirstPersonParameters = false;
}

void AArenaCharacter::TurnOff()
{
	StoppedRotation = GetBodyRotation();
	bTurnedOff = true;
	bUseControllerRotationYaw = false;
	StopFire(0);
	StopFire(1);
	SetHum();
	USkeletalMeshComponent* const SkelMesh = GetMesh();
	TakePose();
	if (SkelMesh && SkelMesh->IsSimulatingPhysics())
	{
		SkelMesh->SetAllPhysicsLinearVelocity(FVector::ZeroVector);
		SkelMesh->SetAllPhysicsAngularVelocityInDegrees(FVector::ZeroVector);
		SkelMesh->PutAllRigidBodiesToSleep();
	}
	else if (SkelMesh)
	{
		SkelMesh->bPauseAnims = true;
	}
	if (UCharacterMovementComponent* const Move = GetCharacterMovement(); Move && !bDead)
	{
		Move->StopMovementImmediately();
		Move->DisableMovement();
	}
}

void AArenaCharacter::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	Super::CalcCamera(DeltaTime, OutResult);

	if (APlayerController* const Viewer = GetWorld()->GetFirstPlayerController(); Viewer && Viewer->GetViewTarget() == this && IsSeenFromBehind(*Viewer))
	{
		const FRotator Look = Viewer->GetControlRotation();
		CalcBehindView(Viewer, FRotator(Look.Pitch, Look.Yaw, 0.0), bDead, OutResult);
		return;
	}

	const int32 Behind = ArenaCharacterArt::CVarBehindView.GetValueOnGameThread();
	if (Behind == 0)
	{
		return;
	}
	// Debug third-person camera (arena.BehindView): orbit around the pawn, pulled in by walls.
	FRotator ViewRot = OutResult.Rotation;
	ViewRot.Pitch = FMath::Clamp(FRotator::NormalizeAxis(ViewRot.Pitch), -40.f, 40.f) * 0.5f - 8.f;
	if (Behind == 2)
	{
		ViewRot.Yaw += 160.f;
	}
	const FVector Pivot = GetActorLocation() + FVector(0.f, 0.f, 30.f);
	FVector Desired = Pivot - ViewRot.Vector() * 260.f;
	FHitResult Hit;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(ArenaBehindView), false, this);
	if (GetWorld()->SweepSingleByChannel(Hit, Pivot, Desired, FQuat::Identity, ECC_Camera, FCollisionShape::MakeSphere(12.f), Q))
	{
		Desired = Hit.Location;
	}
	OutResult.Location = Desired;
	OutResult.Rotation = (Pivot - Desired).Rotation();
	OutResult.bUseFirstPersonParameters = false;
}

void AArenaCharacter::TickArtDebug(float DeltaSeconds)
{
	if (ArenaCharacterArt::CVarDebugArt.GetValueOnGameThread() >= 2 && bSkeletalBody)
	{
		// Bone check: the head / foot positions move with the animation (ref pose would stay constant)
		const float T = GetWorld()->GetTimeSeconds();
		if (FMath::FloorToInt(T * 2.f) != FMath::FloorToInt((T - DeltaSeconds) * 2.f))
		{
			USkeletalMeshComponent* SkelMesh = GetMesh();
			auto CS = [SkelMesh](const TCHAR* Bone) { return SkelMesh->GetBoneLocation(FName(Bone), EBoneSpaces::ComponentSpace).ToCompactString(); };
			UE_LOG(LogOpenUT2k4, Log, TEXT("ArtBones %s t=%.1f dead=%d mode=%d crouch=%d speed=%.0f vz=%.0f rendered=%d head %s lfoot %s rfoot %s"), *GetName(), T, bDead ? 1 : 0,
				int32(GetCharacterMovement()->MovementMode.GetValue()), bIsCrouched ? 1 : 0, GetVelocity().Size2D(), GetVelocity().Z,
				SkelMesh->WasRecentlyRendered(0.2f) ? 1 : 0, *CS(TEXT("bip01-head")), *CS(TEXT("bip01-l-foot")), *CS(TEXT("bip01-r-foot")));
		}
	}

	const float Cycle = ArenaCharacterArt::CVarCycleWeapons.GetValueOnGameThread();
	if (Cycle <= 0.f || bDead || !IsLocallyControlled() || !IsPlayerControlled())
	{
		return;
	}
	const float Now = GetWorld()->GetTimeSeconds();
	if (Now < DebugNextWeaponTime)
	{
		// Fire once halfway through, release shortly after
		const float Into = Cycle - (DebugNextWeaponTime - Now);
		if (CurrentWeapon && Into > Cycle * 0.5f && Into < Cycle * 0.5f + DeltaSeconds * 1.5f)
		{
			StartFire(0);
		}
		else if (CurrentWeapon && Into > Cycle * 0.5f + 0.35f && CurrentWeapon->IsFiring(0))
		{
			StopFire(0);
		}
		return;
	}
	DebugNextWeaponTime = Now + Cycle;
	for (const TSubclassOf<AArenaWeapon>& WeaponClass : ArenaWeaponList::AllWeapons())
	{
		if (!FindWeapon(WeaponClass))
		{
			GiveWeapon(WeaponClass);
		}
	}
	if (Weapons.Num() > 0)
	{
		StopFire(0);
		const int32 Index = (Weapons.IndexOfByKey(CurrentWeapon) + 1) % Weapons.Num();
		SwitchToWeapon(Weapons[Index]);
		UE_LOG(LogOpenUT2k4, Log, TEXT("DebugCycleWeapons: %s"), CurrentWeapon ? *CurrentWeapon->WeaponName : TEXT("-"));
	}
}
