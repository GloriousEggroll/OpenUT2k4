#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "ArenaScriptEffects.generated.h"

class AArenaAS_Turret;
class ACharacter;
class USceneComponent;
class FUSParms;
struct FArenaAnimNotify;
struct FArenaDrive;
struct FHitResult;
struct FUSObject;

/** What an effect is told that a trigger keeps as long as it is held (UArenaScriptEffects::Keep): the beams of the painter and of the mine layer. */
struct FArenaKeptEffect
{
	/** Who holds it (null: nobody here), and where the gun ends as it is seen. */
	const AActor* Shooter = nullptr;
	FVector Muzzle = FVector::ZeroVector;
	/** Properties of it that are places ("EndEffect"; ours, cm) or numbers ("TargetState"). Those that its class does not have do not matter. */
	TArray<TPair<FName, FVector>, TInlineAllocator<2>> Places;
	TArray<TPair<FName, int32>, TInlineAllocator<2>> Numbers;
	/** Functions of it to call with a yes or no ("SetStatus"). */
	TArray<TPair<FName, bool>, TInlineAllocator<1>> Calls;
};

namespace ArenaRagdoll
{
	struct FThrow;
}

/**
 * UT2004's effects by its own code: what a rocket, a bullet, a shock combo ... shows and plays where it ends is in the script of
 * its class (Projectile.HitWall and Explode, HitEffect, xScorch ...), which the player's game files hold. It runs here in a small
 * script world of our side (UScript/UScriptWorld.h), whichever way the game itself is played: alone, hosted or on a server.
 * That way the effects of vehicles, turrets, monsters and mods come out right too, and nothing of it is copied by hand. A vehicle's
 * gun is an actor of its own in UT2004, whose class shows its flash, its tracers or beams and where they end.
 *
 * Only effects run here: a projectile exists for the moment of its end, and nothing that would take part in the game is spawned
 * or hurt. Damage and whatever else counts stays with our own code. In the game of a server only simulated functions run, as on
 * any client, for the rest comes from the server.
 *
 * What the scripts spawn is drawn by FUE2NetScriptVisuals; an effect without code of its own to run goes on without its script
 * actor. Projectors leave marks on the level (UArenaProjectorSubsystem).
 */
UCLASS()
class OPENUT2K4_API UArenaScriptEffects : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Null without UT2004's script packages. */
	static UArenaScriptEffects* Get(const UObject* WorldContext);

	/** An actor of a UE2 class ("XWeapons.RocketProj"). Places are ours (cm). */
	struct FActor
	{
		FString Class;
		FVector Location = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		FVector Velocity = FVector::ZeroVector;
		/** A pawn, or a server's vehicle. */
		const AActor* Instigator = nullptr;
		/** Values of its properties, as in a defaultproperties block ("Links", "2"), before any of its code runs. */
		TArray<TPair<FName, FString>> Values;
		/** When it was seen last (world seconds, negative: never): on a server UT2004 leaves out what nobody saw coming. */
		double LastSeen = 0.0;
		/** It is a server's: only its simulated functions run, and PostNetBeginPlay finds its values. */
		bool bFromServer = false;
		/** One that stays (Keep) runs as in the game itself, not as on a client: its class has code that is not simulated. */
		bool bAsGame = false;
	};

	/** What happens to a projectile. Each is a function of its class. */
	enum class EHappens : uint8
	{
		/** The level is in its way (HitWall). */
		Wall,
		/** Something else is: a player, a vehicle, another projectile (ProcessTouch). */
		Touch,
		/** Its time is up, or it was shot (Explode). */
		Explode,
		/** It comes to rest there (Landed). */
		Land,
		/** What was lying there goes off (BlowUp). */
		BlowUp,
		/** Its timer goes off (Timer). */
		Timer,
		/** A shock beam hits it (ShockProjectile.SuperExplosion). */
		Combo,
		/** Another one flows into it (BioGlob.MergeWithGlob). */
		Merge,
		/** It is gone, no more than that (Destroyed). */
		Gone
	};
	/** What became of it then: how its code left it. */
	struct FAfter
	{
		/** Its code is done with it: it destroyed itself, or would have, but it is for its server to do that (then it isn't bGone yet). */
		bool bEnds = false, bGone = false;
		/** It sticks to what it hit (SetBase) and goes where that goes. */
		bool bRides = false;
		/** cm/s. */
		FVector Velocity = FVector::ZeroVector;
		/** EPhysics of UE2, Actor.bBounce. */
		uint8 Physics = 0;
		bool bBounces = false;
		/** How it is turned and its Actor.DrawScale (0), where these are others now. */
		TOptional<FRotator> Turn;
		float DrawScale = 0.f;
		/** So long it stays from now on (s), 0: as long as before. */
		float LifeSpan = 0.f;
		/** In that time its timer goes off (s), 0: it has none. */
		float Timer = 0.f;
	};
	/**
	 * Shows and plays what a projectile does then. Normal: of the wall it hits, or the way out of what it hits. Other: whom it
	 * touches. bGoesOn: the projectile isn't over (a grenade bounces, slime sticks); its script actor waits for the next time,
	 * and Held stands for it. False: its class cannot be run, the caller shows something itself.
	 */
	bool RunProjectile(const FActor& Projectile, EHappens What, const FVector& Normal, const AActor* Other, bool bGoesOn, int32& Held, FAfter* After = nullptr);
	/** That projectile is gone without a word, and with it all that its code has fixed to it (a gun or an effect that is kept: all it shows). */
	void Drop(int32& Held);
	/** That projectile is there now (cm), and with it what its code has fixed to it. */
	void Carry(int32 Held, const FVector& Location);
	/** One of its properties has another value now, given as in a defaultproperties block. */
	void SetValue(int32 Held, FName Property, const FString& Value);

	/**
	 * The same for a script world that has the projectile's actor itself: puts it where it is Now and runs its function (Gone is for
	 * that world to do). Other: null if there is none but the level.
	 */
	static FAfter Happen(FUSObject& Projectile, const FActor& Now, EHappens What, const FVector& Normal, FUSObject* Other, FUSObject& Level);

	/** A function of an actor with vectors or numbers for parameters: AimAt(HitLocation, HitNormal), SetScale(1.5). They are given in units of UE2. */
	struct FCall
	{
		FName Function;
		TArray<FVector> Vectors;
		TArray<float> Numbers;
	};
	/** Spawns an effect, and calls these functions of it. False: its class cannot be run. */
	bool Spawn(const FActor& Actor, TConstArrayView<FCall> Then = {});
	static bool SpawnAt(const UObject* WorldContext, const FString& Class, const FVector& Location, const FRotator& Rotation, const AActor* Instigator = nullptr);

	/** Asked in every frame, after everything has moved. False: nobody tells it anything any more, it goes on by itself. */
	using FTell = TFunction<bool(FArenaKeptEffect&)>;
	/**
	 * The same for an effect that stays and is told all the time what it needs. Only its simulated functions run, as on a client. Held
	 * stands for it until its code has ended it (IsKept) or Drop does. False: its class cannot be run.
	 */
	bool Keep(const FActor& Actor, int32& Held, FTell&& Tell);
	bool IsKept(int32 Held) const;
	/** Tells it a last time what it needs. */
	void LetGo(int32& Held);

	/** A gun on a vehicle (Onslaught.ONSWeapon) as it is now. */
	struct FGun
	{
		FString Class;
		/** What shows it, whose bones its script asks for. And the vehicle it is on, or the seat it belongs to. */
		USceneComponent* Body = nullptr;
		const AActor* Vehicle = nullptr;
		/** Where it aims: a way, and the place that lies there. */
		FVector Direction = FVector::ForwardVector, Target = FVector::ZeroVector;
		/** Its barrel points at that place (ONSWeapon.bCorrectAim): it neither turns there still nor has come to one of its limits. */
		bool bOnTarget = true;
		int32 Team = 0;
		/** Which of its two barrels shoots (1, -1; 0: as its class says), and how high the sound of its release is. */
		double Side = 0.0;
		float Pitch = 1.f;
		/** Where it differs from its class ("WeaponFireAttachmentBone", "Dummy02"). */
		TArray<TPair<FName, FString>> Values;
	};
	enum class EFires : uint8
	{
		/** It is there and does nothing yet. What it shows warms up meanwhile, as in UT2004, so this comes with the vehicle. */
		Ready,
		/** A shot leaves it (OwnerEffects): its flash, its tracer, its sound. What it hits at once is at Target. */
		Shot,
		/** The same for its other mode. */
		AltShot,
		/** A shot hits something at Target that is no player (SpawnHitEffects). */
		Hit,
		/** Its trigger is held and it charges, it is fully charged, and it shoots what it has got (ONSRVWebLauncher, ONSPRVRearGun). */
		Charge,
		Charged,
		Release,
		/** It fires no more (ClientStopFire). */
		Stop
	};
	/**
	 * Shows and plays what a gun does. Held stands for its script actor, which stays as long as the gun, for what it shows is attached to
	 * its body (Drop). Normal, Other: of what is hit. False: its class cannot be run.
	 */
	bool RunGun(const FGun& Gun, EFires What, int32& Held, const FVector& Normal = FVector::ZeroVector, const AActor* Other = nullptr);
	/**
	 * Runs a function without parameters of a gun's class ("SpawnTargetBeam"), as the game itself does, not a client: what it shows and plays by code
	 * that is not simulated. Its timers go on as a client's. False: it cannot be run.
	 */
	bool TellGun(const FGun& Gun, FName Function, int32& Held);
	/** Puts a gun's script actor where the gun is, and aims it (in UT2004 the engine does that). */
	static void Aim(FUSObject& Gun, const FGun& Now);

	/**
	 * A vehicle, or what is left of it, blows up (ONSVehicle.ClientVehicleExplosion, ASVehicle.Explode, ONSStationaryWeaponPawn.ClientTrigger).
	 * bGone: nothing is left. False: it cannot be run. bHides: its code has hidden it.
	 */
	bool Explode(const AActor& Vehicle, bool bGone, bool* bHides = nullptr);
	enum class ETurret : uint8
	{
		/** It is there. */
		Ready,
		/** A shot leaves it (its weapon's attachment: ThirdPersonEffects): its flash and the animation, a machine gun's tracers, shells, hits and hum. */
		Shot,
		/** Its trigger is let go. */
		Stop,
		/** An ion cannon gathers its charge, or is let go before it has it (FM_Turret_IonCannon_Fire). */
		Charge, Release,
		/** Its other mode of fire is on, or no longer: the hum of a link turret's beam (which AArenaLinkBeam shows), a ball turret's shield. */
		Hold, LetGo,
		/** That shield takes a hit. */
		Parry,
		/** A sentinel opens or closes, once it can (ASVehicle_Sentinel.bActive). */
		Open, Close,
		/** It is destroyed (PlayDying): nothing is left of it. */
		Dies,
		/** It goes without a word. */
		Gone
	};
	/**
	 * A turret of Assault shows itself: the code of its class makes its base and its swivel, turns them with it and opens a sentinel, and that
	 * of its weapon's attachment shows its shots. Where it is and aims is read from it in every frame. Hit: what the shot of a gun that hits at
	 * once has met (null: it is none). False: its class cannot be run, so ours has to show something.
	 */
	bool RunTurret(const AArenaAS_Turret& Turret, ETurret What, const FHitResult* Hit = nullptr);
	/** It does so now. False for one whose code has failed meanwhile. */
	bool ShowsTurret(const AArenaAS_Turret& Turret) const;
	/** A sentinel is done with opening or closing. */
	bool IsTurretSettled(const AArenaAS_Turret& Turret) const;
	/** It was damaged: what glows on it (ASVehicle.TakeDamage), and where a link turret's shield was hit, if it was (DoShieldEffect). */
	void HitTurret(const AArenaAS_Turret& Turret, const FString& DamageType, const FVector* Shield);

	/**
	 * How a vehicle is driven, told in every frame: the code of its class shows its dust, its exhaust and its trails, and lets a Manta jump
	 * (Vehicle.DrivingStatusChanged, Tick; ArenaVehicleDrive.h). Not for one whose code runs in another script world (a mod's, on a server).
	 * False: nobody drives it, or its class cannot be run.
	 */
	bool Drive(const AActor& Vehicle, const FArenaDrive& Now);
	/** The bones that this code has turned (Actor.SetBoneRotation: a Cicada's engines), each in its own frame. Null: none. */
	const TMap<FName, FQuat>* GetTurns(const AActor& Vehicle) const;

	/** How much of its health a vehicle has left (1: all, 0 for a wreck): it smokes below a half, and burns below a quarter (ONSVehicle.DamagedEffect). */
	void SetHealth(const AActor& Vehicle, float Share);
	/** What the fire on a vehicle takes from its health in a second (0: it does not burn). */
	float GetFireDamage(const AActor& Vehicle) const;
	/** A vehicle hits something so hard that it is damaged: the sound of it (ONSVehicle.TakeImpactDamage). */
	void Bump(const AActor& Vehicle);
	/** How a vehicle goes to pieces, and what it does to others then: the defaults of its class of UT2004 and of its KarmaParams, in units of UE2. */
	struct FWreckRules
	{
		/** The impulse and the angular impulse of its explosion, least and most (DestructionLinearMomentum, DestructionAngularMomentum). */
		FVector2D Throw = FVector2D::ZeroVector, Spin = FVector2D::ZeroVector;
		/** VehicleMass (UE2 counts 100 for one when it throws it), and how hard it is to turn (KInertiaTensor). */
		float Mass = 1.f;
		FVector Inertia = FVector::OneVector;
		float LinearDamping = 0.f, AngularDamping = 0.f, GravityScale = 1.f;
		/** KMaxAngularSpeed, in radians. */
		float MaxSpin = 10.f;
		/** LevelInfo.KarmaTimeScale: Karma's time runs that much slower than the game's. */
		float TimeScale = 0.9f;
		/** HealthMax, and at how much nothing is left of it (DisintegrationHealth). */
		float Health = 300.f, LeastHealth = -50.f;
		/** Of its explosion (HurtRadius). */
		float Damage = 100.f, Radius = 300.f, Momentum = 60000.f;
		/** What it hits this fast (KImpactThreshold) damages it, in each of the next ImpactTicks frames that slows it down by more than ImpactSlowing. */
		float ImpactSpeed = 1000000.f, ImpactSlowing = 5000.f, ImpactDamage = 0.0003f;
		int32 ImpactTicks = 10;
		/** Seconds between two explosions of a wreck that hits something. */
		float ImpactPause = 0.1f;
		/** It has tracks (ONSTreadCraft), which still hold it, or rotors (ONSChopperCraft). */
		bool bTracks = false, bRotors = false;
	};
	bool GetWreckRules(const AActor& Vehicle, FWreckRules& Out);
	/** How one of our vehicles moves by the class that it is of there. */
	bool GetVehicleRules(const AActor& Vehicle, struct FArenaVehicleRules& Out);
	/** By which class of UT2004 the scripts know a pawn or a vehicle of ours. */
	static FString GetClassOf(const AActor& Pawn);
	/** Where it is for UT2004, and which way it points. */
	static void GetPlaceOf(const AActor& Pawn, FVector& OutLocation, FRotator& OutRotation);
	/** The missile that somebody steers, as RedeemerWarhead.UpdateRocketAcceleration leaves it: its place and way, how it leans, and with that its scope. */
	static void PlaceWarhead(FUSObject& Object, const class AArenaGuidedWarhead& Warhead);
	/** What UT2004 calls a class of vehicles, or the pawn of a gunner's seat (VehicleNameString). Empty: it is not there. */
	FString GetVehicleName(const FString& Class);

	/** A hit on a player or a monster (Pawn.TakeDamage). */
	struct FWound
	{
		/** The kind of damage ("XWeapons.DamTypeRocket"), and what of it went through. */
		FString DamageType;
		float Damage = 0.f;
		FVector Location = FVector::ZeroVector, Momentum = FVector::ZeroVector;
		/** Whose shot it was. */
		const AActor* Instigator = nullptr;
		/** What the victim has left after it, and what it bleeds ("XEffects.xPawnGibGroup"). */
		float Health = 0.f;
		FString GibGroup;
	};
	/** What glows on a body (Actor.SetOverlayMaterial): a material ("XGameShaders.PlayerShaders.LinkHit") for so long. */
	struct FGlow
	{
		FString Material;
		float Seconds = 0.f;
	};
	/**
	 * Shows what a hit does to a body (xPawn.PlayHit): blood that splashes on the walls, and smoke, flames or sparks on the bone it
	 * struck, which stay there. The one that kills may tear off a leg, an arm, the head or all above the legs: those bones are gone then,
	 * and pieces of flesh fly. He cries, and flinches if that is to be seen. OutGlow is for the caller to show. False: it cannot be run.
	 */
	bool Wound(const ACharacter& Victim, const FWound& Wound, FGlow& OutGlow);
	/** The same as a server tells of it (xPawn.HitFX): there the blood is an actor of its own. */
	struct FHitFX
	{
		FString DamageType;
		FName Bone;
		FRotator Turn = FRotator::ZeroRotator;
		/** It tears off that part of him. */
		bool bSever = false;
	};
	bool ShowHits(const ACharacter& Victim, TConstArrayView<FHitFX> Hits, float Health, const FString& GibGroup);
	/** What hangs on From (blood, fire) hangs on To from now on: a player's own body is another actor when he is dead. */
	void HandOver(const AActor& From, const AActor& To);
	/** A hit has torn him apart, and that is shown. */
	bool IsTorn(const AActor& Body) const;
	/** Its own code has made it disappear (bHidden), as a blow does that leaves only pieces of a monster. */
	bool IsHidden(const AActor& Body) const;
	/** How long a dead body of that kind is there at most, and how many of those seconds it dissolves (xPawn.RagdollLifeSpan, DeResTime). */
	struct FBodyTimes
	{
		float Life = 13.f, Dissolve = 6.f;
	};
	FBodyTimes GetBodyTimes(const ACharacter& Body);
	/**
	 * It begins to dissolve (StartDeRes): one that is limp is lifted (ArenaRagdoll::Lift), and sparks come from its bones. OutSkins: the
	 * materials it has from now on. False: its code cannot be run.
	 */
	bool Dissolve(const ACharacter& Body, TArray<FString>& OutSkins);
	/** In every frame from then on (TickDeRes), with the seconds it still has: how much it glows (Actor.AmbientGlow). Hum: what is heard of it. */
	uint8 Fade(const ACharacter& Body, float Life, float DeltaSeconds, TWeakObjectPtr<class AArenaAmbientSound>& Hum);
	/** Nothing is left of it: no more sparks come. */
	void EndDissolving(const ACharacter& Body);
	/** Nothing is left of him but gibs, a cloud of blood and a sound (xPawn.SpawnGibs). False: it cannot be run. */
	bool Burst(const ACharacter& Victim, const FString& DamageType, const FString& GibGroup);
	/** What glows on a body from the moment that kind of damage has killed it (xPawn.PlayDying). */
	FGlow GetDeathGlow(const FString& DamageType);
	/** How it throws the body. */
	ArenaRagdoll::FThrow GetDeathThrow(const FString& DamageType);

	/**
	 * What stands for a pawn in the scripts, an object of its class: what it does with its body runs there (ArenaPawnAnim.h), and what is
	 * heard of it comes from there. Null: its class cannot be run.
	 */
	FUSObject* GetPawn(const ACharacter& Pawn);
	/** Runs a function of that class. False: it cannot be run. */
	bool RunPawn(const ACharacter& Pawn, FName Function, TFunctionRef<void(FUSParms&)> Fill);
	bool RunPawn(const ACharacter& Pawn, FName Function);
	/** One that the game itself runs, not the picture of a server's pawn (it is not simulated). */
	bool RunPawnAsGame(const ACharacter& Pawn, FName Function);
	bool RunPawnAsGame(const ACharacter& Pawn, FName Function, TFunctionRef<void(FUSParms&)> Fill);
	/** One of its animations comes to that event (Engine.AnimNotify): that is what makes a step. bAsGame: as above. */
	void TellPawn(const ACharacter& Pawn, const FArenaAnimNotify& Event, bool bAsGame = false);
	/** A step that its player hears of himself (xPawn.FootStepping): which sound it is depends on the ground, and on water. */
	void Step(const ACharacter& Pawn);
	/** xPawnSoundGroup.ESoundType. */
	enum class ECry : uint8 { Land, CorpseLanded, HitUnderWater, Jump, LandGrunt, Gasp, Drown, BreatheAgain, Dodge, DoubleJump };
	/** Plays what his kind sounds like then (xPawn.GetSound). Volume: of a landing, the others have their own. False: it cannot be run. */
	bool Cry(const ACharacter& Pawn, ECry What, float Volume = 0.f);
	/** His dead body strikes something there, at that speed (cm per second): Actor.KImpact, when it is faster than its KParams say. */
	void Strike(const ACharacter& Body, const FVector& At, const FVector& Speed, const FVector& Normal);
	/** His head comes out of the water, with breath for so many seconds left. */
	void Gasp(const ACharacter& Pawn, float Breath);

	/** Script actors that still run, and those run so far (for tests). */
	FString Describe() const;

	/** World seconds when it was on the screen last (FActor::LastSeen). */
	static double GetLastSeen(const AActor& Actor);

	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual bool IsTickable() const override { return Scripts.IsValid(); }
	virtual TStatId GetStatId() const override;

private:
	class FScripts;
	TSharedPtr<FScripts> Scripts;
	bool bTried = false;
	/** The script world, made with the first effect. */
	FScripts* GetScripts();
};
