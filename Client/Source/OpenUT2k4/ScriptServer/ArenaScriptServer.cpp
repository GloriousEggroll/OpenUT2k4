// The script game server: the level, the game in it, its actors' lives and their frames. See ArenaScriptServer.h.

#include "ArenaScriptServer.h"

#if OPENUT2K4_USCRIPT_ENABLED

#include "ArenaScriptBody.h"
#include "ArenaScriptBodyAnim.h"
#include "ArenaScriptLadder.h"
#include "ArenaScriptMinds.h"
#include "ArenaScriptProps.h"
#include "../ArenaBreakable.h"
#include "ArenaScriptReplication.h"
#include "../ArenaUE2World.h"
#include "../Convert/ArenaConvPackage.h"
#include "../Server/ArenaDedicatedServer.h"
#include "../Server/ArenaServerConfig.h"
#include "../ArenaWorldZones.h"
#include "../UScript/ArenaUScript.h"
#include "../UScript/UScriptMap.h"
#include "../UScript/UScriptPresentation.h"
#include "../UScript/UScriptRuntime.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"

FArenaServerProps& ServerProps()
{
	static FArenaServerProps Props;
	return Props;
}

void FArenaServerProps::Resolve()
{
	if (bResolved)
	{
		return;
	}
	FUSRuntime& Runtime = FUSRuntime::Get();
	FUSClass* const Actor = Runtime.ActorClass;
	const auto Find = [Actor](FUSPropRef& Ref, const TCHAR* Name) { Ref.Resolve(Actor, Name); };
	Find(CollisionRadius.Ref, TEXT("CollisionRadius"));
	Find(CollisionHeight.Ref, TEXT("CollisionHeight"));
	Find(bCollideActors.Ref, TEXT("bCollideActors"));
	Find(bCollideWorld.Ref, TEXT("bCollideWorld"));
	Find(bBlockActors.Ref, TEXT("bBlockActors"));
	Find(bProjTarget.Ref, TEXT("bProjTarget"));
	Find(bBlockZeroExtentTraces.Ref, TEXT("bBlockZeroExtentTraces"));
	Find(bBlockNonZeroExtentTraces.Ref, TEXT("bBlockNonZeroExtentTraces"));
	Find(bWorldGeometry.Ref, TEXT("bWorldGeometry"));
	Find(bCollideWhenPlacing.Ref, TEXT("bCollideWhenPlacing"));
	Find(bHurtEntry.Ref, TEXT("bHurtEntry"));
	Find(bNetDirty.Ref, TEXT("bNetDirty"));
	Find(bShouldBaseAtStartup.Ref, TEXT("bShouldBaseAtStartup"));
	Find(bIgnoreOutOfWorld.Ref, TEXT("bIgnoreOutOfWorld"));
	Find(bIgnoreEncroachers.Ref, TEXT("bIgnoreEncroachers"));
	Find(PendingTouch.Ref, TEXT("PendingTouch"));
	Find(Region, TEXT("Region"));
	Pawn = Runtime.FindClass(TEXT("Engine.Pawn"));
	Controller = Runtime.FindClass(TEXT("Engine.Controller"));
	PlayerController = Runtime.FindClass(TEXT("Engine.PlayerController"));
	Volume = Runtime.FindClass(TEXT("Engine.Volume"));
	Mover = Runtime.FindClass(TEXT("Engine.Mover"));
	Weapon = Runtime.FindClass(TEXT("Engine.Weapon"));
	Vehicle = Runtime.FindClass(TEXT("Engine.Vehicle"));
	const FUSObject* const Usual = Actor ? Actor->GetDefaultObject() : nullptr;
	if (const FUSProperty* const Its = Usual ? Usual->FindProperty(TEXT("Region")) : nullptr; Its && Its->Struct)
	{
		const FUSProperty* const Zone = Its->Struct->FindPropertyByName(TEXT("Zone"));
		const FUSProperty* const Number = Its->Struct->FindPropertyByName(TEXT("ZoneNumber"));
		ZoneAt = Zone ? Its->Offset + Zone->Offset : -1;
		NumberAt = Number ? Its->Offset + Number->Offset : -1;
	}
	bResolved = Actor != nullptr;
}

bool FArenaServerProps::Owns(const FUSObject& Its, const FUSObject* Other) const
{
	const FUSEngineProps& E = USProps();
	for (int32 i = 0; Other && i < 16; ++i)
	{
		Other = E.Owner.Get<FUSObject*>(const_cast<FUSObject*>(Other));
		if (Other == &Its)
		{
			return true;
		}
	}
	return false;
}

FUSObject* FArenaServerProps::GetZone(const FUSObject& O) const
{
	return ZoneAt >= 0 && O.Data ? *reinterpret_cast<FUSObject* const*>(O.Data + ZoneAt) : nullptr;
}

void FArenaServerProps::SetZone(FUSObject& O, FUSObject* Zone, int32 Number) const
{
	if (ZoneAt >= 0 && O.Data)
	{
		*reinterpret_cast<FUSObject**>(O.Data + ZoneAt) = Zone;
	}
	if (NumberAt >= 0 && O.Data)
	{
		O.Data[NumberAt] = uint8(FMath::Clamp(Number, 0, 255));
	}
}

// =============================================================================================

FUSServerGame::FUSServerGame(UWorld& InWorld)
	: World(&InWorld)
{
	Minds = MakeUnique<FArenaScriptMinds>(*this);
}

FUSServerGame::~FUSServerGame()
{
	USVM::GNetMode = nullptr;
	for (const TPair<const FUSObject*, TWeakObjectPtr<AArenaScriptBody>>& Its : PawnBodies)
	{
		if (AArenaScriptBody* const Body = Its.Value.Get())
		{
			Body->Destroy();
		}
	}
}

FUSClass* FUSServerGame::LoadClass(const TCHAR* Path) const
{
	FString Error;
	FUSClass* const Class = FUSRuntime::Get().FindClass(Path, &Error);
	if (!Class)
	{
		UE_LOG(LogUScript, Warning, TEXT("Script server: %s"), *Error);
	}
	return Class;
}

TArray<FUSObject*> FUSServerGame::GetActors() const
{
	TArray<FUSObject*> Actors;
	Actors.Reserve(GetObjects().Num());
	for (FUSObject* const O : GetObjects())
	{
		if ((O->Flags & USF_Actor) && !O->IsPendingKill())
		{
			Actors.Add(O);
		}
	}
	return Actors;
}

AActor* FUSServerGame::NativeOf(const FUSObject& Actor) const
{
	return Shown.FindRef(&Actor).Get();
}

bool FUSServerGame::Start(const FString& InMap, const FString& GameClass, const FString& InOptions, FString& OutError)
{
	const double Began = FPlatformTime::Seconds();
	if (!World.IsValid() || !ArenaUScript::EnsureRuntime(&OutError))
	{
		return false;
	}
	FUSRuntime& Runtime = FUSRuntime::Get();
	FUSEngineProps& E = USProps();
	E.Resolve();
	ServerProps().Resolve();
	const FArenaServerProps& P = ServerProps();
	MapName = InMap;
	// (what is ours in the address stays out of the script's sight)
	TArray<FString> Parts;
	InOptions.ParseIntoArray(Parts, TEXT("?"));
	Options = TEXT("?game=") + GameClass;
	int32 Port = 7777;
	for (const FString& Part : Parts)
	{
		FString Key = Part, Value;
		Part.Split(TEXT("="), &Key, &Value);
		if (Key.Equals(TEXT("UE2Port"), ESearchCase::IgnoreCase))
		{
			Port = FCString::Atoi(*Value);
		}
		bPrivate |= Key.Equals(TEXT("UE2Private"), ESearchCase::IgnoreCase);
		if (Key.StartsWith(TEXT("UE2")) || Key.Equals(TEXT("AdminCanPause"), ESearchCase::IgnoreCase) || Key.Equals(TEXT("MapVote"), ESearchCase::IgnoreCase) || Key.Equals(TEXT("KickVote"), ESearchCase::IgnoreCase) || Key.Equals(TEXT("Mode"), ESearchCase::IgnoreCase) || Key.Equals(TEXT("Layout"), ESearchCase::IgnoreCase) || Key.Equals(TEXT("Bots"), ESearchCase::IgnoreCase)
			|| Key.Equals(TEXT("GamePassword"), ESearchCase::IgnoreCase)) // (SetPasswords)
		{
			continue;
		}
		Options += TEXT("?") + Part;
	}
	LocalUrl = FString::Printf(TEXT("0.0.0.0:%d/%s%s"), Port, *MapName, *Options);

	FUSLinker* const Linker = Runtime.LoadPackage(FName(*MapName), &OutError);
	FUSClass* const LevelClass = LoadClass(TEXT("Engine.LevelInfo"));
	FUSClass* const VolumeClass = LoadClass(TEXT("Engine.DefaultPhysicsVolume"));
	FUSClass* const Kind = LoadClass(*GameClass);
	if (!Linker || !LevelClass || !VolumeClass || !Kind)
	{
		OutError = !Linker ? OutError : FString::Printf(TEXT("the game %s can't be loaded"), *GameClass);
		return false;
	}

	// ---- the level ----
	FUSObject* const Package = Linker->PackageObject;
	FUSObject* const XLevel = ConstructObject(LoadClass(TEXT("Engine.Level")), Package, TEXT("MyLevel"));
	Level = ConstructObject(LevelClass, Package, TEXT("LevelInfo0"));
	FUSObject* const Volume = ConstructObject(VolumeClass, Package, NAME_None);
	for (FUSObject* const Its : { Level, Volume })
	{
		E.Level.Set<FUSObject*>(Its, Level);
		E.XLevel.Set<FUSObject*>(Its, XLevel);
		E.PhysicsVolume.Set<FUSObject*>(Its, Volume);
		E.Role.Set<uint8>(Its, 4);
	}
	E.NetMode.Set<uint8>(Level, 1);
	USValues::PutText(Level, TEXT("ComputerName"), TEXT("Server"));
	USValues::PutText(Level, TEXT("EngineVersion"), TEXT("3374"));
	USValues::PutText(Level, TEXT("MinNetVersion"), TEXT("3180"));
	USValues::Put<uint32>(Level, TEXT("bStartup"), 1u);
	SetClock(0.f);

	const TMap<int32, FUSObject*> OnMap = USMap::LoadActors(*this, *Level, *Linker, false, [](FUSClass&) { return true; });
	MapLinker = Linker;
	for (const TPair<int32, FUSObject*>& Its : OnMap)
	{
		if (!Its.Value || Its.Value == XLevel)
		{
			continue;
		}
		Linker->SetExportObject(Its.Key, Its.Value);
		Exports.Add(Its.Value, Its.Key);
		Named.Add(FName(*Its.Value->GetName()), Its.Value);
		if (AActor* const Native = Its.Value != Level && Its.Value != Volume ? ArenaUE2World::FindActorByName(World.Get(), Its.Value->GetName()) : nullptr)
		{
			OfMap.Add(Native, Its.Value);
			Shown.Add(Its.Value, Native);
			// (a barrel, a turret: no part of the level. The script's actor is what others run into)
			if (!P.bWorldGeometry.Get(Its.Value) && !P.IsVolume(*Its.Value) && !FArenaServerProps::Is(*Its.Value, P.Mover))
			{
				Native->SetActorEnableCollision(false);
				if (const AArenaBreakable* const Barrel = Cast<AArenaBreakable>(Native))
				{
					Barrel->LetThrough();
				}
			}
		}
	}
	if (const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(World.Get()))
	{
		for (const UArenaWorldZoneSubsystem::FPlace& Place : Zones->GetPlaces())
		{
			if (const FUSObject* const Its = Named.FindRef(FName(*Place.UE2Name)))
			{
				Shapes.Add(Its, &Place.Shape);
			}
		}
	}

	// ---- what the address says that UT2004 has no options for ----
	const auto Usual = [&InOptions](FUSObject* Its, const TCHAR* Name, const TCHAR* Option, bool bList)
	{
		FString Value = FArenaServerConfig::UrlOption(TEXT("?") + InOptions, Option);
		const FUSProperty* const Property = Its && !Value.IsEmpty() ? Its->FindProperty(FName(Name)) : nullptr;
		if (Property)
		{
			Value = bList ? TEXT("(\"") + Value.Replace(TEXT(","), TEXT("\",\"")) + TEXT("\")") : Value;
			const TCHAR* In = *Value;
			Property->ImportText(In, Its->Data + Property->Offset);
		}
	};
	Usual(Kind->GetDefaultObject(), TEXT("FinalWave"), TEXT("UE2FinalWave"), false);
	Usual(Kind->GetDefaultObject(), TEXT("bAdminCanPause"), TEXT("AdminCanPause"), false);
	if (FUSClass* const Voting = LoadClass(TEXT("xVoting.xVotingHandler")))
	{
		FUSObject* const Its = Voting->GetDefaultObject();
		Usual(Its, TEXT("bMapVote"), TEXT("MapVote"), false);
		Usual(Its, TEXT("bKickVote"), TEXT("KickVote"), false);
		if (ArenaDedicatedServer::IsServerMode())
		{
			const FArenaServerConfig& Config = ArenaDedicatedServer::GetConfig();
			TMap<FString, FString> Settings = Config.MapVoteSettings;
			if (Config.MapVoteGames.Num())
			{
				Settings.Add(TEXT("GameConfig"), TEXT("(") + FString::Join(Config.MapVoteGames, TEXT(",")) + TEXT(")"));
			}
			for (const TPair<FString, FString>& One : Settings)
			{
				if (const FUSProperty* const Property = Its->FindProperty(FName(*One.Key)))
				{
					const TCHAR* In = *One.Value;
					Property->ImportText(In, Its->Data + Property->Offset);
				}
			}
		}
	}
	if (FUSClass* const Info = LoadClass(TEXT("Engine.GameReplicationInfo")))
	{
		Usual(Info->GetDefaultObject(), TEXT("ServerName"), TEXT("ServerName"), false);
		Usual(Info->GetDefaultObject(), TEXT("ShortName"), TEXT("ShortName"), false);
		Usual(Info->GetDefaultObject(), TEXT("AdminName"), TEXT("AdminName"), false);
		Usual(Info->GetDefaultObject(), TEXT("AdminEmail"), TEXT("AdminEmail"), false);
	}
	if (const FString List = USValues::ReadText(Kind->GetDefaultObject(), TEXT("MapListType")); !List.IsEmpty())
	{
		FUSClass* const Its = LoadClass(*List);
		Usual(Its ? Its->GetDefaultObject() : nullptr, TEXT("Maps"), TEXT("UE2MapList"), true);
	}

	if (bPrivate)
	{
		PlayAlone(*Kind);
	}

	// ---- the game ----
	Game = MakeActor(*Kind, nullptr, FUSVector(), FUSRotator());
	if (!Game)
	{
		OutError = FString::Printf(TEXT("the game %s can't be made"), *GameClass);
		return false;
	}
	E.Game.Set<FUSObject*>(Level, Game);
	// (it comes before all other script, and what it makes in there has its first events at once)
	if (FUSFunction* const InitGame = USVM::FindFunction(Game, TEXT("InitGame")))
	{
		FString Refused;
		FUSParms Parms(InitGame);
		Parms.Str(Options).Str(FString()).Call(Game);
		Refused = Parms.GetStr(1);
		if (!Refused.IsEmpty())
		{
			OutError = Refused;
			return false;
		}
	}
	if (bPrivate)
	{
		USValues::Put<uint32>(Game, TEXT("bPauseable"), 1u); // (GameInfo.SetPause lets anybody pause a game of one's own)
	}
	BeginLevel();
	CleanupDestroyed();
	UE_LOG(LogUScript, Log, TEXT("Script server: %s in %s: %d actors, %d shown, %d volumes, started in %.1f s"), *Kind->GetPathName(), *MapName, GetActors().Num(), Shown.Num(), Shapes.Num(),
		FPlatformTime::Seconds() - Began);
	return P.Pawn != nullptr;
}

void FUSServerGame::PlayAlone(FUSClass& Kind)
{
	const auto Mark = [](FUSClass* Class, TConstArrayView<const TCHAR*> Names)
	{
		const auto Among = [&Names](const FUSStruct& Scope)
		{
			for (FUSField* Its = Scope.Children; Its; Its = Its->Next)
			{
				if (Its->Class && Its->Class->Name == TEXT("Function") && Names.ContainsByPredicate([Its](const TCHAR* Name) { return Its->Name == Name; }))
				{
					static_cast<FUSFunction*>(Its)->bAlone = true;
				}
			}
		};
		if (Class && Class->EnsureLoaded())
		{
			Among(*Class);
			for (const TPair<FName, FUSState*>& State : Class->StateMap)
			{
				if (State.Value && State.Value->Outer == Class)
				{
					Among(*State.Value);
				}
			}
		}
	};
	// the game's: how good its bots are, how many, on which side, when they return; what a shot does; who leaves a vehicle to the player
	static const TCHAR* const OfGame[] = { TEXT("TweakSkill"), TEXT("SpawnWait"), TEXT("ReduceDamage"), TEXT("AdjustDestroyObjectiveDamage"), TEXT("GetBotTeam"), TEXT("NeedPlayers"), TEXT("TooManyBots"),
		TEXT("AddBot"), TEXT("ForceAddBot"), TEXT("AddNamedBot"), TEXT("AddBots"), TEXT("KillBot"), TEXT("KillBots"), TEXT("RestartPlayer"), TEXT("AllowBecomeActivePlayer"), TEXT("Killed") };
	for (FUSClass* Its = &Kind; Its; Its = Its->GetSuperClass())
	{
		Mark(Its, OfGame);
	}
	// (ASGameInfo's own two show the map's film first: ours has shown it already, ArenaScriptHost::Start)
	Mark(LoadClass(TEXT("UnrealGame.DeathMatch")), { TEXT("Login"), TEXT("StartMatch") });
	Mark(LoadClass(TEXT("Engine.GameInfo")), { TEXT("StartMatch") });
	Mark(LoadClass(TEXT("UT2k4Assault.ASVehicle_SpaceFighter")), { TEXT("TakeDamage") });
	Mark(LoadClass(TEXT("UT2k4AssaultFull.ASVehicle_SpaceFighter_Skaarj")), { TEXT("GetBotError") });
	Mark(LoadClass(TEXT("UnrealGame.TurretController")), { TEXT("Possess") });
	Mark(LoadClass(TEXT("Engine.WeaponPickup")), { TEXT("GetRespawnTime") });
	Mark(LoadClass(TEXT("Onslaught.ONSSquadAI")), { TEXT("BotEnteredVehicle") });
	USVM::GNetMode = USProps().NetMode.Ptr<uint8>(Level);
}

FUSObject* FUSServerGame::GetLocalPlayerController()
{
	return bPrivate && Net ? Net->GetFirstPlayer() : nullptr;
}

void FUSServerGame::Welcome(FUSObject& Player)
{
	if (!bPrivate)
	{
		return;
	}
	FUSClass* const Kind = static_cast<FUSClass*>(USValues::Read<FUSObject*>(&Player, TEXT("CheatClass")));
	if (Kind && !USValues::Read<FUSObject*>(&Player, TEXT("CheatManager")))
	{
		USValues::Put<FUSObject*>(&Player, TEXT("CheatManager"), ConstructObject(Kind, &Player, NAME_None));
	}
}

void FUSServerGame::SetPasswords(const FString& ToPlay, const FString& ToAdministrate)
{
	const FUSProperty* const P = Game ? Game->FindProperty(FName(TEXT("AccessControl"))) : nullptr;
	FUSObject* const Control = P && P->Type == EUSType::Object ? *reinterpret_cast<FUSObject* const*>(Game->Data + P->Offset) : nullptr;
	const auto Tell = [Control](const TCHAR* Function, const FString& Password)
	{
		if (FUSFunction* const F = Control && !Password.IsEmpty() ? USVM::FindFunction(Control, Function) : nullptr)
		{
			FUSParms(F).Str(Password).Call(Control);
		}
	};
	Tell(TEXT("SetGamePassword"), ToPlay);
	Tell(TEXT("SetAdminPassword"), ToAdministrate);
}

void FUSServerGame::BeginLevel()
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	TArray<FUSObject*> Actors = GetActors();
	for (FUSObject* const Its : Actors)
	{
		UpdateVolume(*Its);
		USActors::InstanceSubobjects(Its);
	}
	// everybody's first event, then everybody's next (what is made meanwhile has all of its own at once)
	// (measured on ONS-Torlan: a power core knows what is around it, by its PostNetBeginPlay, when its SetInitialState switches that on)
	for (const TCHAR* const Event : { TEXT("PreBeginPlay"), TEXT("BeginPlay"), TEXT("PostBeginPlay"), TEXT("PostNetBeginPlay"), TEXT("SetInitialState") })
	{
		for (FUSObject* const Its : Actors)
		{
			if (!Its->IsPendingKill() && !Begun.Contains(Its))
			{
				USActors::CallEvent(Its, Event);
			}
		}
		if (FCString::Strcmp(Event, TEXT("PreBeginPlay")) == 0)
		{
			// (where script asks from here on, the level's play has begun: LevelInfo.bBegunPlay)
			E.bBegunPlay.Set<uint32>(Level, 1u);
		}
	}
	Begun.Empty();
	bBegun = true;
	ForgetColliding();
	// what stands on something that moves goes along with it
	for (FUSObject* const Its : Actors)
	{
		if (Its->IsPendingKill() || !P.bShouldBaseAtStartup.Get(Its) || !P.bCollideWorld.Get(Its) || E.Base.Get<FUSObject*>(Its) || P.IsStatic(*Its) || P.bWorldGeometry.Get(Its))
		{
			continue;
		}
		if (const uint8 Physics = E.Physics.Get<uint8>(Its); Physics != 0 && Physics != 5)
		{
			continue;
		}
		FHit Hit;
		const FVector At = P.At(*Its);
		if (TraceLevel(Its, At, At - FVector(0.0, 0.0, 100.0), P.Size(*Its), Hit) && Hit.Actor)
		{
			SetBase(*Its, Hit.Actor);
		}
	}
	for (FUSObject* const Its : Actors)
	{
		if (!Its->IsPendingKill() && !P.IsStatic(*Its) && P.bCollideActors.Get(Its))
		{
			UpdateTouching(*Its);
		}
	}
	USValues::Put<uint32>(Level, TEXT("bStartup"), 0u);
}

// =============================================================================================
// Lives
// =============================================================================================

FUSObject* FUSServerGame::MakeActor(FUSClass& Class, FUSObject* Owner, const FUSVector& At, const FUSRotator& Turned)
{
	const FUSEngineProps& E = USProps();
	FUSObject* const Actor = ConstructObject(&Class, Level->Outer, NAME_None);
	if (!Actor)
	{
		return nullptr;
	}
	USActors::InstanceSubobjects(Actor);
	E.Level.Set<FUSObject*>(Actor, Level);
	E.XLevel.Set<FUSObject*>(Actor, E.XLevel.Get<FUSObject*>(Level));
	E.Tag.Set<FName>(Actor, Class.Name);
	E.Location.Set<FUSVector>(Actor, At);
	E.Rotation.Set<FUSRotator>(Actor, Turned);
	E.Role.Set<uint8>(Actor, 4);
	E.SetInitialVolume(Actor, E.PhysicsVolume.Get<FUSObject*>(Level));
	E.SetActorOwner(Actor, Owner);
	return Actor->IsPendingKill() ? nullptr : Actor;
}

FUSObject* FUSServerGame::SpawnActor(FUSClass* Class, FUSObject* Owner, FName Tag, const FUSVector* Location, const FUSRotator* Rotation, FUSObject* Spawner)
{
	const FUSRuntime& Runtime = FUSRuntime::Get();
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	if (!Level || !Class || !Class->EnsureLoaded() || (Class->ClassFlags & USFlags::CLASS_Abstract) || !Class->IsChildOf(Runtime.ActorClass))
	{
		return nullptr;
	}
	FUSObject* const Usual = Class->GetDefaultObject();
	if (bBegun && (E.bStatic.Get<uint32>(Usual) || E.bNoDelete.Get<uint32>(Usual)))
	{
		UE_LOG(LogUScript, Log, TEXT("Script server: %s can't be made during the game (bStatic or bNoDelete)"), *Class->GetPathName());
		return nullptr;
	}
	FVector At = Location ? Location->ToFVector() : FVector::ZeroVector;
	if ((P.bCollideWorld.Get(Usual) || P.bCollideWhenPlacing.Get(Usual)) && !FindSpot(Usual, P.Size(*Usual), At))
	{
		return nullptr;
	}
	FUSObject* const Actor = MakeActor(*Class, Owner, FUSVector(At), Rotation ? *Rotation : FUSRotator());
	if (!Actor)
	{
		return nullptr;
	}
	if (!Tag.IsNone())
	{
		E.Tag.Set<FName>(Actor, Tag);
	}
	if (Spawner)
	{
		E.Instigator.Set<FUSObject*>(Actor, E.Instigator.Get<FUSObject*>(Spawner));
	}
	Begun.Add(Actor);
	UpdateVolume(*Actor);
	USActors::BeginPlay(Actor);
	if (!Actor->IsPendingKill())
	{
		if (P.bCollideActors.Get(Actor))
		{
			ForgetColliding();
			if (P.IsPawn(*Actor))
			{
				PlaceBody(*Actor);
			}
		}
		// (whom it was made in the middle of)
		if (bBegun)
		{
			UpdateTouching(*Actor);
		}
	}
	return Actor->IsPendingKill() ? nullptr : Actor;
}

bool FUSServerGame::DestroyActor(FUSObject* Actor)
{
	static const FName Touching(TEXT("Touching")), Attached(TEXT("Attached"));
	if (!Actor || Actor->IsPendingKill())
	{
		return true;
	}
	const FUSEngineProps& E = USProps();
	if (Actor == Level || Actor == Game || E.bStatic.Get<uint32>(Actor) || (bBegun && E.bNoDelete.Get<uint32>(Actor)))
	{
		return false;
	}
	if (E.bPendingDelete.Get<uint32>(Actor))
	{
		return true;
	}
	E.bPendingDelete.Set<uint32>(Actor, 1u);
	USActors::CallEvent(Actor, TEXT("EndState"));
	USActors::CallEvent(Actor, TEXT("Destroyed"));
	E.NotifyOwner(Actor, TEXT("LostChild"));
	for (FUSObject* const Its : USValues::ReadObjects(Actor, Touching))
	{
		if (Its && !Its->IsPendingKill())
		{
			EndTouch(*Actor, *Its);
		}
	}
	for (FUSObject* const Its : USValues::ReadObjects(Actor, Attached))
	{
		if (Its && !Its->IsPendingKill())
		{
			SetBase(*Its, nullptr);
		}
	}
	SetBase(*Actor, nullptr);
	if (FArenaServerProps::Is(*Actor, ServerProps().Controller))
	{
		LinkController(Actor, false);
	}
	E.bDeleteMe.Set<uint32>(Actor, 1u);
	ForgetBody(*Actor);
	ForgetHull(*Actor);
	ForgetSolid(*Actor);
	USPresentation::Forget(Actor);
	Minds->Forget(*Actor);
	Shapes.Remove(Actor);
	Exports.Remove(Actor);
	if (TWeakObjectPtr<AActor> Native; Shown.RemoveAndCopyValue(Actor, Native) && Native.IsValid())
	{
		OfMap.Remove(Native.Get());
	}
	Named.Remove(FName(*Actor->GetName()));
	ForgetColliding();
	OnDestroyed.ExecuteIfBound(*Actor);
	MarkPendingKill(Actor);
	return true;
}

void FUSServerGame::LinkController(FUSObject* Controller, bool bAdd)
{
	USProps().LinkController(Level, Controller, bAdd);
}

void FUSServerGame::SendEvent(FUSObject* From, FName Event, FUSObject* Other, FUSObject* Instigator, bool bTrigger)
{
	const FUSEngineProps& E = USProps();
	for (FUSObject* const Its : GetActors())
	{
		if (Its->IsPendingKill() || E.Tag.Get<FName>(Its) != Event)
		{
			continue;
		}
		if (FUSFunction* const F = USVM::FindFunction(Its, bTrigger ? TEXT("Trigger") : TEXT("UnTrigger")))
		{
			FUSParms(F).Object(Other).Object(Instigator).Call(Its);
		}
	}
}

FString FUSServerGame::PathOfExport(int32 Export) const
{
	return MapLinker && MapLinker->Pkg->Exports.IsValidIndex(Export) ? MapName + TEXT(".") + MapLinker->Pkg->Exports[Export].Name : FString();
}

bool FUSServerGame::IsRemoteCall(FUSObject* Actor, FUSFunction* Function)
{
	return Net && Actor && Function && Net->IsRemoteCall(*Actor, *Function);
}

void FUSServerGame::CallRemote(FUSObject* Actor, FUSFunction* Function, uint8* Parms)
{
	if (Net && Actor && Function)
	{
		Net->CallRemote(*Actor, *Function, Parms);
	}
}

bool FUSServerGame::IsInterpolating(const FUSObject* Mover) const
{
	return USValues::Read<uint32>(Mover, TEXT("bInterpolating")) != 0;
}

// =============================================================================================
// Frames
// =============================================================================================

void FUSServerGame::SetClock(float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	TimeSeconds = E.TimeSeconds.Get<float>(Level) + DeltaSeconds;
	E.TimeSeconds.Set<float>(Level, TimeSeconds);
	const FDateTime Now = FDateTime::Now();
	const TPair<const TCHAR*, int32> Parts[] = { { TEXT("Year"), Now.GetYear() }, { TEXT("Month"), Now.GetMonth() }, { TEXT("Day"), Now.GetDay() },
		{ TEXT("DayOfWeek"), (int32(Now.GetDayOfWeek()) + 1) % 7 }, { TEXT("Hour"), Now.GetHour() }, { TEXT("Minute"), Now.GetMinute() }, { TEXT("Second"), Now.GetSecond() },
		{ TEXT("Millisecond"), Now.GetMillisecond() } };
	for (const TPair<const TCHAR*, int32>& Part : Parts)
	{
		USValues::Put<int32>(Level, Part.Key, Part.Value);
	}
}

void FUSServerGame::Tick(float DeltaSeconds)
{
	if (!Level || !bBegun || DeltaSeconds <= 0.f)
	{
		return;
	}
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	DeltaSeconds = FMath::Clamp(DeltaSeconds * E.TimeDilation.Get<float>(Level), 0.0005f, 0.4f);
	const bool bPaused = USValues::Read<FUSObject*>(Level, TEXT("Pauser")) != nullptr;
	SetClock(bPaused ? 0.f : DeltaSeconds);
	RefreshSolids();
	OldAnims.Reset();
	for (auto It = BodyAnims.CreateIterator(); It; ++It)
	{
		if (It.Key()->IsPendingKill())
		{
			It.RemoveCurrent();
		}
	}

	USActors::FRound Round;
	while (Round.Run(GetActors(), [&](FUSObject* Actor)
	{
		const bool bPlayer = FArenaServerProps::Is(*Actor, P.PlayerController);
		// (measured: nothing goes on while the game is paused, not even what has bAlwaysTick)
		if (bPaused || P.IsStatic(*Actor))
		{
			return;
		}
		if (!BodyAnims.IsEmpty() && !bPaused)
		{
			if (FArenaScriptBodyAnim* const Anim = AnimOf(*Actor))
			{
				Anim->Tick(*Actor, DeltaSeconds);
				if (Actor->IsPendingKill())
				{
					return;
				}
			}
		}
		const bool bMind = !bPlayer && FArenaServerProps::Is(*Actor, P.Controller);
		if (bMind)
		{
			Minds->Before(*Actor, DeltaSeconds);
		}
		if (!Actor->IsPendingKill())
		{
			USActors::Tick(Actor, DeltaSeconds);
		}
		if (bMind && !Actor->IsPendingKill())
		{
			Minds->Look(*Actor, DeltaSeconds);
		}
		if (Actor->IsPendingKill() || !USActors::Age(Actor, DeltaSeconds))
		{
			return;
		}
		if (P.IsPawn(*Actor))
		{
			if (FArenaServerProps::Is(*Actor, P.Vehicle))
			{
				TickVehicle(*Actor, DeltaSeconds);
				if (Actor->IsPendingKill())
				{
					return;
				}
			}
			TickPawn(*Actor, DeltaSeconds);
			return;
		}
		if (static const FName VehicleGun(TEXT("ONSWeapon")); Actor->IsA(VehicleGun))
		{
			TickGun(*Actor, DeltaSeconds);
			return;
		}
		if (FArenaServerProps::Is(*Actor, P.Weapon))
		{
			TickWeapon(*Actor, DeltaSeconds);
			if (Actor->IsPendingKill())
			{
				return;
			}
		}
		if (!bPlayer && E.Physics.Get<uint8>(Actor) != 0)
		{
			Move(*Actor, DeltaSeconds);
		}
	}))
	{
	}
	for (auto It = BodyAnims.CreateIterator(); It; ++It)
	{
		// (who has gone in this round is freed below)
		if (It.Key()->IsPendingKill())
		{
			It.RemoveCurrent();
		}
		else if (It.Value() && USValues::Read<uint32>(It.Key(), TEXT("bReplicateAnimations")) != 0)
		{
			// (whatever the script has written there: Outback's kangaroos do)
			It.Value()->Show(*const_cast<FUSObject*>(It.Key()));
		}
	}

	// the next level, once it is time for it
	const FString Next = USValues::Read<FString>(Level, TEXT("NextURL"));
	if (!Next.IsEmpty() && NextURL.IsEmpty())
	{
		const float Left = USValues::Read<float>(Level, TEXT("NextSwitchCountdown")) - DeltaSeconds;
		USValues::Put<float>(Level, TEXT("NextSwitchCountdown"), Left);
		if (Left <= 0.f)
		{
			NextURL = Next;
		}
	}
	ArenaScriptLadder::Tick(*this, Game);
	CleanupDestroyed();
	FlushWarningRepeats();
}

bool FUSServerGame::IsLatentOver(FUSObject* Controller, int32 Action, float DeltaSeconds)
{
	return !Controller || !FArenaServerProps::Is(*Controller, ServerProps().Controller) || Minds->IsOver(*Controller, Action, DeltaSeconds);
}

void FUSServerGame::TickPawn(FUSObject& Pawn, float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	if (const float Breath = USValues::Read<float>(&Pawn, TEXT("BreathTime")); Breath > 0.f)
	{
		USValues::Put<float>(&Pawn, TEXT("BreathTime"), FMath::Max(Breath - DeltaSeconds, 0.f));
		if (Breath - DeltaSeconds < 0.001f)
		{
			USActors::CallEvent(&Pawn, TEXT("BreathTimer"));
		}
	}
	if (Pawn.IsPendingKill())
	{
		return;
	}
	// (a player's pawn goes when its client says so: ServerMove)
	const FUSObject* const Controller = E.PawnController.Get<FUSObject*>(&Pawn);
	const uint8 Physics = E.Physics.Get<uint8>(&Pawn);
	if (Physics != 13 && Controller && FArenaServerProps::Is(*Controller, P.PlayerController) && E.RemoteRole.Get<uint8>(&Pawn) == 3)
	{
		return;
	}
	if (Physics == 13) // (PHYS_Karma)
	{
		Move(Pawn, DeltaSeconds);
	}
	else if (Physics != 0)
	{
		Turn(Pawn, DeltaSeconds);
		Move(Pawn, DeltaSeconds);
	}
}

#endif // OPENUT2K4_USCRIPT_ENABLED
