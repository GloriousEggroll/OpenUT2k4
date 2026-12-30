#pragma once

#include "CoreMinimal.h"
#include "ArenaGameRules.h"
#include "ArenaINV_Monster.h"
#include "ArenaRules_INV.generated.h"

class AArenaINV_Monster;
class AArenaINV_MonsterController;
class AArenaINV_WaveState;

/**
 * Invasion: every human and bot is on one side against waves of monsters (AArenaINV_Monster), by the rules of UT2004's SkaarjPack.Invasion.
 * - A wave (ArenaINV::GetWave) goes on for some time, 90 seconds and more, in which there are always as many monsters as it may have. It is
 *   over when that time is, at least twice as many have come and none of them is left. Goal = number of waves (16).
 * - Between them are fourteen seconds: ammunition is refilled in the first, and in the second who has fallen comes back.
 * - One life per wave: the fallen watch those who still live. If the whole team is down, the invasion wins.
 * - A monster is worth what its class says (ScoringValue), to who kills it and to the team; who dies loses ten points.
 * - How well they fight is up to the game's difficulty and the wave; they are never tougher, nor do they hit harder, for any other reason.
 *   Those of different kinds fight each other when they get hit.
 * - They appear at the map's navigation points, best at one behind the back of a player who isn't far (RatePlayerStart).
 *
 * URL options: ?WaveDelay=<seconds between waves> (default 14, as in UT2004), ?StartWave=<first wave> (default 1).
 */
UCLASS()
class OPENUT2K4_API UArenaRules_INV : public UArenaGameRules
{
	GENERATED_BODY()

public:
	// ---- identity ----
	virtual bool IsTeamGame() const override { return false; }
	virtual int32 GetDefaultGoalScore() const override { return 16; }
	virtual int32 GetDefaultNumBots() const override { return 3; }
	virtual int32 GetDefaultTimeLimit() const override { return 0; }
	virtual FString GetGoalLabel() const override { return TEXT("Waves"); }
	virtual void GetGoalRange(int32& OutMin, int32& OutMax, int32& OutStep) const override { OutMin = 1; OutMax = 40; OutStep = 1; }
	virtual FString GetGoalText(int32 Goal) const override;
	virtual FString GetFallbackModeId() const override { return TEXT("DM"); }
	/** An open outdoor arena gives the monster waves room (any DM-capable map works). */
	virtual FString GetDefaultLayout() const override { return TEXT("Imported:DM-Antalus"); }

	// ---- lifecycle ----
	virtual void InitRules(AArenaGameMode* InGameMode, const FString& Options) override;
	virtual bool OnLevelBuilt(AArenaLevelBuilder* Builder) override;
	virtual void InitGameState(AArenaGameState* GS) override;
	virtual void GetNavHints(TArray<FVector>& OutPoints) const override;
	virtual void OnStartPlay() override;
	virtual void OnMatchStart() override;
	virtual void OnMatchEnd(const FString& WinnerText, int32 WinningTeam, APlayerState* WinningPlayer) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void OnPlayerJoined(AController* Controller) override;

	// ---- spawning ----
	virtual AActor* ChoosePlayerStart(AController* Player, const TArray<APlayerStart*>& Candidates) override;
	virtual bool CanRespawn(AController* Controller) const override;
	virtual bool ForcesRespawn() const override { return true; }
	virtual const AActor* GetEndFocus(int32 WinTeam, const APlayerState* WinPlayer) const override { return nullptr; }
	virtual bool CanPickUp(AArenaCharacter* Character, AArenaPickup* Pickup) const override;

	// ---- combat ----
	virtual float ModifyDamage(float Damage, AController* Instigator, AArenaCharacter* Victim) const override;
	virtual bool AreOnSameTeam(const AController* A, const AController* B) const override;
	virtual bool ScoreKill(AController* Killer, AController* Victim, bool bHeadshot) override;
	virtual void OnKilled(AController* Killer, AController* Victim, AArenaCharacter* VictimPawn, const FString& WeaponName, bool bHeadshot) override;
	virtual void CheckEndConditions() override;
	virtual void OnTimeLimitReached() override;
	/** All of them, if they have survived every wave. */
	virtual bool HasWon(const AArenaPlayerState& Player) const override;
	virtual void AnnounceEnd() const override;

	// ---- bots ----
	virtual bool GetBotObjective(AArenaBotController* Bot, FArenaBotObjective& OutGoal) override;
	virtual float GetBotEnemyWeight(AArenaBotController* Bot, AArenaCharacter* Candidate) const override;

	// ---- HUD ----
	virtual bool DrawScoreInfo(AArenaHUD* HUD, UCanvas* Canvas) override;
	virtual void DrawHUD(AArenaHUD* HUD, UCanvas* Canvas) override;
	virtual FString GetScoreboardExtra(const AArenaPlayerState* Player) const override;
	virtual FString GetScoreboardHeaderExtra(const AArenaGameState* GS) const override;
	virtual FString GetDeadScreenMessage(const AArenaPlayerState* Player) const override;

	static bool IsMonsterController(const AController* C);

	/** Actor.PlayerCanSeeMe: one of the people has it before his eyes. */
	bool IsSeen(const AArenaCharacter& Its) const;
	/** It turns up at another place, as a new one would. */
	bool PutElsewhere(AArenaINV_Monster& Its);

protected:
	/** A navigation point of the map: its middle, and how high that is above its feet (CollisionHeight), in cm. */
	struct FSpot
	{
		FVector Place = FVector::ZeroVector;
		float Yaw = 0.f, Height = 86.f;
	};
	enum class EWavePhase : uint8 { PreMatch, Countdown, Active, Done };

	/** GameInfo.Timer: every second of the real clock. */
	void OnSecond();
	void StartWave(int32 NewWave);
	void FinishWave();
	/** Invasion.AddMonster: one of this wave's appears. */
	void AddMonster();
	bool SpawnMonster(EArenaINVMonsterType Type, const FSpot& At);
	/** GameInfo.FindPlayerStart with Invasion.RatePlayerStart. */
	const FSpot* FindSpot() const;
	/** Where the middle of what it moves with is there. False: it doesn't fit. */
	bool FitsAt(EArenaINVMonsterType Type, const FSpot& At, FVector& OutPlace) const;
	void GatherSpawnCandidates();
	void RespawnFallenPlayers();
	/** Invasion.ReplenishWeapons, for all of them. */
	void RefillAmmo() const;
	void RecallStragglers(float Now);
	void UpdateWaveState();
	/** Controllers of the human side (humans and bots), with player states. */
	void GetTeamControllers(TArray<AController*>& Out) const;
	int32 CountAlivePlayers(int32* OutTotal = nullptr) const;
	/** GameInfo.NumPlayers. */
	int32 CountPeople() const;
	/** GameInfo.GameDifficulty; it rises with every wave after the last one. */
	float GetDifficulty() const;
	int32 GetNumWaves() const;

	EWavePhase Phase = EWavePhase::PreMatch;
	int32 Wave = 0;
	ArenaINV::FWave Current;
	/** When the next OnSecond is due. */
	double NextSecond = 0.0;
	/** Seconds of the real clock between two waves. */
	int32 WaveDelay = 14;
	/** WaveCountDown: one more than the seconds until the next wave. */
	int32 SecondsLeft = 0;
	bool bFallenBack = true, bRefilled = true, bNextWaveBoss = false;
	/** ?StartWave=N (testing / practice): first wave played. */
	int32 StartWaveOption = 1;
	/** WaveEndTime, NextMonsterTime. */
	double WaveEnd = 0.0, NextSpawnTime = 0.0;
	double LastKillTime = 0.0, WaveStartTime = 0.0;
	/** WaveMonsters: so many of this wave's have come; MaxMonsters. */
	int32 WaveTotal = 0;
	int32 MaxAlive = 12;
	/** AdjustedDifficulty: the skill of who comes now; what was added to the game's difficulty. */
	float WaveSkill = 0.f, ExtraDifficulty = 0.f;
	TArray<TWeakObjectPtr<AArenaINV_Monster>> Monsters;
	int32 MonsterSerial = 0;
	int32 TotalKills = 0;

	TArray<FSpot> Spots;
	/** The floor below them: the bots' network of ways goes there. */
	TArray<FVector> SpawnFloors;
	bool bCandidatesGathered = false;

	UPROPERTY() TObjectPtr<AArenaINV_WaveState> WaveState;
};
