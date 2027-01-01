#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "ArenaTypes.h"
#include "ArenaDamage.h"
#include "ArenaCorpse.h"
#include "ArenaOverlay.h"
#include "ArenaSounds.h"
#include "ArenaCharacter.generated.h"

class AArenaAmbientSound;
class UCameraComponent;
class USceneComponent;
class UStaticMeshComponent;
class USkeletalMeshComponent;
class UMaterialInstanceDynamic;
class AArenaWeapon;
class AArenaFlag;
class AArenaCarryable;
class AArenaPhysicsVolume;
class FArenaPawnAnim;
struct FArenaAnimNotify;
namespace ArenaSP { struct FPlayerRecord; }

/**
 * Player / bot pawn. Body: an imported / replacement player model (skeletal mesh on ACharacter's Mesh, animated
 * by FArenaPawnAnim) when the art is available, otherwise a procedural body made from shape meshes. First-person camera,
 * UT-style movement (double jump, dodge, wall dodge), health/shield/adrenaline, weapon inventory.
 */
UCLASS()
class OPENUT2K4_API AArenaCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	AArenaCharacter(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get());

	// ---- components ----
	UPROPERTY(VisibleAnywhere) TObjectPtr<UCameraComponent> Camera;
	/** View models of weapons attach here (child of Camera). */
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> WeaponRoot;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> BodyRoot;

	// ---- vitals ----
	UPROPERTY(VisibleInstanceOnly) float Health = ArenaTuning::StartHealth;
	UPROPERTY(VisibleInstanceOnly) float Shield = 0.f;
	UPROPERTY(VisibleInstanceOnly) float Adrenaline = 0.f;

	bool IsDead() const { return bDead; }
	bool IsAlive() const { return !bDead; }
	/** Where UE2 has it (Actor.Location): its middle, or its pelvis when it is limp. */
	FVector GetPlace() const;
	virtual FVector GetPawnViewLocation() const override;
	/** So much higher (cm) than ours UE2 has it, see UpdateRise. */
	double GetRise() const { return Rise; }
	/**
	 * How far (cm) above the pawn's place its body is drawn: 5 units below it (xPawn.PrePivot). A pawn that crouches is 15 units lower, its body
	 * stays where it is. HalfHeight: of the pawn now.
	 */
	static constexpr double GetBodyOffset(double HalfHeight) { return 78.0 - HalfHeight; }
	virtual double GetMeshHeight() const { return GetBodyOffset(GetHalfHeight()); }
	/** Actor.Rotation.Pitch: who swims or flies lies along his look (Pawn.FaceRotation; degrees). */
	virtual double GetBodyPitch() const;
	/** Actor.Rotation: turned like his look, and along it in the water; who is turned off keeps what he had. */
	virtual FRotator GetBodyRotation() const { return bTurnedOff ? StoppedRotation : FRotator(GetBodyPitch(), GetMovementYaw(), 0.0); }
	/** Pawn.ViewPitch: all that others see of how far he looks up or down (the high byte of the angle). */
	virtual uint8 GetViewPitch() const;
	/** What becomes of its body, and whether nothing is left of that. */
	const FArenaCorpse& GetCorpse() const { return Corpse; }
	/** Own games: this dead body is in the way of a blast or a shot. */
	void StrikeBody(const FString& DamageType, const FVector& Way, const FVector& Location);
	bool IsBodyGone() const { return bBodyGone; }
	int32 GetTeam() const;

	/** Returns true if anything was given. MaxAmount caps the result (e.g. 100 for packs, 199 for vials). */
	bool GiveHealth(float Amount, float MaxAmount);
	bool GiveShield(float Amount, float MaxAmount = ArenaTuning::MaxShield);
	/** UE2 xPawn.AddShieldStrength (shield packs 50 / 100, booster combo 5). */
	bool AddShieldStrengthUE2(int32 ShieldAmount);
	/** UE2 xPawn.ShieldAbsorb: the damage left after the armour. */
	float ShieldAbsorbUE2(float Damage);
	/** UE2 xPawn.SmallShieldStrength: the part of the shield from 50 packs (absorbs 50% instead of 75%). */
	float SmallShield = 0.f;
	/** UE2 Pawn.HeadScale (xPawn.SetHeadScale: the 'head' bone is scaled, e.g. by the Big Head mutator); the head hit
	 * sphere scales with it (IsHeadShot: HeadHeight x HeadScale, HeadRadius x HeadScale). */
	float HeadScale = 1.f;
	/** UE2 IsHeadShot: the shot ray passes within HeadRadius 9 UU of the head (bone + HeadHeight 6 UU). */
	bool IsHeadshotUE2(const FVector& HitLocation, const FVector& RayDir, const FVector* HeadAt = nullptr) const;
	/** UE2 xPawn.CheckReflect: the held Shield Gun reflects a shot hitting at HitLocation (OutRefNormal = view
	 * direction) and drains AmmoDrain energy. */
	bool CheckShieldReflect(const FVector& HitLocation, FVector& OutRefNormal, int32 AmmoDrain);
	bool GiveAdrenaline(float Amount);
	/** UE2 Controller.AwardAdrenaline (may be negative; also during a combo). */
	void AwardAdrenaline(float Amount);
	/** The same for a player whose figure may be dead or beside him (a guided warhead): he has it when he comes back. */
	static void AwardAdrenaline(const AController* To, float Amount);
	/** UT2004's kind of the damage of the last hit. */
	FString LastDamageType;
	/** Whether a flag or the ball was lost with it. */
	bool bDiedCarrying = false;
	/** UT2004's class of the vehicle in which that killed him; empty: on foot. */
	FString KilledInside;
	/** Where his model sat there (not set: he was not to be seen), how fast the vehicle was, and whether nothing is left of him. */
	struct FKilledSeat
	{
		TOptional<FTransform> Place;
		FVector Velocity = FVector::ZeroVector;
		bool bGone = false;
	};
	TOptional<FKilledSeat> KilledSeat;
	/** UE2 combo Duration (Speed 16 s, the others 30 s): AdrenalineCost 100 drains over it. */
	static float GetComboDuration(EArenaCombo Combo);
	/** Gives the weapon if not owned (and switches if better), otherwise adds its pickup ammo. Returns true if anything changed. */
	bool GiveWeapon(TSubclassOf<AArenaWeapon> WeaponClass);
	/** Adds ammo for a weapon class (stored even if the weapon isn't owned yet). Returns true if anything changed. */
	bool GiveAmmo(TSubclassOf<AArenaWeapon> WeaponClass, int32 Amount);
	void GiveDoubleDamage(float Duration = ArenaTuning::DoubleDamageDuration);
	/** A server says how long it still has it (xPawn.ClientSetUDamageTime). */
	void SetDoubleDamage(float Seconds);
	bool HasDoubleDamage() const;
	float GetDoubleDamageRemaining() const;

	// ---- weapons ----
	AArenaWeapon* GetCurrentWeapon() const { return CurrentWeapon; }
	/** Pawn.Weapon: the one that is seen in the hands. That is still the old one while it goes down. */
	const AArenaWeapon* GetWeaponInHands() const;
	const TArray<TObjectPtr<AArenaWeapon>>& GetWeapons() const { return Weapons; }
	AArenaWeapon* FindWeapon(TSubclassOf<AArenaWeapon> WeaponClass) const;
	void SwitchToWeapon(AArenaWeapon* Weapon);
	/** Which weapon is better: a player's by the order they chose (Settings > Weapons), a bot's by its own. */
	float RateWeapon(const AArenaWeapon& Weapon) const;
	void SwitchToSlot(int32 Slot);
	void NextWeapon();
	void PrevWeapon();
	/** Switch to the best weapon that has ammo (called when current runs dry). */
	void SwitchToBestWeapon();
	/**
	 * Removes Weapon from the inventory without destroying it. If it was the current weapon it is unequipped and
	 * the best remaining weapon is selected. Returns false if the weapon was not in the inventory.
	 */
	bool RemoveWeapon(AArenaWeapon* Weapon);
	/** PlayerController.ServerThrowWeapon: it throws the weapon in its hand where it looks, and takes the best one that it has left. False: it can't. */
	bool ThrowWeapon();
	/** Pawn.TossWeapon, up at that speed (UU/s): the weapon in their hands lies there for others. False: it is none that is left behind. */
	bool TossWeapon(double Lift);
	/** UnrealPlayer.ServerDropFlag: the flag or the ball that it carries falls behind it. */
	void DropCarried();
	/** xPawn.SetAnimAction for a gesture that their species has. */
	void PlayTaunt(FName Gesture);
	/** The last gesture, and how many there have been. */
	FName TauntShown;
	int32 NumTaunts = 0;
	void StartFire(uint8 Mode);
	void StopFire(uint8 Mode);
	/**
	 * The player's fire buttons (0 Fire, 1 Alt-Fire): each starts the mode it means for the weapon in the hands (its fire buttons can
	 * be swapped: ArenaWeaponPrefs.h), and one that is still held after a change of weapons that of the next one.
	 */
	void PressFire(uint8 Button);
	void ReleaseFire(uint8 Button);
	/** Damage multiplier from double damage / berserk */
	float GetDamageScale() const;
	/** Refire time multiplier (berserk < 1): of the fire modes that berserk makes faster (AArenaWeapon::GetFireRate) */
	float GetRefireScale() const;
	/** The berserk combo; on a server what that says (xPawn.bBerserk, and GameReplicationInfo.WeaponBerserk, which a mutator may set) */
	bool IsBerserk() const;
	bool bNetBerserk = false;
	/** Pawn.bIsTyping: the player writes a message; standing, he holds a hand to his ear. */
	bool bIsTyping = false;
	float SuperBerserk = 1.f;

	// ---- movement (UT2004 rules: XGame.xPawn, UnrealGame.UnrealPlayer, Engine.PlayerController / PlayerInput) ----
	/**
	 * Direction key went down (player controller): combo input, and the UE2 double-click detection
	 * (PlayerInput.CheckForDoubleClickMove, run before the next physics step) that dodges.
	 */
	void OnDirectionTap(EArenaDir Dir);
	/** Dodge key: dodge in the direction of the held movement keys (same rules as a double tap). */
	void OnDodgeKey();
	/** The yaw dodges and the dodge key are relative to (UE2 Pawn.Rotation.Yaw; the net play pawn keeps its body unrotated). */
	virtual float GetMovementYaw() const { return GetActorRotation().Yaw; }
	/** UE2 xPawn.Dodge in a view-relative direction (wall dodge when falling). Returns true if a dodge happened. */
	bool Dodge(EArenaDir Dir);
	/** World-space dodge for bots (UE2 AI dodge: no sideways velocity kept; wall needed when falling). */
	bool DodgeWorld(const FVector& WorldDir);
	/** Jump button (players and bots): handled at the next physics step like UE2 bPressedJump (jump or double jump). */
	virtual void Jump() override;
	virtual void StopJumping() override;
	/** UE2 xPawn.DoJump: double jump when allowed, else Pawn.DoJump from the ground. bUpdating (a replayed net move):
	 * no double jump here (UE2 xPawn.DoJump skips it while bUpdating; the move's bDoubleJump replays it). */
	bool DoJumpUE2(bool bUpdating = false);
	/** UE2 xPawn.CanDoubleJump / DoDoubleJump. */
	bool CanDoubleJumpUE2() const;
	bool DoDoubleJumpUE2();
	/** Crouch / walk buttons (players): applied while not falling, like UE2 PlayerWalking.ProcessMove. */
	void SetDuckInput(bool bDown) { bDuckHeld = bDown; }
	bool IsJumpHeld() const { return bJumpHeld; }
	bool IsDuckHeld() const { return bDuckHeld; }
	void SetWalkInput(bool bDown) { bWalkHeld = bDown; }
	/** Called by UArenaCharacterMovement before each physics step (UE2 PlayerController.PlayerMove / ProcessMove). */
	void PreMovementUpdate(float DeltaTime);
	/** UE2 Controller.DoubleClickDir: 0 none, 1 left, 2 right, 3 forward, 4 back (first tap seen), 5 active (dodging), 6 done (landed). */
	uint8 GetDoubleClickDir() const { return DoubleClickDir; }
	int32 GetMultiJumpRemaining() const { return MultiJumpRemaining; }
	/** Last movement events (for tests / debugging): take-off of a jump, double jump or dodge, landing, momentum push. */
	struct FMoveRecord
	{
		FVector TakeoffLocation = FVector::ZeroVector;
		FVector TakeoffVelocity = FVector::ZeroVector;
		/** Feet location and horizontal velocity right after landing (after the dodge landing slowdown). */
		FVector LandLocation = FVector::ZeroVector;
		FVector LandVelocity = FVector::ZeroVector;
		FVector LandImpactVelocity = FVector::ZeroVector;
		FVector PushVelocityBefore = FVector::ZeroVector;
		FVector PushVelocityAfter = FVector::ZeroVector;
		int32 Takeoffs = 0;
		int32 Pushes = 0;
		int32 Jumps = 0;
		int32 DoubleJumps = 0;
		int32 Dodges = 0;
		int32 WallDodges = 0;
	};
	const FMoveRecord& GetMoveRecord() const { return MoveRecord; }
	FVector GetLastLandedVelocity() const { return MoveRecord.LandVelocity; }
	/** UE2 Pawn.AddVelocity (momentum from damage): knocks a walking pawn into falling, halves extra lift above 380 UU/s. */
	void AddVelocityUE2(const FVector& NewVelocity);
	/** UE2 Pawn.TakeDamage momentum rules (extra lift when walking, 0.6 when self inflicted), then AddVelocityUE2. */
	FVector TakeMomentumUE2(const FVector& Momentum, bool bSelf);

	// UE2 movement properties (centimetres): xPawn defaults
	float MultiJumpBoost = ArenaTuning::MultiJumpBoost;
	float DodgeSpeedFactor = ArenaTuning::DodgeSpeedFactor;
	float DodgeSpeedZ = ArenaTuning::DodgeSpeedZ;
	float MaxFallSpeed = ArenaTuning::MaxFallSpeed;
	bool bCanWallDodge = true;
	bool bCanDodgeDoubleJump = true;
	bool bCanBoostDodge = false;

	// ---- UE2 net play (Net/UE2NetPlay.h: our own pawn on a UT2004 server) ----
	/** The inputs of one physics step, as UE2 PlayerController.ServerMove / SavedMove carry them. */
	struct FUE2StepInput
	{
		/** UE2 eDoubleClickDir passed to ProcessMove (0 none, 1-4 dodge, 5 active). */
		uint8 DoubleClickMove = 0;
		bool bPressedJump = false;
		/** The step did a double jump (UE2 PlayerController.bDoubleJump). */
		bool bDoubleJump = false;
		/** UE2 bRun: the walk key. */
		bool bRun = false;
		bool bDuck = false;
	};
	/** Filled by PreMovementUpdate for every physics step (net play records it as a saved move). */
	FUE2StepInput LastStepInput;
	/** Net play replay (UE2 ClientUpdatePosition): when set, PreMovementUpdate uses these inputs instead of the player's. */
	const FUE2StepInput* StepInputOverride = nullptr;
	/** Net play: a predicted proxy of a UT2004 server's pawn. No local damage, deaths or pickups: the server decides. */
	bool bNetProxy = false;

	// ---- combos ----
	EArenaCombo GetActiveCombo() const { return ActiveCombo; }
	float GetComboRemaining() const;
	virtual void ActivateCombo(EArenaCombo Combo);
	/**
	 * xPawn.bInvis: the combo, or he is the Mutant; on a server what that says. Everything of his is drawn with InvisMaterial then, and he
	 * has no shadow. Bots overlook only the one with the combo (Pawn.Visibility).
	 */
	bool IsInvisible() const;
	bool IsHardToSee() const { return ActiveCombo == EArenaCombo::Invisible; }
	bool bNetInvisible = false;
	/** xMutantGame.SetMutant: invisible, berserk, half as fast again, without adrenaline; he glows (xMutantPawn.TickFX). */
	void SetMutated(bool bNow);
	bool IsMutated() const { return bMutated; }
	/** He glows like the Mutant (BonusPack.MutantGlow): asked for in every frame. */
	bool GlowsAsMutant() const { return bMutated || bNetMutant; }
	bool bNetMutant = false;
	/** What his weapons are drawn over with (xPawn.SetWeaponOverlay), empty: nothing. */
	FString GetWeaponGlow() const;
	/** Controller.bAdrenalineEnabled. */
	bool bAdrenalineEnabled = true;

	// ---- carried objectives ----
	/** CTF flag being carried (managed by AArenaFlag). */
	UPROPERTY() TObjectPtr<AArenaFlag> CarriedFlag;
	/** Generic carried object (ball ...; managed by AArenaCarryable). Dropped on death / removal. */
	UPROPERTY() TObjectPtr<AArenaCarryable> CarriedObject;
	bool HasFlag() const { return CarriedFlag != nullptr; }
	AArenaCarryable* GetCarriedObject() const { return CarriedObject; }
	/** True when carrying a flag or any carryable. */
	bool IsCarryingObjective() const { return CarriedFlag != nullptr || CarriedObject != nullptr; }

	/** "Use" action (E key for players, AArenaBotController::RequestUse for bots): forwarded to the game rules. */
	bool Use();

	// ---- damage ----
	/** Main damage entry point used by ArenaDamage. Returns damage actually applied to health. */
	float ReceiveArenaDamage(float Damage, AController* InstigatorController, AActor* DamageCauser, const FArenaHitInfo& Info);
	virtual float TakeDamage(float DamageAmount, struct FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser) override;
	/** Kill instantly (falling out of world, suicide command). */
	void Suicide(const TCHAR* DamageType = TEXT("Engine.Suicided"));
	/** UE2 Pawn.gibbedBy: killed and gibbed (telefrags, translocating to a disrupted beacon); no armour or protection. */
	void DieGibbed(AController* Killer, const FString& WeaponName);
	/** World time of the last spawn (UE2 Pawn.SpawnTime). */
	float GetSpawnTime() const { return SpawnTime; }
	virtual void FellOutOfWorld(const class UDamageType& DmgType) override;

	/** Location of the head (for headshot checks and bot aim). */
	/** The middle of its head (Pawn.IsHeadShot), as it holds it now. */
	virtual FVector GetHeadLocation() const;
	/** Pawn.HeadRadius (cm). */
	virtual float GetHeadRadius() const { return 18.f; }

	/** Recolour the body for the current team. */
	void UpdateTeamColors();

	/** Something glows on the body for a while: a hit, the spawn protection, translocating (FArenaOverlay::Set). */
	void SetOverlay(const FString& Material, float Seconds, bool bOverride = false);
	/** On a server that says what glows on a weapon: on its owner's view of it, or on the one that others see (Weapon, WeaponAttachment). */
	void SetWeaponOverlay(bool bView, const FString& Material, float Seconds);
	void UpdateOverlay();
	/** What it bleeds: UT2004's class for its model ("XEffects.xPawnGibGroup"). */
	virtual FString GetGibGroup() const;

	/** True for SpawnProtectionTime after spawning (invulnerable until it fires). */
	bool HasSpawnProtection() const;
	/** xPawn.PlayTeleportEffect: the flash and the sound with which it appears here. At a start that stays here, else it goes along. */
	void ShowArrival(bool bStarts);
	/** Vehicle.EjectDriver: it flies out of a vehicle that is lost, and nobody can hurt it at first. */
	void ThrowOut();
	/** xPawn.DoTranslocateOut: the streaks from where it was towards where it is. */
	void ShowDeparture(const FVector& Before);

	// ---- skeletal body / animation ----
	/** True when the imported / replacement player model is shown instead of the procedural body. */
	bool IsUsingSkeletalBody() const { return bSkeletalBody; }
	/** What the body does; null without a player model. */
	FArenaPawnAnim* GetBodyAnim() const { return BodyAnim.Get(); }
	/** An animation has come to one of its events, or to its end. True: what comes of it is done; else its script is told. */
	virtual bool OnBodyEvent(const FArenaAnimNotify& Event) { return false; }
	virtual void OnBodyAnimEnd(int32 Channel) {}
	/** It has been hurt, and lives (Controller.NotifyTakeHit). */
	virtual void OnHurt(AController* By, float Damage) {}
	/** Shots so far. */
	int32 GetShotCount() const { return ShotCount; }
	/** Called by the current weapon for every shot (drives the fire animation). */
	void NotifyWeaponFired(uint8 Mode);
	/** The character that it is, as far as one is known. */
	const ArenaSP::FPlayerRecord* GetRecord() const { return Record; }
	void SetRecord(const FString& CharacterName);
	/** Who it is without a player of that name (xPawn.PlacedCharacterName). */
	FString PlacedCharacter;
	/** It rides in a vehicle, on which another body shows it. */
	virtual bool IsRiding() const;
	/** Somebody else's on a server: a client only knows what that tells. */
	virtual bool IsRemote() const { return false; }
	/** Pawn.PhysicsVolume; null: the level's own. */
	virtual AArenaPhysicsVolume* GetVolume() const;
	/** Half the height of UE2's collision cylinder (cm), and its radius. */
	virtual float GetHalfHeight() const;
	/** The player at this computer holds the button of that kind of fire. */
	bool IsFireButtonDown(uint8 Mode) const { return Mode < 2 && bFireButton[GetFireMode(Mode)]; }
	virtual float GetHalfWidth() const { return ArenaTuning::CapsuleRadius; }
	/** Pawn.GroundSpeed (units of UE2 per second), Actor.Mass. */
	virtual float GetGroundSpeed() const;
	virtual float GetUE2Mass() const { return 100.f; }
	/** Third-person weapon in the model's right hand (nullptr if none). */
	USkeletalMeshComponent* GetThirdPersonWeapon() const { return ThirdPersonWeapon; }
	/** Dual assault rifles: the second rifle in the left hand (UE2 AssaultRifle.OffhandActor), nullptr if none. */
	USkeletalMeshComponent* GetOffhandWeapon() const { return OffhandWeapon; }
	/** UE2 RedeemerGuidedFire: the player flying a guided warhead while this body stays behind (kill credit / respawn). */
	void SetRemoteController(AController* C) { RemoteController = C; }
	AController* GetRemoteController() const { return RemoteController.Get(); }
	/** AssaultRifle.AttachToPawn: that one in the left hand as well, there on it (units of UE2) and so large; null: no more. */
	void HoldSecond(USkeletalMesh* Gun, const FVector& Place = FVector::ZeroVector, const FRotator& Rotation = FRotator::ZeroRotator, double Scale = 1.0);
	/** Where the forearm and the hand point that hold it (AssaultAttachment.Tick); nothing without it. */
	TOptional<FRotator> GetArmRotation() const;
	/** Re-attach the third-person weapon(s) (e.g. after a second assault rifle was picked up). */
	void RefreshThirdPersonWeapon() { UpdateThirdPersonWeapon(); }
	/** World location of the third-person weapon's muzzle socket. False if the weapon has none / is hidden. */
	bool GetThirdPersonMuzzle(FVector& OutLocation) const;
	/** True when some local player looks through this pawn's first-person camera. */
	bool IsViewedInFirstPerson() const;
	/** The local player looks through it or at it (PlayerController.ViewTarget). */
	bool IsViewTarget() const;
	/** What one looks through who looks through him: himself, or on a server the vehicle he drives. Null: none of our actors (a gunner's seat). */
	virtual const AActor* AsViewTarget() const { return this; }
	/** What it hums from now on (AmbientSound: that of a weapon as long as it fires; whoever says something last counts). */
	void SetHum(const ArenaSounds::FHum& Now = ArenaSounds::FHum());
	const ArenaSounds::FHum& GetHum() const { return Humming; }
	/** The same, said by the weapon in its hand. */
	virtual void HumWith(const ArenaSounds::FHum& Now) { SetHum(Now); }
	/** Own games: a player looks at it from behind (all but one's own living pawn, and that too when the game is over). */
	virtual bool IsSeenFromBehind(const APlayerController& Viewer) const;
	/** The match or the round is over: it stands still as it is, a dead one lies so (Pawn.TurnOff). */
	virtual void TurnOff() override;
	virtual void CalcCamera(float DeltaTime, struct FMinimalViewInfo& OutResult) override;

	/** Last time we took damage / were hit (for HUD / bots) */
	float LastHitTime = -100.f;
	TWeakObjectPtr<AController> LastDamager;

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void PossessedBy(AController* NewController) override;
	virtual void UnPossessed() override;
	virtual void Landed(const FHitResult& Hit) override;
	virtual void OnStartCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust) override;
	virtual void OnEndCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust) override;
	/** UE2 Pawn.UpdateEyeHeight + CheckBob for the first-person camera (players). */
	void TickViewUE2(float DeltaSeconds);
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	void Die(AController* Killer, AActor* DamageCauser, const FString& WeaponName);
	/**
	 * Death visuals of a subclass with its own body (Invasion monsters). Return true when handled; otherwise the
	 * player model ragdolls (or plays its death animation), or gibs when bGib (health below the gib threshold).
	 * Velocity includes the killing blow's momentum.
	 */
	virtual bool HandleDeathBody(bool bGib, const FVector& Velocity) { return false; }
	void GiveDefaultInventory();
	/** False: it fights with what it is (monsters). */
	virtual bool ArmsItself() const { return true; }
	void BuildBody();
	void UpdateMovementForCombo();
	void ClearInventory();
	/** Switch the body to the player model picked for this player (no-op if the art is missing). */
	void SetupSkeletalBody();
	/** Team skin (or team tint) on the player model. */
	void ApplyBodySkin();
	/** The skins of one who is invisible, and back; the glow of the Mutant. */
	void UpdateInvisible();
	void UpdateMutantGlow();
	UPROPERTY(Transient) TArray<TObjectPtr<class UMaterialInterface>> SeenSkins;
	UPROPERTY(Transient) TObjectPtr<class UMaterialInterface> InvisibleSkin;
	TWeakObjectPtr<class AArenaEmitter> MutantGlow;
	bool bMutated = false;
	/** Show the third-person mesh of the weapon in the right hand. */
	void UpdateThirdPersonWeapon();
	/** Debug helpers (arena.BehindView, arena.DebugCycleWeapons). */
	void TickArtDebug(float DeltaSeconds);

	UPROPERTY() TArray<TObjectPtr<AArenaWeapon>> Weapons;
	/** The player's fire buttons that are held, and the fire mode one means for the weapon in the hands. */
	bool bFireButton[2] = { false, false };
	uint8 GetFireMode(uint8 Button) const;
	UPROPERTY() TObjectPtr<AArenaWeapon> CurrentWeapon;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> BodyParts;
	UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> TeamMaterials;
	UPROPERTY() TObjectPtr<USkeletalMeshComponent> ThirdPersonWeapon;
	UPROPERTY() TObjectPtr<USkeletalMeshComponent> OffhandWeapon;
	bool bHoldsSecond = false;
	/** When the gun in the hands shot (AssaultAttachment.AimAlpha). */
	double ArmShotAt = -100.0;
	TWeakObjectPtr<AController> RemoteController;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> BodySkinMaterial;
	TSharedPtr<FArenaPawnAnim> BodyAnim;
	const ArenaSP::FPlayerRecord* Record = nullptr;
	/** Counted for tests, and for the monsters. */
	int32 ShotCount = 0, HitCount = 0;
	/** Unit vector to where the last hit came from. */
	FVector HitFromDir = FVector::ForwardVector;
	/** A gun shoots so fast that the body shakes all the time, until its trigger is let go. */
	bool bShootsOn = false;
	/** The gun that is seen in the hands. */
	TWeakObjectPtr<const AArenaWeapon> ShownWeapon;
	/** Gives the model its animations ("Animations/HumanMaleA/BipedMaleA_"), or takes it away if there are none. */
	bool Animate(const FString& AnimPrefix, const FString& Kind = FString());
	/** The body shows what it does now, though nobody may look (Actor.BoneRefresh). */
	void TakePose() const;
	/** What the body does when a gun of that class (of its attachment) is in the hands, shoots, or shoots no more (xWeaponAttachment.ThirdPersonEffects). */
	void Hold(const FString& Attachment, bool bHeavy);
	void Shoot(const FString& Attachment, uint8 Mode);
	void StopShooting();
	/** The class of what others see of the gun in the hands ("XWeapons.RocketAttachment"). */
	FString GetAttachment() const;
	/** What is heard of him then (UArenaScriptEffects::ECry); Ours: without UT2004's packages. */
	void Cry(uint8 What, const TCHAR* Ours, float Volume = 0.f);
	/** Body skin base name of the player model (team textures are <name>_0 / _1). */
	FString BodySkinName;
	bool bAllowPlayerModel = true;
	/** Set by subclasses with their own body (Invasion monsters with UT2004 art): no player model, no procedural humanoid. */
	bool bCustomBody = false;
	bool bSkeletalBody = false;
	int32 AppliedSkinTeam = -100;
	float DebugNextWeaponTime = 0.f;
	/** Ammo collected for weapons not owned yet */
	TMap<UClass*, int32> PendingAmmo;

	bool bDead = false;
	FArenaCorpse Corpse;
	bool bBodyGone = false;
	bool bTurnedOff = false;
	FRotator StoppedRotation = FRotator::ZeroRotator;
	/** PlayerController.CalcBehindView: nine times its radius behind it, or as far as there is room. The dead aren't looked at from too near (bBlockCloseCamera). */
	void CalcBehindView(APlayerController* Viewer, const FRotator& Look, bool bFallen, struct FMinimalViewInfo& OutResult);
	bool bEyeKnown = false;
	FVector LastEye = FVector::ZeroVector;
	FRotator LastLook = FRotator::ZeroRotator;
	/** In every frame of a dead one. */
	void TickDead(float DeltaSeconds);
	/** His limp body hits something, or lies on it. */
	UFUNCTION()
	void OnBodyHit(UPrimitiveComponent* Own, AActor* Other, UPrimitiveComponent* Theirs, FVector Impulse, const FHitResult& Hit);
	float SpawnTime = 0.f;
	bool bHasStarted = false;
	float DoubleDamageEndTime = 0.f;
	EArenaCombo ActiveCombo = EArenaCombo::None;
	float ComboEndTime = 0.f;
	float LastDodgeTime = -100.f;
	/** UE2 PlayerInput double-click state (players). */
	uint8 DoubleClickDir = 0;
	float DoubleClickTimer = 0.f;
	/** Direction keys pressed since the last physics step (bit per UE2 DCLICK value 1..4). */
	uint8 PendingTapEdges = 0;
	bool bDodgeKeyPending = false;
	bool bPendingJump = false;
	bool bJumpHeld = false;
	bool bDuckHeld = false;
	bool bWalkHeld = false;
	int32 MultiJumpRemaining = 1;
	FMoveRecord MoveRecord;
	// UE2 first-person view state (cm): eye height above the capsule centre, landing dip, walk bob
	float ViewEyeHeight = ArenaTuning::EyeHeight;
	float ViewBaseEyeHeight = ArenaTuning::EyeHeight;
	float ViewOldZ = 0.f;
	float ViewLandBob = 0.f;
	float ViewBobTime = 0.f;
	float ViewAppliedBob = 0.f;
	FVector ViewWalkBob = FVector::ZeroVector;
	bool bViewJustLanded = false;
	bool bViewLandRecovery = false;
	bool bViewInit = false;
public:
	/** First-person eye height above the capsule centre and walk bob (camera-local), for tests. */
	float GetViewEyeHeight() const { return ViewEyeHeight; }
	FVector GetViewWalkBob() const { return ViewWalkBob; }
	/**
	 * Where the gun is as seen from the eye (Pawn.CalcDrawOffset): it has a share of its own in the walking bob (BobDamping), and
	 * goes along when the view shakes (Shake: that offset in the world), but does not turn with it.
	 */
	void PlaceGun(const FRotator& View, const FVector& Shake);
protected:
	/**
	 * With the level UE2's pawn collides as an upright box (radius x radius x height), and never comes nearer to it than 4 units; walking keeps it 1.9 more
	 * above the floor. So on an even floor its middle is 49.9 units up (ours: 45.1), and on a slope, which a corner of the box meets first, still higher:
	 * 44 + 25 (|nx| + |ny|) / nz + 5.9 (measured on 35 slopes). A terrain only knows the middle of its underside: 46.5 on any slope (measured on 18). Its
	 * eyes, what can be hit of it and its figure are up there, too.
	 */
	void UpdateRise();
	/** So much higher (cm) are its eyes and its body from now on. */
	void StandAt(double NewRise);
	static constexpr double EvenRise = 4.83 * 2.0;
	/** False for those whose place comes from a server or goes to one, and for monsters: they don't find it out by themselves. */
	bool bStandsLow = true;
	double Rise = EvenRise;
	void RecordTakeoff();
	/** UE2 PlayerInput.CheckForDoubleClickMove; returns the DCLICK move (0 none, 1-4 dodge, 5 active). */
	uint8 CheckForDoubleClickMove(float DeltaTime);
	/** UE2 xPawn.Dodge / PerformDodge. Dir and Cross are horizontal unit vectors; Cross keeps that velocity part. */
	bool PerformDodgeUE2(const FVector& Dir, const FVector& Cross, bool bWallDodge);
	/** UE2 xPawn.Dodge wall trace: a wall within 32 UU of the feet on the side opposite to Dir. */
	bool HasWallDodgeSupport(const FVector& Dir) const;
	/** UE2 Pawn.TakeFallingDamage with the current velocity. */
	void TakeFallingDamageUE2();
	int32 GetMaxMultiJump() const { return FMath::Max(0, JumpMaxCount - 1); }
	class UArenaCharacterMovement* GetArenaMovement() const;
	/** recent taps for combo detection */
	TArray<EArenaDir> TapHistory;
	float LastTapHistoryTime = 0.f;
	float BoosterAccum = 0.f;
	bool bLastHitHeadshot = false;
	/** Of the last hit, which throws the body when it kills (ArenaRagdoll::FBlow): how fast he was before, the push, the place. */
	FVector VelocityBeforeHit = FVector::ZeroVector;
	FVector LastHitMomentum = FVector::ZeroVector;
	FVector LastHitPlace = FVector::ZeroVector;
	/** UT2004's own code has shown it, and what it tore off. */
	bool bWoundShown = false;
	/** Gib set of the player model (ArenaRagdoll::EGibKind). */
	uint8 GibKindValue = 0;
	/** What glows on the body, on the weapon it holds as it sees it itself, and on that as others do (double damage). */
	UPROPERTY(Transient) FArenaOverlay Overlay;
	UPROPERTY(Transient) FArenaOverlay WeaponOverlay;
	UPROPERTY(Transient) FArenaOverlay CarriedOverlay;
	UPROPERTY(Transient) FArenaOverlay SecondOverlay;
	ArenaSounds::FHum Humming;
	TWeakObjectPtr<AArenaAmbientSound> Hum;
	/** What a hit shows on the body (xPawn.PlayHit). */
	void ShowWound(float Damage, const AController* By, const AActor* Causer, const FArenaHitInfo& Info);
	bool bFiredSinceSpawn = false;
	float LastHurtSoundTime = -100.f;
	/** Diagnostics for "fell through the floor after respawn" reports */
	FVector SpawnLocation = FVector::ZeroVector;
	bool bReportedSpawnFall = false;
	void ReportSpawnFall(const TCHAR* Reason);
};
