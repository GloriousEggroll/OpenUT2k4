#include "ArenaPlayerController.h"
#include "ArenaMidGameMenu.h"
#include "ArenaAdmin.h"
#include "Engine/Console.h"
#include "Engine/GameViewportClient.h"
#include "Net/UE2Server.h"
#include "ArenaCommands.h"
#include "ArenaLinkDesign.h"
#include "ArenaScriptHUD.h"
#include "Net/UE2NetModMenus.h"
#include "ArenaViewShake.h"
#include "OpenUT2k4.h"
#include "ArenaCharacter.h"
#include "ArenaDamage.h"
#include "ArenaSPData.h"
#include "ArenaWeapon.h"
#include "ArenaTranslocator.h"
#include "ArenaGameMode.h"
#include "ArenaGameRules.h"
#include "ArenaGameState.h"
#include "ArenaMessages.h"
#include "ArenaONS_PowerNode.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaPlaceView.h"
#include "ArenaPlayerState.h"
#include "ArenaScenes.h"
#include "ArenaScriptHUD.h"
#include "ArenaUserSettings.h"
#include "ArenaAssets.h"
#include "ArenaArt.h"
#include "ArenaChat.h"
#include "ArenaChatBans.h"
#include "ArenaDisplay.h"
#include "ArenaSinglePlayer.h"
#include "ArenaSounds.h"
#include "ArenaUE2World.h"
#include "ArenaWorldZones.h"
#include "Net/UE2NetPlay.h"
#include "Net/UE2NetJoin.h"
#include "ScriptServer/ArenaScriptHost.h"
#include "Algo/AnyOf.h"

#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"
#include "InputActionValue.h"
#include "InputCoreTypes.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/SpectatorPawn.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Net/UE2NetWorld.h"
#include "Net/UE2NetScriptHUD.h"
#include "Net/UE2ServerVoice.h"
#include "ArenaVoice.h"
#include "Algo/AnyOf.h"

namespace ArenaPCLocal
{
	/** Kill lines: UT2004 console messages (xDeathMessage Lifetime, HUD ConsoleMessageCount). */
	float PCKillMessageLifetime() { return ArenaLocalMessages::GetStyle(EArenaLocalMessage::Death).Lifetime; }
	constexpr int32 PCMaxKillMessages = ArenaLocalMessages::ConsoleMessageCount;
	constexpr int32 PCMaxCenterMessages = 4;
	constexpr float PCDamageIndicatorLifetime = 1.5f;
	constexpr int32 PCMaxDamageIndicators = 8;
	/** Degrees of rotation per raw mouse count at sensitivity 1. */
	constexpr float PCMouseDegreesPerCount = 0.15f;
	/** Degrees per second at full stick deflection at sensitivity 1. */
	constexpr float PCGamepadYawRate = 200.f;
	constexpr float PCGamepadPitchRate = 140.f;

	UInputAction* PCMakeAction(UObject* Outer, const TCHAR* Name, EInputActionValueType Type)
	{
		UInputAction* Action = NewObject<UInputAction>(Outer, FName(Name));
		Action->ValueType = Type;
		// Several actions share keys (W drives both Move and TapForward), so never swallow keys.
		Action->bConsumeInput = false;
		// (who has paused the game must be able to go on)
		static const TCHAR* const Always[] = { TEXT("Pause"), TEXT("Talk"), TEXT("TeamTalk"), TEXT("Scoreboard"), TEXT("MenuUp"), TEXT("MenuDown"), TEXT("MenuLeft"), TEXT("MenuRight"), TEXT("Accept") };
		Action->bTriggerWhenPaused = Algo::AnyOf(Always, [Name](const TCHAR* It) { return FCString::Strcmp(It, Name) == 0; });
		return Action;
	}

	FLinearColor PCPlayerColorFor(const APlayerState* PS, const APlayerState* Self, bool bTeamGame)
	{
		if (const AArenaPlayerState* APS = Cast<AArenaPlayerState>(PS))
		{
			if (bTeamGame && APS->Team >= 0)
			{
				return ArenaTeam::Color(APS->Team) * 0.5f + FLinearColor(0.5f, 0.5f, 0.5f, 0.5f);
			}
		}
		if (PS && PS == Self)
		{
			return FLinearColor(1.f, 0.85f, 0.25f);
		}
		return FLinearColor(0.92f, 0.94f, 1.f);
	}
}
using namespace ArenaPCLocal;

AArenaPlayerController::AArenaPlayerController()
{
	bShowMouseCursor = false;
	bEnableClickEvents = false;
	bEnableMouseOverEvents = false;
	// UE2 view shake (PlayerController.ShakeView / ViewShake): ArenaViewShake.h
	PlayerCameraManagerClass = AArenaPlayerCameraManager::StaticClass();
}

// ---------------------------------------------------------------------------------------------
// Input setup
// ---------------------------------------------------------------------------------------------

void AArenaPlayerController::CreateInputActions()
{
	if (MappingContext)
	{
		return;
	}

	MappingContext = NewObject<UInputMappingContext>(this, TEXT("IMC_Arena"));
	ConfigureInputMappings();
}

void AArenaPlayerController::ConfigureInputMappings()
{
	UInputMappingContext* IMC = MappingContext;
	IMC->UnmapAll();
	const UArenaUserSettings* Settings = UArenaUserSettings::Get();

	auto Add = [this](const TCHAR* Name, EInputActionValueType Type) -> UInputAction*
	{
		TObjectPtr<UInputAction>& Action = Actions.FindOrAdd(FName(Name));
		if (!Action)
		{
			Action = PCMakeAction(this, Name, Type);
		}
		return Action;
	};

	auto MapBinding = [IMC, Settings](UInputAction* Action, FName Bind, UInputModifier* First = nullptr, UInputModifier* Second = nullptr)
	{
		const FArenaKeyboardBinding Binding = Settings->GetKeyboardBinding(Bind);
		for (const FKey& Key : { Binding.Primary, Binding.Secondary })
		{
			if (Key.IsValid() && !Key.IsGamepadKey() && !Key.IsAnalog() && Key != EKeys::AnyKey && Key != EKeys::Escape)
			{
				FEnhancedActionKeyMapping& Mapping = IMC->MapKey(Action, Key);
				if (First) Mapping.Modifiers.Add(First);
				if (Second) Mapping.Modifiers.Add(Second);
			}
		}
	};

	auto Swizzle = [IMC]() -> UInputModifier*
	{
		UInputModifierSwizzleAxis* M = NewObject<UInputModifierSwizzleAxis>(IMC);
		M->Order = EInputAxisSwizzle::YXZ;
		return M;
	};
	auto Negate = [IMC]() -> UInputModifier*
	{
		return NewObject<UInputModifierNegate>(IMC);
	};
	auto DeadZone = [IMC]() -> UInputModifier*
	{
		UInputModifierDeadZone* M = NewObject<UInputModifierDeadZone>(IMC);
		M->LowerThreshold = 0.15f;
		return M;
	};

	// ---- movement ----
	UInputAction* Move = Add(TEXT("Move"), EInputActionValueType::Axis2D);
	{
		MapBinding(Move, TEXT("MoveRight"));
		MapBinding(Move, TEXT("MoveLeft"), Negate());
		MapBinding(Move, TEXT("MoveForward"), Swizzle());
		MapBinding(Move, TEXT("MoveBack"), Swizzle(), Negate());
		IMC->MapKey(Move, EKeys::Gamepad_Left2D).Modifiers.Add(DeadZone());
	}

	UInputAction* Look = Add(TEXT("Look"), EInputActionValueType::Axis2D);
	IMC->MapKey(Look, EKeys::Mouse2D);

	UInputAction* PadLook = Add(TEXT("GamepadLook"), EInputActionValueType::Axis2D);
	IMC->MapKey(PadLook, EKeys::Gamepad_Right2D).Modifiers.Add(DeadZone());

	UInputAction* Jump = Add(TEXT("Jump"), EInputActionValueType::Boolean);
	MapBinding(Jump, TEXT("Jump"));
	IMC->MapKey(Jump, EKeys::Gamepad_FaceButton_Bottom);

	UInputAction* Crouch = Add(TEXT("Crouch"), EInputActionValueType::Boolean);
	MapBinding(Crouch, TEXT("Crouch"));
	IMC->MapKey(Crouch, EKeys::Gamepad_RightThumbstick);

	// UT2004 "Walking" (hold): WalkingPct speed, no walking off ledges
	UInputAction* Walk = Add(TEXT("Walk"), EInputActionValueType::Boolean);
	MapBinding(Walk, TEXT("Walk"));

	// Dodge key: dodge towards the held movement keys (same rules as a double tap)
	UInputAction* DodgeKey = Add(TEXT("Dodge"), EInputActionValueType::Boolean);
	MapBinding(DodgeKey, TEXT("Dodge"));
	IMC->MapKey(DodgeKey, EKeys::Gamepad_FaceButton_Right);

	// ---- weapons ----
	UInputAction* Fire = Add(TEXT("Fire"), EInputActionValueType::Boolean);
	MapBinding(Fire, TEXT("Fire"));
	IMC->MapKey(Fire, EKeys::Gamepad_RightTrigger);

	UInputAction* AltFire = Add(TEXT("AltFire"), EInputActionValueType::Boolean);
	MapBinding(AltFire, TEXT("AltFire"));
	IMC->MapKey(AltFire, EKeys::Gamepad_LeftTrigger);

	UInputAction* NextWeapon = Add(TEXT("NextWeapon"), EInputActionValueType::Boolean);
	MapBinding(NextWeapon, TEXT("NextWeapon"));
	IMC->MapKey(NextWeapon, EKeys::Gamepad_RightShoulder);

	UInputAction* PrevWeapon = Add(TEXT("PrevWeapon"), EInputActionValueType::Boolean);
	MapBinding(PrevWeapon, TEXT("PrevWeapon"));
	IMC->MapKey(PrevWeapon, EKeys::Gamepad_LeftShoulder);

	for (int32 i = 0; i < 10; ++i)
	{
		const FString Name = FString::Printf(TEXT("Slot%d"), i);
		UInputAction* SlotAction = Add(*Name, EInputActionValueType::Boolean);
		MapBinding(SlotAction, FName(*Name));
	}

	// ---- direction taps (dodge / combos) ----
	UInputAction* TapF = Add(TEXT("TapForward"), EInputActionValueType::Boolean);
	MapBinding(TapF, TEXT("MoveForward"));
	UInputAction* TapB = Add(TEXT("TapBack"), EInputActionValueType::Boolean);
	MapBinding(TapB, TEXT("MoveBack"));
	UInputAction* TapL = Add(TEXT("TapLeft"), EInputActionValueType::Boolean);
	MapBinding(TapL, TEXT("MoveLeft"));
	UInputAction* TapR = Add(TEXT("TapRight"), EInputActionValueType::Boolean);
	MapBinding(TapR, TEXT("MoveRight"));

	// ---- misc ----
	UInputAction* Scoreboard = Add(TEXT("Scoreboard"), EInputActionValueType::Boolean);
	MapBinding(Scoreboard, TEXT("Scoreboard"));
	IMC->MapKey(Scoreboard, EKeys::Gamepad_Special_Left);

	UInputAction* Pause = Add(TEXT("Pause"), EInputActionValueType::Boolean);
	IMC->MapKey(Pause, EKeys::Escape);
	IMC->MapKey(Pause, EKeys::Gamepad_Special_Right);

	UInputAction* Suicide = Add(TEXT("Suicide"), EInputActionValueType::Boolean);
	MapBinding(Suicide, TEXT("Suicide"));
	for (const TCHAR* const Name : { TEXT("SpeechMenu"), TEXT("ThrowWeapon"), TEXT("DropFlag"), TEXT("Horn"), TEXT("BasePath0"), TEXT("BasePath1"),
		TEXT("VoiceTalk"), TEXT("VoicePublic"), TEXT("VoiceTeam"), TEXT("VoiceLocal") })
	{
		MapBinding(Add(Name, EInputActionValueType::Boolean), Name);
	}

	UInputAction* Use = Add(TEXT("Use"), EInputActionValueType::Boolean);
	MapBinding(Use, TEXT("Use"));
	IMC->MapKey(Use, EKeys::Gamepad_FaceButton_Left);

	UInputAction* TranslocatorKey = Add(TEXT("Translocator"), EInputActionValueType::Boolean);
	MapBinding(TranslocatorKey, TEXT("Translocator"));

	// chat (ArenaChat.h): DefUser.ini T=Talk, R=TeamTalk; Y also opens team chat (a common rebinding, unused otherwise)
	UInputAction* Talk = Add(TEXT("Talk"), EInputActionValueType::Boolean);
	MapBinding(Talk, TEXT("Talk"));
	UInputAction* TeamTalk = Add(TEXT("TeamTalk"), EInputActionValueType::Boolean);
	MapBinding(TeamTalk, TEXT("TeamTalk"));

	UInputAction* MenuUp = Add(TEXT("MenuUp"), EInputActionValueType::Boolean);
	IMC->MapKey(MenuUp, EKeys::Up);
	IMC->MapKey(MenuUp, EKeys::Gamepad_DPad_Up);

	UInputAction* MenuDown = Add(TEXT("MenuDown"), EInputActionValueType::Boolean);
	IMC->MapKey(MenuDown, EKeys::Down);
	IMC->MapKey(MenuDown, EKeys::Gamepad_DPad_Down);

	UInputAction* Accept = Add(TEXT("Accept"), EInputActionValueType::Boolean);
	IMC->MapKey(Accept, EKeys::Enter);
	IMC->MapKey(Accept, EKeys::Gamepad_FaceButton_Bottom);

	UInputAction* MenuLeft = Add(TEXT("MenuLeft"), EInputActionValueType::Boolean);
	IMC->MapKey(MenuLeft, EKeys::Left);
	IMC->MapKey(MenuLeft, EKeys::Gamepad_DPad_Left);

	UInputAction* MenuRight = Add(TEXT("MenuRight"), EInputActionValueType::Boolean);
	IMC->MapKey(MenuRight, EKeys::Right);
	IMC->MapKey(MenuRight, EKeys::Gamepad_DPad_Right);

	// ---- quick sensitivity hotkeys ----
	UInputAction* SensDown = Add(TEXT("SensitivityDown"), EInputActionValueType::Boolean);
	MapBinding(SensDown, TEXT("SensitivityDown"));
	UInputAction* SensUp = Add(TEXT("SensitivityUp"), EInputActionValueType::Boolean);
	MapBinding(SensUp, TEXT("SensitivityUp"));
	if (PlayerInput)
	{
		// a key of the player's does not also run what the engine has on it for its developers (the semicolon: ToggleDebugCamera)
		PlayerInput->DebugExecBindings.RemoveAll([IMC](const FKeyBind& B)
		{
			return !B.Control && !B.Shift && !B.Alt && !B.Cmd && IMC->GetMappings().ContainsByPredicate([&B](const FEnhancedActionKeyMapping& M) { return M.Key == B.Key; });
		});
	}
}

void AArenaPlayerController::RefreshKeyboardBindings()
{
	if (MappingContext && IsLocalController())
	{
		ConfigureInputMappings();
		if (ULocalPlayer* LocalPlayer = GetLocalPlayer())
		{
			if (UEnhancedInputLocalPlayerSubsystem* Subsystem = LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>())
			{
				Subsystem->RequestRebuildControlMappings(FModifyContextOptions(), EInputMappingRebuildType::RebuildWithFlush);
			}
		}
	}
}

void AArenaPlayerController::AddMappingContextToSubsystem()
{
	if (!MappingContext || !IsLocalController())
	{
		return;
	}
	if (ULocalPlayer* LP = GetLocalPlayer())
	{
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = LP->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>())
		{
			// Adding the same context again only refreshes its priority.
			Subsystem->AddMappingContext(MappingContext, 0);
		}
	}
}

void AArenaPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();

	CreateInputActions();

	UEnhancedInputComponent* EIC = Cast<UEnhancedInputComponent>(InputComponent);
	if (!EIC)
	{
		UE_LOG(LogOpenUT2k4, Error, TEXT("AArenaPlayerController: InputComponent is not an UEnhancedInputComponent; check DefaultInput.ini"));
		return;
	}

	auto A = [this](const TCHAR* Name) -> UInputAction*
	{
		const TObjectPtr<UInputAction>* Found = Actions.Find(FName(Name));
		return Found ? Found->Get() : nullptr;
	};

	EIC->BindAction(A(TEXT("Move")), ETriggerEvent::Triggered, this, &AArenaPlayerController::OnMove);
	EIC->BindAction(A(TEXT("Look")), ETriggerEvent::Triggered, this, &AArenaPlayerController::OnLook);
	EIC->BindAction(A(TEXT("GamepadLook")), ETriggerEvent::Triggered, this, &AArenaPlayerController::OnGamepadLook);

	EIC->BindAction(A(TEXT("Jump")), ETriggerEvent::Started, this, &AArenaPlayerController::OnJumpPressed);
	EIC->BindAction(A(TEXT("Jump")), ETriggerEvent::Completed, this, &AArenaPlayerController::OnJumpReleased);
	EIC->BindAction(A(TEXT("Crouch")), ETriggerEvent::Started, this, &AArenaPlayerController::OnCrouchPressed);
	EIC->BindAction(A(TEXT("Crouch")), ETriggerEvent::Completed, this, &AArenaPlayerController::OnCrouchReleased);
	EIC->BindAction(A(TEXT("Walk")), ETriggerEvent::Started, this, &AArenaPlayerController::OnWalkPressed);
	EIC->BindAction(A(TEXT("Walk")), ETriggerEvent::Completed, this, &AArenaPlayerController::OnWalkReleased);
	EIC->BindAction(A(TEXT("Dodge")), ETriggerEvent::Started, this, &AArenaPlayerController::OnDodgePressed);

	EIC->BindAction(A(TEXT("Fire")), ETriggerEvent::Started, this, &AArenaPlayerController::OnFirePressed);
	EIC->BindAction(A(TEXT("Fire")), ETriggerEvent::Completed, this, &AArenaPlayerController::OnFireReleased);
	EIC->BindAction(A(TEXT("AltFire")), ETriggerEvent::Started, this, &AArenaPlayerController::OnAltFirePressed);
	EIC->BindAction(A(TEXT("AltFire")), ETriggerEvent::Completed, this, &AArenaPlayerController::OnAltFireReleased);

	EIC->BindAction(A(TEXT("TapForward")), ETriggerEvent::Started, this, &AArenaPlayerController::OnTapForward);
	EIC->BindAction(A(TEXT("TapBack")), ETriggerEvent::Started, this, &AArenaPlayerController::OnTapBack);
	EIC->BindAction(A(TEXT("TapLeft")), ETriggerEvent::Started, this, &AArenaPlayerController::OnTapLeft);
	EIC->BindAction(A(TEXT("TapRight")), ETriggerEvent::Started, this, &AArenaPlayerController::OnTapRight);

	EIC->BindAction(A(TEXT("NextWeapon")), ETriggerEvent::Started, this, &AArenaPlayerController::OnNextWeapon);
	EIC->BindAction(A(TEXT("PrevWeapon")), ETriggerEvent::Started, this, &AArenaPlayerController::OnPrevWeapon);
	for (int32 i = 0; i < 10; ++i)
	{
		const FString Name = FString::Printf(TEXT("Slot%d"), i);
		EIC->BindAction(A(*Name), ETriggerEvent::Started, this, &AArenaPlayerController::OnSlot, i);
	}

	EIC->BindAction(A(TEXT("Scoreboard")), ETriggerEvent::Started, this, &AArenaPlayerController::OnScoreboardPressed);
	EIC->BindAction(A(TEXT("Scoreboard")), ETriggerEvent::Completed, this, &AArenaPlayerController::OnScoreboardReleased);
	EIC->BindAction(A(TEXT("Pause")), ETriggerEvent::Started, this, &AArenaPlayerController::OnPausePressed);
	EIC->BindAction(A(TEXT("Suicide")), ETriggerEvent::Started, this, &AArenaPlayerController::OnSuicide);
	EIC->BindAction(A(TEXT("SpeechMenu")), ETriggerEvent::Started, this, &AArenaPlayerController::OnSpeechMenu);
	EIC->BindAction(A(TEXT("ThrowWeapon")), ETriggerEvent::Started, this, &AArenaPlayerController::OnThrowWeapon);
	EIC->BindAction(A(TEXT("DropFlag")), ETriggerEvent::Started, this, &AArenaPlayerController::OnDropFlag);
	EIC->BindAction(A(TEXT("Horn")), ETriggerEvent::Started, this, &AArenaPlayerController::OnHorn);
	EIC->BindActionValueLambda(A(TEXT("BasePath0")), ETriggerEvent::Started, [this](const FInputActionValue&) { OnBasePath(0); });
	EIC->BindActionValueLambda(A(TEXT("BasePath1")), ETriggerEvent::Started, [this](const FInputActionValue&) { OnBasePath(1); });
	EIC->BindAction(A(TEXT("Use")), ETriggerEvent::Started, this, &AArenaPlayerController::OnUse);
	static const TPair<const TCHAR*, const TCHAR*> VoiceActions[] = { { TEXT("VoiceTalk"), nullptr }, { TEXT("VoicePublic"), TEXT("Public") },
		{ TEXT("VoiceTeam"), TEXT("Team") }, { TEXT("VoiceLocal"), TEXT("Local") } };
	for (const TPair<const TCHAR*, const TCHAR*>& Voice : VoiceActions)
	{
		EIC->BindActionValueLambda(A(Voice.Key), ETriggerEvent::Started, [this, Channel = Voice.Value](const FInputActionValue&) { StartVoice(Channel); });
		EIC->BindActionValueLambda(A(Voice.Key), ETriggerEvent::Completed, [this](const FInputActionValue&) { StopVoice(); });
	}
	EIC->BindAction(A(TEXT("Translocator")), ETriggerEvent::Started, this, &AArenaPlayerController::OnTranslocatorKey);
	EIC->BindAction(A(TEXT("Talk")), ETriggerEvent::Started, this, &AArenaPlayerController::Talk);
	EIC->BindAction(A(TEXT("TeamTalk")), ETriggerEvent::Started, this, &AArenaPlayerController::TeamTalk);
	EIC->BindAction(A(TEXT("MenuUp")), ETriggerEvent::Started, this, &AArenaPlayerController::OnMenuUp);
	EIC->BindAction(A(TEXT("MenuDown")), ETriggerEvent::Started, this, &AArenaPlayerController::OnMenuDown);
	EIC->BindAction(A(TEXT("Accept")), ETriggerEvent::Started, this, &AArenaPlayerController::OnMenuAccept);
	EIC->BindAction(A(TEXT("MenuLeft")), ETriggerEvent::Started, this, &AArenaPlayerController::OnMenuLeft);
	EIC->BindAction(A(TEXT("MenuRight")), ETriggerEvent::Started, this, &AArenaPlayerController::OnMenuRight);
	EIC->BindAction(A(TEXT("SensitivityDown")), ETriggerEvent::Started, this, &AArenaPlayerController::OnSensitivityDown);
	EIC->BindAction(A(TEXT("SensitivityUp")), ETriggerEvent::Started, this, &AArenaPlayerController::OnSensitivityUp);

	AddMappingContextToSubsystem();
}

void AArenaPlayerController::BeginPlay()
{
	Super::BeginPlay();

	if (IsLocalController())
	{
		CreateInputActions();
		AddMappingContextToSubsystem();
		bShowMouseCursor = false;
		SetInputMode(FInputModeGameOnly());
		UArenaUserSettings::Get()->ApplyAudio();
	}
}

void AArenaPlayerController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (MappingContext)
	{
		if (ULocalPlayer* LocalPlayer = GetLocalPlayer())
		{
			if (UEnhancedInputLocalPlayerSubsystem* Subsystem = LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>())
			{
				Subsystem->RemoveMappingContext(MappingContext);
			}
		}
	}
	Super::EndPlay(EndPlayReason);
}

void AArenaPlayerController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	bSnapView = true;
	if (ViewHeldUntil > 0.f)
	{
		// back to life (Dead.EndState)
		ViewHeldUntil = ScoresDue = 0.f;
		bBehindView = bShowScores = false;
		Watched = nullptr;
	}
	if (PlaceView)
	{
		PlaceView->Destroy();
		PlaceView = nullptr;
	}
	if (IsLocalController() && !bPauseMenuOpen)
	{
		SetInputMode(FInputModeGameOnly());
	}
}

void AArenaPlayerController::OnUnPossess()
{
	Super::OnUnPossess();
}

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------

AArenaCharacter* AArenaPlayerController::GetArenaCharacter() const
{
	return Cast<AArenaCharacter>(GetPawn());
}

bool AArenaPlayerController::IsPawnDead() const
{
	const AArenaCharacter* Char = GetArenaCharacter();
	if (Char)
	{
		return Char->IsDead();
	}
	return GetPawn() == nullptr;
}

void AArenaPlayerController::BeginScene(AArenaSceneManager& Scene)
{
	UArenaScenes* const Scenes = UArenaScenes::Get(this);
	if (!Scenes)
	{
		return;
	}
	if (APawn* const Body = GetPawn())
	{
		OldPawn = Body;
		if (ACharacter* const Figure = Cast<ACharacter>(Body))
		{
			Figure->GetCharacterMovement()->StopMovementImmediately();
		}
		UnPossess();
	}
	Scenes->SetShown(&Scene);
	SetViewTarget(&Scene);
	Zoom = decltype(Zoom)();
}

void AArenaPlayerController::EndScene()
{
	if (UArenaScenes* const Scenes = UArenaScenes::Get(this))
	{
		Scenes->SetShown(nullptr);
		Scenes->Bright = 1.f;
	}
	APawn* const Body = OldPawn.Get();
	OldPawn = nullptr;
	if (Body && !GetPawn())
	{
		Possess(Body);
	}
	if (APawn* const Own = GetPawn())
	{
		SetViewTarget(Own);
	}
}

AArenaSceneManager* AArenaPlayerController::GetScene() const
{
	const UArenaScenes* const Scenes = UArenaScenes::Get(this);
	return Scenes && IsLocalController() ? Scenes->GetShown() : nullptr;
}

bool AArenaPlayerController::IsPawnInputBlocked() const
{
	if (bPauseMenuOpen)
	{
		return true;
	}
	if (const AArenaGameState* GS = GetWorld() ? GetWorld()->GetGameState<AArenaGameState>() : nullptr)
	{
		if (GS->Phase == EArenaMatchPhase::Ended || GS->Phase == EArenaMatchPhase::RoundOver)
		{
			return true;
		}
	}
	return false;
}

bool AArenaPlayerController::IsScoreboardVisible() const
{
	if (bShowScores)
	{
		return true;
	}
	if (const AArenaGameState* GS = GetWorld() ? GetWorld()->GetGameState<AArenaGameState>() : nullptr)
	{
		// (UT2004 shows none by itself)
		const UArenaScriptHUD* const Scripts = UArenaScriptHUD::Get(this);
		return GS->Phase == EArenaMatchPhase::Ended && !(Scripts && Scripts->Tells());
	}
	return false;
}

// ---------------------------------------------------------------------------------------------
// Without a body
// ---------------------------------------------------------------------------------------------

void AArenaPlayerController::LookDown(float HoldSeconds)
{
	// (FindGoodView tries sixteen directions and takes the one with the most room. But within a frame PlayerCalcView gives the same answer again, so
	// that is always the first: he goes on looking the same way. Measured: 56000, his yaw.)
	SetControlRotation(FRotator(FRotator::NormalizeAxis(56000.0 * 360.0 / 65536.0), GetControlRotation().Yaw, 0.0));
	ViewHeldUntil = float(GetWorld()->GetTimeSeconds()) + HoldSeconds;
}

bool AArenaPlayerController::IsViewHeld() const
{
	return ViewHeldUntil > 0.f && float(GetWorld()->GetTimeSeconds()) < ViewHeldUntil;
}

void AArenaPlayerController::SeeDeath(AArenaCharacter& Body)
{
	SetViewTarget(&Body);
	LastPlace = Body.GetPlace();
	Watched = nullptr;
	bBehindView = true;
	bLiesStill = false;
	TurnAway(LastPlace, Body.GetActorRotation().Yaw, Body.GetVelocity().Size());
	LookDown(1.f);
	ScoresDue = float(GetWorld()->GetTimeSeconds()) + 3.f;
}

void AArenaPlayerController::TurnAway(const FVector& Place, double Yaw, double Speed)
{
	// The view is taken somewhere around the pawn (FindFloatingCam), and turned from there to what CameraTrack looks at. Nothing ever says what that is, so
	// it is the map's origin. The view is back with the pawn at once, but goes on looking that way.
	constexpr double S = ArenaUE2World::Scale, Turns = 360.0 / 65536.0;
	const double Wide = Speed < 100.0 * S ? 24000.0 : 12000.0;
	FVector Somewhere = Place;
	for (int32 i = 0; i < 10; ++i)
	{
		const FVector Way = FRotator((FMath::FRand() * 12000.0 - 2000.0) * Turns, Yaw + FMath::FRand() * Wide * Turns, 0.0).Vector();
		FHitResult Hit;
		const bool bHit = ArenaDamage::TraceLevel(GetWorld(), Place + Way * 50.0 * S, Place + Way * 2000.0 * S, FCollisionQueryParams(SCENE_QUERY_STAT(ArenaFloatingCam), false), Hit);
		Somewhere = bHit ? FVector(Hit.Location) - Way * 50.0 * S : Place + Way * 2000.0 * S;
		if (bHit && Hit.Distance > 250.0 * S)
		{
			break;
		}
	}
	SetControlRotation(FRotator(0.0, (-Somewhere).Rotation().Yaw, 0.0));
}

void AArenaPlayerController::SeeWreck(const AActor& Its, const FString& Class, const FVector& LookAt, const FVector& Above, double From, const FRotator* Look)
{
	if (Look)
	{
		SetControlRotation(*Look);
	}
	else
	{
		TurnAway(Its.GetActorLocation(), Its.GetActorRotation().Yaw, Its.GetVelocity().Size());
		LookDown(1.f);
	}
	const FString Range = ArenaSP::GetStockValue(Class, TEXT("TPCamDistRange"));
	const auto Limit = [&Range](const TCHAR* Key, double Default)
	{
		const FString Text = ArenaSP::StructField(Range, Key);
		return Text.IsEmpty() ? Default : FCString::Atod(*Text);
	};
	const double Nearest = Limit(TEXT("Min"), 50.0), Farthest = Limit(TEXT("Max"), 1500.0);
	ShowPlace(Its.GetActorLocation(), GetControlRotation(), 0.0, false);
	if (PlaceView)
	{
		constexpr double Most = 40.0; // (PlayerController.CameraDistRange)
		const double Goal = (Nearest + (Farthest - Nearest) * AArenaPlaceView::CameraDist / Most) * ArenaUE2World::Scale;
		PlaceView->Of = &Its;
		PlaceView->Wreck = AArenaPlaceView::FWreck{ LookAt, Above, From > 0.0 ? From : Goal, Goal };
	}
}

void AArenaPlayerController::Watch(APlayerState& Other)
{
	Watched = &Other;
	SetViewTarget(Other.GetPawn());
	bBehindView = true;
	bShowScores = false; // (Dead.EndState)
	ScoresDue = 0.f;
}

bool AArenaPlayerController::OnlyWatches() const
{
	return PlayerState && PlayerState->IsOnlyASpectator() && GetNetMode() != NM_Client && !ArenaUE2World::IsUE2NetWorld(GetWorld());
}

void AArenaPlayerController::LookFreely()
{
	const APawn* const Before = GetSpectatorPawn();
	const bool bAlready = Before && GetViewTarget() == Before;
	FVector Place;
	FRotator Look;
	GetPlayerViewPoint(Place, Look);
	if (!Before)
	{
		ChangeState(NAME_Spectating);
	}
	Watched = nullptr;
	bBehindView = bShowScores = false; // (Dead.EndState)
	ScoresDue = 0.f;
	if (APawn* const Camera = GetSpectatorPawn(); Camera && !bAlready)
	{
		Camera->SetActorLocation(Place);
		SetViewTarget(Camera);
	}
}

void AArenaPlayerController::TickDeath()
{
	if ((OnlyWatches() ? Watched.IsValid() : ViewHeldUntil > 0.f) && !GetPawn() && !ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		// (RealViewTarget: a player is watched, not a pawn)
		APawn* const His = Watched.IsValid() ? Watched->GetPawn() : nullptr;
		const AActor* const Now = GetViewTarget();
		if (His && His != Now)
		{
			SetViewTarget(His);
		}
		else if (His)
		{
			LastPlace = His->GetActorLocation();
		}
		else if (!Now || Now == this)
		{
			constexpr double Radius = 22.0; // (of a controller: that is the actor that is seen then)
			ShowPlace(AArenaPlaceView::GetPivot(LastPlace), GetControlRotation(), AArenaPlaceView::CameraDist * Radius * ArenaUE2World::Scale, false);
		}
	}
	if (ScoresDue <= 0.f || float(GetWorld()->GetTimeSeconds()) < ScoresDue)
	{
		return;
	}
	const AActor* const Seen = GetViewTarget();
	if (bLiesStill)
	{
		bShowScores = true;
		ScoresDue = 0.f;
	}
	else if (!Seen || Seen->GetVelocity().Size() < ArenaUE2World::Scale)
	{
		bLiesStill = true;
		ScoresDue += 1.f;
	}
	else
	{
		ScoresDue += 3.f;
	}
}

void AArenaPlayerController::ShowPlace(const FVector& Place, const FRotator& Look, double Distance, bool bFixed, const FString& Camera)
{
	if (!PlaceView)
	{
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		PlaceView = GetWorld()->SpawnActor<AArenaPlaceView>(Place, Look, Params);
	}
	if (PlaceView)
	{
		PlaceView->SetActorLocationAndRotation(Place, Look);
		PlaceView->Distance = Distance;
		PlaceView->bFixed = bFixed;
		PlaceView->Camera = Camera;
		PlaceView->Of = nullptr;
		PlaceView->Wreck.Reset();
		SetViewTarget(PlaceView);
	}
}

void AArenaPlayerController::BeginEnd()
{
	if (ScoresDue > 0.f || (bBehindView && IsPawnDead()))
	{
		bShowScores = false; // (Dead.EndState)
	}
	ScoresDue = 0.f;
	bBehindView = true;
	ViewHeldUntil = float(GetWorld()->GetTimeSeconds());
}

void AArenaPlayerController::SeeEnd(const AActor* Focus)
{
	if (GetScene())
	{
		return;
	}
	BeginEnd();
	if (const APawn* const Someone = Cast<APawn>(Focus); Someone && !Focus->IsA<AArenaONS_PowerNode>())
	{
		SetViewTarget(const_cast<APawn*>(Someone));
	}
	else if (Focus)
	{
		constexpr double Radius = 60.0; // (a flag's base)
		FVector Place = AArenaPlaceView::GetPivot(Focus->GetActorLocation());
		FRotator Look = Focus->GetActorRotation();
		double Distance = AArenaPlaceView::CameraDist * Radius * ArenaUE2World::Scale;
		if (const UArenaScriptHUD* const Scripts = UArenaScriptHUD::Get(this))
		{
			Scripts->FindView(*Focus, Place, Look, Distance);
		}
		ShowPlace(Place, Look, Distance, false);
		if (PlaceView)
		{
			PlaceView->Of = Focus;
		}
	}
	LookDown(0.f);
}

void AArenaPlayerController::SeeEnd(const FString& Camera)
{
	UArenaViews* const Views = UArenaViews::Get(this);
	const FArenaMapCamera* const Its = Views ? Views->FindCamera(Camera) : nullptr;
	BeginEnd();
	if (Its)
	{
		const FTransform Frame = Views->GetFrame(Camera);
		ShowPlace(AArenaPlaceView::GetPivot(Frame.GetLocation()), Frame.Rotator(), AArenaPlaceView::CameraDist * Its->Radius, true, Camera);
	}
}

float AArenaPlayerController::GetCameraFOV() const
{
	return ArenaDisplay::GetCameraFOV(Zoom.FOVAngle, 16.f / 9.f);
}

// ---------------------------------------------------------------------------------------------
// Zoom (ArenaZoom.h)
// ---------------------------------------------------------------------------------------------

void AArenaPlayerController::PressZoom(float Most)
{
	const bool bBefore = Zoom.bGrows || Zoom.IsZoomed();
	FUE2NetScriptHUD* Script = FUE2NetScriptHUD::Get();
	if (!Script || !Script->RunZoom(FUE2NetScriptHUD::EZoom::Press, Most, Zoom))
	{
		Zoom.Press(Most);
	}
	if (bBefore != (Zoom.bGrows || Zoom.IsZoomed()))
	{
		FadeZoom();
	}
}

void AArenaPlayerController::ReleaseZoom()
{
	FUE2NetScriptHUD* Script = FUE2NetScriptHUD::Get();
	if (!Script || !Script->RunZoom(FUE2NetScriptHUD::EZoom::Release, 0.f, Zoom))
	{
		Zoom.Release();
	}
}

void AArenaPlayerController::EndZoom()
{
	if (Zoom.IsZoomed())
	{
		FadeZoom();
	}
	FUE2NetScriptHUD* Script = FUE2NetScriptHUD::Get();
	if (!Script || !Script->RunZoom(FUE2NetScriptHUD::EZoom::End, 0.f, Zoom))
	{
		Zoom.End();
	}
}

void AArenaPlayerController::SetZoomFOV(float FOV)
{
	Zoom.DesiredFOV = FOV > 0.f ? FOV : Zoom.DefaultFOV;
	if (FUE2NetScriptHUD* Script = FUE2NetScriptHUD::Get())
	{
		Script->RunZoom(FUE2NetScriptHUD::EZoom::Set, 0.f, Zoom);
	}
}

void AArenaPlayerController::FadeZoom()
{
	const AArenaCharacter* Char = GetArenaCharacter();
	const AArenaWeapon* Weapon = Char && Char->IsAlive() ? Char->GetCurrentWeapon() : nullptr;
	if (Weapon && Weapon->WantsZoomFade())
	{
		ZoomFadeStart = GetWorld()->GetTimeSeconds();
	}
}

float AArenaPlayerController::GetZoomFade() const
{
	constexpr double FadeTime = 0.3;
	return float(FMath::Clamp(1.0 - (GetWorld()->GetTimeSeconds() - ZoomFadeStart) / FadeTime, 0.0, 1.0));
}

void AArenaPlayerController::TickZoom(float DeltaTime)
{
	using EZoom = FUE2NetScriptHUD::EZoom;
	FUE2NetScriptHUD* Script = FUE2NetScriptHUD::Get();
	if (const float Own = FMath::Clamp(UArenaUserSettings::Get()->FOV, 60.f, 140.f); Own != OwnFOV)
	{
		// (the console's FOV)
		OwnFOV = Zoom.DefaultFOV = Zoom.DesiredFOV = Own;
		if (Script)
		{
			Script->RunZoom(EZoom::Set, 0.f, Zoom);
		}
	}
	// a pawn's view alone is adjusted; who has none (the states Dead, Spectating ...) sees with his own angle
	const AArenaCharacter* Char = GetArenaCharacter();
	const bool bHasView = Char && Char->IsAlive();
	if (bSnapView || !bHasView)
	{
		bSnapView = !bHasView;
		if (Zoom.bGrows || Zoom.IsZoomed())
		{
			EndZoom();
		}
		if (Zoom.FOVAngle != Zoom.DesiredFOV)
		{
			Zoom.Snap();
			if (Script)
			{
				Script->RunZoom(EZoom::Set, 0.f, Zoom);
			}
		}
	}
	else if (!Script || !Script->RunZoom(EZoom::Frame, DeltaTime, Zoom))
	{
		Zoom.Tick(DeltaTime);
	}
}

bool AArenaPlayerController::InputKey(const FInputKeyEventArgs& Params)
{
	// UT2004's speech menu takes the numbers, the wheel and Escape while it is open (and a key that it has taken until that is let go)
	if (Params.Key == SpeechMenuHeld)
	{
		if (Params.Event == IE_Repeat)
		{
			return true;
		}
		SpeechMenuHeld = EKeys::Invalid;
	}
	if ((Params.Event == IE_Pressed || Params.Event == IE_DoubleClick) && !bPauseMenuOpen)
	{
		FUE2NetScriptHUD* const Theirs = FUE2NetScriptHUD::Get();
		UArenaScriptHUD* const Own = Theirs ? nullptr : UArenaScriptHUD::Get(this);
		const uint8 Code = (Theirs && Theirs->IsSpeechMenuOpen()) || (Own && Own->IsSpeechMenuOpen()) ? UE2NetModMenus::KeyCode(Params.Key) : 0;
		if (Code && (Theirs ? Theirs->SpeechMenuKey(Code, true) : Own->SpeechMenuKey(Code, true)))
		{
			SpeechMenuHeld = Params.Key;
			return true;
		}
	}
	if ((Params.Event == IE_Pressed || Params.Event == IE_Released) && (Params.Key == EKeys::Left || Params.Key == EKeys::Right || Params.Key == EKeys::Up || Params.Key == EKeys::Down)
		&& ArenaNet::IsPlayingDemo())
	{
		if (FUE2NetScriptHUD* const Theirs = FUE2NetScriptHUD::Get())
		{
			Theirs->ConsoleKey(UE2NetModMenus::KeyCode(Params.Key), Params.Event == IE_Pressed);
			return true;
		}
	}
	// A server's interactions have the wheel before it changes the weapon: some zoom with it (IK_STORM_V4b.ZoomInteraction)
	if (Params.Event == IE_Pressed && (Params.Key == EKeys::MouseScrollUp || Params.Key == EKeys::MouseScrollDown) && Zoom.IsZoomed())
	{
		if (FUE2NetScriptHUD* Script = FUE2NetScriptHUD::Get(); Script && Script->TurnWheel(Params.Key == EKeys::MouseScrollUp))
		{
			return true;
		}
	}
	return Super::InputKey(Params);
}

void AArenaPlayerController::ExpireMessages()
{
	const float Now = GetWorld()->GetTimeSeconds();
	const float KillLife = PCKillMessageLifetime();
	KillMessages.RemoveAll([Now, KillLife](const FArenaKillMessage& M) { return Now - M.Time > KillLife; });
	CenterMessages.RemoveAll([Now](const FArenaCenterMessage& M) { return Now - M.Time > M.Duration; });
	LocalMessages.RemoveAll([Now](const FArenaCenterMessage& M) { return Now - M.Time > M.Duration; });
	DamageIndicators.RemoveAll([Now](const FDamageIndicator& D) { return Now - D.Time > PCDamageIndicatorLifetime; });
}

void AArenaPlayerController::UpdateRotation(float DeltaTime)
{
	// (who flies a fighter on a server looks where that has turned)
	if (FUE2NetPlay* const Play = FUE2NetPlay::Get(); !Play || !Play->Fly(DeltaTime, RotationInput))
	{
		Super::UpdateRotation(DeltaTime);
	}
}

void AArenaPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);

	ExpireMessages();
	UpdateStartupMessages();
	TickDeath();
	ArenaMidGameMenu::TickMap(*this);
	if (const FString Note = ArenaVoice::TakeNote(); !Note.IsEmpty())
	{
		TellPlayer(Note);
	}
#if !UE_BUILD_SHIPPING
	TickTestMessages();
#endif

	if (!IsPaused())
	{
		TickFlash(DeltaTime);
	}
	TickZoom(DeltaTime);
	if (AArenaPlayerCameraManager* Manager = Cast<AArenaPlayerCameraManager>(PlayerCameraManager))
	{
		AArenaSceneManager* const Scene = GetScene();
		if (Scene && GetViewTarget() != Scene)
		{
			SetViewTarget(Scene); // (the start of the match has shown them their pawn since)
		}
		Manager->ViewFOV43 = Scene ? Scene->GetFOV() : Zoom.FOVAngle; // (whatever is looked through)
		Manager->DefaultFOV = ArenaDisplay::GetCameraFOV(Manager->ViewFOV43, Manager->DefaultAspectRatio);
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		if (Char->Camera)
		{
			Char->Camera->SetFieldOfView(ArenaDisplay::GetCameraFOV(Zoom.FOVAngle, Char->Camera->AspectRatio));
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Messages API
// ---------------------------------------------------------------------------------------------

int32 AArenaPlayerController::MessageDisplayHold = 0;

bool AArenaPlayerController::IsQuiet() const
{
	return MessageDisplayHold > 0 || ArenaMessages::IsUsed(GetWorld());
}

void AArenaPlayerController::AddKillMessage(APlayerState* Killer, APlayerState* Victim, const FString& WeaponName, bool bHeadshot)
{
	if (IsQuiet())
	{
		return;
	}
	const AArenaGameState* GS = GetWorld()->GetGameState<AArenaGameState>();
	const bool bTeamGame = GS && GS->IsTeamGame();

	FArenaKillMessage Msg;
	const bool bSuicide = (Killer == nullptr || Killer == Victim);
	Msg.Killer = bSuicide ? FString() : Killer->GetPlayerName();
	Msg.Victim = Victim ? Victim->GetPlayerName() : FString(TEXT("Someone"));
	Msg.Weapon = WeaponName;
	Msg.KillerColor = PCPlayerColorFor(bSuicide ? nullptr : Killer, PlayerState, bTeamGame);
	Msg.VictimColor = PCPlayerColorFor(Victim, PlayerState, bTeamGame);
	Msg.bHeadshot = bHeadshot;
	Msg.ConsoleText = ArenaLocalMessages::GetDeathString(Msg.Killer, Victim ? Victim->GetPlayerName() : FString(), WeaponName, bHeadshot);
	Msg.Time = GetWorld()->GetTimeSeconds();
	KillMessages.Add(Msg);
	while (KillMessages.Num() > PCMaxKillMessages)
	{
		KillMessages.RemoveAt(0);
	}

	// Personal confirmation when we score a frag (UT2004 xDeathMessage hands the killer xKillerMessagePlus)
	if (!bSuicide && Killer == PlayerState && Victim && Victim != PlayerState)
	{
		AddLocalMessage(EArenaLocalMessage::Killer, 0, Victim);
		if (const AArenaPlayerState* const Own = GetPlayerState<AArenaPlayerState>(); Own && Own->MultiKillCount >= 2)
		{
			AddLocalMessage(EArenaLocalMessage::MultiKill, Own->MultiKillCount - 1);
		}
	}
}

void AArenaPlayerController::AddNamedKillMessage(const FString& KillerName, APlayerState* Victim, const FString& WeaponName, const FString& ConsoleText)
{
	if (IsQuiet())
	{
		return;
	}
	const AArenaGameState* GS = GetWorld()->GetGameState<AArenaGameState>();
	const bool bTeamGame = GS && GS->IsTeamGame();

	FArenaKillMessage Msg;
	Msg.Killer = KillerName;
	Msg.Victim = Victim ? Victim->GetPlayerName() : FString(TEXT("Someone"));
	Msg.Weapon = WeaponName;
	Msg.KillerColor = PCPlayerColorFor(nullptr, PlayerState, bTeamGame);
	Msg.VictimColor = PCPlayerColorFor(Victim, PlayerState, bTeamGame);
	Msg.ConsoleText = ConsoleText;
	Msg.Time = GetWorld()->GetTimeSeconds();
	KillMessages.Add(Msg);
	while (KillMessages.Num() > PCMaxKillMessages)
	{
		KillMessages.RemoveAt(0);
	}
}

void AArenaPlayerController::AddConsoleLine(const FString& Text, const FColor& Color)
{
	if (IsQuiet())
	{
		return;
	}
	if (Text.IsEmpty() || !GetWorld())
	{
		return;
	}
	FArenaKillMessage Msg;
	Msg.ConsoleText = Text;
	Msg.ConsoleColor = Color;
	Msg.Time = GetWorld()->GetTimeSeconds();
	KillMessages.Add(Msg);
	while (KillMessages.Num() > PCMaxKillMessages)
	{
		KillMessages.RemoveAt(0);
	}
}

void AArenaPlayerController::TellPlayer(const FString& Text)
{
	if (Text.IsEmpty())
	{
		return;
	}
	if (FUE2NetScriptHUD* const Theirs = FUE2NetScriptHUD::Get(); Theirs && Theirs->ShowText(Text))
	{
		return;
	}
	if (ArenaMessages::IsUsed(GetWorld()))
	{
		ArenaMessages::Call(GetWorld(), ArenaMessages::FTo::One(this), TEXT("ClientMessage"), { ArenaMessages::FValue::Text(Text), ArenaMessages::FValue::Name(TEXT("Event")) });
		return;
	}
	AddConsoleLine(Text, FColor::White);
}

void AArenaPlayerController::AddLocalMessage(EArenaLocalMessage Kind, int32 Switch, const APlayerState* Name1, const APlayerState* Name2)
{
	if (IsQuiet())
	{
		return;
	}
	using namespace ArenaLocalMessages;
	if (Kind == EArenaLocalMessage::None || !GetWorld())
	{
		return;
	}
	const FStyle& Style = GetStyle(Kind);
	const bool bLocalIsName1 = Name1 && Name1 == PlayerState;
	FArenaCenterMessage Msg;
	Msg.Text = GetString(Kind, Switch, Name1 ? Name1->GetPlayerName() : FString(), Name2 ? Name2->GetPlayerName() : FString(), bLocalIsName1);
	if (Msg.Text.IsEmpty())
	{
		return;
	}
	Msg.Color = FLinearColor(Style.DrawColor);
	Msg.Duration = Style.Lifetime;
	Msg.Time = GetWorld()->GetTimeSeconds();
	Msg.Kind = Kind;
	Msg.Switch = Switch;
	Msg.FontSize = GetFontSize(Kind, Switch, bLocalIsName1, Name2 != nullptr);
	// HudBase.LocalizedMessage: a unique message takes the place of the one of its class, else a new slot (the oldest goes)
	const int32 Same = Style.bIsUnique ? LocalMessages.IndexOfByPredicate([Kind](const FArenaCenterMessage& M) { return M.Kind == Kind; }) : INDEX_NONE;
	if (Same != INDEX_NONE)
	{
		LocalMessages[Same] = Msg;
		return;
	}
	if (LocalMessages.Num() >= MaxLocalMessages)
	{
		LocalMessages.RemoveAt(0);
	}
	LocalMessages.Add(Msg);
}

void AArenaPlayerController::AddCustomLocalMessage(const FString& Text, const ArenaLocalMessages::FStyle& Style, int32 FontSize, FName ClassName)
{
	if (IsQuiet())
	{
		return;
	}
	if (Text.IsEmpty() || !GetWorld())
	{
		return;
	}
	FArenaCenterMessage Msg;
	Msg.Text = Text;
	Msg.Color = FLinearColor(Style.DrawColor);
	Msg.Duration = Style.Lifetime;
	Msg.Time = GetWorld()->GetTimeSeconds();
	Msg.FontSize = FontSize;
	Msg.bCustomStyle = true;
	Msg.CustomStyle = Style;
	Msg.CustomClass = ClassName;
	// HudBase.LocalizedMessage: as AddLocalMessage, by class
	const int32 Same = Style.bIsUnique ? LocalMessages.IndexOfByPredicate([ClassName](const FArenaCenterMessage& M) { return M.bCustomStyle && M.CustomClass == ClassName; })
		: INDEX_NONE;
	if (Same != INDEX_NONE)
	{
		LocalMessages[Same] = Msg;
		return;
	}
	if (LocalMessages.Num() >= ArenaLocalMessages::MaxLocalMessages)
	{
		LocalMessages.RemoveAt(0);
	}
	LocalMessages.Add(Msg);
}

void AArenaPlayerController::TickTestMessages()
{
	// -AutoLocalMessages=<sec>: at that world time this player "kills" one bot and is "killed" by another 0.4 s later
	// (console kill lines, xKillerMessagePlus, xVictimMessage), for -AutoScreenshot checks of the message styles
	static float TestTime = -2.f;
	if (TestTime < -1.f)
	{
		TestTime = -1.f;
		FParse::Value(FCommandLine::Get(), TEXT("AutoLocalMessages="), TestTime);
	}
	const AArenaGameState* GS = GetWorld() ? GetWorld()->GetGameState<AArenaGameState>() : nullptr;
	if (TestTime < 0.f || TestMessageStep >= 2 || !GS || !IsLocalController() || !PlayerState)
	{
		return;
	}
	TArray<APlayerState*> Others;
	for (APlayerState* PS : GS->PlayerArray)
	{
		if (PS && PS != PlayerState)
		{
			Others.Add(PS);
		}
	}
	const float Now = GetWorld()->GetTimeSeconds();
	if (Others.Num() == 0 || Now < TestTime + 0.4f * TestMessageStep)
	{
		return;
	}
	if (TestMessageStep == 0)
	{
		AddKillMessage(PlayerState, Others[0], TEXT("Shard Cannon"), false);
	}
	else
	{
		APlayerState* Killer = Others[Others.Num() > 1 ? 1 : 0];
		AddKillMessage(Killer, PlayerState, TEXT("Rocket Launcher"), false);
		NotifyDied(Killer, TEXT("Rocket Launcher"));
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("AutoLocalMessages: step %d at %.2f"), TestMessageStep, Now);
	++TestMessageStep;
}

void AArenaPlayerController::ReceiveStartupMessage(int32 Stage)
{
	// UnrealGame.StartupMessage.ClientReceive
	if (IsQuiet())
	{
		return;
	}
	AddLocalMessage(EArenaLocalMessage::Startup, Stage);
	const auto Hear = [this](const TCHAR* Name, float Volume)
	{
		ArenaSounds::Play(GetWorld(), ArenaArt::LoadOneShotSound(Name), FVector::ZeroVector, Volume, ArenaSounds::DefaultRadius, 1.f, true);
	};
	if (Stage > 1 && Stage < 5)
	{
		// xPlayer.PlayBeepSound
		Hear(TEXT("Sounds/MenuSounds/selectJ"), ArenaSounds::DefaultVolume);
	}
	else if (Stage == 5 && !ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		// PlayStatusAnnouncement('Play') with the stock status announcer (UnrealGame.FemaleAnnouncer), but not for a
		// server's players: they have no Level.Game, which it asks first
		Hear(TEXT("Sounds/AnnouncerFemale2K4/Generic_Play"), 1.f);
	}
	else if (Stage == 7)
	{
		// (ClientPlaySound)
		Hear(TEXT("Sounds/GameSounds/Fanfares_UT2K3Fanfare11"), 1.f);
	}
}

void AArenaPlayerController::UpdateStartupMessages()
{
	// UT2004 DeathMatch.PendingMatch: StartupMessage stage 5 - CountDown each second (beep), stage 5 when the match
	// starts ("Play" announcement). Driven by the replicated game state, so it shows on every client.
	// (a UT2004 server tells its players itself: PlayStartupMessage)
	const AArenaGameState* GS = GetWorld() ? GetWorld()->GetGameState<AArenaGameState>() : nullptr;
	if (!GS || !IsLocalController() || ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		return;
	}
	if (!bPhaseSeen)
	{
		// joined (or loaded) mid-match: nothing to announce for what already happened
		bPhaseSeen = true;
		LastPhaseSeen = GS->Phase;
		LastCountdownSeen = GS->Phase == EArenaMatchPhase::Countdown ? -1 : GS->CountdownRemaining;
	}
	if (GS->Phase == EArenaMatchPhase::Countdown)
	{
		const int32 N = GS->CountdownRemaining;
		if (N != LastCountdownSeen && N >= 1 && N <= 3)
		{
			ReceiveStartupMessage(5 - N);
		}
		LastCountdownSeen = N;
	}
	else if (GS->Phase == EArenaMatchPhase::Playing && LastPhaseSeen == EArenaMatchPhase::Countdown)
	{
		ReceiveStartupMessage(5);
		LastCountdownSeen = -1;
	}
	LastPhaseSeen = GS->Phase;
}

void AArenaPlayerController::AddCenterMessage(const FString& Text, const FLinearColor& Color, float Duration)
{
	if (!IsQuiet())
	{
		AddNotice(Text, Color, Duration);
	}
}

void AArenaPlayerController::AddNotice(const FString& Text, const FLinearColor& Color, float Duration)
{
	if (Text.IsEmpty())
	{
		return;
	}
	// Replace an identical message instead of stacking duplicates
	CenterMessages.RemoveAll([&Text](const FArenaCenterMessage& M) { return M.Text == Text; });

	FArenaCenterMessage Msg;
	Msg.Text = Text;
	Msg.Color = Color;
	Msg.Duration = FMath::Max(0.5f, Duration);
	Msg.Time = GetWorld()->GetTimeSeconds();
	CenterMessages.Add(Msg);
	while (CenterMessages.Num() > PCMaxCenterMessages)
	{
		CenterMessages.RemoveAt(0);
	}
}

void AArenaPlayerController::NotifyHitEnemy(float Damage, bool bHeadshot)
{
	const float Now = GetWorld()->GetTimeSeconds();
	// Multi-pellet weapons report many hits in one frame: only one sound per short window
	// (UT2004 has none at all)
	if (!IsQuiet() && (Now - LastHitEnemyTime > 0.06f || (bHeadshot && !bLastHitHeadshot)))
	{
		ArenaAssets::PlaySound2D(this, TEXT("S_Hit"), 0.7f, bHeadshot ? 1.35f : 1.f);
	}
	LastHitEnemyTime = Now;
	bLastHitHeadshot = bHeadshot;
}

void AArenaPlayerController::NotifyTookDamage(const FVector& FromLocation, float Damage)
{
	FDamageIndicator Indicator;
	Indicator.From = FromLocation;
	Indicator.Time = GetWorld()->GetTimeSeconds();
	Indicator.Damage = Damage;
	DamageIndicators.Add(Indicator);
	while (DamageIndicators.Num() > PCMaxDamageIndicators)
	{
		DamageIndicators.RemoveAt(0);
	}
}

void AArenaPlayerController::NotifyPickup(const FString& ItemName)
{
	PickupMessage = ItemName;
	PickupMessageTime = GetWorld()->GetTimeSeconds();
}

FString AArenaPlayerController::GetPickupMessage(float& OutAge) const
{
	OutAge = GetWorld() ? GetWorld()->GetTimeSeconds() - PickupMessageTime : 1000.f;
	return PickupMessage;
}

void AArenaPlayerController::NotifyDied(APlayerState* Killer, const FString& WeaponName)
{
	// UT2004 xDeathMessage: the victim gets xVictimMessage; a suicide / environment death only has the console line
	if (Killer && Killer != PlayerState)
	{
		AddLocalMessage(EArenaLocalMessage::Victim, 0, Killer);
	}
	DamageIndicators.Reset();
}

// ---------------------------------------------------------------------------------------------
// Input handlers
// ---------------------------------------------------------------------------------------------

void AArenaPlayerController::OnMove(const FInputActionValue& Value)
{
	if (IsPawnInputBlocked())
	{
		return;
	}
	APawn* P = GetPawn();
	if (!P || IsPawnDead())
	{
		return;
	}
	const FVector2D Axis = Value.Get<FVector2D>();
	// UE2 PlayerWalking moves along the yaw only; PlayerSwimming along the full view rotation.
	const ACharacter* Char = Cast<ACharacter>(P);
	const bool bSwimming = Char && Char->GetCharacterMovement() && Char->GetCharacterMovement()->IsSwimming();
	const FRotator YawRot = bSwimming ? GetControlRotation() : FRotator(0.f, GetControlRotation().Yaw, 0.f);
	const FRotationMatrix RotMatrix(YawRot);
	if (Axis.Y != 0.f)
	{
		P->AddMovementInput(RotMatrix.GetUnitAxis(EAxis::X), Axis.Y);
	}
	if (Axis.X != 0.f)
	{
		P->AddMovementInput(RotMatrix.GetUnitAxis(EAxis::Y), Axis.X);
	}
}

bool AArenaPlayerController::IsLookInputIgnored() const
{
	return Super::IsLookInputIgnored() || IsViewHeld();
}

void AArenaPlayerController::OnLook(const FInputActionValue& Value)
{
	if (bPauseMenuOpen || IsLookInputIgnored())
	{
		return;
	}
	const UArenaUserSettings* S = UArenaUserSettings::Get();
	const FVector2D Axis = Value.Get<FVector2D>();
	// Engine.PlayerInput scales both mouse axes using DesiredFOV in UT's 4:3 coordinates.
	const float Scale = PCMouseDegreesPerCount * FMath::Max(0.01f, S->MouseSensitivity) * (GetDesiredFOV43() * 0.01111f);
	// Applied straight to RotationInput so legacy input scale settings don't interfere.
	RotationInput.Yaw += Axis.X * Scale;
	RotationInput.Pitch += Axis.Y * Scale * (S->bInvertY ? -1.f : 1.f);
}

void AArenaPlayerController::OnGamepadLook(const FInputActionValue& Value)
{
	if (bPauseMenuOpen || IsLookInputIgnored())
	{
		return;
	}
	const UArenaUserSettings* S = UArenaUserSettings::Get();
	const FVector2D Axis = Value.Get<FVector2D>();
	const float Dt = GetWorld()->GetDeltaSeconds();
	const float Sens = FMath::Max(0.01f, S->MouseSensitivity);
	RotationInput.Yaw += Axis.X * PCGamepadYawRate * Sens * Dt;
	// Right stick up should look up (non-inverted); the raw axis comes in the opposite sense to mouse Y
	RotationInput.Pitch -= Axis.Y * PCGamepadPitchRate * Sens * Dt * (S->bInvertY ? -1.f : 1.f);
}

void AArenaPlayerController::OnJumpPressed()
{
	if (IsPawnInputBlocked())
	{
		return;
	}
	if (AskToGoOn())
	{
		return; // (Dead.PlayerMove: it counts as Fire)
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		if (Char->IsAlive())
		{
			Char->Jump();
		}
	}
}

void AArenaPlayerController::OnJumpReleased()
{
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		Char->StopJumping();
	}
}

void AArenaPlayerController::OnCrouchPressed()
{
	if (IsPawnInputBlocked())
	{
		return;
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		if (Char->IsAlive())
		{
			Char->SetDuckInput(true);
		}
	}
}

void AArenaPlayerController::OnCrouchReleased()
{
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		Char->SetDuckInput(false);
	}
}

void AArenaPlayerController::OnWalkPressed()
{
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		Char->SetWalkInput(!IsPawnInputBlocked());
	}
}

void AArenaPlayerController::OnWalkReleased()
{
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		Char->SetWalkInput(false);
	}
}

void AArenaPlayerController::OnDodgePressed()
{
	if (IsPawnInputBlocked())
	{
		return;
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		if (Char->IsAlive())
		{
			Char->OnDodgeKey();
		}
	}
}

bool AArenaPlayerController::AskToGoOn()
{
	if (GetScene())
	{
		if (AArenaGameMode* const Mode = GetWorld()->GetAuthGameMode<AArenaGameMode>())
		{
			Mode->SkipIntro();
		}
		return true;
	}
	if (!IsPawnDead() || OnlyWatches())
	{
		return false;
	}
	AArenaGameMode* const GM = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	if (GM && !IsViewHeld() && !ArenaMidGameMenu::ShowMapFirst(*this))
	{
		GM->RequestRespawn(this);
	}
	return true;
}

void AArenaPlayerController::OnFirePressed()
{
	if (ArenaNet::HandleSpectatorFire(this, false))
	{
		return; // spectating a UT2004 server: the server's spectator controls (Net/UE2NetWorld.h)
	}
	if (IsPawnInputBlocked())
	{
		if (AArenaGameMode* const GM = bPauseMenuOpen ? nullptr : GetWorld()->GetAuthGameMode<AArenaGameMode>())
		{
			GM->Continue();
		}
		return; // pause menu clicks are handled by HUD hit boxes
	}
	if (AskToGoOn())
	{
		return;
	}
	if (const AArenaGameMode* const Mode = OnlyWatches() ? GetWorld()->GetAuthGameMode<AArenaGameMode>() : nullptr; Mode && Mode->GetRules())
	{
		Mode->GetRules()->WatchNext(*this); // (Spectating.Fire)
		return;
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		Char->PressFire(0);
	}
}

void AArenaPlayerController::OnFireReleased()
{
	if (ArenaNet::HandleNetPlayInput(this, int32(FUE2NetPlay::EInput::FireRelease)))
	{
		return; // playing on a UT2004 server (Net/UE2NetPlay.h)
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		if (Char->IsAlive())
		{
			Char->ReleaseFire(0);
		}
	}
}

void AArenaPlayerController::OnAltFirePressed()
{
	if (ArenaNet::HandleSpectatorFire(this, true))
	{
		return; // spectating a UT2004 server: the server's spectator controls (Net/UE2NetWorld.h)
	}
	if (IsPawnInputBlocked())
	{
		if (AArenaGameMode* const GM = bPauseMenuOpen ? nullptr : GetWorld()->GetAuthGameMode<AArenaGameMode>())
		{
			GM->Continue();
		}
		return;
	}
	if (AskToGoOn())
	{
		return;
	}
	if (OnlyWatches())
	{
		LookFreely(); // (Spectating.AltFire)
		return;
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		Char->PressFire(1);
	}
}

void AArenaPlayerController::OnAltFireReleased()
{
	if (ArenaNet::HandleNetPlayInput(this, int32(FUE2NetPlay::EInput::AltFireRelease)))
	{
		return; // playing on a UT2004 server (Net/UE2NetPlay.h)
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		if (Char->IsAlive())
		{
			Char->ReleaseFire(1);
		}
	}
}

void AArenaPlayerController::OnTapForward()
{
	if (bPauseMenuOpen)
	{
		OnMenuUp();
		return;
	}
	if (IsPawnInputBlocked())
	{
		return;
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		if (Char->IsAlive())
		{
			Char->OnDirectionTap(EArenaDir::Forward);
		}
	}
}

void AArenaPlayerController::OnTapBack()
{
	if (bPauseMenuOpen)
	{
		OnMenuDown();
		return;
	}
	if (IsPawnInputBlocked())
	{
		return;
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		if (Char->IsAlive())
		{
			Char->OnDirectionTap(EArenaDir::Back);
		}
	}
}

void AArenaPlayerController::OnTapLeft()
{
	if (bPauseMenuOpen)
	{
		OnMenuLeft();
		return;
	}
	if (IsPawnInputBlocked())
	{
		return;
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		if (Char->IsAlive())
		{
			Char->OnDirectionTap(EArenaDir::Left);
		}
	}
}

void AArenaPlayerController::OnTapRight()
{
	if (bPauseMenuOpen)
	{
		OnMenuRight();
		return;
	}
	if (IsPawnInputBlocked())
	{
		return;
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		if (Char->IsAlive())
		{
			Char->OnDirectionTap(EArenaDir::Right);
		}
	}
}

void AArenaPlayerController::OnNextWeapon()
{
	if (IsPauseSettingsOpen())
	{
		// mouse wheel adjusts the hovered / selected value
		ChangePauseSetting(PauseSettingsSelection, +1);
		return;
	}
	if (bPauseMenuOpen)
	{
		OnMenuUp();
		return;
	}
	if (IsPawnInputBlocked())
	{
		return;
	}
	if (ArenaNet::HandleNetPlayInput(this, int32(FUE2NetPlay::EInput::NextWeapon)))
	{
		return; // playing on a UT2004 server (Net/UE2NetPlay.h)
	}
	if (AArenaONS_Vehicle* Vehicle = Cast<AArenaONS_Vehicle>(GetPawn()))
	{
		Vehicle->MoveCamera(1);
		return;
	}
	if (AArenaONS_VehicleSeat* const Seat = Cast<AArenaONS_VehicleSeat>(GetPawn()))
	{
		Seat->MoveCamera(1);
		return;
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		if (Char->IsAlive())
		{
			Char->NextWeapon();
		}
	}
}

void AArenaPlayerController::OnPrevWeapon()
{
	if (IsPauseSettingsOpen())
	{
		ChangePauseSetting(PauseSettingsSelection, -1);
		return;
	}
	if (bPauseMenuOpen)
	{
		OnMenuDown();
		return;
	}
	if (IsPawnInputBlocked())
	{
		return;
	}
	if (ArenaNet::HandleNetPlayInput(this, int32(FUE2NetPlay::EInput::PrevWeapon)))
	{
		return; // playing on a UT2004 server (Net/UE2NetPlay.h)
	}
	if (AArenaONS_Vehicle* Vehicle = Cast<AArenaONS_Vehicle>(GetPawn()))
	{
		Vehicle->MoveCamera(-1);
		return;
	}
	if (AArenaONS_VehicleSeat* const Seat = Cast<AArenaONS_VehicleSeat>(GetPawn()))
	{
		Seat->MoveCamera(-1);
		return;
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		if (Char->IsAlive())
		{
			Char->PrevWeapon();
		}
	}
}

void AArenaPlayerController::OnSlot(int32 Slot)
{
	if (bPauseMenuOpen)
	{
		if (bPauseSettingsOpen)
		{
			return;
		}
		const int32 Index = Slot - 1;
		if (GetPauseMenuItems().IsValidIndex(Index))
		{
			PauseMenuSelection = Index;
			ActivatePauseItem(Index);
		}
		return;
	}
	if (IsPawnInputBlocked())
	{
		return;
	}
	if (ArenaNet::HandleNetPlayInput(this, int32(FUE2NetPlay::EInput::Slot), Slot))
	{
		return; // playing on a UT2004 server (Net/UE2NetPlay.h)
	}
	if (AArenaONS_Vehicle* const Vehicle = ArenaONS::GetControlledVehicle(this))
	{
		Vehicle->ChangeSeat(ArenaONS::GetControlledSeat(this), Slot - 1); // (Vehicle.SwitchWeapon)
		return;
	}
	AArenaCharacter* Char = GetArenaCharacter();
	if (!Char || !Char->IsAlive())
	{
		return;
	}
	if (Slot == 0)
	{
		// Key 0 selects (and cycles) the weapons of slot 0 / 10 (instagib rifle, warhead launcher, orbital designator)
		const AArenaWeapon* Before = Char->GetCurrentWeapon();
		Char->SwitchToSlot(0);
		if (Char->GetCurrentWeapon() == Before)
		{
			Char->SwitchToSlot(10);
		}
		if (AWeap_Translocator* Launcher = Cast<AWeap_Translocator>(Char->GetCurrentWeapon()); Launcher && Launcher == Before)
		{
			Launcher->Reselect();
		}
		return;
	}
	Char->SwitchToSlot(Slot);
}

void AArenaPlayerController::OnTranslocatorKey()
{
	if (IsPawnInputBlocked())
	{
		return;
	}
	if (ArenaNet::HandleNetPlayInput(this, int32(FUE2NetPlay::EInput::Slot), 10))
	{
		return; // playing on a UT2004 server (Net/UE2NetPlay.h)
	}
	AArenaCharacter* Char = GetArenaCharacter();
	if (!Char || !Char->IsAlive())
	{
		return;
	}
	// Weapon.Reselect when the group's weapon is already held (TransLauncher: beacon camera / back)
	if (AWeap_Translocator* T = Cast<AWeap_Translocator>(Char->GetCurrentWeapon()))
	{
		T->Reselect();
		return;
	}
	const AArenaWeapon* const Before = Char->GetCurrentWeapon();
	Char->SwitchToSlot(10);
	AArenaGameMode* const Mode = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	if (Mode && Mode->GetRules() && Before == Char->GetCurrentWeapon() && !Char->GetWeapons().ContainsByPredicate([](const AArenaWeapon* It) { return It && It->Slot == 10; }))
	{
		Mode->GetRules()->OnNoTranslocator(*this); // (Pawn.SwitchWeapon)
	}
}

void AArenaPlayerController::OnScoreboardPressed()
{
	// HUD.ShowScores: every press turns it over. (Who holds the key for a moment wants it for as long as that.)
	bShowScores = !bShowScores;
	ScoresPressedAt = FPlatformTime::Seconds();
}

void AArenaPlayerController::OnScoreboardReleased()
{
	if (FPlatformTime::Seconds() - ScoresPressedAt > 0.3)
	{
		bShowScores = false;
	}
}

void AArenaPlayerController::OnUse()
{
	if (IsPawnInputBlocked())
	{
		return;
	}
	if (ArenaNet::HandleNetPlayInput(this, int32(FUE2NetPlay::EInput::Use)))
	{
		return; // playing on a UT2004 server (Net/UE2NetPlay.h)
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		if (Char->IsAlive())
		{
			Char->Use();
		}
	}
}

void AArenaPlayerController::OnSpeechMenu()
{
	if (IsPawnInputBlocked())
	{
		return;
	}
	if (FUE2NetScriptHUD* const Theirs = FUE2NetScriptHUD::Get())
	{
		Theirs->ToggleSpeechMenu();
	}
	else if (UArenaScriptHUD* const Own = UArenaScriptHUD::Get(this))
	{
		Own->ToggleSpeechMenu();
	}
}

void AArenaPlayerController::OnThrowWeapon()
{
	if (!IsPawnInputBlocked() && !ArenaNet::HandleNetPlayInput(this, int32(FUE2NetPlay::EInput::ThrowWeapon)))
	{
		ArenaCommands::ThrowWeapon(*this);
	}
}

void AArenaPlayerController::OnDropFlag()
{
	if (!IsPawnInputBlocked() && !ArenaNet::HandleNetPlayInput(this, int32(FUE2NetPlay::EInput::DropFlag)))
	{
		ArenaCommands::DropFlag(*this);
	}
}

void AArenaPlayerController::OnHorn()
{
	if (!IsPawnInputBlocked() && !ArenaNet::HandleNetPlayInput(this, int32(FUE2NetPlay::EInput::Horn)))
	{
		ArenaCommands::Taunt(*this, TEXT("gesture_point"));
	}
}

void AArenaPlayerController::OnBasePath(int32 TeamNum)
{
	if (!IsPawnInputBlocked() && !ArenaNet::HandleNetPlayInput(this, int32(FUE2NetPlay::EInput::BasePath), TeamNum))
	{
		ArenaCommands::ShowPath(*this, TeamNum);
	}
}

void AArenaPlayerController::OnSuicide()
{
	if (IsPawnInputBlocked())
	{
		return;
	}
	if (ArenaNet::HandleNetPlayInput(this, int32(FUE2NetPlay::EInput::Suicide)))
	{
		return; // playing on a UT2004 server (Net/UE2NetPlay.h)
	}
	if (AArenaCharacter* Char = GetArenaCharacter())
	{
		if (Char->IsAlive() && Char->HasAuthority())
		{
			Char->Suicide();
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Pause menu
// ---------------------------------------------------------------------------------------------

const TArray<FString>& AArenaPlayerController::GetPauseMenuItems() const
{
	if (ArenaSinglePlayer::IsCampaignMatch(GetWorld()))
	{
		static const TArray<FString> CampaignItems = { TEXT("Settings"), TEXT("Forfeit"), TEXT("Exit Game") };
		return CampaignItems;
	}
	static const TArray<FString> Items = {
		TEXT("Resume"),
		TEXT("Settings"),
		TEXT("Restart Match"),
		TEXT("Leave to Main Menu"),
		TEXT("Quit Game")
	};
	return Items;
}

const TArray<FName>& AArenaPlayerController::GetPauseSettingsRows()
{
	static const TArray<FName> Rows = []()
	{
		TArray<FName> Result = UArenaUserSettings::GetAdjustableSettingIds();
		Result.Add(FName(TEXT("Back")));
		return Result;
	}();
	return Rows;
}

void AArenaPlayerController::OnPausePressed()
{
	if (IsPauseSettingsOpen())
	{
		OpenPauseSettings(false);
		ArenaAssets::PlaySound2D(this, TEXT("S_MenuMove"), 0.6f);
		return;
	}
	if (FUE2NetScriptHUD* const Theirs = FUE2NetScriptHUD::Get(); Theirs && Theirs->IsMenuOpen())
	{
		Theirs->MenuKey(27, 1); // (Escape goes to it; it has the keyboard by itself, unless the press came in another way)
		return;
	}
	if (!bPauseMenuOpen && ArenaNet::OpenDemoMenu())
	{
		return;
	}
	SetPauseMenuOpen(!bPauseMenuOpen);
}

void AArenaPlayerController::Pause()
{
	if (FUE2NetPlay* const Play = FUE2NetPlay::Get(); Play && ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		Play->Pause();
	}
	else if (AArenaGameMode* const Mode = GetWorld()->GetAuthGameMode<AArenaGameMode>())
	{
		Mode->PauseGame(*this, !IsPaused());
	}
}

void AArenaPlayerController::ClientFlash(float Scale, const FVector& Fog)
{
	FlashScale = Scale; // (ScreenFlashScaling is 1)
	FlashFog = Fog * 0.001;
}

void AArenaPlayerController::TickFlash(float DeltaTime)
{
	// ViewFlash: back to the picture as it is, or as the place where the eyes are has it
	const float Step = 0.6f * FMath::Min(DeltaTime, 0.1f);
	double Goal = 1.0;
	FVector GoalFog = FVector::ZeroVector;
	const UArenaWorldZoneSubsystem* const Zones = GetPawn() && PlayerCameraManager ? GetWorld()->GetSubsystem<UArenaWorldZoneSubsystem>() : nullptr;
	if (const AArenaPhysicsVolume* const Around = Zones ? Zones->GetPhysicsVolumeAt(PlayerCameraManager->GetCameraLocation()) : nullptr)
	{
		Goal += Around->ViewFlash.X;
		GoalFog = Around->ViewFog;
	}
	const auto Toward = [Step](double Value, double To) { return To > Value ? FMath::Min(Value + Step, To) : FMath::Max(Value - Step, To); };
	FlashScale = float(Toward(FlashScale, Goal));
	FlashFog = FVector(Toward(FlashFog.X, GoalFog.X), Toward(FlashFog.Y, GoalFog.Y), Toward(FlashFog.Z, GoalFog.Z));
}

FLinearColor AArenaPlayerController::GetFlash() const
{
	// Measured with twelve pairs of them: picture x Scale + Fog x (1 - Scale), each colour of Fog up to 1. With a Scale of 1 and more nothing is
	// seen at all, whatever Fog is.
	return FlashScale >= 1.f ? FLinearColor(0.f, 0.f, 0.f, 0.f)
		: FLinearColor(FMath::Clamp(float(FlashFog.X), 0.f, 1.f), FMath::Clamp(float(FlashFog.Y), 0.f, 1.f), FMath::Clamp(float(FlashFog.Z), 0.f, 1.f), 1.f - FMath::Max(FlashScale, 0.f));
}

void AArenaPlayerController::SetPauseMenuOpen(bool bOpen)
{
	if (bOpen == bPauseMenuOpen)
	{
		return;
	}
	bPauseMenuOpen = bOpen;
	// UnrealPlayer.ShowMidGameMenu, UT2K4PlayerLoginMenu.Closed: the game stands while its menu is open, if it may (a server judges that)
	if (FUE2NetPlay* const Play = FUE2NetPlay::Get(); Play && ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		if (!ArenaNet::IsPlayingDemo() && (bOpen || IsPaused()))
		{
			Play->SetPause(bOpen);
		}
	}
	else if (AArenaGameMode* const Mode = GetWorld()->GetAuthGameMode<AArenaGameMode>(); Mode && bOpen != IsPaused())
	{
		Mode->PauseGame(*this, bOpen);
	}
	bPauseSettingsOpen = false;
	PauseSettingsSelection = 0;

	if (bOpen)
	{
		PauseMenuSelection = 0;
		// Freeze our pawn: release held buttons so it does not keep firing / jumping
		if (AArenaCharacter* Char = GetArenaCharacter())
		{
			if (Char->IsAlive())
			{
				Char->ReleaseFire(0);
				Char->ReleaseFire(1);
			}
			Char->StopJumping();
		}
		bShowMouseCursor = true;
		bEnableClickEvents = true;
		FInputModeGameAndUI Mode;
		Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		Mode.SetHideCursorDuringCapture(false);
		SetInputMode(Mode);
		ArenaAssets::PlaySound2D(this, TEXT("S_MenuSelect"));
	}
	else
	{
		bShowMouseCursor = false;
		bEnableClickEvents = false;
		SetInputMode(FInputModeGameOnly());
	}
}

void AArenaPlayerController::OpenPauseSettings(bool bOpen)
{
	if (!bPauseMenuOpen)
	{
		return;
	}
	bPauseSettingsOpen = bOpen;
	if (bOpen)
	{
		PauseSettingsSelection = 0;
	}
	else
	{
		PauseMenuSelection = ArenaSinglePlayer::IsCampaignMatch(GetWorld()) ? 0 : 1; // back on Settings
		UArenaUserSettings::Get()->Save();
	}
}

void AArenaPlayerController::SetPauseMenuSelection(int32 Index)
{
	if (bPauseMenuOpen && !bPauseSettingsOpen && GetPauseMenuItems().IsValidIndex(Index) && Index != PauseMenuSelection)
	{
		PauseMenuSelection = Index;
		ArenaAssets::PlaySound2D(this, TEXT("S_MenuMove"), 0.6f);
	}
}

void AArenaPlayerController::ClickPauseItem(int32 Index)
{
	if (bPauseMenuOpen && !bPauseSettingsOpen && GetPauseMenuItems().IsValidIndex(Index))
	{
		PauseMenuSelection = Index;
		ActivatePauseItem(Index);
	}
}

void AArenaPlayerController::SetPauseSettingsSelection(int32 Row)
{
	if (IsPauseSettingsOpen() && GetPauseSettingsRows().IsValidIndex(Row) && Row != PauseSettingsSelection)
	{
		PauseSettingsSelection = Row;
		ArenaAssets::PlaySound2D(this, TEXT("S_MenuMove"), 0.6f);
	}
}

void AArenaPlayerController::ClickPauseSetting(int32 Row, int32 Dir)
{
	if (!IsPauseSettingsOpen() || !GetPauseSettingsRows().IsValidIndex(Row))
	{
		return;
	}
	PauseSettingsSelection = Row;
	ChangePauseSetting(Row, Dir);
}

void AArenaPlayerController::ChangePauseSetting(int32 Row, int32 Dir)
{
	const TArray<FName>& Rows = GetPauseSettingsRows();
	if (!IsPauseSettingsOpen() || !Rows.IsValidIndex(Row))
	{
		return;
	}
	if (Rows[Row] == FName(TEXT("Back")))
	{
		ArenaAssets::PlaySound2D(this, TEXT("S_MenuSelect"));
		OpenPauseSettings(false);
		return;
	}
	if (UArenaUserSettings::Get()->ChangeSetting(Rows[Row], Dir))
	{
		ArenaAssets::PlaySound2D(this, TEXT("S_MenuMove"), 0.6f, Dir >= 0 ? 1.08f : 0.94f);
	}
}

void AArenaPlayerController::OnMenuUp()
{
	if (!bPauseMenuOpen)
	{
		return;
	}
	if (bPauseSettingsOpen)
	{
		const int32 Num = GetPauseSettingsRows().Num();
		PauseSettingsSelection = (PauseSettingsSelection + Num - 1) % Num;
	}
	else
	{
		const int32 Num = GetPauseMenuItems().Num();
		PauseMenuSelection = (PauseMenuSelection + Num - 1) % Num;
	}
	ArenaAssets::PlaySound2D(this, TEXT("S_MenuMove"), 0.6f);
}

void AArenaPlayerController::OnMenuDown()
{
	if (!bPauseMenuOpen)
	{
		return;
	}
	if (bPauseSettingsOpen)
	{
		const int32 Num = GetPauseSettingsRows().Num();
		PauseSettingsSelection = (PauseSettingsSelection + 1) % Num;
	}
	else
	{
		const int32 Num = GetPauseMenuItems().Num();
		PauseMenuSelection = (PauseMenuSelection + 1) % Num;
	}
	ArenaAssets::PlaySound2D(this, TEXT("S_MenuMove"), 0.6f);
}

void AArenaPlayerController::OnMenuLeft()
{
	if (IsPauseSettingsOpen() && GetPauseSettingsRows()[PauseSettingsSelection] != FName(TEXT("Back")))
	{
		ChangePauseSetting(PauseSettingsSelection, -1);
	}
}

void AArenaPlayerController::OnMenuRight()
{
	if (IsPauseSettingsOpen() && GetPauseSettingsRows()[PauseSettingsSelection] != FName(TEXT("Back")))
	{
		ChangePauseSetting(PauseSettingsSelection, +1);
	}
}

void AArenaPlayerController::OnMenuAccept()
{
	if (!bPauseMenuOpen)
	{
		return;
	}
	if (bPauseSettingsOpen)
	{
		ChangePauseSetting(PauseSettingsSelection, +1);
		return;
	}
	ActivatePauseItem(PauseMenuSelection);
}

void AArenaPlayerController::OnSensitivityDown()
{
	AdjustSensitivityHotkey(-1);
}

void AArenaPlayerController::OnSensitivityUp()
{
	AdjustSensitivityHotkey(+1);
}

void AArenaPlayerController::AdjustSensitivityHotkey(int32 Dir)
{
	UArenaUserSettings* S = UArenaUserSettings::Get();
	S->ChangeSetting(FName(TEXT("Sensitivity")), Dir);

	// Replace any previous sensitivity readout instead of stacking them
	const FString Prefix = TEXT("Mouse sensitivity");
	CenterMessages.RemoveAll([&Prefix](const FArenaCenterMessage& M) { return M.Text.StartsWith(Prefix); });
	AddNotice(FString::Printf(TEXT("%s %.2f"), *Prefix, S->MouseSensitivity), FLinearColor(0.6f, 0.85f, 1.f), 1.2f);
	ArenaAssets::PlaySound2D(this, TEXT("S_MenuMove"), 0.5f, Dir >= 0 ? 1.08f : 0.94f);
}

void AArenaPlayerController::ActivatePauseItem(int32 Index)
{
	ArenaAssets::PlaySound2D(this, TEXT("S_MenuSelect"));
	AArenaGameMode* GM = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	const bool bCampaign = ArenaSinglePlayer::IsCampaignMatch(GetWorld());
	if (bCampaign)
	{
		// The three campaign entries are Settings, Forfeit and the existing Exit Game action.
		static constexpr int32 CampaignActions[] = { 1, 3, 4 };
		if (Index < 0 || Index >= UE_ARRAY_COUNT(CampaignActions))
		{
			return;
		}
		Index = CampaignActions[Index];
	}

	switch (Index)
	{
	case 0: // Resume
		SetPauseMenuOpen(false);
		break;

	case 1: // Settings sub-page
		OpenPauseSettings(true);
		break;

	case 2: // Restart match
		if (GetWorld()->URL.HasOption(TEXT("UE2Net")))
		{
			break; // a UT2004 server's match: not ours to restart (the menu shows Map Voting there instead)
		}
		SetPauseMenuOpen(false);
		if (GM)
		{
			GM->RestartMatch();
		}
		else
		{
			ConsoleCommand(TEXT("disconnect"));
		}
		break;

	case 3: // Leave to main menu
		SetPauseMenuOpen(false);
		if (GM)
		{
			GM->ReturnToMenu();
		}
		else
		{
			ClientTravel(TEXT("/Game/Maps/MainMenu"), TRAVEL_Absolute);
		}
		break;

	case 4: // Quit
		if (!bCampaign || ArenaSinglePlayer::SavePendingMatchBeforeExit())
		{
			UKismetSystemLibrary::QuitGame(this, this, EQuitPreference::Quit, false);
		}
		else
		{
			SetPauseMenuOpen(false);
			AddNotice(TEXT("Could not save your tournament profile."), FLinearColor::Red, 4.f);
		}
		break;

	default:
		break;
	}
}

// ---- chat (ArenaChat.h) ----

void AArenaPlayerController::Say(const FString& Msg)
{
	ArenaChat::Send(this, Msg, false);
}

bool AArenaPlayerController::RunAdmin(const FString& Word, const FString& Line)
{
	const bool bLogin = Word.Equals(TEXT("AdminLogin"), ESearchCase::IgnoreCase), bLogout = Word.Equals(TEXT("AdminLogout"), ESearchCase::IgnoreCase);
	if (!bLogin && !bLogout && !Word.Equals(TEXT("Admin"), ESearchCase::IgnoreCase))
	{
		return false;
	}
	if (const ULocalPlayer* const Local = bLogin ? GetLocalPlayer() : nullptr; Local && Local->ViewportClient && Local->ViewportClient->ViewportConsole)
	{
		// (a password does not belong into the list of old commands, which the engine also writes to a file)
		UConsole* const Console = Local->ViewportClient->ViewportConsole;
		if (Console->HistoryBuffer.RemoveAll([](const FString& Old) { return Old.TrimStart().StartsWith(TEXT("AdminLogin"), ESearchCase::IgnoreCase); }))
		{
			Console->SaveConfig();
		}
	}
	if (FUE2NetPlay* const Play = FUE2NetPlay::Get(); Play && ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		Play->Admin(bLogin ? TEXT("ServerAdminLogin") : bLogout ? TEXT("AdminLogout") : TEXT("Admin"), Line);
	}
	else if (PlayerState && ArenaHost::IsUE2Hosting())
	{
		bLogin ? ArenaAdmin::Login(*PlayerState, Line) : bLogout ? ArenaAdmin::Logout(*PlayerState) : ArenaAdmin::Command(*PlayerState, Line);
	}
	return true;
}

FString AArenaPlayerController::ConsoleCommand(const FString& Command, bool bWriteToLog)
{
	const FString Line = Command.TrimStartAndEnd();
	FString Word, Rest;
	if (!Line.Split(TEXT(" "), &Word, &Rest))
	{
		Word = Line;
	}
	const bool bRecord = Word.Equals(TEXT("DemoRec"), ESearchCase::IgnoreCase);
	if (bRecord || Word.Equals(TEXT("StopDemo"), ESearchCase::IgnoreCase) || Word.Equals(TEXT("DemoStop"), ESearchCase::IgnoreCase))
	{
		FString Text;
		bRecord ? ArenaNet::RecordDemo(GetWorld(), Rest, Text) : ArenaNet::StopDemo(Text);
		TellPlayer(Text);
		return Text;
	}
	if (Word.Equals(TEXT("DemoPlay"), ESearchCase::IgnoreCase))
	{
		DemoPlay(Rest);
		return FString();
	}
	// ONSHUDOnslaught.LinkDesigner, CopyLinkSetup
	const AArenaGameState* const Match = GetWorld()->GetGameState<AArenaGameState>();
	if (Match && Match->ModeId == TEXT("ONS") && Word.Equals(TEXT("LinkDesigner"), ESearchCase::IgnoreCase))
	{
		if (FUE2NetScriptHUD* const Theirs = FUE2NetScriptHUD::Get())
		{
			Theirs->AskInfo(TEXT("RequestLinkDesigner"));
		}
		else
		{
			ArenaMidGameMenu::OpenLinkDesigner(this);
		}
		return FString();
	}
	if (Match && Match->ModeId == TEXT("ONS") && Word.Equals(TEXT("CopyLinkSetup"), ESearchCase::IgnoreCase))
	{
		ArenaLinkDesign::CopySetup(*this);
		return FString();
	}
	if (FUE2NetPlay* const Play = FUE2NetPlay::Get(); Play && ArenaUE2World::IsUE2NetWorld(GetWorld()) && ArenaScriptHost::TakesCommand(Word))
	{
		Play->Admin(TEXT("Admin"), Line); // (before the engine, which has a "god" and a "slomo" of its own)
		return FString();
	}
	return Super::ConsoleCommand(Command, bWriteToLog);
}

void AArenaPlayerController::DemoPlay(const FString& Name)
{
	if (!ArenaNet::PlayDemo(Name.TrimStartAndEnd()))
	{
		ClientMessage(FString::Printf(TEXT("There is no demo %s"), *Name));
	}
}

void AArenaPlayerController::AdminLogin(const FString& NameAndPassword)
{
	RunAdmin(TEXT("AdminLogin"), NameAndPassword);
}

void AArenaPlayerController::AdminLogout()
{
	RunAdmin(TEXT("AdminLogout"), FString());
}

void AArenaPlayerController::Admin(const FString& Command)
{
	RunAdmin(TEXT("Admin"), Command);
}

void AArenaPlayerController::TeamSay(const FString& Msg)
{
	ArenaChat::Send(this, Msg, true);
}

void AArenaPlayerController::Talk()
{
	if (!bPauseMenuOpen && !ArenaChat::IsTyping())
	{
		ArenaChat::OpenTyping(this, false);
	}
}

void AArenaPlayerController::TeamTalk()
{
	if (!bPauseMenuOpen && !ArenaChat::IsTyping())
	{
		ArenaChat::OpenTyping(this, true);
	}
}

bool AArenaPlayerController::RunVoiceCommand(const FString& Command)
{
	static const TCHAR* const Verbs[] = { TEXT("Speak"), TEXT("SpeakLast"), TEXT("SpeakDefault"), TEXT("Join"), TEXT("Leave"), TEXT("SetChatPassword"),
		TEXT("EnableVoiceChat"), TEXT("DisableVoiceChat") };
	FString Verb, Rest;
	if (!Command.TrimStartAndEnd().Split(TEXT(" "), &Verb, &Rest))
	{
		Verb = Command.TrimStartAndEnd();
	}
#if !UE_BUILD_SHIPPING
	if (Verb.Equals(TEXT("VoiceTalk"), ESearchCase::IgnoreCase))
	{
		// (for tests: the key, down with 1 and up with 0; only from this computer's console)
		if (Rest == TEXT("1"))
		{
			StartVoice(nullptr);
		}
		else
		{
			StopVoice();
		}
		return true;
	}
	if (Verb.Equals(TEXT("TestRestrict"), ESearchCase::IgnoreCase))
	{
		// (for tests: a player's row in the menu: name, and what is not wanted of them, as bits of ArenaChatBans)
		FString Name, Bits;
		if (const AGameStateBase* const GS = GetWorld()->GetGameState(); GS && Rest.Split(TEXT(" "), &Name, &Bits))
		{
			for (const APlayerState* const PS : GS->PlayerArray)
			{
				if (PS && PS->GetPlayerName().Equals(Name, ESearchCase::IgnoreCase) && ArenaChatBans::CanChoose(PS))
				{
					for (uint8 Bit = 1; Bit <= ArenaChatBans::Banned; Bit <<= 1)
					{
						ArenaChatBans::Set(PS, Bit, (FCString::Atoi(*Bits) & Bit) != 0);
					}
				}
			}
		}
		return true;
	}
#endif
	if (!Algo::AnyOf(Verbs, [&Verb](const TCHAR* Its) { return Verb.Equals(Its, ESearchCase::IgnoreCase); }))
	{
		return false;
	}
	if (FUE2NetScriptHUD* const Joined = FUE2NetScriptHUD::Get())
	{
		return Joined->VoiceCommand(Command);
	}
	FUE2ServerVoice* const Hosted = FUE2ServerVoice::Get();
	return Hosted && Hosted->HostCommand(Command);
}

void AArenaPlayerController::StartVoice(const TCHAR* Channel)
{
	if (++VoiceKeys == 1)
	{
		bVoiceBack = false;
	}
	ArenaVoice::SetTalking(true);
	if (Channel)
	{
		// (in UT2004 the key of the channel that is spoken on turns that off; whoever holds it wants to be heard there)
		const FUE2NetScriptHUD* const Joined = FUE2NetScriptHUD::Get();
		const FUE2ServerVoice* const Hosted = FUE2ServerVoice::Get();
		const FString On = Joined ? Joined->GetVoiceChannel() : Hosted ? Hosted->GetHostChannel() : FString();
		if (!On.Equals(Channel, ESearchCase::IgnoreCase))
		{
			bVoiceBack = RunVoiceCommand(FString(TEXT("Speak ")) + Channel);
		}
	}
}

void AArenaPlayerController::StopVoice()
{
	if (VoiceKeys <= 0)
	{
		return;
	}
	ArenaVoice::SetTalking(false);
	if (--VoiceKeys == 0 && bVoiceBack)
	{
		bVoiceBack = false;
		RunVoiceCommand(TEXT("SpeakLast"));
	}
}

bool AArenaPlayerController::ProcessConsoleExec(const TCHAR* Cmd, FOutputDevice& Ar, UObject* Executor)
{
	if (Super::ProcessConsoleExec(Cmd, Ar, Executor))
	{
		return true;
	}
	// on a UT2004 server: an exec function of the server mod's own classes (UTComp: "mymenu" opens its menu)
	FUE2NetScriptHUD* S = FUE2NetScriptHUD::Get();
	return Cmd && (RunVoiceCommand(Cmd) || (S && S->ConsoleExec(Cmd, true)));
}
