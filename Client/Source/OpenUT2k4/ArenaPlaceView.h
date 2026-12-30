#pragma once

#include "CoreMinimal.h"
#include "ArenaMover.h"
#include "GameFramework/Actor.h"
#include "Subsystems/WorldSubsystem.h"
#include "ArenaPlaceView.generated.h"

class FJsonObject;
class ISceneViewExtension;

/**
 * A camera at a place without a body: what of the map a player is shown when a match or a round is over (the winners' flag base, a power core,
 * an objective).
 */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AArenaPlaceView : public AActor
{
	GENERATED_BODY()

public:
	AArenaPlaceView();
	/** So far behind where this actor is; 0: just there. */
	double Distance = 0.0;
	/** It looks where this actor does (PlayerController.bFixedCamera), not where the player does. */
	bool bFixed = false;
	/** It is this camera of the map (FArenaMapCamera), wherever that rides. */
	FString Camera;
	/** What is looked at (PlayerController.ViewTarget), if it is one of our actors. */
	TWeakObjectPtr<const AActor> Of;
	/** What is left of a vehicle (Of) as those see it who don't sit in it, Vehicle.SpectatorSpecialCalcView. When that is gone the camera stays where it was. */
	struct FWreck
	{
		/** What the camera looks at in its frame, and above that (TPCamLookat, TPCamWorldOffset; cm). */
		FVector LookAt = FVector::ZeroVector, Above = FVector::ZeroVector;
		/** So far away it is, and will be (cm). */
		double Distance = 0.0, Goal = 0.0;
	};
	TOptional<FWreck> Wreck;
	virtual void CalcCamera(float DeltaTime, struct FMinimalViewInfo& OutResult) override;

	/** What the local player looks through, or at (PlayerController.ViewTarget). */
	static const AActor* GetWatched(const UWorld* World);
	/** PlayerController.CalcBehindView: so high above what it looks at the camera's way begins. */
	static FVector GetPivot(const FVector& Place);
	/** PlayerController.CameraDist: so many collision radii behind. */
	static constexpr double CameraDist = 9.0;
	/** The camera so far behind a place that it looks at, or as far as there is room for a box of 10 units. */
	static double GetRoomBehind(const UWorld& World, const FVector& Place, const FRotator& Look, double Distance, const AActor* Seen);
};

/** ASCinematic_Camera: a camera that an Assault map has for the end of its rounds. */
struct FArenaMapCamera
{
	/** The map's name for the actor. */
	FString Name;
	FName Tag, Next;
	/** The event that looking through it sets off. */
	FName Viewing;
	/** How long a scene looks through it (seconds). */
	float Length = 2.f;
	/** A scene leaves it out otherwise. */
	bool bActive = true;
	/** Its class' collision radius (cm), and how much lower than its class it is (PlayerCalcView). */
	double Radius = 0.0, Lift = 0.0;
	FTransform Frame;
	FArenaMoverRide Ride;
};

/** What a player sees of a level other than through their own eyes. */
UCLASS()
class OPENUT2K4_API UArenaViews : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	static UArenaViews* Get(const UObject* WorldContext);

	/** Takes the cameras of a converted map (its map.json). */
	void Begin(const TSharedPtr<FJsonObject>& Map);
	const FArenaMapCamera* FindCamera(const FString& Name) const;
	/** ForEach AllActors(class'ASCinematic_Camera', Camera, Tag) break */
	const FArenaMapCamera* FindTagged(FName Tag) const;
	/** Where the camera is now. */
	FTransform GetFrame(const FString& Name);

	/** ASGameInfo.EndCinematic: what an Assault map shows once the attackers have won. */
	struct FScene
	{
		FName First, Started, Ended;
	};
	const TOptional<FScene>& GetEndScene() const { return EndScene; }

	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

private:
	TArray<FArenaMapCamera> Cameras;
	TOptional<FScene> EndScene;
	/** Who is seen from behind is seen whole, without the weapon before their eyes. */
	TSharedPtr<ISceneViewExtension, ESPMode::ThreadSafe> Whole;
};
