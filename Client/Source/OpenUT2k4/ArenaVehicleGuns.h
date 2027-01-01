#pragma once

#include "CoreMinimal.h"
#include "ArenaTypes.h"

class AArenaProjectile;

/** A gun of a vehicle as its class of UT2004 has it (Onslaught.ONSWeapon): cm, degrees and seconds. */
struct FArenaVehicleGun
{
	/** What its code does when it is fired, where that is more than ONSWeapon does. */
	enum class EKind : uint8
	{
		/** A projectile, or a hit at once. */
		Plain,
		/** ONSRVWebLauncher: the longer it is held, the more projectiles leave it side by side when it is let go. */
		Web,
		/** ONSPRVSideGun: mines, and a beam that sets them off. */
		Mines,
		/** ONSPRVRearGun: the longer it is held, the more its beam does when it is let go. */
		Charged,
		/** ONSAttackCraftGun: its other mode is a missile that follows what flies or hovers. */
		Missiles,
		/** ONSDualACSideGun: two that shoot together. The other button locks on a place, loads up to sixteen rockets and lets them go one after the other. */
		Volley,
		/** ONSDualACGatlingGun: its other mode is a decoy. */
		Decoys,
		/** ONSShockTankCannon: the other button holds a shield up before the vehicle. */
		Shield,
		/** ONSMASRocketPack: its rockets follow what is near to where it points. */
		Hunters,
		/** ONSMASCannon: what it hits blows up seconds later, again and again. It has to be put up first. */
		Implosion,
		/** ONSHoverTank_IonPlasma_Weapon: it shoots after it has been held so long; its other mode throws up who is near. */
		Ion,
		/** ONSArtilleryCannon: a camera that flies, and shells that come down where that sees. */
		Mortar
	};
	FString Class;
	EKind Kind = EKind::Plain;
	/** 0: its driver has it, else who sits there. */
	int32 Seat = 0;
	/** Where it is on the vehicle, what shows it ("SkeletalMeshes/ONSWeapons-A/PlasmaGun"), and how large (DrawScale). */
	FName At;
	FString Mesh;
	float Scale = 1.f;
	/** The bones that turn, the one its shots leave from, and the one who mans it sits on. */
	FName YawBone, PitchBone, FireBone, RiderBone;
	bool bLimitYaw = false;
	float YawFrom = 0.f, YawTo = 0.f, PitchLeast = -90.f, PitchMost = 90.f;
	/** Degrees a second; or at once, where who mans it looks. */
	float TurnRate = 270.f;
	bool bTurnsAtOnce = false;
	/** So much of the time to the next shot it cannot turn (FireIntervalAimLock). */
	float AimLock = 0.f;
	/** Its shots leave it so far before that bone, and so far to its right and its left by turns. */
	float FireOffset = 0.f, DualOffset = 0.f;
	/** They start where the vehicle ends. */
	bool bOffsetTrace = false;
	bool bInstant = false;
	/** Every shot goes where he looks, not where the gun points (bDualIndependantTargeting). */
	bool bShotsAim = false;
	/** Seconds between two shots, of each mode. */
	float Interval[2] = { 0.5f, 0.5f };
	/** Share of a unit vector that a shot goes astray by, at most. */
	float Spread = 0.f;
	/** How far it looks for what it aims at. */
	float AimRange = 20000.f;
	/** Of a hit at once. */
	float DamageLeast = 6.f, DamageMost = 6.f, Range = 20000.f, Momentum = 0.f;
	FString DamageType;
	/** What it shoots by mode, and by team where that matters (TeamProjectileClasses). */
	FString Projectile[2], TeamProjectile[2];
	/** How long it can be charged, and what comes of it: the least share of the damage, or how many projectiles and at which angle. */
	float MostHold = 0.f, LeastShare = 0.f;
	float FewestShots = 1.f, MostShots = 1.f, Fan = 0.f, InheritsVelocity = 0.f;
	/** The least cosine at which it finds a mine of its own, or something to follow (MinAim). */
	float LeastAim = 1.f;
	/** Volley: how many rockets it loads. Shield: how much that takes at most and when it is new, how much comes back in a second, and how long after it was up. */
	int32 MostLoaded = 0;
	float MostShield = 0.f, FirstShield = 0.f, ShieldComesBack = 0.f, ShieldWaits = 0.f;
	/** Of the blasts that follow a hit, or of the wave (BlastRadius, cm; ShockMomentum, cm/s). */
	float BlastRadius = 0.f, WaveSpeed = 0.f;
	/** Mortar: a shell's speed by how strongly it is shot (MinSpeed, MaxSpeed), and by how much more its flight is reckoned (TrajectoryErrorFactor), all cm/s. */
	float LeastSpeed = 0.f, MostSpeed = 0.f, SpeedError = 0.f;
	/** The step that flight is reckoned in, and at which share of it a shell splits (s; ExplodePointInTrajectory). */
	float FlightStep = 0.3f, SplitsAt = 0.8f;
	/** A bot waits so long until it shoots the next camera. */
	float CameraWait = 5.f;
	/** It plays "Fire" at this rate with every shot (0: it does not). */
	float FireAnimRate = 0.f;
	bool bShowsCharge = false;
	/** What a bot can expect of each mode (AIInfo). */
	bool bOnRelease[2] = { false, false };
	FArenaViewShake Shake;

	FString GetProjectile(int32 Mode, int32 Team) const;
	/** Whether that button shoots at once (the first of ONSPRVSideGun lays mines). */
	bool IsInstant(int32 Mode) const { return bInstant && !(Kind == EKind::Mines && Mode == 0) && !(Kind == EKind::Decoys && Mode == 1); }
	bool IsHeld() const { return Kind == EKind::Web || Kind == EKind::Charged; }
};

/** A seat of a vehicle (Vehicle, ONSWeaponPawn). */
struct FArenaVehicleSeat
{
	/** The class of the seat, or that of the vehicle for its driver's. */
	FString Class;
	/** Its gun, INDEX_NONE without. */
	int32 Gun = INDEX_NONE;
	/** Its second one, that shoots with it (Volley) or in its place once the vehicle has been put up (Implosion). */
	int32 SecondGun = INDEX_NONE;
	/** The gun has its other mode, too (bHasAltFire); else that button may zoom, so far. */
	bool bOtherMode = false;
	float MostZoom = 0.f;
	/** Its camera (TPCamLookat turns with the seat, TPCamWorldOffset does not). */
	FVector CameraLookAt = FVector::ZeroVector, CameraAbove = FVector::ZeroVector;
	float CameraDistance = 1200.f;
	/** What a shot does to the vehicle (FireImpulse, AltFireImpulse), in UT2004's units. */
	FVector Recoil[2] = { FVector::ZeroVector, FVector::ZeroVector };
	/** What the blast of an explosion does to who sits there (DriverDamageMult). */
	float DriverDamage = 1.f;
	/** Where one gets in from (EntryPosition, EntryRadius). */
	FVector Entry = FVector::ZeroVector;
	float EntryRadius = 200.f;
	/** Its guns' class says how the pawn's bones are asked for; the seat is on that bone of the vehicle. */
	FName At;
};

/** All guns and seats of a class of vehicles. */
struct FArenaVehicleArms
{
	TArray<FArenaVehicleGun> Guns;
	/** The first is its driver's. */
	TArray<FArenaVehicleSeat> Seats;
};

/** What a gun of a vehicle does at the moment. */
struct FArenaVehicleGunState
{
	/** Where it points (ONSWeapon.CurrentAim), in its own frame, and whether that is where he looks (bCorrectAim). */
	double Yaw = 0.0, Pitch = 0.0;
	bool bOnTarget = false;
	/** World seconds: it can shoot again, it can turn again. */
	double Ready = 0.0, Turns = 0.0;
	/** The side the last shot left it from. */
	double Side = 1.0;
	/** It is charged, since then. */
	bool bHeld = false, bFull = false;
	double Since = 0.0;
	/** What it hums meanwhile. */
	TWeakObjectPtr<class AArenaAmbientSound> Hum;
	/** The button that is down (-1: none). */
	int32 Mode = -1;
	/** Its script actor (UArenaScriptEffects::RunGun), and it has shot since the button went down. */
	int32 Script = 0;
	bool bFires = false;
	/** What those who have joined are told (ONSWeapon.FlashCount, HitCount, LastHitLocation): shots of this pull of the trigger and what they hit. */
	uint8 Shots = 0, Hits = 0, Charges = 0;
	FVector LastHit = FVector::ZeroVector;
	/** The mines that it has laid. */
	TSharedPtr<TArray<TWeakObjectPtr<AArenaProjectile>>> Mines;

	/** The animation that it plays, since when and how fast. */
	const TCHAR* Anim = nullptr;
	double AnimSince = 0.0;
	float AnimRate = 1.f;

	// ---- Volley
	/** What it has loaded, that it lets go, the next one then, and for whom. */
	int32 Loaded = 0;
	bool bEmpties = false;
	double NextOut = 0.0;
	TWeakObjectPtr<AController> For;
	/** Its rockets go there (bLocked, LockedTarget). */
	bool bLocked = false;
	FVector Locked = FVector::ZeroVector;
	/** The second gun has the next shot of a volley (bSkipFire). */
	bool bSecondNext = false;

	// ---- Shield
	float Shield = 0.f;
	bool bShieldUp = false;
	/** Since when it is down, when it was hit last, and how often. */
	double ShieldDown = 0.0, ShieldHit = -100.0;
	uint8 ShieldHits = 0;
	TWeakObjectPtr<AActor> ShieldActor;
	/** The blast about the vehicle comes then (ProximityExplosion). */
	double BlastAt = -1.0;
	TWeakObjectPtr<AController> BlastBy;

	// ---- Ion
	/** What it aims with while it is held (UArenaScriptEffects::Keep), and how often it has shot. */
	int32 AimLaser = 0;
	uint8 Beams = 0;
	/** The last thing it was asked to do is its other mode. */
	bool bOther = false;

	// ---- Mortar
	/** While its camera is out the gun points that way (ONSArtillery.CustomAim). */
	double AimYaw = 0.0;
	TWeakObjectPtr<class AArenaMortarCamera> Camera;
	/** How strongly it shoots (WeaponCharge), where the shell would come down, after how long, and whether the camera sees that. */
	float Power = 0.25f;
	FVector Mark = FVector::ZeroVector;
	float Flight = 0.f;
	bool bCanHit = false;
	/** What that was reckoned from last, when it was, and when the player was told that it cannot. */
	double MarkYaw = 1000.0, MarkPitch = 1000.0;
	float MarkPower = -1.f;
	double NextMark = 0.0, LastBeep = -100.0;
	/** What a bot remembers of its cameras (LastCameraLaunch, CameraAttempts). */
	double LastCamera = -100.0;
	int32 Attempts = 0;
};

namespace ArenaVehicleGuns
{
	/** The guns and seats of a class ("Onslaught.ONSPRV"). None, as long as UT2004's packages are not there. */
	OPENUT2K4_API const FArenaVehicleArms& Get(const FString& Class);
	/** What flies out of a gun, by its class. Null: there is no such class. */
	const struct FArenaProjectileParams* ReadProjectile(const FString& Class);
	/** Turns a gun to that place: At is what shows it, From where its shots leave it. */
	void Turn(const FArenaVehicleGun& Gun, FArenaVehicleGunState& State, const FTransform& At, const FVector& From, const FVector& Target, double Now, float DeltaSeconds);
}
