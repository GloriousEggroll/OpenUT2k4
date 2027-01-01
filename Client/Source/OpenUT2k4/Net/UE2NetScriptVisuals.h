#pragma once

#include "CoreMinimal.h"
#include "../ArenaOverlay.h"
#include "../ArenaRuntimeSkeletal.h"
#include "../ArenaSounds.h"
#include "../ArenaUE2Looks.h"
#include "GameFramework/Actor.h"
#include "UE2NetScriptVisuals.generated.h"

struct FUSClass;
struct FUSObject;
class USceneComponent;

/**
 * What the server's client-side script shows (Docs/UE2Net.md "Mod client-side code"): the actors a mod's simulated code
 * spawns on our side in the UE2 client mirror (an Odin's ion cannon attachment, a weapon's muzzle flash emitter, a
 * projectile's trail ...). Each frame the script actors' drawing state is mirrored to a native actor:
 *
 *  - DrawType DT_Mesh (its skeletal mesh, playing what PlayAnim / LoopAnim ask, its bones turned by SetBoneRotation:
 *    ArenaScriptAnim.h; what the animation brings along, and its end, are for the caller: TakeAnimSteps), DT_StaticMesh (its
 *    static mesh), DT_Sprite (its texture, facing the viewer), Emitter / xEmitter classes (ArenaUE2Effects: the class's own
 *    emitters)
 *  - Skins, DrawScale x DrawScale3D, PrePivot, bHidden, bAlwaysFaceCamera, AmbientGlow / bUnlit, the light of bDynamicLight actors, what glows
 *    on it (SetOverlayMaterial)
 *  - what shots meet, if it blocks them (a turret's base)
 *  - AmbientSound: what it hums as long as it is there
 *  - where: on its Base's bone (AttachToBone: AttachmentBone, RelativeLocation / RelativeRotation), its Base being a
 *    replicated actor (the native component that shows it) or another script actor; as a trailer (PHYS_Trailer) with its
 *    Owner; else its Location / Rotation (which UE2NetScriptMovement moves)
 *
 * An emitter lives as long as its script actor, which ends by itself where UE2 does that: with the last of its particles, if it
 * has AutoDestroy or is an xEmitter without mRegen. What script sets on it or calls while it plays counts for the particles to
 * come (a flash's mStartParticles or SpawnParticle with every shot).
 *
 * Not drawn: the editor's icons (Engine.S_...) on what has no texture of its own. Projectors leave marks on the level by
 * themselves (Projector.AttachProjector, UScript/UScriptNativesEngine.cpp).
 */
class FUE2NetScriptVisuals
{
public:
	explicit FUE2NetScriptVisuals(UWorld* InWorld);
	~FUE2NetScriptVisuals();

	/**
	 * Mirrors Actors (live script actors spawned on our side). Mirrored(O) is the native component of a replicated actor's
	 * mirror, null for others.
	 */
	void Sync(const TArray<FUSObject*>& Actors, TFunctionRef<USceneComponent*(FUSObject*)> Mirrored);
	/** One of them as it is now. False: there is nothing to see of it. */
	bool Show(FUSObject* Obj, TFunctionRef<USceneComponent*(FUSObject*)> Mirrored);
	/**
	 * What shows it goes on without it from now on, until its LifeSpan is over or its last particle is gone: for effects that
	 * have no code of their own to run, whose script actor is then needed no more. False: it would never end.
	 */
	bool Release(FUSObject* Obj);
	/** Emitter actors whose particles are done (UE2 Emitter.AutoDestroy): the caller destroys their script actors. */
	TArray<FUSObject*> TakeFinished() { return MoveTemp(Finished); }
	/** An animation of an actor has come to one of its events, or to its end. */
	struct FAnimStep
	{
		FUSObject* Actor = nullptr;
		/** Unset: that was all of it. */
		TOptional<FArenaAnimNotify> Event;
		/** What follows from it (USActors::AnimEvent, AnimEnd): the caller has to do that, as with all of its script. */
		void Tell() const;
	};
	TArray<FAnimStep> TakeAnimSteps() { return MoveTemp(AnimSteps); }
	/** A script actor goes: what shows it goes with it, before the script world frees it (its address may then be another's). */
	void Forget(FUSObject* Obj);
	/** The native actor showing a script actor, if any, and that of its components which is what the script's Mesh or StaticMesh is. */
	AActor* Find(FUSObject* Obj) const;
	USceneComponent* FindBody(FUSObject* Obj) const;
	/** The vehicle of ours that an actor stands for or is a part of (a turret, its base): what a shot has hit that meets it. Null: only itself. */
	TFunction<AActor*(FUSObject*)> StandsFor;
	/**
	 * The path under which ArenaRuntimeContent has a script's material: that in its package, or for one that its code has made
	 * (new class'Combiner', ObjectPool.AllocateObject) one that stands for what it is now, with what is below it.
	 */
	static FString GetMaterialPath(const FUSObject* Material);
	/** Those of an actor's Skins. */
	static TArray<FString> GetSkins(FUSObject* Obj);
	/** What moves an actor that is drawn from its script: a projectile's native actor. Null: it is where its script says. */
	TFunction<USceneComponent*(FUSObject*)> MovedBy;
	/**
	 * One that a HUD draws around the eye (Canvas.DrawActor: the cabin of a turret for who sits in it, Vehicle.HUDOverlay, or his gun there),
	 * hidden or not: it goes along with View, that far from it, and is drawn in the field of view of what is held in the hands.
	 */
	struct FOnView
	{
		FUSObject* Obj = nullptr;
		TWeakObjectPtr<USceneComponent> View;
		FVector Offset = FVector::ZeroVector;
		FRotator Turn = FRotator::ZeroRotator;
	};
	FOnView OnView;
	/** The vehicle from inside of which the world is seen: some of what belongs to it isn't, then (Actor.bOwnerNoSee). */
	FUSObject* SeenFrom = nullptr;
	int32 Num() const { return Visuals.Num(); }
	/** What an actor hums (its ambient sound), for those that something else shows. Without the actor: nothing any more. */
	static void Play(FUSObject* Obj, TWeakObjectPtr<class AArenaAmbientSound>& Hum, USceneComponent* At);
	static ArenaSounds::FHum GetHum(const FUSObject& Obj);
	/** How UE2 lights the actors of a class. */
	static FArenaActorLook GetLight(FUSClass* Class);
	/** How it lights this one. */
	static FArenaActorLook GetLook(FUSObject* Obj);
	/** For the summary log: visuals made by kind. */
	FString Describe() const;

private:
	struct FVisual;
	TWeakObjectPtr<UWorld> World;
	TMap<FUSObject*, TSharedPtr<FVisual>> Visuals;
	TArray<FUSObject*> Finished;
	TArray<FAnimStep> AnimSteps;
	int32 MadeMeshes = 0, MadeStaticMeshes = 0, MadeEmitters = 0, AnimsPlayed = 0;
};

/** Native body of a client-side script actor (FUE2NetScriptVisuals). */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AUE2NetScriptVisual : public AActor
{
	GENERATED_BODY()

public:
	AUE2NetScriptVisual();

	UPROPERTY() TObjectPtr<USceneComponent> Root;
	UPROPERTY() TObjectPtr<class USkeletalMeshComponent> Skeletal;
	UPROPERTY() TObjectPtr<class UStaticMeshComponent> Static;
	UPROPERTY() TObjectPtr<class UArenaActorSpriteComponent> Sprite;
	double SpriteScale = 1.0;
	FVector SpriteScale3D = FVector::OneVector;
	/** The class's emitter actor (attached to this one). */
	UPROPERTY() TObjectPtr<class AArenaEmitter> Emitter;
	TWeakObjectPtr<class AArenaAmbientSound> Hum;
	/** How the script object is lit and what light it gives (Actor's lighting properties). */
	FArenaActorLook Look;
	FArenaUE2Light Light;
	/** What glows on it. */
	UPROPERTY(Transient) FArenaOverlay Overlay;
	/** The vehicle of ours that stands for it or for what it is a part of (a turret, its base), for what hits it. */
	TWeakObjectPtr<AActor> StandsFor;
	/**
	 * Shots meet it from now on, or do so no more. Whole: whose parts they meet then, null: its own. Cylinder: its collision
	 * cylinder (radius, half its height; units of UE2), for a mesh of a pawn that has no boxes for them.
	 */
	void SetMeetsShots(bool bMeets, AActor* Whole = nullptr, const FVector2D& Cylinder = FVector2D::ZeroVector);
	/** Our pawn walks against it and stands on it (bBlockActors): a cylinder of that radius and half height (UE2 units), or its static mesh. */
	void SetBlocksPawns(bool bBlocks, const FVector2D& Cylinder = FVector2D::ZeroVector);
	/** Where a shot meets it on its way (0 .. 1). */
	bool FindShot(const FVector& From, const FVector& To, const FVector& Extent, double& OutTime, FVector& OutNormal) const;

	/**
	 * PHYS_Trailer, as measured in UT2004: it is where its owner is. It looks back along the owner's flight (up, if that
	 * rests), or with bTrailerSameRotation where the owner looks, or with bTrailerAllowRotation where script turned it. A
	 * sprite keeps its rotation, and with bTrailerSameRotation it is by its Mass in units behind where the owner looks, or
	 * with bTrailerPrePivot by its PrePivot beside it, along the world's axes.
	 */
	struct FTrailer
	{
		bool bSprite = false, bSameRotation = false, bAllowRotation = false, bPrePivot = false;
		double Mass = 0.0;
		FVector PrePivot = FVector::ZeroVector;

		/** Of an owner there, that looks so and is so fast (any unit). Own: its rotation so far. */
		FTransform Place(const FVector& Owner, const FQuat& Looks, const FVector& Velocity, const FQuat& Own) const;
		bool KeepsRotation() const { return bSprite || bAllowRotation; }
	};
	/** It trails that one from now on, null: it does not. */
	void SetLeader(USceneComponent* Leader, const FTrailer& How);
	/**
	 * bAlwaysFaceCamera, as measured: only a vertex mesh follows it. That is turned by its own rotation, and then as a whole:
	 * X to the right as seen from where the viewer is, Y down, Z towards the viewer. Right above or below it nothing is drawn.
	 */
	void SetFacesViewer(bool bFaces);
	/** It is on its own from now on, for so many seconds (0: for good), and with bWithParticles until its emitter is done. */
	void LetGo(float Seconds, bool bWithParticles);

	virtual void Tick(float DeltaSeconds) override;

protected:
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	void Trail();
	void FaceViewer();

	/** What shots meet of its skeletal mesh, or of its static one. */
	UPROPERTY() TArray<TObjectPtr<class UBoxComponent>> HitBoxes;
	UPROPERTY() TObjectPtr<class UStaticMeshComponent> HitMesh;
	UPROPERTY() TObjectPtr<class UStaticMeshComponent> Blocker;
	bool bMeetsShots = false;
	void DropHitParts();
	TWeakObjectPtr<USceneComponent> Leads;
	FTrailer Trailer;
	bool bEndsWithParticles = false;
	bool bFacesViewer = false;
};
