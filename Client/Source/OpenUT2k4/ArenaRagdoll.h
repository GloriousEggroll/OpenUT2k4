#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ArenaRagdoll.generated.h"

class UPhysicsAsset;
class USkeletalMesh;
class UStaticMeshComponent;
class USphereComponent;
class USkeletalMeshComponent;

/**
 * Ragdoll deaths and gibs.
 *
 * UT2004 used Karma ragdolls with per-skeleton collision data (the KarmaData .ka files are not converted). Here the physics
 * asset is built at runtime from the skeleton itself, so it works the same for meshes built from the content cache
 * (no physics asset) and for cooked imports, and needs no editor code (Shipping-safe: bodies are plain capsules and
 * spheres, which need no collision cooking):
 *  - bodies on the major bones of a biped (pelvis, spine, head, upper arm, forearm, hand, thigh, calf, foot; bone
 *    names matched case-insensitively, e.g. "bip01-l-forearm"), a capsule along each limb segment, the torso as
 *    capsules across the hips / chest, a sphere for the head; sizes are proportional to the skeleton's height,
 *  - a constraint from every body to the nearest ancestor body (frames at the child bone, cone / twist limits per
 *    joint type), no collision between jointed, sibling and grandparent bodies,
 *  - skeletons that are not bipeds (fewer than six matching bones, e.g. vertex-animated monsters) get none.
 * The asset is cached per skeletal mesh for the session.
 *
 * Gibs (AArenaGib): UT2004's xPawn.SpawnGibs pieces (XEffects Gib<Organic|Bot><Part> static meshes, fitted to
 * body-part sizes) thrown from the body with the killing momentum, a blood (or spark) burst and a gib sound.
 */
namespace ArenaRagdoll
{
	/** Physics asset for a mesh (built on first use and cached). nullptr when the skeleton is not a biped. */
	OPENUT2K4_API UPhysicsAsset* GetPhysicsAsset(USkeletalMesh* Mesh);

	/** How a kind of damage throws the dead: what xPawn.PlayDyingAnimation reads of a DamageType, in UE2 units per second. */
	struct FThrow
	{
		/** Along the shot, and upwards (xPawn.RagDeathVel and RagDeathUpKick, or the damage's own KDeathVel and KDeathUpKick). */
		float Speed = 200.f, Kick = 150.f;
		/** The blow's whole momentum counts instead of Speed (bKUseTearOffMomentum: run over). */
		bool bWholeMomentum = false;
		/** The blow doesn't push at all (bLeaveBodyEffect). */
		bool bNoPush = false;
		/** Nothing is left of him but gibs (bAlwaysGibs: a telefrag, a crusher). */
		bool bBursts = false;
		/** LevelInfo.KarmaTimeScale: Karma's time runs that much slower than the game's. */
		float TimeScale = 0.9f;
	};
	/** The blow that killed, in cm and seconds. */
	struct FBlow
	{
		FThrow Throw;
		/** Of the body before it. */
		FVector Velocity = FVector::ZeroVector;
		/** By the body's mass (Pawn.TearOffMomentum), and where it struck. */
		FVector Momentum = FVector::ZeroVector, Location = FVector::ZeroVector;
	};
	/** A pawn's body goes limp and is thrown as UT2004 does it. Center: the pawn's place. False: it has no bones for that. */
	OPENUT2K4_API bool Drop(USkeletalMeshComponent& Body, const FVector& Center, const FBlow& Blow);
	/**
	 * A limp body is struck again (xPawn, state Dying, TakeDamage): the blast of a kind of damage that throws bodies (bThrowRagdoll) sends it flying,
	 * another only pushes what is nearest to Location. Way: that of the blow's momentum.
	 */
	OPENUT2K4_API void Strike(USkeletalMeshComponent& Body, const FString& DamageType, const FVector& Way, const FVector& Location, float TimeScale = 0.9f);
	/** A bone and all that hangs on it is gone (xPawn.HideBone), limp or not. Bone: the skeleton's name, or UT2004's for the place ("spine"). */
	OPENUT2K4_API void TearOff(USkeletalMeshComponent& Body, FName Bone);
	/** Every frame from then on: it falls as Karma lets things fall, or rises (Lift). */
	OPENUT2K4_API void Fall(USkeletalMeshComponent& Body, float TimeScale = 0.9f);
	/**
	 * It is limp, and moves as such. UT2004 lets no more than LevelInfo.MaxRagdolls (4) do that at a time: another one stops the oldest,
	 * which stays as it lies (KMakeRagdollAvailable), except that of the player who looks at it. Ours stops when it has come to rest.
	 */
	OPENUT2K4_API bool IsLimp(const USkeletalMeshComponent& Body);

	/**
	 * How fast that point of a limp body moved when it struck something (cm per second of Karma's time, against what it struck), as Actor.KImpact
	 * is told it. Hit: of the component's OnComponentHit.
	 */
	OPENUT2K4_API FVector GetImpact(const USkeletalMeshComponent& Body, const FHitResult& Hit, float TimeScale = 0.9f);

	/** An InterpCurve of UT2004: what comes out for a value. */
	using FCurve = TArray<FVector2f>;
	/**
	 * Actor.KAddBoneLifter: a bone goes up from now on, as fast as Speed says of the seconds since then (UE2 units per second), and all that
	 * hangs on it with it. It lags behind by the seconds of Softness; sideways it is held by Friction times the force upwards.
	 */
	OPENUT2K4_API void Lift(USkeletalMeshComponent& Body, FName Bone, const FCurve& Speed, float Friction, const FCurve& Softness);
	/** Actor.KRemoveLifterFromBone, KRemoveAllBoneLifters (NAME_None). */
	OPENUT2K4_API void LetDown(USkeletalMeshComponent& Body, FName Bone);
	/** Actor.KSetActorGravScale: that share of the gravity pulls it. */
	OPENUT2K4_API void SetGravity(USkeletalMeshComponent& Body, float Share);
	/** Actor.KSetBlockKarma(False): nothing is in its way any more. */
	OPENUT2K4_API void PassThroughAll(USkeletalMeshComponent& Body);

	enum class EGibKind : uint8
	{
		Organic,     // red blood
		OrganicAlt,  // green blood (aliens)
		Robot,       // metal parts and sparks
		Jugg         // red blood, and now and then sparks
	};
	/** That of a player model ("SkeletalMeshes/Jugg/JuggMaleA"), as its species has it. */
	OPENUT2K4_API EGibKind GetGibKind(const FString& MeshPath);
	/** UT2004's class of it ("XEffects.xPawnGibGroup"). */
	OPENUT2K4_API FString GetGibGroup(EGibKind Kind);

	/**
	 * Throws a full set of gibs (UT2004: 2 torso, 2 head, 2 upper arm, 2 forearm, plus calves / hands when detailed)
	 * from Location with Velocity (body velocity + killing momentum). Returns false when no gib meshes are available.
	 */
	OPENUT2K4_API bool SpawnGibs(UWorld* World, const FVector& Location, const FVector& Velocity, EGibKind Kind, float SizeScale = 1.f);

	/**
	 * Test hook (non-shipping), -AutoDeathCam[=<count>]: the first <count> deaths (default 6) are each filmed by a
	 * camera that follows the body, with screenshots at 0.05, 0.5, 1.5 and 4 s (Saved/Screenshots/death_<n>_<step>.png).
	 */
	OPENUT2K4_API void DebugNotifyDeath(AActor* Body, const FString& Label);
}

/**
 * One flying body part that disappears after a few seconds: a simulated sphere (the gib meshes have no simple
 * collision, and converted meshes only complex collision) carrying the gib mesh.
 */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AArenaGib : public AActor
{
	GENERATED_BODY()

public:
	AArenaGib();

	UPROPERTY(VisibleAnywhere) TObjectPtr<USphereComponent> Body;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UStaticMeshComponent> Mesh;
};
