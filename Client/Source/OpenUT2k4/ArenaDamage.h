#pragma once

#include "CoreMinimal.h"
#include "ArenaDamage.generated.h"

class AActor;
class AController;

/** Extra info attached to damage dealt by arena weapons (kill messages, headshots, momentum). */
USTRUCT()
struct FArenaHitInfo
{
	GENERATED_BODY()

	UPROPERTY() FString WeaponName;
	/** UT2004's kind of damage ("XWeapons.DamTypeRocket"); empty: that of the projectile or the weapon (ArenaDamage::GetDamageType). */
	UPROPERTY() FString DamageType;
	UPROPERTY() FVector Momentum = FVector::ZeroVector;
	/** Where the damage hit the victim (UE2 TakeDamage HitLocation); zero = unknown. */
	UPROPERTY() FVector HitLocation = FVector::ZeroVector;
	UPROPERTY() bool bHeadshot = false;
	UPROPERTY() bool bRadial = false;
};

namespace ArenaDamage
{
	/**
	 * Apply damage to an actor. For AArenaCharacter victims, routes to AArenaCharacter::ReceiveArenaDamage
	 * (handles shields, momentum, team damage, kill credit). Other actors get a plain TakeDamage call.
	 */
	OPENUT2K4_API float ApplyDamage(AActor* Victim, float Damage, AController* InstigatorController, AActor* DamageCauser, const FArenaHitInfo& Info);

	/**
	 * Radial damage like UE2 Actor.HurtRadius: scale = 1 - (distance to the victim's centre - its radius) / Radius,
	 * line-of-sight check (ECC_Visibility against world statics). Momentum (launch speed in cm/s for a standard pawn,
	 * UE2 MomentumTransfer / Mass x 2) is applied from Origin towards the victim's centre, times the scale. The
	 * instigator takes self damage (rocket jumps) times SelfDamageScale (UE2: full; AArenaCharacter applies the
	 * DeathMatch rule for human players and the 0.6 self momentum).
	 */
	OPENUT2K4_API void ApplyRadialDamage(UWorld* World, const FVector& Origin, float Damage, float Radius, float Momentum,
		AController* InstigatorController, AActor* DamageCauser, const FString& WeaponName, float SelfDamageScale = 1.f,
		AActor* IgnoreActor = nullptr, const FString& DamageType = FString());

	/**
	 * What the shot of a gun that hits at once meets: world geometry that players cannot pass either or only shots stop at, pawns, vehicles,
	 * projectiles. False: nothing, up to To.
	 */
	OPENUT2K4_API bool TraceShot(const UWorld* World, const FVector& From, const FVector& To, struct FCollisionQueryParams Query, struct FHitResult& Out);

	/**
	 * What a point meets of the level alone. That can be other triangles than those a box meets: a mesh may have a simple shape for
	 * players, a volume may keep back nothing but them.
	 */
	OPENUT2K4_API bool TraceLevel(const UWorld* World, const FVector& From, const FVector& To, struct FCollisionQueryParams Query, struct FHitResult& Out);

	/** UT2004's kind of a damage, which knows what it looks like on a body and how it kills. */
	OPENUT2K4_API FString GetDamageType(const AActor* DamageCauser, const FArenaHitInfo& Info);
}
