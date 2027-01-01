#pragma once

#include "CoreMinimal.h"
#include "UE2DemoRecorder.h"
#include "Engine/EngineBaseTypes.h"
#include "UE2BoxPawn.h"
#include "../ArenaUE2World.h"
#include "../ArenaPlaceView.h"
#include "UE2NetScriptHUD.h"
#include "UE2NetPlay.generated.h"

class APlayerController;
class AArenaPlayerController;
class FUE2NetConnection;
class UWorld;
struct FUE2NetActor;
struct FUE2NetValue;
struct FUSFunction;
struct FUSClass;
namespace ArenaWeaponEffects { struct FRules; }
enum class EArenaNavLinkType : uint8;

/**
 * What a player sees who looks at a vehicle, a gunner's seat or a guided warhead without sitting in it: a spectator who follows who does, from behind or
 * through that one's eyes, and who was killed in it, from behind and above. When it is gone he stays where he saw it from last.
 */
UCLASS(NotPlaceable, Transient)
class AUE2NetSeatView : public AArenaPlaceView
{
	GENERATED_BODY()

public:
	/** What the spectator follows. 0: what our player was killed in (FUE2NetScriptHUD::KeepWatching). */
	int32 Channel = 0;
	virtual void CalcCamera(float DeltaTime, struct FMinimalViewInfo& OutResult) override;
	virtual void EndViewTarget(class APlayerController* PC) override;

private:
	/** He looks out of that one, which then isn't all there to be seen. */
	void LookOutOf(class AUE2NetVehicle* Vehicle, bool bHidesBody);
	TWeakObjectPtr<class AUE2NetVehicle> Inside;
};

/**
 * Our own pawn on a UT2004 server (step 4 of Docs/UE2Net.md): a locally controlled AArenaCharacter with the UE2
 * movement rules, predicted on the client like UE2's PlayerController (saved moves, ServerMove, corrections replayed).
 * It never deals or takes damage, picks up items or dies by itself: the server decides all of that, and the world
 * layer (FUE2NetPlay) applies what the server replicates to its owner (health, shield, adrenaline, weapons, ammo).
 */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AUE2NetLocalPawn : public AUE2BoxPawn
{
	GENERATED_BODY()

public:
	AUE2NetLocalPawn(const FObjectInitializer& ObjectInitializer);
	virtual float TakeDamage(float DamageAmount, struct FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser) override { return 0.f; }
	virtual void FellOutOfWorld(const class UDamageType& DmgType) override {}
	/** Combo input: asks the server (xPlayer.ServerDoCombo) instead of starting the combo locally. */
	virtual void ActivateCombo(EArenaCombo Combo) override;
	/** Shows the server's active combo (xPawn.CurrentCombo) without asking the server again. */
	void SetNetCombo(EArenaCombo Combo);
	/** Driving (UE2 PlayerDriving): the vehicle the camera stays behind; our body is hidden and does not move. */
	TWeakObjectPtr<AActor> DrivenVehicle;
	virtual void CalcCamera(float DeltaTime, struct FMinimalViewInfo& OutResult) override;
	virtual const AActor* AsViewTarget() const override;
	virtual void HumWith(const ArenaSounds::FHum& Now) override;
	/** Adds a weapon of our inventory (view model and HUD) without the local default inventory or auto switching: our
	 *  WeaponClass standing in for the server's UE2Class (a mod weapon gets the mod's own assets, Net/UE2NetModWeapons.h). */
	class AArenaWeapon* EnsureNetWeapon(UClass* WeaponClass, const FString& UE2Class);
	/** That weapon if we have it, else null. */
	AArenaWeapon* FindNetWeapon(const UClass* WeaponClass, const FString& UE2Class) const;

	/** The server's copy of us stands so much higher (UU) on this floor: so do our eyes, and from there we leave it. */
	void StandAtServers(double HigherUU) { StandAt(HigherUU * ArenaUE2World::Scale); }

protected:
	virtual void PossessedBy(AController* NewController) override;
	bool bSettingNetCombo = false;
};

/**
 * Step 4 of Docs/UE2Net.md: playing on a UT2004 server. Created with the world layer (FUE2NetWorld) when our copy of
 * the server's map has loaded; gets the same connection events first.
 *
 *  - our pawn: the PlayerController's Pawn / ClientRestart -> AUE2NetLocalPawn possessed by the local player, and
 *    ServerAcknowledgePossession; the xPawn's owner-only values (Health, ShieldStrength, GroundSpeed ...) -> it
 *  - movement: every physics step is a saved move, sent as ServerMove / DualServerMove / ShortServerMove (UE2
 *    PlayerController.ReplicateMove / CallServerMove formats); ClientAdjustPosition / ShortClientAdjustPosition /
 *    VeryShortClientAdjustPosition / LongClientAdjustPosition reset the pawn and replay the newer saved moves
 *  - input: fire / alt fire (Weapon.ServerStartFire / ServerStopFire), weapon switching (Pawn.ServerChangedWeapon,
 *    Weapon.ClientWeaponSet), respawn (ServerReStartPlayer), use, suicide, team change, ready, chat (console
 *    commands typed by the player only), combos (xPlayer.ServerDoCombo)
 *  - spectating (no pawn): the free camera's position steers the server's spectator through ServerMove, so the
 *    server's relevancy follows our view
 */
class OPENUT2K4_API FUE2NetPlay
{
public:
	FUE2NetPlay(FUE2NetConnection& InConnection, UWorld* InWorld);
	~FUE2NetPlay();

	static FUE2NetPlay* Get();
	/** The server we play on (host:port, as joined). */
	FString GetServerAddress() const;
#if !UE_BUILD_SHIPPING
	/** A step of -UE2NetPlayScript now (test hook). */
	void RunScriptStep(const FString& Command) { Script.Insert({ 0.0, Command }, 0); }
#endif

	void ActorOpened(const FUE2NetActor& Actor);
	void ActorUpdated(const FUE2NetActor& Actor, const TArray<FString>& Changed);
	void ActorClosed(const FUE2NetActor& Actor);
	/** True when the call was handled here (movement corrections, possession, weapons ...). */
	bool FunctionCall(const FUE2NetActor& Actor, FUSFunction* Function, const TArray<TPair<FName, FUE2NetValue>>& Params);
	/** Net ticker (before the world ticks). */
	void Tick(float DeltaSeconds);

	/** Our own xPawn's channel: the world layer leaves it to us. */
	bool IsOwnPawnChannel(int32 Channel) const { return Channel != 0 && ((Channel == OwnPawnChannel && !DrivingChannel) || Channel == CorpseChannel); }
	int32 GetAcknowledgedPawnChannel() const { return DrivingChannel ? DrivingChannel : AckedPawnChannel; }
	/** The vehicle (or gunner's seat) we sit in, 0: none. */
	int32 GetVehicleChannel() const { return DrivingChannel; }
	/** Our own xPawn, on foot or in a vehicle. */
	int32 GetOwnPawnChannel() const { return OwnPawnChannel; }
	/** What we look through: our vehicle or seat, our pawn, or its body; 0: we have none (we spectate). */
	int32 GetViewChannel() const { return DrivingChannel ? DrivingChannel : OwnPawnChannel ? OwnPawnChannel : CorpseChannel; }
	/**
	 * state PlayerSpaceFlying: the seat is a fighter of Assault's, and flies on for DeltaSeconds. Look: how far (degrees) the player would turn his
	 * view meanwhile. False: he sits in nothing of the kind.
	 */
	bool Fly(float DeltaSeconds, const FRotator& Look);
	/** That is our own body, on foot or in a vehicle. */
	bool IsOwnBody(int32 Channel) const { return Channel != 0 && Channel == OwnPawnChannel; }
	/** True while we play (a pawn, dead or waiting to respawn) rather than spectate. */
	bool IsPlaying() const;
	/** What the player has asked for last: to watch, or to play. */
	bool bWantsToWatch = false;
	/** Joined as a spectator and has asked to play since then. */
	bool bAskedToPlay = false;
	/** A pawn was given to us at least once on this map. */
	bool HasSpawned() const { return Spawns > 0; }
	/** The prediction tick and the local controller's PlayerTick share one timeout transition. */
	void RequestShortTimeout();
	bool IsFireHeld(bool bAlt) const { return bButtonHeld[bAlt ? 1 : 0]; }
	/** Fire asked the server to start us (ServerReStartPlayer) since our last pawn: before the match begins that is our
	 *  ready signal (PlayerController.ServerReStartPlayer: bReadyToPlay while bWaitingToStartMatch). */
	bool HasRequestedRestart() const { return RestartsRequested > Spawns; }
	/**
	 * Without a pawn, the server keeps us spectating until something else spawns us: our PRI is out of lives (round
	 * games such as 3SPN / Freon put players who join mid-round there until the next round starts; LMS) or the
	 * server's controller is in its Spectating state. Fire then views the next player instead of asking to restart.
	 */
	bool IsWaitingForRound() const;
	/** Playing, but the server holds us as a spectator (our PlayerReplicationInfo's bOnlySpectator, e.g. a player
	 *  agreement not answered yet): Fire cannot spawn us. */
	bool IsHeldAsSpectator() const;

	enum class EInput : uint8 { Fire, AltFire, FireRelease, AltFireRelease, NextWeapon, PrevWeapon, Slot, Use, Suicide, ThrowWeapon, DropFlag, Horn, BasePath };
	/** PlayerController.FindGoodView: he looks down at what is left of him, or at the winner. Dead he cannot turn (nor start again) for the first second. */
	void LookDown(float HoldSeconds);
	/** PlayerController.bFrozen */
	bool IsViewHeld() const;
	/** Our pawn, or after we died on foot its body. */
	AArenaCharacter* GetOwnBody() const;
	/** He is dead and still looks at what is left of him, or of his vehicle. */
	bool IsLookingAtRemains() const;
	bool HasBody() const { return LocalPawn.IsValid(); }
	/** Input of the local player while on the server; true when handled (the local game must not act on it). */
	bool HandleInput(APlayerController* PC, EInput Input, int32 Value = 0);

	// console / script commands
	/** adminlogin, adminlogout, admin: for the server to judge. */
	void Admin(const TCHAR* Function, const FString& Line);
	/** ServerPause, SetPause: for the server to judge. */
	void Pause();
	void SetPause(bool bPause);
	/** ServerChatRestriction: ArenaChatBans */
	void RestrictChat(int32 PlayerId, uint8 Type);
	void Say(const FString& Text, bool bTeam);
	/** He begins to write, or is done (PlayerController.Typing): the server shows it to the others. */
	void SetTyping(bool bTyping);
	void ChangeTeam(int32 Team);
	void Ready();
	/** UTComp's NotReady (warmup); nothing on stock servers (3369 has no "not ready" call). */
	void NotReady();
	/** A mod's warmup line for the HUD ("Warmup: 2 of 4 ready ..."), else empty. */
	FString GetModStatusText() const;
	/** Actor channel of the weapon we have chosen (0: none): Pawn.PendingWeapon as long as the one before it goes down. */
	int32 GetCurrentWeaponChannel() const { return CurrentWeaponChannel; }
	/** That of Pawn.Weapon. */
	int32 GetWeaponInHands() const { return PutDown.bOn ? PutDown.Channel : CurrentWeaponChannel; }
	/** Its class on the server ("XWeapons.ShockRifle", a mod's); empty: none. */
	FString GetWeaponClass() const;
	void Suicide();
	void Use();
	void RequestRestart();
	/** xPlayer.ServerDoCombo(ComboClass). */
	void DoCombo(FUSClass* ComboClass);
	/** The server shows us a vehicle while we man one of its guns: it is destroyed, and we die with it (ONSWeaponPawn.Died). */
	bool LoseSeat(int32 VehicleChannel);
	/** The match (or only the round) is over: PlayerController's states GameEnded and RoundEnded. */
	void EndMatch(bool bRound);
	bool IsMatchOver() const { return bMatchOver; }
	/** The state our PlayerController is in on the server, as far as it said (ClientGotoState, LongClientAdjustPosition); none: that of our pawn. */
	FName GetServerState() const { return ServerState; }
	/** The server shows a place of the map: from so far behind it, and turned as it says or as we want. */
	void ShowPlace(const FVector& Place, const FRotator& Look, double Distance, bool bFixed, const FString& Camera);
	/** Our predicted pawn (null while dead, waiting or spectating). */
	AUE2NetLocalPawn* GetLocalPawn() const { return LocalPawn.Get(); }
	/** Where it is as the server counts it (Pawn.Location, UU). */
	FVector GetOwnPlace() const;
	/** The Redeemer's missile that we steer, and its channel. */
	const class AArenaGuidedWarhead* GetWarhead(int32& Channel) const;
	/** The first-person view model of our weapon of that channel (what client code of mods attaches to the gun goes there), else null. */
	class USceneComponent* GetScriptWeaponComponent(int32 WeaponChannel) const;

	/** "Health 100, ...": state line for logs and the spectator bar. */
	FString DescribeState() const;
	FString DescribeScore() const;


private:
	struct FMove
	{
		float TimeStamp = 0.f;
		float Delta = 0.f;
		/** Acceleration of the step (cm/s^2) and its input vector (for the replay). */
		FVector Accel = FVector::ZeroVector;
		FVector InputVector = FVector::ZeroVector;
		AArenaCharacter::FUE2StepInput In;
		FRotator View = FRotator::ZeroRotator;
		/** Location / velocity after the step (cm). */
		FVector EndLoc = FVector::ZeroVector;
		FVector EndVel = FVector::ZeroVector;
		/** UE2 bJumpStatus after this move (toggles with each jump press). */
		bool bJumpStatus = false;
		bool bSent = false;
		/** Walking at the end of the step. */
		bool bEndWalking = false;
		/** Floor slope class while walking (-1: flat or not walking) and the learned height difference sent for it (UU). */
		int32 SlopeBucket = -1;
		uint32 FloorKey = 0;
		float SlopeZ = 0.f;
		/** The floor at the end of the step (diagnostics). */
		TWeakObjectPtr<const UPrimitiveComponent> FloorComp;
		/** The mover we stand on at the end of the step and its location then (cm): the server's location on a lift is relative to it. */
		TWeakObjectPtr<const AActor> EndBase;
		FVector EndBaseLoc = FVector::ZeroVector;
		bool IsImportant() const { return In.bPressedJump || In.bDoubleJump || (In.DoubleClickMove != 0 && In.DoubleClickMove < 5); }
	};

	struct FWeaponInfo
	{
		int32 Channel = 0;
		FString ClassPath;
		UClass* Native = nullptr;
		int32 Group = 0;
		/** GroupOffset: its place within the group for the mouse wheel. */
		int32 Offset = 0;
		/** Its priority if the player has none for it (GetPriority). */
		float Priority = 0.f;
		int32 Ammo = 0;
		/** AmmoCharge[1]: only a gun whose modes use two kinds has some (the assault rifle's grenades). */
		int32 AltAmmo = 0;
		int32 AmmoChannel = 0;
		/** NextFireTime of its modes when it was put down. */
		float NextFire[2] = { 0.f, 0.f };
		/** What glows on it, and the world's time until which it does (Actor.OverlayMaterial, OverlayTimer). */
		FString Glow;
		double GlowEnd = 0.0;
	};

	/** Controller.RateWeapon: the greater the better; as the player has set it (Settings > Weapons). */
	static float GetPriority(const FWeaponInfo& Weapon);
	void PreActorTick(UWorld* InWorld, ELevelTick TickType, float DeltaSeconds);
	void PostActorTick(UWorld* InWorld, ELevelTick TickType, float DeltaSeconds);
	void RecordMove(float DeltaSeconds);
	void SendMoves(bool bForce);
	/** ReplicateMove: too little time has gone by since the last one was sent (PendingMove). */
	bool CanMoveWait(float TimeStamp) const;
	/** Bytes per second between us and the server, as both sides want it. */
	int32 GetNetSpeed() const;
	void SendSpectatorMove(float DeltaSeconds);
	// driving (UE2 PlayerController.PlayerDriving: ServerDrive, Vehicle.VehicleFire / VehicleCeaseFire)
	bool IsVehicleChannel(int32 Channel) const;
	void EnterVehicle(int32 Channel);
	/** Our pawn is in the vehicle we drive: out of sight and out of the way. */
	void SeatOwnPawn();
	/**
	 * Who starts in a vehicle, like the attackers of AS-MotherShip, is only told of the vehicle (ASGameInfo.PossessPawn): the body the server had made
	 * for him before is its driver.
	 */
	void TakeDriver();
	void ExitVehicle(bool bToFoot);
	void SendDrive();
	/** State PlayerTurreting: a gunner, or who sits in a turret of Assault, moves nothing but where he looks. */
	void SendTurretMove();
	void SendFlight();
	/** The fighter is seen where its script has it. */
	void ShowFlight();
	/** Controller.ClientSetLocation (Place in units) and ClientSetRotation (none): the server puts us somewhere, turned like that (UT2004 angles). */
	void PutUs(const FVector* Place, const FIntVector& Rotation);
	/** Level.TimeDilation of the server: how fast its game runs (GameInfo.SetGameSpeed: 1.1 x GameSpeed). */
public:
	void SetTimeDilation(float Dilation) const;
private:
	/**
	 * PlayerController.MaxResponseTime, in game seconds: a frame moves our pawn for this long at most, though the clock goes on by all of it. The
	 * server moves the pawn no further by one move either, and by itself while it hears nothing: after a longer frame its correction moves us on.
	 */
	float GetMoveLimit() const;
	/** The gun we fire in a vehicle turns towards what we look at: the server tells its driver nothing of that. */
	void AimOwnGun() const;
	/** The driver of an SPMA whose camera is out: he sees through it, and the keys that drive turn the gun and set how far it shoots (ONSArtillery.Tick, RawInput). */
	void AimMortar(float DeltaSeconds, float Forward, float Strafe);
	void EndMortar();
	/** Its driver changes how far it shoots (NextWeapon, PrevWeapon). False: no camera is out. */
	bool ChangeMortar(int32 Way);
	struct FMortar
	{
		TWeakObjectPtr<AActor> Eye;
		bool bDeployed = false;
		double Yaw = 0.0, SentYaw = 1000.0, SentAt = 0.0, NextMark = 0.0, NextWords = 0.0;
		float Power = 0.25f, SentPower = -1.f;
		FVector Mark = FVector::ZeroVector;
		bool bCanHit = false;
		/** The mark on the ground (ONSMortarTargetBeam), of UArenaScriptEffects. */
		int32 Shown = 0;
	};
	FMortar Mortar;
	void TickFireEffects();
public:
	/** The camera of the SPMA that we drive, while it is out. */
	const AActor* GetMortarCamera() const { return Mortar.Eye.Get(); }
	/** PlayerController.Mutate's server call (ServerMutate). */
	void Mutate(const FString& Text);
	/** PlayerController.BecomeSpectator, or BecomeActivePlayer for one who watches: the server says whether they may. */
	void SwitchSpectating();
	/** Watches: joined that way, or the server has made us a spectator. */
	bool IsWatching() const { return !IsPlaying() || IsHeldAsSpectator(); }
	/** Watches because the player wanted to. */
	bool HasChosenToWatch() const { return IsWatching() && bWantsToWatch; }
private:
	/** World time of the last stand-in fire-mode tick (Net/UE2NetScriptHUD: the mod's fire timing). */
	float LastStandInTick = 0.f;
	// guided Redeemer (UE2 PlayerController.PlayerRocketing: the RedeemerWarhead the server made our pawn)
	void StartWarhead(const FUE2NetActor& A);
	void EndWarhead();
	void SendRocketMove();
	/** NewNet weapons: the deferred start fire (sent when the weapon is ready, as UE2's ClientStartFire retries). */
	void TickStartFire();
	/** The button of that mode zooms with the weapon in the hand: the server hears nothing of it. */
	bool IsZoomButton(uint8 Mode) const;
	/** Channel of the server pawn / vehicle we show first along a ray (UU-scaled cm), before the world; 0 for none. */
	int32 TraceShownPawn(const FVector& Start, const FVector& Dir, float Range) const;
	void CallServerMove(const FMove* Pending, const FMove& Move, const FMove* Old);
	void ClientAdjust(const TArray<TPair<FName, FUE2NetValue>>& Params, bool bHasVelocity, bool bVeryShort);
	void ReplayMovesAfter(float TimeStamp);
	/** Report our true round trip to the server (timed from packet acks) as PlayerReplicationInfo.Ping. */
	void UpdatePing();

	void SetOwnPawnChannel(int32 Channel, const TCHAR* Why);
public:
	/** Where we are and look, as the server knows us (for a demo of this game) */
	void GetOwn(FUE2DemoRecorder::FOwn& Out) const;
private:
	void ApplyOwnName(const FUE2NetActor& PRI);
	void TrySpawnLocalPawn();
	/** What PlayerController.ClientRestart answers for the pawn that the server has given us. */
	void AcknowledgePawn(int32 Channel, bool bFirstPerson);
	void DestroyLocalPawn(bool bDied);
	void ApplyOwnPawn(const FUE2NetActor& A, const TArray<FString>* Changed);
	void ApplyWeapons();
	void SwitchToWeapon(int32 WeaponChannel);
	/** Controller.SwitchToBestWeapon: the best one that has ammo. */
	void SwitchToBestWeapon();
	/** What UT2004's class says about the gun in the hands; null for a mod's whose own code does it (Net/UE2NetScriptHUD). */
	const ArenaWeaponEffects::FRules* GetWeaponRules() const;
	/** Weapon.HasAmmo. */
	bool HasAmmo(const FWeaponInfo& Weapon) const;
	/** Its button is held in a mode that shoots when it is let go. */
	bool IsHeldForRelease() const;
	/** Weapon.PutDown: not as long as it is held for a release, nor in the first half of the reload after a shot. */
	bool CanPutDown() const;
	/** Takes the weapon that waits, and another one if this one has run dry. */
	void TickWeaponChange();
	void CycleWeapon(int32 Dir);
	void SelectGroup(int32 Group);

	int32 PCChannel() const;
	AArenaPlayerController* GetPC() const;
	bool Send(int32 Channel, const TCHAR* Function, const TArray<FUE2NetValue>& Params);
	int32 ViewInt(const FRotator& View) const;
	void TickScript(double Now);
	void LogSummary(bool bFinal = false);

	FUE2NetConnection* Connection = nullptr;
	TWeakObjectPtr<UWorld> World;
	FDelegateHandle PostTickHandle;
	FDelegateHandle PreTickHandle;
	TWeakObjectPtr<AUE2NetLocalPawn> LocalPawn;

	int32 OwnPawnChannel = 0;
	int32 OwnPRIChannel = 0;
	/** xPlayer.PlayerTick: whoever is known here for the first time has their demo begun (bAutoDemoRec). */
	bool bAutoDemoSeen = false;
	/** The vehicle (or gunner seat) we drive, 0 on foot. */
	int32 DrivingChannel = 0;
	/** The guided Redeemer warhead we fly (our pawn while it flies), 0 when none. */
	int32 WarheadChannel = 0;
	TWeakObjectPtr<class AArenaGuidedWarhead> NetWarhead;
	/** RocketServerMove moves the server has not answered yet (UU): replayed after its corrections. */
	struct FRocketMove
	{
		float TimeStamp = 0.f;
		float Delta = 0.f;
		FVector AccelUU = FVector::ZeroVector;
	};
	TArray<FRocketMove> RocketMoves;
	int32 RocketMovesSent = 0;
	int32 WarheadAdjustments = 0;
	/** Those of the fighter that the server has not answered yet; that of a gunner which waits for the next one. */
	TArray<FUE2NetScriptHUD::FSeatMove> SeatMoves;
	int32 SeatMovesSent = 0, SeatCorrections = 0;
	double SeatErrors = 0.0, WorstSeatError = 0.0;
	float LastDriveSend = -1.f;
	float NextDriveSend = 0.f;
	FVector4f LastDriveInput = FVector4f(0.f, 0.f, 0.f, 0.f);
	bool bDriveSkipped = false;
	int32 DriveUpdates = 0;
	int32 VehicleEntries = 0;
	int32 LadderEntries = 0;
	float DrivingTime = 0.f;
	int32 AckedPawnChannel = 0;
	/** The pawn channel whose bTearOff we saw (dead until the next pawn). */
	int32 DeadPawnChannel = 0;
	/** That one, if we show its body (Remains): we died on foot. */
	int32 CorpseChannel = 0;
	TWeakObjectPtr<AActor> Remains;
	FName ServerState;
	bool bReadySent = false;
	/** PlayerController.ServerShortTimeout sent (3369's PlayerTick: once the client has precached), and when our controller arrived. */
	bool bShortTimeoutSent = false;
	double ControllerArrivedTime = 0.0;

	// moves
	TArray<FMove> SavedMoves;
	bool bJumpStatus = false;
	float LastSendTime = -1.f;
	/** The server's ClientCapBandwidth (bytes per second, 0: none). */
	int32 ClientCap = 0;
	float LastAdjustTimeStamp = -1.f;
	/** PlayerController.ExactPing (s) from the adjustments' TimeStamps, sent every 4 s (ServerUpdatePing). */
	float ExactPing = 0.f;
	double LastPingUpdate = -100.0;
	float LastTimeStamp = 0.f;
	/** Spectating: where the server's spectator is (UE2 units), as far as we know (its corrections tell us). */
	FVector ServerSpecLoc = FVector::ZeroVector;
	bool bServerSpecKnown = false;
	/**
	 * How much higher (UU) the server's walking pawn rests above a floor than ours. UE2 keeps walking pawns
	 * MINFLOORDIST..MAXFLOORDIST (1.9..2.4) UU above the floor; on our converted level the measured gap is larger.
	 * Learned from the server's corrections while walking; ClientLoc and corrections are shifted by it.
	 */
	float ZOffset = 0.f;
	/** The offset of the floor our last move ended on (FMove::SlopeZ). */
	float SlopeNow = 0.f;
	/**
	 * On slopes and stairs our capsule rests at another height than the server's cylinder: a learned difference per
	 * floor steepness class (the floor normal's Z in steps of 0.02), from corrections that differ only in height.
	 */
	float SlopeOffsets[16] = {};
	int32 SlopeSamples[16] = {};
	TMap<uint32, float> FloorOffsets;
	TMap<uint32, int32> FloorSamples;
	void ClassifyFloor(FMove& M) const;
	int32 ZOffsetSamples = 0;

	// weapons (owner-only actors)
	TMap<int32, FWeaponInfo> Weapons;
	int32 CurrentWeaponChannel = 0;
	/** Pawn.PendingWeapon: the one that comes as soon as the gun in the hands can be put down. */
	int32 PendingWeaponChannel = 0;
	/** The gun that goes down (WS_PutDown). Until it is down another one can still be chosen to come after it; only then the server is told. */
	struct FPutDown
	{
		/** 0: the hands were empty. */
		int32 Channel = 0;
		float Until = 0.f;
		bool bOn = false;
		/** One of a mod that runs its own code: that finds out when it is down, and tells the server. */
		bool bByScript = false;
	};
	FPutDown PutDown;
	/**
	 * Weapons that came before their pawn was known (Weapon.ClientWeaponSet, state PendingClientWeaponSet): each asks again
	 * every 0.05 s, the last one given first (measured). So it is up at once, and a better one follows it.
	 */
	struct FWaitingWeapon
	{
		int32 Channel = 0;
		bool bPossiblySwitch = false;
		float Next = 0.f;
	};
	TArray<FWaitingWeapon> WaitingWeapons;
	void SetWeapon(int32 WeaponChannel, bool bPossiblySwitch);
	void TickWaitingWeapons();
	/**
	 * Killed in a vehicle (state Dead). The world layer has our body (it was seated); we go on looking at the vehicle, unless he fell out of that alone or
	 * is what it leaves behind. bSeatGone: it was our seat that left the world, and we with it, as far as the server told us.
	 */
	void DieInVehicle(int32 VehicleChannel, bool bSeatGone = false);
	/** Our pawn stays, but we are not in it any more (Freon freezes it, the match is over): it is shown as those of the others are. */
	void LetGoOfPawn();
	void SetServerState(FName State);
	/** The one in the hands goes down for so long, then this one comes. */
	void ShowWeaponChange(int32 WeaponChannel, float Seconds, bool bByScript);
	/** Pawn.ChangedWeapon: the old gun is down, ServerChangedWeapon. */
	void TellWeaponChange();
	/** What the code of mods' weapons does about the weapon in the hands: the end of a change that it carries out, its own choice. */
	void FollowScriptWeapons();
	/** The channels of our weapons as they follow one another in the pawn's inventory. */
	TArray<int32> GetInventoryOrder() const;
	/** The one in the hands has just run out of ammo (Weapon.CheckOutOfAmmo). */
	bool bRanDry = false;
	/** From when on the new weapon can shoot: the old one's PutDownTime and its own BringUpTime are over. */
	float WeaponReadyAt = 0.f;
	double LastSpawnRealTime = 0.0;
	bool bMatchOver = false;
	/** Since when our pawn looks unpossessed (Tick: let go of it after a moment). */
	double UnpossessedSince = 0.0;
	double NextIgnoreRefresh = 0.0;
	double LastRestartRequest = 0.0;
	/** The player's Fire and Alt-Fire (Controller.bFire, bAltFire). */
	bool bButtonHeld[2] = { false, false };
	/** The fire modes these buttons hold; in a vehicle the buttons themselves. */
	bool bFireHeld[2] = { false, false };
	/** The buttons of the chosen weapon are swapped: Fire is its second mode (MapButtons). */
	bool bButtonsSwapped = false;
	/** Weapon.ExchangeFireModes, as the player has set it for the chosen weapon. What is held goes along. */
	void MapButtons();
	void StartFireMode(uint8 Mode);
	void StopFireMode(uint8 Mode);
	/** No button is held any more. */
	void DropButtons();
	/** WeaponFire.NextFireTime. */
	float NextFireEffect[2] = { 0.f, 0.f };
public:
	/** How long this mode of the weapon in the hands has been held; negative: it isn't. */
	float GetHoldTime(uint8 Mode) const;
private:
	/** Weapon.ReadyToFire. */
	bool IsReadyToFire(uint8 Mode, float Now) const;
	/** Weapon.StartBerserk, CheckSuperBerserk: what the server says about it, looked up now and then. */
	void UpdateBerserk(AUE2NetLocalPawn& Pawn, bool bByScript, float Now);
	float NextBerserkLook = 0.f;
	/** The weapon whose hold effects TickFireEffects drives (AArenaWeapon::SetNetFireHeld). */
	TWeakObjectPtr<class AArenaWeapon> NetFireWeapon;
	/** A charge released by itself (the shield gun hit someone): no new charge until the button comes up. */
	bool bNetWaitRelease[2] = { false, false };
	float NextMeleeTest = 0.f;
	/** A held fire the server has not been told of yet: the weapon is not ready (UE2 retries ClientStartFire every frame). */
	bool bStartPending[2] = { false, false };
	TUniquePtr<class FUE2NetNewNet> NewNet;
	TUniquePtr<class FUE2VoiceClient> Voice;
	/** Client-side parts of server mods (Net/UE2NetModClient.h): hit sounds, ready-up, warmup. */
	TUniquePtr<class FUE2NetModClient> ModClient;
	bool bInActorOpen = false;

	// statistics
	int32 MovesSent = 0;
	int32 PacketsWithMoves = 0;
	int32 DualMoves = 0;
	int32 ShortMoves = 0;
	int32 Adjustments = 0;
	int32 Corrections = 0;
	int32 IgnoredAdjustments = 0;
	double SumCorrection = 0.0;
	float MaxCorrection = 0.f;
	int32 ReplayedMoves = 0;
	int32 SpectatorAdjustments = 0;
	int32 Deaths = 0;
	int32 Spawns = 0;
	int32 RestartsRequested = 0;
	int32 FireCommands = 0;
	int32 WeaponSwitches = 0;
	double StartTime = 0.0;
	double NextSummary = 0.0;
	/** Correction samples (time, error in UU, move flags) for the log. */
	int32 CorrectionLogBudget = 60;

	// -UE2NetPlayScript="<s>:<cmd>;..." (test hook)
	struct FScriptStep { double Time = 0.0; FString Cmd; };
	TArray<FScriptStep> Script;
	/** Scripted movement input: forward / right axes (-1..1) and a turn rate (degrees per second). */
	FVector2D ScriptMove = FVector2D::ZeroVector;
	float ScriptTurn = 0.f;
	/** A fighter's stick: aTurn, aLookUp and aUp. */
	FVector ScriptStick = FVector::ZeroVector;
	bool bScriptFire[2] = { false, false };
	/** Scripted route: way points (cm) walked in order, looping. */
	TArray<FVector> ScriptRoute;
	int32 ScriptRouteIndex = 0;
	FVector ScriptLastProgressLoc = FVector::ZeroVector;
	double ScriptLastProgressTime = 0.0;
	bool bScriptRoute = false;
	FString ScriptRouteKind;
	bool bRouteRequeued = false;
	int32 ScriptStuckCount = 0;
	bool ScriptRouteGoalStop = false;
	int32 ScriptVehicleChannel = 0;
	FVector ScriptGotoTarget = FVector::ZeroVector;
	double ScriptLastUseTime = 0.0;
	FVector RouteDirOverride = FVector::ZeroVector;
	double ScriptBackOffUntil = 0.0;
	FVector ScriptBackOffDir = FVector::ZeroVector;
	/** route=flag: 1 on the way to the enemy flag, 2 on the way home. */
	int32 ScriptFlagStage = 0;
	TArray<EArenaNavLinkType> ScriptRouteLinks;
	bool PlanFlagLeg(AUE2NetLocalPawn* Pawn, int32 Stage);
	bool bScriptCanChat = false;
	bool bScriptDoubleJump = false;
	bool bScriptHunt = false;
	/** hunt=tap: one press per shot (aimed at the moment of each shot) instead of holding fire. */
	bool bScriptHuntTap = false;
	double ScriptTapRelease = 0.0;
	/** -UE2NetNoNewNet (test hook): NewNet weapons get the stock ServerStartFire (no lag compensation), for A/B. */
	bool bNoNewNet = false;
	/** -UE2NetPlayProbe (local servers): ClientLoc is sent off by 500 UU so the server reports its state for every move. */
	bool bProbe = false;
	// special moves (jumps, double jumps, dodges) and the corrections in the second after one
	int32 NumJumps = 0;
	int32 NumDoubleJumps = 0;
	int32 NumDodges = 0;
	int32 CorrectionsAfterSpecial = 0;
	float LastSpecialTime = -100.f;
};

namespace ArenaNet
{
	/** Input of the local player (FUE2NetPlay::EInput as int) while playing on a UT2004 server. True when handled. */
	OPENUT2K4_API bool HandleNetPlayInput(APlayerController* PC, int32 Input, int32 Value = 0);
}
