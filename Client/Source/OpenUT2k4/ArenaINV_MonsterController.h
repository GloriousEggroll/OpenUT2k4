#pragma once

#include "CoreMinimal.h"
#include "AIController.h"
#include "ArenaNavGraph.h"
#include "ArenaINV_MonsterController.generated.h"

class AArenaINV_Monster;
class AArenaCharacter;

/**
 * The brain of a monster of Invasion: UT2004's SkaarjPack.MonsterController with its states, its decisions and the odds they are made
 * by. When it is to attack it only says so, ten times a second; what comes of that is up to the monster (AArenaINV_Monster::Attack).
 *
 * What UT2004 leaves to its engine is ours: it goes its ways over AArenaNavGraph (one that flies does so well above it). How fast it
 * turns, how it gathers speed in the air and what a move's end is have been measured with the original.
 *
 * Distances and speeds are in UE2's units here, places in ours (cm).
 */
UCLASS()
class OPENUT2K4_API AArenaINV_MonsterController : public AAIController
{
	GENERATED_BODY()

public:
	/** The states of MonsterController (Rest: RestFormation). */
	enum class EState : uint8 { None, Rest, Hunting, Charging, TacticalMove, RangedAttack, StakeOut, WaitForAnim, WaitForLanding };
	/** What moves it: MoveTo a place, MoveToward somebody or the next point of its way, or nothing. */
	enum class EMove : uint8 { None, To, Toward };

	AArenaINV_MonsterController();

	virtual void Tick(float DeltaSeconds) override;
	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnUnPossess() override;
	virtual void UpdateControlRotation(float DeltaTime, bool bUpdatePawn = true) override;

	/** MonsterController.InitializeSkill: from 0 to 7. */
	void SetSkill(float InSkill);
	float GetSkill() const { return Skill; }

	AArenaINV_Monster* GetMonster() const;
	AArenaCharacter* GetEnemy() const { return Enemy.Get(); }
	EMove GetMove() const { return Wait == EWait::Move ? Move : EMove::None; }
	const TCHAR* GetMode() const;
	/** Controller.Focus is its enemy. */
	bool IsFacingEnemy() const { return Focus.IsValid() && Focus == Enemy; }
	/** Controller.RotationRate.Yaw, units of a turn (65536) in a second. */
	double GetTurnRate() const;

	/** MonsterController.AdjustAim: where it shoots from there, at whom it attacks. It errs, the less the more skilled it is. */
	FRotator AdjustAim(const FVector& Start, const AArenaCharacter* Whom) const;

	// ---- what its monster tells it ----
	void OnHurt(APawn* By, float Damage);
	void OnAnimEnd();
	void OnLanded();
	void OnHitWall(const FVector& Normal);
	/** It leaps away (Razorfly.RangedAttack, Dodge of those that fly). */
	void FlyOff(const FVector& Where);
	/** It stays there until it has done what it does (Monster.PlayVictory). */
	void StandStill();
	/** It has hurt somebody. */
	void NoteStrike();

	/** Controller.NotifyKilled, for all of them. */
	void OnKilled(const AController* Killer, const APawn* Killed);
	/** Pawn.MakeNoise: all monsters that hear it. */
	static void ReportNoise(APawn& Maker, const FVector& Location, float Loudness);

	/** When it last saw its enemy (Controller.LastSeenTime). */
	double GetLastSeenTime() const { return LastSeenTime; }
	/** When it last hurt somebody, and when it last got somewhere (the rules look for those who don't). */
	float GetLastAttackTime() const { return LastStrikeTime; }
	float GetLastProgressTime() const { return LastProgressTime; }
	/** Called by the rules after it teleported the monster. */
	void ResetAfterTeleport();

	/** Actor.FastTrace: nothing of the level is on that way. */
	static bool IsFree(const UWorld& World, const FVector& From, const FVector& To);

private:
	/** What its state's code waits for (UE2's latent functions). */
	enum class EWait : uint8 { None, Sleep, Turn, Land, Move, Forever };

	// ---- states ----
	/** GotoState: one it is in already is neither left nor entered, only its code starts there. */
	void Go(EState New, int32 At = 0);
	void BeginState();
	void EndState();
	/** The code of its state as far as it goes now. */
	void Run();
	void RunStep(AArenaINV_Monster& M);
	bool IsWaiting(const AArenaINV_Monster& M);
	void Sleep(double Seconds, int32 Next);
	void Await(EWait What, int32 Next);
	void WalkTo(const FVector& Where, AArenaCharacter* Facing, int32 Next);
	void WalkToward(double Strafing, int32 Next);
	/** A move is over: it has arrived (then it lets itself roll to a stop), or its time is up (then it goes on as it went; measured) */
	void EndMove(bool bThere);
	/** Charging.MayFall: it stops at the edge of a floor when its enemy can't be reached over it */
	void MayFall(const AArenaINV_Monster& M);

	// ---- decisions ----
	/** WhatToDoNext. */
	void Decide();
	void DecideNow(AArenaINV_Monster& M);
	void FightEnemy(AArenaINV_Monster& M, bool bCanCharge);
	void AttackFromAfar(AArenaCharacter* Whom);
	void HoldPlace();
	void TryToWalk(AArenaINV_Monster& M);
	bool TryToDuck(AArenaINV_Monster& M, FVector Way);
	bool TryStrafe(AArenaINV_Monster& M, FVector Way);

	// ---- attacks ----
	void OnTimer(AArenaINV_Monster& M);
	void FireAtEnemy();
	void FireAt(AArenaCharacter* Whom);
	void StopFiring();
	double GetCombatTime() const;
	/** SetTimer: it goes on at this pace until it is given another. */
	void PaceTimer(double Seconds);
	double GetAimError(const AArenaCharacter& Whom, double Distance, bool bDefendsMelee) const;
	bool DefendsMelee(double Distance) const;
	/** Stopped: it stands, and aims the better the longer it does. */
	bool IsStopped() const;

	// ---- enemies ----
	bool FindNewEnemy();
	bool SetEnemy(AArenaCharacter* New, bool bHates = false);
	void ChangeEnemy(AArenaCharacter& New, bool bSeen);
	void Look(AArenaINV_Monster& M);
	void SeePlayer(AArenaCharacter& Seen);
	void LoseSight();
	bool IsEnemyVisible();
	bool HasLineOfSight(const AArenaCharacter& Other) const;
	bool CanSee(const AArenaCharacter& Other) const;
	bool HasClearShot(const FVector& Where) const;
	void RememberEnemy();

	// ---- ways ----
	void PickTacticalPlace(AArenaINV_Monster& M);
	bool TryDirection(AArenaINV_Monster& M, const FVector& Way, bool bForced);
	void PickHuntingPlace(AArenaINV_Monster& M);
	bool TestDirection(const AArenaINV_Monster& M, const FVector& Way);
	void LookAlongWall(const AArenaINV_Monster& M);
	void FindStakeOutView(const AArenaINV_Monster& M);
	/** FindBestPathToward: straight at the enemy, or the next point of the way there. False: there is none. */
	bool FindWay(AArenaINV_Monster& M, bool bReachChecked);
	bool CanReach(const AArenaINV_Monster& M, const AArenaCharacter& Other) const;
	bool IsWalkableStraight(const AArenaINV_Monster& M, const FVector& To) const;
	void Repath(const AArenaINV_Monster& M, const FVector& Goal);
	/** FaceActor: whom it looks at on that way; null: ahead. */
	AArenaCharacter* GetFacing(double Strafing);
	FVector AvoidObstacles(const AArenaINV_Monster& M, const FVector& Way) const;

	// ---- moving ----
	void TickMove(AArenaINV_Monster& M, float DeltaSeconds);
	void TickJumps(AArenaINV_Monster& M, float DeltaSeconds);
	/** Who is in its way stops it as his cylinder in UT2004 would (Bump). Input: where it wants to go in this frame. */
	void MeetOthers(AArenaINV_Monster& M, float DeltaSeconds, FVector& Input);
	void OnBump(AArenaINV_Monster& M, AArenaCharacter& Other);
	void LookTo(AArenaCharacter* Whom, const FVector& Where = FVector::ZeroVector);
	FVector GetLookPlace() const;
	bool IsFalling() const;
	double Now() const;

	EState State = EState::None;
	EWait Wait = EWait::None;
	EMove Move = EMove::None;
	int32 Step = 0;
	/** How often its state's code has been started: somebody else has the say since then. */
	uint32 Changes = 0;
	int32 Deciding = 0;
	double WakeAt = 0.0, TimerAt = 0.0, TimerPace = 1.2, LookAt = 0.0;
	/** The frame it fell asleep in. */
	uint64 SleptIn = 0;

	float Skill = 0.f;
	TWeakObjectPtr<AArenaCharacter> Enemy, Target, Focus, FailedHuntEnemy;
	FVector FocalPoint = FVector::ZeroVector;
	/** Its place for MoveTo; where it saw the enemy last, and from where. */
	FVector Destination = FVector::ZeroVector, LastSeenPos = FVector::ZeroVector, LastSeeingPos = FVector::ZeroVector;
	double LastSeenTime = -1000.0, AcquireTime = 0.0, FailedHuntTime = -1.0, ChooseAttackTime = -1.0, StopStartTime = 0.0, StartTacticalTime = 0.0, ChallengeTime = -100.0, LastPainTime = -100.0, LastRespawnTime = -1.0;
	double EnemyVisibilityTime = -1.0;
	int32 ChooseAttackCounter = 0;
	bool bEnemyIsVisible = false, bEnemyInfoValid = false, bEnemyAcquired = false;
	bool bMustCharge = false, bHasFired = false, bForcedDirection = false, bStrafeDir = false, bChangeDir = false, bJustLanded = false, bLandedNow = false;
	/** EnemyNotVisible and NotifyBump are only told once until they are asked for again. */
	bool bTellsUnseen = true, bTellsBump = true;

	/** MoveTarget: the enemy, or a point of the way to it. */
	bool bToEnemy = false, bJumpLink = false;
	FVector MoveGoal = FVector::ZeroVector;
	double MoveUntil = 0.0, AdjustUntil = 0.0;
	FVector AdjustLoc = FVector::ZeroVector;

	TArray<FVector> Path;
	TArray<EArenaNavLinkType> PathLinks;
	FVector PathGoal = FVector::ZeroVector;
	double NextRepathTime = 0.0;
	bool bPathFailed = false;

	FVector LastPosition = FVector::ZeroVector;
	float LastProgressTime = 0.f, LastStrikeTime = -100.f;
	double NextJumpTime = 0.0;
	float StuckTime = 0.f;
	bool bTouches = false, bJumpHeld = false, bWantDoubleJump = false;
};
