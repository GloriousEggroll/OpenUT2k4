#pragma once

#include "CoreMinimal.h"
#include "ArenaUE2Looks.h"
#include "Components/ActorComponent.h"
#include "ArenaProjectileLook.generated.h"

class AArenaAmbientSound;
class AArenaEmitter;
class UArenaActorSpriteComponent;
class UMeshComponent;
struct FArenaUE2ActorDesc;

/**
 * What a UT2004 projectile looks like in flight, read from its class in the user's game: the mesh, which turns about itself as
 * RotationRate says, or the sprite; its light; what it sounds like in flight (AmbientSound); and what its script spawns to follow
 * it, which are effect classes of their own (ArenaUE2Effects): the smoke and the corona of a rocket, the ball of the shock rifle,
 * the glowing trail of a flak chunk.
 *
 * A follower is either fixed to the projectile (SetBase) or a trailer (PHYS_Trailer, measured in UT2004): that is where the
 * projectile is and looks back along the flight, or as the projectile with bTrailerSameRotation. A sprite with that is behind the
 * projectile by its Mass in units.
 */
UCLASS()
class OPENUT2K4_API UArenaProjectileLook : public UActorComponent
{
	GENERATED_BODY()

public:
	/** What the class alone does not tell. */
	struct FShot
	{
		/** LinkProjectile.Links. */
		int32 Links = 0;
		/** Who shot it, null if that is not known. */
		TWeakObjectPtr<const AActor> From;
		/** The shooter's team (0 is red), -1 if that is not known. */
		int32 Team = -1;
		/** The player here shot it. */
		bool bOwn = false;
		/** A server flies it. */
		bool bNet = false;
	};

	UArenaProjectileLook();

	/** Shows Projectile as that UE2 class from now on. Null, and nothing is shown, without the class or if its body is none of those above. */
	static UArenaProjectileLook* Create(AActor& Projectile, const FString& UE2Class, const FShot& Shot);
	/** The UE2 class behind a look of ours (FArenaProjectileParams.Style), empty if there is none. */
	static FString ClassOfStyle(FName Style);
	/** Reads the classes of the weapons' projectiles and loads what they show. */
	static void Preload();

	/** It hit a wall with that normal and bounces off, or stays there from now on. */
	void HitWall(bool bStays, const FVector& Normal);
	/** What stuck to a ceiling falls again (BioGlob). */
	void Fall();
	/** BioGlob.SetGoopLevel: its size, and with it its light. */
	void SetGoopLevel(int32 Level);
	/** Actor.DrawScale; a glob's light goes with that. */
	void SetDrawScale(double NewScale);
	/** ONSRVWebProjectile: the strand of its effect (BeamSubEmitterIndex) goes to that place (cm), null: it has none. */
	void SetStrand(const FVector* End);
	/** Actor.LightBrightness and LightRadius. */
	void SetLight(float Brightness, float Radius);
	/** Actor.SoundVolume, how loud it is in flight (0 to 255). Negative: as its class says. */
	void SetSoundVolume(int32 Volume);
	/** Plays there what something of that class sounds like in flight. Hum: the sound it has, or gets. */
	static void PlaySoundOf(const FString& UE2Class, TWeakObjectPtr<AArenaAmbientSound>& Hum, USceneComponent& At, int32 Volume = -1);
	/** How long an animation of its mesh takes (0: it has none of that name). */
	float GetLength(const TCHAR* Sequence) const;
	/** How large it is now, 1: as its class. */
	double GetGrowth() const { return ClassScale > 0.0 ? DrawScale / ClassScale : 1.0; }
	/** When it ends, what follows it goes at once too: a shock ball that a beam blew up. */
	void SetGoesAtOnce() { bGoesAtOnce = true; }
	/** Its light (type None: it has none). */
	const FArenaUE2Light& GetLight() const { return Light; }
	/** How its mesh is lit. */
	const FArenaActorLook& GetActorLook() const { return ActorLook; }
	/** Actor.Rotation: only some of them turn into their flight. */
	const FRotator& GetTurn() const { return Turn; }
	void SetTurn(const FRotator& NewTurn) { Turn = NewTurn; }
	/** The motor of one that is thrown out first has started. */
	bool HasMotorStarted() const { return MotorDelay <= 0.f; }
	/** What shows its body, null: it has none. */
	UMeshComponent* GetMesh() const { return Mesh; }
	/** Plays a sequence of an animated body, and Next once it is over. */
	void PlayAnim(const TCHAR* Sequence, bool bLoop, float Rate = 1.f, const TCHAR* Next = nullptr, float NextRate = 1.f);

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	struct FFollower
	{
		/** One of them. */
		TWeakObjectPtr<AArenaEmitter> Emitter;
		TWeakObjectPtr<UArenaActorSpriteComponent> Sprite;
		bool bTrailer = false, bSameRotation = false;
		/** So far behind the projectile (cm). */
		double Behind = 0.0;
		/** It goes at once with the projectile, else with the last of its particles. */
		bool bGoesAtOnce = false;
		/** Nothing of it in water. */
		bool bNotInWater = false;
		/** Of a sprite. */
		double DrawScale = 1.0;
		FVector DrawScale3D = FVector::OneVector;
		/** XEffects.RocketCorona: it flares up first, and has its size once it shrank again. */
		bool bFlares = false, bShrinks = false;
		/** Whoever looks through the projectile does not see it (a translocator's disc: Actor.bOwnerNoSee). */
		bool bOwnerNoSee = false;
		TWeakObjectPtr<AArenaAmbientSound> Hum;
	};

	bool Build(const FArenaUE2ActorDesc& Desc, const FShot& Shot);
	void AddFollowers(const FArenaUE2ActorDesc& Desc, const FShot& Shot);
	/** What its script does when the motor starts, some time after it was shot. */
	void StartMotor();
	void Follow(const FArenaUE2ActorDesc& Projectile, const FString& UE2Class, const FString& Skin, FFollower Follower, const FShot& Shot);
	/** What the scripts change of an effect right after they made it. */
	static void Adjust(AArenaEmitter& Emitter, const FArenaUE2ActorDesc& Desc, const FArenaUE2ActorDesc& Projectile, const FShot& Shot);
	void Place(float DeltaTime);
	/** Nothing new follows it: those that would stay go with their last particle. */
	void StopTrails();
	bool IsInWater() const;
	/** Makes the body, with that skin instead of its own. False: there is no such mesh. */
	bool AddMesh(const FString& StaticMesh, const FString& AnimatedMesh, const TArray<FString>& Skins);
	/** Its body is see-through from both sides (BioGlob): shows its far side only where UT2004 does. */
	void ShowFarSide(const FVector& Here);

	UPROPERTY() TObjectPtr<UMeshComponent> Mesh;
	/** Of a see-through body: its material, and that without the far side. */
	UPROPERTY() TObjectPtr<UMaterialInterface> BothSides;
	UPROPERTY() TObjectPtr<UMaterialInterface> NearSide;
	UPROPERTY() TObjectPtr<UArenaActorSpriteComponent> Sprite;
	TArray<FFollower> Followers;
	TWeakObjectPtr<AArenaAmbientSound> Hum;
	FArenaUE2Light Light;
	FArenaActorLook ActorLook;
	/** Actor.DrawScale3D, and the point of the mesh that is where the projectile is (cm). */
	FVector Proportions = FVector::OneVector, Pivot = FVector::ZeroVector;
	/** Actor.DrawScale, its class's and now. */
	double ClassScale = 1.0, DrawScale = 1.0;
	/** How it is turned, and by how much per second (degrees). */
	FRotator Turn = FRotator::ZeroRotator, TurnRate = FRotator::ZeroRotator;
	FVector Flight = FVector::ForwardVector;
	/** Its script turns it into its flight. */
	bool bFacesFlight = false;
	/** XWeapons.Grenade: it tumbles, and lies flat. */
	bool bTumbles = false;
	/** XWeapons.BioGlob: it sticks to walls, and moves there. */
	bool bGoop = false;
	/** Onslaught.ONSGrenadeProjectile: it bounces off walls and sticks to players and vehicles. */
	bool bSticks = false;
	/** What it sticks to, and how it is turned as seen from that. */
	TWeakObjectPtr<const USceneComponent> RidesOn;
	FQuat RideTurn = FQuat::Identity;
	/** Where the body's animations are, and which one comes after the present one. */
	FString Anims;
	const TCHAR* NextAnim = nullptr;
	float NextAnimRate = 1.f;
	bool bGoesAtOnce = false;
	float CullDistance = 0.f;
	/** Its motor starts in that time (s), 0: there is nothing to wait for. */
	float MotorDelay = 0.f;
	/** For that: its class and who shot it. */
	FString ClassPath;
	FShot ShotBy;
};
