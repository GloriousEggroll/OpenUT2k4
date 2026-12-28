#pragma once

#include "CoreMinimal.h"
#include "ArenaUE2Looks.h"
#include "GameFramework/Actor.h"
#include "ArenaBeams.generated.h"

class AArenaCharacter;
class AArenaEmitter;
class AArenaWeapon;
struct FArenaParticleParams;
struct FHitResult;

/**
 * The beams of UT2004's weapons, from their effect classes in the user's game. How such a beam is drawn is the emitters' matter
 * (FArenaParticleParams::EKind::Ray); here is what its script does: where it starts for whoever sees it, and what comes with it.
 */
namespace ArenaBeams
{
	/** One shot of a shock beam. */
	struct FShot
	{
		/** (cm) Start: only where a shield threw it back, it leaves the gun of its Shooter otherwise. */
		FVector Start = FVector::ZeroVector, End = FVector::ZeroVector;
		/** Of the part of the level it hit; zero: it hit something else, or nothing. */
		FVector Normal = FVector::ZeroVector;
		const AArenaCharacter* Shooter = nullptr;
		/** The player here shot it. */
		bool bOwn = false;
		/** A server tells of it. */
		bool bNet = false;
	};
	/**
	 * Shows one: Class (ShockBeamEffect or what extends it), its coil, the flash where it starts and what it leaves where it hits
	 * (ShockBeamEffect.SpawnEffects). False without UT2004's effects.
	 */
	OPENUT2K4_API bool Shoot(UWorld* World, const FString& Class, const FShot& Shot);
	/**
	 * The same for a mode of a weapon of ours, if it shoots shock beams. Hit: what stopped it, if anything did; ThrownBackAt: where
	 * a shield threw it back that it comes from.
	 */
	OPENUT2K4_API bool Shoot(const AArenaWeapon& Weapon, uint8 Mode, const FHitResult* Hit, const FVector& End, const FVector* ThrownBackAt = nullptr);
	/** The gun as it is seen, or a place in front of a shooter whose gun nobody has seen for a second. */
	OPENUT2K4_API FVector GetStart(const AArenaCharacter& Shooter, const FVector& End, bool bFromEyes = true);
}

/**
 * The link gun's beam for as long as it is held (LinkBeamEffect.Tick): it leaves the gun the way its holder looks and bends to its
 * end, swings after every move of the gun, and has up to four thinner ones around it, sparks at its end, a flash on the gun of the
 * others, a sphere about the player it links to, and two lights.
 */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AArenaLinkBeam : public AActor
{
	GENERATED_BODY()

public:
	/** What is known of it in a frame. */
	struct FState
	{
		/** Null: nobody here, it starts at Start. bTurret: it is that of a turret, which is here. bInside: and we look out of that. */
		AArenaCharacter* Holder = nullptr;
		bool bTurret = false, bInside = false;
		FVector Start = FVector::ZeroVector, End = FVector::ZeroVector;
		/** Links, LinkColor (1 red, 2 blue: it links or heals), bLockedOn, bHitSomething, LinkedPawn. */
		int32 Links = 0, Color = 0;
		bool bLockedOn = false, bHitSomething = false;
		const AActor* Linked = nullptr;
		/** As in ArenaBeams::FShot. */
		bool bOwn = false, bNet = false;
	};
	/** Asked in every frame, after everything has moved. False: the beam is no longer held. */
	using FAsk = TFunction<bool(FState&)>;

	AArenaLinkBeam();
	/** Class: LinkBeamEffect or what extends it. Null without UT2004's effects. */
	static AArenaLinkBeam* Make(UWorld* World, const FString& Class, FAsk&& Ask);

	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	/** One of its emitters, and what its class says of it. */
	struct FPart
	{
		TWeakObjectPtr<AArenaEmitter> Emitter;
		TSharedPtr<const FArenaParticleParams> Class;

		explicit operator bool() const { return Emitter.IsValid(); }
		FArenaParticleParams* Params() const;
		void Destroy();
	};
	FPart Spawn(const FString& Class, const FString& Skin = FString());
	/** It has another number of links, or another colour. */
	void Adjust(const FState& Now);
	void Shine(const FArenaUE2Light& Light, const FVector& Place, FName Slot);

	FAsk Ask;
	/** Flash: a turret's (that of one who holds it is on the gun: UArenaHeldEffects). */
	FPart Beam, Children[4], Sparks, Sphere, Flash;
	/** What Adjust has seen last. Nothing is adjusted before one of them changes, as in UT2004. */
	int32 Links = 0, Color = 0;
	bool bFlash = false;
	int32 NumChildren = 0;
	FString Skin;
	FArenaUE2Light Light, SparksLight;
	/** mWaveAmplitude (units), and how the beam was in the last frame. */
	double Swing = 0.0;
	FVector LastPlace = FVector::ZeroVector, LastWay = FVector::ForwardVector;
	/** World seconds when it burnt the wall last. */
	double ScorchTime = 0.0;
};
