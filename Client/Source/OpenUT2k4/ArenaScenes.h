#pragma once

#include "CoreMinimal.h"
#include "AIController.h"
#include "ArenaTriggers.h"
#include "ArenaUE2World.h"
#include "Subsystems/WorldSubsystem.h"
#include "ArenaScenes.generated.h"

class AArenaCharacter;
class AArenaPlayerController;
class AArenaSceneManager;
class FConvPackage;
class FConvPackageManager;
struct FConvObject;
struct FMinimalViewInfo;

/** One of the map's actors that a scene or a script speaks of: where it is, wherever that goes. */
struct FArenaSceneSubject
{
	FString Name;
	FVector Location = FVector::ZeroVector;
	FRotator Rotation = FRotator::ZeroRotator;
	/** A GameObjective, or another thing that is met with its whole width. */
	float Radius = 0.f;
	bool IsSet() const { return !Name.IsEmpty(); }
};

/** What the filmed scenes of a map (UT2004's Matinee) and the players that act in them need to know of it. */
UCLASS()
class OPENUT2K4_API UArenaScenes : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	static UArenaScenes* Get(const UObject* WorldContext);

	/** Takes note of an actor of the map while its world is built. */
	void AddActor(const FArenaUE2ActorDesc& Desc);
	/** The map's own file: the converted map leaves the scenes' inner parts out. Null: it is not there. */
	FConvObject* FindObject(const FString& Map, const FString& Name, const TCHAR* Class);
	/** Everything has been read. */
	void CloseFile();

	/** ForEach AllActors(class'Actor', A, Tag) break */
	const FArenaSceneSubject* FindTagged(FName Tag) const { return GetTagged(Tag).Num() ? &GetTagged(Tag)[0] : nullptr; }
	const TArray<FArenaSceneSubject>& GetTagged(FName Tag) const;
	/** The ScriptedSequence with a tag. */
	const FArenaUE2ActorDesc* FindSequence(FName Tag) const { return Sequences.Find(Tag); }
	/** Where it is now: players and movers move, and what a scene leads. */
	FVector GetPlace(const FArenaSceneSubject& Subject) const;
	void SetMoved(const FString& Name, const FVector& Place) { Moved.Add(Name, Place); }

	/** GameInfo.RestartPlayer: TriggerEvent(StartSpot.Event) */
	void PlayerStarted(APawn& Pawn, const AActor* Start) const;

	/** UT2k4Assault.PlayerSpawnManager, by its name in the map. */
	const FArenaUE2ActorDesc* FindSpawnManager(const FString& Name) const { return SpawnManagers.Find(Name); }

	/** How many players the map has placed itself. */
	int32 GetNumPlaced() const { return Placed; }

	/** What the player at this computer is shown. */
	AArenaSceneManager* GetShown() const { return Shown.Get(); }
	void SetShown(AArenaSceneManager* Scene) { Shown = Scene; }

	/** PlayerController.FlashScale: so bright is the picture, and what it fades to. A scene leaves it as it is. */
	float Bright = 1.f;
	FLinearColor FadeColor = FLinearColor::Black;

	/** Action_DrawHUDMaterial: a picture on the HUD, in shares of the screen (above 1: pixels). */
	struct FPicture
	{
		FString Material;
		FVector4f Place = FVector4f(0.f, 0.f, 0.f, 0.f);
		double Until = 0.0;
	};
	TArray<FPicture> Pictures;

	/** Engine.SceneSubtitles, the map's only one: what the narrator says, line by line. */
	const FString& GetSubTitle() const;
	void NextSubTitle() { ++SubTitle; }
	void ResetSubTitles() { SubTitle = INDEX_NONE; }
	bool HasSubTitles() const { return bSubTitles; }

	/**
	 * Does what an action of a script does at once, whoever's it is. False: it is not one of these.
	 * Who: the pawn that the script moves, if there is one. Sequence: where the map has the script, if that isn't where Script is.
	 */
	static bool Do(AActor& Script, APawn* Who, const FArenaScriptedAction& Action, const FArenaSceneSubject* Sequence = nullptr);

private:
	TMap<FName, TArray<FArenaSceneSubject>> Tagged;
	TMap<FName, FArenaUE2ActorDesc> Sequences;
	TMap<FString, FArenaUE2ActorDesc> SpawnManagers;
	TMap<FString, FVector> Moved;
	TArray<TPair<FVector, FName>> Starts;
	TWeakObjectPtr<AArenaSceneManager> Shown;
	int32 Placed = 0;
	TArray<FString> SubTitles;
	int32 SubTitle = INDEX_NONE;
	bool bSubTitles = false;
	TSharedPtr<FConvPackageManager> Files;
	FConvPackage* File = nullptr;
	bool bLooked = false;
};

/**
 * SceneManager: a camera that goes from point to point, with what happens on its way. Its rules are measured frame by frame in UT2004's
 * tutorials (Docs/GameModes.md, "Tutorials"). With an AffectedActor that is led instead of the player's view.
 */
UCLASS()
class OPENUT2K4_API AArenaSceneManager : public AArenaUE2EventActor
{
	GENERATED_BODY()

public:
	AArenaSceneManager();
	virtual void InitFromUE2(const FArenaUE2ActorDesc& Desc) override;
	virtual void PostInitUE2() override;
	virtual void Trigger(AActor* Other, APawn* EventInstigator) override;
	virtual void ResetUE2() override;
	virtual void CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult) override;

	/** SceneManager.AbortScene */
	void Abort();
	bool CanRun() const { return Moves.Num() > 0 && !bLeads; }
	bool IsRunning() const { return bRunning; }
	bool HidesHud() const { return bHideHud; }
	/** The picture is shown as a film. */
	bool IsWide() const { return bWide; }
	FName GetNext() const { return Next; }
	double GetTime() const { return Time; }
	double GetLength() const { return Length; }
	/** The field of view on a 4:3 screen. */
	float GetFOV() const { return float(Fov); }

protected:
	virtual void Tick(float DeltaSeconds) override;

private:
	/** ECamOrientation */
	enum EOrientation : uint8 { Orient_None, Orient_LookAt, Orient_FacePath, Orient_Interpolate, Orient_Dolly };
	struct FMove
	{
		FString Name;
		double Start = 0.0, Duration = 0.0;
		FVector From = FVector::ZeroVector, To = FVector::ZeroVector;
		/** The two points between them that bend the way there. */
		FVector Leave = FVector::ZeroVector, Arrive = FVector::ZeroVector;
		FRotator FromTurn = FRotator::ZeroRotator, ToTurn = FRotator::ZeroRotator;
		bool bCurved = false;
		FVector At(double Share) const;
	};
	struct FCue
	{
		enum class EKind : uint8 { Trigger, Fade, Orientation, Fov, Shake, SubTitle, SceneSpeed, GameSpeed };
		EKind Kind = EKind::Trigger;
		double Start = 0.0, Duration = 0.0;
		FName Event;
		bool bOut = false;
		FLinearColor Color = FLinearColor::Black;
		uint8 Orientation = Orient_None;
		FArenaSceneSubject LookAt, Ride;
		double EaseIn = 0.0;
		/** FOV and speeds; the least and the most of a shake (UT2004's units). */
		FVector Least = FVector::ZeroVector, Most = FVector::ZeroVector;
		bool bBegun = false, bOver = false;
	};
	TArray<FMove> Moves;
	TArray<FCue> Cues;
	FString Map;
	TArray<FString> Actions;
	FString LedName;
	FName Next, EventStart, EventEnd;
	bool bLeads = false, bLoops = false, bWide = false, bHideHud = false;

	bool bRunning = false, bBegun = false;
	double Time = 0.0, Length = 0.0, Fov = 90.0;
	/** SubActionSceneSpeed */
	double Rate = 1.0;
	/** SubActionGameSpeed has changed the game's speed. */
	bool bPaced = false;
	FVector Place = FVector::ZeroVector;
	FRotator Turn = FRotator::ZeroRotator;
	int32 Oriented = INDEX_NONE;
	FRotator TurnThen = FRotator::ZeroRotator;
	FVector RideOffset = FVector::ZeroVector;

	void ReadParts();
	void Begin();
	void Advance();
	void Finish(bool bAborted = false);
	const FMove* GetMove(double& OutShare) const;
};

/** A player that a map has placed itself (xPawn with an AIScriptTag): it plays the part that its script gives it. */
UCLASS()
class OPENUT2K4_API AArenaSceneFigure : public AArenaUE2EventActor
{
	GENERATED_BODY()

public:
	static bool Is(const FArenaUE2ActorDesc& Desc, const UWorld& World);
	virtual void InitFromUE2(const FArenaUE2ActorDesc& Desc) override;
	AArenaCharacter* GetFigure() const { return Figure.Get(); }

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

private:
	FName ScriptTag;
	FString Character;
	TArray<FString> Equipment;
	TWeakObjectPtr<AArenaCharacter> Figure;
	void Make();
};

/** GamePlay.ScriptedController: moves a pawn by the actions of a ScriptedSequence. */
UCLASS()
class OPENUT2K4_API AArenaSceneController : public AAIController
{
	GENERATED_BODY()

public:
	AArenaSceneController();
	void Follow(const FArenaUE2ActorDesc& Sequence);
	virtual void Tick(float DeltaSeconds) override;
	virtual void UpdateControlRotation(float DeltaTime, bool bUpdatePawn = true) override;
	virtual FRotator GetControlRotation() const override;
	int32 GetActionNum() const { return Number; }

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	enum class EWait : uint8 { None, Event, Timer, Move, Turn, Over };
	UPROPERTY() TArray<FArenaScriptedAction> Actions;
	FArenaSceneSubject Home;
	int32 Number = 0;
	EWait Wait = EWait::None;
	FName WaitEvent;
	double Until = 0.0;
	/** What it looks at (ScriptedFocus), and where it goes. */
	FArenaSceneSubject Focus, Goal;
	TArray<FVector> Way;
	double NextWay = 0.0;
	bool bWasInAir = false, bJumpsAgain = false;
	/** Action_ShootTarget: so many shots are left (negative: it doesn't shoot), and which button. */
	int32 Shots = -1;
	uint8 ShootMode = 0;
	int32 ShotsBefore = 0;
	bool bShooting = false;
	FDelegateHandle Listening;

	void OnEvent(FName Name, AActor* Other, APawn* Instigator, bool bTrigger);
	void Run();
	/** True: the script waits for its end. */
	bool Begin(const FArenaScriptedAction& Action);
	void Done();
	bool IsTurned() const;
	FRotator GetWantedTurn() const;
	void TickMove();
	void TickShots();
	void Wake();
	AArenaCharacter* GetFigure() const;
};
