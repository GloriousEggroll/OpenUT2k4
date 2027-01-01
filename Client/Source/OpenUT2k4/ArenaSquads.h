#pragma once

#include "CoreMinimal.h"
#include "ArenaBotController.h"
#include "Subsystems/WorldSubsystem.h"
#include "ArenaSquads.generated.h"

class AArenaCharacter;
class AController;
class UArenaGameRules;

/** SquadAI.CurrentOrders. Human: a player leads it. */
enum class EArenaSquadOrders : uint8 { Attack, Defend, Freelance, Human };

/** What a team looks for an objective for (TeamAI.GetPriorityAttackObjectiveFor and its like). */
enum class EArenaSquadPick : uint8 { Attack, Defense, Freelance };

/** What a mode's objective is to the teams (GameObjective). */
struct FArenaSquadGoal
{
	TWeakObjectPtr<AActor> Actor;
	/** DefenderTeamIndex; 255: nobody's. */
	int32 Defender = 255;
	int32 Priority = 0;
	/** bActive, and not bDisabled. */
	bool bActive = true;
	bool bOptional = false;
};

/** A squad of bots (UnrealGame.SquadAI): who belongs to it, who leads it, what it is after and whom it fights. */
struct FArenaSquad
{
	static constexpr int32 MaxEnemies = 8;

	int32 Id = 0;
	int32 Team = 0;
	TWeakObjectPtr<AController> Leader;
	/** The latest first, as SquadAI.SquadMembers. */
	TArray<TWeakObjectPtr<AArenaBotController>> Bots;
	TWeakObjectPtr<AActor> Goal;
	bool bFreelance = false;
	bool bFreelanceAttack = false;
	bool bFreelanceDefend = false;
	/** ONSSquadAI.bDefendingSquad */
	bool bDefending = false;
	TWeakObjectPtr<AArenaCharacter> Enemies[MaxEnemies];
	/** AlternatePath: the AssaultPath that it goes by to its goal, and the chain of them that it follows. */
	int32 Path = INDEX_NONE;
	FName PathTag;
	/** bFinalStretch: those who need no such way any more. */
	TSet<TWeakObjectPtr<AArenaBotController>> Finals;

	bool IsLedByPlayer() const;
};

/**
 * How the bots of a team work together in UT2004 (UnrealGame.TeamAI and SquadAI with those of the modes, whose scripts this follows):
 * each bot gets orders when it joins, and by them a squad. A squad has an objective and a leader, goes to its objective by one of the
 * ways that the map offers for that (AssaultPath), and its bots share the enemies that they know of. Every five seconds the team looks
 * whether those without a fixed task should attack or defend. The modes say what their objectives are (UArenaGameRules::GetSquadGoals)
 * and which one to take (PickSquadGoal). Only where the game is run; with teams only.
 */
UCLASS()
class OPENUT2K4_API UArenaSquads : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	using EOrder = EArenaBotOrder;

	static UArenaSquads* Get(const UObject* WorldContext);
	/** Weapon.AIRating: how good a weapon is, 0 .. 1. */
	static float GetAIRating(const class AArenaWeapon* Weapon);

	/** The squad of a bot: it joins one if it has none yet. Null without teams. */
	FArenaSquad* Of(AArenaBotController& Bot);
	/** The squad of a bot or the one that a player leads, null without one. */
	const FArenaSquad* Find(const AController* Its) const;
	const TArray<TUniquePtr<FArenaSquad>>& GetSquads() const { return Squads; }
	EArenaSquadOrders GetOrders(const FArenaSquad& Squad) const;
	FArenaSquad* GetFreelance(int32 Team) const;
	FArenaSquad* GetDefenders(int32 Team, const AActor* Goal) const;
	int32 CountDefenders(int32 Team, const AActor* Goal) const;
	/** TeamAI.SetOrders: a player tells it what to do. */
	void SetOrders(AArenaBotController& Bot, EOrder Order, AController* Giver);
	/** SquadAI.SetLeader, for those who lead while they carry something. Nobody takes the lead from a player. */
	void Lead(AController& Its);
	void SetGoal(FArenaSquad& Squad, AActor* Goal);
	/** TeamAI.FindNewObjectiveFor */
	void FindNewGoal(FArenaSquad& Squad);
	/** What a bot should look after: the objective of its squad, and if a player leads that, one that it has come near (OverrideFollowPlayer). */
	AActor* GetGoalOf(AArenaBotController& Bot);
	/** Whom it stays with (TellBotToFollow): a player who leads its squad, or its leader if they have no objective. Null: nobody. */
	AController* GetLeaderToFollow(AArenaBotController& Bot);
	/** Everybody gets new orders (a new round, other sides). */
	void Reset();

	/** SquadAI.CloseToLeader, for bots that follow somebody. */
	bool IsCloseToLeader(const AArenaBotController& Bot, const AController& Leader) const;
	/** GameObjective.BotNearObjective */
	bool IsNear(const AArenaBotController& Bot, const AActor& Goal) const;

	/** SquadAI.SetAlternatePath: another way to the goal, for all of them. */
	void PickPath(FArenaSquad& Squad, bool bForAll);
	/** SquadAI.FindPathToObjective: the place that the bot has to go by on its way to the squad's goal. False: none, or not any more. */
	bool GetWay(AArenaBotController& Bot, FVector& OutPlace);
	/** CTFSquadAI.EnemyFlagTakenBy: the way home with a flag. False: straight on. OutTag: of GetPreviousPath. */
	bool PickReturnPath(AArenaBotController& Bot, const FVector& ObjectivePlace, int32& OutPath, FName& OutTag, FVector& OutPlace) const;
	bool GetPreviousPath(AArenaBotController& Bot, int32& InOutPath, FName Tag, FVector& OutPlace) const;
	/** The bot starts anew. */
	void Restarted(AArenaBotController& Bot);

	/** SquadAI.AddEnemy, RemoveEnemy. */
	void AddEnemy(FArenaSquad& Squad, AArenaCharacter* Its);
	void RemoveEnemy(FArenaSquad& Squad, const AArenaCharacter* Its);
	/** SquadAI.FindNewEnemyFor: whom that bot should fight. Visible: those that it sees now. */
	/**
	 * SquadAI.AssessThreat of a player or an automatic turret, to a bot on foot or in something. Current: whom it fights now (it changes only for a
	 * greater threat).
	 */
	float AssessThreat(const AArenaBotController& Bot, APawn& Its, bool bVisible, const AActor* Current) const;
	AArenaCharacter* ChooseEnemy(FArenaSquad& Squad, AArenaBotController& Bot, const TArray<AArenaCharacter*>& Visible);
	/** SquadAI.LostEnemy: whom it fights after it has lost sight of its enemy. */
	AArenaCharacter* LoseEnemy(FArenaSquad& Squad, AArenaBotController& Bot);
	/** TeamAI.CriticalObjectiveWarning: somebody attacks that goal of the team. */
	void WarnOf(int32 Team, AActor& Goal, AController* Attacker);

	virtual void Tick(float DeltaSeconds) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UArenaSquads, STATGROUP_Tickables); }
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override { return WorldType == EWorldType::Game || WorldType == EWorldType::PIE; }

private:
	UArenaGameRules* GetRules() const;
	FArenaSquad& Create(int32 Team, AController& Leader, AActor* Goal);
	void Join(FArenaSquad& Squad, AArenaBotController& Bot);
	void Leave(AArenaBotController& Bot);
	void PickLeader(FArenaSquad& Squad);
	void Merge(FArenaSquad& From, FArenaSquad& Into);
	bool PutOnDefense(AArenaBotController& Bot);
	void PutOnOffense(AArenaBotController& Bot);
	void PutOnFreelance(AArenaBotController& Bot);
	FArenaSquad* FindById(int32 Id) const;
	FArenaSquad* GetPlayersSquad(int32 Team);
	void Retask(FArenaSquad& Squad) const;
	bool CanFight(const AArenaBotController& Bot, const AArenaCharacter* Its) const;

	TArray<TUniquePtr<FArenaSquad>> Squads;
	int32 NextId = 1;
	int32 AttackSquad[2] = {};
	int32 FreelanceSquad[2] = {};
	/** ASTeamAI.CurrentDefenseSquad */
	int32 SpareSquad[2] = {};
	int32 OrderOffset[2] = {};
	/** GameObjective.DefenseSquad */
	TMap<TWeakObjectPtr<AActor>, int32> DefenseSquads[2];
	float NextReview = 0.f;
	float NextCheck = 0.f;
};
