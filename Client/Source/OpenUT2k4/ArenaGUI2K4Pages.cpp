#include "ArenaGUI2K4Pages.h"
#include "ScriptServer/ArenaScriptHost.h"
#include "Algo/AnyOf.h"
#include "ArenaSPData.h"
#include "OpenUT2k4.h"
#include "ArenaCacheRecords.h"
#include "ArenaContent.h"
#include "ArenaRuntimeMap.h"
#include "ArenaDisplay.h"
#include "ArenaGameRules.h"
#include "ArenaGraphicsQuality.h"
#include "ArenaLevelBuilder.h"
#include "ArenaLocalMessages.h"
#include "ArenaRayTracing.h"
#include "ArenaUpscalerSettings.h"
#include "ArenaUserSettings.h"
#include "UScript/ArenaUScript.h"
#include "ArenaPlayerSettingsTab.h"
#include "ArenaWeaponSettingsTab.h"
#include "ArenaPlayerController.h"

#include "Engine/Engine.h"
#include "ArenaVoiceCodec.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

using namespace ArenaGUI2K4;
using namespace ArenaGUI2K4Pages;
using namespace ArenaCacheRecords;

namespace ArenaGUI2K4PagesLocal
{
	FString InstallSystemDir()
	{
		const FString Install = ArenaContent::FindUT2004Install();
		return Install.IsEmpty() ? FString() : Install / TEXT("System");
	}

	// ---- settings model: our UArenaUserSettings rows in the UT2K4SettingsPage tabs ----
	enum class EKind : uint8 { Check, Combo, Slider, Spinner, FPSLimit, Name, StatsName, StatsPassword, Text };
	enum ETab : int32 { TabDisplay, TabAudio, TabPlayer, TabGame, TabInput, TabWeapons, TabHUD, TabGraphics, NumTabs };

	struct FRow
	{
		FName Id;
		int32 Tab = TabDisplay;
		/** section index inside the tab (see TabSections) */
		int32 Section = 0;
		EKind Kind = EKind::Spinner;
		/** stock caption (GUI2K4.int section / key) used when it fits our setting */
		const TCHAR* LocSection = nullptr;
		const TCHAR* LocKey = nullptr;
		/** position inside its section (stable sort; Brightness after the display mode rows) */
		int32 Order = 0;
	};

	/** Our rows by tab. Unknown ids (rows added later) go to Display / Options as spinners. */
	TArray<FRow> BuildRows()
	{
		TArray<FRow> Rows;
		for (const FName& Id : UArenaUserSettings::GetAdjustableSettingIds())
		{
			FRow R;
			R.Id = Id;
			const FString S = Id.ToString();
			if (S == TEXT("Monitor"))             { R.Tab = TabDisplay; R.Section = 0; R.Kind = EKind::Combo; }
			else if (S == TEXT("WindowMode") || S == TEXT("Resolution")) { R.Tab = TabDisplay; R.Section = 0; R.Kind = EKind::Spinner;
				R.LocSection = TEXT("UT2K4Tab_DetailSettings"); R.LocKey = S == TEXT("Resolution") ? TEXT("VideoResolution.Caption") : nullptr; }
			else if (S == TEXT("VSync")) { R.Tab = TabDisplay; R.Section = 4; R.Kind = EKind::Check; }
			else if (S.EndsWith(TEXT("FPSLimit"))) { R.Tab = TabDisplay; R.Section = 4; R.Kind = EKind::FPSLimit; }
			else if (S == TEXT("DoubleTapDodge")) { R.Tab = TabInput; R.Section = 1; R.Kind = EKind::Check; }
			else if (S == TEXT("DodgeTapTime")) { R.Tab = TabInput; R.Section = 1; R.Kind = EKind::Spinner; }
			else if (S == TEXT("WeaponViewShake")) { R.Tab = TabGame; R.Section = 1; R.Kind = EKind::Check; }
			else if (S == TEXT("PerformanceOverlay")) { R.Tab = TabHUD; R.Section = 0; R.Kind = EKind::Check; }
			else if (S == TEXT("Foliage"))        { R.Tab = TabGraphics; R.Kind = EKind::Check; R.Order = 1; R.LocSection = TEXT("UT2K4Tab_DetailSettings"); R.LocKey = TEXT("DetailDecoLayers.Caption"); }
			else if (S.StartsWith(TEXT("HDR")))   { R.Tab = TabDisplay; R.Section = 3; R.Kind = EKind::Spinner; }
			else if (S == TEXT("Brightness"))     { R.Tab = TabDisplay; R.Section = 0; R.Kind = EKind::Slider; R.Order = 10; R.LocSection = TEXT("UT2K4Tab_DetailSettings"); R.LocKey = TEXT("BrightnessSlider.Caption"); }
			else if (S == TEXT("RayTracing"))     { R.Tab = TabDisplay; R.Section = 1; R.Kind = EKind::Combo; }
			else if (S == TEXT("FullRayTracing")) { R.Tab = TabDisplay; R.Section = 1; R.Kind = EKind::Check; }
			else if (S == TEXT("Upscaler"))       { R.Tab = TabDisplay; R.Section = 1; R.Kind = EKind::Combo; }
			else if (S == TEXT("UpscalerQuality")){ R.Tab = TabDisplay; R.Section = 1; R.Kind = EKind::Combo; }
			else if (S == TEXT("FSRSharpness"))   { R.Tab = TabDisplay; R.Section = 1; R.Kind = EKind::Slider; }
			else if (S == TEXT("LowLatency"))     { R.Tab = TabDisplay; R.Section = 1; R.Kind = EKind::Check; }
			else if (S == TEXT("Volume"))         { R.Tab = TabAudio; R.Section = 0; R.Kind = EKind::Slider; }
			else if (S == TEXT("MusicVolume"))    { R.Tab = TabAudio; R.Section = 0; R.Kind = EKind::Slider; R.LocSection = TEXT("UT2K4Tab_AudioSettings"); R.LocKey = TEXT("AudioMusicVolume.Caption"); }
			else if (S == TEXT("FOV"))            { R.Tab = TabPlayer; R.Section = 1; R.Kind = EKind::Slider; R.LocSection = TEXT("UT2K4Tab_PlayerSettings"); R.LocKey = TEXT("PlayerFOV.Caption"); }
			else if (S == TEXT("Sensitivity"))    { R.Tab = TabInput; R.Section = 0; R.Kind = EKind::Spinner; R.LocSection = TEXT("UT2K4Tab_IForceSettings"); R.LocKey = TEXT("InputMouseSensitivity.Caption"); }
			else if (S == TEXT("InvertY"))        { R.Tab = TabInput; R.Section = 0; R.Kind = EKind::Check; R.LocSection = TEXT("UT2K4Tab_IForceSettings"); R.LocKey = TEXT("InputInvertMouse.Caption"); }
			else if (S.StartsWith(TEXT("HUD")))   { R.Tab = TabHUD; R.Section = 0; R.Kind = EKind::Spinner; } // HUD Scale, HUD Width (hud agent)
			else                                  { R.Tab = TabDisplay; R.Section = 1; R.Kind = EKind::Spinner; }
			Rows.Add(R);
		}
		for (const ArenaGraphicsQuality::FOption& Option : ArenaGraphicsQuality::Options())
		{
			FRow& R = Rows.AddDefaulted_GetRef();
			R.Id = Option.Id;
			R.Tab = TabGraphics;
			R.Kind = EKind::Combo;
		}
		// voice chat (GUI2K4.VoiceChatConfig, and the switch of the Audio tab)
		const struct { const TCHAR* Id; EKind Kind; const TCHAR* LocSection; const TCHAR* LocKey; } VoiceRows[] = {
			{ TEXT("VoiceChat"), EKind::Check, TEXT("UT2K4Tab_AudioSettings"), TEXT("EnableVoiceChat.Caption") },
			{ TEXT("VoiceVolume"), EKind::Slider, TEXT("VoiceChatConfig"), TEXT("VoiceVolume.Caption") },
			{ TEXT("VoiceQuality"), EKind::Combo, TEXT("VoiceChatConfig"), TEXT("VoiceQuality.Caption") },
			{ TEXT("VoiceQualityLAN"), EKind::Combo, TEXT("VoiceChatConfig"), TEXT("VoiceQualityLAN.Caption") },
			{ TEXT("VoicePassword"), EKind::Text, TEXT("VoiceChatConfig"), TEXT("ChatPasswordEdit.Caption") },
			{ TEXT("VoiceJoinPublic"), EKind::Check, TEXT("VoiceChatConfig"), TEXT("AutoJoinPublic.Caption") },
			{ TEXT("VoiceJoinLocal"), EKind::Check, TEXT("VoiceChatConfig"), TEXT("AutoJoinLocal.Caption") },
			{ TEXT("VoiceJoinTeam"), EKind::Check, TEXT("VoiceChatConfig"), TEXT("AutoJoinTeam.Caption") },
			{ TEXT("VoiceAutoSpeak"), EKind::Check, TEXT("VoiceChatConfig"), TEXT("AutoSpeakCheckbox.Caption") },
			{ TEXT("VoiceDefaultChannel"), EKind::Text, TEXT("VoiceChatConfig"), TEXT("DefaultActiveChannelEditBox.Caption") } };
		for (int32 i = 0; i < UE_ARRAY_COUNT(VoiceRows); ++i)
		{
			FRow& R = Rows.AddDefaulted_GetRef();
			R.Id = FName(VoiceRows[i].Id);
			R.Tab = TabAudio;
			R.Section = i < 5 ? 1 : 2;
			R.Kind = VoiceRows[i].Kind;
			R.LocSection = VoiceRows[i].LocSection;
			R.LocKey = VoiceRows[i].LocKey;
		}
		FRow Name;
		Name.Id = FName(TEXT("PlayerName"));
		Name.Tab = TabPlayer;
		Name.Section = 1;
		Name.Kind = EKind::Name;
		Name.LocSection = TEXT("UT2K4Tab_PlayerSettings");
		Name.LocKey = TEXT("PlayerName.Caption");
		Rows.Insert(Name, 0);
		// Game tab, "Stats" (UT2K4Tab_GameSettings: Track Stats, UserName, Password); stored in UArenaUserSettings only
		const struct { const TCHAR* Id; EKind Kind; const TCHAR* LocKey; } StatsRows[] = {
			{ TEXT("TrackStats"), EKind::Check, TEXT("OnlineTrackStats.Caption") },
			{ TEXT("StatsUsername"), EKind::StatsName, TEXT("OnlineStatsName.Caption") },
			{ TEXT("StatsPassword"), EKind::StatsPassword, TEXT("OnlineStatsPW.Caption") } };
		for (const auto& Sr : StatsRows)
		{
			FRow R;
			R.Id = FName(Sr.Id);
			R.Tab = TabGame;
			R.Section = 0;
			R.Kind = Sr.Kind;
			R.LocSection = TEXT("UT2K4Tab_GameSettings");
			R.LocKey = Sr.LocKey;
			Rows.Add(R);
		}
		Rows.StableSort([](const FRow& A, const FRow& B) { return A.Order < B.Order; });
		return Rows;
	}

	/** The words of voice chat's rows where UT2004's files don't have them. */
	const TCHAR* VoiceWords(FName Id, bool bHint)
	{
		static const struct { const TCHAR* Id; const TCHAR* Label; const TCHAR* Hint; } Words[] = {
			{ TEXT("VoiceChat"), TEXT("Enable Voice Chat"), TEXT("Talk with other players through your microphone, which is only on while you hold a key to talk.") },
			{ TEXT("VoiceVolume"), TEXT("Voice Chat Volume"), TEXT("Adjusts the volume of other players' voice chat communication.") },
			{ TEXT("VoiceQuality"), TEXT("Internet Quality"), TEXT("Determines the codec used to transmit voice chat to and from internet servers.") },
			{ TEXT("VoiceQualityLAN"), TEXT("LAN Quality"), TEXT("Determines the codec used to transmit voice chat to and from LAN servers.") },
			{ TEXT("VoicePassword"), TEXT("Chat Password"), TEXT("Set a password on your personal chat room to limit who is allowed to join") },
			{ TEXT("VoiceJoinPublic"), TEXT("Autojoin Public Channel"), TEXT("Automatically join the 'Public' channel upon connecting to a server.") },
			{ TEXT("VoiceJoinLocal"), TEXT("Autojoin Local Channel"), TEXT("Automatically join the 'Local' channel upon connecting to a server.") },
			{ TEXT("VoiceJoinTeam"), TEXT("Autojoin Team Channel"), TEXT("Automatically join the 'Team' channel upon connecting to a server.") },
			{ TEXT("VoiceAutoSpeak"), TEXT("Auto-select Active Channel"), TEXT("Speak on a channel as soon as you join a server.") },
			{ TEXT("VoiceDefaultChannel"), TEXT("Default Channel Name"), TEXT("The channel to speak on when you join a server; empty for the usual one of the game type.") } };
		for (const auto& Its : Words)
		{
			if (Id == FName(Its.Id))
			{
				return bHint ? Its.Hint : Its.Label;
			}
		}
		return nullptr;
	}

	FString RowLabel(const FRow& R)
	{
		if (const ArenaGraphicsQuality::FOption* Option = ArenaGraphicsQuality::Find(R.Id))
		{
			return Option->Label;
		}
		const FString S = R.Id.ToString();
		const TCHAR* const Voice = VoiceWords(R.Id, false);
		const FString Ours = Voice ? FString(Voice) : R.Kind == EKind::Name ? FString(TEXT("Player Name"))
			: S == TEXT("TrackStats") ? FString(TEXT("Track Stats"))
			: S == TEXT("StatsUsername") ? FString(TEXT("UserName"))
			: S == TEXT("StatsPassword") ? FString(TEXT("Password"))
			: UArenaUserSettings::GetSettingLabel(R.Id);
		return R.LocKey ? Loc(TEXT("GUI2K4"), R.LocSection, R.LocKey, Ours) : Ours;
	}

	FString RowHint(const FRow& R)
	{
		if (const TCHAR* const Words = VoiceWords(R.Id, true))
		{
			return Words;
		}
		if (const ArenaGraphicsQuality::FOption* Option = ArenaGraphicsQuality::Find(R.Id))
		{
			return Option->Hint;
		}
		const FString S = R.Id.ToString();
		if (S == TEXT("PlayerName")) return TEXT("The name other players see in the match");
		if (S == TEXT("TrackStats")) return Loc(TEXT("GUI2K4"), TEXT("UT2K4Tab_GameSettings"), TEXT("OnlineTrackStats.Hint"),
			TEXT("Enable this option to join the online ranking system."));
		if (S == TEXT("StatsUsername")) return Loc(TEXT("GUI2K4"), TEXT("UT2K4Tab_GameSettings"), TEXT("OnlineStatsName.Hint"),
			TEXT("Please select a name to use for UT Stats!"));
		if (S == TEXT("StatsPassword")) return Loc(TEXT("GUI2K4"), TEXT("UT2K4Tab_GameSettings"), TEXT("OnlineStatsPW.Hint"),
			TEXT("Please select a password that will secure your UT Stats!"));
		if (S == TEXT("Monitor")) return TEXT("Which display the full screen game uses");
		if (S == TEXT("Brightness")) return TEXT("Overall brightness of the game view");
		if (S == TEXT("RayTracing")) return TEXT("Hardware ray traced lighting (Lumen); Auto uses it on a capable graphics card");
		if (S == TEXT("FullRayTracing")) return TEXT("Ray traced lights, shadows and reflections on top of ray traced lighting");
		if (S == TEXT("Upscaler")) return TEXT("How the image is rendered and reconstructed at your screen resolution");
		if (S == TEXT("UpscalerQuality")) return TEXT("Render resolution of the upscaler: higher quality costs performance");
		if (S == TEXT("FSRSharpness")) return TEXT("Sharpening applied after FSR upscaling");
		if (S == TEXT("LowLatency")) return TEXT("Reduces input lag; may need a restart to take effect");
		if (S == TEXT("Volume")) return TEXT("Master volume of all game sound");
		if (S == TEXT("MusicVolume")) return TEXT("Volume of the background music");
		if (S == TEXT("FOV")) return TEXT("Horizontal field of view in degrees");
		if (S == TEXT("Sensitivity")) return TEXT("Mouse look speed in game");
		if (S == TEXT("InvertY")) return TEXT("Moving the mouse forward looks down");
		if (S == TEXT("VSync")) return TEXT("Synchronize presentation with the display refresh");
		if (S.EndsWith(TEXT("FPSLimit"))) return TEXT("Enter 20 to 1000 FPS, or 0 for unlimited.");
		if (S == TEXT("DoubleTapDodge")) return TEXT("Tap a direction twice to dodge");
		if (S == TEXT("DodgeTapTime")) return TEXT("Maximum time between directional taps");
		if (S == TEXT("WeaponViewShake")) return TEXT("Allow the weapon to shake the view when firing");
		if (S == TEXT("PerformanceOverlay")) return TEXT("Show FPS, 1% low, CPU and GPU load, and the game's RAM use");
		if (S == TEXT("Foliage")) return Loc(TEXT("GUI2K4"), TEXT("UT2K4Tab_DetailSettings"), TEXT("DetailDecoLayers.Hint"), TEXT("Enables grass and other decorative foliage."));
		if (S == TEXT("WindowMode")) return TEXT("Full screen, borderless or windowed");
		if (S == TEXT("Resolution")) return TEXT("Screen resolution of the game");
		if (S.StartsWith(TEXT("HDR"))) return TEXT("High dynamic range output for HDR displays");
		return UArenaUserSettings::GetSettingLabel(R.Id);
	}

	int32 NumChoices(FName Id)
	{
		if (ArenaGraphicsQuality::Find(Id)) return ArenaGraphicsQuality::NumLevels;
		const FString S = Id.ToString();
		if (S == TEXT("Monitor")) return ArenaDisplay::NumChoices();
		if (S == TEXT("RayTracing")) return ArenaRayTracing::NumChoices;
		if (S == TEXT("Upscaler")) return ArenaUpscalerSettings::NumUpscalers;
		if (S == TEXT("UpscalerQuality")) return ArenaUpscalerSettings::NumQualities;
		if (S.StartsWith(TEXT("VoiceQuality"))) return 2;
		return 0;
	}

	FString ChoiceText(FName Id, int32 I)
	{
		if (ArenaGraphicsQuality::Find(Id)) return ArenaGraphicsQuality::Label(I);
		const FString S = Id.ToString();
		if (S == TEXT("Monitor")) return ArenaDisplay::GetChoiceName(I);
		if (S == TEXT("RayTracing")) return ArenaRayTracing::GetChoiceText(I);
		if (S == TEXT("Upscaler")) return ArenaUpscalerSettings::GetUpscalerText(I);
		if (S == TEXT("UpscalerQuality")) return ArenaUpscalerSettings::GetQualityText(I);
		if (S.StartsWith(TEXT("VoiceQuality"))) return I == 0 ? TEXT("Less Bandwidth") : TEXT("Better Quality");
		return FString();
	}

	int32 GetChoice(FName Id)
	{
		const UArenaUserSettings* U = UArenaUserSettings::Get();
		if (const ArenaGraphicsQuality::FOption* Option = ArenaGraphicsQuality::Find(Id))
		{
			return ArenaGraphicsQuality::Clamp(U->*Option->Member);
		}
		const FString S = Id.ToString();
		if (S == TEXT("Monitor")) return U->Monitor;
		if (S == TEXT("RayTracing")) return U->RayTracing;
		if (S == TEXT("Upscaler")) return U->Upscaler;
		if (S == TEXT("UpscalerQuality")) return U->UpscalerQuality;
		if (S.StartsWith(TEXT("VoiceQuality"))) return ArenaVoiceCodec::FromName(S == TEXT("VoiceQuality") ? U->VoiceCodec : U->VoiceLANCodec) == EArenaVoiceCodec::Wide ? 1 : 0;
		return 0;
	}

	/** Sets a choice and applies it the way UArenaUserSettings::ChangeSetting does for that row. */
	void SetChoice(FName Id, int32 I)
	{
		UArenaUserSettings* U = UArenaUserSettings::Get();
		if (const ArenaGraphicsQuality::FOption* Option = ArenaGraphicsQuality::Find(Id))
		{
			int32& Value = U->*Option->Member;
			if (Value != I)
			{
				Value = ArenaGraphicsQuality::Clamp(I);
				U->Save();
				ArenaGraphicsQuality::RequestApply();
			}
			return;
		}
		const FString S = Id.ToString();
		if (S == TEXT("Monitor")) { U->Monitor = I; U->Save(); ArenaDisplay::Apply(); }
		else if (S == TEXT("RayTracing")) { U->RayTracing = I; U->Save(); ArenaRayTracing::Apply(); }
		else if (S == TEXT("Upscaler")) { U->Upscaler = I; U->Save(); ArenaUpscalerSettings::Apply(); }
		else if (S == TEXT("UpscalerQuality")) { U->UpscalerQuality = I; U->Save(); ArenaUpscalerSettings::Apply(); }
		else if (S.StartsWith(TEXT("VoiceQuality")))
		{
			(S == TEXT("VoiceQuality") ? U->VoiceCodec : U->VoiceLANCodec) = ArenaVoiceCodec::GetName(I == 0 ? EArenaVoiceCodec::Narrow : EArenaVoiceCodec::Wide);
			U->Save();
		}
	}

	/** The bit of UArenaUserSettings::VoiceAutoJoin of one of its rows. */
	int32 VoiceChannelOf(FName Id)
	{
		return Id == FName(TEXT("VoiceJoinPublic")) ? 1 : Id == FName(TEXT("VoiceJoinLocal")) ? 2 : Id == FName(TEXT("VoiceJoinTeam")) ? 4 : 0;
	}

	bool GetCheck(FName Id)
	{
		const UArenaUserSettings* U = UArenaUserSettings::Get();
		const FString S = Id.ToString();
		if (S == TEXT("InvertY")) return U->bInvertY;
		if (S == TEXT("VSync")) return U->bVSync;
		if (S == TEXT("DoubleTapDodge")) return U->bDoubleTapDodge;
		if (S == TEXT("WeaponViewShake")) return U->bWeaponViewShake;
		if (S == TEXT("PerformanceOverlay")) return U->bShowPerformanceOverlay;
		if (S == TEXT("Foliage")) return U->bFoliage;
		if (S == TEXT("TrackStats")) return U->bTrackStats;
		if (S == TEXT("FullRayTracing")) return U->FullRayTracing != 0;
		if (S == TEXT("LowLatency")) return U->LowLatency != 0;
		if (S == TEXT("VoiceChat")) return U->bVoiceChat;
		if (S == TEXT("VoiceAutoSpeak")) return U->bVoiceAutoSpeak;
		if (const int32 Channel = VoiceChannelOf(Id)) return (U->VoiceAutoJoin & Channel) != 0;
		return false;
	}

	bool CheckEnabled(FName Id)
	{
		return Id != FName(TEXT("FullRayTracing")) || ArenaRayTracing::CanUseFull();
	}

	struct FSliderDef { float Min = 0.f, Max = 1.f, Step = 0.05f; };
	FSliderDef SliderDef(FName Id)
	{
		const FString S = Id.ToString();
		if (S == TEXT("Brightness")) return { UArenaUserSettings::MinBrightness, UArenaUserSettings::MaxBrightness, UArenaUserSettings::BrightnessStep };
		if (S == TEXT("FOV")) return { UArenaUserSettings::MinFOV, UArenaUserSettings::MaxFOV, 5.f };
		if (S == TEXT("FSRSharpness")) return { 0.f, 1.f, 0.1f };
		if (S == TEXT("VoiceVolume")) return { 1.f, 10.f, 1.f };
		return { 0.f, 1.f, 0.05f };
	}

	float* SliderValue(FName Id)
	{
		UArenaUserSettings* U = UArenaUserSettings::Get();
		const FString S = Id.ToString();
		if (S == TEXT("Brightness")) return &U->Brightness;
		if (S == TEXT("FOV")) return &U->FOV;
		if (S == TEXT("FSRSharpness")) return &U->FSRSharpness;
		if (S == TEXT("Volume")) return &U->Volume;
		if (S == TEXT("MusicVolume")) return &U->MusicVolume;
		if (S == TEXT("VoiceVolume")) return &U->VoiceChatVolume;
		return nullptr;
	}

	/** Applies a slider value while it moves (cheap); the release saves. */
	void ApplySlider(FName Id)
	{
		const FString S = Id.ToString();
		if (S == TEXT("Volume")) UArenaUserSettings::Get()->ApplyAudio();
		else if (S == TEXT("FSRSharpness")) ArenaUpscalerSettings::Apply();
	}

	/** DEFAULTS button: the values of UArenaUserSettings' initializers. */
	void ResetRow(const FRow& R)
	{
		if (ArenaGraphicsQuality::Find(R.Id))
		{
			SetChoice(R.Id, ArenaGraphicsQuality::High);
			return;
		}
		UArenaUserSettings* U = UArenaUserSettings::Get();
		const FString S = R.Id.ToString();
		if (S == TEXT("Sensitivity")) U->MouseSensitivity = 1.f;
		else if (S == TEXT("InvertY")) U->bInvertY = false;
		else if (S == TEXT("VSync")) U->bVSync = false;
		else if (S.EndsWith(TEXT("FPSLimit"))) { U->SetFPSLimit(R.Id, S == TEXT("MenuFPSLimit") ? UArenaUserSettings::DefaultMenuFPSLimit : 0); return; }
		else if (S == TEXT("DoubleTapDodge")) U->bDoubleTapDodge = true;
		else if (S == TEXT("DodgeTapTime")) U->DodgeTapTime = 0.25f;
		else if (S == TEXT("WeaponViewShake")) U->bWeaponViewShake = true;
		else if (S == TEXT("PerformanceOverlay")) U->bShowPerformanceOverlay = false;
		else if (S == TEXT("Foliage")) { if (!U->bFoliage) U->ChangeSetting(R.Id, 1); return; }
		else if (S == TEXT("FOV")) U->FOV = 100.f;
		else if (S == TEXT("Brightness")) U->Brightness = 0.f;
		else if (S == TEXT("Volume")) { U->Volume = 1.f; U->ApplyAudio(); }
		else if (S == TEXT("MusicVolume")) U->MusicVolume = 0.6f;
		else if (S == TEXT("VoiceChat")) U->bVoiceChat = true;
		else if (S == TEXT("VoiceVolume")) U->VoiceChatVolume = 4.f;
		else if (S == TEXT("VoiceQuality")) U->VoiceCodec = TEXT("CODEC_48NB");
		else if (S == TEXT("VoiceQualityLAN")) U->VoiceLANCodec = TEXT("CODEC_96WB");
		else if (S == TEXT("VoicePassword")) U->VoiceChatPassword.Reset();
		else if (S == TEXT("VoiceDefaultChannel")) U->VoiceDefaultChannel.Reset();
		else if (S == TEXT("VoiceAutoSpeak")) U->bVoiceAutoSpeak = true;
		else if (VoiceChannelOf(R.Id)) U->VoiceAutoJoin = 5;
		else if (S == TEXT("RayTracing")) { SetChoice(R.Id, 0); return; }
		else if (S == TEXT("FullRayTracing")) { if (U->FullRayTracing != 0) U->ChangeSetting(R.Id, 1); return; }
		else if (S == TEXT("Upscaler")) { SetChoice(R.Id, 0); return; }
		else if (S == TEXT("UpscalerQuality")) { SetChoice(R.Id, 0); return; }
		else if (S == TEXT("FSRSharpness")) { U->FSRSharpness = 0.2f; U->Save(); ArenaUpscalerSettings::Apply(); return; }
		else if (S == TEXT("LowLatency")) { if (U->LowLatency != 0) U->ChangeSetting(R.Id, 1); return; }
		else if (S == TEXT("Monitor")) { SetChoice(R.Id, 0); return; }
		else return;
		U->Save();
	}

	struct FSectionDef
	{
		/** GUI2K4.int section / key of the stock caption, our fallback */
		const TCHAR* LocSection;
		const TCHAR* LocKey;
		const TCHAR* Fallback;
		float L, T, W, H;
		bool bAlt = false;
	};
	/** UT2K4Tab_* section backgrounds (WinLeft, WinTop, WinWidth, WinHeight of the panel) */
	TArray<FSectionDef> TabSections(int32 Tab)
	{
		switch (Tab)
		{
		case TabDisplay: return {
			// sbSection1 "Resolution", sbSection2 "Options", sbSection3 "Gamma Test" (UT2K4Tab_DetailSettings)
			{ TEXT("UT2K4Tab_DetailSettings"), TEXT("sbSection1.Caption"), TEXT("Resolution"), 0.000948f, 0.012761f, 0.491849f, 0.32f },
			// (Options keeps its left / width; its lower part holds our HDR group)
			{ TEXT("UT2K4Tab_DetailSettings"), TEXT("sbSection2.Caption"), TEXT("Options"), 0.495826f, 0.012761f, 0.502751f, 0.62f },
			{ TEXT("UT2K4Tab_DetailSettings"), TEXT("sbSection3.Caption"), TEXT("Gamma Test"), 0.000948f, 0.71f, 0.491849f, 0.277989f },
			{ nullptr, nullptr, TEXT("HDR"), 0.495826f, 0.65f, 0.502751f, 0.337989f },
			{ nullptr, nullptr, TEXT("Frame Pacing"), 0.000948f, 0.345f, 0.491849f, 0.352f } };
		case TabGraphics: return {
			{ nullptr, nullptr, TEXT("Detail Settings"), 0.13f, 0.02f, 0.74f, 0.46f } };
		case TabAudio: return {
			// AudioBK1 "Sound Effects"
			{ TEXT("UT2K4Tab_AudioSettings"), TEXT("AudioBK1.Caption"), TEXT("Sound Effects"), 0.004063f, 0.017393f, 0.987773f, 0.24f },
			// VoiceChatConfig, a page of its own there
			{ nullptr, nullptr, TEXT("Voice Chat"), 0.004063f, 0.28f, 0.491849f, 0.44f },
			{ nullptr, nullptr, TEXT("Voice Channels"), 0.500000f, 0.28f, 0.491849f, 0.44f } };
		case TabPlayer: return {
			// PlayerBK1 "3D View", PlayerBK2 "Misc."
			{ TEXT("UT2K4Tab_PlayerSettings"), TEXT("PlayerBK1.Caption"), TEXT("Character"), 0.004063f, 0.017969f, 0.446758f, 0.963631f },
			{ TEXT("UT2K4Tab_PlayerSettings"), TEXT("PlayerBK2.Caption"), TEXT("Misc."), 0.463047f, 0.017969f, 0.531719f, 0.573006f } };
		case TabGame: return {
			// GameBK3 "Stats" (the tab's other sections have no settings of ours yet)
			{ TEXT("UT2K4Tab_GameSettings"), TEXT("GameBK3.Caption"), TEXT("Stats"), 0.014649f, 0.033853f, 0.449609f, 0.36f },
			{ nullptr, nullptr, TEXT("Gameplay"), 0.49f, 0.033853f, 0.495f, 0.26f } };
		case TabInput: return {
			// InputBK1 "Options"
			{ nullptr, nullptr, TEXT("Mouse and Keyboard"), 0.015f, 0.025f, 0.48f, 0.42f },
			{ nullptr, nullptr, TEXT("Dodge"), 0.51f, 0.025f, 0.475f, 0.34f } };
		case TabHUD: return {
			// GameBK "Options" (UT2K4Tab_HudSettings; its "Visuals" have no settings of ours yet)
			{ TEXT("UT2K4Tab_HudSettings"), TEXT("GameBK.Caption"), TEXT("Options"), 0.031797f, 0.057604f, 0.448633f, 0.901485f } };
		default: return {};
		}
	}
}

using namespace ArenaGUI2K4PagesLocal;

// =================================================================================================
// Localization, page frame
// =================================================================================================

FString ArenaGUI2K4Pages::LocArray(const TCHAR* Package, const TCHAR* Section, const TCHAR* Key, int32 Index, const FString& Fallback)
{
	FString Raw;
	if (!ArenaLocalMessages::Localize(Package, Section, Key, Raw))
	{
		return Fallback;
	}
	const TArray<FString> Parts = SplitTopLevel(Raw);
	return Parts.IsValidIndex(Index) && !Unquote(Parts[Index]).IsEmpty() ? Unquote(Parts[Index]) : Fallback;
}

FTabbedFrame ArenaGUI2K4Pages::TabbedPage(FGUI& G, uint32 Id, const FString& PageCaption, const TArray<FString>& Tabs, const TArray<FString>& Hints,
	int32& Active, double& TabChangedAt)
{
	FTabbedFrame F;
	G.PageBackground();
	const FString TabCaption = Tabs.IsValidIndex(Active) ? Tabs[Active] : FString();
	// UT2K4GamePageBase.InternalOnChange: t_Header.SetCaption(PageCaption @ "|" @ Tab.Caption)
	const FRect Header = G.Header(TabCaption.IsEmpty() ? PageCaption : PageCaption + TEXT(" | ") + TabCaption);
	const FRect Page = G.Page();
	// PageTabs: WinLeft 0.01, WinWidth 0.98, TabHeight 0.04, docked under the header
	const FRect TabsR(Page.X + Page.W * 0.01f, Header.B(), Page.W * 0.98f, Page.H * 0.04f);
	if (G.Tabs(Id, TabsR, Tabs, Hints, Active))
	{
		F.bTabChanged = true;
		TabChangedAt = G.Time();
	}
	// ButtonFooter at the bottom (WinHeight 0.04); the tab's hint shows in it for a while after a change
	const FString FooterText = (G.Time() - TabChangedAt < 4.0 && Hints.IsValidIndex(Active)) ? Hints[Active] : FString();
	F.Footer = G.Footer(FooterText);
	// (54.0 to 692.2 of 720 lines)
	F.Panel = FRect(TabsR.X, TabsR.B() + G.L(0.2f), TabsR.W, Page.H * 0.96f - TabsR.B() + G.L(0.8f));
	return F;
}

int32 ArenaGUI2K4Pages::FooterButtons(FGUI& G, const FRect& Footer, const TArray<FString>& Captions, const TArray<FString>& Hints, const TArray<bool>& Enabled)
{
	// ButtonFooter: bFixedWidth (longest caption), Padding 0.14, Margin 0.005, Alignment right, bFullHeight, in their TabOrder.
	// The buttons always stay inside the 4:3 page: when the fixed width does not fit (long captions such as REMOVE
	// FAVORITE), each button takes its own caption's width (ButtonFooter without bFixedWidth), then the small font,
	// and as a last resort the widths are scaled down to the page.
	const FStyle& S = GetStyle(TEXT("FooterButton"));
	const FRect Page = G.Page();
	const float Avail = Page.W * 0.995f;
	const int32 Num = Captions.Num();
	if (Num == 0)
	{
		return INDEX_NONE;
	}
	EFontScale Scale = EFontScale::Medium;
	TArray<float> Widths;
	auto Measure = [&](EFontScale InScale, bool bFixed) -> float
	{
		const FFontRef F = G.StyleFont(S, EMenuState::Blurry, InScale);
		Widths.Reset();
		float Longest = 0.f;
		for (const FString& C : Captions)
		{
			const float W = G.TextSize(F, C).X * 1.14f;
			Widths.Add(W);
			Longest = FMath::Max(Longest, W);
		}
		float Total = 0.f;
		for (float& W : Widths)
		{
			W = bFixed ? Longest : W;
			Total += W;
		}
		return Total;
	};
	float Total = Measure(EFontScale::Medium, true);
	if (Total > Avail)
	{
		Total = Measure(EFontScale::Medium, false);
	}
	if (Total > Avail)
	{
		Scale = EFontScale::Small;
		Total = Measure(EFontScale::Small, false);
	}
	if (Total > Avail)
	{
		for (float& W : Widths)
		{
			W *= Avail / Total;
		}
		Total = Avail;
	}
	float X = Page.R() - Page.W * 0.0025f - Total;
	int32 Clicked = INDEX_NONE;
	for (int32 i = 0; i < Num; ++i)
	{
		const bool bEnabled = !Enabled.IsValidIndex(i) || Enabled[i];
		if (G.Button(FGUI::Id(TEXT("FooterBtn"), i), FRect(X, Footer.Y, Widths[i], Footer.H), TEXT("FooterButton"), Captions[i],
			Hints.IsValidIndex(i) ? Hints[i] : FString(), bEnabled, Scale))
		{
			Clicked = i;
		}
		X += Widths[i];
	}
	return Clicked;
}

// =================================================================================================
// Settings page
// =================================================================================================

void FSettingsPage::DrawBindings(FGUI& G)
{
	UArenaUserSettings* Settings = UArenaUserSettings::Get();
	const TArray<FArenaBindingDefinition>& Definitions = UArenaUserSettings::GetBindingDefinitions();
	SelectedBinding = FMath::Clamp(SelectedBinding, 0, Definitions.Num() - 1);
	const FArenaBindingDefinition& Selected = Definitions[SelectedBinding];

	if (BindingSlot != INDEX_NONE && !G.IsCapturingKey())
	{
		BindingSlot = INDEX_NONE;
	}
	if (BindingSlot != INDEX_NONE)
	{
		const FKey Key = G.GetCapturedKey();
		if (Key.IsValid())
		{
			G.EndKeyCapture();
			if (Key == EKeys::Escape || Key == EKeys::Gamepad_FaceButton_Right)
			{
				BindingMessage.Reset();
			}
			else
			{
				BindingMessage = Settings->SetKeyboardBinding(Selected.Id, BindingSlot, Key == EKeys::Delete ? FKey() : Key);
				if (BindingMessage.IsEmpty())
				{
					if (AArenaPlayerController* Player = Cast<AArenaPlayerController>(G.GetPC()))
					{
						Player->RefreshKeyboardBindings();
					}
					const FArenaKeyboardBinding Updated = Settings->GetKeyboardBinding(Selected.Id);
					UE_LOG(LogOpenUT2k4, Log, TEXT("Key bindings: %s primary=%s secondary=%s"),
						*Selected.Id.ToString(), *Updated.Primary.GetFName().ToString(), *Updated.Secondary.GetFName().ToString());
				}
			}
			BindingSlot = INDEX_NONE;
		}
	}
	const bool bCapturing = BindingSlot != INDEX_NONE;
	auto ActionLabel = [](const FArenaBindingDefinition& Definition)
	{
		return Definition.Label ? FString(Definition.Label)
			: FString::Printf(TEXT("Weapon slot %s"), *Definition.Id.ToString().RightChop(4));
	};
	auto KeyLabel = [](const FKey& Key) { return Key.IsValid() ? Key.GetDisplayName().ToString() : FString(TEXT("Unbound")); };

	G.PageBackground();
	const FRect Header = G.Header(TEXT("Key Bindings"));
	const FRect Footer = G.Footer(bCapturing ? TEXT("Press a key or mouse button. Delete clears the slot. Esc cancels.") : BindingMessage);
	const FRect Page = G.Page();
	const FRect Panel(Page.X + G.L(20), Header.B() + G.L(14), Page.W - G.L(40), Footer.Y - Header.B() - G.L(28));
	const FRect List = G.Section(Panel.Sub(0.f, 0.f, 0.65f, 1.f), TEXT("Actions"));
	const FRect Detail = G.Section(Panel.Sub(0.67f, 0.f, 0.33f, 0.55f), TEXT("Selected Action"));
	TArray<FListItem> Rows;
	for (const FArenaBindingDefinition& Definition : Definitions)
	{
		const FArenaKeyboardBinding Binding = Settings->GetKeyboardBinding(Definition.Id);
		FListItem& Item = Rows.AddDefaulted_GetRef();
		Item.Cells = { ActionLabel(Definition), KeyLabel(Binding.Primary), KeyLabel(Binding.Secondary) };
	}
	const TArray<FListColumn> Columns = {
		{0.42f, EAlign::Left}, {0.3f, EAlign::Left}, {0.28f, EAlign::Left} };
	bool bActivate = false;
	if (G.List(FGUI::Id(TEXT("BindingActions")), List, Rows, SelectedBinding, bActivate, TEXT("Choose an action to edit."),
		TEXT("UT2SmallFont"), false, &Columns))
	{
		BindingMessage.Reset();
	}

	const FArenaBindingDefinition& Current = Definitions[SelectedBinding];
	const FArenaKeyboardBinding Keys = Settings->GetKeyboardBinding(Current.Id);
	G.Label(Detail.Sub(0.08f, 0.10f, 0.84f, 0.16f), ActionLabel(Current));
	for (int32 Slot = 0; Slot < 2; ++Slot)
	{
		const TCHAR* SlotLabel = Slot == 0 ? TEXT("Primary") : TEXT("Secondary");
		const FString Label = FString::Printf(TEXT("%s: %s"), SlotLabel, *KeyLabel(Slot == 0 ? Keys.Primary : Keys.Secondary));
		const bool bClicked = G.Button(FGUI::Id(TEXT("BindingSlot"), Slot), Detail.Sub(0.07f, 0.33f + Slot * 0.24f, 0.86f, 0.19f),
			TEXT("FooterButton"), Label, TEXT("Choose a new key for this slot."), !bCapturing, EFontScale::Small);
		if (!bCapturing && (bClicked || (bActivate && Slot == 0)))
		{
			BindingMessage.Reset();
			BindingSlot = Slot;
			G.BeginKeyCapture();
			break;
		}
	}

	const int32 Clicked = FooterButtons(G, Footer, { TEXT("RESET BINDINGS"), TEXT("BACK") },
		{ TEXT("Restore default keyboard and mouse controls"), TEXT("Return to Input settings") }, { !bCapturing, !bCapturing });
	if (Clicked == 0)
	{
		Settings->ResetKeyboardBindings();
		BindingMessage = TEXT("Default bindings restored.");
		if (AArenaPlayerController* Player = Cast<AArenaPlayerController>(G.GetPC()))
		{
			Player->RefreshKeyboardBindings();
		}
	}
	if (Clicked == 1 || (!bCapturing && G.BackPressed()))
	{
		bBindingsOpen = false;
		BindingSlot = INDEX_NONE;
		G.ResetInteraction();
		G.SetFocus(FGUI::Id(TEXT("OpenBindings")));
	}
}

bool FSettingsPage::Draw(FGUI& G)
{
	if (bBindingsOpen)
	{
		DrawBindings(G);
		return false;
	}
	static const TArray<FRow> AllRows = BuildRows();
	if (G.Time() - DrawnAt > 0.5)
	{
		ArenaWeaponSettingsTab::Open(); // (the page wasn't there before)
	}
	DrawnAt = G.Time();
	// tabs that have rows (UT2K4SettingsPage.PanelCaption: Display, Audio, Player, Game, Input, Weapons, HUD), and the weapons
	struct FTabDef { int32 Tab; int32 LocIndex; const TCHAR* Fallback; const TCHAR* HintFallback; };
	static const FTabDef TabDefs[] = {
		{ TabDisplay, 0, TEXT("Display"), TEXT("Display, lighting and upscaling options") },
		{ TabAudio, 1, TEXT("Audio"), TEXT("Volume levels") },
		{ TabPlayer, 2, TEXT("Player"), TEXT("Your name and view") },
		{ TabGame, 3, TEXT("Game"), TEXT("Gameplay and stats options") },
		{ TabInput, 4, TEXT("Input"), TEXT("Mouse, keyboard and dodge options") },
		{ TabWeapons, 5, TEXT("Weapons"), TEXT("Weapon priorities, fire modes and crosshairs") },
		{ TabHUD, 6, TEXT("HUD"), TEXT("Size of the HUD") },
		{ TabGraphics, INDEX_NONE, TEXT("Graphics"), TEXT("Texture, lighting, shadow, mesh and effects detail") },
	};
	TArray<int32> TabIds;
	TArray<FString> Captions, Hints;
	for (const FTabDef& T : TabDefs)
	{
		if (T.Tab == TabWeapons || AllRows.ContainsByPredicate([&T](const FRow& R) { return R.Tab == T.Tab; }))
		{
			TabIds.Add(T.Tab);
			Captions.Add(T.LocIndex == INDEX_NONE ? FString(T.Fallback)
				: LocArray(TEXT("GUI2K4"), TEXT("UT2K4SettingsPage"), TEXT("PanelCaption"), T.LocIndex, T.Fallback));
			Hints.Add(T.LocIndex == INDEX_NONE ? FString(T.HintFallback)
				: LocArray(TEXT("GUI2K4"), TEXT("UT2K4SettingsPage"), TEXT("PanelHint"), T.LocIndex, T.HintFallback));
		}
	}
	if (bOpenStatsTab)
	{
		bOpenStatsTab = false;
		Tab = FMath::Max(0, TabIds.IndexOfByKey(int32(TabGame)));
	}
	Tab = FMath::Clamp(Tab, 0, FMath::Max(0, TabIds.Num() - 1));
	const FString PageCaption = Loc(TEXT("GUI2K4"), TEXT("UT2K4SettingsPage"), TEXT("SettingHeader.Caption"), TEXT("Settings"));
	const FTabbedFrame Frame = TabbedPage(G, FGUI::Id(TEXT("SettingsTabs")), PageCaption, Captions, Hints, Tab, TabChangedAt);
	if (Frame.bTabChanged)
	{
		G.ResetInteraction();
	}
	const int32 TabId = TabIds.IsValidIndex(Tab) ? TabIds[Tab] : TabDisplay;
	const TArray<FSectionDef> Sections = TabId == TabPlayer ? TArray<FSectionDef>() : TabSections(TabId);
	UArenaUserSettings* U = UArenaUserSettings::Get();
	// the Player tab is its own page (UT2K4Tab_PlayerSettings: character, 3D view, Misc., Biography)
	const bool bPlayerModal = TabId == TabPlayer && ArenaPlayerSettingsTab::IsModalOpen();
	if (TabId == TabPlayer)
	{
		ArenaPlayerSettingsTab::Draw(G, Frame.Panel);
	}
	else if (TabId == TabWeapons)
	{
		ArenaWeaponSettingsTab::Draw(G, Frame.Panel);
	}

	// section backgrounds, then the rows each section manages (AutoPosition: stacked from the top of the client area)
	TArray<FRect> Clients;
	for (const FSectionDef& Sd : Sections)
	{
		const FRect R = Frame.Panel.Sub(Sd.L, Sd.T, Sd.W, Sd.H);
		Clients.Add(G.Section(R, Sd.LocSection ? Loc(TEXT("GUI2K4"), Sd.LocSection, Sd.LocKey, Sd.Fallback) : FString(Sd.Fallback), Sd.bAlt));
	}
	// GUIMenuOption standard height 0.03 of the page; rows spaced like a section's auto positioning
	const float RowH = FMath::RoundToFloat(G.ScreenH() * 0.03f);
	const float RowStep = FMath::RoundToFloat(G.ScreenH() * 0.045f);
	TArray<float> NextY;
	for (const FRect& C : Clients)
	{
		NextY.Add(C.Y + G.L(6.f));
	}
	int32 RowIndex = 0;
	for (const FRow& R : AllRows)
	{
		if (R.Tab != TabId)
		{
			continue;
		}
		const int32 Sec = Clients.IsValidIndex(R.Section) ? R.Section : 0;
		if (!Clients.IsValidIndex(Sec))
		{
			continue;
		}
		const FRect& C = Clients[Sec];
		const FRect Box(C.X + C.W * 0.05f, NextY[Sec], C.W * 0.9f, RowH);
		NextY[Sec] += RowStep;
		const uint32 Id = FGUI::Id(*R.Id.ToString(), 100 + RowIndex++);
		const FString Label = RowLabel(R);
		const FString HintText = RowHint(R);
		switch (R.Kind)
		{
		case EKind::Name:
		{
			FString Name = U->PlayerName;
			if (G.EditBox(Id, Box, Label, Name, HintText, 0.5f, 24))
			{
				U->PlayerName = Name;
				U->Save();
			}
			break;
		}
		case EKind::FPSLimit:
		{
			FString Limit = FString::FromInt(U->GetFPSLimit(R.Id));
			G.EditBox(Id, Box, Label, Limit, HintText, 0.64f, 4, false, true, [SettingId = R.Id](const FString& Text)
			{
				int32 Value = 0;
				UArenaUserSettings* Settings = UArenaUserSettings::Get();
				if (LexTryParseString(Value, *Text) && Settings->GetFPSLimit(SettingId) != Value)
				{
					Settings->SetFPSLimit(SettingId, Value);
				}
			});
			break;
		}
		case EKind::StatsName:
		case EKind::StatsPassword:
		{
			const bool bPassword = R.Kind == EKind::StatsPassword;
			FString Text = bPassword ? U->StatsPassword : U->StatsUsername;
			if (G.EditBox(Id, Box, Label, Text, HintText, 0.5f, UArenaUserSettings::MaxStatsTextLen, bPassword))
			{
				(bPassword ? U->StatsPassword : U->StatsUsername) = UArenaUserSettings::CleanStatsText(Text);
				U->Save();
			}
			break;
		}
		case EKind::Text:
		{
			const bool bPassword = R.Id == FName(TEXT("VoicePassword"));
			FString& Value = bPassword ? U->VoiceChatPassword : U->VoiceDefaultChannel;
			FString Text = Value;
			if (G.EditBox(Id, Box, Label, Text, HintText, 0.5f, 32))
			{
				Value = Text.TrimStartAndEnd();
				U->Save();
			}
			break;
		}
		case EKind::Check:
		{
			bool b = GetCheck(R.Id);
			if (G.CheckBox(Id, Box, Label, b, HintText, 0.8f, CheckEnabled(R.Id)))
			{
				if (R.Id == FName(TEXT("TrackStats")))
				{
					U->bTrackStats = !U->bTrackStats;
					U->Save();
				}
				else if (R.Id == FName(TEXT("VoiceChat")))
				{
					U->bVoiceChat = !U->bVoiceChat;
					U->Save();
				}
				else if (R.Id == FName(TEXT("VoiceAutoSpeak")))
				{
					U->bVoiceAutoSpeak = !U->bVoiceAutoSpeak;
					U->Save();
				}
				else if (const int32 Channel = VoiceChannelOf(R.Id))
				{
					U->VoiceAutoJoin ^= Channel;
					U->Save();
				}
				else
				{
					U->ChangeSetting(R.Id, 1);
				}
			}
			break;
		}
		case EKind::Combo:
		{
			TArray<FString> Items;
			for (int32 i = 0; i < NumChoices(R.Id); ++i)
			{
				Items.Add(ChoiceText(R.Id, i));
			}
			int32 Index = GetChoice(R.Id);
			if (R.Id == FName(TEXT("UpscalerQuality")) && U->Upscaler == ArenaUpscalerSettings::UpscalerOff)
			{
				// the quality has no effect without an upscaler: show "Native" like the old row did
				TArray<FString> Native = { U->GetSettingValueText(R.Id) };
				int32 Zero = 0;
				G.Combo(Id, Box, Label, Zero, Native, HintText, 0.5f, false);
				break;
			}
			if (G.Combo(Id, Box, Label, Index, Items, HintText, 0.5f, Items.Num() > 1))
			{
				SetChoice(R.Id, Index);
			}
			break;
		}
		case EKind::Slider:
		{
			float* V = SliderValue(R.Id);
			if (!V)
			{
				break;
			}
			const FSliderDef Def = SliderDef(R.Id);
			bool bReleased = false;
			if (G.Slider(Id, Box, Label, *V, Def.Min, Def.Max, Def.Step, R.Id == FName(TEXT("VoiceVolume")) ? FString::FromInt(FMath::RoundToInt(*V)) : U->GetSettingValueText(R.Id), HintText, bReleased, 0.5f))
			{
				ApplySlider(R.Id);
			}
			if (bReleased)
			{
				U->Save();
			}
			break;
		}
		case EKind::Spinner:
		default:
		{
			const int32 Dir = G.Spinner(Id, Box, Label, U->GetSettingValueText(R.Id), HintText, R.Id == TEXT("Resolution") ? 0.36f : 0.5f); // ("Desktop 3072x1728")
			if (Dir != 0)
			{
				U->ChangeSetting(R.Id, Dir);
			}
			break;
		}
		}
	}

	// tab extras
	if (TabId == TabInput && Clients.IsValidIndex(0))
	{
		const FRect& C = Clients[0];
		if (G.Button(FGUI::Id(TEXT("OpenBindings")), FRect(C.X + C.W * 0.05f, NextY[0] + G.L(8.f), C.W * 0.9f, RowH * 1.4f),
			TEXT("FooterButton"), TEXT("KEY BINDINGS"), TEXT("Configure keyboard and mouse bindings")))
		{
			bBindingsOpen = true;
			BindingMessage.Reset();
			G.ResetInteraction();
			G.SetFocus(0);
			return false;
		}
	}
	if (TabId == TabGraphics && Clients.IsValidIndex(0) && ArenaGraphicsQuality::TextureRestartPending())
	{
		const FRect& C = Clients[0];
		const FFontRef Font = G.Font(TEXT("UT2SmallFont"));
		G.TextIn(Font, TEXT("Restart OpenUT2k4 to apply texture detail."),
			FRect(C.X + C.W * 0.05f, NextY[0] + G.L(8.f), C.W * 0.9f, Font.Height),
			FLinearColor(1.f, 0.8f, 0.25f), EAlign::Left);
	}
	if (TabId == TabDisplay && Clients.IsValidIndex(2))
	{
		// GammaBar: 2K4Menus.Controls.Gamma test image in the Gamma Test section
		const FRect C = Clients[2];
		const FRect Img = C.Inset(C.W * 0.04f, C.H * 0.04f, C.W * 0.04f, C.H * 0.04f);
		if (!G.Image(TEXT("2K4Menus.Controls.Gamma"), Img, EImgStyle::Scaled, FLinearColor::White))
		{
			for (int32 i = 0; i < 16; ++i)
			{
				const float V = float(i) / 15.f;
				G.Draw().Rect(Img.X + Img.W * i / 16.f, Img.Y, Img.W / 16.f + 1.f, Img.H, FLinearColor(V, V, V, 1.f));
			}
		}
	}
	if (TabId == TabGame && Clients.IsValidIndex(0) && U->bTrackStats && !U->HasValidStatsLogin())
	{
		// UT2K4Tab_GameSettings.InvalidWarning under the Stats section
		const FRect C = Clients[0];
		const FString Warn = Loc(TEXT("GUI2K4"), TEXT("UT2K4Tab_GameSettings"), TEXT("InvalidWarning.Caption"),
			TEXT("Your stats username or password is invalid.  Your username must be at least 4 characters long, and your password must be at least 6 characters long."));
		const FFontRef F = G.Font(TEXT("UT2SmallFont"));
		float Y = NextY[0] + G.L(4.f);
		for (const FString& Line : G.Wrap(F, Warn, C.W * 0.9f))
		{
			G.TextIn(F, Line, FRect(C.X + C.W * 0.05f, Y, C.W * 0.9f, F.Height), FLinearColor(1.f, 0.35f, 0.3f, 1.f), EAlign::Left);
			Y += F.Height;
		}
	}
	if (TabId == TabPlayer && Clients.IsValidIndex(0))
	{
		// "3D View" section: no model viewer; the player character art of the menus instead
		const FRect C = Clients[0];
		const FBox2f Shot(FVector2f(230.f, 0.f), FVector2f(900.f, 1024.f));
		G.Image(TEXT("2K4Menus.MainMenu.Char01"), C.Inset(G.L(8.f), G.L(8.f), G.L(8.f), G.L(8.f)), EImgStyle::Justified, FLinearColor::White, &Shot);
	}
	// footer: DEFAULTS, BACK (UT2K4Settings_Footer)
	const TArray<FString> Btns = {
		Loc(TEXT("GUI2K4"), TEXT("UT2K4Settings_Footer"), TEXT("DefaultB.Caption"), TEXT("DEFAULTS")),
		Loc(TEXT("GUI2K4"), TEXT("UT2K4Settings_Footer"), TEXT("BackB.Caption"), TEXT("BACK")) };
	const TArray<FString> BtnHints = {
		Loc(TEXT("GUI2K4"), TEXT("UT2K4Settings_Footer"), TEXT("DefaultB.Hint"), TEXT("Reset all settings on this page to their default values")),
		Loc(TEXT("GUI2K4"), TEXT("UT2K4Settings_Footer"), TEXT("BackB.Hint"), TEXT("Return to the previous menu")) };
	const int32 Clicked = FooterButtons(G, Frame.Footer, Btns, BtnHints, {});
	if (Clicked == 0)
	{
		if (TabId == TabPlayer)
		{
			ArenaPlayerSettingsTab::ResetDefaults();
		}
		else if (TabId == TabWeapons)
		{
			ArenaWeaponSettingsTab::ResetDefaults();
		}
		for (const FRow& R : AllRows)
		{
			if (R.Tab == TabId)
			{
				ResetRow(R);
			}
		}
	}
	if (Clicked == 1 || (G.BackPressed() && !bPlayerModal))
	{
		U->Save();
		return true;
	}
	return false;
}

// =================================================================================================
// Instant Action data
// =================================================================================================

const TArray<FGameTypeInfo>& ArenaGUI2K4Pages::GetGameTypes()
{
	static TArray<FGameTypeInfo> Types;
	static bool bLocalized = false;
	if (Types.Num() > 0 && (bLocalized || !ArenaLocalMessages::HasLocalization(TEXT("XGame"))))
	{
		return Types;
	}
	Types.Reset();
	// UT2K4Tab_GameTypeBase.GamePos order; the stock game class of each of our modes (its cache record has the
	// localized name, description and the UT2004Thumbnails shot)
	struct FMap { const TCHAR* Mode; const TCHAR* GameClass; const TCHAR* Shots; };
	static const FMap Map[] = {
		{ TEXT("AS"), TEXT("UT2k4Assault.ASGameInfo"), TEXT("UT2004Thumbnails.Shaders.AssaultShots") },
		{ TEXT("ONS"), TEXT("Onslaught.ONSOnslaughtGame"), TEXT("UT2004Thumbnails.Shaders.OnslaughtShots") },
		{ TEXT("DM"), TEXT("XGame.xDeathMatch"), TEXT("UT2004Thumbnails.Shaders.DMShots") },
		{ TEXT("CTF"), TEXT("XGame.xCTFGame"), TEXT("UT2004Thumbnails.Shaders.CTFShots") },
		{ TEXT("TDM"), TEXT("XGame.xTeamGame"), TEXT("UT2004Thumbnails.Shaders.TDMShots") },
		{ TEXT("DOM"), TEXT("XGame.xDoubleDom"), TEXT("UT2004Thumbnails.Shaders.DOMShots") },
		{ TEXT("BR"), TEXT("XGame.xBombingRun"), TEXT("UT2004Thumbnails.Shaders.BRShots") },
		{ TEXT("MUT"), TEXT("BonusPack.xMutantGame"), TEXT("UT2004Thumbnails.Shaders.MutantShots") },
		{ TEXT("INV"), TEXT("SkaarjPack.Invasion"), TEXT("UT2004Thumbnails.Shaders.InvasionShots") },
		{ TEXT("LMS"), TEXT("BonusPack.xLastManStandingGame"), TEXT("UT2004Thumbnails.Shaders.LMSShots") },
	};
	TArray<const FArenaRulesEntry*> Modes = ArenaGameRulesRegistry::GetModes();
	auto AddMode = [&](const FArenaRulesEntry* E, const FMap* M)
	{
		FGameTypeInfo T;
		T.ModeId = E->ModeId;
		T.Name = E->DisplayName;
		if (M)
		{
			FString Pkg, Class;
			FString(M->GameClass).Split(TEXT("."), &Pkg, &Class);
			FString V;
			if (ArenaLocalMessages::Localize(Pkg, Class, TEXT("GameName"), V) && !V.IsEmpty()) { T.Name = V; bLocalized = true; }
			if (ArenaLocalMessages::Localize(Pkg, Class, TEXT("Description"), V) && !V.IsEmpty()) { T.Description = V; }
			T.Screenshot = M->Shots;
		}
		Types.Add(T);
	};
	for (const FMap& M : Map)
	{
		if (const FArenaRulesEntry* const* E = Modes.FindByPredicate([&M](const FArenaRulesEntry* R) { return FString(R->ModeId).Equals(M.Mode, ESearchCase::IgnoreCase); }))
		{
			AddMode(*E, &M);
		}
	}
	for (const FArenaRulesEntry* E : Modes)
	{
		if (!Types.ContainsByPredicate([E](const FGameTypeInfo& T) { return T.ModeId.Equals(E->ModeId, ESearchCase::IgnoreCase); }))
		{
			AddMode(E, nullptr);
		}
	}
	// what else there is: UT2004's cache lists it (UT2K4Tab_GameTypeBase.PopulateGameTypes: its own ones first, then those of mods)
	const int32 Ours = Types.Num();
	TArray<FRecord> Records = ArenaCacheRecords::Read(TEXT("Game"));
	for (const FString& Package : ArenaCacheRecords::GetUnlisted())
	{
		for (const FString& Class : ArenaUScript::ListClasses(Package, TEXT("Engine.GameInfo")))
		{
			Records.Add({ { TEXT("ClassName"), Class }, { TEXT("FallbackName"), ArenaSP::GetStockValue(Class, TEXT("GameName")) }, { TEXT("FallbackDesc"), ArenaSP::GetStockValue(Class, TEXT("Description")) },
				{ TEXT("Screenshot"), ArenaSP::GetStockValue(Class, TEXT("ScreenShotName")) }, { TEXT("MapPrefix"), ArenaSP::GetStockValue(Class, TEXT("MapPrefix")) } });
		}
	}
	for (const FRecord& R : Records)
	{
		const auto Value = [&R](const TCHAR* Key) { const FString* const Its = R.Find(Key); return Its ? *Its : FString(); };
		FGameTypeInfo T;
		T.GameClass = T.ModeId = Value(TEXT("ClassName"));
		if (T.GameClass.IsEmpty() || Algo::AnyOf(Map, [&T](const FMap& M) { return T.GameClass.Equals(M.GameClass, ESearchCase::IgnoreCase); })
			|| Types.ContainsByPredicate([&T](const FGameTypeInfo& Its) { return Its.ModeId.Equals(T.ModeId, ESearchCase::IgnoreCase); })
			|| !ArenaScriptHost::CanRunGame(T.GameClass, T.BaseMode))
		{
			continue;
		}
		T.Name = LocRef(Value(TEXT("GameName")), Value(TEXT("FallbackName")));
		T.Name = T.Name.IsEmpty() ? T.GameClass : T.Name;
		T.Description = LocRef(Value(TEXT("Description")), Value(TEXT("FallbackDesc")));
		// (the record leaves the group out)
		T.Screenshot = Value(TEXT("Screenshot")).Replace(TEXT("UT2004Thumbnails."), TEXT("UT2004Thumbnails.Shaders."));
		T.MapPrefix = Value(TEXT("MapPrefix"));
		// (GameInfo.GameTypeGroup isn't in every record: those of UT2004's own packages are its own)
		const FString Package = T.GameClass.Left(T.GameClass.Find(TEXT(".")));
		T.bCustom = !Algo::AnyOf(Map, [&Package](const FMap& M) { return FString(M.GameClass).StartsWith(Package + TEXT("."), ESearchCase::IgnoreCase); });
		T.bCustom ? Types.Add(T) : Types.Insert(T, Ours);
	}
	return Types;
}

const FGameTypeInfo* ArenaGUI2K4Pages::FindGameType(const FString& ModeId)
{
	return GetGameTypes().FindByPredicate([&ModeId](const FGameTypeInfo& T) { return T.ModeId.Equals(ModeId, ESearchCase::IgnoreCase); });
}

FString ArenaGUI2K4Pages::GetMapScreenshot(const FString& MapName)
{
	static TMap<FString, FString> Cache;
	if (const FString* Found = Cache.Find(MapName))
	{
		return *Found;
	}
	FString Result;
	// maps/<Map>/map.json carries the LevelInfo's Screenshot material ("Screenshot": "DM-Rankin.Screenshot")
	const FString File = ArenaRuntimeMap::GetMapDir(MapName) / TEXT("map.json");
	FString Text;
	if (!MapName.IsEmpty() && FFileHelper::LoadFileToString(Text, *File))
	{
		const int32 At = Text.Find(TEXT("\"Screenshot\": \""));
		if (At != INDEX_NONE)
		{
			const int32 Start = At + 15;
			const int32 End = Text.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, Start);
			if (End > Start)
			{
				Result = Text.Mid(Start, End - Start);
			}
		}
	}
	Cache.Add(MapName, Result);
	return Result;
}

const TArray<FMutatorInfo>& ArenaGUI2K4Pages::GetMutators()
{
	static TArray<FMutatorInfo> List;
	static bool bBuilt = false;
	if (bBuilt)
	{
		return List;
	}
	bBuilt = true;
	const FString System = InstallSystemDir();
	// the content cache's copies first (ArenaConvScripts: <cache>/scripts/System)
	const FString CacheScripts = ArenaContent::GetCacheDir() / TEXT("scripts") / TEXT("System");
	TSet<FString> Seen;
	auto PackageExists = [&System, &CacheScripts](const FString& Pkg)
	{
		if (IFileManager::Get().FileExists(*(CacheScripts / Pkg + TEXT(".u"))))
		{
			return true;
		}
		if (!System.IsEmpty() && IFileManager::Get().FileExists(*(System / Pkg + TEXT(".u"))))
		{
			return true;
		}
		TArray<FString> Found;
		const FString UC = ArenaContent::GetUserContentDir();
		if (!UC.IsEmpty() && IFileManager::Get().DirectoryExists(*UC))
		{
			IFileManager::Get().FindFilesRecursive(Found, *UC, *(Pkg + TEXT(".u")), true, false);
		}
		return Found.Num() > 0;
	};
	auto AddRecord = [&](const TMap<FString, FString>& R)
	{
		const FString* Class = R.Find(TEXT("ClassName"));
		if (!Class || Class->IsEmpty() || Seen.Contains(Class->ToLower()))
		{
			return;
		}
		FString Pkg, Name;
		if (!Class->Split(TEXT("."), &Pkg, &Name) || !PackageExists(Pkg))
		{
			return;
		}
		Seen.Add(Class->ToLower());
		FMutatorInfo M;
		M.ClassName = *Class;
		const FString* FB = R.Find(TEXT("FallbackName"));
		const FString* FD = R.Find(TEXT("FallbackDesc"));
		const FString* FN = R.Find(TEXT("FriendlyName"));
		const FString* DS = R.Find(TEXT("Description"));
		// (a class that isn't localized says it itself)
		const auto Own = [Class](const TCHAR* Prop, const FString& Else) { const FString Value = ArenaSP::GetStockValue(*Class, Prop); return Value.IsEmpty() ? Else : Value; };
		const FString OwnName = Own(TEXT("FriendlyName"), FB ? *FB : Name), OwnText = Own(TEXT("Description"), FD ? *FD : FString());
		M.FriendlyName = FN ? LocRef(*FN, OwnName) : OwnName;
		M.Description = DS ? LocRef(*DS, OwnText) : OwnText;
		if (const FString* GN = R.Find(TEXT("GroupName")))
		{
			M.GroupName = *GN;
		}
		// localized name / description from the package's .int when the record points elsewhere
		FString V;
		if (ArenaLocalMessages::Localize(Pkg, Name, TEXT("FriendlyName"), V) && !V.IsEmpty()) M.FriendlyName = V;
		if (ArenaLocalMessages::Localize(Pkg, Name, TEXT("Description"), V) && !V.IsEmpty()) M.Description = V;
		List.Add(M);
	};
	auto ScanInt = [&](const FString& File)
	{
		TArray<FString> Lines;
		FFileHelper::LoadFileToStringArray(Lines, *File);
		for (const FString& L : Lines)
		{
			if (L.StartsWith(TEXT("Object=")) && L.Contains(TEXT("MetaClass=Engine.Mutator")))
			{
				TMap<FString, FString> R = ParseStruct(L.Mid(7));
				TMap<FString, FString> Rec;
				if (const FString* N = R.Find(TEXT("Name"))) Rec.Add(TEXT("ClassName"), *N);
				if (const FString* D = R.Find(TEXT("Description"))) Rec.Add(TEXT("FallbackDesc"), *D);
				AddRecord(Rec);
			}
		}
	};
	for (const FRecord& R : ArenaCacheRecords::Read(TEXT("Mutator")))
	{
		AddRecord(R);
	}
	const FString UC = ArenaContent::GetUserContentDir();
	if (!UC.IsEmpty() && IFileManager::Get().DirectoryExists(*UC))
	{
		TArray<FString> Files;
		IFileManager::Get().FindFilesRecursive(Files, *UC, TEXT("*.int"), true, false);
		for (const FString& F : Files) ScanInt(F);
	}
	for (const FString& Package : ArenaCacheRecords::GetUnlisted())
	{
		for (const FString& Class : ArenaUScript::ListClasses(Package, TEXT("Engine.Mutator")))
		{
			AddRecord({ { TEXT("ClassName"), Class } });
		}
	}
	// which ones the script runtime can run
	const bool bVM = ArenaUScript::IsAvailable() && ArenaUScript::EnsureRuntime();
	for (FMutatorInfo& M : List)
	{
		if (!bVM)
		{
			M.bCanRun = false;
			M.Reason = TEXT("The UnrealScript runtime is not available in this build.");
			continue;
		}
		FString Reason;
		M.bCanRun = ArenaScriptHost::RunsWithoutIt(M.ClassName, &Reason);
		M.bOnServer = !M.bCanRun && ArenaScriptHost::CanRunMutator(M.ClassName);
		M.Reason = Reason;
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("Menus: mutator %s: %s"), *M.ClassName, Reason.IsEmpty() ? TEXT("ok") : *Reason);
	}
	List.Sort([](const FMutatorInfo& A, const FMutatorInfo& B) { return A.FriendlyName < B.FriendlyName; });
	UE_LOG(LogOpenUT2k4, Log, TEXT("Menus: %d mutators found (%d run in our game, %d with UT2004's own code)"), List.Num(),
		List.FilterByPredicate([](const FMutatorInfo& M) { return M.bCanRun; }).Num(), List.FilterByPredicate([](const FMutatorInfo& M) { return M.bOnServer; }).Num());
	return List;
}

// =================================================================================================
// Automation
// =================================================================================================

bool FAutomation::Claim() const
{
	// (the main menu's is done when a server's match has begun: the match menu's takes over then)
	static const FAutomation* Owner = this;
	static double LastSeen = 0.0;
	const double Now = FPlatformTime::Seconds();
	if (Owner == this || Now - LastSeen > 2.0)
	{
		Owner = this;
		LastSeen = Now;
	}
	return Owner == this;
}

TArray<TPair<FString, FString>> FAutomation::Tick(FGUI& G, double Now, UWorld* World)
{
	TArray<TPair<FString, FString>> Out;
#if !UE_BUILD_SHIPPING
	if (!bParsed)
	{
		bParsed = true;
		FString Script;
		if (FParse::Value(FCommandLine::Get(), TEXT("AutoMenuScript="), Script, false))
		{
			TArray<FString> Parts;
			Script.ParseIntoArray(Parts, TEXT(";"), true);
			for (const FString& P : Parts)
			{
				FString T, Cmd;
				if (!P.Split(TEXT(":"), &T, &Cmd))
				{
					continue;
				}
				FCmd C;
				C.At = FCString::Atof(*T);
				if (!Cmd.Split(TEXT("="), &C.Name, &C.Value))
				{
					C.Name = Cmd;
				}
				C.Name.TrimStartAndEndInline();
				Cmds.Add(C);
			}
			UE_LOG(LogOpenUT2k4, Log, TEXT("AutoMenuScript: %d commands"), Cmds.Num());
		}
	}
	if (Cmds.Num() == 0)
	{
		return Out;
	}
	if (Start < 0.0)
	{
		Start = Now;
	}
	const double T = Now - Start;
	for (FCmd& C : Cmds)
	{
		if (C.bDone || T < C.At)
		{
			continue;
		}
		C.bDone = true;
		UE_LOG(LogOpenUT2k4, Log, TEXT("AutoMenuScript %.1fs: %s=%s"), T, *C.Name, *C.Value);
		if (C.Name == TEXT("Key"))
		{
			FGUI::InjectKey(FKey(*C.Value));
		}
		else if (C.Name == TEXT("Click"))
		{
			FString X, Y;
			if (C.Value.Split(TEXT(","), &X, &Y))
			{
				G.InjectClick(FCString::Atof(*X), FCString::Atof(*Y));
			}
		}
		else if (C.Name == TEXT("Mouse"))
		{
			FString X, Y;
			if (C.Value.Split(TEXT(","), &X, &Y))
			{
				G.InjectMouse(FCString::Atof(*X), FCString::Atof(*Y));
			}
		}
		else if (C.Name == TEXT("Down") || C.Name == TEXT("Up"))
		{
			FGUI::InjectButton(C.Name == TEXT("Down"));
		}
		else if (C.Name == TEXT("Right"))
		{
			// (a right click where Mouse= has put it)
			FGUI::InjectButton(true, EKeys::RightMouseButton);
			FGUI::InjectButton(false, EKeys::RightMouseButton);
		}
		else if (C.Name == TEXT("WeaponYaw"))
		{
			ArenaWeaponSettingsTab::HoldAt(FCString::Atof(*C.Value));
		}
		else if (C.Name == TEXT("Weapon"))
		{
			ArenaWeaponSettingsTab::Select(FCString::Atoi(*C.Value));
		}
		else if (C.Name == TEXT("Type"))
		{
			FGUI::InjectText(C.Value);
		}
		else if (C.Name == TEXT("Wheel"))
		{
			G.InjectWheel(FCString::Atoi(*C.Value));
		}
		else if (C.Name == TEXT("Shot"))
		{
			const FString File = FPaths::ScreenShotDir() / FString::Printf(TEXT("menu_%s.png"), *C.Value);
			FScreenshotRequest::RequestScreenshot(File, false, false);
			UE_LOG(LogOpenUT2k4, Log, TEXT("AutoMenuScript: screenshot %s"), *File);
		}
		else if (C.Name == TEXT("Quit"))
		{
			if (GEngine && World)
			{
				GEngine->Exec(World, TEXT("quit"));
			}
		}
		else
		{
			Out.Add(TPair<FString, FString>(C.Name, C.Value));
		}
		// one command per frame so injected input is processed in order
		break;
	}
#endif
	return Out;
}

