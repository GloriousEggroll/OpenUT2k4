#pragma once

#include "CoreMinimal.h"
#include "../UScript/UScriptBridge.h"
#include "../UScript/UScriptCore.h"
#include "../UScript/UScriptWorld.h"

#if OPENUT2K4_USCRIPT_ENABLED

class AArenaMover;
class FArenaScriptBodyAnim;
class AArenaScriptBody;
class AArenaScriptHull;
class AArenaScriptSolid;
class USkeletalMesh;
class FUSLinker;
class UWorld;
struct FArenaBrushShape;
struct FHitResult;

/**
 * A game that UT2004's own code runs (Docs/UnrealScript.md "Script game server"): the map's actors, the GameInfo, its mutators, the bots, weapons,
 * projectiles, monsters all live in this world as objects of the VM, and it does for them what UT2004's engine does around script: movement,
 * collision, touches, volumes, paths. Whatever a mod changes there is changed.
 *
 * Nobody sees it here. Its players join over the network like those of any UT2004 server, ours included (FUE2Server sends them its actors).
 * Our own level around it is the bare one that the client of a server has (?UE2Net): what the map is built of, and nothing that acts.
 */
class FUSServerGame : public FUSWorld
{
public:
	explicit FUSServerGame(UWorld& InWorld);
	virtual ~FUSServerGame() override;

	/** The level, and the game in it up to where its players may come. Options: those of the URL ("?Mutator=...?GoalScore=..."). */
	bool Start(const FString& InMap, const FString& GameClass, const FString& InOptions, FString& OutError);
	/** Gives the game's AccessControl the passwords (empty: what it has stays). Not by the options: GameInfo.InitGame writes those to the log. */
	void SetPasswords(const FString& ToPlay, const FString& ToAdministrate);
	void Tick(float DeltaSeconds);

	// FUSWorld
	virtual FUSServerGame* AsServerGame() override { return this; }
	virtual UWorld* GetPresentationWorld() override { return World.Get(); }
	virtual FUSObject* SpawnActor(FUSClass* Class, FUSObject* Owner, FName Tag, const FUSVector* Location, const FUSRotator* Rotation, FUSObject* Spawner) override;
	virtual bool DestroyActor(FUSObject* Actor) override;
	virtual void LinkController(FUSObject* Controller, bool bAdd) override;
	virtual void SendEvent(FUSObject* From, FName Event, FUSObject* Other, FUSObject* Instigator, bool bTrigger) override;
	virtual bool RunConsoleCommand(FUSObject* From, const FString& Command, FString& Out) override;
	virtual bool IsInterpolating(const FUSObject* Mover) const override;
	virtual bool GetPresentationBone(FUSObject* Actor, FName Bone, FTransform& OutTransform) override;
	virtual bool GetPresentationBones(FUSObject* Actor, TArray<TPair<FName, FVector>>& OutBones) override;

	virtual USPresentation::IBody* GetAnimBody(FUSObject* Actor) override;

	/** What an actor met on its way. */
	struct FHit
	{
		/** Which part of the way it went. 1: all of it, nothing was met. */
		double Time = 1.0;
		FVector Normal = FVector::ZeroVector;
		/** The level (LevelInfo), too. */
		FUSObject* Actor = nullptr;
	};

	// ---- places (ArenaScriptCollision.cpp); units and angles are UT2004's ----
	/** ULevel::MoveActor: as far as it gets, with what stands on it; touches begin and end. False: it did not move at all. */
	bool Move(FUSObject& Actor, const FVector& Way, const FUSRotator& Rotation, FHit& OutHit);
	/** Actor.SetLocation: false if it doesn't fit there. */
	bool Place(FUSObject& Actor, const FVector& At, bool bAnyway = false);
	/** Actor.Trace. Extent: half the size of the box that is moved along, zero for a line. */
	bool Trace(FUSObject* Asker, const FVector& From, const FVector& To, const FVector& Extent, bool bActors, FHit& OutHit, FHitResult* OutNative = nullptr);
	/** The level, and what counts as part of it. */
	bool TraceLevel(FUSObject* Asker, const FVector& From, const FVector& To, const FVector& Extent, FHit& OutHit, FHitResult* OutNative = nullptr);
	/** All of those on a way whom a trace would meet, the nearest first; the level ends it, and is the last of them. */
	void TraceAll(FUSObject* Asker, const FVector& From, const FVector& To, const FVector& Extent, TArray<FHit>& OutHits);
	/** Whether such a trace meets that one, whoever else is there. */
	bool TraceOne(FUSObject& Whom, const FVector& From, const FVector& To, const FVector& Extent, FHit& OutHit);
	/** Volume.Encompasses. */
	bool Contains(const FUSObject& Volume, const FVector& At) const;
	/** Pawn.ReachedDestination: it stands at that one, or touches it. */
	bool HasReached(const FUSObject& Pawn, const FUSObject& Goal, bool bDrives = false) const;
	/** A place near At where a body of that size is free. */
	bool FindSpot(FUSObject* Asker, const FVector& Extent, FVector& At);
	/** Whom it touches is found anew: it has been changed or put somewhere else. */
	void UpdateTouching(FUSObject& Actor);
	/** The volume it is in, and its zone. */
	void UpdateVolume(FUSObject& Actor);
	/** The level's static meshes and volumes there. Measured, 118 of 118 cases: it is the middle of their box that has to be within the radius. */
	void FindScenery(const FVector& At, double Radius, TSet<FUSObject*>& Out);
	/** Those whom others may meet or touch, but not what is part of the level. */
	const TArray<FUSObject*>& GetColliding();
	void ForgetColliding() { bCollidingKnown = false; }
	/** Actor.HurtRadius. Blamed: whom the script names as the one who did it (a projectile's Instigator). */
	void HurtRadius(FUSObject& From, float Damage, float Radius, FUSObject* DamageType, float Momentum, const FVector& At);

	// ---- movement (ArenaScriptPhysics.cpp) ----
	/** One frame of an actor's Physics (Actor.AutonomousPhysics, too). */
	void Move(FUSObject& Actor, float DeltaSeconds);
	void SetPhysics(FUSObject& Actor, uint8 NewPhysics, FUSObject* Floor = nullptr, const FVector& FloorNormal = FVector::UpVector);
	void SetBase(FUSObject& Actor, FUSObject* NewBase);
	/** What moves by Karma (ArenaScriptVehicles.cpp): its body in our physics. Null: it has none (yet). */
	AArenaScriptHull* HullOf(const FUSObject& Actor) const;
	/** The same of what stands there as a static mesh (Actor.bUseCylinderCollision off). */
	AArenaScriptSolid* SolidOf(const FUSObject& Actor) const;
	/** Actor.KAddImpulse; At: null for its middle. */
	void PushHull(FUSObject& Actor, const FVector& Impulse, const FVector* At);
	/** Actor.KAddAngularImpulse */
	void SpinHull(FUSObject& Actor, const FVector& Impulse);
	/** Script has changed its numbers (KSetMass ...), or given it another shape. */
	void RenewHull(FUSObject& Actor);
	/** The pawn's body is where script has the pawn, as large, and blocks whom it blocks. */
	void PlaceBody(FUSObject& Pawn);

	UWorld* GetWorld() const { return World.Get(); }
	const FString& GetMapName() const { return MapName; }
	const FUSObject* GetGame() const { return Game; }
	const FString& GetOptions() const { return Options; }
	/** LevelInfo.GetLocalURL, as the original has it: "0.0.0.0:7777/DM-Rankin?game=XGame.xDeathMatch?...". */
	const FString& GetLocalUrl() const { return LocalUrl; }
	TArray<FUSObject*> GetActors() const;
	/** The next level that the game wants, with its options, once it is time to go there. */
	const FString& GetNextURL() const { return NextURL; }

	/** Actor.AddToPackageMap: a package that clients need, besides the server's own list. */
	void AddPackageToSend(const FString& Package) { PackagesToSend.AddUnique(Package); }
	const TArray<FString>& GetPackagesToSend() const { return PackagesToSend; }

	/** What our level shows of one of the map's actors, or null. */
	AActor* NativeOf(const FUSObject& Actor) const;
	/** An actor is on its way out: nobody finds it after this. */
	TDelegate<void(FUSObject&)> OnDestroyed;

	/** Where in the map's package one of its actors is, and the other way round. INDEX_NONE, null: it isn't from there. */
	int32 ExportOf(const FUSObject& Actor) const { const int32* const Its = Exports.Find(&Actor); return Its ? *Its : INDEX_NONE; }
	FUSObject* OfExport(int32 Export) const { const FUSObject* const* const Its = Exports.FindKey(Export); return Its ? const_cast<FUSObject*>(*Its) : nullptr; }
	/** "DM-Rankin.Mover0" */
	FString PathOfExport(int32 Export) const;

	virtual bool IsRemoteCall(FUSObject* Actor, FUSFunction* Function) override;
	virtual void CallRemote(FUSObject* Actor, FUSFunction* Function, uint8* Parms) override;
	virtual bool SendsNatives() const override { return true; }
	virtual bool IsLatentOver(FUSObject* Controller, int32 Action, float DeltaSeconds) override;
	/** Bots and monsters. */
	TUniquePtr<class FArenaScriptMinds> Minds;
	/** Those who have joined, or null (nobody can). */
	class FArenaScriptReplication* Net = nullptr;

	FUSObject* Level = nullptr;
	FUSObject* Game = nullptr;

	/**
	 * It is there for the player of this computer alone (?UE2Private=1), who has what there is in UT2004's single player: pause, cheats,
	 * and every command of the console. For the scripts it is a server's game all the same (LevelInfo.NetMode).
	 */
	bool IsPrivate() const { return bPrivate; }
	/** ... whom scripts take for the one at this computer (Level.GetLocalPlayerController). */
	virtual FUSObject* GetLocalPlayerController() override;
	/** The player has come: PlayerController.AddCheats. */
	void Welcome(FUSObject& Player);
	FUSClass* LoadClass(const TCHAR* Path) const;

private:
	/** Such a game's rules are those of NM_Standalone (USVM::GNetMode). */
	void PlayAlone(FUSClass& Kind);
	FUSObject* MakeActor(FUSClass& Class, FUSObject* Owner, const FUSVector& At, const FUSRotator& Turned);
	void BeginLevel();
	void BeginTouch(FUSObject& One, FUSObject& Other);
	void EndTouch(FUSObject& One, FUSObject& Other);
	bool Overlaps(const FUSObject& One, const FUSObject& Other) const;
	bool Blocks(const FUSObject& Mover, const FUSObject& Other) const;
	bool IsJoined(const FUSObject* One, const FUSObject* Other) const;
	/** Whether the other is no actor to touch but a wall to this one: a body that the physics moves, for whatever stops at the level. */
	bool IsWallTo(const FUSObject& Mover, const FUSObject& Other) const;
	/** Whether an actor on its way comes upon the other: which part of the way, and what that faces. */
	bool Meets(const FUSObject& Mover, const FVector& From, const FVector& To, const FUSObject& Other, double& OutTime, FVector& OutNormal) const;
	/** It has gone there by itself: whom it touched on the way, and where it is now. */
	void Moved(FUSObject& Actor, const FVector& From);
	/** Our level has it as it looks (a lift, a door): TraceLevel meets it, its cylinder means nothing. */
	bool HasOwnShape(const FUSObject& Actor) const;
	void SetClock(float DeltaSeconds);
	FUSObject* FindScript(const AActor* Native) const;
	void TickPawn(FUSObject& Pawn, float DeltaSeconds);
	/** A weapon in somebody's hands: its fire modes (ArenaScriptWeapons.cpp). */
	void TickWeapon(FUSObject& Weapon, float DeltaSeconds);

	/** What hangs on it or stands on it comes along: it was at From, and turned that way. */
	void CarryAlong(FUSObject& Actor, const FVector& From, const FUSRotator& Before);
	/** Whether something on its way comes upon that actor: its cylinder, or the boxes of a vehicle. */
	bool MeetsActor(const FVector& From, const FVector& To, const FVector& Extent, const FUSObject& Its, double& OutTime, FVector& OutNormal) const;
	void MoveHull(FUSObject& Actor, float DeltaSeconds);
	void DriveHull(FUSObject& Actor, AArenaScriptHull& Hull, float DeltaSeconds);
	void RunOver(FUSObject& Vehicle, AArenaScriptHull& Hull, float DeltaSeconds);
	/** The body of an actor in the hands of Karma, made when it is first asked for. */
	AArenaScriptHull* MakeHull(FUSObject& Actor);
	void ForgetHull(const FUSObject& Actor);
	/** What a vehicle's class wants to be told of now and then, and which way its driver looks. */
	void TickVehicle(FUSObject& Vehicle, float DeltaSeconds);
	/** A gun on a vehicle (ONSWeapon): it turns to what its gunner aims at, and shoots. */
	void TickGun(FUSObject& Gun, float DeltaSeconds);
	/** Where what is attached to a bone of it is now. */
	void PlaceOnBone(FUSObject& Attached, FUSObject& Carrier);
	USkeletalMesh* MeshOf(const FUSObject& Actor) const;
	AArenaScriptBody* BodyOf(FUSObject& Pawn, bool bMake);
	void ForgetBody(FUSObject& Pawn);
	/** It stands on a lift of our level, and goes with that. */
	bool RidesNatively(const FUSObject& Pawn) const;
	void Crouch(FUSObject& Pawn);
	void MoveBody(FUSObject& Pawn, float DeltaSeconds);
	/** What it stands on, if that is an actor and not the level. */
	FUSObject* ActorUnder(const AArenaScriptBody& Body) const;
	void SetBaseNatively(FUSObject& Pawn, const AArenaScriptBody& Body);
	/** Controller.NotifyHitWall, Pawn.HitWall. */
	void MeetWall(FUSObject& Pawn, const FVector& Normal, FUSObject* Wall, const FVector& Speed);
	void Bump(FUSObject& One, FUSObject& Other);
	/** PHYS_Projectile, PHYS_Falling of what is no pawn. */
	void MoveFreely(FUSObject& Actor, float DeltaSeconds);
	void FlyPawn(FUSObject& Pawn, float DeltaSeconds);
	void MoveBrush(FUSObject& Mover, float DeltaSeconds);
	/** Whom a mover has run into: they are pushed along, crushed, or stop it (true). */
	bool Encroaches(FUSObject& Mover, const AArenaMover* Its, const FVector& Way);
	/** A pawn that the computer leads turns to what its controller looks at. */
	void Turn(FUSObject& Pawn, float DeltaSeconds);
	void CheckKillZ(FUSObject& Actor);

	TWeakObjectPtr<UWorld> World;
	bool bPrivate = false;
	FString MapName, Options, LocalUrl, NextURL;
	TArray<FString> PackagesToSend;
	/** What our level shows of the map's actors. */
	TMap<TWeakObjectPtr<const AActor>, FUSObject*> OfMap;
	TMap<const FUSObject*, TWeakObjectPtr<AActor>> Shown;
	TMap<const FUSObject*, TWeakObjectPtr<AArenaScriptBody>> PawnBodies;
	TMap<const FUSObject*, TWeakObjectPtr<AArenaScriptHull>> Hulls;
	/** Vehicles without a shape that we know: they stay where they are. */
	TSet<const FUSObject*> Shapeless;
	/** What is met as the static mesh that it is. */
	TMap<const FUSObject*, TWeakObjectPtr<AArenaScriptSolid>> Solids;
	/** What their meshes play, for those that script has ever asked to. */
	TMap<const FUSObject*, TUniquePtr<FArenaScriptBodyAnim>> BodyAnims;
	/** Of actors that got another mesh in this frame: they may be just at work. */
	TArray<TUniquePtr<FArenaScriptBodyAnim>> OldAnims;
	FArenaScriptBodyAnim* AnimOf(const FUSObject& Actor) const;
	/** Gives what stands there and is a mesh its shape. @param bForget  and takes it from what is gone (not while scripts run) */
	void RefreshSolids(bool bForget = true);
	/** World geometry that isn't the map's: a script spawned it. */
	bool IsMadeGeometry(const FUSObject& Actor) const;
	void ForgetSolid(const FUSObject& Actor);
	TMap<const FUSObject*, int32> Exports;
	FUSLinker* MapLinker = nullptr;
	/** Those made before the level began: they have had their first events. */
	TSet<FUSObject*> Begun;
	/** The map's volumes, and its actors by their names. */
	TMap<const FUSObject*, const FArenaBrushShape*> Shapes;
	TArray<TPair<FUSObject*, FVector>> Scenery;
	bool bSceneryKnown = false;
	TMap<FName, FUSObject*> Named;
	/** What stands for its pawns in our level. */
	TArray<AActor*> Bodies;
	TArray<FUSObject*> Colliding;
	bool bCollidingKnown = false;
	/** The events of the level's own actors have begun (LevelInfo.bBegunPlay). */
	bool bBegun = false;
	double Since = 0.0;
};

namespace USServerNatives
{
	/** What UT2004's natives do in such a game, in place of what they do on the client of a server or in our own games. */
	void Register();
}

#endif // OPENUT2K4_USCRIPT_ENABLED
