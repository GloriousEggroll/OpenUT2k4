#include "ArenaUserSettings.h"
#include "Engine/Engine.h"
#include "AudioDevice.h"
#include "ArenaDisplay.h"
#include "ArenaHDR.h"
#include "ArenaGraphicsQuality.h"
#include "ArenaRayTracing.h"
#include "ArenaUpscalerSettings.h"

UArenaUserSettings::UArenaUserSettings()
{
}

UArenaUserSettings* UArenaUserSettings::Get()
{
	return GetMutableDefault<UArenaUserSettings>();
}

void UArenaUserSettings::PostInitProperties()
{
	Super::PostInitProperties();
	if (HasAnyFlags(RF_ClassDefaultObject) && FOVVersion < 1)
	{
		// Older saves stored the horizontal FOV at 16:9 (the camera's aspect). Keep the same view: same vertical
		// extent, expressed as horizontal degrees at 4:3 (tan(h43/2) = tan(h169/2) * 0.75), on the 5 degree grid.
		FOVVersion = 1;
		if (!FMath::IsNearlyEqual(FOV, 90.f))
		{
			const float Old = FMath::Clamp(FOV, 60.f, 150.f);
			const float New = FMath::RadiansToDegrees(2.f * FMath::Atan(FMath::Tan(FMath::DegreesToRadians(Old * 0.5f)) * 0.75f));
			FOV = FMath::Clamp(FMath::RoundToFloat(New / 5.f) * 5.f, MinFOV, MaxFOV);
		}
	}
}

void UArenaUserSettings::Save()
{
	MouseSensitivity = FMath::Clamp(MouseSensitivity, MinSensitivity, MaxSensitivity);
	MenuFPSLimit = GetFPSLimit(TEXT("MenuFPSLimit"));
	OfflineFPSLimit = GetFPSLimit(TEXT("OfflineFPSLimit"));
	OnlineFPSLimit = GetFPSLimit(TEXT("OnlineFPSLimit"));
	DodgeTapTime = FMath::Clamp(DodgeTapTime, MinDodgeTapTime, MaxDodgeTapTime);
	FOV = FMath::Clamp(FOV, MinFOV, MaxFOV);
	Brightness = FMath::Clamp(Brightness, MinBrightness, MaxBrightness);
	Volume = FMath::Clamp(Volume, 0.f, 1.f);
	MusicVolume = FMath::Clamp(MusicVolume, 0.f, 1.f);
	HudScale = FMath::Clamp(HudScale, MinHudScale, MaxHudScale);
	HudWidth = FMath::Clamp(HudWidth, 0, 3);
	HudWidthPercent = FMath::Clamp(HudWidthPercent, 50.f, 100.f);
	Monitor = FMath::Max(0, Monitor);
	WindowMode = FMath::Clamp(WindowMode, 0, ArenaDisplay::NumWindowModes - 1);
	ResolutionX = FMath::Max(0, ResolutionX);
	ResolutionY = FMath::Max(0, ResolutionY);
	for (const ArenaGraphicsQuality::FOption& Option : ArenaGraphicsQuality::Options())
	{
		this->*Option.Member = ArenaGraphicsQuality::Clamp(this->*Option.Member);
	}
	HDR = HDR != 0 ? 1 : 0;
	HDRPeakNits = FMath::Clamp(HDRPeakNits, 0, 10000);
	HDRPaperWhiteNits = FMath::Clamp(HDRPaperWhiteNits, ArenaHDR::MinPaperWhite, ArenaHDR::MaxPaperWhite);
	RayTracing = FMath::Clamp(RayTracing, 0, ArenaRayTracing::NumChoices - 1);
	FullRayTracing = FullRayTracing != 0 ? 1 : 0;
	Upscaler = FMath::Clamp(Upscaler, 0, ArenaUpscalerSettings::NumUpscalers - 1);
	UpscalerQuality = FMath::Clamp(UpscalerQuality, 0, ArenaUpscalerSettings::NumQualities - 1);
	FSRSharpness = FMath::Clamp(FSRSharpness, 0.f, 1.f);
	LowLatency = LowLatency != 0 ? 1 : 0;
	// Game.ini only writes sections listed under [SectionsToSave] (Config/DefaultGame.ini); write right away
	// so a crash or a forced quit keeps the change.
	SaveConfig();
	GConfig->Flush(false, GetClass()->GetConfigName());
}

void UArenaUserSettings::ApplyAudio() const
{
	if (GEngine)
	{
		if (FAudioDevice* Device = GEngine->GetMainAudioDeviceRaw())
		{
			Device->SetTransientPrimaryVolume(FMath::Clamp(Volume, 0.f, 1.f));
		}
	}
}

int32 UArenaUserSettings::GetFPSLimit(FName Id) const
{
	const int32 Limit = Id == TEXT("MenuFPSLimit") ? MenuFPSLimit : Id == TEXT("OnlineFPSLimit") ? OnlineFPSLimit : OfflineFPSLimit;
	return Limit <= 0 ? 0 : FMath::Clamp(Limit, MinFPSLimit, MaxFPSLimit);
}

void UArenaUserSettings::SetFPSLimit(FName Id, int32 Limit)
{
	if (Id == TEXT("MenuFPSLimit")) MenuFPSLimit = Limit;
	else if (Id == TEXT("OfflineFPSLimit")) OfflineFPSLimit = Limit;
	else if (Id == TEXT("OnlineFPSLimit")) OnlineFPSLimit = Limit;
	Save();
}

float UArenaUserSettings::GetVoiceGain() const
{
	return FMath::Clamp(VoiceChatVolume, 1.f, 10.f) * 0.148f; // (measured: the original plays them at 0.59 of what was said, whatever its own setting says)
}

const TArray<FArenaBindingDefinition>& UArenaUserSettings::GetBindingDefinitions()
{
	static const TArray<FArenaBindingDefinition> Bindings = []()
	{
		TArray<FArenaBindingDefinition> Definitions = {
			{ TEXT("MoveForward"), TEXT("Move forward"), { EKeys::W, {} } },
			{ TEXT("MoveBack"), TEXT("Move backward"), { EKeys::S, {} } },
			{ TEXT("MoveLeft"), TEXT("Strafe left"), { EKeys::A, {} } },
			{ TEXT("MoveRight"), TEXT("Strafe right"), { EKeys::D, {} } },
			{ TEXT("Jump"), TEXT("Jump"), { EKeys::SpaceBar, {} } },
			{ TEXT("Crouch"), TEXT("Crouch"), { EKeys::C, EKeys::LeftControl } },
			{ TEXT("Walk"), TEXT("Walk"), { EKeys::LeftShift, {} } },
			{ TEXT("Dodge"), TEXT("Dodge"), { EKeys::V, {} } },
			{ TEXT("Fire"), TEXT("Fire"), { EKeys::LeftMouseButton, {} } },
			{ TEXT("AltFire"), TEXT("Alternate fire"), { EKeys::RightMouseButton, {} } },
			{ TEXT("NextWeapon"), TEXT("Next weapon"), { EKeys::MouseScrollUp, {} } },
			{ TEXT("PrevWeapon"), TEXT("Previous weapon"), { EKeys::MouseScrollDown, {} } },
			{ TEXT("Translocator"), TEXT("Translocator"), { EKeys::Q, {} } },
			{ TEXT("Use"), TEXT("Use"), { EKeys::E, {} } },
			{ TEXT("Scoreboard"), TEXT("Scoreboard"), { EKeys::Tab, {} } },
			{ TEXT("Talk"), TEXT("Chat"), { EKeys::T, {} } },
			{ TEXT("TeamTalk"), TEXT("Team chat"), { EKeys::R, EKeys::Y } },
			{ TEXT("SpeechMenu"), TEXT("Speech menu"), { EKeys::B, {} } },
			{ TEXT("VoiceTalk"), TEXT("Voice chat"), { EKeys::F, {} } },
			{ TEXT("VoicePublic"), TEXT("Voice chat: public"), { EKeys::P, {} } },
			{ TEXT("VoiceTeam"), TEXT("Voice chat: team"), { EKeys::I, {} } },
			{ TEXT("VoiceLocal"), TEXT("Voice chat: local"), { EKeys::O, {} } },
			{ TEXT("ThrowWeapon"), TEXT("Throw weapon"), { EKeys::Backslash, {} } },
			{ TEXT("DropFlag"), TEXT("Drop flag or ball"), { EKeys::G, {} } },
			{ TEXT("Horn"), TEXT("Point / vehicle horn"), { EKeys::Semicolon, {} } },
			{ TEXT("BasePath0"), TEXT("Find Red Base"), { EKeys::M, {} } },
			{ TEXT("BasePath1"), TEXT("Find Blue Base"), { EKeys::N, {} } },
			{ TEXT("Suicide"), TEXT("Suicide"), { EKeys::K, {} } },
			{ TEXT("SensitivityDown"), TEXT("Decrease sensitivity"), { EKeys::LeftBracket, {} } },
			{ TEXT("SensitivityUp"), TEXT("Increase sensitivity"), { EKeys::RightBracket, {} } }
		};
		const FKey SlotKeys[] = { EKeys::Zero, EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four,
			EKeys::Five, EKeys::Six, EKeys::Seven, EKeys::Eight, EKeys::Nine };
		for (int32 Slot = 0; Slot < UE_ARRAY_COUNT(SlotKeys); ++Slot)
		{
			Definitions.Add({ FName(*FString::Printf(TEXT("Slot%d"), Slot)), nullptr, { SlotKeys[Slot], {} } });
		}
		return Definitions;
	}();
	return Bindings;
}

FArenaKeyboardBinding UArenaUserSettings::GetKeyboardBinding(FName Id) const
{
	if (const FArenaKeyboardBinding* Binding = KeyboardBindings.Find(Id))
	{
		return *Binding;
	}
	const FArenaBindingDefinition* Definition = GetBindingDefinitions().FindByPredicate(
		[Id](const FArenaBindingDefinition& Entry) { return Entry.Id == Id; });
	return Definition ? Definition->Default : FArenaKeyboardBinding();
}

FString UArenaUserSettings::SetKeyboardBinding(FName Id, int32 Slot, const FKey& Key)
{
	const TArray<FArenaBindingDefinition>& Definitions = GetBindingDefinitions();
	const FArenaBindingDefinition* Definition = Definitions.FindByPredicate(
		[Id](const FArenaBindingDefinition& Entry) { return Entry.Id == Id; });
	if (!Definition || (Slot != 0 && Slot != 1))
	{
		return TEXT("Choose a binding slot first.");
	}

	const bool bClear = Key.GetFName().IsNone();
	if (!bClear)
	{
		if (!Key.IsValid() || Key.IsGamepadKey() || Key.IsAnalog() || Key == EKeys::AnyKey ||
			Key == EKeys::Escape || Key == EKeys::Delete || Key == EKeys::Tilde)
		{
			return TEXT("This key is reserved or cannot be assigned.");
		}
		for (const FArenaBindingDefinition& Other : Definitions)
		{
			const FArenaKeyboardBinding Binding = GetKeyboardBinding(Other.Id);
			if ((Binding.Primary == Key && (Other.Id != Id || Slot != 0)) ||
				(Binding.Secondary == Key && (Other.Id != Id || Slot != 1)))
			{
				const FString Action = Other.Label ? FString(Other.Label) : Other.Id.ToString();
				return FString::Printf(TEXT("%s is already bound to %s."), *Key.GetDisplayName().ToString(), *Action);
			}
		}
	}
	FArenaKeyboardBinding Binding = GetKeyboardBinding(Id);
	(Slot == 0 ? Binding.Primary : Binding.Secondary) = Key;
	if (Binding.Primary == Definition->Default.Primary && Binding.Secondary == Definition->Default.Secondary)
	{
		KeyboardBindings.Remove(Id);
	}
	else
	{
		KeyboardBindings.Add(Id, Binding);
	}
	Save();
	return FString();
}

void UArenaUserSettings::ResetKeyboardBindings()
{
	KeyboardBindings.Reset();
	Save();
}

const TArray<FName>& UArenaUserSettings::GetAdjustableSettingIds()
{
	static const TArray<FName> Ids = { FName(TEXT("Sensitivity")), FName(TEXT("InvertY")), FName(TEXT("DoubleTapDodge")), FName(TEXT("DodgeTapTime")), FName(TEXT("WeaponViewShake")), FName(TEXT("Foliage")), FName(TEXT("VSync")), FName(TEXT("MenuFPSLimit")), FName(TEXT("OfflineFPSLimit")), FName(TEXT("OnlineFPSLimit")), FName(TEXT("PerformanceOverlay")), FName(TEXT("FOV")), FName(TEXT("HudScale")), FName(TEXT("HudWidth")), FName(TEXT("HudWidthPercent")), FName(TEXT("Brightness")), FName(TEXT("RayTracing")), FName(TEXT("FullRayTracing")), FName(TEXT("Upscaler")), FName(TEXT("UpscalerQuality")), FName(TEXT("FSRSharpness")), FName(TEXT("LowLatency")), FName(TEXT("Volume")), FName(TEXT("MusicVolume")), FName(TEXT("Monitor")), FName(TEXT("WindowMode")), FName(TEXT("Resolution")), FName(TEXT("HDR")), FName(TEXT("HDRPeak")), FName(TEXT("HDRPaperWhite")) };
	return Ids;
}

FString UArenaUserSettings::GetSettingLabel(FName Id)
{
	if (Id == TEXT("Sensitivity")) { return TEXT("Mouse Sensitivity"); }
	if (Id == TEXT("InvertY"))     { return TEXT("Invert Mouse Y"); }
	if (Id == TEXT("VSync"))       { return TEXT("VSync"); }
	if (Id == TEXT("MenuFPSLimit")) { return TEXT("Menu FPS Limit"); }
	if (Id == TEXT("OfflineFPSLimit")) { return TEXT("Offline FPS Limit"); }
	if (Id == TEXT("OnlineFPSLimit")) { return TEXT("Online FPS Limit"); }
	if (Id == TEXT("DoubleTapDodge")) { return TEXT("Double-tap Dodge"); }
	if (Id == TEXT("DodgeTapTime")) { return TEXT("Dodge Tap Interval"); }
	if (Id == TEXT("WeaponViewShake")) { return TEXT("Weapon View Shake"); }
	if (Id == TEXT("Foliage")) { return TEXT("Foliage"); }
	if (Id == TEXT("PerformanceOverlay")) { return TEXT("Performance Overlay"); }
	if (Id == TEXT("FOV"))         { return TEXT("Field of View"); }
	if (Id == TEXT("HudScale"))    { return TEXT("HUD Scale"); }
	if (Id == TEXT("HudWidth"))    { return TEXT("HUD Width"); }
	if (Id == TEXT("HudWidthPercent")) { return TEXT("HUD Width (Custom)"); }
	if (Id == TEXT("Brightness"))  { return TEXT("Brightness"); }
	if (Id == TEXT("RayTracing"))  { return TEXT("Ray Tracing"); }
	if (Id == TEXT("FullRayTracing")) { return TEXT("Full Ray Tracing"); }
	if (Id == TEXT("Upscaler"))    { return TEXT("Upscaler"); }
	if (Id == TEXT("UpscalerQuality")) { return TEXT("Upscaler Quality"); }
	if (Id == TEXT("FSRSharpness")) { return TEXT("FSR Sharpness"); }
	if (Id == TEXT("LowLatency"))  { return TEXT("Low Latency"); }
	if (Id == TEXT("Volume"))      { return TEXT("Volume"); }
	if (Id == TEXT("MusicVolume")) { return TEXT("Music Volume"); }
	if (Id == TEXT("Monitor"))     { return TEXT("Monitor"); }
	if (Id == TEXT("WindowMode"))  { return TEXT("Window Mode"); }
	if (Id == TEXT("Resolution"))  { return TEXT("Resolution"); }
	if (Id == TEXT("HDR"))         { return TEXT("HDR"); }
	if (Id == TEXT("HDRPeak"))     { return TEXT("HDR Peak Brightness"); }
	if (Id == TEXT("HDRPaperWhite")) { return TEXT("HDR Paper White"); }
	return Id.ToString();
}

FString UArenaUserSettings::GetSettingValueText(FName Id) const
{
	if (Id == TEXT("Sensitivity")) { return FString::Printf(TEXT("%.2f"), MouseSensitivity); }
	if (Id == TEXT("InvertY"))     { return bInvertY ? TEXT("On") : TEXT("Off"); }
	if (Id == TEXT("VSync")) { return bVSync ? TEXT("On") : TEXT("Off"); }
	if (Id == TEXT("MenuFPSLimit") || Id == TEXT("OfflineFPSLimit") || Id == TEXT("OnlineFPSLimit"))
	{
		const int32 Limit = GetFPSLimit(Id);
		return Limit == 0 ? FString(TEXT("Unlimited")) : FString::FromInt(Limit);
	}
	if (Id == TEXT("DoubleTapDodge")) { return bDoubleTapDodge ? TEXT("On") : TEXT("Off"); }
	if (Id == TEXT("DodgeTapTime")) { return FString::Printf(TEXT("%.2f s"), DodgeTapTime); }
	if (Id == TEXT("WeaponViewShake")) { return bWeaponViewShake ? TEXT("On") : TEXT("Off"); }
	if (Id == TEXT("Foliage")) { return bFoliage ? TEXT("On") : TEXT("Off"); }
	if (Id == TEXT("PerformanceOverlay")) { return bShowPerformanceOverlay ? TEXT("On") : TEXT("Off"); }
	if (Id == TEXT("FOV"))
	{
		// The setting is 4:3 horizontal (UT2004); show what that is on this screen
		const float Horizontal = ArenaDisplay::GetHorizontalFOV(FOV, ArenaDisplay::GetViewAspect());
		return FString::Printf(TEXT("%d (%d wide)"), FMath::RoundToInt(FOV), FMath::RoundToInt(Horizontal));
	}
	if (Id == TEXT("HudScale"))    { return FString::Printf(TEXT("%d%%"), FMath::RoundToInt(HudScale * 100.f)); }
	if (Id == TEXT("HudWidth"))
	{
		static const TCHAR* Names[4] = { TEXT("Full Width"), TEXT("21:9"), TEXT("16:9"), TEXT("Custom") };
		return Names[FMath::Clamp(HudWidth, 0, 3)];
	}
	if (Id == TEXT("HudWidthPercent")) { return FString::Printf(TEXT("%d%%"), FMath::RoundToInt(HudWidthPercent)); }
	if (Id == TEXT("Brightness"))  { return FMath::Abs(Brightness) < 0.01f ? FString(TEXT("0")) : FString::Printf(TEXT("%+.2f EV"), Brightness); }
	if (Id == TEXT("RayTracing"))  { return ArenaRayTracing::GetChoiceText(RayTracing); }
	if (Id == TEXT("FullRayTracing")) { return ArenaRayTracing::GetFullChoiceText(FullRayTracing); }
	if (Id == TEXT("Upscaler"))    { return ArenaUpscalerSettings::GetUpscalerText(Upscaler); }
	if (Id == TEXT("UpscalerQuality")) { return Upscaler == ArenaUpscalerSettings::UpscalerOff ? FString(TEXT("Native")) : ArenaUpscalerSettings::GetQualityText(UpscalerQuality); }
	if (Id == TEXT("FSRSharpness")) { return ArenaUpscalerSettings::GetSharpnessText(FSRSharpness); }
	if (Id == TEXT("LowLatency"))  { return ArenaUpscalerSettings::GetLowLatencyText(LowLatency); }
	if (Id == TEXT("Volume"))      { return FString::Printf(TEXT("%d%%"), FMath::RoundToInt(Volume * 100.f)); }
	if (Id == TEXT("MusicVolume")) { return FString::Printf(TEXT("%d%%"), FMath::RoundToInt(MusicVolume * 100.f)); }
	if (Id == TEXT("Monitor"))     { return ArenaDisplay::GetChoiceName(Monitor); }
	if (Id == TEXT("WindowMode"))  { return ArenaDisplay::GetWindowModeText(WindowMode); }
	if (Id == TEXT("Resolution"))  { return ArenaDisplay::GetResolutionText(); }
	if (Id == TEXT("HDR"))         { return ArenaHDR::GetChoiceText(HDR); }
	if (Id == TEXT("HDRPeak"))     { return ArenaHDR::GetPeakText(HDRPeakNits); }
	if (Id == TEXT("HDRPaperWhite")) { return ArenaHDR::GetPaperWhiteText(HDRPaperWhiteNits); }
	return FString();
}

float UArenaUserSettings::StepSensitivity(float Current, int32 Dir)
{
	constexpr float Pivot = 2.f;
	constexpr float Eps = 0.001f;
	Current = FMath::Clamp(Current, MinSensitivity, MaxSensitivity);
	if (Dir == 0)
	{
		return Current;
	}
	const float Step = (Dir > 0) ? (Current < Pivot - Eps ? 0.1f : 0.25f) : (Current > Pivot + Eps ? 0.25f : 0.1f);
	float Result = FMath::RoundToFloat((Current + Dir * Step) / Step) * Step;
	// Off-grid starting values (hand-edited ini) must still move in the requested direction
	if (Dir > 0 && Result <= Current + Eps)
	{
		Result += Step;
	}
	else if (Dir < 0 && Result >= Current - Eps)
	{
		Result -= Step;
	}
	// Never skip over the pivot when stepping 0.25 downwards from an off-grid value
	if (Dir < 0 && Current > Pivot + Eps && Result < Pivot)
	{
		Result = Pivot;
	}
	return FMath::Clamp(Result, MinSensitivity, MaxSensitivity);
}

FString UArenaUserSettings::CleanStatsText(const FString& In)
{
	FString Out;
	for (const TCHAR C : In.TrimStartAndEnd())
	{
		if (FChar::IsWhitespace(C))
		{
			Out.AppendChar(TEXT('_'));
		}
		else if (C >= 32 && C != 127 && C != TEXT('"'))
		{
			Out.AppendChar(C);
		}
	}
	return Out.Left(MaxStatsTextLen);
}

bool UArenaUserSettings::HasValidStatsLogin() const
{
	return StatsUsername.Len() >= MinStatsUsernameLen && StatsPassword.Len() >= MinStatsPasswordLen
		&& CleanStatsText(StatsUsername) == StatsUsername && CleanStatsText(StatsPassword) == StatsPassword;
}

bool UArenaUserSettings::ChangeSetting(FName Id, int32 Dir)
{
	if (Id == TEXT("VSync"))
	{
		bVSync = !bVSync;
		Save();
		return true;
	}
	if (Id == TEXT("MenuFPSLimit") || Id == TEXT("OfflineFPSLimit") || Id == TEXT("OnlineFPSLimit"))
	{
		const int32 Current = GetFPSLimit(Id);
		SetFPSLimit(Id, Dir < 0 && Current <= MinFPSLimit ? 0 : Current + FMath::Sign(Dir) * 5);
		return true;
	}
	if (Id == TEXT("DoubleTapDodge") || Id == TEXT("WeaponViewShake"))
	{
		bool& Enabled = Id == TEXT("DoubleTapDodge") ? bDoubleTapDodge : bWeaponViewShake;
		Enabled = !Enabled;
		Save();
		return true;
	}
	if (Id == TEXT("DodgeTapTime"))
	{
		DodgeTapTime = FMath::Clamp(DodgeTapTime + FMath::Sign(Dir) * 0.01f, MinDodgeTapTime, MaxDodgeTapTime);
		Save();
		return true;
	}
	if (Id == TEXT("Foliage"))
	{
		bFoliage = !bFoliage;
		Save();
		ArenaGraphicsQuality::RequestApply();
		return true;
	}
	if (Id == TEXT("PerformanceOverlay"))
	{
		bShowPerformanceOverlay = !bShowPerformanceOverlay;
		Save();
		return true;
	}
	const int32 D = Dir >= 0 ? 1 : -1;
	if (Id == TEXT("Sensitivity"))
	{
		MouseSensitivity = StepSensitivity(MouseSensitivity, D);
	}
	else if (Id == TEXT("InvertY"))
	{
		bInvertY = !bInvertY;
	}
	else if (Id == TEXT("FOV"))
	{
		FOV = FMath::Clamp(FMath::RoundToFloat(FOV / 5.f) * 5.f + D * 5.f, MinFOV, MaxFOV);
	}
	else if (Id == TEXT("HudWidth"))
	{
		HudWidth = ((FMath::Clamp(HudWidth, 0, 3) + D) % 4 + 4) % 4;
	}
	else if (Id == TEXT("HudWidthPercent"))
	{
		// adjusting the percentage selects the custom width
		HudWidthPercent = FMath::Clamp(FMath::RoundToFloat(HudWidthPercent / 5.f) * 5.f + D * 5.f, 50.f, 100.f);
		HudWidth = 3;
	}
	else if (Id == TEXT("HudScale"))
	{
		HudScale = FMath::Clamp(FMath::RoundToFloat(HudScale / HudScaleStep) * HudScaleStep + D * HudScaleStep, MinHudScale, MaxHudScale);
	}
	else if (Id == TEXT("Brightness"))
	{
		// read every frame by FArenaBrightnessViewExtension
		Brightness = FMath::Clamp(FMath::RoundToFloat(Brightness / BrightnessStep) * BrightnessStep + D * BrightnessStep, MinBrightness, MaxBrightness);
	}
	else if (Id == TEXT("RayTracing"))
	{
		// Auto / On / Off, wraps around; switches the renderer right away (r.RayTracing.EnableOnDemand)
		RayTracing = ((FMath::Clamp(RayTracing, 0, ArenaRayTracing::NumChoices - 1) + D) % ArenaRayTracing::NumChoices + ArenaRayTracing::NumChoices) % ArenaRayTracing::NumChoices;
		Save();
		ArenaRayTracing::Apply();
		return true;
	}
	else if (Id == TEXT("FullRayTracing"))
	{
		// Off / On toggle; stays as it is while ray traced Lumen is unavailable or switched off
		if (!ArenaRayTracing::CanUseFull())
		{
			return true;
		}
		FullRayTracing = FullRayTracing != 0 ? 0 : 1;
		Save();
		ArenaRayTracing::Apply();
		return true;
	}
	else if (Id == TEXT("Upscaler") || Id == TEXT("UpscalerQuality") || Id == TEXT("FSRSharpness") || Id == TEXT("LowLatency"))
	{
		// Upscaler: TSR / FSR / Off, quality presets and sharpness wrap around; low latency toggles. All apply right away.
		if (Id == TEXT("Upscaler"))
		{
			Upscaler = ((FMath::Clamp(Upscaler, 0, ArenaUpscalerSettings::NumUpscalers - 1) + D) % ArenaUpscalerSettings::NumUpscalers + ArenaUpscalerSettings::NumUpscalers) % ArenaUpscalerSettings::NumUpscalers;
		}
		else if (Id == TEXT("UpscalerQuality"))
		{
			UpscalerQuality = ((FMath::Clamp(UpscalerQuality, 0, ArenaUpscalerSettings::NumQualities - 1) + D) % ArenaUpscalerSettings::NumQualities + ArenaUpscalerSettings::NumQualities) % ArenaUpscalerSettings::NumQualities;
		}
		else if (Id == TEXT("FSRSharpness"))
		{
			FSRSharpness = FMath::Clamp(FMath::RoundToFloat(FSRSharpness * 10.f + D) / 10.f, 0.f, 1.f);
		}
		else
		{
			LowLatency = LowLatency != 0 ? 0 : 1;
		}
		Save();
		ArenaUpscalerSettings::Apply();
		return true;
	}
	else if (Id == TEXT("Volume"))
	{
		Volume = FMath::Clamp(FMath::RoundToFloat((Volume + D * 0.05f) * 20.f) / 20.f, 0.f, 1.f);
		ApplyAudio();
	}
	else if (Id == TEXT("MusicVolume"))
	{
		// applied by UArenaMusicSubsystem on its next tick
		MusicVolume = FMath::Clamp(FMath::RoundToFloat((MusicVolume + D * 0.05f) * 20.f) / 20.f, 0.f, 1.f);
	}
	else if (Id == TEXT("Monitor"))
	{
		// wraps around; 0 = automatic. Moves a fullscreen window right away.
		const int32 Num = ArenaDisplay::NumChoices();
		Monitor = ((FMath::Clamp(Monitor, 0, Num - 1) + D) % Num + Num) % Num;
		Save();
		ArenaDisplay::Apply();
		return true;
	}
	else if (Id == TEXT("WindowMode") || Id == TEXT("Resolution"))
	{
		// Fullscreen / Borderless / Windowed wrap around; resolutions step through the mode's list.
		if (Id == TEXT("WindowMode"))
		{
			WindowMode = ((FMath::Clamp(WindowMode, 0, ArenaDisplay::NumWindowModes - 1) + D) % ArenaDisplay::NumWindowModes + ArenaDisplay::NumWindowModes) % ArenaDisplay::NumWindowModes;
		}
		else
		{
			if (WindowMode == ArenaDisplay::WindowBorderless)
			{
				return true; // always the desktop size
			}
			const FIntPoint Res = ArenaDisplay::StepResolution(D);
			ResolutionX = Res.X;
			ResolutionY = Res.Y;
		}
		Save();
		ArenaDisplay::RequestWindowSettings();
		return true;
	}
	else if (Id == TEXT("HDR") || Id == TEXT("HDRPeak") || Id == TEXT("HDRPaperWhite"))
	{
		// HDR toggles (stays off where unsupported); peak brightness and paper white step. Applied right away.
		if (Id == TEXT("HDR"))
		{
			if (!ArenaHDR::IsSupported())
			{
				return true; // keeps the saved choice for a display that can show HDR
			}
			HDR = HDR != 0 ? 0 : 1;
		}
		else if (Id == TEXT("HDRPeak"))
		{
			HDRPeakNits = ArenaHDR::StepPeak(HDRPeakNits, D);
		}
		else
		{
			HDRPaperWhiteNits = FMath::Clamp((HDRPaperWhiteNits / ArenaHDR::PaperWhiteStep + D) * ArenaHDR::PaperWhiteStep, ArenaHDR::MinPaperWhite, ArenaHDR::MaxPaperWhite);
		}
		Save();
		ArenaHDR::Apply();
		return true;
	}
	else
	{
		return false;
	}
	Save();
	return true;
}
