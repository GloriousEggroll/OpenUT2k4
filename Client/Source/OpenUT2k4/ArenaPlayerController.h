#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "ArenaTypes.h"
#include "ArenaLocalMessages.h"
#include "ArenaZoom.h"
#include "ArenaPlayerController.generated.h"

class AArenaCharacter;
class UInputAction;
class UInputMappingContext;
struct FInputActionValue;

/** One line in the kill feed. */
USTRUCT()
struct FArenaKillMessage
{
	GENERATED_BODY()
	UPROPERTY() FString Killer;
	UPROPERTY() FString Victim;
	UPROPERTY() FString Weapon;
	UPROPERTY() FLinearColor KillerColor = FLinearColor::White;
	UPROPERTY() FLinearColor VictimColor = FLinearColor::White;
	UPROPERTY() bool bHeadshot = false;
	/** The UT2004 console kill line (ArenaLocalMessages::GetDeathString), drawn in the console message area. */
	UPROPERTY() FString ConsoleText;
	/** Colour of the console line (alpha 0: the kill line green). */
	UPROPERTY() FColor ConsoleColor = FColor(0, 0, 0, 0);
	float Time = 0.f;
};

/** Big centre-of-screen message ("Killing Spree!", "Red flag taken" ...). */
USTRUCT()
struct FArenaCenterMessage
{
	GENERATED_BODY()
	UPROPERTY() FString Text;
	UPROPERTY() FLinearColor Color = FLinearColor::White;
	float Time = 0.f;
	float Duration = 3.f;
	/** UT2004 local message (AddLocalMessage): its class, switch and font size; None for our own centre messages. */
	EArenaLocalMessage Kind = EArenaLocalMessage::None;
	int32 Switch = 0;
	int32 FontSize = 0;
	/** A message class we have no kind for (a UT2004 server's ONS / mod messages): its own style and class name. */
	bool bCustomStyle = false;
	ArenaLocalMessages::FStyle CustomStyle = {};
	FName CustomClass;
	const ArenaLocalMessages::FStyle& GetStyle() const { return bCustomStyle ? CustomStyle : ArenaLocalMessages::GetStyle(Kind); }
};

/**
 * In-game player controller. Builds Enhanced Input actions at runtime (no input assets),
 * forwards input to AArenaCharacter, holds HUD message queues, pause menu state.
 *
 * Functions in the "API" section are called by other systems and must keep their signatures.
 */
UCLASS()
class OPENUT2K4_API AArenaPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AArenaPlayerController();

	// ---------------- API ----------------
	/**
	 * While above 0 the message adders below keep their messages to themselves: a UT2004 server's own script HUD shows
	 * them (Net/UE2NetScriptHUD.h feeds its message lists), our HUD only when that HUD falls back. The same goes for
	 * our own games, where UT2004's HUD gets its messages from ArenaMessages.h.
	 */
	static int32 MessageDisplayHold;
	bool IsQuiet() const;
	void AddKillMessage(APlayerState* Killer, APlayerState* Victim, const FString& WeaponName, bool bHeadshot);
	/** A kill by a killer with no player state (an automatic turret): named killer, ready-made console line. */
	void AddNamedKillMessage(const FString& KillerName, APlayerState* Victim, const FString& WeaponName, const FString& ConsoleText);
	/** A line in the console message area (UT2004 HUD.AddTextMessage: chat, server messages, kill lines from a server). */
	void AddConsoleLine(const FString& Text, const FColor& Color);
	/** A line of the client's own for its player (a recording, the microphone), on whichever HUD there is. */
	void TellPlayer(const FString& Text);
	void AddCenterMessage(const FString& Text, const FLinearColor& Color, float Duration = 3.f);
	/** What our client itself has to say: always shown. */
	void AddNotice(const FString& Text, const FLinearColor& Color, float Duration = 3.f);
	/**
	 * A UT2004 local message (ArenaLocalMessages.h): text, colour, font size, lifetime and uniqueness as the stock
	 * message class has them. Name1 / Name2 are the class's RelatedPRI_1 / RelatedPRI_2 (may be null).
	 */
	void AddLocalMessage(EArenaLocalMessage Kind, int32 Switch = 0, const APlayerState* Name1 = nullptr, const APlayerState* Name2 = nullptr);
	/**
	 * A local message of a class without a kind of ours (Net/UE2NetWorld.h: a UT2004 server's ONS / mod message
	 * classes): its text and the class's own style (DrawColor, FontSize, PosX / PosY, Lifetime ...). A bIsUnique
	 * style replaces the message of the same ClassName.
	 */
	void AddCustomLocalMessage(const FString& Text, const ArenaLocalMessages::FStyle& Style, int32 FontSize, FName ClassName);
	/** UnrealGame.StartupMessage (ClientReceive): the line of that stage, the beeps of the countdown, "Play!", the fanfare of the overtime. */
	void ReceiveStartupMessage(int32 Stage);
	/** Our shot hit an enemy (hit sound + crosshair marker). */
	void NotifyHitEnemy(float Damage, bool bHeadshot);
	/** We took damage from a direction (damage indicator). */
	void NotifyTookDamage(const FVector& FromLocation, float Damage);
	/** Short pickup message at bottom of screen. */
	void NotifyPickup(const FString& ItemName);
	/** Called when our pawn died. */
	void NotifyDied(APlayerState* Killer, const FString& WeaponName);

	const TArray<FArenaKillMessage>& GetKillMessages() const { return KillMessages; }
	const TArray<FArenaCenterMessage>& GetCenterMessages() const { return CenterMessages; }
	/** UT2004 local messages, oldest first (HudBase.LocalMessages). */
	const TArray<FArenaCenterMessage>& GetLocalMessages() const { return LocalMessages; }
	FString GetPickupMessage(float& OutAge) const;
	float GetLastHitEnemyTime() const { return LastHitEnemyTime; }
	bool WasLastHitHeadshot() const { return bLastHitHeadshot; }
	/** Damage indicators: world source locations with timestamps */
	struct FDamageIndicator { FVector From; float Time; float Damage; };
	const TArray<FDamageIndicator>& GetDamageIndicators() const { return DamageIndicators; }
	/** Whether our own HUD shows the scoreboard: that, and after the match. */
	bool IsScoreboardVisible() const;
	/** HUD.bShowScoreBoard: the key's doing (HUD.ShowScores), or that of an own game's state Dead. */
	bool ShowsScores() const { return bShowScores; }
	void SetShowScores(bool bShow) { bShowScores = bShow; }

	// ---- what one sees without a body (states Dead, GameEnded and RoundEnded) ----
	/** PlayerController.bBehindView in our own games: one's own pawn is seen from behind, too. */
	bool IsBehindView() const { return bBehindView; }
	/** PlayerReplicationInfo.bOnlySpectator in a game of our own. */
	bool OnlyWatches() const;
	/** PlayerController.ServerViewSelf: on from here with a camera of one's own. */
	void LookFreely();
	/** FindGoodView: down from above, the way that one looked; one can turn only after so many seconds (bFrozen). */
	void LookDown(float HoldSeconds);
	bool IsViewHeld() const;
	/** Own games: one's own death. */
	void SeeDeath(AArenaCharacter& Body);
	/**
	 * Own games: one has died in that vehicle of UT2004's class, of which this is left. LookAt, Above: what the camera looks at, in its frame and above
	 * that; From: how far away it was (0: at once as far as it will be). Look: where to, otherwise down.
	 */
	void SeeWreck(const AActor& Its, const FString& Class, const FVector& LookAt, const FVector& Above, double From, const FRotator* Look = nullptr);
	/** Own games: one is out of the game, and looks at somebody else from now on (from behind), whatever body that one has. */
	void Watch(APlayerState& Other);
	/** Own games: a match or a round is over, and that is what is shown (null: what one sees already). */
	void SeeEnd(const AActor* Focus);
	/** The same through a camera of the map (FArenaMapCamera). */
	void SeeEnd(const FString& Camera);
	/** A place of the map from so far behind it (0: from there). Fixed: just the way that Look says. Camera: the map's camera that it is, if it is one. */
	void ShowPlace(const FVector& Place, const FRotator& Look, double Distance, bool bFixed, const FString& Camera = FString());
	bool IsPauseMenuOpen() const { return bPauseMenuOpen; }
	int32 GetPauseMenuSelection() const { return PauseMenuSelection; }
	// ---- the angle of the view and its zoom (ArenaZoom.h) ----
	const FArenaZoom& GetZoom() const { return Zoom; }
	/** A weapon's button for the zoom goes down and up again, the weapon goes (ToggleZoomWithMax, StopZoom, EndZoom). */
	void PressZoom(float Most = FArenaZoom::Usual);
	void ReleaseZoom();
	void EndZoom();
	/** The weapon has a way of its own to zoom (Onslaught.ONSAVRiLAltFire): the angle that the view shall have now, 0: the player's. */
	void SetZoomFOV(float FOV);
	/** How black the view is since a zoom began or ended (HudCDeathmatch.ZoomFadeOut), 0 to 1. */
	float GetZoomFade() const;
	/** The angle of the view for a camera with the default AspectRatio of 16:9 (vehicles) in the current viewport (ArenaDisplay::GetCameraFOV). */
	float GetCameraFOV() const;
	/** The angle that the view shall have: the player's own or that of the zoom, in UT2004's terms (horizontal degrees at 4:3). */
	float GetDesiredFOV43() const { return Zoom.DesiredFOV; }

	// ---- pause menu helpers (used by AArenaHUD for mouse support) ----
	const TArray<FString>& GetPauseMenuItems() const;
	void SetPauseMenuSelection(int32 Index);
	void ClickPauseItem(int32 Index);
	void SetPauseMenuOpen(bool bOpen);

	// ---- pause menu settings sub-page ----
	bool IsPauseSettingsOpen() const { return bPauseMenuOpen && bPauseSettingsOpen; }
	int32 GetPauseSettingsSelection() const { return PauseSettingsSelection; }
	/** Row ids of the settings sub-page: adjustable setting ids followed by "Back". */
	static const TArray<FName>& GetPauseSettingsRows();
	void SetPauseSettingsSelection(int32 Row);
	/** Mouse click on a settings row: Dir -1 / +1 changes the value (Back row returns to the pause list). */
	void ClickPauseSetting(int32 Row, int32 Dir);
	/** True if we have no living pawn (dead / waiting to respawn). */
	bool IsPawnDead() const;
	/** SceneManager.SceneStarted, SceneEnded: a filmed scene of the map shows itself to them, and their pawn waits for its end. */
	void BeginScene(class AArenaSceneManager& Scene);
	void EndScene();
	class AArenaSceneManager* GetScene() const;
	/** Their pawn, or the one that waits. */
	APawn* GetPawnOrOld() const { return OldPawn.IsValid() ? OldPawn.Get() : GetPawn().Get(); }
	TWeakObjectPtr<APawn> OldPawn;

	// ---- chat (ArenaChat.h): PlayerController.Say / TeamSay, Console.Talk / TeamTalk ----
	UFUNCTION(Exec)
	void Say(const FString& Msg);
	/** Console: plays a demo of UT2004, by its name (Net/UE2Demo.h). */
	UFUNCTION(Exec) void DemoPlay(const FString& Name);
	/** "demoplay", "demorec" and "stopdemo" are UT2004's here, not those of the engine. */
	virtual FString ConsoleCommand(const FString& Command, bool bWriteToLog = true) override;
	/** The command "pause" (PlayerController.ServerPause): in a game of one's own, or as an administrator if the server allows it. */
	virtual void Pause() override;
	/** PlayerController.ClientFlash: the picture takes on a colour (1000: full) that goes away by itself. Scale: how much of the picture is left. */
	void ClientFlash(float Scale, const FVector& Fog);
	/** What covers the picture, under the HUD (A 0: nothing). */
	FLinearColor GetFlash() const;
	UFUNCTION(Exec) void AdminLogin(const FString& NameAndPassword);
	UFUNCTION(Exec) void AdminLogout();
	UFUNCTION(Exec) void Admin(const FString& Command);
	/** "AdminLogin", "AdminLogout" or "Admin" as typed: on a server of others it is asked, in our own game ArenaAdmin does it. False: another word. */
	bool RunAdmin(const FString& Word, const FString& Line);
	UFUNCTION(Exec)
	void TeamSay(const FString& Msg);
	UFUNCTION(Exec)
	void Talk();
	UFUNCTION(Exec)
	void TeamTalk();
	/** The keys of voice chat ("Speak Team|Button bVoiceTalk|OnRelease SpeakLast"). Channel: null for the one that is spoken on. */
	void StartVoice(const TCHAR* Channel);
	void StopVoice();
	/** "Speak Team", "Join <name> <password>", "SpeakLast" ... False: it is none of voice chat's commands. */
	bool RunVoiceCommand(const FString& Command);
	/** A channel left and spoken on again when the key is let go; how many of the keys are down. */
	bool bVoiceBack = false;
	int32 VoiceKeys = 0;

	virtual void SetupInputComponent() override;
	virtual void PlayerTick(float DeltaTime) override;
	virtual void UpdateRotation(float DeltaTime) override;
	using APlayerController::InputKey;
	virtual bool InputKey(const FInputKeyEventArgs& Params) override;
	/** Console commands we do not know go to a UT2004 server mod's exec functions (UTComp's "mymenu"): Net/UE2NetModMenus.h. */
	virtual bool ProcessConsoleExec(const TCHAR* Cmd, FOutputDevice& Ar, UObject* Executor) override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	/** Refreshes the local Enhanced Input context after a binding edit. */
	void RefreshKeyboardBindings();
	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnUnPossess() override;

protected:
	void CreateInputActions();
	void ConfigureInputMappings();
	// input handlers
	void OnMove(const FInputActionValue& Value);
	virtual bool IsLookInputIgnored() const override; // (nobody turns in the second after he has died on a server)
	void OnLook(const FInputActionValue& Value);
	void OnJumpPressed();
	void OnJumpReleased();
	void OnFirePressed();
	void OnFireReleased();
	void OnAltFirePressed();
	void OnAltFireReleased();
	void OnTapForward();
	void OnTapBack();
	void OnTapLeft();
	void OnTapRight();
	void OnNextWeapon();
	void OnPrevWeapon();
	void OnSlot(int32 Slot);
	/** UT2004 "SwitchWeapon 10" (Q): the translocator; pressed again while held: its beacon camera (TransLauncher.Reselect). */
	void OnTranslocatorKey();
	void OnScoreboardPressed();
	void OnScoreboardReleased();
	void OnPausePressed();
	void OnMenuUp();
	void OnMenuDown();
	void OnMenuAccept();
	void OnSpeechMenu();
	/** The key that the speech menu has taken last. */
	FKey SpeechMenuHeld;
	void OnThrowWeapon();
	void OnDropFlag();
	void OnHorn();
	/** UnrealPlayer.BasePath */
	void OnBasePath(int32 TeamNum);
	void OnSuicide();
	void OnUse();
	void OnCrouchPressed();
	void OnCrouchReleased();
	void OnWalkPressed();
	void OnWalkReleased();
	void OnDodgePressed();
	void ActivatePauseItem(int32 Index);
	void OnMenuLeft();
	void OnMenuRight();
	void OnSensitivityDown();
	void OnSensitivityUp();
	void ChangePauseSetting(int32 Row, int32 Dir);
	void OpenPauseSettings(bool bOpen);
	void AdjustSensitivityHotkey(int32 Dir);
	void OnGamepadLook(const FInputActionValue& Value);
	/** True if pawn input should be ignored (pause menu open / match over). */
	bool IsPawnInputBlocked() const;
	/** Fire, for one who is dead: he wants to live again. */
	bool AskToGoOn();
	class AArenaCharacter* GetArenaCharacter() const;
	void AddMappingContextToSubsystem();
	void ExpireMessages();

	FArenaZoom Zoom;
	/** The player's setting as Zoom has it. */
	float OwnFOV = 90.f;
	/** The next view has its angle at once. */
	bool bSnapView = true;
	double ZoomFadeStart = -100.0;
	void TickZoom(float DeltaTime);
	/** HudCDeathmatch.FadeZoom */
	void FadeZoom();

	UPROPERTY() TObjectPtr<UInputMappingContext> MappingContext;
	UPROPERTY() TMap<FName, TObjectPtr<UInputAction>> Actions;

	TArray<FArenaKillMessage> KillMessages;
	TArray<FArenaCenterMessage> CenterMessages;
	TArray<FArenaCenterMessage> LocalMessages;
	/** Match start: the countdown second / phase last seen (UT2004 StartupMessage stages are shown client side). */
	int32 LastCountdownSeen = -1;
	EArenaMatchPhase LastPhaseSeen = EArenaMatchPhase::Countdown;
	bool bPhaseSeen = false;
	void UpdateStartupMessages();
	/** Non-shipping test hook -AutoLocalMessages=<sec>: a kill and a death of this player at that world time. */
	void TickTestMessages();
	int32 TestMessageStep = 0;
	TArray<FDamageIndicator> DamageIndicators;
	FString PickupMessage;
	float PickupMessageTime = -100.f;
	float LastHitEnemyTime = -100.f;
	bool bLastHitHeadshot = false;
	bool bShowScores = false;
	bool bBehindView = false;
	/** The view is held until then (seconds of the world); 0: one is alive. */
	float ViewHeldUntil = 0.f;
	/** Own games' state Dead: when the scoreboard shows by itself, or when to look again whether the body lies still. */
	float ScoresDue = 0.f;
	bool bLiesStill = false;
	/** Where the one that is seen was last (Controller.Location of one who has died): that is seen when nothing is left of the body. */
	FVector LastPlace = FVector::ZeroVector;
	TWeakObjectPtr<APlayerState> Watched;
	void TickDeath();
	void BeginEnd();
	/** The turn that the view gets with one's death (xPlayer.PawnDied): Place, Yaw and Speed of the pawn. */
	void TurnAway(const FVector& Place, double Yaw, double Speed);
	UPROPERTY(Transient) TObjectPtr<class AArenaPlaceView> PlaceView;
	/** When the scoreboard's key was pressed (real seconds). */
	double ScoresPressedAt = 0.0;
	/** PlayerController.FlashScale, FlashFog. */
	float FlashScale = 1.f;
	FVector FlashFog = FVector::ZeroVector;
	void TickFlash(float DeltaTime);
	bool bPauseMenuOpen = false;
	int32 PauseMenuSelection = 0;
	bool bPauseSettingsOpen = false;
	int32 PauseSettingsSelection = 0;
};
