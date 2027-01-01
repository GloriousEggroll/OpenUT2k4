#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "ArenaScriptBody.generated.h"

class UArenaCharacterMovement;

/**
 * What a pawn of the script game server (FUSServerGame) goes through our level with: a box that moves as UT2004's pawns do. It decides nothing; script has the pawn,
 * and is told what the body met. Nobody sees it.
 */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AArenaScriptBody : public ACharacter
{
	GENERATED_BODY()

public:
	AArenaScriptBody(const FObjectInitializer& ObjectInitializer);

	virtual void MoveBlockedBy(const FHitResult& Impact) override;
	virtual void Landed(const FHitResult& Hit) override;

	/** Its size, cm. While it walks it is that much higher at its foot (see AUE2BoxPawn::ApplyNetCollision). */
	void SetSize(double Radius, double HalfHeight);
	/** One step. Input: which way it wants to go, 1 at most. */
	void Step(float DeltaSeconds, const FVector& Input);
	UArenaCharacterMovement& GetMovement() const;

	/** What it met in its last step. */
	TArray<FHitResult> Hits;
	bool bLanded = false;
	FVector LandingSpeed = FVector::ZeroVector, LandingNormal = FVector::UpVector;

protected:
	virtual void OnMovementModeChanged(EMovementMode PrevMovementMode, uint8 PreviousCustomMode = 0) override;

private:
	void ApplySize(bool bRises);
	double Wide = 50.0, High = 88.0;
};
