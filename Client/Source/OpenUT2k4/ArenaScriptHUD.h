#pragma once

#include "CoreMinimal.h"
#include "ArenaMessages.h"
#include "ArenaNodeMap.h"
#include "Subsystems/WorldSubsystem.h"
#include "ArenaScriptHUD.generated.h"

class AHUD;
class UCanvas;

/**
 * UT2004's own HUD and scoreboard in our own games: the scripts of its game classes draw them (HudCDeathMatch, HudCCaptureTheFlag,
 * HUD_Assault ..., ScoreBoardTeamDeathMatch ...), which the player's game files hold. They see the match as actors of UT2004 that stand
 * for ours: the game's and the players' info, controllers, pawns, weapons, flags, points, objectives. Those get their values from ours
 * each frame and run no code; what the HUD makes for itself does. On UT2004's servers the actors are the server's (Net/UE2NetScriptHUD.h).
 *
 * They also tell the player what happens, in UT2004's words and with its announcer (ArenaMessages.h).
 *
 * Whatever the scripts can't draw is left to our own HUD (ArenaHUDUT.cpp): without the script packages, in modes that need a map of
 * UT2004 on one of ours, and after repeated errors.
 */
UCLASS()
class OPENUT2K4_API UArenaScriptHUD : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Null on a server of UT2004, which has its own. */
	static UArenaScriptHUD* Get(const UObject* WorldContext);

	struct FResult
	{
		bool bHud = false;
		bool bScoreboard = false;
	};
	/** HUD.PostRender. bShowScores: the player wants to see the scoreboard. */
	FResult Draw(AHUD* Hud, UCanvas* Canvas, bool bShowScores);

	/** The scripts tell the player what happens, or will as soon as the player is there. */
	bool Tells() const;
	/** A function of the player's controller, which the game calls (ArenaMessages::Call). Until the scripts are ready it is kept for them. */
	void Call(const FString& Function, const TArray<ArenaMessages::FValue>& Values);
	/** What of the map is shown at the end, seen from behind (FArenaScriptPlayer::GetViewOf). False: UT2004 has nothing for that actor. */
	bool FindView(const AActor& Of, FVector& OutPivot, FRotator& OutLook, double& OutDistance) const;
	/** HUD.DisplayHit: the player has been hit from there. */
	void ShowHit(const FVector& From, float Damage, const FString& DamageType);

	/** The speech menu of UT2004's console (FArenaScriptPlayer); key: UE2's code. */
	void ToggleSpeechMenu();
	bool IsSpeechMenuOpen() const;
	bool SpeechMenuKey(uint8 Key, bool bPressed);
	void DrawSpeechMenu(AHUD* Hud, UCanvas* Canvas);

	/** Onslaught's map in the menu. False: UT2004's scripts can't draw it. */
	bool DrawNodeMap(AHUD* Hud, UCanvas* Canvas, FArenaNodeMap& Map);
	/** FArenaNodeMap::Under, Selected */
	class AArenaONS_PowerNode* NodeOf(const void* Its) const;
	/** The player has clicked on the node that was under the mouse. False: there was none for that. */
	bool ChooseNode(EArenaNodeChoice Choice);

	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

private:
	class FScripts;
	TSharedPtr<FScripts> Scripts;
	bool bTried = false;

	struct FCall
	{
		FString Function;
		TArray<ArenaMessages::FValue> Values;
	};
	TArray<FCall> Waiting;
};
