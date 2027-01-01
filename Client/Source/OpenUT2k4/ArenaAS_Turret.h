#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "AIController.h"
#include "ArenaArtVehicles.h"
#include "ArenaLinkFire.h"
#include "ArenaScriptEffects.h"
#include "ArenaTypes.h"
#include "ArenaAS_Turret.generated.h"

class UStaticMeshComponent;
class USkeletalMeshComponent;
class UCapsuleComponent;
class AArenaCharacter;
class USoundBase;

/** What a turret does while it sees nobody. */
enum class EArenaTurretLooks : uint8
{
	/** With nobody in sight it looks up and down in turn, to one side of the map or the other (TurretController). */
	UpAndDown,
	/** Somewhere else about it (ASSentinelController). */
	Around,
	/** 45 degrees to either side of where it was put up (LinkTurretController). */
	ToAndFro
};

/**
 * One Assault turret as UT2004 places them with its ASVehicleFactory_* actors (UArenaRules_AS reads the map and the
 * stock class defaults through the UScript loader, ArenaAS_Turret.cpp): sentinels (ASVehicle_Sentinel_Floor /
 * _Ceiling: automatic), the minigun, link, energy (ball) turrets and the ion cannon (manned; the link and energy
 * turrets also fire on their own while empty: UE2 bAutoTurret). Numbers come from the stock classes: health, fire
 * rate, projectile speed / damage / splash, instant hit range, pitch limits, model parts.
 *
 * What one sees and hears of a turret is up to UT2004's own code, which runs for it from the player's packages
 * (UArenaScriptEffects::RunTurret): its base and swivel, a sentinel's opening, the flash, tracers, shells, hum, hit glow
 * and end. The model and the effects made here are only for when that cannot be.
 */
struct FArenaASTurretDesc
{
	/** Short UT2004 class name ("ASTurret_Minigun") and the name players see ("Minigun Turret"). */
	FString ClassName;
	FString DisplayName;
	/** The same with its package ("UT2k4Assault.ASTurret_Minigun"). */
	FString ClassPath;
	int32 Team = 1;
	float Health = 500.f;
	/** How much of what link beams give it mends it (ASVehicleFactory.VehicleLinkHealMult); 0: nothing does. */
	float LinkHeal = 0.35f;
	/** Fires at enemies by itself while nobody mans it (sentinels, bAutoTurret turrets). */
	bool bAuto = false;
	/** Players and bots can man it (UE2 bNonHumanControl false). */
	bool bManned = true;
	/** Model: the gun (skeletal), the base (static) and the swivel (static or skeletal), with their DrawScales. */
	FString GunMesh;
	FString BaseMesh;
	bool bBaseSkeletal = false;
	float BaseScale = 1.f;
	/** DrawScale of the gun, which is the turret's own mesh. */
	float GunScale = 1.f;
	/** AmbientGlow of the gun, the base and the swivel. */
	uint8 Glow[3] = { 64, 64, 64 };
	/** UE2 PrePivot of the base / swivel (cm). */
	FVector BaseOffset = FVector::ZeroVector;
	FVector SwivelOffset = FVector::ZeroVector;
	/** Sentinels (UE2 ASVehicle_Sentinel): closed until an enemy shows up, then Open / IdleOpen / Fire, Close again
	 *  a while after the last one (the gun, base and swivel meshes' own animations), with OpenCloseSound. */
	bool bDeploys = false;
	/** One that keeps the enemy out of where a team appears: always open, turned to whom it sees at once, and its shots do ten times as much (ASVehicle_Sentinel.bSpawnCampProtection). */
	bool bKeepsOut = false;
	/** Nobody can hurt it before somebody has sat in it (Vehicle.bSpawnProtected). */
	bool bProtected = false;
	/** Who destroys it while somebody is at it gets 5 points (bHighScoreKill, bKeyVehicle). */
	bool bScores = false;
	/** Only its team gets in (bTeamLocked), until somebody has got in (bEnterringUnlocks). */
	bool bLocked = false;
	bool bUnlocks = false;
	FString OpenCloseSound;
	FString SwivelMesh;
	bool bSwivelSkeletal = false;
	float SwivelScale = 1.f;
	// weapon (primary fire mode)
	float FireInterval = 0.25f;
	bool bHitscan = false;
	float Damage = 20.f;
	float DamageRadius = 0.f;
	/** (FArenaProjectileParams) */
	float BlastShare = 0.f;
	float OnVehicles = 1.f;
	float Momentum = 0.f;
	float ProjSpeed = 8000.f;
	/** Up to which it speeds up, by how much a second (cm). */
	float ProjMaxSpeed = 8000.f, ProjThrust = 0.f;
	float ProjLifeSpan = 3.f;
	float ProjRadius = 0.f;
	float Range = 20000.f;
	/** Random spread (radians, UE2 Spread). */
	float Spread = 0.f;
	/** Muzzle relative to the gun (cm). */
	FVector MuzzleOffset = FVector(200.f, 0.f, 0.f);
	/** It has two, left and right, which take turns (FM_BallTurret_Fire). */
	bool bTwin = false;
	FLinearColor Color = FLinearColor(0.3f, 0.6f, 1.f);
	/** The class of its shots, for either team. */
	FString ProjectileClass[2];
	/** A gun that hits at once does that much damage at least, and Damage at most (InstantFire.DamageMin). */
	float DamageMin = 0.f;
	/** Seconds the trigger has to be held until it fires, by itself; let go before, it does not (an ion cannon: bFireOnRelease, MaxHoldTime). */
	float HoldTime = 0.f;
	/** What shows that beam (FX_Turret_IonCannon_BeamFire.IonEffectClass). */
	FString BeamClass;
	/** What shows its shots: the class of its weapon's attachment (Weapon.AttachmentClass). */
	FString AttachmentClass;
	FString FireSound;
	/** How loud that is, and how far it carries that well (WeaponFire.TransientSoundVolume, TransientSoundRadius). */
	float FireVolume = 0.5f;
	float FireRadius = 400.f;
	/** UE2's collision cylinder: its radius and half its height (cm). */
	FVector2D Size = FVector2D(160.f, 160.f);
	/** A link turret's shield: as long as it has energy it takes two thirds of what comes from the front (ASTurret_LinkTurret.TakeDamage).
	 *  Some seconds after the last hit it recharges, in RechargeTime. */
	float ShieldEnergy = 0.f;
	float RechargeWait = 4.f;
	float RechargeTime = 10.f;
	EArenaTurretLooks Looks = EArenaTurretLooks::UpAndDown;
	/** The stock damage type of its shots ("UT2k4Assault.DamTypeSentinelLaser": the kill message text). */
	FString DamageType;
	/**
	 * Its other mode of fire (FireModeClass[1]), for who mans it: a beam for as long as the trigger is held, which hurts at every
	 * interval, vehicles more (FM_LinkTurret_AltFire), or a shield in front of it (FM_Turret_AltFire_Shield).
	 */
	struct FHeld
	{
		/** The class that shows the beam. Empty: it has none. */
		FString Beam;
		FString DamageType;
		/** What its shots sound like while other beams feed it (FM_LinkTurret_Fire.LinkedFireSound). */
		FString LinkedShot;
		float Damage = 0.f;
		float VehicleDamage = 1.f;
		float Momentum = 0.f;
		float Interval = 0.12f;
		float Range = 10000.f;
		/** What powers the shield (0: it has none): raising it takes some of that, each step up another one, and each step down gives one back. */
		int32 Power = 0;
		int32 Cost = 0;
		float Step = 0.2f;
		/** What one hears when it begins, and while it lasts with that SoundVolume (0: the turret's own); one for each number of links. */
		FString FireSound;
		TArray<FString> Hums;
		uint8 HumVolume = 0;
	};
	FHeld Held;
	/** Aim limits (degrees) and turn rate (deg / s). */
	float PitchUp = 99.f;
	float PitchDown = -90.f;
	float TurnRate = 110.f;
	/** How far it sees by itself (the factory's AIVisibilityDist), and how far a bot in it does (the class' SightRadius), in cm. */
	float SightRange = 30000.f;
	float BotSightRange = 50000.f;
	/** Driver view: camera offset relative to the gun (cm). */
	FVector CameraOffset = FVector(-50.f, 0.f, 180.f);
	/** UE2 EntryRadius (cm). */
	float EntryRadius = 240.f;
};

/**
 * The controller of an automatic turret (UE2 TurretController / ASSentinelController): the instigator of its shots, so
 * they follow the team rules (UArenaGameRules::AreOnSameTeam, ArenaONS::TeamOfController) and kills are its own.
 */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AArenaAS_TurretController : public AAIController
{
	GENERATED_BODY()

public:
	int32 Team = 1;
	/** The turret it fires for (its name in kill messages). */
	TWeakObjectPtr<class AArenaAS_Turret> Turret;

	/** The team of a turret controller, or ArenaTeam::None for any other controller. */
	static int32 TeamOf(const AController* C);
	/**
	 * The console kill line for a kill by an automatic turret, as UT2004 words it: its damage type's DeathString
	 * ("%o was served an extra helping of %k's lasers.") with the turret's name as the killer. Empty when C is not a
	 * turret controller. OutKillerName: "Floor Sentinel".
	 */
	static FString KillText(const AController* C, const FString& Victim, FString& OutKillerName);
};

UCLASS()
class OPENUT2K4_API AArenaAS_Turret : public APawn
{
	GENERATED_BODY()

public:
	AArenaAS_Turret();

	/** Server: before FinishSpawning. */
	void InitTurret(const FArenaASTurretDesc& InDesc);
	const FArenaASTurretDesc& GetTurretDesc() const { return Desc; }
	/** Which of the three UE2 actors a mesh belongs to: 0 the gun, 1 the base, 2 the swivel. */
	int32 GetPartOf(const UPrimitiveComponent& Comp) const;
	int32 GetTeam() const { return Team; }
	void SetTeam(int32 InTeam);
	bool IsDestroyedTurret() const { return bWrecked; }
	float GetHealth() const { return Health; }
	float GetHealthFraction() const { return Desc.Health > 0.f ? FMath::Clamp(Health / Desc.Health, 0.f, 1.f) : 0.f; }
	/** A link beam of that team mends it; Mend: by so much, false: there is nothing to mend (Vehicle.TeamLink, HealDamage). */
	bool CanMend(int32 ByTeam) const { return Desc.LinkHeal > 0.f && !bWrecked && Health > 0.f && ByTeam >= 0 && Team == ByTeam; }
	bool Mend(int32 Amount, AController* Healer);
	/** It is a link turret with somebody at it: beams can feed it. What its own has hold of. */
	bool HasLinkGun() const { return !Desc.Held.Beam.IsEmpty() && !bWrecked && (Desc.bAuto || IsManned()); }
	APawn* GetLinkedPawn() const { return bHolding ? Link.GetLinked() : nullptr; }
	/** Turned off (UE2 factories disabled by the map's scripts / a passed stage). */
	void SetActiveTurret(bool bInActive) { bActiveTurret = bInActive; }
	/** For the gunner's HUD: how long the trigger is held, how long until it can fire again, and what is left for its shields. */
	struct FStatus { float Held = 0.f, Wait = 0.f, Energy = 0.f; int32 Power = 0; };
	FStatus GetStatus() const;
	/** Which way it points: the Rotation of UT2004's turret (its Location is this actor's). */
	const FRotator& GetAim() const { return AimRotation; }
	/** Where to aim at to hit it: the middle of the largest of the parts that shots meet. */
	FVector GetTargetPoint() const;
	/** That kind of damage has hurt it: it glows. */
	void ShowHit(const FString& DamageType);
	/** Somebody else turns it and has its triggers (tests). Null: it stays as it is. */
	void SetOrders(const FVector* AimPoint, bool bFire, bool bAltFire = false);
	/** (tests) A sentinel opens or closes. */
	void Wake(bool bAwake);
	/** ASVehicle_Sentinel.AwakeSentinel */
	void AwakeSentinel();

	// ---- manning ----
	bool CanBeEnteredBy(const AArenaCharacter* Char) const;
	bool IsManned() const { return Gunner.IsValid(); }
	/** Only its team gets in. */
	bool IsLocked() const { return bTeamLocked; }
	/** Where its gunner sits, if he is to be seen. */
	TOptional<FVector> GetRiderPlace() const { return Rider.GetSeat(); }
	AArenaCharacter* GetGunner() const { return Gunner.Get(); }
	bool EnterTurret(AArenaCharacter* Char);
	/** The gunner gets out (bForced: the turret was destroyed / reset). */
	AArenaCharacter* LeaveTurret(bool bForced);
	/** The match or the round is over: it stands still, with who sits at it. */
	virtual void TurnOff() override;

	/** Round reset: full health, empty, back in place. */
	void ResetTurret();
	/**
	 * A DestroyVehicleObjective's vehicle (AS-MotherShip's sentinels): damage to the turret is the objective's
	 * (ApplyAttackDamage), and the turret is wrecked when the objective is completed.
	 */
	void SetLinkedObjective(class AArenaAS_Objective* InObjective);

	virtual float TakeDamage(float DamageAmount, struct FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void CalcCamera(float DeltaTime, struct FMinimalViewInfo& OutResult) override;
	virtual FRotator GetViewRotation() const override;
	virtual FVector GetPawnViewLocation() const override;

	/** Statistics for the test log: shots fired by all turrets, hits on pawns, kills. */
	static int32 NumShots;
	static int32 NumDestroyed;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	void BuildModel();
	/** An enemy in sight: for a bot the nearest, for the turret's own controller whoever shows up first (Controller.SeePlayer). */
	AActor* FindTarget() const;
	bool CanSee(const AActor* Target) const;
	/** Nobody mans it: TurretController, ASSentinelController. Answers whether it fires. */
	bool TickOwnMind(float DeltaSeconds);
	/** ASVehicle.GetBotError, in units: how far off its mark 65536 units ahead whoever isn't a player aims. */
	FVector GetAimError() const;
	void AimAt(const FRotator& Desired, float DeltaSeconds);
	/** With nobody in sight it looks about: every 2 to 5 seconds another way (TurretController, ASSentinelController, LinkTurretController: ScanRotation). */
	void LookAbout(float DeltaSeconds);
	/** Its trigger is pressed, or not, in this frame: shots, or an ion cannon's charge. */
	void TickTrigger(bool bPressed, AController* InstigatorController);
	/** The same for its other mode of fire. */
	void TickHeld(bool bPressed, AController* InstigatorController);
	void SetHolding(bool bNow);
	/** Where its shots point to, from there. */
	FVector GetShotDirection(const FVector& Muzzle, const AController* InstigatorController) const { return (GetMark(InstigatorController) - Muzzle).GetSafeNormal(); }
	void Fire(AController* InstigatorController);
	/** The shot of an ion cannon has met something, or gone all its way. */
	void FireBeam(const FVector& Muzzle, const FHitResult& Hit, AController* InstigatorController);
	FVector GetMuzzle() const;
	/** What the gun points at (ASVehicle.CalcWeaponFire): a player looks for it through the own eyes. */
	FVector GetMark(const AController* InstigatorController) const;
	/** The shot leaves it, and is let go: UT2004's code shows it. False: that cannot be. */
	bool Show(UArenaScriptEffects::ETurret What, const FHitResult* Hit = nullptr);
	/** UT2004's code shows the turret itself, or no longer: the model made here takes its place. */
	void SetByScript(bool bNow);
	void Wreck(AController* Killer);

	FArenaASTurretDesc Desc;
	int32 Team = 1;
	float Health = 500.f;
	bool bWrecked = false;
	bool bTurnedOff = false;
	bool bActiveTurret = true;
	FRotator AimRotation = FRotator::ZeroRotator;
	FRotator RestRotation = FRotator::ZeroRotator;
	float NextFireTime = 0.f;
	/** Shots since the trigger was pressed (WeaponAttachment.FlashCount), and since when it is held for one that takes its time. */
	uint8 FlashCount = 0;
	float HeldSince = -1.f;
	/** What is left of its shield, and when that was hit last. */
	float Energy = 0.f;
	float LastEnergyUse = -100.f;
	/** (ASVehicle.TakeDamage: one hit of an attacker at a time) */
	float LastDamageTime = -1.f;
	bool bWasManned = false;
	bool bTeamLocked = false;
	TWeakObjectPtr<AController> LastDamager;
	/** UT2004's kind of the damage that it took last. */
	FString LastDamageType;
	/** Where it looks with nobody in sight, and until when; a sentinel gets level before it closes. */
	FRotator ScanRotation = FRotator::ZeroRotator;
	float NextScanTime = 0.f;
	bool bLevels = false;
	bool bByScript = false;
	bool bOrdered = false, bOrderedFire = false, bOrderedAlt = false;
	/** The other mode of fire is on; its trigger has been let go since it was last (WeaponFire.bWaitForRelease). */
	bool bHolding = false, bAltReleased = true;
	/** So many others feed its beam. */
	int32 HeldLinks = 0;
	float NextHeldTime = 0.f;
	/** What is left for the shield (Ammo_BallTurret). */
	int32 HeldPower = 0;
	TWeakObjectPtr<class AArenaLinkBeam> HeldBeam;
	/** What the beam does. */
	FArenaLinkFire Link;
	FVector OrderedAim = FVector::ZeroVector;
	float NextTargetTime = 0.f;
	TWeakObjectPtr<AActor> Target;
	/** TurretController's states: it looks about, it fires at whom it sees, it goes on firing where it saw them last. */
	enum class EMind : uint8 { Searching, Engaged, Waiting };
	EMind Mind = EMind::Searching;
	float NextMindTime = 0.f;
	FVector LastSeen = FVector::ZeroVector;
	TWeakObjectPtr<AArenaCharacter> Gunner;
	TMap<TWeakObjectPtr<AActor>, bool> GunnerHidden;
	/** Where he was when he got in. */
	FVector GunnerCame = FVector::ZeroVector;
	float EnterTime = 0.f;
	FTransform HomeTransform;
	TWeakObjectPtr<class AArenaAS_Objective> LinkedObjective;

	void ShowRider();

	UPROPERTY(VisibleAnywhere) TObjectPtr<UCapsuleComponent> Solid;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> BaseComp;
	UPROPERTY() TObjectPtr<USceneComponent> SwivelRoot;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> SwivelStatic;
	UPROPERTY() TObjectPtr<USkeletalMeshComponent> SwivelSkel;
	UPROPERTY() TObjectPtr<USceneComponent> GunRoot;
	/** Who mans it, if he is to be seen. */
	UPROPERTY() FArenaRider Rider;
	/** What he sits on: it points where the turret does, also when UT2004's scripts draw that. */
	UPROPERTY() TObjectPtr<USceneComponent> RiderRoot;
	UPROPERTY() TObjectPtr<USkeletalMeshComponent> GunComp;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> StandIn;
	UPROPERTY() TObjectPtr<USoundBase> FireSoundAsset;
	UPROPERTY() TObjectPtr<USoundBase> OpenCloseSoundAsset;
	UPROPERTY() TObjectPtr<USkeletalMeshComponent> BaseSkel;
	UPROPERTY() TObjectPtr<AArenaAS_TurretController> AutoController;

	// sentinel deployment: 0 closed, 1 opening, 2 open, 3 closing
	int32 DeployState = 0;
	float DeployStateTime = 0.f;
	float DeployEndTime = 0.f;
	float LastTargetTime = -100.f;
	void SetDeployState(int32 NewState);
	/** Plays a sequence of the turret's meshes' own animation sets ("Open", "IdleOpen" ...) on gun, base and swivel. */
	float PlayTurretAnim(const TCHAR* Seq, bool bLoop, float Rate = 1.f);
};

namespace ArenaASTurret
{
	/**
	 * The turret a UT2004 Assault vehicle factory places ("ASVehicleFactory_SentinelFloor" ...; VehicleClass /
	 * VehicleClassStr resolved through the UScript loader), from the stock class defaults. False for factories of
	 * other vehicles (ONS vehicles: UArenaRules_AS spawns those as our vehicles) or when the classes are missing.
	 */
	OPENUT2K4_API bool DescribeFactory(const FString& FactoryClass, const FString& VehicleClassOverride, FArenaASTurretDesc& Out);
	/** The stock kill line of the turret's damage type, the turret named as the killer ("%o was killed by %k." without one). */
	OPENUT2K4_API FString KillText(const FArenaASTurretDesc& Desc, const FString& Victim);
}
