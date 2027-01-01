#pragma once

#include "CoreMinimal.h"
#include "ArenaProjectile.h"
#include "ArenaWebProjectile.generated.h"

class AArenaONS_Vehicle;
struct FArenaVehicleGun;

/**
 * One knot of the web that a Scorpion shoots (ONSRVWebProjectile). The first of them leads (ONSRVWebProjectileLeader): springs hold each to
 * the next, the web falls after some seconds, hovering vehicles that are driven suck it in, and it blows up as one: some time after a knot
 * got stuck, when something that is shot at touches it, or when it is stretched too far.
 */
UCLASS()
class OPENUT2K4_API AArenaWebProjectile : public AArenaProjectile
{
	GENERATED_BODY()

public:
	/** ONSRVWebLauncher.CeaseFire: so many of them side by side. */
	static void Launch(AArenaONS_Vehicle& Vehicle, const FArenaVehicleGun& Gun, AController& By, const FVector& From, const FVector& Way, int32 Count);

	virtual void Tick(float DeltaSeconds) override;

	/** Its web's first knot, and which of them it is. */
	const AArenaWebProjectile* GetLeader() const { return Web.IsValid() && Web->Knots.Num() ? Web->Knots[0].Get() : nullptr; }
	int32 GetNumber() const { return Number; }
	int32 GetWebTeam() const { return Web.IsValid() ? Web->Team : -1; }
	bool IsStuck() const { return bStuck; }

protected:
	virtual void OnCollisionHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit) override;
	virtual void OnCollisionOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult) override;
	virtual void OnProjectileStopped(const FHitResult& ImpactResult) override;
	virtual void LifeSpanExpired() override;

private:
	/** What all of a web share. */
	struct FWeb
	{
		TArray<TWeakObjectPtr<AArenaWebProjectile>> Knots;
		/** A knot has got stuck (NotifyStuck). */
		bool bStuck = false;
		double Since = 0.0;
		int32 Team = -1;
	};
	TSharedPtr<FWeb> Web;
	int32 Number = 0;
	/** What it is stuck to is one that it does more damage to (ExtraDamageClass). */
	bool bOnExtra = false;

	void Stick(AActor* To, const FHitResult& Hit);
	/** The springs, and what else moves them. */
	void Step(float DeltaSeconds);
	void DetonateWeb();
	void BlowUp();
};
