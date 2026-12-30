#pragma once

#include "CoreMinimal.h"
#include "ArenaCharacter.h"
#include "ArenaSounds.h"
#include "ArenaINV_Monster.generated.h"

class UMaterialInterface;

/**
 * The Invasion monster roster: the monsters of UT2004's Invasion (SkaarjPack), with our own names. Each one looks, sounds and fights
 * like its UT2004 counterpart (ArenaINV::GetMonsterDef).
 */
UENUM()
enum class EArenaINVMonsterType : uint8
{
	Gnashling,        // SkaarjPupae: crawling swarmer
	Razorwing,        // Razorfly: small flyer, bites
	Skyray,           // Manta: gliding flyer, stings
	Sputterpod,       // Krall: bolt thrower and staff fighter
	SputterpodElite,  // EliteKrall
	Whirrsting,       // Gasbag: floating, belches fireballs, punches
	Slagbrute,        // Brute: slow heavy, arm rockets, punches
	Slagtitan,        // Behemoth: tougher Brute
	Vaultfang,        // Skaarj: claws, spins, twin energy bolts
	FrostFang,        // IceSkaarj
	EmberFang,        // FireSkaarj
	Cindermaw,        // WarLord: boss, walks and flies, seeking rockets
	Count UMETA(Hidden)
};

/** Whose code it runs (the classes of SkaarjPack that have one of their own). */
enum class EArenaINVKind : uint8 { Pupae, Razorfly, Manta, Krall, Gasbag, Brute, Behemoth, Skaarj, WarLord };

/** What a monster fires. */
struct FArenaINVShot
{
	/** The class of its projectile, which says how it looks, sounds, flies and hurts. The values below are for when it is not there. */
	const TCHAR* UE2Class = nullptr;
	/** Where it leaves the monster (Monster.GetFireStart): ahead, to the right and up, UE2 units. */
	FVector From = FVector::ZeroVector;
	/** It follows its target (SeekingRocketProj.Seeking). */
	bool bSeeks = false;
	/** Projectile speed (cm/s). 0: it has none. */
	float Speed = 0.f;
	float Damage = 10.f;
	float DamageRadius = 0.f;
	float Size = 10.f;
	/** ArenaArtFX projectile style. */
	const TCHAR* Style = nullptr;
	const TCHAR* Name = TEXT("");
	/** Monster.FireSound. */
	const TCHAR* Sound = nullptr;
};

/** UT2004 look of a monster. */
struct FArenaINVVisual
{
	/** "SkeletalMeshes/SkaarjPack_rc/<Mesh>"; sequences are "Animations/SkaarjPack_rc/<Mesh>_<Seq>". */
	const TCHAR* Mesh = nullptr;
	const TCHAR* AnimPrefix = nullptr;
	/** Skin overrides per material slot (UT2004 Skins[]): "SkaarjPackSkins/Skins_<Name>" -> material, else texture. */
	const TCHAR* Skins[2] = { nullptr, nullptr };
};

/**
 * One type of monster (see ArenaINV::GetMonsterDef). The numbers are in UT2004's units, and read from its class; those here are for when
 * that is not there.
 */
struct FArenaINVMonsterDef
{
	const TCHAR* Name = TEXT("");
	/** The class of UT2004 it is. */
	const TCHAR* UE2Class = TEXT("SkaarjPack.Monster");
	EArenaINVKind Kind = EArenaINVKind::Pupae;
	float Health = 100.f;
	/** CollisionRadius, CollisionHeight: the distances its attacks go by are measured with those. */
	float Radius = 25.f, Height = 44.f;
	float GroundSpeed = 440.f, AirSpeed = 440.f, AccelRate = 2048.f, JumpZ = 340.f, Mass = 100.f, EyeHeight = 38.f;
	/** From one cylinder to the other. */
	float MeleeRange = 90.f;
	/** ScoringValue. */
	int32 Points = 1;
	float DodgeSkillAdjust = 0.f;
	/** Always in the air; bCanFly is also true for one who lands and takes off (bTryToWalk). */
	bool bFlying = false, bCanFly = false, bTryToWalk = false;
	bool bBoss = false, bMeleeFighter = true, bCanStrafe = true, bAlwaysStrafe = false, bCanDodge = true;
	/** TransientSoundVolume, TransientSoundRadius. */
	float SoundVolume = 0.6f, SoundRadius = 500.f;
	/** Ours, in cm: what it moves with. (Shots, projectiles and who runs into it meet the cylinder that it is in UT2004.) */
	float CapsuleRadius = 34.f;
	float CapsuleHalfHeight = 88.f;
	const TCHAR* MeleeName = TEXT("Claws");
	FArenaINVShot Shot;
	FArenaINVVisual Visual;
	/** Procedural stand-in colours (only without the UT2004 art). */
	FLinearColor BodyColor = FLinearColor::Gray;
	FLinearColor GlowColor = FLinearColor::Red;
};

/**
 * Invasion monster. Subclasses AArenaCharacter so the existing pipeline treats it like any other combatant: weapon traces /
 * projectiles hit its capsule (ECC_Weapon / ECC_Projectile block), damage goes through ArenaDamage -> ReceiveArenaDamage -> rules
 * ModifyDamage, deaths go through AArenaGameMode::Killed and the bots' enemy selection (TActorIterator<AArenaCharacter> +
 * AreOnSameTeam) picks it up without changes. It carries no weapons.
 *
 * What it does is what its class in UT2004's SkaarjPack does: Attack is that class's RangedAttack, and as there an attack is an
 * animation that at some point of its way strikes or fires (OnBodyEvent). Whoever is hurt flinches, and what he had begun is over.
 * When to attack and where to go is up to AArenaINV_MonsterController.
 *
 * Body: the UT2004 monster's vertex mesh on ACharacter's mesh component, placed like UE2 places it (mesh origin at the collision
 * cylinder's centre), animated by FArenaPawnAnim with the names its class gives; hurt and dying are shown by the class's own code
 * (UArenaScriptEffects). Without the art (or arena.ImportedArt 0) a procedural stand-in body is built instead.
 */
UCLASS(NotPlaceable)
class OPENUT2K4_API AArenaINV_Monster : public AArenaCharacter
{
	GENERATED_BODY()

public:
	AArenaINV_Monster();

	/** Call before FinishSpawning (SpawnActorDeferred). */
	void InitMonster(EArenaINVMonsterType InType);

	EArenaINVMonsterType GetMonsterType() const { return MonsterType; }
	const FArenaINVMonsterDef& GetDef() const;
	float GetMaxHealth() const { return MaxHealth; }
	bool IsBoss() const { return GetDef().bBoss; }
	bool IsInAir() const;

	/** Monster.RangedAttack: what it does to that one now, from near or far. */
	void Attack(AArenaCharacter& Its);
	/** Monster.bShotAnim: it is at it. */
	bool IsAttacking() const { return bShotAnim; }
	/** Controller.bPreparingMove: it does that where it stands. */
	bool IsRooted() const { return bRooted; }
	/** Monster.bMeleeFighter, Pawn.bCanStrafe (a Krall that has lost its legs fights otherwise). */
	bool PrefersMelee() const { return bMeleeFighter; }
	bool CanStrafe() const { return GetDef().bCanStrafe && !bLegless; }
	/** Pawn.GroundSpeed or AirSpeed, and that share of it (MaxDesiredSpeed). */
	void SetSpeedShare(float Share);
	/** Pawn.Acceleration, as a share of AccelRate: it stays that way until something else is said. */
	FVector Drive = FVector::ZeroVector;
	/** It runs into that one (Pawn.Bump). */
	void Bump(AArenaCharacter& Other);
	/** Monster.PlayVictoryAnimation: as soon as it has done what it is doing. */
	void Celebrate() { bVictoryNext = true; }
	/** It stops flying, to land (Monster.WarLord). */
	void Descend();
	/** Pawn.Dodge, as its class does it: that way, a direction of the world. */
	void Evade(const FVector& Way);
	/** Monster.PlayChallengeSound. */
	void Challenge() const;
	/** Monster.SameSpeciesAs. */
	bool IsKinOf(const AArenaINV_Monster& Other) const;

	/** The cylinder that one is in UT2004, whoever it is (UE2 units). */
	static double GetRadius(const AArenaCharacter& Its);
	static double GetHeight(const AArenaCharacter& Its);

	/** Location of the feet (capsule bottom). */
	FVector GetFeetLocation() const;
	/** True when the UT2004 mesh is shown (else the procedural stand-in). */
	bool HasImportedBody() const { return bUsingImportedMesh; }

	virtual bool ArmsItself() const override { return false; }
	virtual bool OnBodyEvent(const FArenaAnimNotify& Event) override;
	virtual void OnBodyAnimEnd(int32 Channel) override;
	virtual void OnHurt(AController* By, float Damage) override;
	virtual void Landed(const FHitResult& Hit) override;
	virtual void MoveBlockedBy(const FHitResult& Impact) override;
	virtual float GetHalfHeight() const override;
	/** Measured: their kind of mesh has no head bone that a shot could meet, so UT2004 knows no head shots here. */
	virtual float GetHeadRadius() const override { return 0.f; }
	virtual float GetHalfWidth() const override;
	virtual float GetGroundSpeed() const override;
	virtual float GetUE2Mass() const override;
	virtual double GetMeshHeight() const override;
	virtual FString GetGibGroup() const override;

	/** Test hook: it fires that. */
	DECLARE_EVENT_OneParam(AArenaINV_Monster, FOnLaunched, class AArenaProjectile&);
	FOnLaunched OnLaunched;
	/** Test hook (-INVShowcase): one of its actions. */
	void DebugShow(int32 Step);

protected:
	virtual void BeginPlay() override;
	virtual void PossessedBy(AController* NewController) override;
	virtual void Tick(float DeltaSeconds) override;
	/** The match is over: it isn't stopped, but shows that it has won (Monster.TurnOff). */
	virtual void TurnOff() override;
	virtual bool HandleDeathBody(bool bGib, const FVector& Velocity) override;

private:
	/** Monster.SetAnimAction. Without the art it takes a second, and strikes or fires in its middle. */
	void Act(FName Sequence);
	/** An event of its animation. False: it is none of an attack's. */
	bool Notify(FName What);
	/** Monster.MeleeDamageTarget. Push: UT2004's momentum, away from it. */
	bool Strike(int32 Damage, double Push);
	/** Monster.FireProjectile. Side: to the right (1) or left (-1) of what GetFireStart says. */
	void Shoot(double Side = 1.0);
	void Launch(const FVector& Start, const FRotator& Direction);
	FVector GetFireStart(double Side) const;
	/** Sound: as UT2004 calls it ("SkaarjPack_rc.Krall.hit2k"). */
	void Say(const FString& Sound, ArenaSounds::ESlot Slot) const;
	/** One of the first Count values of an array of its class. */
	FString Pick(const TCHAR* Property, int32 Count) const;
	void Root();
	void SetShotAnim(bool bNow);
	void PlayVictory();
	/** Krall's LegLoss: from now on it crawls. */
	void LoseLegs();
	class AArenaINV_MonsterController* GetMind() const;

	/** Creates the procedural body into BodyParts (so AArenaCharacter::BuildBody skips the humanoid). */
	void BuildMonsterBody();
	/** AArenaCharacter recolours BodyParts with team materials; put ours back. */
	void ApplyMonsterMaterials();
	/** The UT2004 mesh, skins and animations. False when the art is missing. */
	bool SetupImportedBody();
	void TickStandIn(float DeltaSeconds);
	/** Add one shape part (pivot at the feet, relative to BodyRoot). MatIndex: 0 body, 1 dark, 2 glow, 3 accent. */
	UStaticMeshComponent* AddPart(UStaticMesh* PartMesh, const FVector& Loc, const FVector& SizeCm, int32 MatIndex, const FRotator& Rot = FRotator::ZeroRotator);

	EArenaINVMonsterType MonsterType = EArenaINVMonsterType::Gnashling;
	float MaxHealth = 100.f;
	bool bUsingImportedMesh = false;

	/** Controller.Target: whom it attacks. */
	TWeakObjectPtr<AArenaCharacter> Victim;
	bool bShotAnim = false, bRooted = false, bVictoryNext = false;
	/** SkaarjPupae.bLunging, Manta.bStinging, Krall.bAttackSuccess, bSuperAggressive and bLegless, WarLord.bRocketDir. */
	bool bLunging = false, bStinging = false, bAttackSuccess = false, bSuperAggressive = false, bLegless = false, bRocketDir = false;
	bool bMeleeFighter = true;
	/** It is about to land, though it could fly; it stood on the ground a moment ago. */
	bool bLetsFall = false, bWalked = false;
	/** Since when no animation goes on though it is at something. */
	double IdleSince = 0.0;
	/** What shots and projectiles meet. */
	UPROPERTY() TObjectPtr<UStaticMeshComponent> Shape;

	/** Without the art: what it is doing, and until when. */
	FName StandInAction;
	double StandInEnd = 0.0;
	int32 StandInDeeds = 0;
	float AnimTime = 0.f;
	UPROPERTY() TArray<TObjectPtr<UMaterialInterface>> PartMaterials;
	UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> MonsterMats;
	/** Parts that bob / spin (rotors, legs) with their base transforms. */
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> AnimParts;
	TArray<FVector> AnimBaseLoc;
	TArray<FRotator> AnimBaseRot;
	TArray<FVector> AnimBaseScale;
	TArray<int32> AnimKind;
};

namespace ArenaINV
{
	OPENUT2K4_API const FArenaINVMonsterDef& GetMonsterDef(EArenaINVMonsterType Type);

	/** A wave of UT2004's Invasion: whom it has (some twice, so they come twice as often), how many at a time, for how long, and how much
	 *  more skilled than the game says they are. */
	struct FWave
	{
		TArray<EArenaINVMonsterType> Types;
		int32 MaxMonsters = 12;
		float Seconds = 90.f, Skill = 0.f;
	};
	constexpr int32 NumWaves = 16;
	/** Invasion.Waves, from the first (1) on. After the last one they are made up by chance (Invasion.SetupRandomWave). */
	OPENUT2K4_API FWave GetWave(int32 Wave);
	/** Loads the bodies, animations and scripts of all kinds, so that the first of them doesn't hold up the game. */
	OPENUT2K4_API void Preload(UWorld& World);

	/**
	 * Test hook (non-shipping), -INVShowcase: 3 s into the match every monster type stands in a row in front of the
	 * first player start (no AI), a camera frames them in turn (one per 2.5 s, for -AutoScreenshot) while they play
	 * their melee / fire / hit / walk sequences, and from then on the death sequences. No waves start. Use with ?Bots=0.
	 */
	OPENUT2K4_API void TickDebugShowcase(UWorld* World);
	/** True with -INVShowcase (the rules then start no waves). */
	OPENUT2K4_API bool IsShowcase();
}
