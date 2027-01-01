#include "ArenaSquads.h"
#include "ArenaAS_Turret.h"
#include "ArenaCharacter.h"
#include "ArenaGameMode.h"
#include "ArenaGameRules.h"
#include "ArenaGameState.h"
#include "ArenaNavGraph.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaPlayerState.h"
#include "ArenaSPData.h"
#include "ArenaUE2World.h"
#include "ArenaWeapon.h"
#include "ArenaWeaponHand.h"
#include "OpenUT2k4.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "Algo/Find.h"

namespace
{
	constexpr double Scale = ArenaUE2World::Scale;
	/** GameObjective.BaseRadius, RestingFormation.FormationSize */
	constexpr double BaseRadius = 2000.0 * Scale;
	constexpr double FormationSize = 750.0 * Scale;
	/** How far from its goal a map may have an AssaultPath's objective stand (ours stand on the floor). */
	constexpr double SameGoal = 1500.0;

	using FPath = ArenaUE2World::FAssaultPath;

	bool HasTag(const FPath& Path, FName Tag)
	{
		return Algo::Find(Path.Tags, Tag) != nullptr;
	}

	/** AssaultPath.PickTag (its division is one of whole numbers: only the first tag ever counts). */
	FName PickTag(const FPath& Path)
	{
		return Path.Tags[0];
	}

	/** One of these by chance, the more often the greater its Priority. */
	int32 PickByPriority(const TArray<FPath>& Paths, const TArray<int32>& Of, FRandomStream& Rng)
	{
		float Sum = 0.f;
		for (const int32 i : Of)
		{
			Sum += Paths[i].Priority;
		}
		float Place = Rng.FRand() * Sum;
		for (const int32 i : Of)
		{
			Place -= Paths[i].Priority;
			if (Place <= 0.f)
			{
				return i;
			}
		}
		return Of.Num() ? Of[0] : INDEX_NONE;
	}

	/** Where the bots' ways go to it: one on geometry that our world lacks would strand them. */
	TOptional<FVector> FindOnGraph(const AArenaNavGraph* Nav, const FVector& Place)
	{
		const int32 Node = Nav && Nav->NumNodes() > 0 ? Nav->FindNearestNode(Place, false) : INDEX_NONE;
		return Node != INDEX_NONE && FVector::Dist(Nav->GetNodes()[Node].Location, Place) < 250.0 ? Nav->GetNodes()[Node].Location : TOptional<FVector>();
	}

	bool IsPlayer(const AController* Its)
	{
		return Its && Its->IsA<APlayerController>();
	}
}

bool FArenaSquad::IsLedByPlayer() const
{
	return IsPlayer(Leader.Get());
}

UArenaSquads* UArenaSquads::Get(const UObject* WorldContext)
{
	const UWorld* const World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UArenaSquads>() : nullptr;
}

float UArenaSquads::GetAIRating(const AArenaWeapon* Weapon)
{
	static TMap<FString, float> Known;
	const FString Class = !Weapon ? FString() : Weapon->GetNetStandIn().UE2Class.IsEmpty() ? ArenaWeaponHand::UE2WeaponClass(Weapon->GetClass()) : Weapon->GetNetStandIn().UE2Class;
	if (Class.IsEmpty())
	{
		return 0.5f;
	}
	if (const float* const Its = Known.Find(Class))
	{
		return *Its;
	}
	const FString Value = ArenaSP::GetStockValue(Class, TEXT("AIRating"));
	return Known.Add(Class, Value.IsEmpty() ? 0.5f : FCString::Atof(*Value));
}

UArenaGameRules* UArenaSquads::GetRules() const
{
	const AArenaGameMode* const Game = GetWorld() ? GetWorld()->GetAuthGameMode<AArenaGameMode>() : nullptr;
	UArenaGameRules* const Rules = Game ? Game->GetRules() : nullptr;
	return Rules && Rules->IsTeamGame() ? Rules : nullptr;
}

// ---------------------------------------------------------------------------------------------
// Who belongs to what
// ---------------------------------------------------------------------------------------------

FArenaSquad* UArenaSquads::FindById(int32 Id) const
{
	const TUniquePtr<FArenaSquad>* const Its = Id > 0 ? Squads.FindByPredicate([Id](const TUniquePtr<FArenaSquad>& S) { return S->Id == Id; }) : nullptr;
	return Its ? Its->Get() : nullptr;
}

const FArenaSquad* UArenaSquads::Find(const AController* Its) const
{
	const AArenaBotController* const Bot = Cast<AArenaBotController>(Its);
	for (const TUniquePtr<FArenaSquad>& Squad : Squads)
	{
		if (Its && (Bot ? Squad->Bots.Contains(Bot) : Squad->Leader == Its))
		{
			return Squad.Get();
		}
	}
	return nullptr;
}

FArenaSquad* UArenaSquads::Of(AArenaBotController& Bot)
{
	UArenaGameRules* const Rules = GetRules();
	const int32 Team = UArenaGameRules::GetTeamOf(&Bot);
	if (!Rules || (Team != 0 && Team != 1))
	{
		return nullptr;
	}
	if (const FArenaSquad* const Its = Find(&Bot))
	{
		if (Its->Team == Team)
		{
			return const_cast<FArenaSquad*>(Its);
		}
		Leave(Bot);
	}
	// TeamAI.SetBotOrders
	if (!Squads.ContainsByPredicate([Team](const TUniquePtr<FArenaSquad>& S) { return S->Team == Team; }))
	{
		OrderOffset[Team] = 0;
	}
	int32 Size = 0;
	for (const APlayerState* const PS : GetWorld()->GetGameState()->PlayerArray)
	{
		const AArenaPlayerState* const Its = Cast<AArenaPlayerState>(PS);
		Size += Its && !Its->IsOnlyASpectator() && Its->Team == Team ? 1 : 0;
	}
	const EOrder Order = Rules->GetSquadOrder(Team, OrderOffset[Team]++ % 8, Size);
	if (Order == EOrder::Follow)
	{
		if (FArenaSquad* const Players = GetPlayersSquad(Team))
		{
			Join(*Players, Bot);
		}
	}
	else if (Order == EOrder::Freelance)
	{
		PutOnFreelance(Bot);
	}
	else if (Order == EOrder::Defend)
	{
		PutOnDefense(Bot);
	}
	if (!Find(&Bot))
	{
		PutOnOffense(Bot);
	}
	return const_cast<FArenaSquad*>(Find(&Bot));
}

FArenaSquad* UArenaSquads::GetPlayersSquad(int32 Team)
{
	for (const TUniquePtr<FArenaSquad>& Squad : Squads)
	{
		if (Squad->Team == Team && Squad->IsLedByPlayer())
		{
			return Squad.Get();
		}
	}
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		const AArenaPlayerState* const PS = It->IsValid() ? (*It)->GetPlayerState<AArenaPlayerState>() : nullptr;
		if (PS && PS->Team == Team && !PS->IsOnlyASpectator())
		{
			return &Create(Team, **It, nullptr);
		}
	}
	return nullptr;
}

FArenaSquad& UArenaSquads::Create(int32 Team, AController& Leader, AActor* Goal)
{
	AArenaBotController* const Bot = Cast<AArenaBotController>(&Leader);
	if (Bot)
	{
		Leave(*Bot);
	}
	FArenaSquad& Squad = *Squads.Insert_GetRef(MakeUnique<FArenaSquad>(), 0);
	Squad.Id = NextId++;
	Squad.Team = Team;
	Squad.Leader = &Leader;
	if (Bot)
	{
		Squad.Bots.Add(Bot);
	}
	SetGoal(Squad, Goal);
	return Squad;
}

void UArenaSquads::Join(FArenaSquad& Squad, AArenaBotController& Bot)
{
	if (Squad.Bots.Contains(&Bot))
	{
		return;
	}
	const int32 Id = Squad.Id;
	Leave(Bot);
	if (FArenaSquad* const Its = FindById(Id))
	{
		Its->Bots.Insert(&Bot, 0);
		Bot.NoteNewSquad();
	}
}

void UArenaSquads::Leave(AArenaBotController& Bot)
{
	for (int32 i = Squads.Num() - 1; i >= 0; --i)
	{
		FArenaSquad& Squad = *Squads[i];
		if (Squad.Bots.Remove(&Bot) == 0)
		{
			continue;
		}
		Squad.Finals.Remove(&Bot);
		if (Squad.Bots.IsEmpty())
		{
			Squads.RemoveAt(i);
		}
		else if (Squad.Leader == &Bot)
		{
			PickLeader(Squad);
		}
	}
}

void UArenaSquads::PickLeader(FArenaSquad& Squad)
{
	Squad.Leader = nullptr;
	for (const TWeakObjectPtr<AArenaBotController>& Bot : Squad.Bots)
	{
		const AArenaPlayerState* const PS = Bot.IsValid() ? Bot->GetPlayerState<AArenaPlayerState>() : nullptr;
		if (PS && !PS->bEliminated)
		{
			Squad.Leader = Bot.Get();
			return;
		}
	}
}

void UArenaSquads::Merge(FArenaSquad& From, FArenaSquad& Into)
{
	if (&From != &Into)
	{
		for (const TWeakObjectPtr<AArenaBotController>& Bot : TArray<TWeakObjectPtr<AArenaBotController>>(From.Bots))
		{
			if (Bot.IsValid())
			{
				Join(Into, *Bot); // (the last one takes From with it)
			}
		}
	}
}

void UArenaSquads::Lead(AController& Its)
{
	const AArenaBotController* const Bot = Cast<AArenaBotController>(&Its);
	FArenaSquad* const Squad = Bot ? const_cast<FArenaSquad*>(Find(Bot)) : nullptr;
	if (Squad && !Squad->IsLedByPlayer())
	{
		Squad->Leader = &Its;
	}
}

bool UArenaSquads::PutOnDefense(AArenaBotController& Bot)
{
	UArenaGameRules* const Rules = GetRules();
	const int32 Team = UArenaGameRules::GetTeamOf(&Bot);
	AActor* const Goal = Rules ? Rules->PickSquadGoal(*this, Team, nullptr, EArenaSquadPick::Defense) : nullptr;
	if (!Goal)
	{
		return false;
	}
	if (FArenaSquad* const Defenders = GetDefenders(Team, Goal))
	{
		const int32 Most = Rules->GetDefenseSize();
		if (Most <= 0 || Defenders->Bots.Num() < Most)
		{
			Join(*Defenders, Bot);
			return true;
		}
		FArenaSquad* const Spare = FindById(SpareSquad[Team]);
		if (Spare && Spare->Bots.Num() < Most)
		{
			Join(*Spare, Bot);
		}
		else
		{
			SpareSquad[Team] = Create(Team, Bot, nullptr).Id;
			Bot.NoteNewSquad();
		}
		return true;
	}
	FArenaSquad& Squad = Create(Team, Bot, Goal);
	Squad.bDefending = Rules->KeepsDefending();
	DefenseSquads[Team].Add(Goal, Squad.Id);
	Bot.NoteNewSquad();
	return true;
}

void UArenaSquads::PutOnOffense(AArenaBotController& Bot)
{
	UArenaGameRules* const Rules = GetRules();
	const int32 Team = UArenaGameRules::GetTeamOf(&Bot);
	FArenaSquad* const Attackers = FindById(AttackSquad[Team]);
	if (Attackers && Attackers->Bots.Num() < Rules->GetSquadSize())
	{
		Join(*Attackers, Bot);
		return;
	}
	AttackSquad[Team] = Create(Team, Bot, Rules->PickSquadGoal(*this, Team, nullptr, EArenaSquadPick::Attack)).Id;
	Bot.NoteNewSquad();
}

void UArenaSquads::PutOnFreelance(AArenaBotController& Bot)
{
	UArenaGameRules* const Rules = GetRules();
	const int32 Team = UArenaGameRules::GetTeamOf(&Bot);
	FArenaSquad* const Free = GetFreelance(Team);
	if (Free && Free->Bots.Num() < Rules->GetSquadSize())
	{
		Join(*Free, Bot);
		return;
	}
	FArenaSquad& Squad = Create(Team, Bot, Rules->PickSquadGoal(*this, Team, nullptr, EArenaSquadPick::Freelance));
	Squad.bFreelance = true;
	FreelanceSquad[Team] = Squad.Id;
	Bot.NoteNewSquad();
}

void UArenaSquads::SetOrders(AArenaBotController& Bot, EOrder Order, AController* Giver)
{
	UArenaGameRules* const Rules = GetRules();
	if (!Rules || !Of(Bot))
	{
		return;
	}
	const int32 Team = UArenaGameRules::GetTeamOf(&Bot);
	if ((Order == EOrder::Follow || Order == EOrder::Hold) && Giver)
	{
		const FArenaSquad* Its = nullptr;
		for (const TUniquePtr<FArenaSquad>& Squad : Squads)
		{
			Its = Squad->Team == Team && Squad->Leader == Giver ? Squad.Get() : Its;
		}
		if (Its || IsPlayer(Giver))
		{
			Join(Its ? *const_cast<FArenaSquad*>(Its) : Create(Team, *Giver, nullptr), Bot);
		}
	}
	else if (Order == EOrder::Freelance)
	{
		PutOnFreelance(Bot);
	}
	else if (AActor* const Goal = Rules->GetOrderedGoal(Order))
	{
		for (const TUniquePtr<FArenaSquad>& Squad : Squads)
		{
			if (Squad->Team == Team && Squad->Goal == Goal && !Squad->IsLedByPlayer() && !Squad->bFreelance)
			{
				Join(*Squad, Bot);
				return;
			}
		}
		Create(Team, Bot, Goal);
		Bot.NoteNewSquad();
	}
	else if (!Rules->SidesAreFixed() && (Order == EOrder::Defend || Order == EOrder::Attack))
	{
		if (Order == EOrder::Attack || !PutOnDefense(Bot))
		{
			PutOnOffense(Bot);
		}
	}
}

void UArenaSquads::Reset()
{
	Squads.Reset();
	for (int32 Team = 0; Team < 2; ++Team)
	{
		DefenseSquads[Team].Reset();
		AttackSquad[Team] = FreelanceSquad[Team] = SpareSquad[Team] = OrderOffset[Team] = 0;
	}
}

// ---------------------------------------------------------------------------------------------
// What they are after
// ---------------------------------------------------------------------------------------------

FArenaSquad* UArenaSquads::GetFreelance(int32 Team) const
{
	return Team == 0 || Team == 1 ? FindById(FreelanceSquad[Team]) : nullptr;
}

FArenaSquad* UArenaSquads::GetDefenders(int32 Team, const AActor* Goal) const
{
	const int32* const Id = Team == 0 || Team == 1 ? DefenseSquads[Team].Find(const_cast<AActor*>(Goal)) : nullptr;
	return Id ? FindById(*Id) : nullptr;
}

int32 UArenaSquads::CountDefenders(int32 Team, const AActor* Goal) const
{
	const FArenaSquad* const Squad = GetDefenders(Team, Goal);
	return Squad ? Squad->Bots.Num() + (Squad->IsLedByPlayer() ? 1 : 0) : 0;
}

EArenaSquadOrders UArenaSquads::GetOrders(const FArenaSquad& Squad) const
{
	const UArenaGameRules* const Rules = GetRules();
	return Squad.IsLedByPlayer() ? EArenaSquadOrders::Human : Rules ? Rules->GetOrdersOfSquad(*this, Squad) : EArenaSquadOrders::Attack;
}

void UArenaSquads::SetGoal(FArenaSquad& Squad, AActor* Goal)
{
	const UArenaGameRules* const Rules = GetRules();
	const int32 Team = Squad.Team;
	if (Squad.Goal == Goal && !Goal)
	{
		return;
	}
	const bool bNew = Squad.Goal != Goal;
	if (bNew && Squad.Goal.IsValid() && GetDefenders(Team, Squad.Goal.Get()) == &Squad)
	{
		DefenseSquads[Team].Remove(Squad.Goal);
	}
	Squad.Goal = Goal;
	if (!Goal || !Rules)
	{
		return;
	}
	TArray<FArenaSquadGoal> Goals;
	Rules->GetSquadGoals(Goals);
	const FArenaSquadGoal* const Its = Goals.FindByPredicate([Goal](const FArenaSquadGoal& G) { return G.Actor == Goal; });
	if (Its && Its->Defender == Team && !GetDefenders(Team, Goal))
	{
		DefenseSquads[Team].Add(Goal, Squad.Id);
	}
	if (bNew)
	{
		PickPath(Squad, true);
		Retask(Squad);
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("Squad %d of team %d (%d bots, led by %s) goes for %s"), Squad.Id, Team, Squad.Bots.Num(),
			Squad.Leader.IsValid() && Squad.Leader->PlayerState ? *Squad.Leader->PlayerState->GetPlayerName() : TEXT("nobody"), *Goal->GetName());
	}
}

void UArenaSquads::Retask(FArenaSquad& Squad) const
{
	for (const TWeakObjectPtr<AArenaBotController>& Bot : Squad.Bots)
	{
		if (Bot.IsValid())
		{
			Bot->NoteNewSquad();
		}
	}
}

void UArenaSquads::FindNewGoal(FArenaSquad& Squad)
{
	UArenaGameRules* const Rules = GetRules();
	if (!Rules || Squad.IsLedByPlayer())
	{
		return;
	}
	const int32 Team = Squad.Team;
	const EArenaSquadOrders Orders = GetOrders(Squad);
	AActor* Goal = nullptr;
	if (Squad.bFreelance)
	{
		Goal = Rules->PickSquadGoal(*this, Team, &Squad, EArenaSquadPick::Freelance);
	}
	else if (Orders == EArenaSquadOrders::Attack)
	{
		Goal = Rules->PickSquadGoal(*this, Team, &Squad, EArenaSquadPick::Attack);
	}
	if (!Goal)
	{
		Goal = Rules->PickSquadGoal(*this, Team, &Squad, EArenaSquadPick::Defense);
		if (FArenaSquad* const Defenders = Goal ? GetDefenders(Team, Goal) : nullptr; Defenders && Defenders != &Squad)
		{
			AActor* const Other = Orders == EArenaSquadOrders::Attack ? nullptr : Rules->PickSquadGoal(*this, Team, &Squad, EArenaSquadPick::Attack);
			if (!Other)
			{
				Merge(Squad, *Defenders);
				return;
			}
			Goal = Other;
		}
	}
	if (!Goal && (Squad.bFreelance || Orders == EArenaSquadOrders::Defend))
	{
		Goal = Rules->PickSquadGoal(*this, Team, &Squad, EArenaSquadPick::Attack);
	}
	SetGoal(Squad, Goal);
}

AActor* UArenaSquads::GetGoalOf(AArenaBotController& Bot)
{
	const FArenaSquad* const Squad = Of(Bot);
	if (!Squad || !Squad->IsLedByPlayer())
	{
		return Squad ? Squad->Goal.Get() : nullptr;
	}
	AActor* const Goal = GetRules()->PickSquadGoal(*this, Squad->Team, Squad, EArenaSquadPick::Attack);
	return Goal && IsNear(Bot, *Goal) ? Goal : nullptr;
}

AController* UArenaSquads::GetLeaderToFollow(AArenaBotController& Bot)
{
	const FArenaSquad* const Squad = Of(Bot);
	AController* const Leader = Squad ? Squad->Leader.Get() : nullptr;
	return Leader && Leader != &Bot && Leader->GetPawn() && (Squad->IsLedByPlayer() || !Squad->Goal.IsValid()) ? Leader : nullptr;
}

void UArenaSquads::WarnOf(int32 Team, AActor& Goal, AController* Attacker)
{
	AArenaCharacter* const Its = Attacker ? Cast<AArenaCharacter>(Attacker->GetPawn()) : nullptr;
	bool bDefended = false;
	for (const TUniquePtr<FArenaSquad>& Squad : Squads)
	{
		if (Squad->Team == Team && Squad->Goal == &Goal)
		{
			bDefended = true;
			AddEnemy(*Squad, Its);
		}
	}
	if (UArenaGameRules* const Rules = bDefended ? nullptr : GetRules())
	{
		for (const TUniquePtr<FArenaSquad>& Squad : Squads)
		{
			if (Squad->Team == Team && (GetOrders(*Squad) == EArenaSquadOrders::Defend || Squad->bFreelanceDefend) && Rules->CanLeaveSquadGoal(Squad->Goal.Get()))
			{
				SetGoal(*Squad, &Goal);
				AddEnemy(*Squad, Its);
				return;
			}
		}
	}
}

void UArenaSquads::Tick(float DeltaSeconds)
{
	UArenaGameRules* const Rules = GetRules();
	const float Now = GetWorld()->GetTimeSeconds();
	if (!Rules || Now < NextCheck)
	{
		return;
	}
	NextCheck = Now + 0.25f;
	// who has left, or plays for the others now (TeamAI.RemoveFromTeam)
	for (int32 i = Squads.Num() - 1; i >= 0; --i)
	{
		FArenaSquad& Squad = *Squads[i];
		const int32 Team = Squad.Team;
		Squad.Bots.RemoveAll([Team](const TWeakObjectPtr<AArenaBotController>& Bot) { return !Bot.IsValid() || UArenaGameRules::GetTeamOf(Bot.Get()) != Team; });
		if (Squad.Bots.IsEmpty())
		{
			Squads.RemoveAt(i);
			continue;
		}
		const AController* const Leader = Squad.Leader.Get();
		const AArenaPlayerState* const PS = Leader ? Leader->GetPlayerState<AArenaPlayerState>() : nullptr;
		if (!PS || PS->Team != Team || PS->IsOnlyASpectator() || (IsPlayer(Leader) ? false : PS->bEliminated || !Squad.Bots.Contains(Cast<AArenaBotController>(Leader))))
		{
			const bool bWasPlayer = IsPlayer(Leader) || Squad.Leader.IsStale();
			PickLeader(Squad);
			if (bWasPlayer)
			{
				SetGoal(Squad, Rules->PickSquadGoal(*this, Team, &Squad, EArenaSquadPick::Attack));
			}
		}
		for (TWeakObjectPtr<AArenaCharacter>& Enemy : Squad.Enemies)
		{
			if (!Enemy.IsValid() || Enemy->IsDead())
			{
				Enemy = nullptr;
			}
		}
	}
	Rules->ReviseSquads(*this);
	if (Now >= NextReview)
	{
		NextReview = Now + 5.f;
		for (int32 Team = 0; Team < 2; ++Team)
		{
			if (FArenaSquad* const Free = GetFreelance(Team))
			{
				Rules->ReassessSquad(*this, *Free);
			}
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Where they go
// ---------------------------------------------------------------------------------------------

bool UArenaSquads::IsNear(const AArenaBotController& Bot, const AActor& Goal) const
{
	const APawn* const Its = Bot.GetPawn();
	const UArenaGameRules* const Rules = GetRules();
	if (!Its || !Rules)
	{
		return false;
	}
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaSquadNear), false, Its);
	Query.AddIgnoredActor(&Goal);
	const FVector Place = Rules->GetSquadPlace(Goal) + FVector(0.0, 0.0, 100.0), Eyes = Its->GetPawnViewLocation();
	return FVector::Dist(Its->GetActorLocation(), Place) < BaseRadius && !GetWorld()->LineTraceTestByChannel(Eyes, Place, ECC_Visibility, Query);
}

bool UArenaSquads::IsCloseToLeader(const AArenaBotController& Bot, const AController& Leader) const
{
	const APawn* const Its = Bot.GetPawn();
	const APawn* const Other = Leader.GetPawn();
	if (!Its || !Other)
	{
		return true;
	}
	if (const AArenaONS_Vehicle* const Vehicle = Cast<AArenaONS_Vehicle>(Other); Vehicle && Its->IsA<AArenaCharacter>() && Vehicle->GetFreeSeat() > 0)
	{
		return false;
	}
	if (FVector::Dist(Its->GetActorLocation(), Other->GetActorLocation()) > FormationSize)
	{
		return false;
	}
	// (WalkingPct 0.4 of GroundSpeed 440)
	return Other->GetVelocity().Size() <= 0.4 * 440.0 * Scale && Bot.LineOfSightTo(Other, Its->GetPawnViewLocation());
}

void UArenaSquads::PickPath(FArenaSquad& Squad, bool bForAll)
{
	Squad.Path = INDEX_NONE;
	Squad.PathTag = NAME_None;
	if (bForAll)
	{
		Squad.Finals.Reset();
	}
	const UArenaGameRules* const Rules = GetRules();
	const AActor* const Goal = Squad.Goal.Get();
	AArenaBotController* const Any = Squad.Bots.Num() ? Squad.Bots[0].Get() : nullptr;
	if (!Goal || !Any || !Rules)
	{
		return;
	}
	const TArray<FPath> Paths = ArenaUE2World::GetAssaultPaths(GetWorld());
	const FVector Place = Rules->GetSquadPlace(*Goal);
	TArray<int32> First;
	for (int32 i = 0; i < Paths.Num(); ++i)
	{
		const FPath& Path = Paths[i];
		if (Path.bEnabled && Path.bFirst && !Path.bReturnOnly && Path.bHasObjective && FVector::Dist(Path.ObjectiveLocation, Place) < SameGoal && FindOnGraph(Any->GetNavGraph(), Path.Location).IsSet())
		{
			First.Add(i);
		}
	}
	Squad.Path = PickByPriority(Paths, First, Any->GetRandomStream());
	Squad.PathTag = Paths.IsValidIndex(Squad.Path) ? PickTag(Paths[Squad.Path]) : NAME_None;
}

bool UArenaSquads::GetWay(AArenaBotController& Bot, FVector& OutPlace)
{
	FArenaSquad* const Squad = const_cast<FArenaSquad*>(Find(&Bot));
	const AActor* const Goal = Squad ? Squad->Goal.Get() : nullptr;
	const APawn* const Its = Bot.GetPawn();
	if (!Goal || !Its || Bot.GoesStraight() || Squad->Finals.Contains(&Bot) || IsNear(Bot, *Goal))
	{
		return false;
	}
	if (Squad->Path == INDEX_NONE)
	{
		PickPath(*Squad, false);
	}
	const TArray<FPath> Paths = ArenaUE2World::GetAssaultPaths(GetWorld());
	if (!Paths.IsValidIndex(Squad->Path))
	{
		return false;
	}
	const FPath& Path = Paths[Squad->Path];
	const FVector Here = FindOnGraph(Bot.GetNavGraph(), Path.Location).Get(Path.Location);
	if (FVector::Dist2D(Its->GetActorLocation(), Here) < 250.0 && FMath::Abs(Its->GetActorLocation().Z - Here.Z) < 250.0)
	{
		// The first one there takes them all on to the next: their GatherThreshold is below 1, and then SquadAI waits for nobody.
		// AssaultPath.FindNextPath
		TArray<int32> Next;
		for (int32 i = 0; i < Paths.Num(); ++i)
		{
			const FPath& Other = Paths[i];
			if (!Other.bEnabled || Other.bReturnOnly || !Other.bHasObjective || Other.Position <= Path.Position || Other.ObjectiveLocation != Path.ObjectiveLocation || !HasTag(Other, Squad->PathTag)
				|| !FindOnGraph(Bot.GetNavGraph(), Other.Location).IsSet())
			{
				continue;
			}
			if (Next.Num() && Other.Position < Paths[Next[0]].Position)
			{
				Next.Reset();
			}
			if (Next.IsEmpty() || Other.Position == Paths[Next[0]].Position)
			{
				Next.Add(i);
			}
		}
		Squad->Path = PickByPriority(Paths, Next, Bot.GetRandomStream());
		if (Squad->Path == INDEX_NONE)
		{
			Squad->Finals.Append(Squad->Bots);
			return false;
		}
	}
	OutPlace = FindOnGraph(Bot.GetNavGraph(), Paths[Squad->Path].Location).Get(Paths[Squad->Path].Location);
	return true;
}

bool UArenaSquads::PickReturnPath(AArenaBotController& Bot, const FVector& ObjectivePlace, int32& OutPath, FName& OutTag, FVector& OutPlace) const
{
	OutPath = INDEX_NONE;
	if (Bot.GetRandomStream().FRand() < 0.2f)
	{
		return false;
	}
	const TArray<FPath> Paths = ArenaUE2World::GetAssaultPaths(GetWorld());
	TArray<int32> Last;
	for (int32 i = 0; i < Paths.Num(); ++i)
	{
		const FPath& Path = Paths[i];
		if (Path.bEnabled && Path.bLast && !Path.bNoReturn && Path.bHasObjective && FVector::Dist(Path.ObjectiveLocation, ObjectivePlace) < SameGoal && FindOnGraph(Bot.GetNavGraph(), Path.Location).IsSet())
		{
			Last.Add(i);
		}
	}
	OutPath = PickByPriority(Paths, Last, Bot.GetRandomStream());
	if (OutPath == INDEX_NONE)
	{
		return false;
	}
	OutTag = PickTag(Paths[OutPath]);
	OutPlace = FindOnGraph(Bot.GetNavGraph(), Paths[OutPath].Location).Get(Paths[OutPath].Location);
	return true;
}

bool UArenaSquads::GetPreviousPath(AArenaBotController& Bot, int32& InOutPath, FName Tag, FVector& OutPlace) const
{
	const TArray<FPath> Paths = ArenaUE2World::GetAssaultPaths(GetWorld());
	if (!Paths.IsValidIndex(InOutPath))
	{
		return false;
	}
	const FPath& Path = Paths[InOutPath];
	TArray<int32> Before;
	for (int32 i = 0; i < Paths.Num(); ++i)
	{
		const FPath& Other = Paths[i];
		// (the nearest before it. The script takes the first that the map's list has; that order is not in our data.)
		if (!Other.bEnabled || Other.bNoReturn || !Other.bHasObjective || Other.Position >= Path.Position || Other.ObjectiveLocation != Path.ObjectiveLocation || !HasTag(Other, Tag)
			|| !FindOnGraph(Bot.GetNavGraph(), Other.Location).IsSet())
		{
			continue;
		}
		if (Before.Num() && Other.Position > Paths[Before[0]].Position)
		{
			Before.Reset();
		}
		if (Before.IsEmpty() || Other.Position == Paths[Before[0]].Position)
		{
			Before.Add(i);
		}
	}
	InOutPath = PickByPriority(Paths, Before, Bot.GetRandomStream());
	if (InOutPath == INDEX_NONE)
	{
		return false;
	}
	OutPlace = FindOnGraph(Bot.GetNavGraph(), Paths[InOutPath].Location).Get(Paths[InOutPath].Location);
	return true;
}

void UArenaSquads::Restarted(AArenaBotController& Bot)
{
	if (FArenaSquad* const Squad = const_cast<FArenaSquad*>(Find(&Bot)))
	{
		Squad->Finals.Remove(&Bot);
	}
}

// ---------------------------------------------------------------------------------------------
// Whom they fight
// ---------------------------------------------------------------------------------------------

bool UArenaSquads::CanFight(const AArenaBotController& Bot, const AArenaCharacter* Its) const
{
	const UArenaGameRules* const Rules = GetRules();
	AArenaCharacter* const Other = const_cast<AArenaCharacter*>(Its);
	const AArenaGameMode* const Game = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	return Rules && IsValid(Other) && !Other->IsDead() && !(Other->GetController() && Game->AreOnSameTeam(const_cast<AArenaBotController*>(&Bot), Other->GetController()))
		&& Rules->GetBotEnemyWeight(const_cast<AArenaBotController*>(&Bot), Other) < TNumericLimits<float>::Max();
}

void UArenaSquads::AddEnemy(FArenaSquad& Squad, AArenaCharacter* Its)
{
	if (!IsValid(Its) || Its->IsDead() || Algo::Find(Squad.Enemies, Its))
	{
		return;
	}
	for (TWeakObjectPtr<AArenaCharacter>& Place : Squad.Enemies)
	{
		if (!Place.IsValid())
		{
			Place = Its;
			return;
		}
	}
	for (TWeakObjectPtr<AArenaCharacter>& Place : Squad.Enemies)
	{
		if (!Squad.Bots.ContainsByPredicate([&Place](const TWeakObjectPtr<AArenaBotController>& Bot) { return Bot.IsValid() && Bot->GetEnemy() == Place.Get(); }))
		{
			Place = Its;
			return;
		}
	}
}

void UArenaSquads::RemoveEnemy(FArenaSquad& Squad, const AArenaCharacter* Its)
{
	for (TWeakObjectPtr<AArenaCharacter>& Place : Squad.Enemies)
	{
		if (Place.Get() == Its)
		{
			Place = nullptr;
		}
	}
}

float UArenaSquads::AssessThreat(const AArenaBotController& Bot, APawn& Its, bool bVisible, const AActor* Current) const
{
	const AArenaCharacter* const Own = Bot.GetArenaPawn();
	AArenaCharacter* const Player = Cast<AArenaCharacter>(&Its);
	const AArenaAS_Turret* const Turret = Cast<AArenaAS_Turret>(&Its);
	const AArenaONS_Vehicle* const Mine = ArenaONS::GetRiddenVehicle(Own);
	const float OwnHealth = Mine ? Mine->GetHealth() : Own->Health;
	const FVector Here = Own->GetActorLocation(), There = Its.GetActorLocation();
	const float Now = GetWorld()->GetTimeSeconds();
	// Bot.RelativeStrength
	const AArenaONS_Vehicle* const Vehicle = Player ? ArenaONS::GetRiddenVehicle(Player) : nullptr;
	const float Health = Vehicle ? Vehicle->GetHealth() : Turret ? Turret->GetHealth() : Player ? Player->Health : 100.f;
	const float Usual = Vehicle ? Vehicle->GetMaxHealth() : Turret ? Turret->GetHealth() / FMath::Max(Turret->GetHealthFraction(), 0.01f) : 100.f;
	float Strength = 0.01f * (0.5f * (Health + Usual) - OwnHealth);
	Strength += (Vehicle ? Vehicle->IsStand() : Player ? Player->IsBerserk() : Turret != nullptr) ? 1.f : 0.f;
	Strength -= (Mine ? Mine->IsStand() : Own->IsBerserk()) ? 1.f : 0.f;
	const AArenaWeapon* const Theirs = Vehicle || !Player ? nullptr : Player->GetCurrentWeapon();
	if (const AArenaWeapon* const Gun = Mine ? nullptr : Own->GetCurrentWeapon())
	{
		const float Rating = GetAIRating(Gun);
		Strength -= 0.5f * (Own->HasDoubleDamage() ? 2.f : 1.f) * Rating;
		Strength += Rating < 0.5f ? (Theirs && GetAIRating(Theirs) > 0.5f ? 0.6f : 0.3f) : 0.f;
	}
	Strength += Theirs ? 0.5f * (Player->HasDoubleDamage() ? 2.f : 1.f) * GetAIRating(Theirs) : 0.f;
	constexpr double TacticalHeight = 320.0 * Scale;
	Strength += There.Z > Here.Z + TacticalHeight ? 0.2f : Here.Z > There.Z + TacticalHeight ? -0.15f : 0.f;

	// SquadAI.AssessThreat
	float Threat = FMath::Clamp(Strength, 0.f, 1.f);
	const double Dist = FVector::Dist(Here, There) / Scale;
	for (const double Near : { 2000.0, 1500.0, 1000.0, 500.0 })
	{
		Threat += Dist < Near ? 0.2f : 0.f;
	}
	Threat += bVisible ? 1.f : 0.f;
	if (const AActor* const Enemy = Current; Enemy && Enemy != &Its && (!Vehicle || Enemy != Vehicle))
	{
		const float Unseen = Now - Bot.GetLastSeenEnemyTime();
		Threat += !bVisible ? -5.f : Unseen > 2.f ? 1.f : 0.f;
		Threat -= Dist > 0.7 * FVector::Dist(Enemy->GetActorLocation(), Here) / Scale ? 0.25f : 0.f;
		Threat -= 0.2f;
		Threat -= Bot.IsHunting() && Strength < 0.2f && Unseen < 2.5f ? 0.3f : 0.f;
	}
	if (!Player)
	{
		return Threat + (bVisible ? 0.3f : 0.f); // (AssaultSquadAI.ModifyThreat: what stands still)
	}
	if (const UArenaGameRules* const Rules = GetRules())
	{
		Threat = Rules->ModifyBotThreat(Bot, *Player, bVisible, Threat);
	}
	return Threat + (Its.IsPlayerControlled() ? 0.25f : 0.f);
}

AArenaCharacter* UArenaSquads::ChooseEnemy(FArenaSquad& Squad, AArenaBotController& Bot, const TArray<AArenaCharacter*>& Visible)
{
	const UArenaGameRules* const Rules = GetRules();
	const AArenaCharacter* const Own = Bot.GetArenaPawn();
	AArenaCharacter* Best = CanFight(Bot, Bot.GetEnemy()) ? Bot.GetEnemy() : nullptr;
	if (!Rules || !Own)
	{
		return Best;
	}
	float Threat = 0.f;
	if (Best)
	{
		const bool bSees = Visible.Contains(Best);
		if ((bSees && Rules->KeepsBotEnemy(Bot, *Best)) || Rules->ModifyBotThreat(Bot, *Best, bSees, 0.f) > 5.f)
		{
			return Best;
		}
		Threat = AssessThreat(Bot, *Best, bSees, Bot.GetEnemy());
	}
	for (const TWeakObjectPtr<AArenaCharacter>& Item : Squad.Enemies)
	{
		AArenaCharacter* const Its = Item.Get();
		if (Its == Best || !CanFight(Bot, Its))
		{
			continue;
		}
		const bool bSees = Visible.Contains(Its)
			|| (Best && FVector::Dist(Its->GetActorLocation(), Own->GetActorLocation()) < 1500.0 * Scale && Bot.LineOfSightTo(Its, Own->GetPawnViewLocation()));
		const float Other = AssessThreat(Bot, *Its, bSees, Bot.GetEnemy());
		if (!Best || Other > Threat)
		{
			Best = Its;
			Threat = Other;
		}
	}
	return Best;
}

AArenaCharacter* UArenaSquads::LoseEnemy(FArenaSquad& Squad, AArenaBotController& Bot)
{
	const UArenaGameRules* const Rules = GetRules();
	AArenaCharacter* const Lost = Bot.GetEnemy();
	if (CanFight(Bot, Lost))
	{
		if (Rules->KeepsBotEnemy(Bot, *Lost))
		{
			return Lost;
		}
		const float Now = GetWorld()->GetTimeSeconds();
		for (const TWeakObjectPtr<AArenaBotController>& Mate : Squad.Bots)
		{
			if (Mate.IsValid() && Mate != &Bot && Mate->GetEnemy() == Lost && Now - Mate->GetLastSeenEnemyTime() <= 5.f)
			{
				return Lost;
			}
		}
	}
	RemoveEnemy(Squad, Lost);
	return nullptr;
}
