#pragma once

#include "CoreMinimal.h"
#include "UScriptCore.h"

namespace USPresentation
{
	class IBody;
}

/**
 * A set of live script object instances (one per map, plus a transient world for tests and non-world objects).
 * Owns every instance it creates; destroying the world frees them. Actor support (spawning, ticking, timers,
 * the UE5 bridge) lives in FUSGameWorld (UScriptBridge.h).
 */
class FUSWorld
{
public:
	FUSWorld();
	virtual ~FUSWorld();
	FUSWorld(const FUSWorld&) = delete;
	FUSWorld& operator=(const FUSWorld&) = delete;

	/** Creates an instance: memory initialised from the class defaults. Does not call any event. */
	FUSObject* ConstructObject(FUSClass* Class, FUSObject* Outer = nullptr, FName Name = NAME_None, uint32 ObjectFlags = 0);
	/** Marks an object dead; references are cleared by CleanupDestroyed. */
	void MarkPendingKill(FUSObject* Obj);
	/** Defer OBJ GARBAGE until script locals and native parameter frames have unwound. */
	void RequestGarbageCollection() { bCollectRequested = true; }
	/** UE2 CleanupDestroyed: clears references to dead objects and frees them. */
	void CleanupDestroyed();
	/** Logs the first occurrence immediately and groups identical script warnings within a short interval. */
	void LogScriptWarning(const FString& Line);
	/** Writes pending repeat counts and retires warnings that were quiet for the interval. */
	void FlushWarningRepeats();
	/** Every live instance. */
	const TArray<FUSObject*>& GetObjects() const { return Objects; }

	/** Spawn an actor (overridden by the game world; the base version only constructs it). */
	virtual FUSObject* SpawnActor(FUSClass* Class, FUSObject* Owner, FName Tag, const FUSVector* Location, const FUSRotator* Rotation, FUSObject* Spawner);
	/** Destroy an actor (Destroyed event + pending kill). */
	virtual bool DestroyActor(FUSObject* Actor);
	/** The last one script wanted to destroy though only its server can. */
	const FUSObject* Refused = nullptr;
	/** Emitter.Kill: nothing new starts, and it goes with the last of its particles (here at once, nothing of it is drawn). */
	virtual void KillEmitter(FUSObject* Emitter) { DestroyActor(Emitter); }

	/** The game world (FUSGameWorld) when this world is one; other worlds (Transient, the UE2 client mirror) return null. */
	virtual class FUSGameWorld* AsGameWorld() { return nullptr; }
	/** The game server that runs UT2004's own code (ScriptServer/ArenaScriptServer.h), when this world is one. */
	virtual class FUSServerGame* AsServerGame() { return nullptr; }
	/** LevelInfo.GetLocalPlayerController of worlds that are not game worlds (the UE2 client mirror). */
	virtual FUSObject* GetLocalPlayerController() { return nullptr; }
	/** References serialized by native objects in addition to their script properties. */
	virtual void VisitNativeReferences(const FUSObject* Source, TFunctionRef<void(FUSObject*)> Visit) const;
	/** Bind the local viewport's native objects to this world only. */
	void BindLocalViewport(FUSObject* Viewport, FUSObject* Canvas);
	FUSObject* GetViewport() const { return LocalViewport; }
	FUSObject* GetInputDevice() const { return InputDevice; }
	/** A binding can change and be queried again during the same script call. */
	void InvalidateInputBindings() { InputFrame = MAX_uint64; }
	void RefreshInputBindings();
	/** Public travel information only. Login options and credentials belong to the connection. */
	struct FClientLevel
	{
		FUSObject* Entry = nullptr;
		FString Map;
		FString Host;
		int32 Port = 7777;
		FString RemoteAddress;
		/** What everybody sees of the player anyway: Name, Class, Character, Team. */
		TMap<FString, FString> Player;
	};
	virtual const FClientLevel* GetClientLevel() const { return nullptr; }
	/** The UE world sounds, traces and effects of a world that is not a game world go to (the UE2 client mirror's map). */
	virtual class UWorld* GetPresentationWorld() { return nullptr; }
	/** Where an actor of such a world is shown (UE coordinates), when it has a native counterpart. */
	virtual bool GetPresentationLocation(FUSObject* Actor, FVector& OutLocation) { return false; }
	/** The game's actor that an actor of such a world stands for or is shown by: its own traces do not meet it. Null: none. */
	virtual const class AActor* GetPresentationActor(FUSObject* Actor) { return nullptr; }
	/** The actor of such a world for one that a trace hit in the game's: the level, as long as nothing else stands for it. */
	virtual FUSObject* GetHitActor(const class AActor* Native) { return nullptr; }
	/** The material that a trace hit, as far as scripts ask for it: one object for each kind of surface (Material.SurfaceType). */
	FUSObject* GetHitMaterial(const struct FHitResult& Hit);
	/** The one for water that a trace came to (Actor.bTraceWater): its volume, or what stands for all of the level's surfaces. */
	FUSObject* GetWater(const class AActor& Native, FUSObject* LevelInfo);
	/** True when the player's movement is already predicted and sent by native physics. */
	virtual bool ReplicatesLocalMovement(const FUSObject* Player) const { return false; }
	/** A replicated function script calls on Actor goes to the other side (the UE2 client mirror: a server function on an
	 *  actor our connection owns) instead of running here. */
	virtual bool IsRemoteCall(FUSObject* Actor, FUSFunction* Function) { return false; }
	/** Sends it; Parms is the function's parameter block. */
	virtual void CallRemote(FUSObject* Actor, FUSFunction* Function, uint8* Parms) {}
	/** Whether IsRemoteCall also counts for native functions: a server's (PlayerController.ClientTravel). */
	virtual bool SendsNatives() const { return false; }
	/** Actor.HasAnim: the actor's mesh has that animation (its converted animation set). */
	virtual bool HasPresentationAnim(FUSObject* Actor, FName Sequence) { return false; }
	/** What plays an actor's animations where nobody shows it, but the game goes by them. */
	virtual USPresentation::IBody* GetAnimBody(FUSObject* Actor) { return nullptr; }
	/** A bone (or attach socket) of what shows an actor of such a world, world space (UE coordinates; ArenaRuntimeSkeletal::GetBoneFrame). */
	virtual bool GetPresentationBone(FUSObject* Actor, FName Bone, FTransform& OutTransform) { return false; }
	/** Actor.SetBoneScale: how large that bone of what shows it is drawn (0: not at all, nor what hangs on it). */
	virtual void SetPresentationBoneScale(FUSObject* Actor, FName Bone, float Scale) {}
	/** The limp body that shows an actor of such a world (PHYS_KarmaRagDoll). Null: none. */
	virtual class USkeletalMeshComponent* GetPresentationRagdoll(FUSObject* Actor) { return nullptr; }
	/**
	 * What the box of a trace by an actor of such a world (a camera's) meets first of all that has hit boxes there (vehicles), how far on
	 * its way (0 .. 1) and with which normal. UE coordinates; Extent: half its size. OutKnown: everything that the trace needn't look for
	 * itself, as it is judged here or nothing meets it (the vehicles with all that is on them, and we ourselves in one).
	 */
	virtual class AActor* FindInWay(FUSObject* Actor, const FVector& From, const FVector& To, const FVector& Extent, TArray<class AActor*>& OutKnown, double& OutTime, FVector& OutNormal) { return nullptr; }
	/** All of them that have names of their own (attach aliases), and where they are (world space, UE coordinates). */
	virtual bool GetPresentationBones(FUSObject* Actor, TArray<TPair<FName, FVector>>& OutBones) { return false; }
	/** Actor.TriggerEvent, UntriggerEvent: in a world that is not a game's, nobody hears of it (on the client of a server that is so). */
	virtual void SendEvent(FUSObject* From, FName Event, FUSObject* Other, FUSObject* Instigator, bool bTrigger) {}
	/** Controller.AddController, RemoveController: Level.ControllerList. */
	virtual void LinkController(FUSObject* Controller, bool bAdd) {}
	/** What script gives the console, before anybody else is asked. True: this world knew what to do. */
	virtual bool RunConsoleCommand(FUSObject* From, const FString& Command, FString& Out) { return false; }
	/**
	 * What that actor plays is heard in the middle, as loud as it can be: what isn't attenuated (that parameter of PlaySound; the hum, too) of the one we
	 * look through and of what it owns, like its gun (measured); or all of it (a filmed scene, ArenaCinematic.h).
	 */
	virtual bool HearsUpClose(const FUSObject& Actor, bool bAttenuate = false) const;
	/** A Mover on its way to its next key, which this world moves (UE2NetScriptMovement): FinishInterpolation waits for it. */
	virtual bool IsInterpolating(const FUSObject* Mover) const { return false; }
	/** A latent function of a controller (Controller.MoveTo ...; Action: its number) that its state code waits for. True: it is over. */
	virtual bool IsLatentOver(FUSObject* Controller, int32 Action, float DeltaSeconds) { return true; }
	/** Actor.PlayMusic: a song by its name, and its number (0: none plays). StopMusic, StopAllMusic (Song 0). */
	virtual int32 PlayMusic(const FString& Song, float FadeSeconds) { return 0; }
	virtual void StopMusic(int32 Song, float FadeSeconds) {}

	/** Seconds since the world started (Level.TimeSeconds). */
	float TimeSeconds = 0.f;

	/** UE2 GTransientNaming. Keep this local to the world so an online match cannot change a saved game. */
	bool bMakeNames = true;

	/** Resolve a script call's world through static functions and metadata contexts. */
	static FUSWorld& ForCall(const FUSObject* Self, const FUSFrame& Stack);
	/** World for calls made without any live map or caller. */
	static FUSWorld& Transient();

protected:
	TArray<FUSObject*> Objects;
	int32 PendingKillCount = 0;
	TMap<FName, int32> NameCounters;
	TSet<FName> ExplicitNames;

private:
	FUSObject* LocalViewport = nullptr;
	FUSObject* ViewportCanvas = nullptr;
	FUSObject* InputDevice = nullptr;
	/** A FluidSurfaceInfo (GetWater). */
	FUSObject* Fluid = nullptr;
	/** GetHitMaterial, by ESurfaceTypes. */
	TMap<int32, FUSObject*> Surfaces;
	uint64 InputFrame = MAX_uint64;
	void CollectScriptGarbage();
	bool bCollectRequested = false;
	TMap<FString, uint64> WarningRepeats;
	double NextWarningFlush = 0.0;
};
