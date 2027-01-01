#pragma once

#include "CoreMinimal.h"
#include "ArenaGameRules.h"
#include "ArenaRules_MUT.generated.h"

/**
 * Mutant (BonusPack.xMutantGame): the first kill makes the killer the Mutant. He is invisible but for his glow, berserk and half as fast
 * again, is taken to a start far away with every weapon, 150 health and 100 more shield, loses a point of health each 0.8 s and gets 25
 * for each kill; health, shields, adrenaline and double damage are not for him. Who kills him is the next one. The others can't hurt each
 * other then (AreOnSameTeam), except the Bottom Feeder (lowest score), who may hit and score off anyone.
 *
 * PlayerState use: ModeFlags (FlagMutant / FlagBottomFeeder), ObjectiveScore = kills made as the Mutant.
 */
UCLASS()
class OPENUT2K4_API UArenaRules_MUT : public UArenaGameRules
{
	GENERATED_BODY()

public:
	static constexpr int32 FlagMutant = 1 << 0;
	static constexpr int32 FlagBottomFeeder = 1 << 1;

	// ---- identity ----
	virtual EArenaGameType GetLegacyGameType() const override { return EArenaGameType::Deathmatch; }
	virtual int32 GetDefaultGoalScore() const override { return 20; }
	virtual FString GetGoalLabel() const override { return TEXT("Score Limit"); }
	virtual void GetGoalRange(int32& OutMin, int32& OutMax, int32& OutStep) const override { OutMin = 5; OutMax = 100; OutStep = 5; }
	virtual FString GetGoalText(int32 Goal) const override;

	// ---- lifecycle ----
	virtual void Tick(float DeltaSeconds) override;
	virtual void OnPlayerLeft(AController* Controller) override;
	virtual void OnPawnSpawned(AArenaCharacter* Character) override;
	virtual void OnMatchEnd(const FString& WinnerText, int32 WinningTeam, APlayerState* WinningPlayer) override;

	virtual bool CanPickUp(AArenaCharacter* Character, AArenaPickup* Pickup) const override;
	virtual bool WantsPickups(const AController* Bot) const override { return Bot != Mutant.Get(); }
	virtual bool AllowsCombo(EArenaCombo Combo) const override { return Combo != EArenaCombo::Invisible; }
	virtual double RateStart(const APlayerStart& Start) const override;

	// ---- combat / scoring ----
	virtual bool AreOnSameTeam(const AController* A, const AController* B) const override;
	virtual bool ScoreKill(AController* Killer, AController* Victim, bool bHeadshot) override;
	virtual void OnKilled(AController* Killer, AController* Victim, AArenaCharacter* VictimPawn, const FString& WeaponName, bool bHeadshot) override;

	// ---- bots ----
	virtual void GetBotObjectives(AArenaBotController* Bot, TArray<FArenaBotObjective>& OutGoals) override;
	virtual bool UpdateBotObjective(AArenaBotController* Bot, FArenaBotObjective& Objective) override;
	virtual float GetBotEnemyWeight(AArenaBotController* Bot, AArenaCharacter* Candidate) const override;

	// ---- HUD ----
	virtual void DrawHUD(AArenaHUD* HUD, UCanvas* Canvas) override;
	virtual FString GetScoreboardExtra(const AArenaPlayerState* Player) const override;
	virtual FString GetScoreboardHeaderExtra(const AArenaGameState* GS) const override;

	// ---- queries (replicated state only, usable on clients) ----
	static bool HasFlag(const AController* C, int32 Flag);
	static AArenaPlayerState* FindFlagged(const AArenaGameState* GS, int32 Flag);

	/** Turn Controller into the Mutant (the previous one loses the status). */
	void MakeMutant(AController* Controller);

protected:
	/** Nobody is the Mutant any more. */
	void ClearMutant();
	/** Tells everybody who the Mutant is (xMutantGame.SendAllCurrentMutantMessage). */
	void TellMutant() const;
	/** Who does worst of those that aren't the Mutant (xMutantGame.UpdateBottomFeeder). */
	void UpdateBottomFeeder();
	void Equip(AArenaCharacter& Pawn) const;
	void Teleport(AController& Controller, AArenaCharacter& Pawn) const;

	TWeakObjectPtr<AController> Mutant;
	float DegenAccum = 0.f;
	float FeederCheckAccum = 0.f;
	/** When the match began: who was there before joined at the same time. */
	int32 StartedAt = 0;
};
