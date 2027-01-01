#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ArenaBR_Goal.generated.h"

class UStaticMeshComponent;
class UPointLightComponent;

/**
 * Bombing Run goal hoop at a team's base. The team that owns it defends it; the other team scores by
 * carrying the ball through it or by throwing the ball through the ring. What counts is UT2004's xBombDeliveryHole: a flat
 * mesh with eight corners in the ring, which something begins to touch.
 * Purely visual + geometry queries; the rules do the scoring. No collision (bots walk under / through it).
 */
UCLASS()
class OPENUT2K4_API AArenaBR_Goal : public AActor
{
	GENERATED_BODY()

public:
	AArenaBR_Goal();

	/** Configure before / right after spawning. FloorLocation is where bots walk to; HoopCenter may float. */
	void Setup(int32 InTeam, const FVector& InFloorLocation, const FVector& InHoopCenter, float FacingYaw);
	/** The map's own xBombDelivery: how it is turned, its event and its name. */
	void SetMapPlace(const FRotator& Turn, FName InEvent, const FString& InName, float InDifficulty);
	FName GetEvent() const { return Event; }
	const FString& GetUE2Name() const { return UE2Name; }
	/** xBombDelivery.TouchDownDifficulty */
	float GetDifficulty() const { return Difficulty; }
	/** xBombDelivery.ExplodeNow */
	int32 GetNumScored() const { return NumScored; }

	int32 GetTeam() const { return Team; }
	FVector GetFloorLocation() const { return FloorLocation; }
	FVector GetHoopCenter() const { return HoopCenter; }
	float GetHoopRadius() const { return HoopRadius; }
	/** The hoop is high above the floor: carriers cannot walk into it, they have to throw. */
	bool IsElevated() const { return HoopCenter.Z - FloorLocation.Z > 600.f; }

	/** Does something of that size (half of it, cm) meet the hole on that way? */
	/** The way through it (either one). */
	FVector GetFacingDirection() const { return FRotationMatrix(bTurned ? Turn : FRotator(0.f, Facing - 90.f, 0.f)).GetUnitAxis(EAxis::Y); }
	bool Touches(const FVector& From, const FVector& To, const FVector& Half) const;

	/** A converted map draws the goal itself (xBombDelivery, turned and scaled as the map has it). */
	bool IsMapGoal() const { return bMapGoal; }

	/** xBombDelivery.ScoreEffect: five explosions around it, one every quarter of a second. */
	void PlayScoreEffect();
	/** A server says how often it was scored at. */
	void SetNetScored(int32 Count);

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	void BuildVisuals();
	UStaticMeshComponent* AddPart(class UStaticMesh* Mesh, const FVector& RelLocation, const FRotator& RelRotation, const FVector& SizeCm, class UMaterialInterface* Material, bool bShadow);

	UPROPERTY() TObjectPtr<USceneComponent> Hoop;
	UPROPERTY() TObjectPtr<UPointLightComponent> Light;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> Parts;
	UPROPERTY() TObjectPtr<class UMaterialInstanceDynamic> RingMaterial;

	int32 Team = 0;
	FVector FloorLocation = FVector::ZeroVector;
	FVector HoopCenter = FVector::ZeroVector;
	float HoopRadius = 170.f;
	float Facing = 0.f;
	float FlashUntil = 0.f;
	void Explode();
	FRotator Turn = FRotator::ZeroRotator;
	bool bTurned = false;
	FName Event;
	FString UE2Name;
	float Difficulty = 0.5f;
	int32 NumScored = 0, NumExplosions = 0;
	FTimerHandle ExplodeTimer;
	bool bBuilt = false;
	bool bMapGoal = false;
};
