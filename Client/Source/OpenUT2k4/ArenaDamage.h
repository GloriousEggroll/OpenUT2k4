#pragma once

#include "CoreMinimal.h"
#include "ArenaDamage.generated.h"

class AArenaCharacter;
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
	 * What Projectile.HitWall does to a wall that moves (ArenaHitBoxes::IsWall) before the projectile explodes: all of its damage, wherever on the
	 * vehicle that is, and what its blast does to who sits there. The blast then leaves that vehicle out (HurtWall).
	 */
	OPENUT2K4_API void StrikeWall(AActor& Wall, float Damage, float Radius, float Momentum, const FVector& Way, AController* InstigatorController, AActor& Projectile,
		const FString& WeaponName, const FString& DamageType = FString());
	/** The kind of damage that ApplyDamage is dealing at the moment (vehicles and turrets take it through AActor::TakeDamage, which doesn't say). */
	OPENUT2K4_API const FString& GetTypeDealt();
	/** The same of its momentum, and where it hits. False: it is not said. */
	OPENUT2K4_API bool GetPushDealt(FVector& OutMomentum, FVector& OutPlace);

	/**
	 * Radial damage like UE2 Actor.HurtRadius: scale = 1 - (distance to the victim's centre - its radius) / Radius,
	 * line-of-sight check (ECC_Visibility against world statics). Momentum (launch speed in cm/s for a standard pawn,
	 * UE2 MomentumTransfer / Mass x 2) is applied from Origin towards the victim's centre, times the scale. The
	 * instigator takes self damage (rocket jumps) times SelfDamageScale (UE2: full; AArenaCharacter applies the
	 * DeathMatch rule for human players and the 0.6 self momentum). SparedTeam: nobody of that team is hurt (ONSMASCannon);
	 * Lift: so much more it throws upwards. Touched: what the projectile touched (Projectile.LastTouched). That is hurt even if the blast
	 * doesn't reach it, by no less than its radius / (radius + height).
	 */
	OPENUT2K4_API void ApplyRadialDamage(UWorld* World, const FVector& Origin, float Damage, float Radius, float Momentum,
		AController* InstigatorController, AActor* DamageCauser, const FString& WeaponName, float SelfDamageScale = 1.f,
		AActor* IgnoreActor = nullptr, const FString& DamageType = FString(), float OnVehicles = 1.f, int32 SparedTeam = -1, float Lift = 1.f, AActor* Touched = nullptr);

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
	/** Nothing of the level lies between two points (FastTrace). A line that ends right on a surface has not met it. */
	OPENUT2K4_API bool IsFree(const UWorld* World, const FVector& From, const FVector& To, const struct FCollisionQueryParams& Query);

	/**
	 * Whether somebody sees another pawn, as UT2004's client judges it for its scripts (Controller.LineOfSightTo) and for what it draws over
	 * pawns; measured. From the Eye its middle or its head must be free to see. Within 2000 units of From, the place of who looks, a side of it
	 * is enough. Place, Radius, Height: the other's cylinder (cm).
	 */
	OPENUT2K4_API bool SeesPawn(const FVector& Eye, const FVector& From, const FVector& Place, double Radius, double Height, TFunctionRef<bool(const FVector& A, const FVector& B)> Free);

	/**
	 * How far before a surface UT2004 says that a line has met it, along the line (cm). Measured at five angles and four lengths, always the same:
	 * 4 units before a static mesh, half a unit before all else.
	 */
	OPENUT2K4_API double GetLineGap(const struct FHitResult& Hit);

	/**
	 * What a box that does not turn meets of the level alone (Trace with an Extent; Half: half its size in cm). UE2 lets it go no nearer than 4 units,
	 * measured along its way (on one of less than 40 units: a tenth of it), and that counts for what lies no farther than that behind its end, too. Of a
	 * terrain only the middle of its underside knows, and like a line it stops half a unit before it. Volumes that keep players back stop it.
	 * Out.Location: where it stops, Out.Distance: how far that is. bActors: what moves counts, too. Asker: the class of UT2004 that
	 * asks; some volumes keep back only certain ones (without it: none of those counts).
	 */
	OPENUT2K4_API bool TraceBox(const UWorld* World, const FVector& From, const FVector& To, const FVector& Half, struct FCollisionQueryParams Query, struct FHitResult& Out,
		bool bActors = false, const FString& Asker = FString());
	/** Whether the level leaves room for such a box there (cm). */
	OPENUT2K4_API bool FitsBox(const UWorld* World, const FVector& Middle, const FVector& Half, const FString& Asker = FString());

	/**
	 * The first player on that way as UE2 sees him: an upright cylinder, wider and higher by Extent, half the size of the box that comes along (or
	 * zero). Null: none. Skip: these are none. Who is around From already is passed by, or met there (bFromInside).
	 */
	OPENUT2K4_API const AArenaCharacter* TracePlayers(const UWorld* World, const FVector& From, const FVector& To, const FVector& Extent,
		TFunctionRef<bool(const AArenaCharacter&)> Skip, bool bFromInside, double& OutTime, FVector& OutNormal);

	/** What a kind of damage does to vehicles, turrets, nodes and objectives, as a share of what it does to players (DamageType.VehicleDamageScaling). */
	OPENUT2K4_API float GetVehicleScale(const FString& DamageType);

	/**
	 * A vehicle or a turret of that team is lost: what its destroyer is told and gets for it (DeathMatch.VehicleScoreKill). Killed: who drove it, if that one
	 * is lost with it. bEjected: such vehicles throw them out alive. bScores: it is an important one.
	 */
	OPENUT2K4_API void ScoreVehicle(const AActor& Vehicle, int32 Team, AController* Killer, const AController* Killed, bool bEjected, bool bScores);
	/** What someone's skill leaves of the damage they do at the easier levels, and what is left of one's own to oneself (DeathMatch.ReduceDamage). */
	OPENUT2K4_API float GetSkillScale(const AController* By, const APawn& Victim);

	/** UT2004's kind of a damage, which knows what it looks like on a body and how it kills. */
	OPENUT2K4_API FString GetDamageType(const AActor* DamageCauser, const FArenaHitInfo& Info);
}
