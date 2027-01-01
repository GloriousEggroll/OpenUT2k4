#pragma once

#include "CoreMinimal.h"

class AActor;
class AArenaPhysicsVolume;
class UWorld;

/**
 * A pawn that somebody else steers, as UT2004's client moves it from one word of the server to the next, and what it makes of that word. All of it was
 * measured there (Docs/UE2Net.md "Other players"). Everything is in units.
 *
 * In each frame it moves on as it did (Move), and only then the server's word counts (Take, TakeOn).
 */
class FUE2NetSimulatedPawn
{
public:
	/** EPhysics, as far as a pawn knows it. */
	enum EPhysics : uint8 { PHYS_None = 0, PHYS_Walking = 1, PHYS_Falling = 2, PHYS_Swimming = 3, PHYS_Flying = 4 };

	/** What else than the level is in its way (cm): how far a box of its size gets before it meets the first of that. */
	struct FMet
	{
		double Way = 0.0;
		FVector Normal = FVector::UpVector;
		AActor* Who = nullptr;
	};
	using FOthers = TFunctionRef<bool(const FVector& From, const FVector& To, const FVector& Half, FMet& Out)>;

	FVector Place = FVector::ZeroVector;
	FVector Velocity = FVector::ZeroVector;
	/** Half of its box. */
	FVector Half = FVector(25.0, 25.0, 44.0);
	uint8 Physics = PHYS_Walking;
	/** Pawn.bSimulateGravity: the server says that it neither swims nor flies. */
	bool bGravity = true;
	/** What it is: some volumes keep back only certain classes. */
	FString Class = TEXT("XGame.xPawn");

	void Move(const UWorld& World, float DeltaSeconds, FOthers Others);
	/** Where the server has it and how it moves; null: it doesn't say. bFirst: it is put there, however far that is. */
	void Take(const UWorld& World, const FVector* Told, const FVector* Speed, bool bFirst);
	/** The same for one that stands on something that moves: how far from its place. */
	void TakeOn(AActor& On, const FVector& Offset, const FVector* Speed);
	/** What takes it along. */
	AActor* GetBase() const { return Base.Get(); }
	/** Pawn.PhysicsVolume; null: the level's own. Who turns up inside of one is in the level's until he crosses the border of any. */
	AArenaPhysicsVolume* GetVolume() const { return Volume.Get(); }
	void LeaveBase() { Base = nullptr; }

private:
	/** Pawn.bSimGravityDisabled: the server has it at rest, or it is where there is hardly room for it. It doesn't look for a floor then. */
	bool bResting = false;
	TWeakObjectPtr<AActor> Base;
	FVector BasePlace = FVector::ZeroVector;
	/** Around: the one that is really there. */
	TWeakObjectPtr<AArenaPhysicsVolume> Volume, Around;
	bool bLooked = false;

	bool Feel(const UWorld& World, FOthers Others, const FVector& From, const FVector& To, double& OutFree, FVector& OutNormal, AActor** OutWho = nullptr) const;
	bool FindFloor(const UWorld& World, FOthers Others, double Reach);
	void Walk(const UWorld& World, FOthers Others, const FVector& Way);
};
