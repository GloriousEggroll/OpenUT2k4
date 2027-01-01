#pragma once

#include "Components/PrimitiveComponent.h"
#include "CoreMinimal.h"
#include "ArenaKarmaShape.generated.h"

class UBodySetup;

/**
 * What a static mesh of UT2004 is for Karma (the KMeshProps that its package holds beside it): balls, boxes, cylinders and convex bodies, where its
 * mass is and how hard it is to turn. Wrecks and all that lies about in a map move as that, whatever the mesh looks like. Units of UT2004.
 */
struct FArenaKarmaShape
{
	struct FPart
	{
		FTransform At;
		/** A box: its edges. A ball: its radius (X). A cylinder about Z: its radius (X) and length (Z). */
		FVector Size = FVector::ZeroVector;
	};
	TArray<FPart> Boxes, Balls, Cylinders;
	/** The corners of each convex body. */
	TArray<TArray<FVector>> Hulls;
	/** Its middle, and what turns it about each axis for one unit of mass (Karma's own units: 50 of UT2004's are one). */
	FVector Centre = FVector::ZeroVector, Inertia = FVector::OneVector;
	FBox Bounds = FBox(ForceInit);

	/** That of a static mesh ("ONSDeadVehicles-SM.TankDead"). Null: it has none. */
	static const FArenaKarmaShape* Find(const FString& StaticMesh);
};

/** Such a shape in our physics; welded to the body that moves. */
UCLASS()
class OPENUT2K4_API UArenaKarmaShapeComponent : public UPrimitiveComponent
{
	GENERATED_BODY()

public:
	UArenaKarmaShapeComponent();

	/** Before it is registered. Scale: how large the actor draws its mesh. */
	void SetShape(const FArenaKarmaShape& Shape, const FVector& Scale);

	virtual UBodySetup* GetBodySetup() override { return Setup; }
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;

private:
	UPROPERTY() TObjectPtr<UBodySetup> Setup;
	FBox Local = FBox(ForceInit);
};
