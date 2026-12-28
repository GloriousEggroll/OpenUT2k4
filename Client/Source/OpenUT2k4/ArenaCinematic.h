#pragma once

#include "CoreMinimal.h"
#include "Engine/GameInstance.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/HUD.h"
#include "GameFramework/PlayerController.h"
#include "ArenaCinematic.generated.h"

class FArenaCinematicScene;

/**
 * UT2004's filmed scenes, shown from the player's own game files: maps of the game type UnrealGame.CinematicGame that have a
 * SceneManager in them. The game's opening is one, the map UT2004 starts with ([URL] LocalMap in its UT2004.ini, else in its
 * Default.ini: NvidiaLogo.ut2). It is no video file.
 *
 *  - The map is built as for a match (ArenaRuntimeMap.h): level, light, movers, emitters.
 *  - Its script runs in a script world of its own (FArenaCinematicScene): the ScriptedTriggers, the pawns with their
 *    ScriptedSequences, the movers' states, what the pawns' animations bring along (AnimNotify). They tell what happens when,
 *    down to the console command "disconnect" that ends it and leads to the main menu.
 *  - The camera's way and the fades are native code of UT2004 (SceneManager), whose rules are measured there, frame by frame:
 *     - The scene's seconds are the level's, which run in real time (CinematicGame.SetGameSpeed: 1.0 instead of 1.1).
 *     - Its actions follow one another. An ActionMoveCamera leads from where the camera is to its InterpolationPoint, place and
 *       angles (as they are saved, with their full turns) evenly over its Duration, without one at once. ActionPause: it stays.
 *     - A sub-action begins Delay seconds after its action began, and goes on after that is over.
 *     - SubActionFade: PlayerController.FlashScale goes evenly from 0 to 1, or back with bFadeOut. The picture's values, as the
 *       screen shows them, are multiplied by it, without any gamma.
 *     - SubActionCameraShake: for its Duration, each frame another random value of Shake's X, Y and Z is added to the pitch, the
 *       yaw and the roll.
 *     - SubActionTrigger: sends its event once.
 *  - The field of view is the player's own setting. All sounds are heard as if they came from the listener's place.
 *  - Fire, alternative fire and Escape end it (CinematicPlayer).
 *
 * A scene that needs more than that (curved paths, a camera that looks at something) is not shown.
 */
namespace ArenaCinematic
{
	/**
	 * The map of the opening that the game is to start with. Empty: there is none (UT2004's settings name another map, such as
	 * NoIntro.ut2), its content is not converted yet, or the command line gives the game something else to do.
	 */
	OPENUT2K4_API FString GetOpening();
	/** The URL that shows a map's scene. */
	OPENUT2K4_API FString GetUrl(const FString& Map);
}

/** Starts the game with the opening. */
UCLASS()
class OPENUT2K4_API UArenaGameInstance : public UGameInstance
{
	GENERATED_BODY()

public:
	virtual void StartGameInstance() override;
};

/** A filmed scene (?Layout=<Map>), and the main menu after it. */
UCLASS()
class OPENUT2K4_API AArenaCinematicGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AArenaCinematicGameMode();

	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	virtual void HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer) override;
	virtual void Tick(float DeltaSeconds) override;

	/** What the viewer sees of it. False: nothing yet. */
	bool GetView(FVector& OutLocation, FRotator& OutRotation) const;
	/** What covers the picture (its alpha: how much). */
	FLinearColor GetFade() const;
	/** On to the main menu. */
	void Leave();

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	TSharedPtr<FArenaCinematicScene> Scene;
	bool bRuns = false, bLeaves = false;
	/** Before it runs: frames drawn, and since when (real seconds). */
	int32 Frames = 0;
	double Since = 0.0;
	/** Test pictures taken. */
	int32 NumShots = 0;
};

/** Watches a filmed scene. */
UCLASS()
class OPENUT2K4_API AArenaCinematicPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AArenaCinematicPlayerController();

	virtual void CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult) override;
	virtual bool InputKey(const FInputKeyEventArgs& Params) override;

protected:
	virtual void BeginPlay() override;
};

/** The fades of a filmed scene. */
UCLASS()
class OPENUT2K4_API AArenaCinematicHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;
};
