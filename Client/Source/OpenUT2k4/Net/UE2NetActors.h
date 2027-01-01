#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "../ArenaArtVehicles.h"
#include "../ArenaCharacter.h"
#include "../ArenaEmitters.h"
#include "../ArenaOverlay.h"
#include "../ArenaProjectileLook.h"
#include "../ArenaScriptEffects.h"
#include "../ArenaUE2Looks.h"
#include "../ArenaUE2World.h"
#include "../ArenaVehicleDrive.h"
#include "../ArenaWeaponsExtra.h"
#include "UE2NetModWeapons.h"
#include "UE2NetSimulatedPawn.h"
#include "UE2NetActors.generated.h"

class UStaticMeshComponent;
class UPointLightComponent;
class USkeletalMeshComponent;
class UPoseableMeshComponent;
class UMeshComponent;
class UAudioComponent;
class UBoxComponent;
class UPrimitiveComponent;
class USoundBase;
namespace ArenaArtFX { struct FProjectileArt; }
namespace ArenaArt { struct FWeaponArt; struct FCharacterModel; }

namespace UE2NetActors
{
	/**
	 * Our weapon class for a UE2 weapon or attachment class ("XWeapons.RocketAttachment", "RocketLauncher",
	 * "TransLauncher" ...), matched by the short name's prefix; null when we have none.
	 */
	OPENUT2K4_API UClass* WeaponClassFor(const FString& UE2Class);
}

/**
 * Native stand-ins for actors a UT2004 server replicates (step 3 of Docs/UE2Net.md). They only show what the server
 * says: no gameplay, no collision with the world's gameplay actors (pickups, flags, triggers), no damage. The world
 * layer (UE2NetWorld.h) creates them and feeds them the decoded properties.
 */

/**
 * A replicated pawn (xPawn / UnrealPawn): our character body (player model from the PRI's CharacterName, team skin,
 * its script's animation) moved between two words of the server as UT2004's client does it (FUE2NetSimulatedPawn), the
 * weapon attachments in its hands, and the ragdoll / gibs when the server tears it off.
 */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AUE2NetPawn : public AArenaCharacter
{
	GENERATED_BODY()

public:
	AUE2NetPawn();

	/**
	 * Player model for a UT2004 character name (UPL record: mesh + body skin); falls back to a pick by player id. It is settled
	 * once per life (xPawn.PostNetReceive), whatever the player chooses meanwhile.
	 */
	void SetCharacter(const FString& CharacterName, int32 PlayerId);
	/** The server's word on him, all of one moment (UE2 units). What it doesn't mention stays as it is. */
	struct FNetWord
	{
		TOptional<FVector> Place, Velocity;
		/** Place is measured from there: a lift, a vehicle. */
		TWeakObjectPtr<AActor> Base;
		/** Rotation.Yaw. */
		TOptional<int32> Yaw;
		/** Pawn.bSimulateGravity: he neither swims nor flies. */
		TOptional<bool> bGravity;
		/** Half of his size (CollisionHeight), and bIsCrouched. */
		TOptional<float> Height;
		bool bCrouched = false;
		/** He is put there, however far that is. */
		bool bFirst = false;
		double Time = 0.0;
	};
	/** It counts once he has moved on in this frame as he did before (FUE2NetSimulatedPawn); the first one at once. */
	void Tell(FNetWord Word);
	/** Physics, which the server says only once. */
	void SetNetPhysics(uint8 InPhysics) { Sim.Physics = InPhysics <= FUE2NetSimulatedPawn::PHYS_Flying ? InPhysics : FUE2NetSimulatedPawn::PHYS_None; }
	/** CollisionRadius (UE2 units): monsters have their own. */
	void SetNetRadius(float RadiusUU) { CollisionHalfWidth = RadiusUU * ArenaUE2World::Scale; }
	/** Pawn.ViewPitch (one byte: pitch / 256). */
	void SetNetViewPitch(uint8 InViewPitch) { ViewPitchByte = InViewPitch; }
	uint8 GetNetViewPitch() const { return ViewPitchByte; }
	virtual uint8 GetViewPitch() const override { return ViewPitchByte; }
	/** Of its rotation: who swims or flies lies along his look (UE2 units). */
	void SetNetPitch(int32 PitchUU) { NetPitch = PitchUU; }
	virtual double GetBodyPitch() const override { return double(int16(uint16(uint32(NetPitch)))) * 360.0 / 65536.0; }
	/** Third-person weapon from the attachment class ("XWeapons.RocketAttachment"); empty hides it. */
	void SetNetWeapon(const FString& AttachmentClass);
	const FString& GetNetWeapon() const { return WeaponClassName; }
	/** The one in the left hand (AssaultAttachment.bDualGun), and where on it (units). Channel: its own. */
	void SetNetSecond(int32 Channel, const FString& AttachmentClass, const FVector& Place, const FRotator& Rotation, float Scale);
	/** Whether that channel, which is gone now, was the one in the left hand. */
	bool LoseNetSecond(int32 Channel);
	/** The attachment fired (FlashCount changed): fire animation and what flashes. Links: LinkAttachment.Links. bOwnEffects: a mod's
	 *  attachment, whose script shows it. */
	void NetFired(uint8 FiringMode, int32 Links = 0, bool bOwnEffects = false);
	/** Its trigger is let go (FlashCount 0). */
	void NetFiresNoMore() { StopShooting(); }
	/** What a pawn looks like by its class and what the server says of it, if it is no player whose character has a name (units of UE2). */
	struct FKindLook
	{
		/** Its class, if that is none of the players' (a monster, an animal): it gives the names of the animations as well. */
		FString Class;
		FString Mesh;
		TArray<FString> Skins;
		uint8 Glow = 0;
	};
	void SetKind(const FKindLook& InLook);
	bool HasKind() const { return !Kind.Mesh.IsEmpty(); }
	bool IsOfOwnKind() const { return !Kind.Class.IsEmpty(); }
	uint8 GetKindGlow() const { return Kind.Glow; }
	/** Actor.PrePivot, DrawScale and DrawScale3D, of one with a look of its own. */
	void SetKindPlace(const FVector& PrePivot, const FVector& Scale);
	/** Actor.SimAnim (FArenaPawnAnim::Take). */
	struct FSimAnim
	{
		FName Sequence;
		bool bLoop = false;
		uint8 Rate = 124, Frame = 127, TweenRate = 0;
	};
	void SetNetAnim(const FSimAnim& Anim);
	virtual FString GetGibGroup() const override;
	virtual double GetMeshHeight() const override;
	/** Pawn.AnimAction ("Weapon_Switch", taunts ...). */
	void NetAnimAction(FName Action);
	/** Pawn.bIsWalking. */
	void SetNetWalking(bool bWalking);
	/** bTearOff: the server killed this pawn. Momentum / hit location in UE2 units; bGib for gibbing damage. */
	void NetDie(const FVector& MomentumUU, const FVector& HitLocationUU, bool bGib, const FString& DamageType = FString());
	bool IsNetDead() const { return bNetDead; }
	virtual float GetHalfHeight() const override { return CollisionHalfHeight; }
	virtual float GetHalfWidth() const override { return CollisionHalfWidth; }
	virtual bool IsRemote() const override { return true; }
	virtual AArenaPhysicsVolume* GetVolume() const override { return IsAlive() ? Sim.GetVolume() : Super::GetVolume(); }
	virtual bool IsRiding() const override { return !bNetDead && NetVehicle.IsValid(); }
	virtual FRotator GetBodyRotation() const override { return IsRiding() ? SeatRotation : Super::GetBodyRotation(); }
	/** One of Invasion's monsters (its class is a SkaarjPack.Monster). */
	bool bNetMonster = false;
	/** Its class on the server ("XGame.xPawn"). */
	FString UE2Class;
	/** This was the player at this screen. */
	void SetOwnBody() { Corpse.bOwn = true; }
	/** A Freeze Tag pawn's replicated bFrozen: the pose stops where it is and Ice is drawn over the body (the mod's
	 *  client Tick: StopAnimating, skins plus its frost material); false thaws it back. */
	void SetNetFrozen(bool bFrozen, UMaterialInterface* Ice);
	bool IsNetFrozen() const { return bNetFrozen; }
	/** The match or the round is over: he keeps the pose of that moment (Pawn.TurnOff). */
	void SetNetStopped(bool bStop);
	/** Skins a mod's client code gives the pawn (Actor.Skins set by its simulated script: a bright skin, a team skin of
	 *  its own); null entries keep ours. Applied over the model's materials. */
	void SetScriptSkins(const TArray<UMaterialInterface*>& Skins);
	/** bUnlit as the code of a mod sets it on the pawn. */
	void SetScriptUnlit(bool bInUnlit);
	bool IsUnlit() const { return bScriptUnlit; }
	/** Driving a vehicle (Vehicle.Driver): in its seat there or hidden, carried along with it. */
	void SetNetVehicle(AActor* Vehicle);
	AActor* GetNetVehicle() const { return NetVehicle.Get(); }
	/** Actor.bHidden: he sits in a closed vehicle, for example. */
	void SetNetHidden(bool bInHidden);
	/** World location of the weapon muzzle (third-person weapon tip, else the eyes). */
	FVector GetMuzzleLocation() const;
	/** Camera: behind the pawn (the server's ClientSetBehindView), turned by whoever watches, or first person. */
	static bool bBehindView;
	/** In a demo: where the one looks whose pawn it is (his controller's rotation), as exactly as it was. */
	TOptional<FRotator> DemoLook;
	virtual bool IsSeenFromBehind(const APlayerController& Viewer) const override { return bBehindView; }
	/** Which way the server last said that he is turned (65536 units). */
	int32 GetNetYaw() const;
	/** Statistics: PawnPosition updates and the distance between the shown and the received location at each one. */
	static int32 NumCorrections;
	static double SumCorrection;
	static float MaxCorrection;

	virtual FRotator GetViewRotation() const override;
	virtual FRotator GetBaseAimRotation() const override;
	virtual void CalcCamera(float DeltaTime, struct FMinimalViewInfo& OutResult) override;
	/** Never hurt locally: the server decides. */
	virtual float TakeDamage(float DamageAmount, struct FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser) override { return 0.f; }
	virtual void FellOutOfWorld(const class UDamageType& DmgType) override {}

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void PossessedBy(AController* NewController) override {}

	void ApplyModel();
	/** The same as soon as it has to be shown: a pawn whose player nobody has named looks as xPawn's class says. */
	void WearModel();
	void ApplyCharacterSkin();
	FKindLook Kind;
	FVector KindPivot = FVector::ZeroVector, KindScale = FVector::OneVector;
	TOptional<FSimAnim> FirstAnim;
	bool ApplyKind();
	/** The animation it dies with, for who has no body that could fall by itself: by the code of its class. */
	bool PlayKindDeath(const FString& DamageType, const FVector& Place, const FVector& Velocity);
	bool bFalls = false;
	const ArenaArt::FCharacterModel* Model = nullptr;
	const ArenaArt::FCharacterModel* AppliedModel = nullptr;
	int32 ModelPlayerId = 0;
	int32 LastTeam = -100;
	FString CharSkin;
	FString CharSkinPkg;
	FString FaceSkin;
	bool bCharacterKnown = false, bCharacterSettled = false;
	void LookLike(const FString& CharacterName, int32 PlayerId);
	bool bModelApplied = false;
	/** What he did before he had a body to do it with. */
	FName FirstAction;
	/** Spawned before its PRI named the character: drawn only once the model and its skins are applied (or the
	 *  stock pick after a second), never first as the bare body or a model without its skin. */
	bool bAwaitModel = false;
	void SetBodyShown(bool bShown);
	const ArenaArt::FWeaponArt* WeaponArt = nullptr;
	FString WeaponClassName;

	/** Where he is and how he moves, between two words of the server and at each. */
	FUE2NetSimulatedPawn Sim;
	TArray<FNetWord, TInlineAllocator<2>> Words;
	void Take(const FNetWord& Word);
	/** What takes him along moves before he does. */
	TWeakObjectPtr<AActor> Carrier;
	void ShowWhereHeIs();
	float NetYaw = 0.f;
	int32 NetPitch = 0;
	bool bHasNetPosition = false;
	bool bNetStopped = false;
	uint8 ViewPitchByte = 0;
	/** Where he looks, for who looks through his eyes (PlayerController.BlendRot); his body turns by itself (FArenaPawnAnim). */
	float SmoothPitch = 0.f;
	float SmoothYaw = 0.f;
	bool bNetDead = false;
	int32 SecondChannel = 0;
	float CollisionHalfHeight = 88.f;
	float CollisionHalfWidth = 50.f;
	TWeakObjectPtr<AActor> NetVehicle;
	bool bNetHidden = false;
	/** How his seat is turned; and where one saw him sit in the one that he has left in that frame. */
	FRotator SeatRotation = FRotator::ZeroRotator;
	FTransform SeatLeft;
	uint64 SeatLeftIn = 0;
	/** The ice about a frozen body (Freon). */
	UPROPERTY() TObjectPtr<UMaterialInterface> IceOverlay;
	bool bNetFrozen = false;
	UPROPERTY() TArray<TObjectPtr<UMaterialInterface>> ScriptSkins;
	bool bScriptSkinsApplied = false;
	bool bScriptUnlit = false;
	/** What was there before the ice (the team rim of a model without team skins), and the ice while it is on the body. */
	TWeakObjectPtr<UMaterialInterface> RestOverlay, ShownIce;
	/** Frozen: where the mod's own code doesn't put the ice into the skins, it is a layer on top of them. */
	void UpdateIce();
};

/**
 * A replicated projectile. As on any client of UT2004 it flies here by itself: what it hits and when its time is up is for us to
 * see, and what that means is in the code of its class (UArenaScriptEffects::RunProjectile). Most of them (bNetTemporary) the
 * server sends once and never mentions again. Of the others it says when they are gone, and moves them.
 */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AUE2NetProjectile : public AActor
{
	GENERATED_BODY()

public:
	AUE2NetProjectile();

	/**
	 * What it looks like: UE2Class, shot like that. Without the class the art of ArenaArtFX's projectile table (Style: "Rocket",
	 * "FlakChunk" ...; size scale), which its effects on impact are from in any case.
	 */
	void Setup(FName InStyle, float InScale, const FLinearColor& InGlow, const FString& InClass, const UArenaProjectileLook::FShot& Shot);
	/** Its class's own code flies it and draws it (FUE2NetScriptHUD::Fly), this only finds out what it meets. To be said before Setup. */
	void SetByScript(bool bInByScript) { bByScript = bInByScript; }
	bool IsByScript() const { return bByScript; }
	/** Who shot it (it does not hit them), and what the server sent of its properties (UArenaScriptEffects::FActor::Values). */
	void SetScript(const AActor* InShooter, TArray<TPair<FName, FString>>&& InValues);
	/** The box UE2 moves it with (Actor.CollisionRadius and CollisionHeight, UE2 units), 0: a point. */
	void SetCollision(float Radius, float Height) { Extent = FVector(Radius, Radius, Height) * ArenaUE2World::Scale; }
	virtual FVector GetVelocity() const override { return Velocity; }
	/** Seen through by the player whose translocator threw it. */
	virtual void CalcCamera(float DeltaTime, struct FMinimalViewInfo& OutResult) override;
	void SetNetVelocity(const FVector& VelocityUU);
	void SetNetLocation(const FVector& LocationUU);
	void SetNetPhysics(uint8 InPhysics) { Physics = InPhysics; }
	/** ONSRVWebProjectile: the number of its web's leader, and its own in there. */
	void SetWeb(int32 Leader, int32 Number) { Web = Leader; WebNumber = Number; }
	/** Projectile.bSwitchToZeroCollision: it hits a wall with its exact place, not with its box. */
	void SetShrinks(bool bInShrinks) { bShrinks = bInShrinks; }
	/** Actor.bBounce: it falls with half the gravity. */
	void SetBounces(bool bInBounces) { bBounces = bInBounces; }
	/** Actor.bIgnoreTerminalVelocity: it may fall faster than the volume allows. */
	void SetUnlimited(bool bInUnlimited) { bUnlimited = bInUnlimited; }
	/** One of its properties has another value now (as in Values), its class's code goes by that. */
	void SetNetValue(FName Property, const FString& Value);
	/** In that time its class's timer goes off (s). */
	void SetTimer(float Seconds) { Fuse = Seconds; }
	/** The server found it lying there already: its class's code hasn't heard of that yet (PostNetBeginPlay). */
	void Lies(const FVector& Normal) { Happen(UArenaScriptEffects::EHappens::Land, Normal); }
	UArenaProjectileLook* GetLook() const { return Look; }
	/** Its class makes it faster by itself while it flies straight: so much per second, up to MaxSpeed (UE2 units). */
	void SetThrust(float Acceleration, float MaxSpeed) { Thrust = Acceleration * ArenaUE2World::Scale; TopSpeed = MaxSpeed * ArenaUE2World::Scale; }
	/** bNetTemporary: the server closes the channel once it is sent. Bounces and Damping are for want of its class's code. */
	void SetLocalSimulation(bool bInTemporary, int32 InMaxBounces, float InDamping, float InLifeSpan);
	bool IsTemporary() const { return bTemporary; }
	FName GetStyle() const { return Style; }
	/** Statistics: projectiles gone (exploded, life span over) and the distance they flew. */
	static int32 NumEnded;
	static double SumDistance;
	/**
	 * The server is done with it. If it has not hit anything here by now it just goes, and what that looks like is up to its class
	 * (Destroyed). So a shock ball now and then ends at a wall without its explosion: the server's goes in larger steps and may be
	 * there first.
	 */
	void NetClosed();
	/** Centimetres flown since it was spawned (statistics). */
	float GetFlightDistance() const { return FlightDistance; }

	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> Root;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UPointLightComponent> Light;

protected:
	virtual void Tick(float DeltaSeconds) override;
	virtual void LifeSpanExpired() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	FName Style;
	float Scale = 1.f;
	const ArenaArtFX::FProjectileArt* Art = nullptr;
	UPROPERTY() TObjectPtr<UArenaProjectileLook> Look;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> Meshes;
	TArray<float> Spin;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> Glow;
	FVector Velocity = FVector::ZeroVector;
	uint8 Physics = 6;
	bool bByScript = false;
	float Thrust = 0.f, TopSpeed = 0.f;
	bool bBounces = false;
	bool bUnlimited = false;
	bool bShrinks = false;
	bool bStopped = false;
	bool bExploded = false;
	FLinearColor GlowColor = FLinearColor::White;
	float FlightDistance = 0.f;
	bool bTemporary = false;
	int32 BouncesLeft = 0;
	float Damping = 0.5f;
	FString UE2Class;
	TWeakObjectPtr<const AActor> Shooter;
	TArray<TPair<FName, FString>> Values;
	/** Half the size of its box (cm). */
	FVector Extent = FVector::ZeroVector;
	/** Its script actor in UArenaScriptEffects, once something happened to it that it survived. */
	int32 Script = 0;
	/** Its script's timer goes off in that time (s), 0: it has none. */
	float Fuse = 0.f;
	/** World seconds when its place was in the picture last: UT2004 counts it as drawn then, also one that has no mesh (LastRenderTime). */
	double LastInView = -1000.0;
	/** ONSRVWebProjectile.Leader (its channel, 0: no web) and ProjNumber: a strand joins each to the next one. */
	int32 Web = 0, WebNumber = -1;
	TWeakObjectPtr<AUE2NetProjectile> WebNext;
	void ShowStrand();
	/** Whom it touched last: it doesn't again. */
	TWeakObjectPtr<const AActor> Touched;
	/** BioGlob: it flows together with others that it meets, and leaves nothing then (Projectile.bNoFX). */
	bool bGoop = false, bNoEffects = false;
	/** The wall it is on. */
	FVector WallNormal = FVector::UpVector;

	struct FHit
	{
		bool bHit = false;
		/** When on that way (0 to 1). */
		double Time = 1.0;
		FVector Place = FVector::ZeroVector, Normal = FVector::UpVector;
		/** A player, a vehicle or a glob of goop, null: a wall. */
		const AActor* Other = nullptr;
		/** That wall is a static mesh. */
		bool bMesh = false;
	};
	/**
	 * What it meets on that way. The players and vehicles of a server have no collision here: a player counts as the cylinder UE2
	 * has for one, a vehicle as the box around its body.
	 */
	FHit FindHit(const FVector& From, const FVector& To, bool bLevel = true, bool bActors = true) const;
	/** Where it is after that time, and how fast (cm). */
	FVector Fly(float Seconds, FVector& OutVelocity) const;
	void Meet(const FHit& Hit);
	/** Something happens to it: its class's own code shows and plays that, and says how it goes on. */
	void Happen(UArenaScriptEffects::EHappens What, const FVector& Normal, const AActor* Other = nullptr);
	/** The same by our recipes, when that code can't be run. */
	void HappenByRecipe(UArenaScriptEffects::EHappens What, const FVector& Normal);
};

/**
 * A beam that a server's effect stands for while somebody holds fire: LinkBeamEffect, which AArenaLinkBeam draws, or one that UT2004's own
 * code shows from what is told here (UArenaScriptEffects::Keep): PainterBeamEffect, ONSMineLayerTargetBeamEffect.
 */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AUE2NetBeam : public AActor
{
	GENERATED_BODY()

public:
	AUE2NetBeam();
	/** What the server says of it. */
	struct FState
	{
		/** Who holds it (null: nobody here); Weapon, Mode: the player here does, with that. */
		TWeakObjectPtr<class AArenaCharacter> Holder;
		TWeakObjectPtr<class AArenaWeapon> Weapon;
		uint8 Mode = 0;
		/** The channel of the turret that shoots it, 0: none. */
		int32 Turret = 0;
		/** The beam's own channel if we sit in that turret: the server leaves it to our client then where it begins and ends. */
		int32 OwnBeam = 0;
		/** (cm) Start: where it starts if its holder is not here. */
		FVector Start = FVector::ZeroVector, End = FVector::ZeroVector;
		/** PainterBeamEffect.TargetState; ONSMineLayerTargetBeamEffect.bCancel */
		uint8 TargetState = 0;
		bool bCancel = false;
		/** LinkBeamEffect.Links, LinkColor, bLockedOn, bHitSomething, LinkedPawn. */
		int32 Links = 0, LinkColor = 0;
		bool bLockedOn = false, bHitSomething = false;
		TWeakObjectPtr<AActor> Linked;
	};
	void Update(const FString& UE2Class, bool bLink, const FState& Now);
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

protected:
	void Tell(FArenaKeptEffect& Out);
	FState State;
	FString Class;
	bool bStarted = false;
	TWeakObjectPtr<class AArenaLinkBeam> LinkBeam;
	int32 Effect = 0;
};

/**
 * Anything else worth showing that has no native counterpart yet (ONS vehicles, the bombing run ball when no
 * native ball exists ...): a team-tinted box of the replicated collision size, or a static mesh, at the replicated
 * location.
 */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AUE2NetPlaceholder : public AActor
{
	GENERATED_BODY()

public:
	AUE2NetPlaceholder();

	/** Mesh: a static mesh ("StaticMeshes/Pkg/Name"), else a skeletal mesh ("SkeletalMeshes/Pkg/Name"), else a box. */
	void Setup(const FString& Label, float RadiusUU, float HeightUU, int32 Team, const FString& StaticMeshPath = FString(),
		const FString& SkeletalMeshPath = FString());
	/** Vehicles: the KRigidBody state (UE2 units; linear velocity as replicated). */
	void SetNetRigidBody(const FVector& LocationUU, const FQuat& Rotation, const FVector& VelocityUU);
	void SetNetLocation(const FVector& LocationUU, const FVector& VelocityUU, const FRotator& Rotation);
	void SetTeam(int32 Team);

	UPROPERTY(VisibleAnywhere) TObjectPtr<UStaticMeshComponent> Mesh;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USkeletalMeshComponent> Skel;

protected:
	virtual void Tick(float DeltaSeconds) override;
	FQuat NetRotation = FQuat::Identity;
	bool bRigidBody = false;
	FVector NetLocation = FVector::ZeroVector;
	FVector NetVelocity = FVector::ZeroVector;
	double NetTime = 0.0;
	bool bHasNet = false;
	bool bArtMesh = false;
};

/**
 * A replicated vehicle (UE2 Vehicle: ONS vehicles, turrets, Assault vehicles; also a stationary ONSWeaponPawn turret
 * without a vehicle base). The chassis is the class's own skeletal mesh; when it is the mesh of one of our vehicle
 * types (ArenaArtVehicles.h) our art rig is used (team skins, wheels, rollers, thruster glows). It is moved by the
 * KRigidBody state (or Location / Rotation), its weapons (UE2 ONSWeapon actors: their own meshes on the chassis
 * bones) aim at the replicated CurrentHitLocation, fire flashes and tracers follow FlashCount / HitCount, the driver
 * and gunners sit in their seats when the class draws them (bDrawDriverInTP), and bDestroyAppearance leaves the wreck.
 */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AUE2NetVehicle : public AActor
{
	GENERATED_BODY()

public:
	AUE2NetVehicle();

	/**
	 * Mesh paths are content paths ("SkeletalMeshes/Pkg/Name", "StaticMeshes/Pkg/Name"); Look the class's skins and
	 * scale. StaticMeshPath: a static mesh base when the class has no skeletal mesh. Our art rig stands in for a stock
	 * mesh unless the class has a look of its own (a mod vehicle's skins).
	 */
	void Setup(const FString& Label, const FString& SkeletalMeshPath, const FString& StaticMeshPath, const UE2NetModWeapons::FLook& Look,
		const FString& DestroyedMeshPath, float RadiusUU, float HeightUU);
	void SetTeam(int32 InTeam);
	/** Its class ("Onslaught.ONSHoverTank"). */
	FString UE2Class = TEXT("Engine.Vehicle");
	/** It moves by Karma (its class says PHYS_Karma; a stationary turret or a space fighter doesn't). */
	bool bKarma = false;
	/** A pawn that flies (its class says PHYS_Flying: Assault's space fighters): SetNetFlight. */
	bool bFlies = false;
	/**
	 * A gun that stands by itself (ONSStationaryWeaponPawn). The gun is an actor of its own that stays as it was put up; the pawn behind it, of which one
	 * sees nothing until it is all that is left, is turned like its gunner looks: TurnBody.
	 */
	bool bStands = false;
	void TurnBody(const FRotator& Rotation);
	/** How UE2 lights it, by its class; and the gun of one that stands, which isn't attached to it. */
	FArenaActorLook Light, GunLight;
	/** What one sees of it now. */
	const FArenaActorLook& GetLight() const { return bStands && !bDestroyed ? GunLight : Light; }
	/** Its script draws it (the turrets, sentinels and fighters of Assault: FUE2NetScriptHUD::DrawsClass), this is only where it is. */
	bool bByScript = false;
	/** ONSVehicle's behind-view camera (UE2 units): TPCamDistance, TPCamLookat (in the vehicle's frame), TPCamWorldOffset. */
	struct FBehindCamera
	{
		bool bValid = false;
		float Distance = 375.f;
		FVector LookAt = FVector::ZeroVector;
		FVector WorldOffset = FVector(0.f, 0.f, 100.f);
	};
	FBehindCamera BehindCamera;
	/** Actor.bHidden: the body is not drawn (a stationary turret's base until it is destroyed); the weapons stay. */
	void SetBodyHidden(bool bInHidden);
	/** What our player, who looks from inside, does not see of it (Actor.bOwnerNoSee): its body (the guns stay), himself in his Seat. */
	void SetSeenFromInside(int32 Seat, bool bHideBody, bool bHideDriver);
	/** The KRigidBody state (UE2 units; velocity in UU/s). */
	void SetNetRigidBody(const FVector& LocationUU, const FQuat& Rotation, const FVector& VelocityUU);
	virtual FVector GetVelocity() const override { return NetVelocity; }
	/** Vehicles without a rigid body state: Location / Velocity / Rotation. */
	void SetNetLocation(const FVector& LocationUU, const FVector& VelocityUU, const FRotator& Rotation, bool bTeleport);
	/** One that flies goes on as the server has told last, however long ago that was (FUE2NetSimulatedPawn). LocationUU null: it said nothing of its place. */
	void SetNetFlight(const FVector* LocationUU, const FVector& VelocityUU, const FRotator& Rotation);
	/** CollisionRadius, CollisionHeight (UE2 units). */
	void SetNetSize(float RadiusUU, float HeightUU) { Sim.Half = FVector(RadiusUU, RadiusUU, HeightUU); }
	/** Our player flies it himself: there it is (UE2 units), whatever the server has told last. Said in every frame. */
	void SetOwnFlight(const FVector& LocationUU, const FVector& VelocityUU, const FRotator& Rotation);
	/** Vehicle.bDriving (engine sound, thruster glow). */
	void SetDriving(bool bInDriving) { bDriving = bInDriving; }
	/** Shadow and headlights of the class. */
	FArenaVehicleLook VehicleLook;
	/** How it is driven, as its state tells (SCarState, CopterState ...): the rest of it is added in Tick. */
	FArenaDrive Drive;
	/** ONSWheeledCraft: how far its wheels turn at most (degrees) at a speed (UE2 units), and how fast. Unset: it has none that turn. */
	TFunction<float(float Speed, float& OutTurnRate)> MaxSteering;
	/** ServerSteering (-1 .. 1, to the left). */
	float NetSteering = 0.f;
	/** The code of its class runs in the server's script world here (FUE2NetScriptHUD::RunsClass), which asks for Drive. */
	bool bRunsItself = false;
	/** Our player drives it, and looks out of it or at it from behind: told in every frame. */
	void SetWatched(bool bFromInside);
	/** SCarState.ServerBrake > 0, ServerGear == 0. */
	bool bBrakes = false, bReverses = false;
	FArenaVehicleState GetState() const { return { bDriving, Team, bBrakes, bReverses }; }
	/** Actor.AmbientSound: that of its engine, which gets higher with its speed. */
	void SetHum(const AArenaAmbientSound::FHum& Now) { Hum = Now; }

	/**
	 * A weapon (UE2 ONSWeapon on channel Key) on this vehicle: its mesh on AttachBone of the chassis (else at the
	 * chassis origin). The bones turn to the aim; FireBone + FireOffsetUU (along the aim) is the muzzle.
	 */
	void SetWeapon(int32 Key, const FString& MeshPath, FName AttachBone, FName YawBone, FName PitchBone, FName FireBone, float FireOffsetUU,
		const UE2NetModWeapons::FLook& Look);
	void RemoveWeapon(int32 Key);
	/** What shows the vehicle and its weapon Key (UE2 client script attaches to their bones): null when not drawn. */
	USceneComponent* GetBodyComponent() const { return GetChassisComponent(); }
	/** Where a shot meets it on its way (0 .. 1). */
	bool FindShot(const FVector& From, const FVector& To, const FVector& Extent, double& OutTime, FVector& OutNormal) const;
	/** It is in the way of a player of that size (half of his box, cm), who gets so far. */
	bool HoldsPlayer(const FVector& From, const FVector& To, const FVector& Half, double& OutWay, FVector& OutNormal) const;
	USceneComponent* GetWeaponComponent(int32 Key) const;
	/** The weapon's Actor.bHidden (a destroyed stationary turret hides its gun). */
	void SetWeaponHidden(int32 Key, bool bInHidden);
	/** What the weapon class's client-side code attaches to its bones (UE2NetModWeapons::FindClientAttachments): they turn
	 *  with the gun. */
	void SetWeaponAttachments(int32 Key, const TArray<UE2NetModWeapons::FClientAttachment>& Attachments);
	/** Removes the weapon's stand-in attachment of that class (the mod's own client code shows it). True if one went. */
	bool RemoveWeaponAttachment(int32 Key, const FString& Class);
	bool HasWeapon(int32 Key) const { return Guns.Contains(Key); }
	/** How a weapon turns (ONSWeapon, degrees relative to its rest pose): PitchDownLimit .. PitchUpLimit, the yaw range
	 *  YawStartConstraint .. YawEndConstraint when bLimitYaw, and RotationsPerSecond (degrees a second). */
	void SetWeaponLimits(int32 Key, float PitchMin, float PitchMax, bool bLimitYaw, float YawMin, float YawMax, float TurnRate);
	/** CurrentHitLocation of the weapon (UE2 units): its turret turns towards it. */
	void SetWeaponAim(int32 Key, const FVector& TargetUU);
	/** Where that gun's barrel ends (without WeaponFireOffset) and where it points (ONSWeapon.WeaponFireLocation, WeaponFireRotation), in cm. False: there is no such gun. */
	bool GetMuzzle(int32 Key, FVector& Place, FVector& Way) const;
	/** Which way the barrel points now, and what it is to be aimed at (straight ahead if we weren't told). */
	void GetWeaponAim(int32 Key, FVector& OutDirection, FVector& OutTarget) const;
	/** Its barrel points exactly there (ONSWeapon.bCorrectAim): it neither turns there still nor has come to one of its limits. */
	bool IsOnTarget(int32 Key) const;
	/** FlashCount changed: muzzle flash; bInstantHit: a tracer and an impact at HitUU (for guns whose code doesn't run). */
	void WeaponFired(int32 Key, const FVector& HitUU, bool bInstantHit, bool bHasHit);
	/** HitCount changed: an impact at HitUU (instant hit weapons whose code doesn't run). */
	void WeaponHit(int32 Key, const FVector& HitUU);
	/** Actor.SetOverlayMaterial: what glows on the vehicle (Key 0) or a weapon for a while (ArenaOverlay.h). */
	void SetOverlay(int32 Key, const FString& Material, float Seconds);
	/** Actor.SimAnim of a Scorpion: its arms come out or go in, and how far they are (0 to 1). */
	void SetArms(bool bOut, float Share);
	/** ONSRV.bClientRightArmBroke (0), bClientLeftArmBroke (1). */
	void LoseArm(int32 Side, bool bShow);
	/** How much of its health is left (1: all). */
	void SetHealth(float Share);

	/**
	 * A pawn in a seat (Key: the vehicle's or the weapon pawn's channel). bShow: drawn in the seat (UE2
	 * bDrawDriverInTP) at DrivePosUU / DriveRot of the seat's class, relative to the weapon WeaponKey (gunners) or
	 * the vehicle. Null pawn: empty seat.
	 */
	void SetSeat(int32 Key, class AUE2NetPawn* Pawn, bool bShow, const FVector& DrivePosUU, const FRotator& DriveRot, int32 WeaponKey);
	/** Where one of those who sit in it is, and how he is turned; and whether one sees him there. False: he doesn't sit in it. */
	bool GetSeatOf(const class AUE2NetPawn& Pawn, FTransform& OutPlace, bool& bOutShown) const;
	/** ONSWeapon.GunnerAttachmentBone: what of it carries the one who mans it. */
	void SetGunnerBone(int32 Key, FName Bone);
	/** A wheel of the class (UE2 SVehicleWheel: BoneName, WheelRadius in UU, SteerType 0 fixed / 1 steered / 2 inverted). */
	struct FNetWheel
	{
		FName Bone;
		float RadiusUU = 0.f;
		uint8 SteerType = 0;
	};
	/** Wheels of a vehicle without our art rig (the rig has its own table): they spin, steer and follow the ground. */
	void SetWheels(const TArray<FNetWheel>& InWheels);
	/** bDestroyAppearance: only its wreck is left (DestroyedVehicleMesh). */
	void ShowWreck();
	/** Whether players are held by it here, not by something that its script has made. */
	bool BlocksPlayers() const;
	bool IsDestroyedAppearance() const { return bDestroyed; }
	/** ONSVehicle.ClientVehicleExplosion: it (or its wreck) explodes; bGone: and nothing is left of it. */
	void NetExplosion(bool bGone);
	/** Statistics for the summary log: weapons aimed / fired, seats shown. */
	static int32 NumAimUpdates;
	static int32 NumFlashes;
	static int32 NumSeatsShown;
	static int32 NumWrecks;
	/** Turret aim check: angle between the barrel bone's X axis and the direction to the replicated aim point. */
	static int32 NumAimChecks;
	static double SumAimError;
	static float MaxAimError;

	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> Root;

protected:
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	struct FGun
	{
		TWeakObjectPtr<UPoseableMeshComponent> Comp;
		/** Our art rig's gun this weapon drives (its yaw / pitch slot), else INDEX_NONE (Comp is ours). */
		int32 RigGun = INDEX_NONE;
		int32 YawBone = INDEX_NONE;
		int32 PitchBone = INDEX_NONE;
		FName FireBone;
		FName GunnerBone;
		float FireOffset = 0.f;
		FVector Target = FVector::ZeroVector;
		bool bHasTarget = false;
		float Yaw = 0.f;
		float Pitch = 0.f;
		int32 Shots = 0;
		UE2NetModWeapons::FLook Look;
		bool bHidden = false;
		/** Client-side attachments on the gun's bones, and their descriptions (team skins). */
		TArray<TWeakObjectPtr<UMeshComponent>> Extras;
		TArray<UE2NetModWeapons::FClientAttachment> ExtraDefs;
		float PitchMin = -60.f;
		float PitchMax = 80.f;
		bool bLimitYaw = false;
		float YawMin = -180.f;
		float YawMax = 180.f;
		float TurnRate = 270.f;
		/** The aim point is outside the limits (the barrel stops at them); the barrel has caught up with the aim. */
		bool bClamped = false;
		bool bSettled = false;
		/** The barrel points exactly at the target (ONSWeapon.bCorrectAim). */
		bool bOnTarget = false;
	};
	struct FSeat
	{
		TWeakObjectPtr<class AUE2NetPawn> Pawn;
		TWeakObjectPtr<USkeletalMeshComponent> Body;
		int32 WeaponKey = 0;
		/** Vehicle.DrivePos (units), DriveRot. */
		FVector Pos = FVector::ZeroVector;
		FRotator Rot = FRotator::ZeroRotator;
		bool bShow = false;
		bool bNoPose = false;
		TWeakObjectPtr<USkeletalMesh> ShownMesh;
	};

	/** A wheel bone posed by us: spin, steering, suspension (the ground under it, traced each frame). */
	struct FWheelState
	{
		int32 BoneIndex = INDEX_NONE;
		float Radius = 40.f;
		float Travel = 30.f;
		int32 SteerSign = 0;
		/** Our rig's suspension point (rig wheels), else INDEX_NONE. */
		int32 RigSuspension = INDEX_NONE;
		float Offset = 0.f;
	};
	TArray<FWheelState> WheelStates;
	double NextAimCheck = 0.0;
	float SteerDegrees = 0.f;
	/** Traces the ground under each wheel and eases its offset (along the chassis up axis, within its travel). */
	void UpdateSuspension(UPoseableMeshComponent* C, float DeltaSeconds);
	USceneComponent* GetChassisComponent() const;
	UPoseableMeshComponent* GetGunComponent(const FGun& G) const;
	/** Yaw / pitch (degrees) of the way from a gun's muzzle to what it is aimed at, as seen from the gun. */
	bool AimAngles(const FGun& G, float& OutYaw, float& OutPitch) const;
	/** Turns a gun towards its aim for one frame. */
	void TurnGun(FGun& G, float DeltaSeconds) const;
	void PoseGun(UPoseableMeshComponent* C, int32 YawBone, int32 PitchBone, float Yaw, float Pitch) const;
	/** Bones of its body that the code of its class turns (SetBoneRotation). */
	void TurnBones(const TMap<FName, FQuat>& Turns);
	FVector GetMuzzle(const FGun& G, FVector& OutDir) const;
	/** What one is fastened to there: the vehicle, or that bone of the gun he mans. */
	USceneComponent* GetSeatParent(const FSeat& Seat, FName& OutBone) const;
	void UpdateSeat(FSeat& Seat);
	/** Look.Skins, then RedSkin / BlueSkin of the team on the first slot (ONSVehicle / ONSWeapon team skins). */
	void ApplySkins(UMeshComponent* C, const UE2NetModWeapons::FLook& Look);
	/** A client-side attachment's skins for the team (its RedSkins / BlueSkins, else Skins). */
	void ApplyExtraSkins(UMeshComponent* C, const UE2NetModWeapons::FClientAttachment& A);

	UPROPERTY() TObjectPtr<USceneComponent> RigRoot;
	UPROPERTY() FArenaVehicleArtRig Rig;
	UPROPERTY() TObjectPtr<UPoseableMeshComponent> Chassis;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> BaseMesh;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> Wreck;
	UPROPERTY() TArray<TObjectPtr<USceneComponent>> GunComps;
	/** What shots meet of it. */
	UPROPERTY() TArray<TObjectPtr<UBoxComponent>> HitBoxes;
	UPROPERTY() TArray<TObjectPtr<USkeletalMeshComponent>> SeatBodies;
	TMap<int32, FGun> Guns;
	TMap<int32, FSeat> Seats;
	TSet<int32> RigGunsUsed;
	UE2NetModWeapons::FLook ChassisLook;
	FString DestroyedMesh;
	bool bBodyHidden = false;
	/** What our player, who sits in it, does not see (SetSeenFromInside). */
	bool bHiddenFromInside = false;
	uint64 WatchedFrame = 0;
	int32 SeatHiddenFromInside = 0;
	void ShowBody();
	FString Label;
	int32 Team = -2;
	bool bRig = false;

	FQuat NetRotation = FQuat::Identity;
	bool bRigidBody = false;
	FVector NetLocation = FVector::ZeroVector;
	FVector NetVelocity = FVector::ZeroVector;
	double NetTime = 0.0;
	bool bHasNet = false;
	/** The frame in which SetOwnFlight said last where it is. */
	uint64 FlownIn = 0;
	/** One that flies, and what the server has said of it since it moved last. */
	FUE2NetSimulatedPawn Sim;
	struct FFlightWord
	{
		TOptional<FVector> Place;
		FVector Velocity;
	};
	TArray<FFlightWord, TInlineAllocator<2>> FlightWords;
	/** The arms of a Scorpion: which way they move, and since when. */
	const TCHAR* BodyAnim = nullptr;
	double BodyAnimSince = 0.0;
	bool bArmLost[2] = { false, false };
	float WheelSpin = 0.f;
	float LastYaw = 0.f;
	float YawRate = 0.f;
	bool bDriving = false;
	bool bDestroyed = false;
	/** Nothing is left of it. */
	bool bGone = false;
	void HideBody(bool bKeepBoxes = false);
	TArray<UPrimitiveComponent*, TInlineAllocator<4>> GetShotParts() const;
	/** What glows on it (0) and its weapons. */
	UPROPERTY(Transient) TMap<int32, FArenaOverlay> Glows;
	AArenaAmbientSound::FHum Hum;
	TWeakObjectPtr<AArenaAmbientSound> Humming;
};
