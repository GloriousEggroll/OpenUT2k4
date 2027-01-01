#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "ArenaRoads.h"
#include "ArenaTypes.h"
#include "ArenaArtVehicles.h"
#include "ArenaOverlay.h"
#include "ArenaScriptEffects.h"
#include "ArenaVehicleDrive.h"
#include "ArenaVehicleGuns.h"
#include "ArenaONS_Vehicle.generated.h"

struct FArenaHitInfo;
class UBoxComponent;
class USceneComponent;
class UStaticMeshComponent;
class UStaticMesh;
class UMaterialInterface;
class USpringArmComponent;
class UCameraComponent;
class UMaterialInstanceDynamic;
class AArenaCharacter;
class AArenaONS_VehicleSeat;
class AArenaONS_VehicleFactory;
class AArenaONS_PowerNode;
class AArenaNavGraph;

/** The Onslaught vehicle roster (original designs). */
UENUM()
enum class EArenaONS_VehicleType : uint8
{
	Wisp,        // light hover scout
	Dustrunner,  // 4-wheel buggy
	Bulwark,     // heavy tank with a turret
	Kestrel,     // flying gunship
	Caravan,     // multi-seat transport with a passenger turret
	/** What follows are classes of UT2004 that have been read as they are (ArenaArtVehicles::FindType). */
	Num UMETA(Hidden)
};

/** How a vehicle moves. */
enum class EArenaONS_DriveMode : uint8
{
	Wheeled,  // raycast suspension, steered wheels, lateral grip
	Tracked,  // raycast suspension, pivot steering
	Hover,    // hover thrusters, yaw follows the view, strafing
	Flyer,    // anti-gravity lift, free 3D movement
	Stands    // a gun that stands where the map has it (ONSStationaryWeaponPawn): it doesn't
};

/** Static description of a vehicle type. */
struct FArenaONS_VehicleSpec
{
	FString Name;
	FString Role;
	EArenaONS_DriveMode Mode = EArenaONS_DriveMode::Wheeled;
	float Mass = 700.f;
	/** Collision box half extents. */
	FVector HalfExtent = FVector(150.f, 85.f, 30.f);
	float MaxHealth = 300.f;
	/** Suspension / thruster ray origins (body local) */
	TArray<FVector> SuspensionPoints;
	float RestLength = 40.f;
	float WheelRadius = 35.f;
	/** Rest compression as a fraction of RestLength. */
	float RestCompression = 0.45f;
	float DampingRatio = 0.55f;
	/** Total gravity multiplier (world gravity * this). */
	float GravityScale = 1.5f;
	float MaxSpeed = 2000.f;
	float ReverseSpeed = 800.f;
	float Accel = 1500.f;
	float Brake = 2800.f;
	float LateralGrip = 7.f;
	/** deg / s */
	float YawRate = 100.f;
	float JumpSpeed = 0.f;
	/** Seconds from one jump to the next (ONSHoverBike.JumpDelay). */
	float JumpDelay = 3.f;
	float VerticalSpeed = 0.f;
	/** What the camera looks at (from the middle of the box, turning with the vehicle), how far above that and how far behind it is. */
	FVector CameraLookAt = FVector::ZeroVector;
	float CameraHeight = 180.f;
	float CameraDistance = 600.f;
	float RespawnTime = 15.f;
	/** Its guns and seats where UT2004's class of it is not there (GetArms). */
	FArenaVehicleArms Arms;
	/** Damage dealt to enemies run over. */
	float RoadkillSpeed = 750.f;
	/** Bots: how close they must get to the destination before leaving the vehicle. */
	float BotArriveRadius = 900.f;
	/** Bots stay inside and fight at the objective. */
	bool bBotStaysAtObjective = false;
	/** UE2 KarmaParams.KBuoyancy (0 for the stock vehicles: they sink) x the water volume's KBuoyancy, of gravity. */
	float KBuoyancy = 0.f;
	/**
	 * ONSVehicle bEnableProximityViewShake (ONSHoverTank: ViewShakeRadius 600 UU, ViewShakeOffsetMag (0.5, 0, 2) UU,
	 * ViewShakeOffsetFreq 7): players near the driven vehicle get a sine view offset. Radius in cm, 0 = off.
	 */
	float ProximityShakeRadius = 0.f;
	FVector ProximityShakeOffsetMag = FVector::ZeroVector;
	float ProximityShakeFreq = 0.f;
};

/** Per-tick control input for a vehicle seat (from the player's keys or the vehicle AI). */
struct FArenaONS_VehicleInput
{
	/** Forward (+) / back (-) */
	float Throttle = 0.f;
	/** Right (+) / left (-): steering for ground vehicles, strafing for hover / flyer */
	float Steer = 0.f;
	/** Up (+) / down (-) for the flyer */
	float Rise = 0.f;
	bool bFire = false;
	bool bAltFire = false;
	bool bJump = false;
	bool bUse = false;
	/** Yaw the hull should face (hover / flyer). */
	float DesiredYaw = 0.f;
	bool bHasDesiredYaw = false;
	/** World point the weapons aim at. */
	FVector AimPoint = FVector::ZeroVector;
	/** View rotation (camera / turret aim). */
	FRotator AimRotation = FRotator::ZeroRotator;
};

/**
 * Hosting for UT2004 clients (Net/UE2Server*): input of a remote player driving a vehicle or manning a seat (their
 * ServerDrive / VehicleFire calls). Returns true when it filled the input (then the vehicle uses it instead of the
 * player's keys or the AI). Unset outside hosting.
 */
OPENUT2K4_API extern TFunction<bool(const APawn* Seat, AController* Controller, FArenaONS_VehicleInput& OutInput)> GArenaONSExternalInput;

/**
 * Onslaught vehicle: a physics-simulated box with arcade raycast suspension / hover thrusters / lift, driven by
 * the possessing controller (players: keys polled through the player controller; bots: built-in driving AI).
 * The driver's character is hidden and attached while driving. Every other seat is an AArenaONS_VehicleSeat pawn.
 */
UCLASS()
class OPENUT2K4_API AArenaONS_Vehicle : public APawn
{
	GENERATED_BODY()

public:
	AArenaONS_Vehicle();

	/** Tuning of a type; fitted to the imported / replacement model when that model is available (ArenaArtVehicles). */
	static const FArenaONS_VehicleSpec& GetSpec(EArenaONS_VehicleType Type);
	/** Tuning of a type for the procedural (false) or art (true) model. */
	static const FArenaONS_VehicleSpec& GetSpec(EArenaONS_VehicleType Type, bool bArtModel);
	static FString GetTypeName(EArenaONS_VehicleType Type);

	/** Where our actor of that type is when UT2004 puts its own there (cm): not with its bottom in the floor. */
	static FTransform GetSpawnPlace(const UWorld& World, EArenaONS_VehicleType Type, const FTransform& Place);
	/** Call right after SpawnActorDeferred (before FinishSpawning). */
	void InitVehicle(EArenaONS_VehicleType InType, int32 InTeam, AArenaONS_VehicleFactory* InFactory);

	const FArenaONS_VehicleSpec& GetSpec() const { return GetSpec(VehicleType, UsesArtModel()); }
	/** True when this vehicle shows the imported / replacement model (decided once, at spawn). */
	bool UsesArtModel() const;
	EArenaONS_VehicleType GetVehicleType() const { return VehicleType; }
	FString GetVehicleName() const { return GetSpec().Name; }
	int32 GetTeam() const { return Team; }
	/** A gun that stands: which node gives it power, and whose (-1: nobody's, nobody gets in). Another team makes it as good as new. */
	void SetPower(int32 NewTeam, const class AArenaONS_PowerNode* By);
	bool IsStand() const { return GetSpec().Mode == EArenaONS_DriveMode::Stands; }
	const class AArenaONS_PowerNode* GetPowerNode() const { return PowerNode.Get(); }
	float GetHealth() const { return Health; }
	float GetMaxHealth() const { return MaxHealth; }
	float GetHealthFraction() const;
	bool IsDestroyedVehicle() const { return bWrecked; }
	/** What the map's factory makes of it (ASVehicleFactory.VehicleSpawned). */
	struct FMapRules
	{
		/** 0: that of its class. */
		float Health = 0.f;
		/** LinkHealMult: how much of what link beams give it mends it; 0: nothing does. */
		float LinkHeal = 0.35f;
		/** Nobody can hurt it before somebody has driven it. */
		bool bProtected = false;
		/** When it is lost those in it are thrown out alive. */
		bool bEjects = false;
		/** Who destroys it gets 5 points. */
		bool bScores = false;
		/** Only its team gets in (bTeamLocked), until somebody has got in (bEnterringUnlocks). */
		bool bLocked = true;
		bool bUnlocks = true;
	};
	/** What bots know of its class. */
	struct FBotData
	{
		/** Vehicle.MaxDesireability; ObjectiveGetOutDist (cm); its cylinder, which roads have to be wide enough for. */
		float Desireability = 0.5f, GetOutDist = 2000.f;
		FArenaRoads::FBody Body = { 120.f, 50.f };
	};
	const FBotData& GetBotData() const;
	/** How much a bot of that team wants it, 0: not at all (Vehicle.BotDesireability). */
	float GetBotRating(int32 ForTeam, bool bDefends) const;
	/** After InitVehicle. */
	void SetMapRules(const FMapRules& New);
	/** A link beam of that team mends it; Mend: by so much, false: there is nothing to mend (Vehicle.TeamLink, HealDamage). */
	bool CanMend(int32 ByTeam) const { return MapRules.LinkHeal > 0.f && !bWrecked && Health > 0.f && ByTeam >= 0 && Team == ByTeam; }
	bool Mend(int32 Amount, AController* Healer);
	/** The chassis of the art model, null with the procedural one. */
	const UMeshComponent* GetBodyMesh() const;
	struct FArenaVehicleState GetState() const;
	/** Its guns and seats, by its class of UT2004. */
	const FArenaVehicleArms& GetArms() const;
	/** The gun of a seat, INDEX_NONE without; what it does at the moment; and how far it is charged (ONSWeapon.ChargeBar). */
	int32 GetGunOf(int32 Seat) const;
	const FArenaVehicleGunState* GetGunState(int32 Gun) const { return Guns.IsValidIndex(Gun) ? &Guns[Gun] : nullptr; }
	float GetCharge(int32 Gun) const;
	/** Where a gun is, where its shots leave it (its fire bone), and the way it points. */
	FTransform GetGunFrame(int32 Gun) const;
	FVector GetFirePlace(int32 Gun) const;
	FVector GetGunAim(int32 Gun) const;

	// ---- what only some vehicles have (ArenaVehicleSpecial.cpp)
	/** ONSMobileAssaultStation: its big gun is down, comes up, is up or goes down again; it cannot move but in the first. */
	enum class EPutUp : uint8 { No, Unfolds, Yes, Folds };
	EPutUp GetPutUp() const { return PutUp; }
	/** The animation that it plays itself, and since when. Null: none. */
	const TCHAR* GetBodyAnim(double& OutSince) const { OutSince = BodyAnimSince; return BodyAnim; }
	/** What an ion tank aims with while it is charged. False: it isn't. */
	/** How long an animation of that gun is (INDEX_NONE: of the vehicle itself), in seconds. */
	double GetAnimLength(int32 Gun, const TCHAR* Anim) const;
	bool GetLaser(int32 Gun, FVector& From, FVector& To) const;
	/** A ball of its own has hit its shield: that blasts all about it (ONSShockTankCannon.ProximityExplosion). */
	void BlastAround(int32 Gun, AController* By);
	/** Its shield is hit. Returns what that has taken. */
	float HitShield(int32 Gun, float Damage, AController* By);
	/** The camera of its gun is gone, or shot down. */
	void LoseCamera(const class AArenaMortarCamera& Camera, int32 Gun);
	class AArenaMortarCamera* GetMortarCamera() const;
	/** Where the gun shall point while that is out, and how strongly it shoots (ServerAim, ServerSetWeaponCharge). */
	void AimMortar(double Yaw) { SetMortar(&Yaw, nullptr); }
	void SetMortarPower(float Power) { SetMortar(nullptr, &Power); }
	/** What a missile that comes for it follows instead (VerifyLock). Null: nothing. And that one comes (IncomingMissile, ShouldTargetMissile). */
	AActor* GetLure(const AActor& Missile) const;
	void WarnOfMissile(AActor& Missile);
	AActor* GetAITarget() const { return AITarget.Get(); }

	/** The blades of a Scorpion are out (0: right, 1: left), or one has broken off. */
	bool AreBladesOut() const { return bBladesOut; }
	const FArenaVehicleArtRig& GetArtRig() const { return ArtRig; }
	/** When the blades of a Scorpion began to come out or go in; none: they never moved. */
	TOptional<double> GetBladesSince(bool& bOut) const { bOut = bBladesOut; return BladesSince >= 0.0 ? TOptional<double>(BladesSince) : TOptional<double>(); }
	bool IsBladeBroken(int32 Side) const { return bBladeBroken[Side == 0 ? 0 : 1]; }
	bool IsLocked() const { return bLocked; }
	/** Where the one in that seat sits, if he is to be seen. */
	TOptional<FVector> GetRiderPlace(int32 Seat) const { return Seat >= 0 && Seat < ArtRig.Riders.Num() ? ArtRig.Riders[Seat].GetSeat() : TOptional<FVector>(); }
	float GetSpeed() const;
	/** How it is driven, and its motion as Karma has it (cm and radians in a second of Karma's). */
	const ArenaKarma::FVehicle& GetSolver() const { return Solver; }
	const FArenaONS_VehicleInput& GetDriverInput() const { return Input; }
	FVector GetKarmaVelocity() const;
	FVector GetKarmaSpin() const;
	/** Vehicle.LastHornTime (the time of the world). */
	float LastHornTime = -100.f;
	bool bHornHeld[2] = { false, false };
	/** When it jumped last (the time of the world). */
	float GetLastJumpTime() const { return LastJumpTime; }
	AArenaONS_VehicleFactory* GetFactory() const { return Factory.Get(); }

	// ---- seats ----
	AArenaCharacter* GetDriverCharacter() const { return DriverChar.Get(); }
	AArenaCharacter* GetSeatCharacter(int32 Seat) const;
	AController* GetSeatController(int32 Seat) const;
	bool HasDriver() const { return DriverChar.IsValid(); }
	bool IsEmpty() const;
	int32 GetNumSeats() const { return GetArms().Seats.Num(); }
	/** First free seat (driver first), -1 if full. */
	int32 GetFreeSeat() const;
	/** Team rules: own team always; enemies only once the vehicle was driven (unlocked) and it is empty. */
	bool CanBeEnteredBy(const AArenaCharacter* Char) const;
	/** Put a character into a seat (its controller possesses the vehicle / seat pawn). */
	bool EnterSeat(AArenaCharacter* Char, int32 Seat);
	/** Its rider takes another seat (ServerChangeDriverPosition): a free one, or that of a bot, who gets his. */
	bool ChangeSeat(int32 From, int32 To);

	/** Vehicle.CheckForHeadShot: a shot that hits it there on that way hits its driver's head. */
	bool IsHeadShot(const FVector& Place, const FVector& Way) const;
	/**
	 * The point that a blast has to reach to hurt it: the middle of the boxes on its mesh (the smallest upright one around them all),
	 * as if the vehicle had no DrawScale. How much it hurts then goes by its Location. Measured on nine vehicles.
	 */
	FVector GetBlastMiddle() const;
	/** What a blast does to who sits in it (Vehicle.DriverRadiusDamage), and what else hurts him there (AdjustDriverDamage). */
	void HurtRiders(const FVector& Origin, float Damage, float Radius, float Momentum, AController* By, AActor* Causer, const FArenaHitInfo& Info);
	void HurtRider(int32 Seat, float Damage, AController* By, AActor* Causer, const FArenaHitInfo& Info);
	/** Somebody dies in his seat: he falls out of it. */
	void RiderDied(AArenaCharacter& Who);
	/** Leave a seat: the character is placed safely beside the vehicle and repossessed. Returns it. */
	AArenaCharacter* LeaveSeat(int32 Seat, bool bForced = false);
	void EjectAll();
	/** The match or the round is over: it stands still where it is, with who sits in it. */
	virtual void TurnOff() override;
	/** The camera goes farther back (1) or nearer (-1), and stays there for all of its kind (Vehicle.NextWeapon, PrevWeapon). */
	void MoveCamera(int32 Way);
	/** The pawn of a seat other than its driver's. */
	AArenaONS_VehicleSeat* GetSeatPawn(int32 Seat) const { return SeatPawns.IsValidIndex(Seat - 1) ? SeatPawns[Seat - 1].Get() : nullptr; }

	/** KAddImpulse: something pushes it there (UT2004's momentum; At in our world, zero: in its middle). */
	void Push(const FVector& Impulse, const FVector& At);
	/** Destroy with an explosion; occupants die with kill credit to Killer. */
	void Explode(AController* Killer, const FString& WeaponName);
	/** A hit by this kind of damage glows on it, if it is one of those that show it. */
	void ShowHit(const FString& DamageType);

	virtual float TakeDamage(float DamageAmount, struct FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser) override;
	virtual void FellOutOfWorld(const class UDamageType& DmgType) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual FVector GetPawnViewLocation() const override;
	virtual FRotator GetViewRotation() const override;

	// ---- used by the seat pawn ----
	/** What somebody in that seat does with its two buttons: he aims at that place, shoots, zooms, puts blades out. */
	void RunSeat(int32 Seat, AController* By, bool bFire, bool bAltFire, const FVector& AimPoint, float DeltaSeconds);
	/** Nobody is in that seat any more, or its buttons are let go. */
	void RestSeat(int32 Seat);
	/** What a bot in that seat does with the buttons (ChooseFireAt). Target: null, it has none. */
	void ChooseFire(int32 Seat, AController& Bot, AActor* Target, const FVector& AimPoint, bool& bOutFire, bool& bOutAltFire);
	/** The gun of that seat shoots where he looks (ONSWeapon.bCorrectAim): it neither turns there still nor is that beyond its limits. */
	bool IsOnTarget(int32 Seat) const;
	/** Computes the world point under the crosshair of a camera. */
	FVector TraceAimPoint(const FVector& ViewLoc, const FRotator& ViewRot, int32 Seat) const;
	/** Collision/visibility ignore list (self, seat pawn, riders). */
	void AddIgnoredActors(struct FCollisionQueryParams& Params) const;

	/** Debug: let the AI drive for a human driver (-ONSAutoDrive). */
	bool bDebugAutoDrive = false;

	// ---- components ----
	UPROPERTY(VisibleAnywhere) TObjectPtr<UBoxComponent> Body;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> VisualRoot;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> TurretRoot;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> BarrelRoot;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> RearTurretRoot;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> RearBarrelRoot;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USpringArmComponent> SpringArm;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UCameraComponent> Camera;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void PossessedBy(AController* NewController) override;
	virtual void UnPossessed() override;

	void BuildModel();
	UStaticMeshComponent* AddPart(USceneComponent* Parent, UStaticMesh* Mesh, const FVector& Loc, const FRotator& Rot, const FVector& SizeCm, UMaterialInterface* Material, bool bShadow = true);
	void UpdateTeamLook();
	/** Where its driver sees it from (ONSVehicle.SpecialCalcBehindView). */
	void UpdateCamera(float DeltaSeconds);
	/** How far behind it that is (cm), and is to be: TPCamDistance, DesiredTPCamDistance. */
	double CameraDistance = 600.0, CameraGoal = 600.0;
	/** Imported / replacement model (ArenaArtVehicles); false keeps the procedural model. */
	bool BuildArtModel();
	void PlayArtSound(const TCHAR* Path, const FVector& Location, float Volume = 1.f);
	/** Test harness (-ONSArtShowcase): camera cycling through the vehicle types. */
	void TickArtShowcase();

	// ---- simulation ----
	void GatherPlayerInput(APlayerController* PC, float DeltaSeconds);
	void GatherAIInput(AController* C, float DeltaSeconds);
	void SimulatePhysics(float DeltaSeconds);
	void UpdateWeapons(float DeltaSeconds);
	void UpdateRoadkill(float DeltaSeconds);
public:
	void UpdateVisuals(float DeltaSeconds);
protected:
	/** Its rules and its body by its class of UT2004 (SVehicle, KarmaParamsRBFull). */
	void StartKarma();
	/** Its mass, where that is, and how hard it is to turn, as its rules say. */
	void WeighBody();
	/** What it has hit damages it (ONSVehicle.TakeImpactDamage). */
	void TakeImpact(float DeltaSeconds);
	UFUNCTION()
	void OnHullHit(UPrimitiveComponent* HitComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit);
	/** Half the size of the box that it is moved as. */
	FVector GetHullExtent() const;
	/** It lies on its back (Vehicle.NeedsFlip), and somebody who looks that Way turns it over. True: so he cannot get in now. */
	bool NeedsFlip() const;
	bool FlipOver(const FVector& Way);

	// ---- AI ----
	bool FindAITarget(int32 Seat, const AActor* Current, AActor*& OutTarget, FVector& OutAimPoint) const;
	/** What a bot at the wheel shoots at in Onslaught before what FindAITarget found (Enemy, if it is one). nullptr: nothing else. */
	AActor* GetBotPriority(AController& Who, AActor* Enemy);
	/** Vehicle.ImportantVehicle, or artillery. */
	bool IsImportant() const;
	void RepathAI(const FVector& Destination);
	FVector GetAISteerTarget();

	UPROPERTY(Replicated) EArenaONS_VehicleType VehicleType = EArenaONS_VehicleType::Dustrunner;
	UPROPERTY(Replicated) int32 Team = ArenaTeam::None;
	UPROPERTY(Replicated) float Health = 300.f;
	UPROPERTY(Replicated) float MaxHealth = 300.f;
	FMapRules MapRules;
	UPROPERTY(Replicated) bool bLocked = true;
	/** Those of the seats from the second on. */
	UPROPERTY(Replicated) TArray<TObjectPtr<AArenaONS_VehicleSeat>> SeatPawns;
	/** Replicated so the HUD knows who drives. */
	UPROPERTY(Replicated) TObjectPtr<AArenaCharacter> ReplicatedDriver;

	TWeakObjectPtr<AArenaCharacter> DriverChar;
	TWeakObjectPtr<AArenaONS_VehicleFactory> Factory;
	/** Of a gun that stands: its node, when it is there again after somebody has destroyed it, and what is left until then. */
	TWeakObjectPtr<const class AArenaONS_PowerNode> PowerNode;
	double RestoreTime = 0.0;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> StandWreck;
	void Restore();
	void ShowWrecked(bool bNow);
	/** What its gunner has around him in a game of his own (HUDOverlay), and how wide his view of that is. */
	void ShowCabin(bool bNow);
	void FitCabin();
	UPROPERTY() TObjectPtr<class UPoseableMeshComponent> Cabin;
	bool bCabin = false;
	/** Where its gunner looks from. */
	FVector GetStandEye(const FRotator& View) const;
	/** Hidden state of the rider's attached actors before entering (restored on exit). */
	TMap<TWeakObjectPtr<AActor>, bool> DriverAttachedHidden;

	FArenaONS_VehicleInput Input;
	/** What each of its guns does, and the buttons that are held in each of its seats. */
	TArray<FArenaVehicleGunState> Guns;
	struct FButtons
	{
		bool bFire = false, bAltFire = false;
		/** The first one was pressed when that did something (Vehicle.bWeaponIsFiring). */
		bool bPulls = false;
		/** What a bot decided to do with them, and when it thinks again (Bot.SetCombatTimer). */
		bool bWill[2] = { false, false };
		float NextThought = 0.f;
		/** The mine that a bot waits for with its beam, and for whom (ONSSkyMine.WaitForCombo). */
		TWeakObjectPtr<AArenaProjectile> Mine;
		TWeakObjectPtr<AActor> MineFor;
		bool bSetOff = false;
	};
	TArray<FButtons> Buttons;
	/** A gun that is more than a gun: true, if this has done all that its buttons do. bFireNow, bAltNow: they have just been pressed, bAltLet: the other is let go. */
	struct FPull
	{
		bool bFire = false, bAlt = false, bFireNow = false, bAltNow = false, bAltLet = false;
	};
	bool RunSpecial(int32 Seat, int32 GunIndex, AController* By, FPull& Pull, const FVector& AimPoint, float DeltaSeconds);
	/** Where such a gun points, if that is not where he looks. */
	FVector GetSpecialAim(int32 GunIndex, const AController* By, const FVector& AimPoint) const;
	/** What goes on also without anybody in it. */
	void TickSpecials(float DeltaSeconds);
	void RestSpecial(int32 GunIndex);
	/** The driver's keys guide the camera, not the vehicle. */
	void SteerSpecial(float DeltaSeconds);
	void SetMortar(const double* Yaw, const float* Power);
	void RunPutUp(AController* By, FPull& Pull);
	void EndPutUp(bool bUp);
	void ShootVolley(int32 GunIndex, bool bAlt, AController* By);
	void FireBothOfVolley(bool bAlt, AController* By, bool bBoth);
	void SetShield(int32 GunIndex, bool bUp);
	void ShootImplosion(int32 GunIndex, AController* By, const FVector& From, const FVector& Way);
	void ThrowDecoy(int32 GunIndex, AActor& Missile, AController* By);
	void ShootIon(int32 GunIndex, AController* By);
	void ShootWave(int32 GunIndex, AController* By);
	bool ShootMortar(int32 GunIndex, bool bAlt, AController* By, const FVector& From, const FVector& Way);
	void MarkMortar(int32 GunIndex);
	FVector FindArc(int32 GunIndex, const FVector& From, const FVector& To, double Share);
	void DropCamera(int32 GunIndex);
	/** BestMode: which of its buttons a bot holds for that target (-1: neither), and whether it can shoot at it at all (CanAttack). */
	int32 ChooseSpecial(int32 GunIndex, AController& Who, AActor& Target);
	bool CanAttack(int32 GunIndex, const AController& Who, const AActor& Target);
	/** A bot in it stays where it is, for its gun. */
	bool StaysForSpecial(AController& Who);
	/** The gun of its driver, if that is of this kind. */
	int32 FindSpecial(FArenaVehicleGun::EKind Kind) const;
	AActor* FindHunted(int32 GunIndex, const AController* By, const FVector& From, const FVector& Way) const;
	/** Where a trace from there ends, at the latest where the fog hides everything. */
	FVector FindMark(const FVector& From, const FVector& Way) const;
	void PlayOf(int32 GunIndex, const FString& Sound, float Volume = -1.f, float Radius = -1.f, float Pitch = 1.f);
	void PlayAnimOf(int32 GunIndex, const TCHAR* Anim, float Rate = 1.f);
	EPutUp PutUp = EPutUp::No;
	int32 PutUpStage = 0;
	double PutUpSince = 0.0;
	/** What its chassis plays (a Scorpion's arms: BladesSince). */
	const TCHAR* BodyAnim = nullptr;
	double BodyAnimSince = 0.0;
	TWeakObjectPtr<AActor> WatchedMissile, IgnoredMissile;
	/** A bot: it shall put its shield up; it rises or sinks for its shots (Vehicle.Rise). */
	bool bWantsShield = false;
	double LastLockWords = -100.0;
	TOptional<float> AIRise;
	/** Runs a function of a gun's class (UArenaScriptEffects::TellGun), with a value for it. */
	void TellGun(int32 GunIndex, FName Function, const TCHAR* Property = nullptr, const FString& Value = FString());
	bool DescribeGun(int32 GunIndex, UArenaScriptEffects::FGun& Out, AController* By, const FVector& Direction, const FHitResult* Shot, float Pitch) const;
	/** What the code of its class shows of a gun. False: it cannot be run. */
	bool ShowGun(int32 GunIndex, UArenaScriptEffects::EFires What, AController* Instigator = nullptr, const FVector& Direction = FVector::ForwardVector, const FHitResult* Shot = nullptr, float Pitch = 1.f);
	/** ONSWeapon.AttemptFire, CeaseFire: a shot, or the charge begins; and the end of either. */
	void FireGun(int32 GunIndex, int32 Mode, AController* By, const FVector& AimPoint);
	void CeaseFire(int32 GunIndex, AController* By = nullptr);
	/** A hit at once from there (ONSWeapon.TraceFire), so much of it. */
	FHitResult TraceGun(int32 GunIndex, AController* By, const FVector& From, const FVector& Way, float Share = 1.f);
	/** Where its shots start that shall not begin inside the vehicle (bDoOffsetTrace). Size: that of a projectile. */
	FVector GetShotStart(const FVector& From, const FVector& Way, const FVector2D* Size) const;
	AArenaProjectile* ShootProjectile(int32 GunIndex, int32 Mode, AController* By, const FVector& From, const FVector& Way);
	/** What a shot does to the vehicle itself (ApplyFireImpulse). */
	void Recoil(int32 GunIndex, int32 Mode, const FVector& From, const FVector& Way);
	/** The blades of a Scorpion (ONSRV): out or in, since when, and which of them are broken. */
	void SetBlades(bool bOut);
	void RunBlades();
	bool bBladesOut = false, bBladeBroken[2] = { false, false };
	double BladesSince = -100.0, LastBladeSound[2] = { -100.0, -100.0 };
	float EnterTime = -100.f;
	float LastBoostTime = -100.f;
	float LastJumpTime = -100.f;
	/** It has just jumped; the code of its class of UT2004 shows how it is driven. */
	bool bJustJumped = false, bScriptDrives = false;
	/** Its dust, its exhaust, its trails. */
	void ShowDriving();
	/** How it moves (not set: nothing is known of it), and how far each of its wheels has rolled (degrees). */
	FArenaVehicleRules Karma;
	ArenaKarma::FVehicle Solver;
	bool bKarma = false;
	TArray<float> WheelSpins;
	/** It stands still, and for how long it does. */
	bool bAsleep = false;
	float StillFor = 0.f;
	FVector LastMoves = FVector::ZeroVector;
	/** ONSHoverBike: how long its jump still lifts it, and whether it ducks. */
	float JumpLeft = 0.f;
	bool bDucks = false;
	/** Somebody turns it over (SVehicle.Flip): how much longer, about which way. */
	float FlipLeft = 0.f;
	FVector FlipAxis = FVector::ZeroVector;
	/** Its motion in the frame before, and how many frames it is still damaged by what it has hit. */
	FVector LastVelocity = FVector::ZeroVector, LastSpin = FVector::ZeroVector;
	int32 ImpactTicksLeft = 0;
	bool bImpactDamage = false;
	/** Whom it runs over is his (Instigator). */
	TWeakObjectPtr<AController> LastDriver;
	float SteerVisual = 0.f;
	float WheelSpin = 0.f;
	bool bWrecked = false;
	bool bTurnedOff = false;
	bool bModelBuilt = false;
	/** What its fire has taken from its health and not yet been counted. */
	float FireDamage = 0.f;
	/** What glows on it (it is new, or was hit), and on each of its guns (its rider has double damage). */
	UPROPERTY(Transient) FArenaOverlay Overlay;
	UPROPERTY(Transient) TArray<FArenaOverlay> GunOverlays;
	void UpdateOverlays();
	/** It smokes and burns, and dies of the fire. */
	void UpdateFire(float DeltaSeconds);
	TWeakObjectPtr<AController> LastDamager;
	FString LastDamageWeapon;
	/** UT2004's kind of the damage that it took last: those inside die of it, too. */
	FString LastDamageType;
	float LastDamageTime = -100.f;
	bool bWasDriven = false;

	// ---- AI state ----
	FVector AIDestination = FVector::ZeroVector;
	FArenaDriveGoal AIGoal;
	/** The volumes that keep back others than it. */
	TArray<TWeakObjectPtr<AActor>> PassedVolumes;
	void PassVolumes();
	/** No road that is wide enough leads there; it stands and shoots at the objective. */
	bool bAINoWay = false, bAIHolds = false;
	/** It goes by the roads of the map: their author knows which drops and jumps it takes. */
	bool bAIOnRoad = false;
	/** World seconds until when its team's bots (TeamUseTime), or all bots (VehicleLostTime), leave it alone. */
	double TeamUseTime = 0.0, LostTime = 0.0;
	/** Its driver gets out, and for that long nobody of his team, or no bot at all, gets in (s). */
	void LeaveByRule(const TCHAR* Why, float TeamUse, float Lost);
	void DecideToLeave(AController& Who);
	TWeakObjectPtr<AArenaONS_PowerNode> AITargetNode;
	bool bAIAttackNode = false;
	float AINextDestTime = 0.f;
	float AINextRepathTime = 0.f;
	TArray<FVector> AIPath;
	int32 AIPathIndex = 0;
	float AIStuckTime = 0.f;
	float AIReverseUntil = 0.f;
	float AIReverseSteer = 0.f;
	int32 AIStuckCount = 0;
	float AINextTargetTime = 0.f;
	TWeakObjectPtr<AActor> AITarget;
	FVector AITargetAim = FVector::ZeroVector;
	FRotator AIAimRotation = FRotator::ZeroRotator;
	float AIDriveStartTime = 0.f;
	float AINextLogTime = 0.f;
	FVector AILastPos = FVector::ZeroVector;
	float AIProgressCheckTime = 0.f;
	float AISpaceClimbUntil = 0.f;
	int32 AIOrbitIndex = -1;
	float AINextSightTime = 0.f;
	bool bAINodeVisible = false;
	float AIOrbitBestDist = 0.f;
	float AIOrbitTime = 0.f;

	// ---- visuals ----
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> Parts;
	UPROPERTY() TArray<TObjectPtr<USceneComponent>> WheelRoots;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> TeamGlowParts;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> TeamPaintParts;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> ThrusterParts;
	int32 BuiltTeam = -2;
	/** Imported / replacement model (valid only when UsesArtModel()). */
	UPROPERTY() FArenaVehicleArtRig ArtRig;
	/** What shots meet of it. */
	UPROPERTY() TArray<TObjectPtr<UBoxComponent>> HitBoxes;
	/** The middle of all of them together, from its place and turned with it. */
	FVector BlastMiddle = FVector::ZeroVector;
	/** -1 undecided, 0 procedural, 1 art model. */
	mutable int8 ArtModelState = -1;
	/** Where its guns point (yaw and pitch of each), for clients. */
	UPROPERTY(Replicated) TArray<uint16> GunAims;
	bool bArtEngineOn = false;
	bool bArtDriverSeated = false;

	friend class AArenaONS_VehicleSeat;
	friend class UArenaRules_ONS;
};

/**
 * A seat of a vehicle other than its driver's, with a gun of its own (ONSWeaponPawn). Attached to the vehicle; the passenger's controller possesses it.
 */
UCLASS()
class OPENUT2K4_API AArenaONS_VehicleSeat : public APawn
{
	GENERATED_BODY()

public:
	AArenaONS_VehicleSeat();

	void InitSeat(AArenaONS_Vehicle* InVehicle, int32 InSeatIndex);
	/** The camera goes farther back (1) or nearer (-1). */
	void MoveCamera(int32 Way);
	AArenaONS_Vehicle* GetVehicle() const { return Vehicle; }
	int32 GetSeatIndex() const { return SeatIndex; }
	AArenaCharacter* GetRider() const { return Rider.Get(); }

	virtual void Tick(float DeltaSeconds) override;
	virtual FVector GetPawnViewLocation() const override;
	virtual FRotator GetViewRotation() const override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> Root;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USpringArmComponent> SpringArm;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UCameraComponent> Camera;

protected:
	UPROPERTY(Replicated) TObjectPtr<AArenaONS_Vehicle> Vehicle;
	int32 SeatIndex = 1;
	TWeakObjectPtr<AArenaCharacter> Rider;
	void UpdateCamera(float DeltaSeconds);
	double CameraDistance = 1200.0, CameraGoal = 1200.0;
	TMap<TWeakObjectPtr<AActor>, bool> RiderAttachedHidden;
	float EnterTime = -100.f;
	float AINextTargetTime = 0.f;
	TWeakObjectPtr<AActor> AITarget;
	FVector AITargetAim = FVector::ZeroVector;
	FRotator AIAim = FRotator::ZeroRotator;

	friend class AArenaONS_Vehicle;
};

/**
 * What is left of a destroyed vehicle when its model has a wreck mesh (ONSVehicle in its state VehicleDestroyed): it keeps its speed, is
 * thrown up and spun by its explosion, burns for 9 seconds, explodes again whenever it hits something hard enough to be damaged, and
 * when too little of it is left it goes to pieces.
 */
UCLASS()
class OPENUT2K4_API AArenaONS_VehicleWreck : public AActor
{
	GENERATED_BODY()

public:
	AArenaONS_VehicleWreck();

	/** Server: leave a wreck where the vehicle is and let it explode (nullptr if its model has no wreck mesh). Health: what the last hit left, 0 or less. */
	static AArenaONS_VehicleWreck* SpawnFor(AArenaONS_Vehicle* Vehicle, float Health, AController* Killer, const FString& WeaponName);

	virtual void Tick(float DeltaSeconds) override;
	virtual float TakeDamage(float DamageAmount, struct FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	EArenaONS_VehicleType GetVehicleType() const { return VehicleType; }

	UPROPERTY(VisibleAnywhere) TObjectPtr<UBoxComponent> Box;
	/** What the wreck is for Karma. Null: the box that the vehicle was. */
	const struct FArenaKarmaShape* Shape = nullptr;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UStaticMeshComponent> Mesh;

protected:
	virtual void BeginPlay() override;
	void BuildWreck();
	/** ONSVehicle.VehicleExplosion: hurts what is near, shows it, and throws the wreck that Way with this share of its impulse. */
	void Blast(const FVector& Way, float Share);
	UFUNCTION()
	void OnHit(UPrimitiveComponent* HitComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit);

	UPROPERTY(Replicated) EArenaONS_VehicleType VehicleType = EArenaONS_VehicleType::Dustrunner;
	FVector LaunchVelocity = FVector::ZeroVector;
	UArenaScriptEffects::FWreckRules Rules;
	/** The damage counts as this one's, done with that. */
	TWeakObjectPtr<AController> Killer;
	FString KillName;
	/** 0 and less, as UT2004 counts it. What its fire has taken and not yet been counted. */
	int32 Health = 0;
	float FireDamage = 0.f;
	/** Its motion in the frame before, how many frames it is still damaged by what it has hit, and the way that lies from there. */
	FVector LastVelocity = FVector::ZeroVector, LastSpin = FVector::ZeroVector;
	int32 ImpactTicksLeft = 0;
	FVector ImpactNormal = FVector::UpVector;
	double LastBlast = -1000.0;
	bool bGone = false;
};

/** Helpers shared by the ONS files. */
namespace ArenaONS
{
	/** Team of a controller's player state (-1 if none). */
	OPENUT2K4_API int32 TeamOfController(const AController* C);
	/** Effective team of a character: its controller's team, or the team of the vehicle it rides. */
	OPENUT2K4_API int32 TeamOfCharacter(const AArenaCharacter* Char);
	/** The vehicle (or seat's vehicle) a hidden rider character sits in, if any. */
	OPENUT2K4_API AArenaONS_Vehicle* GetRiddenVehicle(const AArenaCharacter* Char);
	/** Vehicle the controller currently drives or rides (vehicle pawn or seat pawn). */
	OPENUT2K4_API AArenaONS_Vehicle* GetControlledVehicle(const AController* C);
	/** Seat index the controller occupies (0 driver), -1 if none. */
	OPENUT2K4_API int32 GetControlledSeat(const AController* C);
	/** Hide / attach a rider, remembering the hidden state of its attached actors. */
	void HideRider(AArenaCharacter* Char, USceneComponent* AttachTo, const FVector& RelLocation, TMap<TWeakObjectPtr<AActor>, bool>& OutHidden);
	/** Restore a rider at a world location. */
	void RestoreRider(AArenaCharacter* Char, const FVector& Location, float Yaw, const TMap<TWeakObjectPtr<AActor>, bool>& Hidden);
	/** What somebody gets out of. */
	struct FExit
	{
		/** UT2004's class of the vehicle, and of the gunner's seat (empty: he drives it). */
		FString Vehicle;
		FString Seat;
		/** Where it is for UT2004, and how fast. */
		FVector Location = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		FVector Velocity = FVector::ZeroVector;
		/** Where he was when he got in. */
		FVector Entered = FVector::ZeroVector;
		const FString& GetClass() const { return Seat.IsEmpty() ? Vehicle : Seat; }
	};
	/** Where UT2004 lets him out: the middle of his body (PlaceExitingDriver of Vehicle and of ONSWeaponPawn). False: there is no room for him. */
	bool FindExit(const FExit& From, const AArenaCharacter& Who, FCollisionQueryParams Query, FVector& OutPlace);
	/** Whether UT2004's own class says where one gets out of it. */
	bool KnowsExits(const FExit& From);
	/** A place next to a vehicle's box, else above it: for one that UT2004 doesn't know, and for who must get out where there is no room. */
	FVector FindExitLocation(const AArenaONS_Vehicle* Vehicle, const AActor* IgnoreActor);
	/** True if the -ONS<Flag> debug switch is on the command line. */
	bool HasDebugFlag(const TCHAR* Flag);
}
