#include "ArenaScriptPlayer.h"

#if OPENUT2K4_USCRIPT_ENABLED

#include "ArenaChat.h"
#include "ArenaPlaceView.h"
#include "ArenaSPData.h"
#include "ArenaUE2World.h"
#include "ArenaUserSettings.h"
#include "ArenaWeaponPrefs.h"
#include "Net/UE2NetLog.h"
#include "UScript/UScriptBridge.h"
#include "UScript/UScriptCanvas.h"
#include "UScript/UScriptRuntime.h"
#include "UScript/UScriptWorld.h"
#include "Engine/Engine.h"

void FArenaScriptPlayer::SetObj(FUSObject* O, const TCHAR* Name, FUSObject* V)
{
	if (FUSProperty* P = O ? O->FindProperty(FName(Name)) : nullptr; P && (P->Type == EUSType::Object || P->Type == EUSType::Class) && O->Data)
	{
		*reinterpret_cast<FUSObject**>(O->Data + P->Offset) = V;
	}
}

FUSObject* FArenaScriptPlayer::GetObj(const FUSObject* O, const TCHAR* Name)
{
	const FUSProperty* P = O ? O->FindProperty(FName(Name)) : nullptr;
	return P && (P->Type == EUSType::Object || P->Type == EUSType::Class) && O->Data ? *reinterpret_cast<FUSObject**>(O->Data + P->Offset) : nullptr;
}

bool FArenaScriptPlayer::CallWith(FUSObject* Obj, const TCHAR* Name, TFunctionRef<void(FUSParms&)> Fill)
{
	FUSFunction* F = Obj ? USVM::FindFunction(Obj, FName(Name)) : nullptr;
	if (!F)
	{
		return false;
	}
	FUSParms P(F);
	Fill(P);
	P.Call(Obj);
	return true;
}

// ---- weapons ----

FUSObject* FArenaScriptPlayer::FireModeOf(FUSObject* W, int32 Fm)
{
	FUSProperty* P = W ? W->FindProperty(TEXT("FireMode")) : nullptr;
	if (!P || P->Type != EUSType::Object || Fm >= P->ArrayDim)
	{
		return nullptr;
	}
	FUSObject* F = *reinterpret_cast<FUSObject**>(W->Data + P->Offset + Fm * P->ElementSize);
	return F && F->Data ? F : nullptr;
}

void FArenaScriptPlayer::InitWeaponFires(FUSObject* Weapon)
{
	FUSProperty* Classes = Weapon->FindProperty(TEXT("FireModeClass"));
	FUSProperty* ModeProp = Weapon->FindProperty(TEXT("FireMode"));
	if (!Weapon->World || !Classes || !ModeProp || Classes->Type != EUSType::Class || ModeProp->Type != EUSType::Object)
	{
		return;
	}
	for (int32 i = 0; i < FMath::Min(Classes->ArrayDim, ModeProp->ArrayDim); ++i)
	{
		FUSObject* C = *reinterpret_cast<FUSObject**>(Weapon->Data + Classes->Offset + i * Classes->ElementSize);
		FUSObject*& FireObj = *reinterpret_cast<FUSObject**>(Weapon->Data + ModeProp->Offset + i * ModeProp->ElementSize);
		if (FireObj || !C || !(C->Flags & USF_Field))
		{
			continue;
		}
		FireObj = Weapon->World->ConstructObject(static_cast<FUSClass*>(C), Weapon, NAME_None);
		if (!FireObj)
		{
			continue;
		}
		FireObj->InitExecution();
		SetObj(FireObj, TEXT("Weapon"), Weapon);
		SetObj(FireObj, TEXT("Owner"), Weapon);
		SetObj(FireObj, TEXT("Instigator"), GetObj(Weapon, TEXT("Instigator")));
		SetObj(FireObj, TEXT("Level"), Level);
		if (FUSProperty* TM = FireObj->FindProperty(TEXT("ThisModeNum")))
		{
			FireObj->Data[TM->Offset] = uint8(i);
		}
		for (const TCHAR* E : { TEXT("PreBeginPlay"), TEXT("BeginPlay"), TEXT("PostBeginPlay") }) // (Weapon.PostBeginPlay: a grenade launcher works out its limits)
		{
			if (FUSFunction* F = USVM::FindFunction(FireObj, E))
			{
				FUSParms(F).Call(FireObj);
			}
		}
		// InitWeaponFires also gives the weapon its ammo classes (Weapon.AmmoClass[i] = FireMode[i].AmmoClass)
		FUSProperty* WAmmo = Weapon->FindProperty(TEXT("AmmoClass"));
		FUSObject* FireAmmo = GetObj(FireObj, TEXT("AmmoClass"));
		if (WAmmo && WAmmo->Type == EUSType::Class && i < WAmmo->ArrayDim && FireAmmo)
		{
			FUSObject*& Slot = *reinterpret_cast<FUSObject**>(Weapon->Data + WAmmo->Offset + i * WAmmo->ElementSize);
			Slot = Slot ? Slot : FireAmmo;
		}
	}
}

// ---- the viewport ----

FUSObject* FArenaScriptPlayer::MakeViewport(FUSWorld& World, FUSObject* EntryLevel)
{
	FUSRuntime& RT = FUSRuntime::Get();
	CanvasObj = World.ConstructObject(RT.FindClass(TEXT("Engine.Canvas")), nullptr, FName(TEXT("Canvas0")));
	// The viewport belongs to the client that also owns the interaction master.
	FUSObject* const Client = World.ConstructObject(RT.FindClass(TEXT("Engine.Client")), nullptr, TEXT("Client0"));
	FUSObject* const Engine = World.ConstructObject(RT.FindClass(TEXT("Engine.GameEngine")), nullptr, TEXT("GameEngine0"));
	if (Engine)
	{
		SetObj(Engine, TEXT("Client"), Client);
		SetObj(Engine, TEXT("GLevel"), USProps().XLevel.Get<FUSObject*>(Level));
		SetObj(Engine, TEXT("GEntry"), EntryLevel);
		if (FUSProperty* Sound = Engine->FindProperty(TEXT("UseSound")); Sound && Sound->Type == EUSType::Bool)
		{
			*reinterpret_cast<uint32*>(Engine->Data + Sound->Offset) = GEngine && GEngine->UseSound();
		}
	}
	// a Viewport, as the local player's is (Pawn.IsLocallyControlled: Viewport(PlayerController(Controller).Player) != None)
	FUSClass* PlayerClass = RT.FindClass(TEXT("Engine.Viewport"));
	PlayerClass = PlayerClass ? PlayerClass : RT.FindClass(TEXT("Engine.Player"));
	PlayerObj = PlayerClass ? World.ConstructObject(PlayerClass, Client, FName(TEXT("Viewport0"))) : nullptr;
	World.BindLocalViewport(PlayerObj, CanvasObj);
	if (FUSClass* IMClass = RT.FindClass(TEXT("Engine.InteractionMaster")); IMClass && PlayerObj)
	{
		InteractionMaster = World.ConstructObject(IMClass, nullptr, FName(TEXT("InteractionMaster0")));
		SetObj(InteractionMaster, TEXT("Client"), Client);
		SetObj(PlayerObj, TEXT("InteractionMaster"), InteractionMaster);
	}
	InitCanvasFonts();
	return Engine;
}

void FArenaScriptPlayer::InitCanvasFonts()
{
	// UCanvas::Init: TinyFont / SmallFont / MedFont from the localized names; Font starts as the small font
	for (const TCHAR* Key : { TEXT("TinyFont"), TEXT("SmallFont"), TEXT("MedFont") })
	{
		FString Name;
		const FString NameKey = FString(Key) + TEXT("Name");
		if (FUSProperty* NP = CanvasObj ? CanvasObj->FindProperty(FName(*NameKey)) : nullptr)
		{
			Name = *reinterpret_cast<FString*>(CanvasObj->Data + NP->Offset);
		}
		if (!Name.IsEmpty())
		{
			SetObj(CanvasObj, Key, FUSRuntime::Get().FindObject(Name));
		}
	}
	if (!GetObj(CanvasObj, TEXT("SmallFont")))
	{
		SetObj(CanvasObj, TEXT("SmallFont"), FUSRuntime::Get().FindObject(TEXT("UT2003Fonts.FontEurostile9")));
	}
}

void FArenaScriptPlayer::EnsureConsole()
{
	// Mods can replace the console. The viewport, master and interaction arrays
	// own their live references, so a detached console can be collected.
	if (!PlayerObj || !InteractionMaster || GetObj(PlayerObj, TEXT("Console")))
	{
		return;
	}
	FUSRuntime& RT = FUSRuntime::Get();
	FUSClass* Base = RT.FindClass(TEXT("Engine.Console"));
	FUSFunction* Add = USVM::FindFunction(InteractionMaster, TEXT("AddInteraction"));
	if (!Base || !Add)
	{
		return;
	}
	TArray<FString> Values;
	FString ClassName = RT.GetConfigValue(TEXT("Engine.Engine"), TEXT("Console"), Values) && Values.Num() ? Values[0] : FString();
	FUSClass* C = ClassName.IsEmpty() ? nullptr : RT.FindClass(ClassName);
	if (!C || !C->IsChildOf(Base))
	{
		C = RT.FindClass(TEXT("XInterface.ExtendedConsole"));
		C = C && C->IsChildOf(Base) ? C : Base;
	}
	FUSParms Parms(Add);
	Parms.Str(C->GetPathName()).Object(nullptr);
	Parms.Call(InteractionMaster);
	FUSObject* ConsoleObj = Parms.ReturnObject();
	if (!ConsoleObj)
	{
		UE_LOG(LogUE2Net, Warning, TEXT("ArenaScriptPlayer: no console (%s)"), *C->GetPathName());
		return;
	}
	SetObj(ConsoleObj, TEXT("ViewportOwner"), PlayerObj);
	SetObj(PlayerObj, TEXT("Console"), ConsoleObj);
	SetObj(InteractionMaster, TEXT("Console"), ConsoleObj);
	USActors::CallEvent(ConsoleObj, TEXT("ViewportInitialized"));
	UE_LOG(LogUE2Net, Log, TEXT("ArenaScriptPlayer: console %s"), *C->GetPathName());
}

void FArenaScriptPlayer::ProcessInteractions(const TCHAR* Event, FUSObject* CanvasArg, float DeltaSeconds, bool bGlobal)
{
	FUSObject* Owner = bGlobal ? InteractionMaster : PlayerObj;
	FUSProperty* Local = Owner ? Owner->FindProperty(bGlobal ? TEXT("GlobalInteractions") : TEXT("LocalInteractions")) : nullptr;
	FUSFunction* F = InteractionMaster ? USVM::FindFunction(InteractionMaster, FName(Event)) : nullptr;
	if (!Local || Local->Type != EUSType::Array || !F || reinterpret_cast<FUSScriptArray*>(Owner->Data + Local->Offset)->Num == 0 || F->Parms.Num() < 2)
	{
		return;
	}
	FUSParms Parms(F);
	Local->CopyComplete(Parms.ParmAddr(0), Owner->Data + Local->Offset);
	if (CanvasArg)
	{
		*reinterpret_cast<FUSObject**>(Parms.ParmAddr(1)) = CanvasArg;
	}
	else
	{
		*reinterpret_cast<float*>(Parms.ParmAddr(1)) = DeltaSeconds;
	}
	Parms.Call(InteractionMaster);
}

// ---- its speech menu ----

void FArenaScriptPlayer::ToggleSpeechMenu()
{
	FUSObject* const Console = GetObj(PlayerObj, TEXT("Console"));
	FUSObject* const PC = GetObj(PlayerObj, TEXT("Actor"));
	FUSObject* const PRI = GetObj(PC, TEXT("PlayerReplicationInfo"));
	if (!Console || !PRI || ArenaChat::IsTyping())
	{
		return;
	}
	GiveVoice(PRI);
	FUSObject* const Pawn = GetObj(PC, TEXT("Pawn"));
	FUSObject* const Driver = GetObj(Pawn, TEXT("Driver"));
	GiveTaunts(Driver ? Driver : Pawn, PRI);
	CallWith(Console, TEXT("SpeechMenuToggle"), [](FUSParms&) {});
}

bool FArenaScriptPlayer::IsSpeechMenuOpen() const
{
	const FUSObject* const Console = GetObj(PlayerObj, TEXT("Console"));
	return Console && Console->StateFrame && Console->StateFrame->StateNode && Console->StateFrame->StateNode->Name == TEXT("SpeechMenuVisible");
}

bool FArenaScriptPlayer::SpeechMenuKey(uint8 Key, bool bPressed)
{
	FUSObject* const Console = IsSpeechMenuOpen() ? GetObj(PlayerObj, TEXT("Console")) : nullptr;
	FUSFunction* const F = Console ? USVM::FindFunction(Console, TEXT("KeyEvent")) : nullptr;
	if (!F)
	{
		return false;
	}
	FUSParms P(F);
	P.Byte(Key).Byte(bPressed ? 1 : 3).Float(0.f);
	P.Call(Console);
	return P.ReturnBool();
}

void FArenaScriptPlayer::DrawSpeechMenu(UCanvas* Canvas, APlayerController* Native)
{
	if (Canvas && CanvasObj && IsSpeechMenuOpen())
	{
		Backend.Begin(CanvasObj, Canvas, Native, true);
		CallWith(GetObj(PlayerObj, TEXT("Console")), TEXT("PostRender"), [this](FUSParms& P) { P.Object(CanvasObj); });
		Backend.End();
	}
}

void FArenaScriptPlayer::GiveVoice(FUSObject* PRI)
{
	FUSObject** const Voice = PRI && PRI->Data ? PropPtr<FUSObject*>(PRI, TEXT("VoiceType")) : nullptr;
	if (!Voice || *Voice)
	{
		return;
	}
	const FUSProperty* const Rec = PRI->FindProperty(TEXT("Rec"));
	const FUSStruct* const Record = Rec && Rec->Type == EUSType::Struct ? Rec->Struct : nullptr;
	const auto Member = [&](const TCHAR* Name) -> const uint8*
	{
		const FUSProperty* P = Record ? Record->FindPropertyByName(Name) : nullptr;
		return P ? PRI->Data + Rec->Offset + P->Offset : nullptr;
	};
	const auto Text = [](const uint8* At) { return At ? *reinterpret_cast<const FString*>(At) : FString(); };
	if (Text(Member(TEXT("DefaultName"))).IsEmpty())
	{
		USActors::CallEvent(PRI, TEXT("UpdateCharacter"));
	}
	const FString* const Own = PropPtr<FString>(PRI, TEXT("VoiceTypeName"));
	const FString Names[] = { Own ? *Own : FString(), Text(Member(TEXT("VoiceClassName"))) };
	FUSRuntime& RT = FUSRuntime::Get();
	for (const FString& Name : Names)
	{
		*Voice = *Voice || Name.IsEmpty() ? *Voice : RT.FindClass(Name);
	}
	if (!*Voice)
	{
		// (SpeciesType.GetVoiceType)
		const uint8* const At = Member(TEXT("Species"));
		FUSObject* const Species = At ? *reinterpret_cast<FUSObject* const*>(At) : nullptr;
		const FUSObject* const Default = Species && (Species->Flags & USF_Field) ? static_cast<FUSClass*>(Species)->GetDefaultObject() : nullptr;
		const bool bFemale = Text(Member(TEXT("Sex"))).Equals(TEXT("Female"), ESearchCase::IgnoreCase);
		const FString Its = Default ? USValues::Read<FString>(Default, bFemale ? TEXT("FemaleVoice") : TEXT("MaleVoice")) : FString();
		*Voice = Its.IsEmpty() ? nullptr : RT.FindClass(Its);
	}
}

void FArenaScriptPlayer::GiveTaunts(FUSObject* Pawn, FUSObject* PRI)
{
	FUSProperty* const Taunts = Pawn && Pawn->Data ? Pawn->FindProperty(TEXT("TauntAnims")) : nullptr;
	FUSScriptArray* const Own = Taunts && Taunts->Type == EUSType::Array && Taunts->Inner && Taunts->Inner->ElementSize == int32(sizeof(FName))
		? reinterpret_cast<FUSScriptArray*>(Pawn->Data + Taunts->Offset) : nullptr;
	if (!Own || Own->Num > 0)
	{
		return;
	}
	FUSProperty* const Names = Pawn->FindProperty(TEXT("TauntAnimNames"));
	const FString Character = USValues::Read<FString>(PRI, TEXT("CharacterName"));
	const ArenaSP::FPlayerRecord* const Record = ArenaSP::FindPlayer(Character.IsEmpty() ? FString(TEXT("Jakob")) : Character);
	FUSClass* Species = Record && !Record->Species.IsEmpty() ? FUSRuntime::Get().FindClass(Record->Species) : nullptr;
	Species = Species ? Species : FUSRuntime::Get().FindClass(TEXT("XGame.SpeciesType"));
	const FUSObject* const Default = Species && Species->EnsureLoaded() ? Species->GetDefaultObject() : nullptr;
	constexpr int32 Most = 16;
	if (!Default)
	{
		return;
	}
	Own->Data = static_cast<uint8*>(FMemory::Realloc(Own->Data, Most * sizeof(FName), 16)); // (as the VM does: execLet)
	Own->Max = Most;
	for (int32 i = 0; i < Most; ++i)
	{
		const FName Taunt = USValues::ReadAt<FName>(Default, TEXT("TauntAnims"), i, NAME_None);
		if (Taunt.IsNone())
		{
			continue;
		}
		new (Own->Data + Own->Num * sizeof(FName)) FName(Taunt);
		if (Names && Names->Type == EUSType::Str && Own->Num < Names->ArrayDim)
		{
			reinterpret_cast<FString*>(Pawn->Data + Names->Offset)[Own->Num] = USValues::ReadAt<FString>(Default, TEXT("TauntAnimNames"), i);
		}
		++Own->Num;
	}
}

// ---- the HUD ----

void FArenaScriptPlayer::SetClock(FUSObject* LevelInfo)
{
	const FDateTime Now = FDateTime::Now();
	const TPair<const TCHAR*, int32> Clock[] = { { TEXT("Year"), Now.GetYear() }, { TEXT("Month"), Now.GetMonth() }, { TEXT("Day"), Now.GetDay() },
		{ TEXT("DayOfWeek"), int32(Now.GetDayOfWeek() == EDayOfWeek::Sunday ? 0 : int32(Now.GetDayOfWeek()) + 1) }, { TEXT("Hour"), Now.GetHour() },
		{ TEXT("Minute"), Now.GetMinute() }, { TEXT("Second"), Now.GetSecond() }, { TEXT("Millisecond"), Now.GetMillisecond() } };
	for (const TPair<const TCHAR*, int32>& KV : Clock)
	{
		USValues::Put<int32>(LevelInfo, KV.Key, KV.Value);
	}
}

void FArenaScriptPlayer::TakeSettings(FUSObject* ScriptHud)
{
	const float HudScale = UArenaUserSettings::Get()->HudScale;
	const uint32 Revision = ArenaWeaponPrefs::GetRevision();
	if (SettingsHud == ScriptHud && SettingsScale == HudScale && SettingsRevision == Revision)
	{
		return;
	}
	const auto TakeOver = [](FUSObject* O, std::initializer_list<const TCHAR*> Names)
	{
		const FUSObject* Default = O->Class->GetDefaultObject();
		for (const TCHAR* Name : Names)
		{
			if (FUSProperty* P = O->FindProperty(FName(Name)))
			{
				P->CopyComplete(O->Data + P->Offset, Default->Data + P->Offset);
			}
		}
	};
	if (SettingsHud != ScriptHud || SettingsScale != HudScale)
	{
		USValues::Put(ScriptHud, TEXT("HudScale"), HudScale);
	}
	if (SettingsHud == ScriptHud && SettingsRevision != Revision)
	{
		TakeOver(ScriptHud, { TEXT("bCrosshairShow"), TEXT("bUseCustomWeaponCrosshairs"), TEXT("CrosshairStyle"), TEXT("CrosshairScale"), TEXT("CrosshairColor") });
		const FUSClass* WeaponClass = FUSRuntime::Get().FindClass(TEXT("Engine.Weapon"));
		for (FUSObject* W : ScriptHud->World->GetObjects())
		{
			if (W && W->Data && !W->IsPendingKill() && W->Class && WeaponClass && W->Class->IsChildOf(WeaponClass))
			{
				TakeOver(W, { TEXT("CustomCrosshair"), TEXT("CustomCrosshairColor"), TEXT("CustomCrosshairScale"), TEXT("CustomCrosshairTextureName"), TEXT("CustomCrosshairTexture") });
			}
		}
	}
	SettingsHud = ScriptHud;
	SettingsScale = HudScale;
	SettingsRevision = Revision;
}

void FArenaScriptPlayer::SyncTyping()
{
	FUSObject* Its = PlayerObj ? GetObj(PlayerObj, TEXT("Console")) : nullptr;
	if (!Its)
	{
		return;
	}
	if (bToldTyping && ArenaChat::IsTyping() && USValues::Read<uint32>(Its, TEXT("bTyping"), 0u) == 0)
	{
		ArenaChat::CloseTyping();
	}
	const bool bTyping = ArenaChat::IsTyping();
	if (bTyping || bToldTyping)
	{
		int32 Pos = 0;
		const FString Typed = ArenaChat::GetTyped(Pos);
		USValues::Put<uint32>(Its, TEXT("bTyping"), bTyping ? 1u : 0u);
		USValues::PutText(Its, FName(TEXT("TypedStr")), Typed);
		USValues::Put<int32>(Its, TEXT("TypedStrPos"), Pos);
	}
	bToldTyping = bTyping;
}

FArenaScriptPlayer::FHudFrame FArenaScriptPlayer::DrawHud(FUSObject* PC, FUSObject* ScriptHud, UCanvas* Canvas, APlayerController* Native, bool bShowScores, TFunctionRef<void()> First)
{
	TakeSettings(ScriptHud);
	SyncTyping();
	FArenaScriptCanvas::CoverScreen(ScriptHud, TEXT("CanvasDrawActors"));
	FArenaScriptCanvas::CoverScreen(ScriptHud, TEXT("ZoomFadeOut"));
	FArenaScriptCanvas::CoverScreen(ScriptHud, TEXT("DrawCinematicHUD"));
	FArenaScriptCanvas::CoverScreen(GetObj(PC, TEXT("Pawn")), TEXT("DrawHud"));
	FArenaScriptCanvas::CoverScreen(GetObj(PC, TEXT("ViewTarget")), TEXT("DrawHud"));
	FHudFrame Frame;
	const uint64 Aborts = USVM::GStatAborts;
	const uint64 Tokens = USVM::GStatTokens;
	const double T0 = FPlatformTime::Seconds();
	Backend.Begin(CanvasObj, Canvas, Native, true);
	USValues::Put<uint32>(ScriptHud, TEXT("bShowScoreBoard"), bShowScores ? 1u : 0u);
	First();
	CallWith(ScriptHud, TEXT("PostRender"), [this](FUSParms& P) { P.Object(CanvasObj); });
	// the viewport's interactions draw after the HUD (UTComp's team overlay)
	ProcessInteractions(TEXT("Process_PostRender"), CanvasObj, 0.f);
	Frame.Draws = USCanvas::GetDrawCount();
	Backend.End();
	const FUSObject* const Shown = GetObj(ScriptHud, TEXT("PawnOwner"));
	Frame.bHidden = USValues::Read<uint32>(ScriptHud, TEXT("bHideHUD"), 0u) != 0 || (Shown && USValues::Read<uint32>(Shown, TEXT("bHideRegularHUD"), 0u) != 0);
	Frame.bError = USVM::GStatAborts != Aborts;
	Frame.Tokens = USVM::GStatTokens - Tokens;
	Frame.Seconds = FPlatformTime::Seconds() - T0;
	return Frame;
}

bool FArenaScriptPlayer::GetViewOf(FUSObject& O, FVector& OutPivot, FRotator& OutLook, double& OutDistance)
{
	FUSObject* const Default = O.Data ? O.Class->GetDefaultObject() : nullptr;
	if (!Default)
	{
		return false;
	}
	const FUSEngineProps& P = USProps();
	constexpr double Scale = ArenaUE2World::Scale;
	const double Lift = P.CollisionHeight.Get<float>(Default, 0.f) - P.CollisionHeight.Get<float>(&O, 0.f);
	OutPivot = AArenaPlaceView::GetPivot(USUnits::FromUE2(P.Location.Get<FUSVector>(&O)) + FVector(0.0, 0.0, Lift * Scale));
	OutLook = USUnits::FromUE2(P.Rotation.Get<FUSRotator>(&O));
	OutDistance = AArenaPlaceView::CameraDist * P.CollisionRadius.Get<float>(Default, 0.f) * Scale;
	return OutDistance > 0.0;
}

void FArenaScriptPlayer::MarkPawns(FUSObject* PC, TConstArrayView<ArenaPawnMarks::FPawn> Pawns)
{
	if (!PC)
	{
		return;
	}
	// (what the HUD draws by their places goes along with them)
	for (const ArenaPawnMarks::FPawn& It : Pawns)
	{
		USProps().Location.Set<FUSVector>(It.Object, USUnits::ToUE2(It.Place));
	}
	ArenaPawnMarks::Draw(Backend, *PC, Pawns, [this](const ArenaPawnMarks::FPawn& It) { MarkItself(It.Object, It.Place); });
}

void FArenaScriptPlayer::MarkItself(FUSObject* Actor, const FVector& Place)
{
	FUSVector Top = USUnits::ToUE2(Place);
	Top.Z += USProps().CollisionHeight.Get<float>(Actor);
	const FUSVector Screen = Backend.WorldToScreen(Top);
	if (Screen.Z > 0.f)
	{
		CallWith(Actor, TEXT("PostRender2D"), [this, &Screen](FUSParms& P) { P.Object(CanvasObj).Float(Screen.X).Float(Screen.Y); });
	}
}

void FArenaScriptPlayer::ClearDefaultsRefs(FUSWorld& World)
{
	for (FUSObject* O : World.GetObjects())
	{
		O->Flags |= USF_PendingKill;
	}
	for (const TPair<FName, FUSLinker*>& KV : FUSRuntime::Get().Linkers)
	{
		FUSLinker* L = KV.Value;
		for (int32 Ei = 0; L && Ei < L->NumExports(); ++Ei)
		{
			FUSClass* C = L->IsTopLevelClass(Ei) ? static_cast<FUSClass*>(L->GetExport(Ei)) : nullptr;
			if (!C || !C->IsLoaded() || C->Defaults.Num() < C->PropertiesSize)
			{
				continue;
			}
			for (FUSProperty* P : C->RefProps)
			{
				for (int32 i = 0; i < P->ArrayDim; ++i)
				{
					P->CleanupRefs(C->Defaults.GetData() + P->Offset + i * P->ElementSize);
				}
			}
		}
	}
}

#endif // OPENUT2K4_USCRIPT_ENABLED
