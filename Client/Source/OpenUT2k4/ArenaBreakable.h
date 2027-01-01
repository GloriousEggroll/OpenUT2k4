#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ArenaUE2World.h"
#include "ArenaBreakable.generated.h"

struct FCollisionQueryParams;

/**
 * What stands about in some maps and breaks: UT2004's DECO_Smashable (barricades and road signs of ONS-Urban) and DECO_ExplodingBarrel. The
 * map's own mesh shows it, and shapes of the map stop who runs into it; this one takes the hits and hides both.
 */
UCLASS()
class OPENUT2K4_API AArenaBreakable : public AActor, public IArenaUE2Actor
{
	GENERATED_BODY()

public:
	AArenaBreakable();

	virtual void InitFromUE2(const FArenaUE2ActorDesc& Desc) override;
	virtual void ResetUE2() override;
	virtual void Tick(float DeltaSeconds) override;

	/** The one that this mesh or shape of the map belongs to. */
	static AArenaBreakable* Of(const AActor* Part);
	/** Somebody's shot or blast (TakeDamage). */
	void Hurt(float Damage, AController* By);
	/** A blast from there: by how much of its damage, 0: not at all (HurtRadius). */
	float GetShare(const FVector& Origin, double Radius) const;
	/** A pawn ran into it at that velocity (cm/s; Bump). */
	void Bump(const APawn& Who, const FVector& Velocity);
	/** Whatever moves by itself goes right through it, and that breaks it, however slow it is (EncroachedBy). */
	void Encroach(const APawn& Who);
	/** Whether a box that is turned like that reaches it. */
	bool Reaches(const FTransform& Box, const FVector& Half) const;

	bool IsBroken() const { return bBroken; }
	/** On a server: what that says. */
	void SetNetBroken(bool bNew);
	/** Its shapes, for traces that end at it. */
	void AddParts(FCollisionQueryParams& Query) const;
	/** Nobody runs into it any more (the script game server has a barrel of its own there). */
	void LetThrough() const;

	FString UE2Name;
	/** UT2004's class of it. */
	FString UE2Class;

private:
	void Break(AController* By);
	/** The barrel's blast. bAbove: of other barrels only those that stand on it. */
	void Blast(bool bAbove);
	void Show(bool bNew);

	TArray<TWeakObjectPtr<AActor>> Parts;
	TWeakObjectPtr<AController> Culprit;
	FString Effect;
	float Health = 0.f, FirstHealth = 0.f;
	/** Its cylinder, and how far the blast reaches (cm). */
	double Radius = 0.0, HalfHeight = 0.0, BlastRadius = 0.0;
	/** World seconds when it stands again, or when the barrel's blast comes; 0: neither. */
	double Next = 0.0;
	bool bBarrel = false, bSingleShot = false, bNotByPlayers = false, bBroken = false;
};
