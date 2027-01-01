#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerState.h"
#include "ArenaPlayerState.generated.h"

UCLASS()
class OPENUT2K4_API AArenaPlayerState : public APlayerState
{
	GENERATED_BODY()

public:
	UPROPERTY(Replicated, BlueprintReadOnly) int32 Team = -1;
	/** On another server: the server's bAdmin (in our own games ArenaAdmin knows) */
	bool bNetAdmin = false;
	UPROPERTY(Replicated, BlueprintReadOnly) int32 Kills = 0;
	UPROPERTY(Replicated, BlueprintReadOnly) int32 Deaths = 0;
	UPROPERTY(Replicated, BlueprintReadOnly) int32 Suicides = 0;
	UPROPERTY(Replicated, BlueprintReadOnly) int32 Captures = 0;
	UPROPERTY(Replicated, BlueprintReadOnly) int32 Returns = 0;
	/** Kills since last death (killing spree tracking) */
	UPROPERTY(Replicated, BlueprintReadOnly) int32 Spree = 0;
	/** Bot skill 0..7, -1 for humans */
	UPROPERTY(Replicated, BlueprintReadOnly) float BotSkill = -1.f;

	// ---- generic mode fields (meaning defined by the active game rules) ----
	/** Remaining lives (lives-based modes); -1 = unlimited / unused. */
	UPROPERTY(Replicated, BlueprintReadOnly) int32 Lives = -1;
	/** Out of the match / round (e.g. no lives left). */
	UPROPERTY(Replicated, BlueprintReadOnly) bool bEliminated = false;
	/** Objective counter (goals scored, points controlled, objectives completed, nodes built ...). */
	UPROPERTY(Replicated, BlueprintReadOnly) int32 ObjectiveScore = 0;
	/** Mode-defined role bits (e.g. mutant / bottom feeder). */
	UPROPERTY(Replicated, BlueprintReadOnly) int32 ModeFlags = 0;
	/** The player's character (a .upl DefaultName, UT2004's ?Character= login option); empty = a model from the pool. */
	UPROPERTY(Replicated, BlueprintReadOnly) FString CharacterName;

	/** UT2004's TeamID: the place in the team, from which the call sign follows (0: ALPHA). People start to look for a free one at 0, bots at 1. */
	int32 TeamSlot = 0;
	void SetTeam(int32 InTeam);

	/** The record of who counts as a player (Controller.bIsPlayer). An Invasion's monster doesn't: its record only gives it a name. */
	static AArenaPlayerState* OfPlayer(const AController* Controller);

	/** UnrealPlayer.MultiKillLevel + 1: kills of enemies less than four seconds apart (people only, as there). */
	float LastKillTime = -100.f;
	int32 MultiKillCount = 0;
	/** TeamPlayerReplicationInfo.MultiKills and Spree, all kinds together: how many they have had. */
	int32 NumMultiKills = 0;
	int32 NumSprees = 0;
	/** xPlayerReplicationInfo's headcount, flakcount, combocount and ranovercount: the announcer praises the 15th (10th). */
	int32 HeadShots = 0;
	int32 FlakKills = 0;
	int32 ComboKills = 0;
	int32 RunOver = 0;
	/** (ASPlayerReplicationInfo.DestroyedVehicles, DisabledFinalObjective) Important vehicles destroyed, rounds of Assault won by the last objective: the trophies of its scoreboard. */
	int32 VehiclesDestroyed = 0;
	int32 LastObjectives = 0;
	/** ASPlayerReplicationInfo.bTeleportToSpawnArea and TeleportTime: the round's clock when they were offered the new spawn area; -1: they were not. */
	int32 TeleportClock = INDEX_NONE;
	/** UnrealPlayer.LastTauntAnimTime, Controller.OldMessageTime (the time of the world). */
	float LastTauntTime = -100.f;
	float LastVoiceTime = -100.f;
	/** The voice they have chosen (UT2004's ?Voice= login option, "XGame.MercMaleVoice"); empty: that of the character. */
	FString VoiceName;
	/** The adrenaline of one who is dead: it is the player's, not the figure's (Controller.Adrenaline). */
	float KeptAdrenaline = 0.f;

	void AddScore(float Delta) { SetScore(GetScore() + Delta); }

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void Reset() override;
};
