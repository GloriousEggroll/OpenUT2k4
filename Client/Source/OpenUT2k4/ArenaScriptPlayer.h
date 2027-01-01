#pragma once

#include "CoreMinimal.h"
#include "ArenaNodeMap.h"
#include "ArenaPawnMarks.h"
#include "ArenaScriptCanvas.h"

#if OPENUT2K4_USCRIPT_ENABLED

#include "UScript/UScriptCore.h"
#include "UScript/UScriptRuntime.h"

class APlayerController;
class FUSWorld;
class UCanvas;

/**
 * The local player's end of a world of UT2004's scripts: the viewport with its canvas, its interactions and its console, and the HUD
 * that draws through them. On servers the actors of that world are the server's (Net/UE2NetScriptHUD), in own games they stand for
 * ours (ArenaScriptHUD).
 */
class FArenaScriptPlayer
{
public:
	static void SetObj(FUSObject* O, const TCHAR* Name, FUSObject* V);
	static FUSObject* GetObj(const FUSObject* O, const TCHAR* Name);

protected:
	FArenaScriptPlayer() = default;
	~FArenaScriptPlayer() = default;

	FArenaScriptCanvas Backend;
	/** The LevelInfo. */
	FUSObject* Level = nullptr;
	FUSObject* CanvasObj = nullptr;
	/** The viewport (Engine.Viewport), whose Actor is the player's controller. */
	FUSObject* PlayerObj = nullptr;
	FUSObject* InteractionMaster = nullptr;

	template <typename T>
	static T* PropPtr(FUSObject* O, const TCHAR* Name)
	{
		FUSProperty* P = O && O->Data ? O->FindProperty(FName(Name)) : nullptr;
		return P && P->ElementSize >= int32(sizeof(T)) ? reinterpret_cast<T*>(O->Data + P->Offset) : nullptr;
	}
	/** Calls one of its script functions. False: it has none of that name. */
	static bool CallWith(FUSObject* Obj, const TCHAR* Name, TFunctionRef<void(FUSParms&)> Fill);

	// ---- weapons ----
	static FUSObject* FireModeOf(FUSObject* W, int32 Fm);
	/** Weapon.InitWeaponFires, which is native: a weapon's fire modes, and its ammo classes by them. */
	void InitWeaponFires(FUSObject* Weapon);

	// ---- voice chat ----
	/**
	 * The channels of voice chat as UT2004's scripts know them (VoiceChatReplicationInfo with a VoiceChatRoom for each), from which the HUD
	 * and the menus tell who is where; and what the HUD shows of who speaks. Every frame, with what the game has said about its players.
	 * bJoined: on a server, whose channels are entered as the player's settings have it (xPlayer.RegisterVoiceChat).
	 */
	void TickVoice(FUSObject* PC, FUSObject* Hud, FUSObject* Info, FUSObject* GRI, TConstArrayView<FUSObject*> PRIs, bool bJoined);
	/** A player's info goes. */
	void ForgetVoice(FUSObject* PRI);
	FUSObject* VoiceInfo = nullptr;
	TSet<FUSObject*> VoiceOf;
	FUSObject* VoicePlayer = nullptr;

	// ---- the viewport ----
	/** Makes canvas, viewport, client and interactions, and the engine that they belong to, which it returns. */
	FUSObject* MakeViewport(FUSWorld& World, FUSObject* EntryLevel);
	/**
	 * Player.Console, as UE2's engine makes it for the viewport: the class UT2004.ini names ([Engine.Engine] Console,
	 * XInterface.ExtendedConsole), added to the InteractionMaster's global interactions, with its ViewportOwner and
	 * InteractionMaster.Console set. Mods' menus use it: UT2Vote's map vote sends its vote and runs its commands through
	 * PlayerOwner().Player.Console.DelayedConsoleCommand (Console.Tick runs them through the controller's ConsoleCommand)
	 * and closes the typing line with TypingClose / ConsoleClose. Only ticked (keys, messages and drawing stay ours).
	 */
	void EnsureConsole();
	/**
	 * InteractionMaster.Process_PostRender / Process_Tick over the viewport's interactions; with bGlobal over the
	 * InteractionMaster's global ones (the console) instead.
	 */
	void ProcessInteractions(const TCHAR* Event, FUSObject* CanvasArg, float DeltaSeconds, bool bGlobal = false);

public:
	/** The channel that the player speaks on; empty: none. */
	static FString GetVoiceChannel(FUSObject* PC);

	// ---- Onslaught's map in the menu ----
	/** UT2K4Tab_OnslaughtMap.DrawMap and InternalOnPreDraw, with the HUD of an Onslaught game. False: there is none. */
	bool DrawNodeMap(FUSObject* PC, FUSObject* ScriptHud, UCanvas* Canvas, APlayerController* Native, FArenaNodeMap& Map);
	/** The node that was under the mouse then, if the player can begin there. */
	FUSObject* NodeUnderMouse = nullptr;
	/** The page's clicks on it (SelectClick, SpawnClick) as calls of the player's info, for a server. */
	bool AskForNode(FUSObject* PC, EArenaNodeChoice Choice);

	// ---- its speech menu ----
	/** ExtendedConsole.SpeechMenuToggle: opens it, or closes it. The voice and the gestures in it are those of the player's character. */
	void ToggleSpeechMenu();
	bool IsSpeechMenuOpen() const;
	/** Console.KeyEvent, with UE2's code of the key. True: the menu has taken it. */
	bool SpeechMenuKey(uint8 Key, bool bPressed);
	/** The console's PostRender, which draws nothing but that menu. */
	void DrawSpeechMenu(UCanvas* Canvas, APlayerController* Native);

protected:
	/** The voice of a player: what SpeciesType.Setup gives him when his pawn puts its figure on. */
	void GiveVoice(FUSObject* PRI);
	/** The gestures of his species, from there, too. */
	void GiveTaunts(FUSObject* Pawn, FUSObject* PRI);

	// ---- the HUD ----
	/** LevelInfo's clock: UE2 sets it from the system's time every tick. */
	static void SetClock(FUSObject* LevelInfo);
	/** The settings that UT2004's HUD and weapons keep a copy of: its settings pages write into both, the class and what is there already. */
	void TakeSettings(FUSObject* ScriptHud);
	/** What the player writes, for HUD.DrawTypingPrompt: the line itself is ours (ArenaChat.h). A script that closes the console's closes ours. */
	void SyncTyping();

	struct FHudFrame
	{
		int32 Draws = 0;
		bool bError = false;
		/** It is told to show nothing: that is not a failure. */
		bool bHidden = false;
		uint64 Tokens = 0;
		double Seconds = 0.0;

		bool IsShown() const { return (Draws > 0 || bHidden) && !bError; }
	};
	/**
	 * HUD.PostRender: the scoreboard or the HUD, the HUD's overlays and the controller's, then the viewport's interactions. First: what is
	 * drawn below all that.
	 */
	FHudFrame DrawHud(FUSObject* PC, FUSObject* ScriptHud, UCanvas* Canvas, APlayerController* Native, bool bShowScores, TFunctionRef<void()> First);
	/**
	 * PlayerController.PlayerCalcView from behind, of an actor that is no pawn: what the camera turns around, how the actor itself is turned, and
	 * how far away the camera is.
	 */
	static bool GetViewOf(FUSObject& O, FVector& OutPivot, FRotator& OutLook, double& OutDistance);
	/** What UT2004 draws over the pawns that are to be seen, beneath the HUD. Those with bScriptPostRender do it by script (Mutant's bottom feeder, frozen team mates of mods). */
	void MarkPawns(FUSObject* PC, TConstArrayView<ArenaPawnMarks::FPawn> Pawns);
	/** PostRender2D of a pawn or a projectile there (cm): it draws where the top of its cylinder is on the screen. */
	void MarkItself(FUSObject* Actor, const FVector& Place);

	/**
	 * Script may keep this world's objects in class defaults (default.X = ...; HUD fonts are placeholders, but a mod can store its settings
	 * object or an actor): those references are cleared before the world goes, like UE2's garbage collection would.
	 */
	static void ClearDefaultsRefs(FUSWorld& World);

private:
	void InitCanvasFonts();

	const FUSObject* SettingsHud = nullptr;
	float SettingsScale = 0.f;
	uint32 SettingsRevision = 0;
	bool bToldTyping = false;
};

#endif // OPENUT2K4_USCRIPT_ENABLED
