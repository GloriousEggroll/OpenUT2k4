#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "ArenaTypes.h"
#include "ArenaGameMode.generated.h"

class AArenaCharacter;
class AArenaPlayerState;
class AArenaGameState;
class AArenaLevelBuilder;
class AArenaNavGraph;
class AArenaFlag;
class AArenaWeapon;
class AArenaBotController;
class UArenaGameRules;

/**
 * The one game mode class of the arena. The mode-specific behaviour lives in a UArenaGameRules object
 * created in InitGame from ?Mode=<ModeId> (see ArenaGameRules.h and Docs/GameModes.md).
 * URL options:
 *   ?Mode=<ModeId> ?Layout=<id> ?Bots=N ?Skill=0..7 ?Goal=N ?Time=<minutes> ?Instagib=1 ?Team=0|1
 * The arena geometry is generated at runtime by AArenaLevelBuilder on /Game/Maps/Arena; imported maps
 * (/Game/Imported/Maps/<Map> with Content/ImportedData/<Map>.json) keep their own geometry and only get
 * our gameplay actors (AArenaLevelBuilder::BuildImported).
 */
UCLASS()
class OPENUT2K4_API AArenaGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AArenaGameMode();

	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	virtual void InitGameState() override;
	virtual void StartPlay() override;
	virtual void PostLogin(APlayerController* NewPlayer) override;
	/** Reads the player's ?Character= login option (UT2004 URL option) into the player state. */
	virtual FString InitNewPlayer(APlayerController* NewPlayerController, const FUniqueNetIdRepl& UniqueId, const FString& Options, const FString& Portal = TEXT("")) override;
	virtual void Logout(AController* Exiting) override;
	virtual AActor* ChoosePlayerStart_Implementation(AController* Player) override;
	virtual bool ShouldSpawnAtStartSpot(AController* Player) override { return false; }
	virtual UClass* GetDefaultPawnClassForController_Implementation(AController* InController) override;
	/** Spawns (or respawns) a controller's pawn. Ignored after the match ended. */
	virtual void RestartPlayer(AController* NewPlayer) override;
	virtual void Tick(float DeltaSeconds) override;

	// ---- queries ----
	/** The active rules (never null after InitGame). */
	UArenaGameRules* GetRules() const { return Rules; }
	/** Registered id of the active mode ("DM", "CTF", ...). */
	FString GetModeId() const;
	/** Legacy enum of the active mode (compatibility only; use GetModeId / GetRules). */
	EArenaGameType GetGameType() const;
	bool IsTeamGame() const;
	bool IsInstagib() const { return bInstagib; }
	/** UE2 DeathMatch.bAllowTrans (?Translocator=0|1, default the rules' GetDefaultTranslocator): the translocator is in
	 *  the default inventory. */
	bool AllowsTranslocator() const { return bAllowTrans; }
	bool IsPlaying() const;
	bool AreOnSameTeam(const AController* A, const AController* B) const;
	AArenaLevelBuilder* GetLevelBuilder() const { return LevelBuilder; }
	/** Bot navigation graph (built in StartPlay; null before). */
	AArenaNavGraph* GetNavGraph() const { return NavGraph; }
	AArenaGameState* GetArenaGameState() const;
	int32 GetBotSkill() const { return BotSkill; }
	/** Nobody else can join: the game is not hosted (LevelInfo.NetMode is NM_Standalone). */
	static bool IsAlone(const UWorld* World);
	int32 GetNumBots() const { return NumBots; }
	int32 GetGoalScore() const { return GoalScore; }
	int32 GetTimeLimitMinutes() const { return TimeLimitMinutes; }
	const FString& GetLayoutId() const { return LayoutId; }
	/** The URL options of this match (without the leading '?'). */
	const FString& GetMatchOptions() const { return MatchOptions; }
	/** Changes an option that the next map gets, too (empty: takes it out). */
	void SetMatchOption(const TCHAR* Key, const FString& Value);
	/** GameInfo.SetGameSpeed: LevelInfo.TimeDilation of a game at its usual speed. */
	static constexpr float GameSpeed = 1.1f;
	/** ASGameInfo.SceneAbort: Fire ends the opening film. */
	void SkipIntro();
	/** GameInfo.BecomeSpectator, AllowBecomeActivePlayer: the player at this computer goes to watch, or comes back to play. False: not now. */
	bool SetWatching(class AArenaPlayerController& Player, bool bWatches);
	bool IsIntroOn() const { return bIntro; }
	const TArray<TObjectPtr<AController>>& GetBots() const { return Bots; }
	/** Current round (1-based). */
	int32 GetRound() const;

	/** Starting inventory for a newly spawned character (defaults, then UArenaGameRules::ModifyDefaultInventory). */
	void GetDefaultInventory(AController* Controller, TArray<TSubclassOf<AArenaWeapon>>& OutWeapons) const;

	// ---- events ----
	/** Called by AArenaCharacter on death. Killer may be null or == Victim (suicide). */
	void Killed(AController* Killer, AController* Victim, AArenaCharacter* VictimPawn, const FString& WeaponName, bool bHeadshot);
	/** Respawn request (fire pressed when dead, or bot timer). */
	void RequestRespawn(AController* Controller);
	/** TeamGame.ScoreKill's bLastSecondSave: an enemy has killed the carrier within 1000 units of the place where he would have scored. */
	bool IsLastSecondSave(const AController* Carrier, const AController* Killer, const FVector& Goal) const;
	/** Damage scaling hook (forwards to the rules). Returns final damage. */
	float ModifyDamage(float Damage, AController* Instigator, AArenaCharacter* Victim) const;
	/** Use key / bot use request (forwards to the rules). */
	bool PlayerUse(AController* Controller);

	/** CTF hooks from AArenaFlag (forwarded to UArenaRules_CTF when active) */
	void FlagTaken(AArenaFlag* Flag, AController* By, bool bFromBase);
	/** Killer: who has killed the carrier, if that is why. */
	void FlagDropped(AArenaFlag* Flag, AController* By, const AController* Killer);
	void FlagReturned(AArenaFlag* Flag, AController* By);
	void FlagCaptured(AArenaFlag* Flag, AController* By);

	// ---- API for game rules ----
	/** End the match: phase Ended, winner text / team / player; what follows comes by itself later on (Continue). */
	void EndMatch(const FString& Winner, int32 WinTeam, APlayerState* WinPlayer);
	/** Ask the rules whether the match (or round) is over. Call after anything that changes scores. */
	void CheckEndConditions();
	/** Add to a team's score (0 / 1). The result never goes below 0. By: whose doing it is. */
	void AddTeamScore(int32 Team, int32 Delta, const AController* By = nullptr);
	/** Who has scored for a team in this very moment, else null. */
	const APlayerState* GetScorer() const;
	void SetTeamScore(int32 Team, int32 Score);
	/** Default kill scoring (frags, suicides, team kills, team score if KillsAddTeamScore). */
	void ScoreKillDefault(AController* Killer, AController* Victim, bool bHeadshot);
	/** Broadcast a centre-screen message to all human players. */
	void BroadcastCenterMessage(const FString& Text, const FLinearColor& Color, float Duration = 3.f, FName Sound = NAME_None);
	/** Centre-screen message for one team's human players. */
	void BroadcastTeamMessage(int32 Team, const FString& Text, const FLinearColor& Color, float Duration = 3.f, FName Sound = NAME_None);
	/** Centre-screen message for one controller (ignored for bots). */
	void SendCenterMessage(AController* To, const FString& Text, const FLinearColor& Color, float Duration = 3.f);
	/** A sound of ours that goes with such words: silent while UT2004's scripts tell what happens (ArenaMessages.h). */
	void PlayOwnSound(FName Sound) const;
	/** Move a controller to a team (0 / 1, or ArenaTeam::None) and recolour its pawn. */
	void SetPlayerTeam(AController* Controller, int32 Team);
	/** Side (0 = red base, 1 = blue base) a team currently plays on; differs from Team after a side swap. */
	int32 GetTeamSide(int32 Team) const;
	/**
	 * Add a bot. Index: which of ?BotNames= it is (single player); else the character of that name, or one that UT2004's rosters would choose.
	 * PreferredTeam -1 = balance. Returns the new bot (already spawned).
	 */
	AArenaBotController* AddBot(int32 Index, int32 PreferredTeam = -1, const FString& Character = FString());
	/** DeathMatch.KillBot */
	bool RemoveBot(AController& Bot);
	/** xTeamRoster.GetRandomPlayer: a character that hasn't been here in this match, by how often its record wants to be chosen (BotUse). */
	FString ChooseBotName();
	/** UnrealTeamInfo.Roster of both teams: they stay in there when a bot leaves. */
	TSet<FString> BotRoster;
	/** Respawn timer: may respawn after DelaySeconds (bots, and humans after the forced delay, respawn automatically). */
	void ScheduleRespawn(AController* Controller, float DelaySeconds);
	/** Drop a pending respawn (e.g. eliminated players). */
	void CancelRespawn(AController* Controller);
	/** Destroy the controller's pawn (if any) without scoring it; carried objects are dropped. */
	void RemovePawn(AController* Controller);
	/**
	 * End the current round: phase RoundOver for IntermissionSeconds, then all pawns are removed,
	 * UArenaGameRules::ShouldSwapSides / OnRoundReset run, everyone respawns and a 3 s countdown starts the next round.
	 */
	void EndRound(int32 WinTeam, const FString& Message, float IntermissionSeconds = 6.f);
	/** Shows everyone the end of the game or of a round. */
	void ShowEnd(const struct FArenaEndView& View) const;
	/** The intermission lasts so much longer from now on. */
	void SetIntermission(float Seconds);
	/** Start the next round now (normally called automatically after EndRound's intermission). */
	void StartNextRound();
	/** The match is over, and a player doesn't want to wait any longer (GameEnded.Fire). */
	void Continue();
	/** Replicated mode status lines (drawn by the default UArenaGameRules::DrawHUD). */
	void SetModeStatusLines(const TArray<FString>& Lines);

	/** Return everyone to the main menu. */
	void ReturnToMenu();
	/**
	 * GameInfo.SetPause: it may who plays alone; in a hosted game an administrator, if the host allows that (bAdminCanPause), or the host.
	 * False: they may not.
	 */
	bool PauseGame(AController& Who, bool bPause);
	/** Restart the same match with the same options. */
	void RestartMatch();
	/** "Overtime!" */
	void TellOvertime() const;

protected:
	void BalanceTeam(AArenaPlayerState* PS, int32 PreferredTeam);
	void StartMatch();
	void CheckTimeLimit();
	void TickAutomation(float Now);
	/** Create Rules for ModeId and call InitRules. */
	void CreateRules(const FString& ModeId, const FString& Options);

	UPROPERTY() TObjectPtr<UArenaGameRules> Rules;
	FString LayoutId;
	FString MatchOptions;
	int32 NumBots = 5;
	/** Set by InitGame when this level cannot host the match (cooked map level to open instead, or the menu). */
	FString PendingTravelLevel;
	FString PendingTravelOptions;
	int32 BotSkill = 3;
	int32 GoalScore = 25;
	int32 TimeLimitMinutes = 15;
	bool bInstagib = false;
	bool bAllowTrans = false;
	int32 PreferredHumanTeam = 0;
	float PhaseTimer = 0.f;
	float SecondAccum = 0.f;
	bool bFirstBlood = false;
	/** What the players have been told of the countdown, so that each second is told once; the seconds of the match that they have been told of. */
	int32 CountTold = -1;
	int32 SecondsPlayed = 0;
	int32 SecondsEnded = 0;

	/** DeathMatch.PlayStartupMessage: "3", "2", "1", "The match has begun!", "Overtime!" (UnrealGame.StartupMessage's switches). */
	void TellStart(int32 Stage) const;
	/** UnrealGame.CTFMessage: 0 captured, 1 returned by him, 2 dropped, 3 returned by itself, 4 picked up, 6 taken from its base. */
	void TellFlag(const AArenaFlag& Flag, const AController* By, int32 Switch) const;
	/** "<name> entered the game." */
	void TellJoined(const AController* Player) const;
	/** DeathMatch.Killed, what it does in every game: sprees, multi kills and first blood, and the adrenaline for them. */
	void CountKill(AController* Killer, AController* Victim, const AArenaCharacter* VictimPawn);
	/** DamageType.ScoreKill: words for the killer about his way of killing. */
	void PraiseKill(const AController& Killer, AArenaPlayerState& Info, const AArenaCharacter& VictimPawn, bool bSuicide) const;
	float EndTime = 0.f;
	float RoundOverEndTime = 0.f;
	bool bMatchStarted = false;
	/** ASGameInfo.SPIntroCinematic: the map's opening film is on; the match waits for its end. */
	bool bIntro = false;
	/** ?FilmFirst=1: it has been shown, and there is nothing more to come here. */
	bool bFilmOver = false;
	void StartIntro();
	void TickIntro();
	void AddBots();

	UPROPERTY() TObjectPtr<AArenaLevelBuilder> LevelBuilder;
	UPROPERTY() TObjectPtr<AArenaNavGraph> NavGraph;
	UPROPERTY() TArray<TObjectPtr<AController>> Bots;

	/** Controllers waiting to respawn and from when on they may; bots do so then. */
	TMap<TWeakObjectPtr<AController>, float> RespawnTimes;
	/** Players needn't ask for it either. */
	bool bForceRespawn = false;
	/** See GetScorer. */
	TWeakObjectPtr<const APlayerState> LastScorer;
	float LastScoreTime = -1.f;
	/** The game or a round is over: everything stands still, and that is shown to each player. */
	void FreezeAll();
	void ShowEnd(int32 WinTeam, const APlayerState* WinPlayer) const;
	/** So long after the end what follows comes when a player presses Fire, and by itself (game seconds). */
	float GetEndWait(bool bByItself) const;
	void GoOn();
};
