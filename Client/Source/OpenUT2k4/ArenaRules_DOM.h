#pragma once

#include "CoreMinimal.h"
#include "ArenaGameRules.h"
#include "ArenaRules_DOM.generated.h"

class AArenaDOM_ControlPoint;

/**
 * Double Domination: two control points, A and B. Touch a point to claim it. Holding both for 10 seconds
 * scores a point; then both reset to neutral and stay locked for 5 seconds.
 */
UCLASS()
class OPENUT2K4_API UArenaRules_DOM : public UArenaGameRules
{
	GENERATED_BODY()

public:
	// identity / defaults
	virtual bool IsTeamGame() const override { return true; }
	virtual float GetKillAdrenaline() const override { return 2.f; }
	virtual void OnKilled(AController* Killer, AController* Victim, AArenaCharacter* VictimPawn, const FString& WeaponName, bool bHeadshot) override;
	virtual int32 GetDefaultGoalScore() const override { return 3; }
	virtual int32 GetDefaultNumBots() const override { return 7; }
	virtual FString GetDefaultLayout() const override { return TEXT("Imported:DOM-SunTemple"); }
	virtual bool SupportsLayout(const FArenaLayoutInfo& Layout) const override;
	virtual FString GetGoalLabel() const override { return TEXT("Score Limit"); }
	virtual void GetGoalRange(int32& OutMin, int32& OutMax, int32& OutStep) const override { OutMin = 0; OutMax = 20; OutStep = 1; }
	virtual FString GetGoalText(int32 Goal) const override;

	// lifecycle
	virtual bool OnLevelBuilt(AArenaLevelBuilder* Builder) override;
	virtual void GetNavHints(TArray<FVector>& OutPoints) const override;
	virtual void OnStartPlay() override;
	virtual void OnMatchStart() override;
	virtual void Tick(float DeltaSeconds) override;

	// bots
	virtual TOptional<FWayGoal> GetWayGoal(const AController& Player, int32 Team) const override;
	virtual void GetBotObjectives(AArenaBotController* Bot, TArray<FArenaBotObjective>& OutGoals) override;
	virtual bool UpdateBotObjective(AArenaBotController* Bot, FArenaBotObjective& Objective) override;
	virtual float GetBotEnemyWeight(AArenaBotController* Bot, AArenaCharacter* Candidate) const override;
	// how the bots of a team work together (ArenaSquads.h)
	virtual void GetSquadGoals(TArray<FArenaSquadGoal>& Out) const override;
	virtual AActor* PickSquadGoal(const UArenaSquads& Squads, int32 Team, const FArenaSquad* For, EArenaSquadPick Pick) override;
	virtual EArenaBotOrder GetSquadOrder(int32 Team, int32 Index, int32 Size) const override;
	virtual EArenaSquadOrders GetOrdersOfSquad(const UArenaSquads& Squads, const FArenaSquad& Squad) const override;
	virtual void ReviseSquads(UArenaSquads& Squads) override;
	virtual int32 GetSquadSize() const override { return 5; }
	virtual AActor* GetOrderedGoal(EArenaBotOrder Order) const override;

	// HUD
	virtual void DrawHUD(AArenaHUD* HUD, UCanvas* Canvas) override;
	/** UT2004 HUD only (HudCDeathmatch.DrawHudPassA team pass): HudCDoubleDomination's points; false otherwise. */
	virtual bool DrawScoreInfo(AArenaHUD* HUD, UCanvas* Canvas) override;

	AArenaDOM_ControlPoint* GetPoint(int32 Index) const;

	/** xDoubleDom's TimeToScore and TimeDisabled, in seconds of the game's clock. */
	static constexpr float HoldTime = 10.f;
	static constexpr float LockTime = 10.f;

	enum EObjectiveTag : int32
	{
		Tag_Capture = 1, // touch a point we don't own
		Tag_Hold = 2,    // guard a point we own (or wait at a locked one)
	};

protected:
	void ProcessTouches();
	/** DominationPoint.PrimaryTeam: that team's defenders go to it (xDomPointA: 1, xDomPointB: 0). */
	int32 GetPrimaryTeam(int32 Index) const;
	void ScorePoint(int32 Team);
	/** The announcer on a team that has lost its second point so many seconds after it took it. */
	void TellAverted(int32 Seconds) const;
	/** OutPlaces: where the map has the points themselves (not on the floor below), if it does. */
	bool FindPositions(AArenaLevelBuilder* Builder, FVector OutPos[2], TOptional<FTransform> OutPlaces[2]) const;
	AArenaDOM_ControlPoint* SpawnPoint(const FVector& Floor, const FString& InLabel, const TOptional<FTransform>& MapPlace);
	float ServerTime() const;
	/** Bots must be able to walk to both points: move a point the nav graph can't reach to the closest reachable spot. */
	void EnsureReachable();

	UPROPERTY() TObjectPtr<AArenaDOM_ControlPoint> Points[2];
	int32 HoldTeam = -1;
	float HoldStart = 0.f;
	bool bLocked = false;
	int32 SecondsLeft = 0;
};
