#pragma once

#include "CoreMinimal.h"
#include "ArenaCarryable.h"
#include "ArenaAS_Core.generated.h"

class AArenaAS_Objective;

/**
 * What attackers carry from one Assault objective to another (UT2k4Assault.GameObject_EnergyCore): AS-Junkyard's energy core,
 * the blueprints, canister and data sticks of the bonus packs. It appears at its ASOBJ_EnergyCore_Spawn once that is active,
 * taking it completes that objective, and only who carries it completes an ASOBJ_EnergyCore_Delivery. Lost, it lies there for
 * 25 seconds. Rules, numbers and words are those of UT2004's script and the map.
 */
UCLASS()
class OPENUT2K4_API AArenaAS_Core : public AArenaCarryable
{
	GENERATED_BODY()

public:
	AArenaAS_Core();

	/** Before BeginPlay: its objective, where that stands (its middle), and its mesh as UT2004 names it (FlagMesh, empty: the class's). */
	void SetSource(AArenaAS_Objective* InSpawn, const FTransform& InPlace, const FString& InMesh);
	AArenaAS_Objective* GetSpawnObjective() const { return Spawn.Get(); }
	const FString& GetMeshPath() const { return MeshPath; }
	/** ASOBJ_EnergyCore_Spawn.SetActive: there is none before its objective has been active once. */
	void Appear();
	/** ASOBJ_EnergyCore_Delivery.DisableObjective: it has arrived and is gone. */
	void Deliver();
	/** For a new round (ASOBJ_EnergyCore_Spawn.Reset). */
	void ResetCore();
#if !UE_BUILD_SHIPPING
	/** arena.TestCore: logs where on its carrier it hangs. */
	void TellPlace() const;
#endif
	/** It is somewhere in the level (carried, too). */
	bool Exists() const { return !IsDisabled(); }

	// AArenaCarryable
	virtual bool CanBePickedUpBy(AArenaCharacter* Character) const override;
	virtual void OnPickedUp(AArenaCharacter* Character) override;
	virtual void OnDropped(AController* By) override;
	virtual void OnReturned(AController* By) override;
	virtual void OnNetStateChanged() override;
	virtual void BuildModel() override;
	virtual FString GetCarrierHudText() const override { return FString(); }

protected:
	virtual void BeginPlay() override;
	virtual void HitWall(const FVector& Normal) override;
	/** UT2k4Assault.Message_PowerCore: 0 dropped by, 1 dropped, 3 picked up by, 4 reset. */
	void Tell(int32 Switch, const AController* Who) const;
	/** UnrealPawn.HoldGameObject: on the carrier's bone "spine". */
	void AttachToCarrier();

	TWeakObjectPtr<AArenaAS_Objective> Spawn;
	FTransform Place;
	FString MeshPath;
	bool bSpent = false;
};
