#pragma once

#include "CoreMinimal.h"
#include "UObject/WeakObjectPtr.h"
#include "../ArenaScriptEffects.h"
#include "../ArenaZoom.h"

struct FUE2ObjectRef;
class AHUD;
class UCanvas;
class UWorld;
class FUE2NetConnection;
struct FUE2NetActor;
struct FUE2NetValue;
struct FUSClass;
struct FUSFunction;

/**
 * A modded UT2004 server's own HUD and scoreboard, drawn like the real client draws them: by the mod's client-side
 * UnrealScript, run by the script VM (Docs/UE2Net.md "Mod HUDs and scoreboards").
 *
 *  - Mirror: every replicated actor whose class the script runtime has (stock or downloaded) gets a script object of
 *    that class in a client-side script world, with the class defaults and the received properties on top (Role and
 *    RemoteRole swapped, object references resolved to the mirrored actors or to placeholders of textures, fonts and
 *    classes). The Level (NM_Client, TimeSeconds, GRI, GetLocalPlayerController), GRI.PRIArray, the PlayerController's
 *    GameReplicationInfo, Player (viewport) and ViewTarget are kept like UE2's client keeps them.
 *    The local controller and supported mod actors run client callbacks with a script execution budget.
 *  - The HUD: PlayerController.ClientSetHUD from the server is run on the mirrored controller, which spawns the HUD
 *    class and its scoreboard in the script world (their BeginPlay events, timers and Tick run there). Each frame the
 *    HUD's PostRender draws on a script Canvas through the Canvas natives (UScript/UScriptCanvas.h), whose backend is
 *    our UCanvas with UT2004's fonts and the content cache's textures. Textures, fonts and materials only mod packages
 *    have are converted on demand (UE2NetModContent).
 *  - Fallback: stock HUD classes stay drawn by our native HUD (ArenaHUDUT); a mod HUD or scoreboard that fails (script
 *    error, nothing drawn, too slow) falls back to ours for that element. Messages, the kill feed, chat and our
 *    notices are always ours. The downloaded AntiTCC script uses the Security actor path.
 *
 * Test hooks: -UE2ScriptHUD=0 (off) / all (stock HUD classes too); -UE2ScriptHUDLog (per-frame statistics every 5 s).
 */
class OPENUT2K4_API FUE2NetScriptHUD
{
public:
	FUE2NetScriptHUD(FUE2NetConnection& InConnection, UWorld* InWorld);
	~FUE2NetScriptHUD();

	void ActorOpened(const FUE2NetActor& Actor);
	void InitialBunchComplete(const FUE2NetActor& Actor);
	void ActorUpdated(const FUE2NetActor& Actor, const TArray<FString>& Changed);
	void ActorClosed(const FUE2NetActor& Actor);
	void FunctionCall(const FUE2NetActor& Actor, FUSFunction* Function, const TArray<TPair<FName, FUE2NetValue>>& Params);
	void Tick(float DeltaSeconds);

	struct FDrawResult
	{
		/** The server's HUD drew this frame (our player HUD, crosshair, spectator bar and score pass are left out). */
		bool bHud = false;
		/** The server's scoreboard drew this frame (ours is left out). */
		bool bScoreboard = false;
		/** The server's HUD shows the server's messages (its message lists are fed: FeedMessage). */
		bool bMessages = false;
	};
	/** Draws the script HUD / scoreboard on the HUD's canvas (AArenaHUD::DrawHUD). */
	FDrawResult Draw(AHUD* Hud, UCanvas* Canvas, bool bShowScores);

	bool HasStoppedAntiTCCSecurity() const;
	/** True if the local controller's script already sent the startup ready call. */
	bool HasSentStartupReady() const;
	FString Describe() const;
	/**
	 * A message the server sends our controller (ReceiveLocalizedMessage, ClientMessage, TeamMessage), given to the
	 * server's script HUD the way UE2's PlayerController does (LocalMessage.ClientReceive -> HUD.LocalizedMessage,
	 * HUD.Message): true when that HUD draws it (ours then only plays its sounds), false when ours shows it.
	 */
	bool FeedMessage(int32 Channel, const FString& Function, const TArray<TPair<FName, FUE2NetValue>>& Params);
	// ---- the local player's mod weapons run as script (Net/UE2NetScriptWeapon.h) ----
	enum class EWeaponCommand : uint8 { BringUp, PutDown, StartFire, StopFire };
	struct FScriptWeaponState
	{
		/** Weapon.AmmoAmount(0) / MaxAmmo(0). */
		int32 Ammo = 0;
		int32 MaxAmmo = 0;
		/** What the script last asked the weapon to play (Actor.PlayAnim / LoopAnim / StopAnimating). */
		FName Anim;
		float AnimRate = 1.f;
		bool bAnimLoop = false;
		bool bAnimStopped = false;
		uint32 AnimSerial = 0;
	};
	/** Test hook (development builds, -UE2ScriptVoting): xVoting's VotingReplicationInfo runs its client code in the
	 *  mirror too (its calls to the server dropped), so its script pages open with the server's data. */
	static bool IsScriptVotingTest();
	/** The weapon of Channel (ours) runs its own client code in the mirror. */
	bool IsScriptWeapon(int32 Channel) const;
	/** The number under which what that actor plays has its slots (ArenaSounds::FVoice); 0: it does not exist. */
	uint64 GetVoice(int32 Channel) const;
	/** Who changes the weapon: the code of the one that is in the hands, if that is one that runs its own here. */
	enum class EPutDown : uint8
	{
		/** It is one of ours (or none): the caller puts it down, then ScriptChangedWeapon. */
		Ours,
		/** It goes down. Its Timer calls Pawn.ChangedWeapon: ServerChangedWeapon, the next one's BringUp. */
		Its,
		/** Its PutDown says no. */
		Refused
	};
	/** UE2 Pawn.SwitchWeapon: Pawn.PendingWeapon, Pawn.Weapon.PutDown. OutSeconds (Its): until it is down. */
	EPutDown ScriptPutDown(int32 PawnChannel, int32 WeaponChannel, float& OutSeconds);
	bool IsScriptPuttingDown(int32 PawnChannel, float* OutSeconds = nullptr) const;
	/** Weapon.PutDown would let go of it at once: nothing is charged, and enough of the last shot's reload is over (MinReloadPct). */
	bool CanScriptPutDown(int32 Channel) const;
	/** Pawn.ChangedWeapon for a weapon that runs its own code, once ours before it is down. False: it does not (the caller tells the server). */
	bool ScriptChangedWeapon(int32 PawnChannel, int32 OldChannel, int32 NewChannel);
	/** Weapon.BringUpTime, PutDownTime of one that runs its own code. */
	bool GetScriptWeaponTimes(int32 Channel, float& BringUp, float& PutDown) const;
	/**
	 * The weapon that such code has chosen for our pawn by itself (Weapon.ClientWeaponSet, Controller.SwitchToBestWeapon when it has
	 * run dry), until ForgetScriptsChoice; 0: none. bWanted: one of ours is in the hands, which that code cannot put down.
	 */
	int32 GetScriptsChoice(int32 PawnChannel, bool& bWanted);
	void ForgetScriptsChoice();
	/** PlayerController's own ping on the client (PRI.Ping, a quarter of the ms; the server replicates it to the others
	 *  only): our PRI's mirror gets it, for the mods' scoreboards. */
	void SetOwnPing(uint8 Ping);
	/** Our fire pressed / released in the vehicle (or gunner's seat) of VehicleChannel: its gun's ClientStartFire / ClientStopFire. */
	void VehicleFire(int32 VehicleChannel, bool bStart, bool bAlt);
	/** Channel of the gun fired from there, 0: none (that we know). */
	int32 GetVehicleGun(int32 VehicleChannel) const;

	// ---- the vehicle (or gunner's seat) our player sits in: its own code says what he sees from there (Vehicle.SpecialCalcView, DrawHUD) ----
	struct FSeatView
	{
		FVector Location = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		/** From behind and above; else from inside, where some of it is not seen: its body, himself. */
		bool bBehind = true;
		bool bHidesBody = false;
		bool bHidesDriver = false;
		/** The field of view (as in a picture of 4:3) of what is drawn around him then. 0: there is no such thing. */
		float CabinFOV = 0.f;
	};
	/**
	 * Where he sees the world from. View: his controller's rotation, which the seat may limit (Pawn.LimitPitch) or turn (when he gets in, and
	 * where it goes along with the vehicle). Mount: what the cabin around him is mounted on. False: there is no code for it.
	 */
	bool GetSeatView(int32 VehicleChannel, FRotator& View, USceneComponent* Mount, FSeatView& Out);
	/** He has got out (ClientKDriverLeave). */
	void LeaveSeat();
	/** Where one sees it from who watches it from behind, or who has just been killed in it (Vehicle.SpectatorSpecialCalcView). View: where he looks. */
	bool GetWatchedView(int32 VehicleChannel, const FRotator& View, FVector& Location);
	/** Where an actor is that the server names, how it is turned, and how wide its class is (CollisionRadius; all as ours). */
	bool GetPlaceOf(const FUE2ObjectRef& Ref, FVector& Location, FRotator& Rotation, float& Radius);
	enum class ESeatKey : uint8 { Next, Prev, Slot };
	/** Keys that change weapons on foot: the camera's distance (Vehicle.NextWeapon, PrevWeapon), another seat (SwitchWeapon). */
	bool PressSeatKey(int32 VehicleChannel, ESeatKey Key, int32 Slot);
	struct FSeatStatus
	{
		/** The vehicle's, or that of the seat if it has its own (a stationary turret). */
		int32 Health = 0;
		float HealthMax = 0.f;
		/** What its charge bar shows, 0..1; below 0: it has none. */
		float Charge = -1.f;
		/** VehicleNameString. */
		FString Name;
	};
	bool GetSeatStatus(int32 VehicleChannel, FSeatStatus& Out) const;
	/** What it draws over the view (Pawn.DrawHUD): the reticle of a gun that points where he looks. */
	void DrawSeat(int32 VehicleChannel, AHUD* Hud, UCanvas* Canvas);
	/** Its own crosshair (Pawn.SpecialDrawCrosshair: the turrets of Assault). False: it has none, the usual one is drawn. */
	bool DrawSeatCrosshair(int32 VehicleChannel, AHUD* Hud, UCanvas* Canvas);
	/** It follows his view only as fast as it can turn (a turret of Assault), and tells the server where it points (TurretServerMove). */
	bool DoesSeatTurnItself(int32 VehicleChannel) const;
	/** Where the shots of a turret or fighter of Assault start (ASVehicle.GetFireStart), in cm. False: there is none. */
	bool GetFireStart(int32 VehicleChannel, FVector& Out) const;
	/** The link beam of the turret we sit in (on this channel): where its fire mode has let it end, and where it begins for who sits there and looks out (bInside). */
	bool GetOwnBeam(int32 BeamChannel, FVector& Start, FVector& End, bool& bInside) const;
	/** Weapon.BringUp / PutDown, ClientStartFire / ClientStopFire(Mode) of the script weapon. */
	void ScriptWeaponCommand(int32 Channel, EWeaponCommand Command, uint8 Mode);
	bool GetScriptWeaponState(int32 Channel, FScriptWeaponState& Out) const;
	/**
	 * The ammo a mod weapon's own code reports for the HUD (Weapon.GetAmmoCount, GetHUDAmmoText overridden by the mod:
	 * Ballistic Weapons' magazine and reserve). False when the weapon's class does not override them.
	 */
	bool GetModWeaponAmmo(int32 Channel, int32& OutCur, int32& OutMax, FString& OutText) const;
	/** The weapon's animation ended: its AnimEnd(0). */
	void ScriptWeaponAnimEnd(int32 Channel);
	/**
	 * A mod weapon our stand-in plays (it has a stock relative): its fire modes' client code runs alongside ours so the fire
	 * timing follows it (ModeTick each frame with bIsFiring as held; ModeDoFire for each shot ours plays). The current
	 * FireRate of mode Mode afterwards, or a negative value.
	 */
	void TickStandInWeapon(int32 Channel, bool bHeld0, bool bHeld1, float DeltaSeconds);
	void StandInFired(int32 Channel, uint8 Mode);
	float GetScriptFireRate(int32 Channel, uint8 Mode) const;
	/**
	 * What the weapon in our player's hands draws over the view, if a mod's class has a Weapon.RenderOverlays of its own: that one draws on
	 * the HUD's canvas with the mod's own converted textures and fonts, as UE2's client does it in every picture, whether the player zooms or
	 * not (a scope, its readouts, a target lock ...; it plays the sounds of the zoom, too). The gun itself is always ours.
	 */
	EArenaOptics DrawWeaponOverlay(AHUD* Hud, UCanvas* Canvas);

	// ---- the zoom: the server's class of player controller does it (ArenaZoom.h) ----
	enum class EZoom : uint8 { Press, Release, End, Frame, Set };
	/**
	 * What happens to the zoom of our player's view. Press, Release: its button. The script of the weapon gets it if that runs here
	 * (Weapon.ClientStartFire, ClientStopFire), or that of the seat whose alternate fire zooms (HasZoom), else the controller itself
	 * (ToggleZoom, StopZoom). End: EndZoom. Frame: AdjustView after so many seconds of game time (Value). Set: the controller gets the
	 * values of Zoom. In all other cases Zoom gets the controller's, whatever its code or a mod's interaction has made of them.
	 * False: that code doesn't run here.
	 */
	bool RunZoom(EZoom What, float Value, FArenaZoom& Zoom);
	/** The alternate fire of that vehicle or seat zooms (Onslaught.ONSHoverTank, ONSTankSecondaryTurretPawn ...): the server hears nothing of it. */
	bool HasZoom(int32 VehicleChannel) const;
	/** The mouse wheel for the server's interactions (IK_STORM_V4b.ZoomInteraction). True: one of them takes it. */
	bool TurnWheel(bool bUp);
	/** A console command for the mod's code: an exec function of our controller, pawn or weapon in the mirror (BW's
	 *  reload / weapon special binds ...). True when one ran. bModOnly: only exec functions a mod's class declares
	 *  (console commands we do not know: UTComp's "mymenu"). */
	bool ConsoleExec(const FString& Command, bool bModOnly = false);

	// ---- mods' menus: their GUI2K4 / XInterface pages run as script (UScript/UScriptGUI.h) ----
	/** A mod menu is open (it takes the mouse and keys: Net/UE2NetModMenus). */
	bool IsMenuOpen() const;
	/** Class of the top mod menu ("" when none). */
	FString GetMenuName() const;
	/** Draws the open mod menus over everything (AArenaHUD::DrawHUD). True when one is open. */
	bool DrawMenus(AHUD* Hud, UCanvas* Canvas);
	/** UE2 EInputKey / EInputAction into the menus; a typed character; the mouse in canvas pixels. */
	bool MenuKey(uint8 Key, uint8 Action, float Delta = 0.f);
	bool MenuType(uint8 Key, const FString& Unicode);
	/**
	 * Deliver the player's genuine bound Fire/AltFire key into the UE2 viewport's interaction chain on a
	 * real press (bPressed) or release, so key-watching interactions (e.g. a server's input monitor) see
	 * the actual input exactly as a native client's viewport would. Call only on a true fire command.
	 */
	void DispatchFireKey(bool bAlt, bool bPressed);
	void MenuMouse(float X, float Y);
	void CloseMenus();
	/** GUIController.OpenMenu (test hook / console). */
	bool OpenMenu(const FString& MenuClass);
	/** Test hooks: the top menu's component tree; a click on one of its components (object name or caption). */
	FString DumpMenus() const;
	/** Debugging: a property of our controller's mirror as text ("Obj.Prop" follows one object reference). */
	FString DescribePCProperty(const FString& Path) const;
	bool ClickMenu(const FString& NameOrCaption);
	/** The console command a mod bound to a key ("F5" -> "MyMenu"), or "". */
	FString GetModBind(const FString& KeyName) const;
	/** Binds a key to a mod's console command (kept in our per-user ini; empty Command removes it). */
	void SetModBind(const FString& KeyName, const FString& Command);

	/** The mirrored actor of Channel runs client code that shows an attachment of that class ("Pkg.Class"). */
	bool HasClientAttachment(int32 Channel, const FString& ClassPath) const;
	/** A mod's weapon attachment runs its own ThirdPersonEffects: what flashes with its shots comes from there. */
	bool ShowsShots(int32 Channel) const;
	/** Actors of that class (a mod's, and all guns of vehicles) run their own client code here: what they show and spawn is shown from here. */
	bool RunsClass(const FUSClass* Class) const;
	/** Of those, the ones that are drawn as their script has them, and not by actors of ours (the turrets of Assault). */
	bool DrawsClass(const FUSClass* Class) const;
	/** That projectile of the server's flies and looks as its own code has it (Fly). */
	bool IsFlown(const FUE2NetActor& Projectile) const;
	/** The same of a pickup that somebody has just let drop. */
	bool DrawsPickup(const FUE2NetActor& Pickup) const;
	/**
	 * Something happens to a projectile that Native shows and flies (UArenaScriptEffects::RunProjectile). False: it isn't one whose
	 * code runs here.
	 */
	bool RunProjectile(const AActor& Native, const UArenaScriptEffects::FActor& Now, UArenaScriptEffects::EHappens What, const FVector& Normal,
		const AActor* Other, UArenaScriptEffects::FAfter& After);
	/** How a projectile flies whose own code steers it (cm). */
	struct FFlight
	{
		FVector Location = FVector::ZeroVector, Velocity = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		uint8 Physics = 0;
		bool bBounces = false;
		/** What it can meet (bCollideWorld, bCollideActors), and half the size of its box. */
		bool bMeetsLevel = true, bMeetsActors = true;
		FVector Extent = FVector::ZeroVector;
	};
	/**
	 * Where such a projectile is after so many seconds if nothing is in its way, which Native, the actor that stands for it, finds out.
	 * False: its code doesn't run, so Native has to know how it flies.
	 */
	bool Fly(const AActor& Native, float DeltaSeconds, FFlight& Out);
	/** Native flies the projectile of that channel on, which the server is about to close (bNetTemporary). */
	void LetFly(int32 Channel, AActor& Native);

	/** The instance of the current connection (game thread), or null. */
	static FUE2NetScriptHUD* Get();

private:
	struct FImpl;
	TUniquePtr<FImpl> Impl;
};
