#pragma once

#include "CoreMinimal.h"
#include "UScriptCore.h"
#include "UScriptWorld.h"
#include "Tickable.h"

class UWorld;
class AActor;
class AController;
class APawn;
class APlayerState;
class AArenaGameMode;
class AArenaCharacter;
class AArenaPhysicsVolume;
struct FArenaAnimNotify;

/**
 * Cached property locations of the stock Engine classes (resolved once Engine/UnrealGame/XGame are loaded).
 * All values are UE2 units (1 UE2 unit = ArenaUE2World::Scale cm).
 */
struct FUSEngineProps
{
	bool bResolved = false;
	// Actor
	FUSPropRef Location, Rotation, Velocity, Acceleration, Owner, Tag, Event, Level, Instigator, Base, Physics, bDeleteMe,
		TimerRate, TimerCounter, bTimerLoop, Role, RemoteRole, CollisionRadius, CollisionHeight, bHidden, bStatic, bNoDelete,
		DrawScale, PhysicsVolume, LifeSpan, bGameRelevant, bScriptInitialized, XLevel, bNetOwner, bPendingDelete, OverlayMaterial, OverlayTimer;
	// LevelInfo
	FUSPropRef TimeSeconds, Game, ControllerList, PawnList, NetMode, TimeDilation, DefaultGravity, LevelTitle, GRI, bBegunPlay, NavigationPointList;
	// GameInfo
	FUSPropRef BaseMutator, GameRulesModifiers, GameReplicationInfo, bTeamGame, GoalScore, TimeLimit, MaxLives, NumBots,
		MutatorClass, bAllowWeaponThrowing, bWeaponStay, GameDifficulty, bGameEnded, GameSpeed, DefaultEnemyRosterClass;
	// Mutator
	FUSPropRef NextMutator, MutatorFriendlyName;
	// GameRules
	FUSPropRef NextGameRules;
	// Pawn
	FUSPropRef Health, HealthMax, SuperHealthMax, PawnController, PawnPRI, NextPawn, JumpZ, GroundSpeed, AirSpeed, WaterSpeed,
		AirControl, MaxFallSpeed, bCanDoubleJump, MultiJumpRemaining, MaxMultiJump, MultiJumpBoost, HeadScale, RequiredEquipment,
		ShieldStrength, DamageScaling, HeadVolume, bIsCrouched, CrouchHeight, DrivenVehicle, bNoTeamBeacon, bScriptPostRender;
	// Vehicle (VehicleBeacon: its TeamBeaconTexture)
	FUSPropRef VehicleTeam, bDriving, bTeamLocked, VehicleBeacon, VehicleBeaconBorder, VehicleNoEntry;
	// Controller
	FUSPropRef ControllerPawn, ControllerPRI, NextController, bIsPlayer, bAdrenalineEnabled, Adrenaline, PlayerReplicationInfoClass;
	// PlayerReplicationInfo
	FUSPropRef PlayerName, Score, Deaths, PRITeam, PlayerID, bBot, Kills, bOnlySpectator;
	// TeamInfo
	FUSPropRef TeamIndex;
	// PhysicsVolume
	FUSPropRef Gravity;
	// Inventory / Pickup / xWeaponBase
	FUSPropRef InventoryType, WeaponType, PickupClass;

	void Resolve();
	/** Actor.PhysicsVolume, and Region.Zone: a level stands for the zones in it. */
	void SetInitialVolume(FUSObject* Actor, FUSObject* Volume) const;
	/** Gives a level the distance fog of the zone the viewer is in (PlayerController.BeyondViewDistance). */
	void SetFogAt(FUSObject* LevelInfo, const FVector& Eye) const;
	FUSObject* PhysicsVolumeAt(FUSObject* LevelInfo, const FVector& Point) const;
	/** The object of one of the map's volumes; null: the level's own. */
	FUSObject* PhysicsVolumeOf(FUSObject* LevelInfo, const AArenaPhysicsVolume* Volume) const;
	/** UE2 computes ownership from the top controller's player before reading a bunch. */
	void UpdateNetOwner(FUSObject* Actor) const;
	void SetActorOwner(FUSObject* Actor, FUSObject* NewOwner) const;
	void NotifyOwner(FUSObject* Child, FName EventName) const;
	/** Puts a controller into a level's list of them (LevelInfo.ControllerList), or takes it out. */
	void LinkController(FUSObject* LevelInfo, FUSObject* Controller, bool bAdd) const;
};

/** Values of an object by their names, for those that FUSEngineProps does not know. */
namespace USValues
{
	template <typename T>
	T Read(const FUSObject* O, const TCHAR* Name, T Default = T())
	{
		const FUSProperty* P = O && O->Data ? O->FindProperty(FName(Name)) : nullptr;
		return P && P->ElementSize == int32(sizeof(T)) ? *reinterpret_cast<const T*>(O->Data + P->Offset) : Default;
	}
	/** Index: of a static array ("KeyPos[24]"). */
	template <typename T>
	T ReadAt(const FUSObject* O, const TCHAR* Name, int32 Index, T Default = T())
	{
		const FUSProperty* P = O && O->Data ? O->FindProperty(FName(Name)) : nullptr;
		return P && P->ElementSize == int32(sizeof(T)) && Index >= 0 && Index < P->ArrayDim ? *reinterpret_cast<const T*>(O->Data + P->Offset + Index * P->ElementSize) : Default;
	}
	template <typename T>
	void Put(FUSObject* O, const TCHAR* Name, const T& Value)
	{
		const FUSProperty* P = O && O->Data ? O->FindProperty(FName(Name)) : nullptr;
		if (P && P->ElementSize == int32(sizeof(T)))
		{
			*reinterpret_cast<T*>(O->Data + P->Offset) = Value;
		}
	}
	template <typename T>
	void PutAt(FUSObject* O, const TCHAR* Name, int32 Index, const T& Value)
	{
		const FUSProperty* P = O && O->Data ? O->FindProperty(FName(Name)) : nullptr;
		if (P && P->ElementSize == int32(sizeof(T)) && Index >= 0 && Index < P->ArrayDim)
		{
			*reinterpret_cast<T*>(O->Data + P->Offset + Index * P->ElementSize) = Value;
		}
	}
	/** Name: "Links", or an element of an array ("WayPoints[2]"). Text: as in a class's defaultproperties ("(X=1.0,Y=0.0)"). */
	void PutText(FUSObject* O, FName Name, const FString& Text);
	/** A string of it. */
	FString ReadText(const FUSObject* O, const TCHAR* Name);
	/** The objects in one of its dynamic arrays. */
	TArray<FUSObject*> ReadObjects(const FUSObject* O, FName Name);
	void PutObjects(FUSObject* O, FName Name, TConstArrayView<FUSObject*> Objects);
	/** A dynamic array of strings gets this one for its only element. */
	void PutLine(FUSObject* O, FName Name, const FString& Line);
}

FUSEngineProps& USProps();

/** UT2004's class of game for one of our modes ("CTF": XGame.xCTFGame). Its defaults name its HUD, its scoreboard, its GameReplicationInfo ... */
FString USGameClassOf(const FString& ModeId);

/** Link between a VM actor and a game actor (FUSObject::Link). */
struct FUSActorLink
{
	enum class EKind : uint8 { None, Pawn, Controller, PlayerState, Pickup, PhysicsVolume, GameInfo, LevelInfo, Weapon, ScriptActor };
	EKind Kind = EKind::None;
	TWeakObjectPtr<AActor> Actor;
	/** Values last written to the VM (push only what script changed). */
	int32 LastHealth = 0;
	float LastScore = 0.f;
	float LastGravityZ = 0.f;
	int32 LastMaxMultiJump = 0;
	float LastJumpZ = 0.f;
	float LastGroundSpeed = 0.f;
	float LastHeadScale = 1.f;
	float LastShield = 0.f;
	bool bLastHidden = false;
	/** The VM object runs its own script (map script actors); proxies only mirror game actors. */
	bool bRunsScript = false;
	FUSVector LastLocation;
	/** Pickup proxies: our pickup type (EArenaPickupType) and weapon class. */
	int32 PickupType = -1;
	UClass* WeaponClass = nullptr;
};

/**
 * The script world of one game world: LevelInfo, a shadow GameInfo of the stock class matching our mode, script
 * actors (mutators, game rules, map script actors) and proxies for our controllers, pawns, player states and
 * pickups. Ticked on the game thread (timers, Tick events, state code).
 */
class FUSGameWorld : public FUSWorld, public FTickableGameObject
{
public:
	FUSGameWorld(UWorld* InWorld, AArenaGameMode* InGameMode);
	virtual ~FUSGameWorld() override;

	/** Creates Level / Game / GRI. False if the runtime or the stock classes are missing. */
	bool Init(const FString& ModeId, FString& OutError);
	/** UT2004 GameInfo.AddMutator for "Package.Class" (ignored when already present). */
	bool AddMutator(const FString& ClassPath);

	// FUSWorld
	virtual FUSGameWorld* AsGameWorld() override { return this; }
	virtual UWorld* GetPresentationWorld() override { return World.Get(); }
	virtual FUSObject* SpawnActor(FUSClass* Class, FUSObject* Owner, FName Tag, const FUSVector* Location, const FUSRotator* Rotation, FUSObject* Spawner) override;
	virtual bool DestroyActor(FUSObject* Actor) override;
	virtual bool HearsUpClose(const FUSObject& Actor, bool bAttenuate) const override;

	// FTickableGameObject
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(FUSGameWorld, STATGROUP_Tickables); }
	virtual bool IsTickable() const override { return bReady; }
	virtual UWorld* GetTickableGameObjectWorld() const override { return World.Get(); }
	virtual ETickableTickType GetTickableTickType() const override { return ETickableTickType::Conditional; }

	// proxies
	FUSObject* ProxyForController(AController* C, bool bCreate = true);
	FUSObject* ProxyForPawn(APawn* P, bool bCreate = true);
	FUSObject* ProxyForPlayerState(APlayerState* PS, bool bCreate = true);
	/** The game actor behind a VM actor (null for pure script actors). */
	AActor* GetLinkedActor(FUSObject* Obj) const;
	FUSActorLink* GetLink(FUSObject* Obj) const;
	/** Refreshes VM values from the game (location, health, score ...). */
	void Pull(FUSObject* Obj);
	/** Applies VM changes to the game (health, gravity, speeds ...). */
	void Push(FUSObject* Obj);
	void PullAll();
	void PushAll();

	/** Every live VM actor (snapshot for iterators). */
	TArray<FUSObject*> GetActors() const;

	UWorld* GetUWorld() const { return World.Get(); }
	AArenaGameMode* GetGameMode() const { return GameMode.Get(); }
	FUSObject* Level = nullptr;
	FUSObject* Game = nullptr;
	FUSObject* GRI = nullptr;
	FUSObject* DefaultPhysicsVolume = nullptr;
	/** Script actors spawned this frame by Spawn (for pickup replacement). */
	TArray<FUSObject*> RecentSpawns;
	/** Mutator class paths that were added. */
	TArray<FString> MutatorNames;
	/** Time spent in script this match (seconds) and calls, for the performance report. */
	double ScriptSeconds = 0.0;
	uint64 TickCount = 0;
	struct FStats { int32 ModifyPlayer = 0, NetDamage = 0, HealthChangedByRules = 0, ScoreKill = 0, Timers = 0, HealthPushed = 0; } Stats;

	/** Instantiates the map's own script actors (classes defined by the map or custom packages). Returns how many. */
	int32 SpawnMapScriptActors(const FString& InMapName);
	/** VM object of a game actor (proxy or script actor body). */
	FUSObject* ObjectForActor(AActor* A) const;
	/** Level.ControllerList / PawnList maintenance. */
	virtual void LinkController(FUSObject* C, bool bAdd) override;
	void LinkPawn(FUSObject* P, bool bAdd);
	/** Map name (Level.Title / GetURLMap). */
	FString MapName;

	/** Calls an event by name on an object if it exists (no parameters). */
	void CallEvent(FUSObject* Obj, const TCHAR* EventName);

	static FUSGameWorld* Find(const UWorld* World);
	static FUSGameWorld* GetOrCreate(UWorld* World, AArenaGameMode* GM, const FString& ModeId);

private:
	FUSObject* MakeProxy(FUSClass* Class, AActor* Actor, FUSActorLink::EKind Kind);
	void RemoveProxy(FUSObject* Obj);
	void BeginPlayEvents(FUSObject* Actor);
	FUSClass* LoadClass(const TCHAR* Path);

	TWeakObjectPtr<UWorld> World;
	FUSObject* LocalClient = nullptr;
	TWeakObjectPtr<AArenaGameMode> GameMode;
	TMap<TWeakObjectPtr<AActor>, FUSObject*> Proxies;
	TMap<FUSObject*, FUSActorLink*> Links;
	bool bReady = false;
	float LastWorldGravity = 0.f;
	float LastTimeDilation = 0.f;
	float BaseWorldGravityZ = 0.f;
};

/** UE2 unit conversions (VM values are UE2 units). */
namespace USUnits
{
	FUSVector ToUE2(const FVector& V);
	FVector FromUE2(const FUSVector& V);
	FUSRotator ToUE2(const FRotator& R);
	FRotator FromUE2(const FUSRotator& R);
}

/** What UE2's engine does with an actor around its script, for the worlds that run actors on our side of a game. */
namespace USActors
{
	/** Calls an event without parameters. False if there is none. */
	bool CallEvent(FUSObject* Obj, const TCHAR* Name);
	/** Calls the function that somebody has bound to one of its delegates. False if nobody has. */
	bool CallBound(FUSObject* Obj, const TCHAR* Delegate, TFunctionRef<void(FUSParms&)> Fill);
	/** The events of a new actor, until one of them destroys it. */
	void BeginPlay(FUSObject* Actor);
	/** One frame of its timer. True: it went off. */
	bool TickTimer(FUSObject* Actor, float DeltaSeconds);
	/**
	 * One frame of its script, in UT2004's order (measured): Tick, state code, timer. So the code of a state that somebody
	 * outside has sent it to runs before a timer that is still going from the state before. After that come the end of its life
	 * (Age) and its movement. True: its timer went off.
	 */
	bool Tick(FUSObject* Actor, float DeltaSeconds);
	/** One frame of its LifeSpan. False: that is over, and it is destroyed. */
	bool Age(FUSObject* Actor, float DeltaSeconds);
	/**
	 * A frame of a world's actors. What one of them makes has its first turn in the same frame, as it comes to stand at the end
	 * of the list that UT2004's level goes through.
	 */
	class FRound
	{
	public:
		/** Does it to those in the list who are alive and have not had their turn. False: there were none (so ask until then). */
		bool Run(const TArray<FUSObject*>& Of, TFunctionRef<void(FUSObject*)> Do);
	private:
		TArray<FUSObject*> Had;
		int32 NumRuns = 0;
	};
	/** An animation of its mesh that doesn't loop has come to its end: it is told, or its controller if that has taken over (bControlAnimations). */
	void AnimEnd(FUSObject* Actor, int32 Channel = 0);
	/** An animation of its mesh has come to one of its events (AnimNotify): makes and ends effects, sounds, tells script. */
	void AnimEvent(FUSObject* Actor, const FArenaAnimNotify& Event);
	/**
	 * Gives it copies of its own of the objects in one of its arrays (inline "Begin Object" defaults, e.g. an Emitter's
	 * ParticleEmitters), or of the one that one of its properties is, with their saved properties: the class defaults hold shared shells.
	 */
	void InstanceSubobjects(FUSObject* Actor, FName Name, FUSObject* Outer = nullptr);
	/** All of them, as the original makes them on a server: they lie in the level (measured with KParams, Wheels and Actions). */
	void InstanceSubobjects(FUSObject* Actor);
	/** The object of its class that such a copy was made from, with its saved values. Null: it has none there. */
	FUSObject* GetSavedSubobject(const FUSObject* Actor, FName ArrayName, int32 Index);
	/** Actor.Base, and the list the base keeps of what is attached to it (Actor.Attached). Null when it ends, too: nobody finds it there then. */
	void SetBase(FUSObject* Actor, FUSObject* NewBase);
	/** The number under which its sounds have their slots (ArenaSounds::FVoice); no other actor ever has it. */
	uint64 GetVoice(const FUSObject& Actor);
}
