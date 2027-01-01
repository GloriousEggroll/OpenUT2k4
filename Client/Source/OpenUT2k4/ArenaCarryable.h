#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ArenaCarryable.generated.h"

class UStaticMeshComponent;
class UPointLightComponent;
class AArenaCharacter;

UENUM(BlueprintType)
enum class EArenaCarryState : uint8
{
	Home,     // resting at its home spot
	Carried,  // attached to a character
	Dropped,  // lying where it came to rest (auto-returns GetAutoReturnTime after it was let go)
	InFlight  // thrown or dropped and still moving, can be caught by touching it
};

/**
 * Reusable base for objects a character carries (bombing run ball, relics, ...). Handles the common
 * mechanics so a mode only writes its rules in the virtual hooks:
 *   - touch to pick up (CanBePickedUpBy / OnTouched), attach to the carrier's BodyRoot. As in UE2 only the moment counts in which
 *     their cylinders begin to touch,
 *   - drop on the carrier's death or removal (AArenaCharacter::Die / EndPlay) and throw (Throw): it falls and bounces by the law
 *     measured on UT2004's server (Docs/GameModes.md), catchable in flight,
 *   - auto-return home GetAutoReturnTime() seconds after it was let go, return when lost (kill Z, a volume that hurts),
 *   - shots and blasts that push it (Push).
 * Spawn it at its home floor location (the actor location is home), e.g. from UArenaGameRules::OnLevelBuilt.
 * Server-side logic; the model is built locally in BeginPlay. (AArenaFlag predates this class and keeps its own code.)
 */
UCLASS()
class OPENUT2K4_API AArenaCarryable : public AActor
{
	GENERATED_BODY()

public:
	AArenaCarryable();

	// ---- state ----
	EArenaCarryState GetCarryState() const { return CarryState; }
	bool IsHome() const { return CarryState == EArenaCarryState::Home; }
	bool IsCarried() const { return CarryState == EArenaCarryState::Carried; }
	AArenaCharacter* GetCarrier() const { return Carrier; }
	/** Who has it, or had it before it was dropped or thrown; whether they took it from its home. */
	AController* GetLastCarrier() const { return LastHolder.Get(); }
	bool WasTakenFromHome() const { return bTakenFromHome; }
	/** Team that owns the object (-1 = neutral, e.g. the ball). */
	int32 GetTeam() const { return Team; }
	void SetTeam(int32 InTeam);
	FVector GetHomeLocation() const { return HomeLocation; }
	/** Move the home spot (floor point); the object is sent there if it is home. */
	void SetHomeLocation(const FVector& FloorLocation);
	/** Where the object is now (carrier location while carried). */
	FVector GetObjectLocation() const;
	/** Seconds since it was thrown or dropped (0: it wasn't). */
	float GetTimeLoose() const;
	/** How it flies (cm/s). */
	virtual FVector GetVelocity() const override { return FlightVelocity; }
	/** It is there for nobody (GameObject.bDisabled). */
	bool IsDisabled() const { return bDisabled; }

	// ---- actions (authority) ----
	/** Give it to a character (no CanBePickedUpBy check). Returns false if the character already carries something. */
	bool PickUp(AArenaCharacter* Character);
	/** Leave the carrier and fall, half as fast as he was. By = who caused it (killer) or null. */
	void Drop(AController* By);
	/** A shot or a blast hits it: so much faster it gets that way (cm/s; xBombFlag.TakeDamage). */
	void Push(const FVector& Velocity);
	/** How much of a blast there it takes, 0: nothing (HurtRadius). */
	float GetShare(const FVector& Origin, double Radius) const;
	/** Somebody who touches it already tries again (Bomb.Touch by a bot's hand). */
	void TouchAgain(AArenaCharacter& Character);
	/** Leave the carrier (if any) and fly from Start with Velocity. The thrower can't catch it for a moment. */
	void Throw(const FVector& Start, const FVector& Velocity, AController* By);
	/** Send it home and call OnReturned(By). */
	void ReturnHome(AController* By);
	/** Send it home silently (after a score, round reset ...). bDisable: it isn't seen and nobody gets it until it is sent there again. */
	void SendHome(bool bDisable = false);
	/**
	 * Watching a UT2004 server (Net/UE2NetWorld.h): the server's state of its game object. No pickups, auto returns
	 * or rule hooks from then on. Carried: on NewCarrier; Dropped: resting at Location (its middle); InFlight: flying
	 * from Location with Velocity (simulated locally between the server's updates; bFalls: else straight on). OnNetStateChanged follows.
	 */
	void SetNetState(EArenaCarryState NewState, AArenaCharacter* NewCarrier, const FVector& Location, const FVector& Velocity, bool bFalls = true);
	bool IsNetDriven() const { return bNetDriven; }

	// ---- rules (override in the mode's subclass) ----
	/** May this character take it now? Default: alive, team 0/1 or any when neutral, not carrying another object, match playing, not its thrower right after the throw. */
	virtual bool CanBePickedUpBy(AArenaCharacter* Character) const;
	/** A living character touched it while not carried. Default: PickUp when CanBePickedUpBy. */
	virtual void OnTouched(AArenaCharacter* Character);
	virtual void OnPickedUp(AArenaCharacter* Character) {}
	/** Dropped or thrown by its carrier (By = killer for deaths, the carrier for throws). */
	virtual void OnDropped(AController* By) {}
	/** Returned home (By = player who returned it, null for automatic returns). */
	virtual void OnReturned(AController* By) {}
	/** Came to rest after a throw. */
	virtual void OnLanded() {}
	/** SetNetState changed the state (visuals only: no rules). */
	virtual void OnNetStateChanged() {}
	/** Seconds from when it was let go to the auto return; 0 = never. */
	virtual float GetAutoReturnTime() const { return AutoReturnTime; }
	/** Builds the visual model under Model (default: a glowing sphere in the team colour). */
	virtual void BuildModel();
	/** HUD line shown to the carrier, e.g. "YOU HAVE THE BALL". */
	virtual FString GetCarrierHudText() const;

	// ---- tuning ----
	UPROPERTY(EditAnywhere) FString DisplayName = TEXT("Objective");
	UPROPERTY(EditAnywhere) float AutoReturnTime = 25.f;
	/** Model placement relative to the carrier's BodyRoot (which sits at the feet). */
	UPROPERTY(EditAnywhere) FVector CarryOffset = FVector(30.f, 25.f, 95.f);
	UPROPERTY(EditAnywhere) FRotator CarryRotation = FRotator::ZeroRotator;
	UPROPERTY(EditAnywhere) float CarryScale = 0.8f;
	/** Height of the model's origin above the floor when resting. */
	UPROPERTY(EditAnywhere) float RestHeight = 50.f;
	/** The same at home, negative: RestHeight. */
	UPROPERTY(EditAnywhere) float HomeHeight = -1.f;
	float GetHomeHeight() const { return HomeHeight < 0.f ? RestHeight : HomeHeight; }
	/** What a bounce leaves of its speed. */
	UPROPERTY(EditAnywhere) float Bounciness = 0.4f;
	/** Its cylinder (CollisionRadius, CollisionHeight; cm). */
	UPROPERTY(EditAnywhere) float Radius = 48.f;
	UPROPERTY(EditAnywhere) float HalfHeight = 40.f;
	/** Thrower can't catch it for this long. */
	UPROPERTY(EditAnywhere) float RepickDelay = 1.f;
	/** Its class in UT2004: some volumes keep back only certain ones. */
	FString UE2Class;

	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> Model;
	/** What shots meet (bProjTarget): its cylinder, never seen. */
	UPROPERTY(VisibleAnywhere) TObjectPtr<UStaticMeshComponent> Target;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UPointLightComponent> Light;

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	/** Those who begin to touch it on its way there. */
	void CheckTouches(const FVector& From, const FVector& To);
	bool Touches(const AArenaCharacter& Character, const FVector& From, const FVector& To) const;
	void TryTouch(AArenaCharacter* Character);
	/** Detach from the carrier and clear its CarriedObject. */
	void ReleaseFromCarrier();
	/** Reattach the model to this actor at a world location (resting). */
	void PlaceModel(const FVector& WorldLocation, float Yaw);
	/** One frame of its flight. */
	void TickFlight(float DeltaSeconds);
	/** Before that: what steers it (Acceleration, FlightVelocity, bGlides). */
	virtual void SteerFlight(float DeltaSeconds) {}
	/** It has gone from one place to the other. */
	virtual void OnFlown(const FVector& From, const FVector& To) {}
	/** It met something: the velocity it goes on with, zero: it lies there. */
	virtual void HitWall(const FVector& Normal);
	/** Lies there now. */
	void Land();
	/** A random turn from now on, as long as it flies (xBombFlag.RandSpin). */
	void RandSpin();
	void ShowTarget();
	bool IsMatchPlaying() const;
	/** Adds one shape under Model; for BuildModel overrides. */
	UStaticMeshComponent* AddModelPart(class UStaticMesh* Mesh, const FVector& Location, const FVector& SizeCm, class UMaterialInterface* Material, bool bShadow = true);

	UPROPERTY() TObjectPtr<AArenaCharacter> Carrier;
	TWeakObjectPtr<AController> LastHolder;
	bool bTakenFromHome = false;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> ModelParts;
	EArenaCarryState CarryState = EArenaCarryState::Home;
	int32 Team = -1;
	FVector HomeLocation = FVector::ZeroVector;
	float DroppedTime = 0.f;
	FVector FlightVelocity = FVector::ZeroVector;
	/** What pulls it besides gravity (cm/s2), and whether it flies as a projectile (PHYS_Projectile: no gravity, no faster than that pulls). */
	FVector FlightAcceleration = FVector::ZeroVector;
	bool bGlides = false;
	/** How it is turned, and how fast that changes while it falls (degrees, each angle for itself). */
	FRotator Turn = FRotator::ZeroRotator, Spin = FRotator::ZeroRotator;
	bool bDisabled = false;
	TWeakObjectPtr<AArenaCharacter> LastCarrier;
	float NoRepickUntil = 0.f;
	/** Who touches it already. */
	TSet<TWeakObjectPtr<AArenaCharacter>> Touching;
	bool bModelBuilt = false;
	/** Driven by a UT2004 server's state (SetNetState). */
	bool bNetDriven = false;
};
