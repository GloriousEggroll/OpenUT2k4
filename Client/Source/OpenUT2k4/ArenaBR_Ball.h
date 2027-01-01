#pragma once

#include "CoreMinimal.h"
#include "ArenaCarryable.h"
#include "ArenaBR_Ball.generated.h"

class AArenaCharacter;
class UMaterialInstanceDynamic;

/**
 * Bombing Run ball (XGame.xBombFlag): a neutral carryable that spawns at the arena centre. Picking it up arms the carrier
 * with the ball launcher (AArenaBR_BallLauncher); thrown it bounces, or flies after the teammate it is passed to. Its numbers and
 * rules are those of UT2004's script, its flight was measured on UT2004's server (Docs/GameModes.md). Scores are detected by
 * UArenaRules_BR (from the way it has gone, reported here).
 */
UCLASS()
class OPENUT2K4_API AArenaBR_Ball : public AArenaCarryable
{
	GENERATED_BODY()

public:
	AArenaBR_Ball();

	/** The place of the map's xBombSpawn, before BeginPlay: UT2004's own base and ball are built there, like the script does. */
	void SetMapPlace(const FTransform& Place);

	/** Throw from a character's hands. HomingTarget (optional) is a teammate the ball curves towards. */
	void LaunchFrom(AArenaCharacter* Thrower, const FVector& Start, const FVector& Velocity, AArenaCharacter* HomingTarget);

	/** Team of the last character that threw it (-1 if none / reset). */
	int32 GetLastThrowerTeam() const { return LastThrowerTeam; }
	AController* GetLastThrower() const { return LastThrower.Get(); }
	AArenaCharacter* GetHomingTarget() const { return HomingTarget.Get(); }
	/** Who had it since it left its base (GameObject.Assists). */
	const TArray<TWeakObjectPtr<AController>>& GetAssists() const { return Assists; }
	/** Whoever had it last threw it (bThrownBomb): only then it scores by itself. */
	bool IsThrown() const { return bThrown; }
	/** It flies after somebody (PHYS_Projectile). */
	bool IsPassed() const { return bGlides; }
	bool HasTrail() const { return Trail != 0; }
	/** xBombFlag.CanBePickedUpBy: bots don't go for it before the one who threw it may have it again. */
	bool IsWorthGoing(const AArenaCharacter& Who) const;
#if !UE_BUILD_SHIPPING
	/** Repeats throws that were logged on UT2004's server and says how far ours are from them. */
	void Compare(const FString& File);
#endif
	/** xBombFlag.ThrowSpeed (cm/s) */
	static constexpr float ThrowSpeed = 1300.f * 2.f;
	/** Seconds left until a loose ball returns (0 if it isn't). */
	float GetReturnCountdown() const;
	/** Clears thrower info (after a score). */
	void ClearThrowInfo();
	/**
	 * Watching a UT2004 server (Net/UE2NetWorld.h): the ball's own replicated static mesh and DrawScale (xBombFlag:
	 * E_Pickups.BombBall.FullBomb while loose); null restores our ball model (carried).
	 */
	void SetNetMesh(class UStaticMesh* Mesh, float DrawScale);

	// AArenaCarryable
	virtual bool CanBePickedUpBy(AArenaCharacter* Character) const override;
	virtual void OnPickedUp(AArenaCharacter* Character) override;
	virtual void OnDropped(AController* By) override;
	virtual void OnReturned(AController* By) override;
	virtual void OnLanded() override;
	virtual void BuildModel() override;
	virtual FString GetCarrierHudText() const override;

protected:
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void SteerFlight(float DeltaSeconds) override;
	virtual void OnFlown(const FVector& From, const FVector& To) override;
	virtual void HitWall(const FVector& Normal) override;
	virtual void OnTouched(AArenaCharacter* Character) override;
	/** Who it is passed to and where that one is: his middle and half his height (cm). */
	bool GetPassTarget(FVector& OutPlace, double& OutHalfHeight) const;
	void PlayBounce() const;
	void StartTrail(int32 Team);
	void StopTrail();
	void UpdateBeaconColor();
	bool BuildMapModel();
	/** xBombFlag: a ball, or the ring in the team's colour around who carries it. */
	void UpdateMapModel(int32 CarrierTeam);

	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> BeaconMaterial;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> CoreGlowMaterial;
	TWeakObjectPtr<AArenaCharacter> HomingTarget;
	TWeakObjectPtr<AController> LastThrower;
	int32 LastThrowerTeam = -1;
	int32 BeaconTeam = -2;
	TArray<TWeakObjectPtr<AController>> Assists;
	bool bThrown = false;
	/** It is steered still (its Tick is on), and the time since that was done last (SeekAccum). */
	bool bSeeks = false;
	float SeekTime = 0.f, SeekAge = 0.f;
	/** Its trail (TossTrail) by UT2004's own script. */
	int32 Trail = 0;
#if !UE_BUILD_SHIPPING
	/** In Compare: where that one stands. */
	TOptional<FVector> TestTarget;
#endif
	UPROPERTY() TObjectPtr<class UStaticMesh> OwnBallMesh;
	FTransform OwnBallTransform;
	/** Imported ball spawn pad at the home spot (not part of the moving model). */
	UPROPERTY() TObjectPtr<class UStaticMeshComponent> SpawnPad;
	TOptional<FTransform> MapPlace;
	bool bOnMap = false;
	/** The base and the core of the map's xBombSpawn, each lit for itself. */
	UPROPERTY() TArray<TObjectPtr<class AArenaMapPart>> MapParts;
};
