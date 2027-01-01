#include "ArenaScenes.h"
#include "ArenaAS_Turret.h"
#include "ArenaArt.h"
#include "ArenaBotController.h"
#include "ArenaBR_BallLauncher.h"
#include "ArenaCharacter.h"
#include "ArenaCharacterMovement.h"
#include "ArenaContent.h"
#include "ArenaCoronas.h"
#include "ArenaDamage.h"
#include "ArenaGameMode.h"
#include "ArenaGameRules.h"
#include "ArenaMessages.h"
#include "ArenaMusic.h"
#include "ArenaMover.h"
#include "ArenaONS_PowerNode.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaPlayerController.h"
#include "ArenaPlayerState.h"
#include "ArenaProjectile.h"
#include "ArenaRoads.h"
#include "ArenaSceneWay.h"
#include "ArenaScriptEffects.h"
#include "ArenaSPData.h"
#include "ArenaTranslocator.h"
#include "ArenaUE2Effects.h"
#include "ArenaViewShake.h"
#include "ArenaWeapon.h"
#include "Camera/CameraTypes.h"
#include "Convert/ArenaConvPackage.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "OpenUT2k4.h"

namespace ArenaScenesLocal
{
	constexpr double S = ArenaUE2World::Scale;

	FName NameOf(const FConvObject* O, const TCHAR* Key)
	{
		const FConvProp* const P = O ? const_cast<FConvObject*>(O)->GetProp(Key) : nullptr;
		return P && !P->S.IsEmpty() && P->S != TEXT("None") ? FName(*P->S) : FName();
	}
	double NumOf(FConvObject* O, const TCHAR* Key, double Default = 0.0)
	{
		const FConvProp* const P = O ? O->GetProp(Key) : nullptr;
		return P ? P->Num(Default) : Default;
	}
	FVector VecOf(FConvObject* O, const TCHAR* Key)
	{
		const FConvProp* const P = O ? O->GetProp(Key) : nullptr;
		return P && P->Kind == FConvProp::EKind::Vector ? FVector(P->V[0], P->V[1], P->V[2]) : FVector::ZeroVector;
	}
	FRotator TurnOf(FConvObject* O)
	{
		constexpr double Turns = 360.0 / 65536.0;
		const FConvProp* const P = O ? O->GetProp(TEXT("Rotation")) : nullptr;
		return P && P->Kind == FConvProp::EKind::Rotator ? FRotator(P->R[0] * Turns, P->R[1] * Turns, P->R[2] * Turns).GetNormalized() : FRotator::ZeroRotator;
	}
	FConvObject* ObjectOf(FConvObject* O, const TCHAR* Key)
	{
		const FConvProp* const P = O ? O->GetProp(Key) : nullptr;
		return P && P->IsRef() && P->Ref.IsSet() ? P->Ref.Load() : nullptr;
	}
	FArenaSceneSubject SubjectOf(const FConvProp* Ref)
	{
		FArenaSceneSubject Out;
		if (FConvObject* const It = Ref && Ref->IsRef() && Ref->Ref.IsSet() ? Ref->Ref.Load() : nullptr)
		{
			Out.Name = It->Name();
			Out.Location = VecOf(It, TEXT("Location")) * S;
			Out.Rotation = TurnOf(It);
		}
		return Out;
	}
	/** From one direction to another, the short way round. */
	FRotator Between(const FRotator& A, const FRotator& B, double Share)
	{
		return (A + (B - A).GetNormalized() * Share).GetNormalized();
	}
	UClass* WeaponOf(const FString& UE2Class)
	{
		if (UE2Class.EndsWith(TEXT("Translauncher"), ESearchCase::IgnoreCase))
		{
			return AWeap_Translocator::StaticClass();
		}
		return UE2Class.EndsWith(TEXT("BallLauncher"), ESearchCase::IgnoreCase) ? AArenaBR_BallLauncher::StaticClass() : AArenaBotController::FindWeaponUE2(UE2Class);
	}
	/** What stands at a place of the map as one of the game's own actors. */
	template <class T> void ForEachAt(const UWorld* World, const FVector& Place, TFunctionRef<void(T&)> Then)
	{
		for (TActorIterator<T> It(World); It; ++It)
		{
			if (FVector::Dist2D(It->GetActorLocation(), Place) < 50.0 * S)
			{
				Then(**It);
			}
		}
	}
}
using namespace ArenaScenesLocal;

// ---------------------------------------------------------------------------------------------
// UArenaScenes
// ---------------------------------------------------------------------------------------------

UArenaScenes* UArenaScenes::Get(const UObject* WorldContext)
{
	const UWorld* const World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UArenaScenes>() : nullptr;
}

const TArray<FArenaSceneSubject>& UArenaScenes::GetTagged(FName Tag) const
{
	static const TArray<FArenaSceneSubject> None;
	const TArray<FArenaSceneSubject>* const Them = Tag.IsNone() ? nullptr : Tagged.Find(Tag);
	return Them ? *Them : None;
}

const FString& UArenaScenes::GetSubTitle() const
{
	static const FString None;
	return SubTitles.IsValidIndex(SubTitle) ? SubTitles[SubTitle] : None;
}

void UArenaScenes::AddActor(const FArenaUE2ActorDesc& Desc)
{
	if (!Desc.Tag.IsNone())
	{
		// (most of a map's actors have the name of their class for a tag, and nobody asks for those)
		if (Desc.Tag != FName(*Desc.Class) || Desc.IsA(TEXT("NavigationPoint")) || Desc.IsA(TEXT("GameObjective")))
		{
			FArenaSceneSubject& It = Tagged.FindOrAdd(Desc.Tag).AddDefaulted_GetRef();
			It.Name = Desc.Name;
			It.Location = Desc.Location;
			It.Rotation = Desc.Rotation;
			It.Radius = Desc.Props.Bool(TEXT("bCollideActors")) ? Desc.CollisionRadius : 0.f;
		}
		if (Desc.IsA(TEXT("ScriptedSequence")) && !Desc.IsA(TEXT("ScriptedTrigger")) && !Sequences.Contains(Desc.Tag))
		{
			Sequences.Add(Desc.Tag, Desc);
		}
	}
	if (Desc.IsA(TEXT("PlayerSpawnManager")))
	{
		SpawnManagers.Add(Desc.Name, Desc);
	}
	if (!bSubTitles && Desc.IsA(TEXT("SceneSubtitles")))
	{
		bSubTitles = true;
		for (const TSharedPtr<FJsonValue>& Line : Desc.Props.Array(TEXT("SubTitles")))
		{
			SubTitles.Add(FArenaUE2Props::ToString(Line));
		}
	}
	Placed += AArenaSceneFigure::Is(Desc, *GetWorld()) ? 1 : 0;
	if (Desc.IsA(TEXT("PlayerStart")) && !Desc.Event.IsNone())
	{
		Starts.Emplace(Desc.Location, Desc.Event);
	}
}

FConvObject* UArenaScenes::FindObject(const FString& Map, const FString& Name, const TCHAR* Class)
{
	if (!bLooked)
	{
		bLooked = true;
		const FString Path = FArenaRoads::FindMapFile(Map);
		if (!Path.IsEmpty())
		{
			const FString Install = ArenaContent::FindUT2004Install();
			Files = MakeShared<FConvPackageManager>(Install.IsEmpty() ? FPaths::GetPath(Path) : Install);
			File = Files->OpenFile(Path);
		}
		if (!File)
		{
			UE_LOG(LogOpenUT2k4, Warning, TEXT("Scenes: the file of %s is not there: its scenes are not shown"), *Map);
		}
	}
	const int32 Index = File ? File->FindUniqueExport(Name, Class) : INDEX_NONE;
	return Index != INDEX_NONE ? File->GetObject(Index) : nullptr;
}

void UArenaScenes::CloseFile()
{
	File = nullptr;
	Files.Reset();
	bLooked = false;
}

FVector UArenaScenes::GetPlace(const FArenaSceneSubject& Subject) const
{
	const AActor* const It = ArenaUE2World::FindActorByName(GetWorld(), Subject.Name);
	if (const AArenaSceneFigure* const Spot = Cast<AArenaSceneFigure>(It); Spot && Spot->GetFigure())
	{
		return Spot->GetFigure()->GetPlace();
	}
	if (const AArenaMover* const Mover = Cast<AArenaMover>(It))
	{
		return Mover->GetNetLocation();
	}
	const FVector* const Led = Moved.Find(Subject.Name);
	return Led ? *Led : Subject.Location;
}

void UArenaScenes::PlayerStarted(APawn& Pawn, const AActor* Start) const
{
	UArenaEventSubsystem* const Events = UArenaEventSubsystem::Get(this);
	if (!Events || !Start || ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		return;
	}
	for (const TPair<FVector, FName>& It : Starts)
	{
		if (FVector::Dist2D(It.Key, Start->GetActorLocation()) < 20.0 * S && FMath::Abs(It.Key.Z - Start->GetActorLocation().Z) < 100.0 * S)
		{
			Events->TriggerEvent(It.Value, const_cast<AActor*>(Start), &Pawn);
			return;
		}
	}
}

namespace
{
	/** ACTION_SpawnActor. What is neither an effect nor a projectile needs its own code: maps with that run on UT2004's (ArenaScriptHost::HasCreatures). */
	bool SpawnByScript(AActor& Script, APawn* Who, const FArenaScriptedAction& A, const FTransform& Sequence)
	{
		// (a ScriptedTrigger has no pawn. There, UT2004 then counts from the level's middle)
		const FTransform From = !A.bFirst ? Sequence : Who ? Who->GetActorTransform() : FTransform::Identity;
		const FVector At = From.GetLocation() + A.Offset;
		const FRotator Turn = From.Rotator() + A.Turn;
		UWorld* const World = Script.GetWorld();
		AActor* Its = nullptr;
		FArenaProjectileParams Shot;
		FArenaUE2ActorDesc Desc;
		if (ArenaSP::IsKindOf(A.Object, TEXT("Engine.Projectile")))
		{
			Its = AArenaProjectile::ReadClass(A.Object, Shot) ? AArenaProjectile::Launch(Shot, FTransform(Turn, At), Who, Who ? Who->GetController() : nullptr, World) : nullptr;
		}
		else if (ArenaSP::IsKindOf(A.Object, TEXT("Engine.Emitter")) && ArenaUE2Effects::GetAnyClassDesc(A.Object, Desc))
		{
			// (one that isn't to destroy itself stays)
			Its = ArenaUE2Effects::SpawnEmitter(World, A.Object, At, Turn, Desc.Props.Bool(TEXT("AutoDestroy")) ? 12.f : 0.f);
		}
		else
		{
			return UArenaScriptEffects::SpawnAt(World, A.Object, At, Turn, Who);
		}
		if (UArenaEventSubsystem* const Events = UArenaEventSubsystem::Get(World); Its && !A.EventName.IsNone())
		{
			Events->RegisterActor(Its, A.EventName);
		}
		return Its != nullptr;
	}
}

bool UArenaScenes::Do(AActor& Script, APawn* Who, const FArenaScriptedAction& A, const FArenaSceneSubject* Sequence)
{
	UWorld* const World = Script.GetWorld();
	UArenaEventSubsystem* const Events = UArenaEventSubsystem::Get(World);
	UArenaScenes* const Scenes = Get(World);
	if (!Events || !Scenes)
	{
		return false;
	}
	if (A.Is(TEXT("ACTION_TriggerEvent")) || A.Is(TEXT("ACTION_UntriggerEvent")))
	{
		A.Is(TEXT("ACTION_TriggerEvent")) ? Events->TriggerEvent(A.EventName, &Script, Who) : Events->UntriggerEvent(A.EventName, &Script, Who);
	}
	else if (A.Is(TEXT("ACTION_PlayLocalSound")))
	{
		ArenaMessages::PlaySound(World, A.Object);
	}
	else if (A.Is(TEXT("ACTION_LocalizedMessage")))
	{
		ArenaMessages::Send(World, *A.Object, A.JumpIndex);
	}
	else if (A.Is(TEXT("ACTION_DisplayMessage")))
	{
		ArenaMessages::Write(World, A.Text);
	}
	else if (A.Is(TEXT("ACTION_DamageActor")))
	{
		for (const FArenaSceneSubject& It : Scenes->GetTagged(A.EventName))
		{
			FArenaHitInfo Info;
			Info.DamageType = A.Object;
			Info.HitLocation = Scenes->GetPlace(It);
			AController* const By = Who ? Who->GetController() : nullptr;
			ForEachAt<AArenaONS_PowerNode>(World, It.Location, [&](AArenaONS_PowerNode& Node)
			{
				Node.HurtByMap(float(A.JumpIndex));
			});
			AActor* const Native = ArenaUE2World::FindActorByName(World, It.Name);
			const AArenaSceneFigure* const Spot = Cast<AArenaSceneFigure>(Native);
			if (AActor* const Victim = Spot ? Spot->GetFigure() : Native)
			{
				ArenaDamage::ApplyDamage(Victim, float(A.JumpIndex), By, Who, Info);
			}
		}
	}
	else if (A.Is(TEXT("ACTION_DestroyActor")))
	{
		for (AActor* const It : Events->GetTaggedActors(A.EventName))
		{
			It->Destroy();
		}
		for (const FArenaSceneSubject& It : Scenes->GetTagged(A.EventName))
		{
			ForEachAt<AArenaONS_PowerNode>(World, It.Location, [](AArenaONS_PowerNode& Node) { Node.SetActorHiddenInGame(true); });
		}
	}
	else if (A.Is(TEXT("ACTION_ChangeObjectiveTeam")))
	{
		for (const FArenaSceneSubject& It : Scenes->GetTagged(A.EventName))
		{
			ForEachAt<AArenaONS_PowerNode>(World, It.Location, [&A](AArenaONS_PowerNode& Node) { Node.ForceOwner(A.JumpIndex); });
		}
	}
	else if (A.Is(TEXT("ACTION_PlayAnnouncement")))
	{
		// (the announcer's own recording of that name. The script knows a few of the original's maps whose briefings have been split since.)
		FString Word = A.Object;
		Word.Split(TEXT("."), nullptr, &Word, ESearchCase::IgnoreCase, ESearchDir::FromEnd);
		if (!Word.IsEmpty())
		{
			ArenaMessages::Queue(World, FName(*Word), ArenaMessages::FTo(), 1);
		}
	}
	else if (A.Is(TEXT("ACTION_SetHidden")))
	{
		if (A.EventName.IsNone())
		{
			if (Who)
			{
				Who->SetActorHiddenInGame(A.bFirst);
			}
		}
		else
		{
			for (AActor* const It : Events->GetTaggedActors(A.EventName))
			{
				It->SetActorHiddenInGame(A.bFirst);
			}
		}
	}
	else if (A.Is(TEXT("ACTION_SetCorona")))
	{
		if (UArenaCoronaSubsystem* const Coronas = World->GetSubsystem<UArenaCoronaSubsystem>())
		{
			Coronas->Switch(A.EventName, A.bFirst);
		}
	}
	else if (A.Is(TEXT("ACTION_DamageInstigator")))
	{
		if (Who)
		{
			FArenaHitInfo Info;
			Info.DamageType = A.Object.IsEmpty() ? FString(TEXT("Engine.Crushed")) : A.Object;
			Info.HitLocation = Who->GetActorLocation();
			ArenaDamage::ApplyDamage(Who, float(A.JumpIndex), Who->GetController(), Who, Info);
		}
	}
	else if (A.Is(TEXT("ACTION_PlayerViewShake")))
	{
		for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
		{
			const AActor* const Seen = It->IsValid() ? It->Get()->GetViewTarget() : nullptr;
			if (Seen && FVector::Dist(Seen->GetActorLocation(), Script.GetActorLocation()) < A.Amount * ArenaUE2World::Scale)
			{
				ArenaViewShake::DamageShake(It->Get(), A.JumpIndex);
			}
		}
	}
	else if (A.Is(TEXT("ACTION_PlayMusic")))
	{
		const APlayerController* const Player = World->GetFirstPlayerController();
		UArenaMusicSubsystem* const Music = World->GetGameInstance() ? World->GetGameInstance()->GetSubsystem<UArenaMusicSubsystem>() : nullptr;
		if (Music && Player && Player->IsLocalController() && (A.bSecond || (Who && Who->GetController() == Player)))
		{
			Music->PlaySong(A.Text);
		}
	}
	else if (A.Is(TEXT("ACTION_DisableObjective")) || A.Is(TEXT("ACTION_SetObjectiveActiveStatus")) || A.Is(TEXT("ACTION_ASSetPlayerSpawnArea"))
		|| A.Is(TEXT("ACTION_ASTeleportToSpawnArea")) || A.Is(TEXT("ACTION_ASOpenSentinel")))
	{
		AArenaGameMode* const Mode = World->GetAuthGameMode<AArenaGameMode>();
		return Mode && Mode->GetRules() && Mode->GetRules()->DoScriptAction(A, Who);
	}
	else if (A.Is(TEXT("ACTION_SubTitles")))
	{
		Scenes->NextSubTitle();
	}
	else if (A.Is(TEXT("ACTION_ConsoleCommand")))
	{
		// (a map may come from anywhere: only what ends the lesson is done for it)
		if (AArenaGameMode* const Mode = World->GetAuthGameMode<AArenaGameMode>(); Mode && World->GetNetMode() == NM_Standalone && A.Text.TrimStartAndEnd().Equals(TEXT("disconnect"), ESearchCase::IgnoreCase))
		{
			UE_LOG(LogOpenUT2k4, Log, TEXT("Scenes: %s ends the match"), *Script.GetName());
			Mode->ReturnToMenu();
		}
	}
	else if (A.Is(TEXT("ACTION_SpawnActor")))
	{
		const bool bThere = SpawnByScript(Script, Who, A, Sequence ? FTransform(Sequence->Rotation, Sequence->Location) : Script.GetActorTransform());
		UE_CLOG(!bThere, LogOpenUT2k4, Warning, TEXT("Scenes: %s cannot spawn %s"), *Script.GetName(), *A.Object);
		UE_CLOG(bThere, LogOpenUT2k4, Verbose, TEXT("Scenes: %s spawned %s"), *Script.GetName(), *A.Object);
	}
	else if (A.Is(TEXT("ACTION_GotoMenu")))
	{
		// (PlayerController.ClientOpenMenu. Whatever menu it names, ours leads to the main menu, or shows the one of the match)
		AArenaGameMode* const Mode = World->GetAuthGameMode<AArenaGameMode>();
		AArenaPlayerController* const Player = Cast<AArenaPlayerController>(World->GetFirstPlayerController());
		if (Mode && Player && World->GetNetMode() == NM_Standalone)
		{
			UE_LOG(LogOpenUT2k4, Log, TEXT("Scenes: %s goes to the menu %s%s"), *Script.GetName(), *A.Text, A.bFirst ? TEXT(", and ends the match") : TEXT(""));
			A.bFirst ? Mode->ReturnToMenu() : Player->SetPauseMenuOpen(true);
		}
	}
	else
	{
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------------------------
// AArenaSceneManager
// ---------------------------------------------------------------------------------------------

AArenaSceneManager::AArenaSceneManager()
{
	// (what it looks at has moved by then)
	PrimaryActorTick.TickGroup = TG_PostPhysics;
}

void AArenaSceneManager::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	Super::InitFromUE2(Desc);
	bCollideActors = false;
	FString Path;
	if (Desc.Json.IsValid() && Desc.Json->TryGetStringField(TEXT("path"), Path))
	{
		Path.Split(TEXT("."), &Map, nullptr);
	}
	bLeads = int32(Desc.Props.Num(TEXT("Affect"))) == 1;
}

FVector AArenaSceneManager::FMove::At(double Share) const
{
	return bCurved ? ArenaSceneWay::Curve(From, Leave, Arrive, To, Share) : FMath::Lerp(From, To, Share);
}

void AArenaSceneManager::PostInitUE2()
{
	Super::PostInitUE2();
	if (!ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		ReadParts();
	}
}

void AArenaSceneManager::ReadParts()
{
	UArenaScenes* const Scenes = UArenaScenes::Get(this);
	FConvObject* const Its = Scenes ? Scenes->FindObject(Map, UE2Name, TEXT("SceneManager")) : nullptr;
	const FConvProp* const List = Its ? Its->GetProp(TEXT("Actions")) : nullptr;
	if (!List)
	{
		return;
	}
	const auto Is = [Its](const TCHAR* Key, bool bDefault = false) { return NumOf(Its, Key, bDefault ? 1.0 : 0.0) != 0.0; };
	Next = NameOf(Its, TEXT("NextSceneTag"));
	EventStart = NameOf(Its, TEXT("EventStart"));
	EventEnd = NameOf(Its, TEXT("EventEnd"));
	bLoops = Is(TEXT("bLooping"));
	bWide = Is(TEXT("bCinematicView"));
	bHideHud = Is(TEXT("bHideHUD"), true);
	if (const FConvObject* const Led = ObjectOf(Its, TEXT("AffectedActor")))
	{
		LedName = Led->Name();
	}
	FMove Last;
	FVector LastLeave = FVector::ZeroVector;
	bool bFirst = true;
	for (const FConvProp& Each : List->A)
	{
		FConvObject* const Action = Each.IsRef() && Each.Ref.IsSet() ? Each.Ref.Load() : nullptr;
		if (!Action)
		{
			continue;
		}
		FMove& Move = Moves.AddDefaulted_GetRef();
		Move.Name = Action->Name();
		Move.Start = Length;
		Move.Duration = FMath::Max(NumOf(Action, TEXT("Duration")), 0.0);
		Move.bCurved = int32(NumOf(Action, TEXT("PathStyle"))) == 1;
		FConvObject* const Point = ObjectOf(Action, TEXT("IntPoint"));
		Move.To = Point ? VecOf(Point, TEXT("Location")) * S : Last.To;
		Move.ToTurn = Point ? TurnOf(Point) : Last.ToTurn;
		Move.From = bFirst ? Move.To : Last.To;
		Move.FromTurn = bFirst ? Move.ToTurn : Last.ToTurn;
		// (the way leaves a point as that point's own action says, and arrives as this one does)
		Move.Leave = Move.From + (bFirst ? FVector::ZeroVector : LastLeave);
		Move.Arrive = Move.To + VecOf(Action, TEXT("EndControlPoint")) * S;
		LastLeave = VecOf(Action, TEXT("StartControlPoint")) * S;
		bFirst = false;
		Last = Move;
		const FConvProp* const Subs = Action->GetProp(TEXT("SubActions"));
		for (int32 i = 0; Subs && i < Subs->A.Num(); ++i)
		{
			FConvObject* const Sub = Subs->A[i].IsRef() && Subs->A[i].Ref.IsSet() ? Subs->A[i].Ref.Load() : nullptr;
			if (!Sub)
			{
				continue;
			}
			FCue Cue;
			Cue.Start = Length + FMath::Max(NumOf(Sub, TEXT("Delay")), 0.0);
			Cue.Duration = FMath::Max(NumOf(Sub, TEXT("Duration")), 0.0);
			const auto Range = [](const FConvProp* It, double& Least, double& Most)
			{
				Least = It && It->IsStruct() ? It->Get(TEXT("Min")).Num() : 0.0;
				Most = It && It->IsStruct() ? It->Get(TEXT("Max")).Num() : 0.0;
			};
			if (Sub->IsA(TEXT("SubActionTrigger")))
			{
				Cue.Event = NameOf(Sub, TEXT("EventName"));
			}
			else if (Sub->IsA(TEXT("SubActionFade")))
			{
				Cue.Kind = FCue::EKind::Fade;
				Cue.bOut = NumOf(Sub, TEXT("bFadeOut"), 1.0) != 0.0;
				if (const FConvProp* const Color = Sub->GetProp(TEXT("FadeColor")); Color && Color->IsStruct())
				{
					Cue.Color = FLinearColor(FColor(uint8(Color->Get(TEXT("R")).Int()), uint8(Color->Get(TEXT("G")).Int()), uint8(Color->Get(TEXT("B")).Int())));
				}
			}
			else if (Sub->IsA(TEXT("SubActionOrientation")))
			{
				Cue.Kind = FCue::EKind::Orientation;
				if (const FConvProp* const How = Sub->GetProp(TEXT("CamOrientation")); How && How->IsStruct())
				{
					Cue.Orientation = uint8(How->Get(TEXT("CamOrientation")).Int());
					Cue.LookAt = SubjectOf(How->Find(TEXT("LookAt")));
					Cue.Ride = SubjectOf(How->Find(TEXT("DollyWith")));
					Cue.EaseIn = How->Get(TEXT("EaseIntime")).Num();
				}
			}
			else if (Sub->IsA(TEXT("SubActionFOV")))
			{
				Cue.Kind = FCue::EKind::Fov;
				Range(Sub->GetProp(TEXT("FOV")), Cue.Least.X, Cue.Most.X);
			}
			else if (Sub->IsA(TEXT("SubActionSubTitle")))
			{
				Cue.Kind = FCue::EKind::SubTitle;
			}
			else if (Sub->IsA(TEXT("SubActionSceneSpeed")))
			{
				Cue.Kind = FCue::EKind::SceneSpeed;
				Range(Sub->GetProp(TEXT("SceneSpeed")), Cue.Least.X, Cue.Most.X);
			}
			else if (Sub->IsA(TEXT("SubActionGameSpeed")))
			{
				Cue.Kind = FCue::EKind::GameSpeed;
				Range(Sub->GetProp(TEXT("GameSpeed")), Cue.Least.X, Cue.Most.X);
			}
			else if (Sub->IsA(TEXT("SubActionCameraShake")))
			{
				Cue.Kind = FCue::EKind::Shake;
				if (const FConvProp* const Shake = Sub->GetProp(TEXT("Shake")); Shake && Shake->IsStruct())
				{
					Range(Shake->Find(TEXT("X")), Cue.Least.X, Cue.Most.X);
					Range(Shake->Find(TEXT("Y")), Cue.Least.Y, Cue.Most.Y);
					Range(Shake->Find(TEXT("Z")), Cue.Least.Z, Cue.Most.Z);
				}
			}
			else
			{
				UE_LOG(LogOpenUT2k4, Log, TEXT("Scenes: %s of %s is left out (%s)"), *Sub->Name(), *UE2Name, *Sub->ClassName());
				continue;
			}
			Cues.Add(Cue);
		}
		Length += Move.Duration;
	}
	Cues.StableSort([](const FCue& A, const FCue& B) { return A.Start < B.Start; });
	UE_LOG(LogOpenUT2k4, Log, TEXT("Scenes: %s (%s), %.2f s with %d ways and %d cues"), *UE2Name, *Tag.ToString(), Length, Moves.Num(), Cues.Num());
}

void AArenaSceneManager::Trigger(AActor* Other, APawn* EventInstigator)
{
	if (!bRunning && Moves.Num() && !ArenaUE2World::IsUE2NetWorld(GetWorld()) && (!bLeads || !LedName.IsEmpty()))
	{
		bRunning = true;
		bBegun = false;
	}
}

void AArenaSceneManager::ResetUE2()
{
	if (bRunning && bBegun)
	{
		Abort();
	}
	bRunning = false;
}

void AArenaSceneManager::Abort()
{
	if (bRunning && bBegun)
	{
		Finish(true);
	}
}

void AArenaSceneManager::Begin()
{
	bBegun = true;
	Time = 0.0;
	Fov = 90.0;
	Rate = 1.0;
	Oriented = INDEX_NONE;
	Place = Moves[0].To;
	Turn = Moves[0].ToTurn;
	for (FCue& Cue : Cues)
	{
		Cue.bBegun = Cue.bOver = false;
	}
	if (!bLeads)
	{
		if (AArenaPlayerController* const Player = Cast<AArenaPlayerController>(GetWorld()->GetFirstPlayerController()))
		{
			Player->BeginScene(*this);
		}
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Scenes: %s (%s) begins at %.2f"), *UE2Name, *Tag.ToString(), GetWorld()->GetTimeSeconds());
	FireEvent(EventStart, nullptr);
}

void AArenaSceneManager::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bRunning)
	{
		return;
	}
	if (bBegun)
	{
		Time += DeltaSeconds * Rate;
	}
	else
	{
		Begin();
	}
	Advance();
}

const AArenaSceneManager::FMove* AArenaSceneManager::GetMove(double& OutShare) const
{
	const int32 At = Moves.FindLastByPredicate([this](const FMove& Move) { return Move.Start <= Time; });
	OutShare = At != INDEX_NONE && Moves[At].Duration > 0.0 ? FMath::Min((Time - Moves[At].Start) / Moves[At].Duration, 1.0) : 1.0;
	return At != INDEX_NONE ? &Moves[At] : nullptr;
}

void AArenaSceneManager::Advance()
{
	UArenaScenes* const Scenes = UArenaScenes::Get(this);
	double Share = 1.0;
	const FMove* const Move = GetMove(Share);
	if (!Scenes || !Move)
	{
		return;
	}
	Place = Move->At(Share);
	FVector Shake = FVector::ZeroVector;
	for (int32 i = 0; i < Cues.Num(); ++i)
	{
		FCue& Cue = Cues[i];
		if (Cue.bOver || Time < Cue.Start)
		{
			continue;
		}
		const double Done = Cue.Duration > 0.0 ? FMath::Min((Time - Cue.Start) / Cue.Duration, 1.0) : 1.0;
		const bool bFirst = !Cue.bBegun;
		Cue.bBegun = true;
		Cue.bOver = Done >= 1.0;
		switch (Cue.Kind)
		{
		case FCue::EKind::Trigger:
			Cue.bOver = true;
			FireEvent(Cue.Event, nullptr);
			break;
		case FCue::EKind::Fade:
			if (!bLeads)
			{
				Scenes->Bright = float(Cue.bOut ? 1.0 - Done : Done);
				Scenes->FadeColor = Cue.Color;
			}
			break;
		case FCue::EKind::Fov:
			// (without a duration the last one is there at once)
			Fov = FMath::Lerp(Cue.Least.X, Cue.Most.X, Done);
			break;
		case FCue::EKind::SubTitle:
			Cue.bOver = true;
			Scenes->NextSubTitle();
			break;
		case FCue::EKind::SceneSpeed:
			Rate = FMath::Max(FMath::Lerp(Cue.Least.X, Cue.Most.X, Done), 0.01);
			break;
		case FCue::EKind::GameSpeed:
			// (measured: it is the level's TimeDilation itself, not a share of the usual 1.1)
			if (GetWorld()->GetNetMode() == NM_Standalone)
			{
				GetWorldSettings()->SetTimeDilation(float(FMath::Max(FMath::Lerp(Cue.Least.X, Cue.Most.X, Done), 0.01)));
				bPaced = true;
			}
			break;
		case FCue::EKind::Shake:
			if (!Cue.bOver)
			{
				constexpr double Turns = 360.0 / 65536.0;
				Shake += FVector(FMath::FRandRange(Cue.Least.X, Cue.Most.X), FMath::FRandRange(Cue.Least.Y, Cue.Most.Y), FMath::FRandRange(Cue.Least.Z, Cue.Most.Z)) * Turns;
			}
			break;
		case FCue::EKind::Orientation:
			if (bFirst)
			{
				Oriented = i;
				TurnThen = Turn;
				RideOffset = Cue.Ride.IsSet() ? Place - Scenes->GetPlace(Cue.Ride) : FVector::ZeroVector;
			}
			break;
		}
	}
	// how it looks: as the last orientation says, however long that was to last; before the first along its way
	const FCue* const How = Cues.IsValidIndex(Oriented) ? &Cues[Oriented] : nullptr;
	const uint8 Kind = How ? How->Orientation : uint8(Orient_FacePath);
	if (Kind == Orient_Dolly && How->Ride.IsSet())
	{
		Place = Scenes->GetPlace(How->Ride) + RideOffset;
	}
	FRotator Wanted = Turn;
	if (Kind == Orient_LookAt || Kind == Orient_Dolly)
	{
		Wanted = How->LookAt.IsSet() ? (Scenes->GetPlace(How->LookAt) - Place).Rotation() : Turn;
	}
	else if (Kind == Orient_Interpolate)
	{
		Wanted = Between(Move->FromTurn, Move->ToTurn, Share);
	}
	else if (Kind == Orient_FacePath && Move->Duration > 0.0)
	{
		const double To = FMath::Min(Share + 0.001, 1.0);
		const FVector Ahead = Move->At(To) - Move->At(To - 0.002);
		Wanted = Ahead.IsNearlyZero(1e-6) ? Turn : Ahead.Rotation();
	}
	Turn = How && How->EaseIn > 0.0 && Time < How->Start + How->EaseIn ? Between(TurnThen, Wanted, ArenaSceneWay::Ease((Time - How->Start) / How->EaseIn)) : Wanted;

	if (bLeads)
	{
		Scenes->SetMoved(LedName, Place);
		if (AArenaMover* const Mover = Cast<AArenaMover>(ArenaUE2World::FindActorByName(GetWorld(), LedName)))
		{
			Mover->SetNetRest(Place, Turn);
		}
	}
	else
	{
		SetActorLocationAndRotation(Place, Turn + FRotator(Shake.X, Shake.Y, Shake.Z));
	}
#if !UE_BUILD_SHIPPING
	static const bool bLog = FParse::Param(FCommandLine::Get(), TEXT("SceneLog"));
	if (bLog && !bLeads)
	{
		// (as the test mutator writes it with the original)
		const auto Raw = [](double Degrees) { return FMath::RoundToInt(Degrees * 65536.0 / 360.0); };
		UE_LOG(LogOpenUT2k4, Log, TEXT("CAMC %.2f %.3f %s %.2f %s %.2f %.2f %.2f %d %d %d %.2f %.2f -"), GetWorld()->GetTimeSeconds(), GetWorld()->GetDeltaSeconds(), *UE2Name, Time, *Move->Name,
			Place.X / S, Place.Y / S, Place.Z / S, Raw(Turn.Pitch), Raw(Turn.Yaw), Raw(Turn.Roll), Scenes->Bright, Fov);
	}
#endif
	if (Time >= Length)
	{
		if (bLoops)
		{
			Begin();
		}
		else
		{
			Finish();
		}
	}
}

void AArenaSceneManager::Finish(bool bAborted)
{
	bRunning = bBegun = false;
	if (bPaced)
	{
		// (the original leaves the match at whatever speed its film ended with)
		bPaced = false;
		GetWorldSettings()->SetTimeDilation(AArenaGameMode::GameSpeed);
	}
	UArenaEventSubsystem* const Events = UArenaEventSubsystem::Get(this);
	bool bGoesOn = false;
	if (Events && !Next.IsNone() && !bAborted)
	{
		for (const AActor* const It : Events->GetTaggedActors(Next))
		{
			const AArenaSceneManager* const Scene = Cast<AArenaSceneManager>(It);
			bGoesOn |= Scene && !Scene->bLeads && Scene->Moves.Num();
		}
	}
	AArenaPlayerController* const Player = bLeads ? nullptr : Cast<AArenaPlayerController>(GetWorld()->GetFirstPlayerController());
	if (Player && !bGoesOn)
	{
		Player->EndScene();
	}
	FireEvent(EventEnd, nullptr);
	if (!bAborted)
	{
		FireEvent(Next, nullptr);
	}
}

void AArenaSceneManager::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	OutResult.Location = GetActorLocation();
	OutResult.Rotation = GetActorRotation();
	OutResult.bUseFirstPersonParameters = false;
}

// ---------------------------------------------------------------------------------------------
// AArenaSceneFigure
// ---------------------------------------------------------------------------------------------

bool AArenaSceneFigure::Is(const FArenaUE2ActorDesc& Desc, const UWorld& World)
{
	return Desc.Class.Equals(TEXT("xPawn"), ESearchCase::IgnoreCase) && !ArenaUE2World::IsUE2NetWorld(&World);
}

void AArenaSceneFigure::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	Super::InitFromUE2(Desc);
	bCollideActors = false;
	ScriptTag = Desc.Props.Name(TEXT("AIScriptTag"));
	Character = Desc.Props.Str(TEXT("PlacedCharacterName"), TEXT("Jakob"));
	for (int32 i = 0; i < 16; ++i)
	{
		FString Its = FArenaUE2Props::ToString(Desc.Props.Indexed(TEXT("RequiredEquipment"), i));
		Its = Its.IsEmpty() ? ArenaSP::GetStockValue(TEXT("XGame.xPawn"), TEXT("RequiredEquipment"), i) : Its;
		if (!Its.IsEmpty() && Its != TEXT("None"))
		{
			Equipment.Add(Its);
		}
	}
	// the mesh that it was placed with, not that of the character it is named for
	FString Mesh;
	if (Desc.Json.IsValid() && Desc.Json->TryGetStringField(TEXT("mesh"), Mesh))
	{
		const ArenaSP::FPlayerRecord* const Named = ArenaSP::FindPlayer(Character);
		FString Skin = Desc.Skins.Num() ? Desc.Skins[0] : FString();
		Skin.Split(TEXT("."), nullptr, &Skin, ESearchCase::IgnoreCase, ESearchDir::FromEnd);
		const ArenaSP::FPlayerRecord* const Looks = ArenaSP::FindPlayerByLook(Mesh.Replace(TEXT("."), TEXT("/")), Skin);
		if (Looks && !(Named && Named->Mesh.Equals(Mesh, ESearchCase::IgnoreCase)))
		{
			Character = Looks->DefaultName;
		}
	}
}

void AArenaSceneFigure::BeginPlay()
{
	Super::BeginPlay();
}

void AArenaSceneFigure::Tick(float DeltaSeconds)
{
	// (once the game's rules are there, which give everybody what they need to have)
	const AArenaGameMode* const Mode = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	if (Mode && Mode->GetRules())
	{
		SetActorTickEnabled(false);
		Make();
	}
}

void AArenaSceneFigure::Make()
{
	FActorSpawnParameters Way;
	Way.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	UWorld* const World = GetWorld();
	const FTransform Spot(FRotator(0.0, GetActorRotation().Yaw, 0.0), GetActorLocation());
	AArenaCharacter* const Body = World->SpawnActor<AArenaCharacter>(AArenaCharacter::StaticClass(), Spot, Way);
	AArenaSceneController* const Mind = Body ? World->SpawnActor<AArenaSceneController>(AArenaSceneController::StaticClass(), Spot, Way) : nullptr;
	if (!Mind)
	{
		return;
	}
	Figure = Body;
	Body->PlacedCharacter = Character;
	Body->GetCharacterMovement()->DisableMovement(); // (PHYS_None, until its script moves it)
	Mind->Possess(Body);
	for (const FString& Each : Equipment)
	{
		if (UClass* const Its = WeaponOf(Each); Its && !Body->FindWeapon(Its))
		{
			Body->GiveWeapon(Its);
		}
	}
	if (AArenaWeapon* const First = Body->FindWeapon(WeaponOf(TEXT("XWeapons.AssaultRifle"))))
	{
		Body->SwitchToWeapon(First);
	}
	const UArenaScenes* const Scenes = UArenaScenes::Get(this);
	const FArenaUE2ActorDesc* const Part = Scenes ? Scenes->FindSequence(ScriptTag) : nullptr;
	UE_LOG(LogOpenUT2k4, Log, TEXT("Scenes: %s is %s and plays %s"), *UE2Name, *Character, Part ? *Part->Name : TEXT("nothing"));
	if (Part)
	{
		Mind->Follow(*Part);
	}
}

// ---------------------------------------------------------------------------------------------
// AArenaSceneController
// ---------------------------------------------------------------------------------------------

AArenaSceneController::AArenaSceneController()
{
	PrimaryActorTick.bCanEverTick = true;
	bWantsPlayerState = false; // (Action_CHANGETEAM gives it one)
}

AArenaCharacter* AArenaSceneController::GetFigure() const
{
	return Cast<AArenaCharacter>(GetPawn());
}

void AArenaSceneController::BeginPlay()
{
	Super::BeginPlay();
	if (UArenaEventSubsystem* const Events = UArenaEventSubsystem::Get(this))
	{
		Listening = Events->OnEvent.AddUObject(this, &AArenaSceneController::OnEvent);
	}
}

void AArenaSceneController::EndPlay(const EEndPlayReason::Type Reason)
{
	if (UArenaEventSubsystem* const Events = UArenaEventSubsystem::Get(this))
	{
		Events->OnEvent.Remove(Listening);
	}
	Super::EndPlay(Reason);
}

void AArenaSceneController::Follow(const FArenaUE2ActorDesc& Sequence)
{
	Home.Name = Sequence.Name;
	Home.Location = Sequence.Location;
	Home.Rotation = Sequence.Rotation;
	Actions.Reset();
	FArenaScriptedAction::Read(Sequence, Actions);
	Number = 0;
	Run();
}

void AArenaSceneController::OnEvent(FName Name, AActor* Other, APawn* InInstigator, bool bTrigger)
{
	if (bTrigger && Wait == EWait::Event && Name == WaitEvent)
	{
		Done();
	}
}

void AArenaSceneController::Done()
{
	Wait = EWait::None;
	++Number;
	Run();
}

void AArenaSceneController::Run()
{
	for (int32 Guard = 0; Guard < 256; ++Guard)
	{
		if (!Actions.IsValidIndex(Number) || !GetFigure())
		{
			Wait = EWait::Over;
			return;
		}
		if (Begin(Actions[Number]))
		{
			return;
		}
		++Number;
	}
	Wait = EWait::Over;
}

void AArenaSceneController::Wake()
{
	if (AArenaCharacter* const Body = GetFigure(); Body && Body->GetCharacterMovement()->MovementMode == MOVE_None)
	{
		Body->GetCharacterMovement()->SetMovementMode(MOVE_Falling);
	}
}

bool AArenaSceneController::Begin(const FArenaScriptedAction& A)
{
	AArenaCharacter* const Body = GetFigure();
	UArenaScenes* const Scenes = UArenaScenes::Get(this);
	const auto Find = [Scenes](FName Tag) { const FArenaSceneSubject* const It = Scenes->FindTagged(Tag); return It ? *It : FArenaSceneSubject(); };
	const double Now = GetWorld()->GetTimeSeconds();
	if (A.Is(TEXT("ACTION_WaitForEvent")))
	{
		Wait = EWait::Event;
		WaitEvent = A.EventName;
		return true;
	}
	if (A.Is(TEXT("ACTION_WaitForTimer")))
	{
		Wait = EWait::Timer;
		Until = Now + A.Duration;
		return A.Duration > 0.f;
	}
	if (A.Is(TEXT("ACTION_DrawHUDMaterial")))
	{
		Scenes->Pictures.Add({ A.Object, A.Rect, Now + A.Duration });
		Wait = EWait::Timer;
		Until = Now + A.Duration;
		return A.Duration > 0.f;
	}
	if (A.Is(TEXT("ACTION_MoveToPoint")))
	{
		Goal = A.EventName.IsNone() ? Home : Find(A.EventName);
		if (!Goal.IsSet())
		{
			UE_LOG(LogOpenUT2k4, Warning, TEXT("Scenes: %s finds no %s to go to"), *Body->GetName(), *A.EventName.ToString());
			return false;
		}
		Wait = EWait::Move;
		Way.Reset();
		NextWay = 0.0;
		Wake();
		return true;
	}
	if (A.Is(TEXT("ACTION_TurnTowardPlayer")))
	{
		// (whose pawn stands where it was before the scene)
		const AArenaPlayerController* const Player = Cast<AArenaPlayerController>(GetWorld()->GetFirstPlayerController());
		const APawn* const Him = Player ? Player->GetPawnOrOld() : nullptr;
		Focus = FArenaSceneSubject();
		if (Him)
		{
			Focus.Name = TEXT("Player");
			Focus.Location = Him->GetActorLocation();
		}
		Wait = EWait::Turn;
		Wake();
		return true;
	}
	if (A.Is(TEXT("ACTION_SetViewTarget")))
	{
		Focus = Find(A.EventName);
	}
	else if (A.Is(TEXT("ACTION_TeleportToPoint")))
	{
		if (const FArenaSceneSubject To = A.EventName.IsNone() ? Home : Find(A.EventName); To.IsSet())
		{
			Body->SetActorLocationAndRotation(To.Location, FRotator(0.0, To.Rotation.Yaw, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
			SetControlRotation(To.Rotation);
			if (A.bFirst)
			{
				Body->ShowArrival(false);
			}
		}
	}
	else if (A.Is(TEXT("ACTION_ChangeTeam")))
	{
		AArenaPlayerState* Info = GetPlayerState<AArenaPlayerState>();
		if (!Info)
		{
			InitPlayerState();
			Info = GetPlayerState<AArenaPlayerState>();
			if (Info)
			{
				Info->SetIsABot(true);
				Info->CharacterName = Body->PlacedCharacter;
				Body->SetPlayerState(Info);
			}
		}
		if (AArenaGameMode* const Mode = GetWorld()->GetAuthGameMode<AArenaGameMode>(); Mode && Info)
		{
			Mode->SetPlayerTeam(this, A.JumpIndex);
		}
	}
	else if (A.Is(TEXT("ACTION_ChangeWeapon")))
	{
		UClass* const Its = WeaponOf(A.Object);
		if (AArenaWeapon* const Weapon = Its ? Body->FindWeapon(Its) : nullptr)
		{
			Body->SwitchToWeapon(Weapon);
		}
	}
	else if (A.Is(TEXT("ACTION_FireWeapon")))
	{
		if (AArenaBR_BallLauncher* const Launcher = Cast<AArenaBR_BallLauncher>(Body->GetCurrentWeapon()))
		{
			if (A.bFirst)
			{
				Launcher->ThrowAt(Body->GetPlace() + Body->GetActorRotation().Vector() * 1500.0 * S);
			}
		}
		else
		{
			A.bFirst ? Body->StartFire(0) : Body->StopFire(0);
			A.bSecond ? Body->StartFire(1) : Body->StopFire(1);
		}
	}
	else if (A.Is(TEXT("ACTION_ShootTarget")))
	{
		Shots = A.JumpIndex > 0 ? A.JumpIndex : MAX_int32;
		ShootMode = A.Object.Contains(TEXT("Alt")) ? 1 : 0;
	}
	else if (A.Is(TEXT("ACTION_StopShooting")))
	{
		Shots = -1;
		Body->StopFire(0);
		Body->StopFire(1);
		bShooting = false;
	}
	else if (A.Is(TEXT("ACTION_Jump")))
	{
		// (3 is to be a dodge to the right, but GamePlay.ACTION_Jump has a second "case JUMP_DodgeLeft" there: it does nothing. Measured.)
		if (A.JumpIndex <= 2)
		{
			Body->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
			if (A.JumpIndex == 2)
			{
				Body->Dodge(EArenaDir::Left);
			}
			else
			{
				Body->DoJumpUE2();
				bJumpsAgain = A.JumpIndex == 1;
			}
		}
	}
	else if (A.Is(TEXT("ACTION_Walk")) || A.Is(TEXT("ACTION_Run")))
	{
		Body->SetWalkInput(A.Is(TEXT("ACTION_Walk")));
	}
	else if (A.Is(TEXT("ACTION_Crouch")))
	{
		Body->SetDuckInput(true);
	}
	else if (A.Is(TEXT("ACTION_Use")))
	{
		AArenaONS_Vehicle* Best = nullptr;
		for (TActorIterator<AArenaONS_Vehicle> It(GetWorld()); It; ++It)
		{
			if (!Best && It->GetFreeSeat() >= 0 && FVector::Dist(It->GetActorLocation(), Body->GetActorLocation()) < 500.0 * S)
			{
				Best = *It;
			}
		}
		if (Best)
		{
			Best->EnterSeat(Body, Best->GetFreeSeat());
			UE_LOG(LogOpenUT2k4, Log, TEXT("Scenes: %s gets into %s"), *Body->GetName(), *Best->GetName());
		}
	}
	else if (A.Is(TEXT("ACTION_GotoAction")))
	{
		Number = A.JumpIndex - 1;
	}
	else if (!UArenaScenes::Do(*this, Body, A, &Home) && UArenaEventSubsystem::IsLogging())
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("Scenes: %s leaves out %s"), *Home.Name, *A.Class);
	}
	return false;
}

FRotator AArenaSceneController::GetWantedTurn() const
{
	const APawn* const Body = GetPawn();
	const UArenaScenes* const Scenes = UArenaScenes::Get(this);
	if (!Body || !Scenes)
	{
		return Super::GetControlRotation();
	}
	const FVector Eyes = Body->GetPawnViewLocation();
	if (Focus.IsSet())
	{
		return (Scenes->GetPlace(Focus) - Eyes).Rotation();
	}
	if (Wait == EWait::Move && Way.Num())
	{
		return FRotator(0.0, (Way[0] - Body->GetActorLocation()).Rotation().Yaw, 0.0);
	}
	return Wait == EWait::Move ? Super::GetControlRotation() : FRotator(0.0, Home.Rotation.Yaw, 0.0);
}

FRotator AArenaSceneController::GetControlRotation() const
{
	return ControlRotation;
}

bool AArenaSceneController::IsTurned() const
{
	return FMath::Abs(FRotator::NormalizeAxis(GetWantedTurn().Yaw - GetControlRotation().Yaw)) < 2000.0 * 360.0 / 65536.0;
}

void AArenaSceneController::UpdateControlRotation(float DeltaTime, bool bUpdatePawn)
{
	AArenaCharacter* const Body = GetFigure();
	if (!Body || Body->GetCharacterMovement()->MovementMode == MOVE_None)
	{
		return;
	}
	constexpr double Turns = 360.0 / 65536.0, Rate = 20000.0 * Turns; // (Pawn.RotationRate)
	const FRotator Now = GetControlRotation(), Wanted = GetWantedTurn(), Off = (Wanted - Now).GetNormalized();
	const FRotator New(FMath::Clamp(FRotator::NormalizeAxis(Wanted.Pitch), -88.0, 88.0), Now.Yaw + FMath::Clamp(Off.Yaw, -Rate * DeltaTime, Rate * DeltaTime), 0.0);
	SetControlRotation(New.GetNormalized());
	if (bUpdatePawn)
	{
		Body->FaceRotation(New, DeltaTime);
	}
}

void AArenaSceneController::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	AArenaCharacter* const Body = GetFigure();
	if (!Body || Body->IsDead())
	{
		return;
	}
	if (bJumpsAgain && Body->GetCharacterMovement()->IsFalling() && Body->GetVelocity().Z <= 0.0)
	{
		bJumpsAgain = false; // (NotifyJumpApex)
		Body->DoDoubleJumpUE2();
	}
	TickShots();
	switch (Wait)
	{
	case EWait::Timer:
		if (GetWorld()->GetTimeSeconds() >= Until)
		{
			Done();
		}
		break;
	case EWait::Turn:
		if (!Focus.IsSet() || IsTurned())
		{
			Done();
		}
		break;
	case EWait::Move:
		TickMove();
		break;
	default:
		break;
	}
#if !UE_BUILD_SHIPPING
	static const bool bLog = FParse::Param(FCommandLine::Get(), TEXT("SceneLog"));
	if (bLog && GetFigure())
	{
		const FVector At = Body->GetPlace() / S;
		UE_LOG(LogOpenUT2k4, Log, TEXT("CAMP %.2f %s %d %.2f %.2f %.2f %d %d %d %.2f %s"), GetWorld()->GetTimeSeconds(), *Home.Name, Number, At.X, At.Y, At.Z,
			FMath::RoundToInt(Body->GetActorRotation().Yaw * 65536.0 / 360.0) & 65535, FMath::RoundToInt(GetControlRotation().Yaw * 65536.0 / 360.0) & 65535,
			int32(Body->GetCharacterMovement()->MovementMode), Body->GetVelocity().Size() / S, *GetNameSafe(Body->GetCurrentWeapon()));
	}
#endif
}

void AArenaSceneController::TickMove()
{
	AArenaCharacter* const Body = GetFigure();
	const UArenaScenes* const Scenes = UArenaScenes::Get(this);
	const FVector Here = Body->GetActorLocation(), There = Scenes->GetPlace(Goal);
	const bool bInAir = Body->GetCharacterMovement()->IsFalling();
	if (bInAir)
	{
		bWasInAir = true;
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	const float High = Body->GetSimpleCollisionHalfHeight();
	const auto IsAt = [&](const FVector& Point, double Near) { return FVector::Dist2D(Here, Point) < Near && FMath::Abs(Here.Z - Point.Z) < 2.0 * High; };
	constexpr double Close = 22.0 * S; // (measured: so near to a path node they have reached it, and to the base of a flag or a ball nearer)
	if (IsAt(There, Goal.Radius >= 60.0 * S ? 15.0 * S : Close))
	{
		Body->GetCharacterMovement()->StopActiveMovement();
		Way.Reset();
		Done();
		return;
	}
	if (Way.IsEmpty() || bWasInAir || Now >= NextWay)
	{
		bWasInAir = false;
		NextWay = Now + 2.0;
		Way.Reset();
		const FArenaRoads* const Roads = FArenaRoads::Get(GetWorld());
		FArenaRoads::FBody Size;
		Size.Radius = Body->GetSimpleCollisionRadius() / float(S);
		Size.Height = High / float(S);
		Size.bWalks = true;
		if (!Roads || !Roads->FindWay(*Body, Size, Roads->FindAt(There, 100.0 * S), There, nullptr, Way) || Way.IsEmpty())
		{
			Way = { There };
		}
	}
	while (Way.Num() > 1 && IsAt(Way[0], Close))
	{
		Way.RemoveAt(0);
	}
	Body->AddMovementInput((Way[0] - Here).GetSafeNormal2D());
}

void AArenaSceneController::TickShots()
{
	AArenaCharacter* const Body = GetFigure();
	if (Shots < 0 || Wait == EWait::Move || !Body->GetCurrentWeapon())
	{
		return;
	}
	if (!bShooting)
	{
		if (Focus.IsSet() && IsTurned())
		{
			bShooting = true;
			ShotsBefore = Body->GetShotCount();
			Body->StartFire(ShootMode);
		}
	}
	else if (Body->GetShotCount() - ShotsBefore >= Shots)
	{
		Body->StopFire(ShootMode);
		bShooting = false;
		Shots = -1;
	}
}
