#include "ArenaTriggers.h"
#include "OpenUT2k4.h"
#include "ArenaCharacter.h"
#include "ArenaGameMode.h"
#include "ArenaMessages.h"
#include "ArenaPlayerController.h"
#include "ArenaRules_AS.h"
#include "ArenaRuntimeContent.h"
#include "ArenaScenes.h"
#include "ArenaSounds.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Controller.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"

namespace ArenaTriggersLocal
{
	/** Pawn.ClientMessage */
	void ShowMessage(const APawn* To, const FString& Text, bool bBroadcast = false)
	{
		if (To)
		{
			ArenaMessages::Write(To->GetWorld(), Text, NAME_None, bBroadcast ? ArenaMessages::FTo() : ArenaMessages::FTo::One(To->GetController()));
		}
	}


	/** Pawn cylinder (radius, half height) for UE2 touch tests. */
	void PawnCylinder(const APawn* P, float& R, float& H)
	{
		R = 30.f;
		H = 50.f;
		if (const ACharacter* C = Cast<ACharacter>(P))
		{
			R = C->GetCapsuleComponent()->GetScaledCapsuleRadius();
			H = C->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
		}
		else if (P)
		{
			const FBox B = P->GetComponentsBoundingBox();
			if (B.IsValid)
			{
				const FVector E = B.GetExtent();
				R = float(FMath::Max(E.X, E.Y));
				H = float(E.Z);
			}
		}
	}
}

// ---------------------------------------------------------------------------------------------
// AArenaUE2EventActor
// ---------------------------------------------------------------------------------------------

AArenaUE2EventActor::AArenaUE2EventActor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	PrimaryActorTick.TickInterval = 0.f;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetHidden(true);
}

void AArenaUE2EventActor::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	UE2Name = Desc.Name;
	Tag = Desc.Tag;
	Event = Desc.Event;
	// UE2 collision cylinder (scaled by the converter); DrawScale3D does not scale it
	CollisionRadius = Desc.CollisionRadius;
	CollisionHeight = Desc.CollisionHeight;
	bCollideActors = Desc.Props.Bool(TEXT("bCollideActors"), true);
}

void AArenaUE2EventActor::BeginPlay()
{
	Super::BeginPlay();
	if (UArenaEventSubsystem* Events = UArenaEventSubsystem::Get(this))
	{
		Events->RegisterActor(this, Tag);
	}
	SetActorTickEnabled(bWantsTouch || PrimaryActorTick.bStartWithTickEnabled);
}

void AArenaUE2EventActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UArenaEventSubsystem* Events = UArenaEventSubsystem::Get(this))
	{
		Events->UnregisterActor(this);
	}
	Super::EndPlay(EndPlayReason);
}

bool AArenaUE2EventActor::IsTouching(const APawn* Other) const
{
	if (!Other || CollisionRadius <= 0.f)
	{
		return false;
	}
	float R, H;
	ArenaTriggersLocal::PawnCylinder(Other, R, H);
	const FVector D = Other->GetActorLocation() - GetActorLocation();
	return FVector2D(D.X, D.Y).SizeSquared() <= FMath::Square(R + CollisionRadius) && FMath::Abs(D.Z) <= H + CollisionHeight;
}

void AArenaUE2EventActor::FireEvent(FName Name, APawn* EventInstigator, bool bTrigger)
{
	if (UArenaEventSubsystem* Events = UArenaEventSubsystem::Get(this))
	{
		if (bTrigger)
		{
			Events->TriggerEvent(Name, this, EventInstigator);
		}
		else
		{
			Events->UntriggerEvent(Name, this, EventInstigator);
		}
	}
}

void AArenaUE2EventActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bWantsTouch || !bCollideActors)
	{
		return;
	}
	TSet<TWeakObjectPtr<APawn>> Now;
	// a UT2004 server's world: only our own pawn touches anything here (the server's pawns are its business)
	const bool bNetWorld = ArenaUE2World::IsUE2NetWorld(GetWorld());
	for (TActorIterator<APawn> It(GetWorld()); It; ++It)
	{
		APawn* P = *It;
		if (IsValid(P) && (!bNetWorld || P->IsLocallyControlled()) && IsTouching(P))
		{
			Now.Add(P);
			if (!Touching.Contains(P))
			{
				Touching.Add(P);
				Touch(P);
			}
		}
	}
	for (auto It = Touching.CreateIterator(); It; ++It)
	{
		if (!Now.Contains(*It))
		{
			APawn* P = It->Get();
			It.RemoveCurrent();
			if (P)
			{
				UnTouch(P);
			}
		}
	}
}

// ---------------------------------------------------------------------------------------------
// AArenaTrigger
// ---------------------------------------------------------------------------------------------

void AArenaTrigger::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	Super::InitFromUE2(Desc);
	const FArenaUE2Props& P = Desc.Props;
	TriggerType = uint8(P.Num(TEXT("TriggerType"), 0));
	Message = P.Str(TEXT("Message"));
	bTriggerOnceOnly = P.Bool(TEXT("bTriggerOnceOnly"));
	bInitiallyActive = P.Bool(TEXT("bInitiallyActive"), true);
	ClassProximityType = P.Str(TEXT("ClassProximityType"));
	RepeatTriggerTime = float(P.Num(TEXT("RepeatTriggerTime"), 0.0));
	ReTriggerDelay = float(P.Num(TEXT("ReTriggerDelay"), 0.0));
	DamageThreshold = float(P.Num(TEXT("DamageThreshold"), 0.0));
	InitialState = P.Name(TEXT("InitialState"));
	if (InitialState.IsNone())
	{
		InitialState = TEXT("NormalTrigger");
	}
	if (Desc.IsA(TEXT("Trigger_ASTeam")))
	{
		AssaultTeamOnly = FMath::Clamp(int32(P.Num(TEXT("Team"), P.Num(TEXT("AssaultTeam"), 0))), 0, 1);
	}
	bActive = bInitiallyActive;
	bWantsTouch = TriggerType != 4;
	if (TriggerType == 4 && CollisionRadius > 0.f)
	{
		// shoot triggers take hits on a cylinder
		ShootCollision = NewObject<UCapsuleComponent>(this, TEXT("ShootCollision"));
		ShootCollision->InitCapsuleSize(CollisionRadius, FMath::Max(CollisionHeight, CollisionRadius));
		ShootCollision->SetupAttachment(RootComponent);
		ShootCollision->SetCollisionProfileName(TEXT("NoCollision"));
		ShootCollision->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		ShootCollision->SetCollisionObjectType(ECC_WorldDynamic);
		ShootCollision->SetCollisionResponseToAllChannels(ECR_Ignore);
		ShootCollision->SetCollisionResponseToChannel(ECC_GameTraceChannel1, ECR_Block); // Weapon
		ShootCollision->SetCollisionResponseToChannel(ECC_GameTraceChannel2, ECR_Block); // Projectile
		ShootCollision->RegisterComponent();
	}
}

bool AArenaTrigger::IsRelevant(const APawn* Other) const
{
	if (!bActive || !Other)
	{
		return false;
	}
	if (AssaultTeamOnly != INDEX_NONE)
	{
		// Trigger_ASTeam.IsRelevant: the pawn's side (AS-MotherShip's 'Corereached' is for the attackers entering the core,
		// not the defenders spawning there)
		const AArenaGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AArenaGameMode>() : nullptr;
		const UArenaRules_AS* AS = GM ? Cast<UArenaRules_AS>(GM->GetRules()) : nullptr;
		const int32 PawnTeam = UArenaGameRules::GetTeamOf(Other->GetController());
		if (AS && (PawnTeam == AS->GetAttackingTeam()) != (AssaultTeamOnly == 0))
		{
			return false;
		}
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("UE2Trigger: %s (Trigger_ASTeam) touched by %s (%s, team %d, attackers %d) at %s"), *GetName(), *Other->GetName(),
			*GetNameSafe(Other->GetController()), PawnTeam, AS ? AS->GetAttackingTeam() : -1, *Other->GetActorLocation().ToCompactString());
	}
	switch (TriggerType)
	{
	case 0: // PlayerProximity: players and bots
	case 6: // UT2004 LivePlayerProximity: the same, alive (dead pawns don't touch anything here)
		return Other->GetController() != nullptr && Other->IsA<ACharacter>();
	case 5: // HumanPlayerProximity
		return Other->IsPlayerControlled();
	case 1: // PawnProximity
	case 3: // AnyProximity
		return true;
	case 2: // ClassProximity
	{
		const FString C = ClassProximityType;
		if (C.Contains(TEXT("Vehicle")))
		{
			return !Other->IsA<ACharacter>();
		}
		return Other->IsA<ACharacter>();
	}
	default:
		return false;
	}
}

void AArenaTrigger::Touch(APawn* Other)
{
	// a UT2004 server's world: Trigger.Touch is server code; its events and its Message (ClientMessage) come from the
	// server
	if (!IsRelevant(Other) || ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		return;
	}
	const float Now = GetWorld()->GetTimeSeconds();
	if (ReTriggerDelay > 0.f && Now - TriggerTime < ReTriggerDelay)
	{
		return;
	}
	TriggerTime = Now;
	FireEvent(Event, Other, true);
	ArenaTriggersLocal::ShowMessage(Other, Message);
	if (bTriggerOnceOnly)
	{
		bActive = false;
	}
	RepeatTimer = RepeatTriggerTime;
}

void AArenaTrigger::UnTouch(APawn* Other)
{
	if (Other && (TriggerType != 4) && (bActive || bTriggerOnceOnly))
	{
		FireEvent(Event, Other, false);
	}
}

void AArenaTrigger::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	// RepeatTriggerTime: fire again while something stays inside
	if (RepeatTriggerTime > 0.f && bActive && Touching.Num() > 0)
	{
		RepeatTimer -= DeltaSeconds;
		if (RepeatTimer <= 0.f)
		{
			RepeatTimer = RepeatTriggerTime;
			for (const TWeakObjectPtr<APawn>& P : Touching)
			{
				if (P.IsValid() && IsRelevant(P.Get()))
				{
					FireEvent(Event, P.Get(), true);
					break;
				}
			}
		}
	}
}

void AArenaTrigger::Trigger(AActor* Other, APawn* EventInstigator)
{
	static const FName Toggles(TEXT("OtherTriggerToggles"));
	static const FName TurnsOn(TEXT("OtherTriggerTurnsOn"));
	static const FName TurnsOff(TEXT("OtherTriggerTurnsOff"));
	if (InitialState == Toggles)
	{
		bActive = !bActive;
	}
	else if (InitialState == TurnsOn)
	{
		bActive = true;
	}
	else if (InitialState == TurnsOff)
	{
		bActive = false;
	}
	if (bActive)
	{
		// pawns already inside count as touching now
		for (const TWeakObjectPtr<APawn>& P : Touching)
		{
			if (P.IsValid() && IsRelevant(P.Get()))
			{
				Touch(P.Get());
				break;
			}
		}
	}
}

float AArenaTrigger::TakeDamage(float DamageAmount, FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser)
{
	if (TriggerType == 4 && bActive && DamageAmount >= DamageThreshold)
	{
		APawn* P = EventInstigator ? EventInstigator->GetPawn() : nullptr;
		FireEvent(Event, P, true);
		ArenaTriggersLocal::ShowMessage(P, Message);
		if (bTriggerOnceOnly)
		{
			bActive = false;
		}
	}
	return DamageAmount;
}

// ---------------------------------------------------------------------------------------------
// AArenaDispatcher
// ---------------------------------------------------------------------------------------------

void AArenaDispatcher::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	Super::InitFromUE2(Desc);
	for (int32 i = 0; i < 8; ++i)
	{
		OutEvents.Add(FName(*FArenaUE2Props::ToString(Desc.Props.Indexed(TEXT("OutEvents"), i))));
		const TSharedPtr<FJsonValue> D = Desc.Props.Indexed(TEXT("OutDelays"), i);
		OutDelays.Add(D.IsValid() ? float(D->AsNumber()) : 0.f);
	}
	PrimaryActorTick.bStartWithTickEnabled = false;
}

void AArenaDispatcher::Trigger(AActor* Other, APawn* EventInstigator)
{
	if (Step >= 0)
	{
		return; // UE2: ignores triggers while dispatching
	}
	Instigator = EventInstigator;
	Step = 0;
	StepTime = OutDelays.IsValidIndex(0) ? OutDelays[0] : 0.f;
	SetActorTickEnabled(true);
}

void AArenaDispatcher::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (Step < 0)
	{
		SetActorTickEnabled(false);
		return;
	}
	StepTime -= DeltaSeconds;
	while (Step >= 0 && StepTime <= 0.f)
	{
		if (OutEvents.IsValidIndex(Step) && !OutEvents[Step].IsNone())
		{
			FireEvent(OutEvents[Step], Instigator.Get(), true);
		}
		++Step;
		if (Step >= OutEvents.Num())
		{
			Step = -1;
			break;
		}
		StepTime += OutDelays[Step];
	}
}

// ---------------------------------------------------------------------------------------------
// AArenaCounter / AArenaTriggeredCondition
// ---------------------------------------------------------------------------------------------

void AArenaCounter::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	Super::InitFromUE2(Desc);
	NumToCount = FMath::Max(1, int32(Desc.Props.Num(TEXT("NumToCount"), 2)));
	bShowMessage = Desc.Props.Bool(TEXT("bShowMessage"));
	CountMessage = Desc.Props.Str(TEXT("CountMessage"));
	CompleteMessage = Desc.Props.Str(TEXT("CompleteMessage"));
	Remaining = NumToCount;
	PrimaryActorTick.bStartWithTickEnabled = false;
}

void AArenaBlockedPath::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	Super::InitFromUE2(Desc);
	bBlocked = bStartBlocked = Desc.Props.Bool(TEXT("bBlocked"), true);
	PrimaryActorTick.bStartWithTickEnabled = false;
}

void AArenaCounter::Trigger(AActor* Other, APawn* EventInstigator)
{
	if (Remaining <= 0)
	{
		return;
	}
	--Remaining;
	if (Remaining == 0)
	{
		if (bShowMessage)
		{
			ArenaTriggersLocal::ShowMessage(EventInstigator, CompleteMessage);
		}
		FireEvent(Event, EventInstigator, true);
	}
	else if (bShowMessage)
	{
		ArenaTriggersLocal::ShowMessage(EventInstigator, CountMessage.Replace(TEXT("%i"), *FString::FromInt(Remaining)));
	}
}

void AArenaAnnouncerTrigger::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	Super::InitFromUE2(Desc);
	const FString Sound = Desc.Props.Str(TEXT("AnnouncerSound"));
	int32 Dot = INDEX_NONE;
	Sound.FindLastChar(TEXT('.'), Dot);
	Word = *Sound.Mid(Dot + 1);
	Side = int32(Desc.Props.Num(TEXT("AssaultTeam"), 2.0));
	Priority = uint8(Desc.Props.Num(TEXT("Priority"), 0.0));
	PrimaryActorTick.bStartWithTickEnabled = false;
}

void AArenaAnnouncerTrigger::Trigger(AActor* Other, APawn* EventInstigator)
{
	const AArenaGameMode* const Mode = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	const UArenaRules_AS* const Rules = Mode && Mode->IsPlaying() ? Cast<UArenaRules_AS>(Mode->GetRules()) : nullptr;
	if (Rules && !Word.IsNone())
	{
		const int32 Attack = Rules->GetAttackingTeam();
		ArenaMessages::Queue(GetWorld(), Word, Side == 2 ? ArenaMessages::FTo() : ArenaMessages::FTo::OfTeam(Side == 0 ? Attack : 1 - Attack), Priority, 210);
	}
}

void AArenaTriggeredCondition::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	Super::InitFromUE2(Desc);
	bToggled = Desc.Props.Bool(TEXT("bToggled"));
	bEnabled = Desc.Props.Bool(TEXT("bEnabled"));
	bTriggerControlled = Desc.Props.Bool(TEXT("bTriggerControlled"));
	bInitialValue = bEnabled;
	PrimaryActorTick.bStartWithTickEnabled = false;
}

void AArenaTriggeredCondition::Trigger(AActor* Other, APawn* EventInstigator)
{
	if (bToggled)
	{
		bEnabled = !bEnabled;
	}
	else if (bTriggerControlled)
	{
		bEnabled = !bInitialValue;
	}
	else
	{
		bEnabled = !bInitialValue;
	}
}

void AArenaTriggeredCondition::UnTrigger(AActor* Other, APawn* EventInstigator)
{
	if (bTriggerControlled)
	{
		bEnabled = bInitialValue;
	}
}

// ---------------------------------------------------------------------------------------------
// AArenaTeleporter
// ---------------------------------------------------------------------------------------------

void AArenaTeleporter::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	Super::InitFromUE2(Desc);
	const FArenaUE2Props& P = Desc.Props;
	URL = P.Str(TEXT("URL"));
	bEnabled = P.Bool(TEXT("bEnabled"), true);
	bChangesVelocity = P.Bool(TEXT("bChangesVelocity"));
	bChangesYaw = P.Bool(TEXT("bChangesYaw"), true);
	bReversesX = P.Bool(TEXT("bReversesX"));
	bReversesY = P.Bool(TEXT("bReversesY"));
	bReversesZ = P.Bool(TEXT("bReversesZ"));
	TargetVelocity = P.Vec(TEXT("TargetVelocity")) * ArenaUE2World::Scale;
	if (CollisionRadius <= 0.f)
	{
		CollisionRadius = 18.f * ArenaUE2World::Scale;
		CollisionHeight = 40.f * ArenaUE2World::Scale;
	}
	bWantsTouch = !URL.IsEmpty();
}

TArray<AArenaTeleporter*> AArenaTeleporter::GetDestinations() const
{
	TArray<AArenaTeleporter*> Out;
	if (URL.IsEmpty() || URL.Contains(TEXT("/")) || URL.Contains(TEXT("#")))
	{
		return Out; // other levels are not supported
	}
	const FName Want(*URL);
	for (TActorIterator<AArenaTeleporter> It(GetWorld()); It; ++It)
	{
		if (*It != this && It->Tag == Want)
		{
			Out.Add(*It);
		}
	}
	return Out;
}

void AArenaTeleporter::Touch(APawn* Other)
{
	// a UT2004 server's world: no local teleport, not even of our own pawn. UE2 clients do not predict teleporters:
	// Teleporter is bStatic with RemoteRole SimulatedProxy, so a client's copy has Role SimulatedProxy and its
	// non-simulated Touch (which queues the simulated PostTouch) never runs there; the server moves the pawn and
	// corrects ours (ClientSetRotation, ClientAdjustPosition). A teleporter with several exits picks one at random,
	// which the client could not know anyway.
	if (!bEnabled || !Other || ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		return;
	}
	// just arrived here: not again until the pawn has left
	if (Other->Tags.Contains(FName(TEXT("ArenaJustTeleported"))))
	{
		return;
	}
	TArray<AArenaTeleporter*> Dest = GetDestinations();
	if (Dest.Num() == 0)
	{
		return;
	}
	AArenaTeleporter* D = Dest[FMath::RandHelper(Dest.Num())];
	if (AArenaCharacter* C = Cast<AArenaCharacter>(Other))
	{
		C->ShowArrival(false); // (UT2004 shows it here too, before it moves them; it goes along: there are two at the other end)
	}
	D->Accept(Other, this);
}

bool AArenaTeleporter::Accept(APawn* Incoming, AArenaTeleporter* Source)
{
	if (!Incoming)
	{
		return false;
	}
	ACharacter* C = Cast<ACharacter>(Incoming);
	FRotator NewRot = Incoming->GetControlRotation();
	FVector Vel = Incoming->GetVelocity();
	if (bChangesYaw && Source)
	{
		// keep the view relative to the exit: yaw + (dest - source) + 180
		const float Delta = GetActorRotation().Yaw - Source->GetActorRotation().Yaw + 180.f;
		NewRot.Yaw += Delta;
		Vel = FRotator(0.f, Delta, 0.f).RotateVector(Vel);
	}
	if (bChangesVelocity)
	{
		Vel = TargetVelocity;
	}
	if (bReversesX) Vel.X = -Vel.X;
	if (bReversesY) Vel.Y = -Vel.Y;
	if (bReversesZ) Vel.Z = -Vel.Z;
	FVector Dest = GetActorLocation();
	if (C)
	{
		// stand on the floor below the teleporter
		Dest.Z = GetFloorLocation().Z + C->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2.f;
	}
	if (!Incoming->TeleportTo(Dest, FRotator(0.f, NewRot.Yaw, 0.f)))
	{
		return false;
	}
	if (AController* Ctrl = Incoming->GetController())
	{
		Ctrl->SetControlRotation(NewRot);
	}
	if (C && C->GetCharacterMovement())
	{
		C->GetCharacterMovement()->Velocity = Vel;
	}
	if (AArenaCharacter* Player = Cast<AArenaCharacter>(Incoming))
	{
		Player->ShowArrival(false);
	}
	// no bounce back while standing in the destination teleporter
	Touching.Add(Incoming);
	if (Source)
	{
		Source->Touching.Remove(Incoming);
	}
	FireEvent(Event, Incoming, true);
	if (UArenaEventSubsystem::IsLogging())
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("UE2Teleporter: %s -> %s: %s"), Source ? *Source->UE2Name : TEXT("?"), *UE2Name, *Incoming->GetName());
	}
	return true;
}

FVector AArenaTeleporter::GetFloorLocation() const
{
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(TeleporterFloor), false, this);
	const FVector L = GetActorLocation();
	if (GetWorld()->LineTraceSingleByChannel(Hit, L + FVector(0, 0, 20.f), L - FVector(0, 0, 400.f), ECC_WorldStatic, Params))
	{
		return Hit.ImpactPoint;
	}
	return L - FVector(0, 0, CollisionHeight);
}

void AArenaTeleporter::Trigger(AActor* Other, APawn* EventInstigator)
{
	bEnabled = !bEnabled;
	if (bEnabled)
	{
		for (const TWeakObjectPtr<APawn>& P : Touching)
		{
			if (P.IsValid())
			{
				Touch(P.Get());
				break;
			}
		}
	}
}

// ---------------------------------------------------------------------------------------------
// AArenaScriptedTrigger
// ---------------------------------------------------------------------------------------------

void AArenaScriptedTrigger::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	Super::InitFromUE2(Desc);
	FArenaScriptedAction::Read(Desc, Actions);
	for (FArenaScriptedAction& A : Actions)
	{
		if (A.Is(TEXT("ACTION_PlaySound")) || A.Is(TEXT("ACTION_PlayAmbientSound")))
		{
			A.Sound = ArenaRuntimeContent::LoadSoundByObjectPath(A.Object);
		}
	}
}

void FArenaScriptedAction::Read(const FArenaUE2ActorDesc& Sequence, TArray<FArenaScriptedAction>& Out)
{
	for (const TSharedPtr<FJsonValue>& V : Sequence.Props.Array(TEXT("Actions")))
	{
		FString Class;
		TArray<FString> Chain;
		FArenaUE2Props P;
		FArenaScriptedAction& A = Out.AddDefaulted_GetRef();
		if (!Sequence.GetSubobject(FArenaUE2Props::ToString(V), Class, Chain, P))
		{
			A.Class = TEXT("Missing");
			continue;
		}
		A.Class = Class;
		const auto First = [&P](std::initializer_list<const TCHAR*> Keys)
		{
			for (const TCHAR* Key : Keys)
			{
				if (P.Has(Key))
				{
					return Key;
				}
			}
			return TEXT("");
		};
		A.EventName = P.Name(First({ TEXT("ExternalEvent"), TEXT("Event"), TEXT("DestroyTag"), TEXT("DestinationTag"), TEXT("ViewTargetTag"), TEXT("DamageTag"), TEXT("ObjectiveTag"), TEXT("HideActorTag"),
			TEXT("PlayerSpawnManagerTag"), TEXT("SentinelTag"), TEXT("SoundEmitterActorTag"), TEXT("TriggeredConditionTag") }));
		const bool bPicture = A.Is(TEXT("ACTION_DrawHUDMaterial"));
		A.Duration = float(P.Num(First({ TEXT("PauseTime"), TEXT("DisplayTime") }), bPicture ? 1.0 : 0.0));
		A.JumpIndex = int32(P.Num(First({ TEXT("JumpToAction"), TEXT("MessageNum"), TEXT("NewTeam"), TEXT("Team"), TEXT("DamageAmount"), TEXT("NumShots"), TEXT("ActionNumber") }), 0));
		if (P.Has(TEXT("JumpAction")))
		{
			// (EJumpType, as a number or by its name)
			static const TCHAR* const Kinds[] = { TEXT("JUMP_Normal"), TEXT("JUMP_Double"), TEXT("JUMP_DodgeLeft"), TEXT("JUMP_DodgeRight") };
			const FString Kind = P.Str(TEXT("JumpAction"));
			A.JumpIndex = int32(P.Num(TEXT("JumpAction"), 0.0));
			for (int32 i = 0; i < UE_ARRAY_COUNT(Kinds); ++i)
			{
				A.JumpIndex = Kind.Equals(Kinds[i], ESearchCase::IgnoreCase) ? i : A.JumpIndex;
			}
		}
		A.Volume = float(P.Num(TEXT("Volume"), 1.0));
		A.Text = P.Str(First({ TEXT("Message"), TEXT("CommandStr") }));
		A.Object = P.Str(First({ TEXT("Sound"), TEXT("MessageClass"), TEXT("newWeapon"), TEXT("NewWeapon"), TEXT("DamageType"), TEXT("HUDMaterial"), TEXT("FiringMode") }));
		A.bFirst = P.Bool(First({ TEXT("bPressFire"), TEXT("bPlaySpawnEffect"), TEXT("bHidden"), TEXT("bCorona"), TEXT("bEnabled"), TEXT("bActive"), TEXT("bClearInstigator") }),
			A.Is(TEXT("ACTION_SetObjectiveActiveStatus")));
		A.bSecond = P.Bool(First({ TEXT("bPressAltFire"), TEXT("bAffectAllPlayers") }), A.Is(TEXT("ACTION_PlayMusic")));
		if (A.Is(TEXT("ACTION_DamageInstigator")))
		{
			A.JumpIndex = int32(P.Num(TEXT("Damage"), 10.0));
		}
		else if (A.Is(TEXT("ACTION_PlayerViewShake")))
		{
			A.JumpIndex = int32(P.Num(TEXT("Intensity"), 25.0));
			A.Amount = float(P.Num(TEXT("Radius"), 2000.0));
		}
		else if (A.Is(TEXT("ACTION_PlayExplosionSound")))
		{
			A.Volume = float(P.Num(TEXT("SoundVolumeScale"), 1.0));
			A.Reach = float(P.Num(TEXT("SoundRadiusScale"), 1.0));
			A.Pitch = float(P.Num(TEXT("SoundPitchScale"), 1.0));
		}
		else if (A.Is(TEXT("ACTION_PlayMusic")))
		{
			A.Text = P.Str(TEXT("Song"));
		}
		else if (A.Is(TEXT("ACTION_SpawnActor")))
		{
			A.Object = P.Str(TEXT("ActorClass"));
			A.EventName = P.Name(TEXT("ActorTag"));
			A.Offset = P.Vec(TEXT("LocationOffset")) * ArenaUE2World::Scale;
			A.Turn = P.Rot(TEXT("RotationOffset"));
			A.bFirst = P.Bool(TEXT("bOffsetFromScriptedPawn"));
		}
		else if (A.Is(TEXT("ACTION_GotoMenu")))
		{
			A.Text = P.Str(TEXT("MenuName"));
			A.bFirst = P.Bool(TEXT("bDisconnect"), true);
		}
		A.bForTrigger = P.Bool(TEXT("bValidForTrigger"), true);
		A.Rect = FVector4f(float(P.Num(TEXT("PosX"), 0.4)), float(P.Num(TEXT("PosY"), 0.4)), float(P.Num(TEXT("Width"), 0.2)), float(P.Num(TEXT("Height"), 0.2)));
	}
}

void AArenaScriptedTrigger::SkipSection()
{
	for (int32 Nesting = 0; Actions.IsValidIndex(Current); ++Current)
	{
		const FArenaScriptedAction& A = Actions[Current];
		if (A.Is(TEXT("ACTION_IfCondition")) || A.Is(TEXT("ACTION_IfRandomPct")))
		{
			++Nesting;
		}
		else if (A.Is(TEXT("ACTION_EndSection")) && --Nesting < 0)
		{
			return;
		}
	}
}

void AArenaScriptedTrigger::PlayExplosion(const FArenaScriptedAction& A)
{
	constexpr int32 Kinds = 11;
	int32& Played = Exploded.FindOrAdd(Current);
	Played = Played == (1 << Kinds) - 1 ? 0 : Played; // (there it would look for one for ever)
	int32 Kind = FMath::RandRange(0, 41) % Kinds;
	while (Played & (1 << Kind))
	{
		Kind = FMath::RandRange(0, 41) % Kinds;
	}
	Played |= 1 << Kind;
	const UArenaScenes* const Scenes = UArenaScenes::Get(this);
	const FArenaSceneSubject* const From = A.EventName.IsNone() || !Scenes ? nullptr : Scenes->FindTagged(A.EventName);
	if (A.EventName.IsNone() || From)
	{
		ArenaSounds::Play(GetWorld(), ArenaRuntimeContent::LoadSoundByObjectPath(FString::Printf(TEXT("ONSVehicleSounds-S.Explosions.Explosion%02d"), Kind + 1)),
			From ? Scenes->GetPlace(*From) : GetActorLocation(), 4.f * A.Volume, 1600.f * A.Reach, A.Pitch);
	}
}

void AArenaScriptedTrigger::ResetUE2()
{
	Exploded.Reset();
	Cause.Reset();
	Current = 0;
	WaitUntil = -1.f;
	WaitEvent = NAME_None;
	bDone = false;
	Run();
}

void AArenaScriptedTrigger::BeginPlay()
{
	Super::BeginPlay();
	if (UArenaEventSubsystem* Events = UArenaEventSubsystem::Get(this))
	{
		EventHandle = Events->OnEvent.AddUObject(this, &AArenaScriptedTrigger::OnAnyEvent);
	}
	Run();
}

void AArenaScriptedTrigger::OnAnyEvent(FName Name, AActor* Other, APawn* EventInstigator, bool bTrigger)
{
	if (bTrigger && !WaitEvent.IsNone() && Name == WaitEvent)
	{
		WaitEvent = NAME_None;
		Cause = EventInstigator;
		++Current;
		Run();
	}
}

void AArenaScriptedTrigger::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (WaitUntil >= 0.f && GetWorld()->GetTimeSeconds() >= WaitUntil)
	{
		WaitUntil = -1.f;
		if (Actions.IsValidIndex(Current) && Actions[Current].Is(TEXT("ACTION_PlayExplosionSound")))
		{
			PlayExplosion(Actions[Current]); // (ActionCompleted)
		}
		++Current;
		Run();
	}
}

void AArenaScriptedTrigger::Run()
{
	// a UT2004 server's world: ScriptedTrigger is server code (the movers, sounds and messages its actions cause
	// reach us from the server)
	if (bDone || ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		return;
	}
	// actions run until one waits; a guard stops endless GotoAction loops within one frame
	for (int32 Guard = 0; Guard < 256; ++Guard)
	{
		if (!Actions.IsValidIndex(Current))
		{
			bDone = true;
			return;
		}
		const FArenaScriptedAction& A = Actions[Current];
		const FString& C = A.Class;
		if (C.Equals(TEXT("ACTION_WaitForEvent"), ESearchCase::IgnoreCase))
		{
			WaitEvent = A.EventName;
			if (!WaitEvent.IsNone())
			{
				return;
			}
		}
		else if (C.Equals(TEXT("ACTION_WaitForTimer"), ESearchCase::IgnoreCase))
		{
			if (A.Duration > 0.f)
			{
				WaitUntil = GetWorld()->GetTimeSeconds() + A.Duration;
				return;
			}
		}
		else if (A.Is(TEXT("ACTION_DrawHUDMaterial")))
		{
			if (UArenaScenes* const Scenes = UArenaScenes::Get(this))
			{
				Scenes->Pictures.Add({ A.Object, A.Rect, GetWorld()->GetTimeSeconds() + A.Duration });
			}
			if (A.Duration > 0.f)
			{
				WaitUntil = GetWorld()->GetTimeSeconds() + A.Duration;
				return;
			}
		}
		else if (A.Is(TEXT("ACTION_PlaySound")) || A.Is(TEXT("ACTION_PlayAmbientSound")))
		{
			if (A.Sound)
			{
				ArenaSounds::Play(GetWorld(), A.Sound, GetActorLocation(), A.Volume);
			}
		}
		else if (A.Is(TEXT("ACTION_PlayExplosionSound")))
		{
			PlayExplosion(A);
			PlayExplosion(A);
			WaitUntil = GetWorld()->GetTimeSeconds() + 0.33f;
			return;
		}
		else if (A.Is(TEXT("ACTION_IfCondition")))
		{
			const AArenaTriggeredCondition* Condition = nullptr;
			if (const UArenaEventSubsystem* const Events = UArenaEventSubsystem::Get(this))
			{
				for (AActor* const It : Events->GetTaggedActors(A.EventName))
				{
					Condition = Condition ? Condition : Cast<AArenaTriggeredCondition>(It);
				}
			}
			++Current;
			if (!Condition || !Condition->IsEnabled())
			{
				SkipSection();
			}
			continue;
		}
		else if (A.Is(TEXT("ACTION_EndSection")))
		{
		}
		else if (C.Equals(TEXT("ACTION_GotoAction"), ESearchCase::IgnoreCase))
		{
			Current = FMath::Clamp(A.JumpIndex, 0, Actions.Num());
			if (Guard > 0 && Current <= 0)
			{
				// a loop without a wait: continue next frame
				WaitUntil = GetWorld()->GetTimeSeconds();
				--Current;
				return;
			}
			continue;
		}
		else if (!UArenaScenes::Do(*this, Cause.Get(), A) && UArenaEventSubsystem::IsLogging())
		{
			UE_LOG(LogOpenUT2k4, Log, TEXT("UE2Event: %s skips unsupported %s"), *UE2Name, *C);
		}
		++Current;
	}
	WaitUntil = GetWorld()->GetTimeSeconds();
}
