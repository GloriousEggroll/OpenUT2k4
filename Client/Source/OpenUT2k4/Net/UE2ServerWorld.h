#pragma once

#include "CoreMinimal.h"
#include "UObject/WeakObjectPtr.h"
#include "UObject/WeakObjectPtrTemplates.h"
#include "UE2NetPackageMap.h"
#include "../ArenaMessages.h"

class AArenaONS_PowerNode;
class AActor;
class AController;
class AArenaCharacter;
class AArenaFlag;
class AArenaGameMode;
class AArenaGameState;
class AArenaWeapon;
class APlayerState;
class AUE2RemoteController;
class FUE2Server;
class FUE2ServerConnection;
class UObject;
class UWorld;
struct FArenaEndView;
struct FUE2MapVoteView;
struct FUE2NetValue;
struct FUE2SvActor;
struct FUSFunction;

/**
 * Our native game as stock UT2004 actors for the clients of our UE2 server (the reverse of the client's
 * FUE2NetWorld), and the remote players. See Docs/UE2Net.md "Hosting: the UE2 server".
 *
 *   AArenaGameState      -> Engine.GameReplicationInfo (+ XGame.xTeamRoster per team), the map's LevelInfo0
 *   AArenaPlayerState    -> XGame.xPlayerReplicationInfo
 *   remote players       -> XGame.xPlayer (owner only) + AUE2RemoteController in our game
 *   AArenaCharacter      -> XGame.xPawn (PawnPosition, Health, AnimAction, death / tear off), its weapon attachment
 *   AArenaWeapon         -> the stock weapon (owner only inventory), AArenaProjectile -> stock projectiles
 *   AArenaPickup         -> the stock pickup class (bHidden while taken), AArenaMover -> the map's Mover (SimInterpolate)
 *   AArenaFlag           -> XGame.xRedFlag / xBlueFlag, the map's flag bases
 *
 * Client calls: ServerMove / DualServerMove / ShortServerMove run one movement step each and are answered with
 * ClientAdjustPosition like UE2; fire, weapon switch, use, respawn, suicide, team change, chat, combos, spectating.
 */
class FUE2ServerWorld
{
public:
	FUE2ServerWorld(FUE2Server& InServer, UWorld* InWorld);
	~FUE2ServerWorld();

	/** Refreshes every server actor from the native game (before the server replicates). */
	void Refresh(float DeltaSeconds);
	/** End of the server tick: the pending movement corrections (one per player and tick, as UE2). */
	void SendAdjustments();

	/** A demo is recorded: UnrealGame.DemoRecSpectator, who sees everything, and the players' controllers, which nobody else is told of. */
	void BeginDemo(FUE2ServerConnection& Conn);
	void EndDemo();
	/** The actor that stands for this one in the demo */
	int32 GetDemoActor(int32 ActorId) const;

	void PlayerJoined(FUE2ServerConnection& Conn);
	void PlayerLeft(FUE2ServerConnection& Conn);
	void ClientFunction(FUE2ServerConnection& Conn, int32 ActorId, FUSFunction* Function, const TArray<TPair<FName, FUE2NetValue>>& Params);

	/** Where this connection's player looks from (relevancy), UE2 units. */
	bool GetViewLocation(int32 ConnId, FVector3f& OutLocation) const;
	/** The PlayerController actor of a connection (0 before it joined). */
	int32 GetControllerActor(int32 ConnId) const;
	int32 GetConnOf(const AController* Controller) const;
	class FUE2ServerVoice& GetVoice() { return *Voice; }
	/** Null: the players don't vote for maps here. */
	class FUE2ServerMapVote* GetMapVote() { return MapVote.Get(); }
	/** PRI actor of a player state (0 when none). */
	int32 PRIActorOf(const APlayerState* PS) const;
	/** LevelInfo.Pauser, as the clients know it. */
	int32 PauserTold = 0;
	bool bVoteAsked = false;

	// game events (UE2ServerHooks)
	void OnDied(AArenaCharacter& Victim);
	void OnHorn(const AActor& Vehicle, const FString& Sound, float Volume, float Radius, int32 Slot);
	/** What becomes of the links between power nodes: a function of every player's ONSPlayerReplicationInfo. */
	void TellLinks(const TCHAR* Function, const AArenaONS_PowerNode* A, const AArenaONS_PowerNode* B);
	void OnVehicleShot(const class AArenaONS_Vehicle& Vehicle, int32 Gun, int32 Mode, float Pitch);
	void OnBeam(const AActor& From, const FString& Class, const FVector& Location, const FRotator& Rotation, const TCHAR* EndProperty, const FVector& End, float Scale, const FVector* HitNormal);
	/** Weapon.ClientWeaponThrown, for the one who had it. */
	void OnWeaponThrown(const AArenaCharacter& Figure, const class AArenaWeapon& Weapon);
	void ShowEnd(const FArenaEndView& View);
	void RunAdmin(APlayerState& Player, FName Function, const FString& Line);
	void OnChat(APlayerState* From, const FString& Text, bool bTeam);
	void ShowMap(const AController& Player);
	void ShowWay(const AController& Player, const FString& Class, const FVector& From, const FVector& Velocity, TConstArrayView<FVector> Places);
	void Call(const AController& Player, FName Function, const TArray<ArenaMessages::FValue>& Values);
	/** The same for a demo: to this player's controller there, or (null) to its spectator. */
	void Record(const AController* Player, FName Function, const TArray<ArenaMessages::FValue>& Values);
	bool MakeParams(const TArray<ArenaMessages::FValue>& Values, TArray<FUE2NetValue>& Params);
	/** Next map of the rotation (?MapList=, else every map of this game type), clients sent there. */
	bool TravelToNextMap(AArenaGameMode* GM);
	bool TravelToMap(AArenaGameMode* GM, const FString& MapName, int32 RotationSize);

	FString DescribeSummary() const;

private:
	struct FRemotePlayer
	{
		int32 ConnId = 0;
		TWeakObjectPtr<AUE2RemoteController> Controller;
		int32 PCActor = 0;
		/** PlayerController.ChatManager: UT2004's client registers for voice chat, and keeps its lists of ignored players, once it has one. */
		int32 ChatActor = 0;
		bool bSpectator = false;
		/** Out of lives, and watching the others until a new round (PlayerController.ServerSpectate). */
		bool bWatching = false;
		/** They were shown the end of the match or of a round. */
		bool bEndShown = false;
		/** UE2 controller state the client is told about (PlayerWalking, Dead, Spectating ...). */
		FName State;
		FName LastSentState;
		// movement (PlayerController.ServerMove)
		float CurrentTimeStamp = 0.f;
		double LastUpdateTime = 0.0;
		bool bJumpStatus = false;
		int32 AcknowledgedPawn = 0;
		bool bPendingAdjustment = false;
		float AdjustTimeStamp = 0.f;
		// (UE2 units)
		FVector AdjustPlace = FVector::ZeroVector;
		FVector AdjustVelocity = FVector::ZeroVector;
		uint8 AdjustPhysics = 0;
		/** The pawn that they last moved, and how fast it was then (a launch may still be to come): it only gets another speed in between from us. */
		int32 MovedPawn = 0;
		FVector EndVelocity = FVector::ZeroVector;
		FVector EndLaunch = FVector::ZeroVector;
		/** When something pushed it (a hit, a blast), until their places are ours again; 0: nothing did. Since which move they have been. */
		double PushedAt = 0.0;
		float FollowsSince = 0.f;
		/** How much further than theirs our pawn has gone, move by move (time stamp, UE2 units), and how far apart the two were left after the last one. */
		TArray<TPair<float, FVector>> Lead;
		FVector Apart = FVector::ZeroVector;
		/** For how many moves their places have been equally high above a floor while our pawn was in the air, and how high (UE2 units). */
		int32 Standing = 0;
		double StandingAt = 0.0;
		double LastGivePawn = 0.0;
		FVector SpectatorLocation = FVector::ZeroVector;
		FRotator View = FRotator::ZeroRotator;
		// the pawn last given (ClientRestart) and the weapons the client was told about
		TWeakObjectPtr<AActor> RestartedPawn;
		TSet<int32> WeaponsSet;
		/** Hits on their shield that they know of (AWeap_Gauntlet::GetShieldHits). */
		int32 ShieldHits = 0;
		int32 ViewTargetActor = 0;
		// driving (PlayerController.ServerDrive, Vehicle.VehicleFire / VehicleCeaseFire)
		float DriveForward = 0.f;
		float DriveStrafe = 0.f;
		float DriveUp = 0.f;
		bool bDriveJump = false;
		int32 DriveCalls = 0;
		bool bVehicleFire[2] = { false, false };
		bool bVehicleUse = false;
		TWeakObjectPtr<APawn> DrivenPawn;
		// statistics
		int32 Moves = 0;
		int32 Steps = 0;
		int32 Adjustments = 0;
		int32 Corrections = 0;
		int32 Confirmations = 0;
		int32 Pushes = 0;
		int32 Trusted = 0;
		double ErrorSum = 0.0;
		float MaxError = 0.f;
		/** PlayerController.SwitchTimeStamp, SwitchCount: from watching to playing. */
		float SwitchTime = -100.f;
		int32 NumSwitches = 0;
		int32 FireCommands = 0;
		int32 Restarts = 0;
	};
	/** Tells them the id of one player (-1: of all others), by which they choose whom not to hear (ArenaChatBans). */
	void TellPlayerIds(const FRemotePlayer& P, int32 PlayerId);

	// mapping
	FUE2SvActor* ActorFor(UObject* Native, const FString& ClassPath, FName Kind, bool* bOutNew = nullptr);
	void RefreshGame(AArenaGameMode* GM, AArenaGameState* GS);
	void RefreshPlayerStates(AArenaGameState* GS);
	/** The bots' squads (SquadAI): what the scoreboard tells their team. */
	void RefreshSquads();
	void RefreshControllers();
	void RefreshPawns(float DeltaSeconds);
	void RefreshProjectiles();
	void RefreshPickups();
	void RefreshMovers();
	void RefreshBreakables();
	void RefreshFlags();
	/** Double domination points, the bombing run ball. */
	void RefreshObjectives();
	void RefreshCores(UWorld& W);
	/** ONS vehicles (their KRigidBody state, driver, guns) and gunner seats. */
	void RefreshVehicles();
	/** A vehicle class's default DriverWeapons / PassengerWeapons ({class, bone} pairs). */
	TArray<TPair<FString, FName>> DefaultVehicleWeapons(const FString& VehicleClass, const TCHAR* Array, const TCHAR* ClassMember);
	int32 PawnActorOf(const AActor* Pawn) const;
	int32 TeamActor(int32 Team) const { return (Team == 0 || Team == 1) ? TeamActors[Team] : 0; }
	/** The UE2 class of a weapon (0) or its attachment (1): "XWeapons.RocketLauncher". */
	static FString UE2WeaponClass(const UClass* WeaponClass, int32 Which);

	// players
	FRemotePlayer* FindPlayer(int32 ConnId) { return Players.Find(ConnId); }
	FRemotePlayer* FindPlayerByController(const AController* C);
	/** Voice chat's VoiceReplicationInfo, after the players' infos. */
	void RefreshVoice(AArenaGameState* GS);
	int32 VoiceActor = 0;
	TUniquePtr<class FUE2ServerVoice> Voice;
	TUniquePtr<class FUE2ServerMapVote> MapVote;
	void SpawnRemotePlayer(FRemotePlayer& P, FUE2ServerConnection& Conn);
	void UpdatePossession(FRemotePlayer& P);
	void ServerMove(FRemotePlayer& P, float TimeStamp, const FVector& InAccel, const FVector& ClientLoc, bool bRun, bool bDuck, bool bJumpStatus,
		bool bDoubleJump, uint8 DoubleClickMove, int32 View, uint8 OldTimeDelta, int32 OldAccel);
	void MoveAutonomous(FRemotePlayer& P, float DeltaTime, bool bRun, bool bDuck, bool bPressedJump, bool bDoubleJump, uint8 DoubleClickMove, const FVector& AccelUU);
	void SendAdjustment(FRemotePlayer& P);
	void CallPC(int32 ConnId, FName Function, const TArray<FUE2NetValue>& Params, bool bForceUnreliable = false);
	/** Calls a function of an actor on a client (the client's own controller: CallPC). */
	void CallActor(int32 ConnId, int32 ActorId, FName Function, const TArray<FUE2NetValue>& Params, bool bForceUnreliable = false);
	/** A class or a sound as the clients know it; of a class that they don't have, the nearest of its super classes. */
	FUE2ObjectRef FindShared(const FString& Path);
	void HandleViewChange(FRemotePlayer& P, bool bNext);
	/** PlayerController.BecomeSpectator, BecomeActivePlayer: from playing to watching and back. */
	void BecomeSpectator(FRemotePlayer& P, FUE2ServerConnection& Conn);
	void BecomeActivePlayer(FRemotePlayer& P, FUE2ServerConnection& Conn);
	/** GameInfo.PickTeam: the one they wish for (?Team=), else the smaller one. */
	static int32 PickTeam(const class AArenaPlayerState& Player, const class AArenaGameState& GS, const FString& Wish);
	/** The node that a call means: the map's own actor, or one with a channel. */
	class AArenaONS_PowerNode* FindNode(const FUE2ObjectRef& Ref);
	/** The stock fire sound of a weapon's fire mode (its WeaponFire class defaults), cached. */
	bool GetFireSound(const FString& WeaponClass, int32 Mode, FUE2ObjectRef& OutSound, float& OutVolume, float& OutRadius);
	void PlayFireSound(const FUE2SvActor& Pawn, const FString& WeaponClass, int32 Mode);
	/** PlayerController.ClientHearSound to every player in hearing range (ExcludeConn: PlayOwnedSound's owner). Id: that of the actor x 16 + the slot x 2 + bNoOverride. */
	void HearSound(const FUE2ObjectRef& Sound, const FVector3f& Location, float Volume, float Radius, int32 ExcludeConn, int32 Id, bool bAttenuate);
	/** Class defaults of the stock classes: an object property as a static reference, a dynamic array of them, a name. */
	FUE2ObjectRef DefaultObject(const FString& ClassPath, const TCHAR* Property, int32 Element = 0);
	TArray<FUE2ObjectRef> DefaultObjectArray(const FString& ClassPath, const TCHAR* Property);
	FName DefaultName(const FString& ClassPath, const TCHAR* Property, int32 Element = 0);
	/** The pawn sound group (XGame.xPawnSoundGroup): Sounds[type], DeathSounds, PainSounds. */
	void PlayPawnSound(const FUE2SvActor& Pawn, const AArenaCharacter* Ch, const TCHAR* Array, int32 Index, float Volume, float Radius, int32 ExcludeConn);
	/** The character's xPawnSoundGroup class (species and sex of its .upl record). */
	FString SoundGroupOf(const AArenaCharacter* Ch);
	/** Character name -> sound group class. */
	TMap<FString, FString> SoundGroups;
	/** What everyone looks at once the match or a round is over (always relevant). */
	int32 EndGameFocusActor = 0;
	/** Pawn events seen between refreshes: pain, landing, jumping. */
	void PawnEventSounds(FUE2SvActor& A, AArenaCharacter* Ch);
	/** The link gun's beam (XWeapons.LinkBeamEffect) and the shield gun's shield (ShieldEffect3rd*) of a pawn. */
	void RefreshWeaponEffects(FUE2SvActor& Pawn, int32 AttachmentId, AArenaWeapon* Weapon, int32 Team);
	/** Instant hit shots: bullet impacts (attachment mHitLocation / SpawnHitCount) or a beam effect actor. */
	void SpawnShotEffect(const FUE2SvActor& Pawn, FUE2SvActor& Attachment, const AArenaWeapon* Weapon);

	void RefreshDemo();
	int32 DemoConn = 0;
	int32 DemoActor = 0;
	int32 DemoInfo = 0;
	TMap<TWeakObjectPtr<const AController>, int32> DemoControllers;

	FUE2Server& Server;
	TWeakObjectPtr<UWorld> World;
	FString MapName;
	FString ModeId;
	TMap<TWeakObjectPtr<UObject>, int32> NativeActors;
	TMap<int32, int32> SquadActors;
	TMap<int32, FRemotePlayer> Players;
	int32 GRIActor = 0;
	int32 LevelInfoActor = 0;
	int32 TeamActors[2] = { 0, 0 };
	int32 FlagBaseActors[2] = { 0, 0 };
	/** "A" / "B" -> the map's xDomPointA / xDomPointB actor name. */
	TMap<FString, FString> DomPointNames;
	/** Weapon attachment actor per pawn actor. */
	TMap<int32, int32> Attachments;
	/** Pawn actor -> when it died (torn off; its actor goes a little later). */
	TMap<int32, double> DeadPawns;
	/** Last weapon shot counts (FlashCount). */
	TMap<int32, int32> FlashCounts;
	/** xPawn.SetWeaponOverlay: what a weapon, or what shows in his hands, is drawn over with; the time it is told is that when it began. */
	void SetWeaponGlow(struct FUE2SvActor& A, const class AArenaCharacter& Holder);
	struct FWeaponGlow { FString Material; double End = 0.0; };
	TMap<int32, FWeaponGlow> WeaponGlows;
	TMap<int32, int32> HitscanCounts;
	/** Short-lived effect actors (beams) and when they were made. */
	TMap<int32, double> TempActors;
	double StartTime = 0.0;
	double LastRemainingMinute = 0.0;
	int32 KillMessages = 0;
	FString GRIClass;
	int32 ChatLines = 0;
	int32 SoundsSent = 0;
	struct FPawnState { float Health = -1.f; uint8 Physics = 0; double LastPain = 0.0; float FallSpeed = 0.f; };
	TMap<int32, FPawnState> PawnStates;
	/** Pickup actor -> available at the last refresh. */
	TMap<int32, bool> PickupStates;
	/** Pawn actor -> its link beam / shield effect actor. */
	TMap<int32, int32> BeamActors;
	TMap<int32, int32> ShieldActors;
	/** Pawn actor -> how many of its gestures the clients know of. */
	TMap<int32, int32> TauntsShown;
	/** Vehicle actor -> its gun actors; driver character -> its vehicle actor (this refresh). */
	TMap<int32, TArray<int32>> VehicleGuns;
	/** An ion tank's gun -> what it aims with (FX_IonPlasmaTank_AimLaser). */
	TMap<int32, int32> GunLasers;
	TMap<const AActor*, int32> DriverVehicles;
	struct FFireSound { FUE2ObjectRef Sound; float Volume = 1.f; float Radius = 300.f; };
	TMap<FString, FFireSound> FireSounds;
};

/** Calls from the game into the UE2 server (no-ops while no UE2 server runs). */
namespace UE2ServerHooks
{
	OPENUT2K4_API void Died(AArenaCharacter* Victim);
	/** Others may join this game. */
	OPENUT2K4_API bool IsHosting();
	/** A vehicle's horn, for those who have joined and are near. */
	OPENUT2K4_API void Horn(const AActor& Vehicle, const FString& Sound, float Volume, float Radius);
	/** What a vehicle plays by PlaySound in no slot (its blades, a crash). */
	OPENUT2K4_API void VehicleSound(const AActor& Vehicle, const FString& Sound, float Volume, float Radius = 300.f);
	/** A gun of a vehicle shoots: its sound, for those who have joined. */
	OPENUT2K4_API void VehicleShot(const class AArenaONS_Vehicle& Vehicle, int32 Gun, int32 Mode, float Pitch);
	/** A beam of an actor's; End (UE2 units) is told as that property of its class (null: it has none). */
	OPENUT2K4_API void Beam(const AActor& From, const FString& Class, const FVector& Location, const FRotator& Rotation, const TCHAR* EndProperty, const FVector& End, float Scale, const FVector* HitNormal = nullptr);
	OPENUT2K4_API void WeaponThrown(const AArenaCharacter& Figure, const class AArenaWeapon& Weapon);
	/** The match or a round is over: what those who have joined look at. */
	OPENUT2K4_API void ShowEnd(const FArenaEndView& View);
	/** A function of the PlayerController of one who has joined (ArenaMessages::Call). */
	OPENUT2K4_API void Call(const AController& Player, const TCHAR* Function, const TArray<ArenaMessages::FValue>& Values);
	/** What this player (null: everyone) is told, for a demo of this game. */
	OPENUT2K4_API void Record(const UWorld* World, const AController* Player, const TCHAR* Function, const TArray<ArenaMessages::FValue>& Values);
	/** End of the match on a UE2 server: the next map of the rotation, clients told to follow (ClientTravel). False when not hosting. */
	OPENUT2K4_API bool TravelToNextMap(class AArenaGameMode* GM);
	/** ClientReceivePowerLink, ClientRemovePowerLink, ClientPrepareToReceivePowerLinks, for everybody who has joined. */
	void Links(const TCHAR* Function, const AArenaONS_PowerNode* A = nullptr, const AArenaONS_PowerNode* B = nullptr);
	/** The match is over: its players choose the next map now, if the host lets them (FUE2ServerMapVote). */
	OPENUT2K4_API bool BeginMapVote();
	/** The page of that vote for who hosts the game, or null; and their vote. */
	OPENUT2K4_API FUE2MapVoteView* GetMapVote();
	/** The host votes to kick the player with that PlayerID. */
	OPENUT2K4_API bool VoteKick(int32 PlayerId);
	OPENUT2K4_API bool VoteMap(int32 MapIndex, int32 GameIndex);
	/** The same to a given map ("DM-Rankin"; the current one restarts it). False when not hosting. */
	OPENUT2K4_API bool TravelToMap(class AArenaGameMode* GM, const FString& MapName);
	/** Those who join could have that map. */
	OPENUT2K4_API bool CanServe(const FString& MapName);
	/** ONSPlayerReplicationInfo.ClientShowMap for one who has joined. */
	OPENUT2K4_API void ShowMap(const AController& Player);
	/** A wisp for one who has joined: where it starts, how fast (cm/s), and the places it flies to. */
	OPENUT2K4_API void ShowWay(const AController& Player, const FString& Class, const FVector& From, const FVector& Velocity, TConstArrayView<FVector> Places);
	/** Chat said by a local (listen host) player: relayed to the UE2 clients. */
	OPENUT2K4_API void Chat(APlayerState* From, const FString& Text, bool bTeam);
}
