#pragma once

#include "CoreMinimal.h"
#include "../ArenaSounds.h"
#include "UObject/WeakObjectPtr.h"
#include "UObject/WeakObjectPtrTemplates.h"

class AActor;
class APlayerController;
class AArenaPlayerState;
class FUE2NetConnection;
class UWorld;
struct FUE2NetActor;
struct FUE2NetValue;
struct FUE2ObjectRef;
struct FUSClass;
struct FUSFunction;

/**
 * Step 3 of Docs/UE2Net.md: the client world layer. It turns the actors a UT2004 server replicates (the connection's
 * OnActorOpened / OnActorUpdated / OnActorClosed / OnFunctionCall) into our native actors and game state while the
 * local player spectates:
 *
 *   PlayerReplicationInfo -> AArenaPlayerState (names, scores, deaths, teams: our HUD and scoreboard)
 *   GameReplicationInfo / TeamInfo -> AArenaGameState (goal, time limit, remaining time, team scores, match phase)
 *   xPawn -> AUE2NetPawn (our character body, PawnPosition interpolation, animation, weapon, ragdoll)
 *   weapon attachments -> third-person weapons, muzzle flashes, bullet impacts; beam effects -> our beams
 *   projectiles -> AUE2NetProjectile (our projectile art); pickups / movers / CTF flags / DOM points -> the map's
 *   native actors (matched by map export name or location); vehicles and other game objects -> placeholders
 *   our PlayerController's calls -> messages (kill lines, local messages, chat), sounds, the announcer, view target
 *
 * Values start from the class defaults (the UScript loader reads them) with the received properties on top; the
 * server's Role / RemoteRole are swapped (its RemoteRole is our Role). Classes that are not mapped (mods ...) are
 * ignored and counted (periodic "UE2NetWorld summary" log line).
 */
class FUE2NetWorld
{
public:
	FUE2NetWorld(FUE2NetConnection& InConnection, UWorld* InWorld);
	~FUE2NetWorld();

	void ActorOpened(const FUE2NetActor& Actor);
	void ActorUpdated(const FUE2NetActor& Actor, const TArray<FString>& Changed);
	void ActorClosed(const FUE2NetActor& Actor);
	void FunctionCall(const FUE2NetActor& Actor, FUSFunction* Function, const TArray<TPair<FName, FUE2NetValue>>& Params);
	void Tick(float DeltaSeconds);

	/** Fire: the next player (ServerViewNextPlayer); alt fire: free camera (ServerViewSelf) and back. */
	bool SpectatorFire(APlayerController* PC, bool bAltFire);
	UWorld* GetWorld() const { return World.Get(); }
	/** GameReplicationInfo.ServerName. */
	const FString& GetServerName() const { return ServerName; }
	/** Actor channel of our own PlayerReplicationInfo (0 until the server named it). */
	int32 GetOwnPRIChannel() const { return OwnPRIChannel; }
	/** Our player state for a PRI channel (our own PRI: the local PlayerController's). */
	AArenaPlayerState* PSForChannel(int32 PRIChannel);
	/** What the server's squad of that bot is after (TeamPlayerReplicationInfo.Squad), for the scoreboard. */
	struct FSquadView
	{
		int32 Id = 0;
		const AArenaPlayerState* Leader = nullptr;
		/** The map's name of its SquadObjective; empty: none. */
		FString Objective;
		FName Orders;
		bool bFreelance = false;
		bool bHolding = false;
	};
	bool GetSquad(const AArenaPlayerState& Bot, FSquadView& Out);
	/** Our AUE2NetPawn for a pawn channel (also torn-off ones until the channel closes), or null. */
	class AUE2NetPawn* GetNetPawn(int32 PawnChannel) { return PawnForChannel(PawnChannel); }
	/** Removes what we show for an actor without its end effects (our own guided warhead: Net/UE2NetPlay flies it). */
	void DropNativeActor(int32 Channel);
	/** Our actor for any channel (a vehicle's AUE2NetVehicle, a map actor we drive, a pawn ...), or null. */
	AActor* GetNativeActor(int32 Channel) const { const FEntity* E = Channel ? Entities.Find(Channel) : nullptr; return E ? E->Native.Get() : nullptr; }
	/** The vehicle that a channel stands for: one of its own, or the one a gunner's seat (ONSWeaponPawn) is on. */
	AActor* GetVehicleActor(int32 Channel) const;
	/** The vehicle or turret that is the very pawn of that channel, null: a gunner's seat on one. */
	const AActor* GetDriven(int32 Channel) const { const FEntity* E = Channel ? Entities.Find(Channel) : nullptr; return E && E->bOwned ? E->Native.Get() : nullptr; }
	/** What it hums (Actor.AmbientSound), and whether that is among what has changed. */
	ArenaSounds::FHum GetHum(const FUE2NetActor& A) const;
	static bool HumChanges(const TArray<FString>& Changed);
	/** xPawn.ProcessHitFX: one of the hits that killed it has torn off its spine; then there is no body left. Being killed by what bAlwaysGibs does not
	 *  do that by itself on a client (measured). */
	static bool IsTornApart(const FUE2NetActor& Pawn);
	/** Shows the hits that came for a pawn of the server right now. (Those that killed us came with our death, and tell what is left of the body.) */
	void ShowHits(const FUE2NetActor& Pawn, class AArenaCharacter& Body);
	/** A dead one that its server knows nothing of any more: it stays until nothing is left of it. */
	void AddCorpse(AUE2NetPawn& Body);
	/** It dies as the server says (Pawn.TornOff, xPawn.PlayDying): what glows on it, the push, the place of the last hit. */
	static void LetDie(AUE2NetPawn& Body, const FUE2NetActor& Pawn);
	/** The server has given us a pawn or a vehicle: we look from there, whatever it wanted us to look at before. */
	bool IsFreeCamera() const { return bFreeCamera; }
	void KeepOwnView() { PendingViewChannel = FollowPRI = FollowPawn = 0; }
	/** A spectator's free camera: from there, or from where the view is now. */
	void LookFreely(const FVector* From = nullptr);
	/** It has told us to look at that as soon as we can. */
	bool IsToBeSeen(int32 Channel) const { return Channel != 0 && PendingViewChannel == Channel; }
	/** The one of the map's own pickups that stands for one of the server's; null: none does (a dropped weapon, what a mutator has put somewhere). */
	class AArenaPickup* FindPickup(const FUE2NetActor& A) const;
	/** Assault: how the round ended (the name of ASGameReplicationInfo's text), null while it goes on. */
	const TCHAR* GetRoundWinner() const;
	/** The component that shows an actor channel (a pawn's mesh, a vehicle's body or one of its guns, a decoration's mesh):
	 *  what the server's client-side script attaches its actors to (Net/UE2NetScriptVisuals.h). Null when not drawn. */
	class USceneComponent* GetChannelComponent(int32 Channel) const;
	/** The vehicle weapon of Channel shows an attachment of that class through its own client code: our class-defaults
	 *  stand-in for it goes (UE2NetModWeapons::FindClientAttachments). True when one was removed or none is left. */
	bool RetireClientAttachmentStandIn(int32 Channel, const FString& ClassPath);
	/** The channel whose actor (or a component's owner chain up to it) Actor is, or 0. */
	int32 FindChannelOf(const AActor* Actor) const;
	/** Our vehicle actor for a vehicle / turret channel (a gunner seat's: its base vehicle's). */
	class AUE2NetVehicle* GetVehicle(int32 Channel) { return VehicleForChannel(Channel); }

	/** The world layer of the current connection, if any (game thread). */
	static FUE2NetWorld* Get();

	/** Replicated actor kinds the layer knows. */
	enum class EKind : uint8
	{
		Unknown, Ignored, Controller, PRI, GRI, Team, Pawn, Vehicle, Attachment, Projectile, Pickup, Mover, Breakable, Flag, DomPoint,
		Objective, Beam, GameObject, WeaponPawn, VehicleWeapon, HeldBeam, Shield, Effect, MapEmitter, LastingEffect, Num
	};
	/** An effect, or nothing we know: no actor of ours stands for one of that class. */
	static bool ShowsNothingOf(FUSClass* Class);
	/** An effect that stays until the server ends it (the trail of a player with the speed combo, a turret's aiming beam): its script shows it (FUE2NetScriptHUD). */
	static bool IsLastingEffect(FUSClass* Class);
	/** One that the server sends once, and that goes by itself (UE2 bNetTemporary). */
	static bool IsShortEffect(FUSClass* Class);

private:
	struct FEntity
	{
		int32 Channel = 0;
		EKind Kind = EKind::Unknown;
		/** "Package.Class" and the short class names of the class chain, lower case, most derived first. */
		FString ClassPath;
		FString ClassName;
		TArray<FString> Chain;
		FUSClass* Class = nullptr;
		/** Our actor for it (spawned by us when bOwned, else a map actor we drive). */
		TWeakObjectPtr<AActor> Native;
		bool bOwned = false;
		TWeakObjectPtr<AArenaPlayerState> PS;
		int32 LastFlashCount = INDEX_NONE;
		int32 LastHitCount = INDEX_NONE;
		int32 LastHitFxTicker = INDEX_NONE;
		int32 PawnChannel = 0;
		/** Vehicle weapons / weapon pawns: the vehicle (or turret) channel they belong to. */
		int32 BaseChannel = 0;
		int32 LastExplosionCount = 0;
		int32 LastHealth = INDEX_NONE;
		bool bTornOff = false;
		/** A pickup that somebody let drop, or that stands for none of the map's: its own script moves and shows it. */
		bool bByScript = false;
		/** ENetRole as seen by us (the server's Role and RemoteRole swapped). */
		uint8 Role = 0;
		uint8 RemoteRole = 0;
	};

	static bool Has(const FEntity& E, const TCHAR* ShortClass) { return E.Chain.Contains(FString(ShortClass)); }
	/** Has, or a mod's copy of the stock class under its own name that extends the stock class's parent instead
	 *  (ProSniperRifle's ProSniperWallHitEffect extends Effects): a class of the chain ends with ShortClassEnd. */
	static bool HasLike(const FEntity& E, const TCHAR* ShortClassEnd)
	{
		return E.Chain.ContainsByPredicate([ShortClassEnd](const FString& C) { return C.EndsWith(ShortClassEnd); });
	}
	/** Names it by its class, and says what kind that is. */
	static void SetClass(FEntity& E, FUSClass* Class);
	static EKind Classify(const FEntity& E);
	void Apply(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void ApplyPRI(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void ApplyGRI(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void ApplyTeam(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void ApplyPawn(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	/** What glows on a body, and what its last hits show (xPawn.OverlayMaterial, HitFX); on the own pawn's, too. */
	void ApplyBodyEffects(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial, class AArenaCharacter& Pawn);
	void ApplyAttachment(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void ApplyProjectile(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void ApplyPickup(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	/** An actor of a class we do not know that draws a static mesh (a mutator's decoration: a mask on a player's head). */
	void ApplyDecoration(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void ApplyMover(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	/** NetworkEmitter. */
	void ApplyMapEmitter(FEntity& E, const FUE2NetActor& A);
	void ApplyFlag(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void ApplyDomPoint(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void ApplyPlaceholder(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	// vehicles (Vehicle, stationary ONSWeaponPawn turrets), gunner seats (ONSWeaponPawn) and their guns (ONSWeapon)
	void ApplyVehicle(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void ApplyWeaponPawn(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void ApplyVehicleWeapon(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	class AUE2NetVehicle* SpawnVehicle(FEntity& E, const FUE2NetActor& A);
	/** Our vehicle actor for a vehicle / turret channel (a gunner seat's: its base vehicle's). */
	class AUE2NetVehicle* VehicleForChannel(int32 Channel, int32 Depth = 0);
	/** Seats the pawn of a vehicle / weapon pawn entity (E.PawnChannel) in its vehicle. */
	void LinkSeat(FEntity& E, const FUE2NetActor& A);
	/** Who sits there is out. */
	void EmptySeat(FEntity& E);
	// game objectives: ONS power nodes / cores, Assault objectives; the bombing run ball
	void ApplyObjective(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void ApplyPowerNode(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void ApplyAssaultObjective(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void RefreshAssaultObjectives();
	/** The server's state of an Assault objective (by channel). */
	struct FNetObjective
	{
		TWeakObjectPtr<class AArenaAS_Objective> Obj;
		bool bActive = true;
		bool bDisabled = false;
		bool bDestroyable = false;
		bool bWorked = false;
		bool bLogged = false;
		float Health = 0.f;
		float MaxHealth = 0.f;
		int32 Defender = -1;
		double HeldSince = 0.0;
	};
	TMap<int32, FNetObjective> NetObjectives;
	void ApplyGameObject(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	/** Export name of a map actor's channel ("ONSPowerNodeNeutral12"; empty for spawned actors). */
	FString MapActorName(const FUE2NetActor& A) const;
	/** A class default as a vector / rotator (UE2 units; "(X=..,Y=..,Z=..)" / "(Pitch=..,Yaw=..,Roll=..)"). */
	FVector DefaultVector(FUSClass* Class, const TCHAR* Key) const;
	FRotator DefaultRotator(FUSClass* Class, const TCHAR* Key) const;
	/**
	 * A local message class we have no table entry for (ONS, Assault, mod classes): its static GetString run by the
	 * UScript VM with the received switch, PRIs and optional object, shown with the class's own style (console line
	 * or local message). False when there is no text.
	 */
	bool ShowScriptedMessage(const FString& ClassPath, FUSClass* Class, int32 Switch, int32 PRI1, int32 PRI2, const struct FUE2NetValue* Optional);
	void SpawnBeam(FEntity& E, const FUE2NetActor& A);
	/**
	 * An effect the server sends once (Effects, xEmitter, Emitter, Projector ... with bNetTemporary): it runs here as its own code,
	 * a mod's in the mirror (UE2NetScriptHUD), UT2004's in UArenaScriptEffects.
	 */
	void ShowEffect(FEntity& E, const FUE2NetActor& A);
	void ShowEffectByRecipe(const FEntity& E, const FVector& Place, const FRotator& Turn);
	/** What a bullet of the gun of an attachment leaves where it hit. False: we have no rules for that gun. */
	bool ShowBullet(const FEntity& E, const FUE2NetActor& A, const AActor* Shooter, bool bOwn);
	/** What the server sent of an actor's properties, as text (UArenaScriptEffects::FActor::Values). */
	TArray<TPair<FName, FString>> ValuesOf(const FUE2NetActor& A) const;
	/** Who shoots: our own pawn, another player's, or a vehicle. */
	const AActor* ShooterOf(int32 InstigatorChannel);
	/** LinkBeamEffect / PainterBeamEffect of other players: a beam kept while they hold fire. */
	void ApplyHeldBeam(FEntity& E, const FUE2NetActor& A, const TArray<FString>& Changed, bool bInitial);
	void ApplyShield(FEntity& E, const FUE2NetActor& A);

	// controller calls
	void ReceiveLocalizedMessage(const TArray<TPair<FName, FUE2NetValue>>& Params);
	void HearSound(const TArray<TPair<FName, FUE2NetValue>>& Params, bool b2D);
	/** What we look through (PlayerController.ViewTarget): our own pawn, vehicle or seat, or those of whom we follow. */
	int32 GetViewChannel();
	void SetViewTargetFromServer(const FUE2NetValue& Target);
	/** A spectator looks at who has that channel: a player on foot, or what one sits in or flies. False: we show nothing of the kind there. */
	bool Follow(int32 Channel);
	void PlayAnnouncer(const FString& Name);
	/** Announcements played (their first play is logged). */
	TSet<FString> AnnouncedNames;

	// values: the received property, else the class default
	const FUE2NetValue* Find(const FUE2NetActor& A, const TCHAR* Key) const;
	static FString DefaultText(FUSClass* Class, const TCHAR* Key);
	int32 GetInt(const FUE2NetActor& A, const TCHAR* Key, int32 Default = 0) const;
	float GetFloat(const FUE2NetActor& A, const TCHAR* Key, float Default = 0.f) const;
	bool GetBool(const FUE2NetActor& A, const TCHAR* Key, bool bDefault = false) const;
	FString GetStr(const FUE2NetActor& A, const TCHAR* Key) const;
	FVector GetVec(const FUE2NetActor& A, const TCHAR* Key, const FVector& Default = FVector::ZeroVector) const;
	/** Actor channel of an object property (0 for None or static objects). */
	int32 GetRef(const FUE2NetActor& A, const TCHAR* Key) const;
	/** The map's mover of that name ("DM-Deck17.Mover2"). */
	class AArenaMover* GetMover(const FString& Path) const;
	/** "Package.Name" of a static object property (classes, sounds, map actors); empty for None / actors. */
	FString GetObjPath(const FUE2NetActor& A, const TCHAR* Key) const;
	FString ObjPath(const FUE2NetValue& V) const;
	/** A class default of a class reference (e.g. a damage type's "bAlwaysGibs"). */
	FString ClassDefault(const FUE2NetValue& ClassRef, const TCHAR* Key) const;
	/** Role / RemoteRole as seen by us (the server's swapped). */

	FEntity* FindEntity(int32 Channel) { return Channel ? Entities.Find(Channel) : nullptr; }
	class AUE2NetPawn* PawnForChannel(int32 Channel);
	class AUE2NetPawn* PawnOfPRI(int32 PRIChannel, bool bAliveOnly);
	/** The living pawn of a PRI (our own PRI while playing: our local pawn, Net/UE2NetPlay.h). */
	class AArenaCharacter* CharacterOfPRI(int32 PRIChannel);
	int32 TeamIndexOf(int32 TeamInfoChannel) const;
	class AArenaPlayerController* GetPC() const;
	void LogSummary();

	FUE2NetConnection* Connection = nullptr;
	TWeakObjectPtr<UWorld> World;
	TMap<int32, FEntity> Entities;
	/** The dead whose channel is closed, until nothing is left of them (AArenaCharacter::IsBodyGone). */
	TArray<TWeakObjectPtr<class AUE2NetPawn>> Corpses;

	int32 OwnPRIChannel = 0;
	int32 GRIChannel = 0;
	/** Whose body glows (MutantGameReplicationInfo.MutantPRI). */
	TWeakObjectPtr<AArenaCharacter> NetMutant;
	FString ServerName;
	// GameReplicationInfo time keeping (UE2 GRI.Timer on clients)
	int32 RemainingTime = 0;
	bool bStopCountDown = true;
	bool bMatchHasBegun = false;
	bool bGameEnded = false;
	double NextSecond = 0.0;
	// Assault (ASGameReplicationInfo): the clock shows what is left of the round. RoundStartTime is what was left of the match
	// (RemainingTime) when it began; RoundWinner (ERoundWinner) says how it ended, and RoundOverTime where the clock stands then
	bool bAssault = false;
	int32 RoundTimeLimit = 0;
	int32 RoundStartTime = 0;
	int32 RoundOverTime = 0;
	int32 RoundWinner = 0;
	/** HUD_Assault.UpdateTeamHud. */
	int32 GetShownTime() const;

	// spectating
	int32 FollowPRI = 0;
	int32 FollowPawn = 0;
	/** What he looks at when that is no player on foot. */
	TWeakObjectPtr<class AUE2NetSeatView> SeatView;
	// a demo (UnrealGame.DemoRecSpectator): Fire goes from player to player and to the recorder's own view, AltFire looks from behind
	void TickDemo();
	void WatchNextInDemo();
	/** All whose view the demo has, the recorder's own last. */
	TArray<int32> GetDemoControllers() const;
	/** The controller whose view we have, and its pawn as we last knew it. */
	int32 DemoController = 0;
	int32 DemoPawn = 0;
	/** What we saw of it, which he goes on looking at when he is dead. */
	TWeakObjectPtr<class AUE2NetPawn> DemoBody;
	/** He is dead: from behind until he has a pawn again. */
	bool bDemoFromBehind = false;
	bool bDemoPaused = false;
	/** ClientSetViewTarget named a pawn whose channel is not open yet. */
	int32 PendingViewChannel = 0;
	/** What of the map the server shows, seen from behind, from so far away (0: nothing), and whether we cannot turn the view. */
	struct FMapView
	{
		FVector Place = FVector::ZeroVector;
		FRotator Look = FRotator::ZeroRotator;
		double Distance = 0.0;
		bool bFixed = false;
		/** The camera of the map that it is, if it is one. */
		FString Camera;
	};
	FMapView MapView;
	/** At the end of a match or a round. */
	void ShowMapView();
	/** ClientGameEnded, ClientRoundEnded: everybody stands still, and one looks from behind at what the server shows. */
	void EndMatch(bool bRound);
	void StopPawns(bool bStop);
	bool bFreeCamera = true;
	bool bWantFreeCamera = false;
	/** ClientSetViewTarget(None): ask the server again whom it has us follow. */
	bool bAskViewTarget = false;
	double LastVerifyTime = 0.0;

	// statistics for the summary log
	int32 KindOpened[int32(EKind::Num)] = {};
	int32 KindLive[int32(EKind::Num)] = {};
	TMap<FString, int32> UnknownClasses;
	/** Decorations with a PrePivot (UE2 draws them at Location + PrePivot along the world axes): their offset from their
	 *  Base's frame (cm) and PrePivot (cm), placed each tick. */
	struct FPrePivoted
	{
		TWeakObjectPtr<USceneComponent> Comp;
		FVector Relative = FVector::ZeroVector;
		FVector PrePivot = FVector::ZeroVector;
	};
	TMap<int32, FPrePivoted> PrePivoted;
	TMap<FString, int32> UnhandledMessages;
	int32 PickupsMatched = 0;
	int32 NodesMatched = 0;
	int32 NodeUpdates = 0;
	int32 ObjectivesMatched = 0;
	int32 ObjectiveUpdates = 0;
	int32 BallUpdates = 0;
	int32 ScriptedMessages = 0;
	TMap<FString, int32> ScriptedMessageClasses;
	int32 ProjectilesClosed = 0;
	double ProjectileDistance = 0.0;
	int32 PickupsUnmatched = 0;
	/** ONS: the server's link setup (ONSPlayerReplicationInfo.ServerSendPowerLinks, see ApplyPowerLinkCall). */
	bool bPowerLinksRequested = false;
	bool bPowerLinksClearPending = false;
	int32 PowerLinksReceived = 0;
	void RequestPowerLinks();
	bool ApplyPowerLinkCall(const FUE2NetActor& A, const FString& Name, const TArray<TPair<FName, FUE2NetValue>>& Params);
	class AArenaONS_PowerNode* PowerNodeOfRef(const FUE2ObjectRef& Ref);
	int32 MessagesShown = 0;
	int32 SoundsPlayed = 0;
	int32 KillLines = 0;
	double NextSummary = 0.0;
	double StartTime = 0.0;
	// -UE2NetSpectateScript="<sec>:next|self;..." (test hook)
	TArray<TPair<double, FString>> Script;
};

namespace ArenaNet
{
	/**
	 * Fire / alt fire of the local player while spectating a UT2004 server: fire asks the server for the next player
	 * (ServerViewNextPlayer), alt fire switches to the free camera (ServerViewSelf) and back. True when handled.
	 */
	OPENUT2K4_API bool HandleSpectatorFire(APlayerController* PC, bool bAltFire);
}
