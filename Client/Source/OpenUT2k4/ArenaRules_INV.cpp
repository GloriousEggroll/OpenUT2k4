#include "ArenaRules_INV.h"
#include "OpenUT2k4.h"
#include "ArenaINV_Monster.h"
#include "ArenaINV_MonsterController.h"
#include "ArenaINV_WaveState.h"
#include "ArenaGameMode.h"
#include "ArenaGameState.h"
#include "ArenaPlayerState.h"
#include "ArenaPlayerController.h"
#include "ArenaBotController.h"
#include "ArenaCharacter.h"
#include "ArenaLevelBuilder.h"
#include "ArenaMessages.h"
#include "ArenaNavGraph.h"
#include "ArenaHUD.h"
#include "ArenaArtHUD.h"
#include "ArenaHudFonts.h"
#include "ArenaWeapons.h"
#include "ArenaFX.h"
#include "ArenaUE2World.h"
#include "ArenaWorldZones.h"
#include "Algo/Count.h"
#include "Net/UE2NetActors.h"
#include "ArenaAssets.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/PlayerStart.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/World.h"
#include "Engine/Canvas.h"
#include "EngineUtils.h"

ARENA_REGISTER_RULES(UArenaRules_INV, "INV", "Invasion");

namespace ArenaINVRules
{
	constexpr float StragglerTime = 16.f;

	const FLinearColor WaveColor(0.55f, 1.f, 0.25f);
	const FLinearColor BossColor(1.f, 0.35f, 0.1f);
	const FLinearColor DangerColor(1.f, 0.3f, 0.25f);

	/** Line of sight from a player's eye to a point (world geometry only). */
	bool IsPointVisible(const UWorld* World, const FVector& Eye, const FVector& Point)
	{
		FCollisionQueryParams Q(SCENE_QUERY_STAT(INVSpawnVis), false);
		FCollisionResponseParams RP;
		RP.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
		RP.CollisionResponse.SetResponse(ECC_PhysicsBody, ECR_Ignore);
		return !World->LineTraceTestByChannel(Eye, Point, ECC_Visibility, Q, RP);
	}

	/** True if a capsule of this size fits at Center. */
	bool CapsuleFits(const UWorld* World, const FVector& Center, float Radius, float HalfHeight)
	{
		FCollisionQueryParams Q(SCENE_QUERY_STAT(INVSpawnFit), false);
		return !World->OverlapBlockingTestByChannel(Center, FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(Radius, HalfHeight), Q);
	}
}

// =============================================================================================
// Identity / options
// =============================================================================================

FString UArenaRules_INV::GetGoalText(int32 Goal) const
{
	return Goal > 0 ? FString::Printf(TEXT("Survive %d waves"), Goal) : FString();
}

int32 UArenaRules_INV::GetNumWaves() const
{
	const int32 Goal = GetGoalScore();
	return Goal > 0 ? Goal : GetDefaultGoalScore();
}

bool UArenaRules_INV::IsMonsterController(const AController* C)
{
	return C && C->IsA<AArenaINV_MonsterController>();
}

void UArenaRules_INV::InitRules(AArenaGameMode* InGameMode, const FString& Options)
{
	Super::InitRules(InGameMode, Options);
	WaveDelay = FMath::Clamp(UGameplayStatics::GetIntOption(Options, TEXT("WaveDelay"), 14), 3, 90);
	StartWaveOption = FMath::Max(1, UGameplayStatics::GetIntOption(Options, TEXT("StartWave"), 1));
}

// =============================================================================================
// Level / spawn candidates
// =============================================================================================

bool UArenaRules_INV::OnLevelBuilt(AArenaLevelBuilder* Builder)
{
	UWorld* World = GetWorld();
	if (!Builder || !World)
	{
		return false;
	}

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	WaveState = World->SpawnActor<AArenaINV_WaveState>(AArenaINV_WaveState::StaticClass(), FTransform::Identity, Params);

	SpawnFloors.Reset();
	// Invasion.RatePlayerStart: at every navigation point but the small ones (of those only where players start), and not in water
	Spots.Reset();
	const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(World);
	for (const TCHAR* const List : { TEXT("player_starts"), TEXT("path_nodes"), TEXT("jump_spots"), TEXT("other_nav_points"), TEXT("lifts"), TEXT("jump_pads") })
	{
		for (const FArenaRawMarker& M : Builder->GetRawMarkers(List))
		{
			const AArenaPhysicsVolume* const In = Zones ? Zones->GetPhysicsVolumeAt(M.Location) : nullptr;
			if (!M.IsA(TEXT("NavigationPoint")) || (M.IsA(TEXT("SmallNavigationPoint")) && !M.IsA(TEXT("PlayerStart"))) || (In && In->bWaterVolume))
			{
				continue;
			}
			FSpot& Spot = Spots.AddDefaulted_GetRef();
			double Height = 43.0;
			M.GetNumberProperty(TEXT("CollisionHeight"), Height);
			Spot.Place = M.Location;
			Spot.Yaw = float(M.Rotation.Yaw);
			Spot.Height = float(Height * ArenaUE2World::Scale);
			if (FVector Floor; Builder->TraceFloor(M.Location + FVector(0.f, 0.f, 40.f), 400.f, Floor))
			{
				SpawnFloors.Add(Floor);
			}
		}
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Invasion: level %s - %d places for monsters"), *Builder->GetBuiltLayoutId(), Spots.Num());
	return true;
}

void UArenaRules_INV::GetNavHints(TArray<FVector>& OutPoints) const
{
	// A sample of the spawn spots so monsters appearing there are on the graph
	const int32 Step = FMath::Max(1, SpawnFloors.Num() / 48);
	for (int32 i = 0; i < SpawnFloors.Num(); i += Step)
	{
		OutPoints.Add(SpawnFloors[i] + FVector(0.f, 0.f, 10.f));
	}
}

void UArenaRules_INV::GatherSpawnCandidates()
{
	bCandidatesGathered = true;
	const AArenaLevelBuilder* const Builder = GetLevelBuilder();
	if (Spots.Num() > 0 || !Builder)
	{
		return;
	}
	// A level of ours: where players start, and everywhere on the bots' network of ways
	const auto Add = [this](const FVector& Floor, double Yaw)
	{
		FSpot& Spot = Spots.AddDefaulted_GetRef();
		Spot.Place = Floor + FVector(0.0, 0.0, Spot.Height + 6.0);
		Spot.Yaw = float(Yaw);
	};
	for (const APlayerStart* const Start : Builder->GetPlayerStarts())
	{
		if (FVector Floor; Start && Builder->TraceFloor(Start->GetActorLocation(), 400.f, Floor))
		{
			Add(Floor, Start->GetActorRotation().Yaw);
		}
	}
	if (const AArenaNavGraph* const Nav = GetNavGraph())
	{
		const TArray<FArenaNavNode>& Nodes = Nav->GetNodes();
		const int32 Step = FMath::Max(1, Nodes.Num() / 120);
		for (int32 i = 0; i < Nodes.Num(); i += Step)
		{
			Add(Nodes[i].Location - FVector(0.f, 0.f, ArenaTuning::CapsuleHalfHeight), FMath::FRandRange(-180.0, 180.0));
		}
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Invasion: %d places for monsters"), Spots.Num());
}

void UArenaRules_INV::InitGameState(AArenaGameState* GS)
{
	if (WaveState)
	{
		WaveState->NumWaves = GetNumWaves();
	}
}

void UArenaRules_INV::OnStartPlay()
{
	GatherSpawnCandidates();
	UpdateWaveState();
}

void UArenaRules_INV::OnMatchStart()
{
	Phase = EWavePhase::Countdown;
	Wave = FMath::Clamp(StartWaveOption, 1, GetNumWaves()) - 1;
	SecondsLeft = WaveDelay + 1;
	bRefilled = bFallenBack = false;
	bNextWaveBoss = ArenaINV::GetWave(Wave + 1).Types.Contains(EArenaINVMonsterType::Cindermaw);
	NextSecond = GetWorld()->GetTimeSeconds() + GetSecond();
	if (GameMode)
	{
		GameMode->BroadcastCenterMessage(TEXT("Hold the arena - the swarm is coming"), ArenaINVRules::WaveColor, 3.f);
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Invasion: match started, %d waves"), GetNumWaves());
}

void UArenaRules_INV::OnMatchEnd(const FString& WinnerText, int32 WinningTeam, APlayerState* WinningPlayer)
{
	Phase = EWavePhase::Done;
	UE_LOG(LogOpenUT2k4, Log, TEXT("Invasion: match over after wave %d (%d monsters slain) - %s"), Wave, TotalKills, *WinnerText);
	UpdateWaveState();
}

void UArenaRules_INV::OnPlayerJoined(AController* Controller)
{
	if (AArenaPlayerState* PS = Controller ? Controller->GetPlayerState<AArenaPlayerState>() : nullptr)
	{
		PS->Lives = 1;
		PS->bEliminated = false;
	}
}

// =============================================================================================
// Team helpers
// =============================================================================================

void UArenaRules_INV::GetTeamControllers(TArray<AController*>& Out) const
{
	const AArenaGameState* GS = GetGameState();
	if (!GS)
	{
		return;
	}
	for (APlayerState* PS : GS->PlayerArray)
	{
		AController* C = PS ? Cast<AController>(PS->GetOwner()) : nullptr;
		if (C && !IsMonsterController(C) && !PS->IsOnlyASpectator())
		{
			Out.Add(C);
		}
	}
}

int32 UArenaRules_INV::CountAlivePlayers(int32* OutTotal) const
{
	TArray<AController*> Team;
	GetTeamControllers(Team);
	int32 Alive = 0;
	for (AController* C : Team)
	{
		const AArenaCharacter* P = Cast<AArenaCharacter>(C->GetPawn());
		if (P && P->IsAlive())
		{
			++Alive;
		}
	}
	if (OutTotal)
	{
		*OutTotal = Team.Num();
	}
	return Alive;
}

int32 UArenaRules_INV::CountPeople() const
{
	TArray<AController*> Team;
	GetTeamControllers(Team);
	return int32(Algo::CountIf(Team, [](const AController* C) { return C->IsA<APlayerController>(); }));
}

float UArenaRules_INV::GetDifficulty() const
{
	return (GameMode ? float(GameMode->GetBotSkill()) : 3.f) + ExtraDifficulty;
}

// =============================================================================================
// Waves
// =============================================================================================

void UArenaRules_INV::StartWave(int32 NewWave)
{
	const double Now = GetWorld()->GetTimeSeconds();
	RespawnFallenPlayers(); // (whoever fell after the others came back)

	// Invasion.SetupWave, SetupRandomWave
	Wave = NewWave;
	Phase = EWavePhase::Active;
	Current = ArenaINV::GetWave(Wave);
	int32 Total = 0;
	CountAlivePlayers(&Total);
	const int32 People = CountPeople();
	const float Difficulty = GetDifficulty(), Few = (FMath::Min(Difficulty, 7.f) + 3.f) / 10.f, Many = People > 4 ? float(FMath::Min(People / 4, 2)) : 1.f;
	float Most = float(Current.MaxMonsters);
	if (Wave > ArenaINV::NumWaves)
	{
		Most = Most * (People > 4 ? Many : Few) + 1.f;
		ExtraDifficulty += 0.5f;
	}
	else
	{
		Most *= (Total <= 2 ? Few : 1.f) * Many;
		WaveTotal = 0;
	}
	MaxAlive = FMath::Max(1, int32(Most));
	WaveSkill = Difficulty + Current.Skill;
	WaveEnd = Now + Current.Seconds;
	LastKillTime = WaveStartTime = Now;

	TArray<AController*> Team;
	GetTeamControllers(Team);
	for (AController* C : Team)
	{
		if (AArenaPlayerState* PS = C->GetPlayerState<AArenaPlayerState>())
		{
			PS->Lives = 1;
			PS->bEliminated = false;
		}
	}

	const bool bBoss = Current.Types.Num() > 0 && Current.Types[0] == EArenaINVMonsterType::Cindermaw; // (nobody but them)
	if (GameMode)
	{
		GameMode->BroadcastCenterMessage(bBoss ? FString::Printf(TEXT("Wave %d - the Cindermaws approach!"), Wave) : FString::Printf(TEXT("Wave %d"), Wave),
			bBoss ? ArenaINVRules::BossColor : ArenaINVRules::WaveColor, 3.f, bBoss ? TEXT("S_Flag_Taken") : TEXT("S_Spree"));
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Invasion: wave %d / %d started - %d monsters at a time for %.0f s, skill %.1f"), Wave, GetNumWaves(), MaxAlive, Current.Seconds, WaveSkill);
}

void UArenaRules_INV::FinishWave()
{
	UE_LOG(LogOpenUT2k4, Log, TEXT("Invasion: wave %d over after %.0f s, %d monsters came"), Wave, GetWorld()->GetTimeSeconds() - WaveStartTime, WaveTotal);
	Phase = EWavePhase::Countdown;
	SecondsLeft = WaveDelay + 1;
	bRefilled = bFallenBack = false;
	bNextWaveBoss = ArenaINV::GetWave(Wave + 1).Types.Contains(EArenaINVMonsterType::Cindermaw);
	if (GameMode && Wave < GetNumWaves())
	{
		GameMode->BroadcastCenterMessage(FString::Printf(TEXT("Wave %d cleared!"), Wave), ArenaINVRules::WaveColor, 3.f, TEXT("S_Flag_Captured"));
	}
}

void UArenaRules_INV::OnSecond()
{
	// Invasion, state MatchInProgress: Timer
	UWorld* const World = GetWorld();
	const double Now = World->GetTimeSeconds();
	if (UE_LOG_ACTIVE(LogOpenUT2k4, Verbose))
	{
		int32 Num = 0;
		for (const TWeakObjectPtr<AArenaINV_Monster>& Weak : Monsters)
		{
			const AArenaINV_MonsterController* const Mind = Weak.IsValid() ? Cast<AArenaINV_MonsterController>(Weak->GetController()) : nullptr;
			Num += Mind && Cast<AArenaINV_Monster>(Mind->GetEnemy()) ? 1 : 0;
		}
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("Invasion: t=%.2f wave %d alive %d onothers %d spawned %d max %d end %.2f"), Now, Wave, Monsters.Num(), Num, WaveTotal, MaxAlive, WaveEnd);
	}
	if (Phase == EWavePhase::Active)
	{
		int32 Total = 0;
		const int32 Alive = CountAlivePlayers(&Total);
		if (WaveEnd - Now < 30.0 && MaxAlive < Current.MaxMonsters && Alive > 1)
		{
			MaxAlive = Current.MaxMonsters;
		}
		if (Now > WaveEnd && WaveTotal >= 2 * MaxAlive)
		{
			if (Now > WaveEnd + 90.0)
			{
				// Who hasn't found anybody for long, and isn't seen either, is dead
				for (const TWeakObjectPtr<AArenaINV_Monster>& Weak : Monsters)
				{
					AArenaINV_Monster* const M = Weak.Get();
					const AArenaINV_MonsterController* const Mind = M ? Cast<AArenaINV_MonsterController>(M->GetController()) : nullptr;
					if (Mind && Now - Mind->GetLastSeenTime() > 30.0 && !IsSeen(*M))
					{
						M->Suicide();
						return;
					}
				}
			}
			if (Monsters.Num() == 0)
			{
				FinishWave();
			}
		}
		else if (Now > NextSpawnTime && Monsters.Num() < MaxAlive)
		{
			AddMonster();
			NextSpawnTime = Now + (Monsters.Num() < 1.5f * Total ? 0.2 : 2.0);
		}
		return;
	}
	if (Phase != EWavePhase::Countdown || Monsters.Num() > 0)
	{
		return;
	}
	if (Wave >= GetNumWaves())
	{
		Phase = EWavePhase::Done;
		const AArenaGameState* const GS = GetGameState();
		const TArray<AArenaPlayerState*> Sorted = GS ? GS->GetSortedPlayers() : TArray<AArenaPlayerState*>();
		GameMode->EndMatch(FString::Printf(TEXT("Invasion repelled! The team survived all %d waves"), Wave), -1, Sorted.Num() > 0 ? Sorted[0] : nullptr);
		return;
	}
	--SecondsLeft;
	if (!bRefilled && SecondsLeft <= 14)
	{
		bRefilled = true;
		RefillAmmo();
	}
	else if (!bFallenBack && SecondsLeft <= 13)
	{
		bFallenBack = true;
		ArenaMessages::Announce(World, TEXT("Next_wave_in"));
		RespawnFallenPlayers();
	}
	if (SecondsLeft <= 1)
	{
		StartWave(Wave + 1);
	}
	else if (SecondsLeft < 12)
	{
		ArenaMessages::CountDown(World, SecondsLeft - 1);
		if (SecondsLeft <= 4)
		{
			GameMode->BroadcastCenterMessage(FString::Printf(TEXT("Wave %d in %d"), Wave + 1, SecondsLeft - 1), FLinearColor::White, 1.f, TEXT("S_Countdown"));
		}
	}
}

void UArenaRules_INV::RefillAmmo() const
{
	TArray<AController*> Team;
	GetTeamControllers(Team);
	for (const AController* const C : Team)
	{
		if (const AArenaCharacter* const P = Cast<AArenaCharacter>(C->GetPawn()); P && P->IsAlive())
		{
			for (AArenaWeapon* const Gun : P->GetWeapons())
			{
				if (Gun && !Gun->IsA<AWeap_OrbitalDesignator>() && !Gun->IsA<AWeap_WarheadLauncher>())
				{
					Gun->FillToInitialAmmo();
				}
			}
		}
	}
}

void UArenaRules_INV::RespawnFallenPlayers()
{
	if (!GameMode)
	{
		return;
	}
	TArray<AController*> Team;
	GetTeamControllers(Team);
	for (AController* C : Team)
	{
		AArenaPlayerState* PS = C->GetPlayerState<AArenaPlayerState>();
		if (PS)
		{
			PS->Lives = 1;
			PS->bEliminated = false;
		}
		const AArenaCharacter* P = Cast<AArenaCharacter>(C->GetPawn());
		if (!P || P->IsDead())
		{
			GameMode->RestartPlayer(C);
		}
	}
}

bool UArenaRules_INV::IsSeen(const AArenaCharacter& Its) const
{
	const UWorld* const World = GetWorld();
	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		FVector Eye;
		FRotator Look;
		(*It)->GetPlayerViewPoint(Eye, Look);
		const FVector To = Its.GetPlace() - Eye;
		if (FVector::DotProduct(Look.Vector(), To.GetSafeNormal()) > 0.5 && ArenaINVRules::IsPointVisible(World, Eye, Its.GetPlace()))
		{
			return true;
		}
	}
	return false;
}

const UArenaRules_INV::FSpot* UArenaRules_INV::FindSpot() const
{
	const UWorld* const World = GetWorld();
	const FSpot* Best = nullptr;
	double BestScore = 0.0;
	for (const FSpot& Spot : Spots)
	{
		// Invasion.RatePlayerStart (it asks for the people only, not for bots)
		double Score = 1.0e7 + 3000.0 * FMath::FRand();
		for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
		{
			const AArenaCharacter* const P = Cast<AArenaCharacter>((*It)->GetPawn());
			if (!P || P->IsDead())
			{
				continue;
			}
			const FVector To = Spot.Place - P->GetPlace();
			const double Distance = To.Size() / ArenaUE2World::Scale;
			if (Distance < (P->GetHalfWidth() + P->GetHalfHeight()) / ArenaUE2World::Scale)
			{
				Score -= 1.0e6;
			}
			else if (Distance > 5000.0)
			{
				Score -= 20000.0;
			}
			else if (Distance < 3000.0)
			{
				if (Distance > 1200.0 && FVector::DotProduct((*It)->GetControlRotation().Vector(), To) <= 0.0)
				{
					Score += 5000.0 - Distance;
				}
				else if (ArenaINVRules::IsPointVisible(World, P->GetPlace(), Spot.Place))
				{
					Score -= 10000.0 - Distance;
				}
				// (meant for places above the player, but it asks where the game itself is, and that is at 0,0,0)
				Score += P->GetPlace().Z < 0.0 && Distance > 1000.0 ? 1000.0 : 0.0;
			}
		}
		Score = FMath::Max(Score, 5.0);
		if (Score > BestScore)
		{
			BestScore = Score;
			Best = &Spot;
		}
	}
	return Best;
}

bool UArenaRules_INV::FitsAt(EArenaINVMonsterType Type, const FSpot& At, FVector& OutPlace) const
{
	// Its feet are where those of the navigation point are
	const FArenaINVMonsterDef& Def = ArenaINV::GetMonsterDef(Type);
	const FVector Middle = At.Place + FVector(0.0, 0.0, Def.CapsuleHalfHeight - At.Height);
	const double Aside = Def.CapsuleRadius;
	static const FVector Tries[] = { FVector::ZeroVector, FVector(0, 0, 0.3), FVector(0, 0, 0.8), FVector(1, 0, 0.3), FVector(-1, 0, 0.3), FVector(0, 1, 0.3), FVector(0, -1, 0.3), FVector(0, 0, 1.6) };
	for (const FVector& Try : Tries)
	{
		// (as Spawn does it: it moves a little, not into another room)
		const FVector Place = Middle + Try * Aside;
		if (ArenaINVRules::CapsuleFits(GetWorld(), Place, Def.CapsuleRadius, Def.CapsuleHalfHeight) && ArenaINVRules::IsPointVisible(GetWorld(), At.Place, Place))
		{
			OutPlace = Place;
			return true;
		}
	}
	return false;
}

void UArenaRules_INV::AddMonster()
{
	const FSpot* const At = FindSpot();
	if (At && Current.Types.Num() > 0 && (SpawnMonster(Current.Types[FMath::RandHelper(Current.Types.Num())], *At) || SpawnMonster(EArenaINVMonsterType::SputterpodElite, *At)))
	{
		++WaveTotal;
	}
}

bool UArenaRules_INV::PutElsewhere(AArenaINV_Monster& Its)
{
	const FSpot* const At = FindSpot();
	FVector Place;
	if (!At || !FitsAt(Its.GetMonsterType(), *At, Place) || !Its.TeleportTo(Place, Its.GetActorRotation()))
	{
		return false;
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Invasion: %s turns up elsewhere, at %s"), Its.GetDef().Name, *Place.ToCompactString());
	if (AArenaINV_MonsterController* const Mind = Cast<AArenaINV_MonsterController>(Its.GetController()))
	{
		Mind->ResetAfterTeleport();
	}
	return true;
}

bool UArenaRules_INV::SpawnMonster(EArenaINVMonsterType Type, const FSpot& At)
{
	UWorld* const World = GetWorld();
	const FArenaINVMonsterDef& Def = ArenaINV::GetMonsterDef(Type);
	FVector Place;
	if (!FitsAt(Type, At, Place))
	{
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("Invasion: no room for %s at %s"), Def.Name, *At.Place.ToCompactString());
		return false;
	}
	// FitsAt checked that this type's capsule fits; the spawn-time test would use the default (player-sized)
	// capsule, which small monsters standing on the floor always fail.
	const FTransform SpawnTM(FRotator(0.f, At.Yaw, 0.f), Place);
	AArenaINV_Monster* Monster = World->SpawnActorDeferred<AArenaINV_Monster>(AArenaINV_Monster::StaticClass(), SpawnTM, nullptr, nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Monster)
	{
		return false;
	}
	Monster->InitMonster(Type);
	Monster->FinishSpawning(SpawnTM);
	if (!IsValid(Monster))
	{
		return false;
	}

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AArenaINV_MonsterController* Ctrl = World->SpawnActor<AArenaINV_MonsterController>(AArenaINV_MonsterController::StaticClass(), SpawnTM, Params);
	if (!Ctrl)
	{
		Monster->Destroy();
		return false;
	}
	// Hidden player state: gives kill messages a name ("Taken out by Slagbrute") but stays out of the
	// scoreboard / player list (inactive player states are not part of GameState->PlayerArray).
	Ctrl->InitPlayerState();
	if (AArenaPlayerState* PS = Ctrl->GetPlayerState<AArenaPlayerState>())
	{
		PS->SetIsInactive(true);
		PS->SetIsABot(true);
		PS->SetPlayerName(Def.Name);
		if (AArenaGameState* const GS = GetGameState())
		{
			GS->RemovePlayerState(PS);
		}
	}
	Ctrl->SetSkill(WaveSkill);
	Ctrl->Possess(Monster);
	Monsters.Add(Monster);
	++MonsterSerial;

	UE_LOG(LogOpenUT2k4, Log, TEXT("Invasion: spawned %s #%d (wave %d, skill %.1f) at %s"), Def.Name, MonsterSerial, Wave, Ctrl->GetSkill(), *Place.ToCompactString());
	return true;
}

void UArenaRules_INV::RecallStragglers(float Now)
{
	// Monsters that got lost (no movement, no hits) for a while reappear at a fresh spot: our network of ways isn't UT2004's.
	const bool bWaveStalled = Now - LastKillTime > 40.0;
	for (const TWeakObjectPtr<AArenaINV_Monster>& Weak : Monsters)
	{
		AArenaINV_Monster* M = Weak.Get();
		AArenaINV_MonsterController* Ctrl = M ? Cast<AArenaINV_MonsterController>(M->GetController()) : nullptr;
		if (!Ctrl || M->IsDead())
		{
			continue;
		}
		const float Idle = Now - FMath::Max(Ctrl->GetLastProgressTime(), Ctrl->GetLastAttackTime());
		const float Quiet = Now - Ctrl->GetLastAttackTime();
		if (Idle > ArenaINVRules::StragglerTime || (bWaveStalled && Quiet > 30.f))
		{
			if (IsSeen(*M) || !PutElsewhere(*M))
			{
				Ctrl->ResetAfterTeleport();
			}
		}
	}
	if (bWaveStalled)
	{
		LastKillTime = Now - 10.0; // re-check in 30 s, not every tick
	}
}

void UArenaRules_INV::Tick(float DeltaSeconds)
{
	AArenaGameState* GS = GetGameState();
	UWorld* World = GetWorld();
	if (!GS || !World || !GameMode)
	{
		return;
	}
	const float Now = World->GetTimeSeconds();
	ArenaINV::TickDebugShowcase(World);
	if (ArenaINV::IsShowcase())
	{
		return;
	}

	if (GS->Phase == EArenaMatchPhase::Playing)
	{
		Monsters.RemoveAll([](const TWeakObjectPtr<AArenaINV_Monster>& M) { return !M.IsValid() || M->IsDead(); });
		if (World->GetTimeSeconds() >= NextSecond)
		{
			NextSecond = FMath::Max(NextSecond + GetSecond(), World->GetTimeSeconds());
			OnSecond();
		}
		if (int32 Total = 0; Phase == EWavePhase::Active && CountAlivePlayers(&Total) == 0 && Total > 0)
		{
			CheckEndConditions();
		}
		else if (Phase == EWavePhase::Active)
		{
			RecallStragglers(Now);
		}
	}
	UpdateWaveState();
}

void UArenaRules_INV::UpdateWaveState()
{
	if (!WaveState)
	{
		return;
	}
	int32 Alive = 0;
	float BossFrac = -1.f;
	FString BossName;
	for (const TWeakObjectPtr<AArenaINV_Monster>& Weak : Monsters)
	{
		const AArenaINV_Monster* M = Weak.Get();
		if (M && M->IsAlive())
		{
			++Alive;
			if (M->IsBoss() && BossFrac < 0.f)
			{
				BossFrac = FMath::Clamp(M->Health / FMath::Max(1.f, M->GetMaxHealth()), 0.f, 1.f);
				BossName = M->GetDef().Name;
			}
		}
	}
	int32 Total = 0;
	WaveState->Wave = Wave;
	WaveState->NumWaves = GetNumWaves();
	WaveState->bWaveActive = Phase == EWavePhase::Active;
	WaveState->Countdown = Phase == EWavePhase::Countdown ? FMath::Max(0, SecondsLeft - 1) : 0;
	WaveState->MonstersRemaining = Phase == EWavePhase::Active ? Alive : 0;
	WaveState->MonstersTotal = MaxAlive;
	WaveState->PlayersAlive = CountAlivePlayers(&Total);
	WaveState->PlayersTotal = Total;
	WaveState->BossHealth = BossFrac;
	WaveState->BossName = BossName;
	WaveState->bNextWaveBoss = Phase == EWavePhase::Countdown && bNextWaveBoss;
}

// =============================================================================================
// Spawning / inventory
// =============================================================================================

AActor* UArenaRules_INV::ChoosePlayerStart(AController* Player, const TArray<APlayerStart*>& Candidates)
{
	UWorld* World = GetWorld();
	APlayerStart* Best = nullptr;
	float BestScore = -1.0e9f;
	for (APlayerStart* Start : Candidates)
	{
		if (!Start)
		{
			continue;
		}
		const FVector Loc = Start->GetActorLocation();
		float NearestMonster = 6000.f;
		bool bBlocked = false;
		for (TActorIterator<AArenaCharacter> It(World); It; ++It)
		{
			if (!It->IsAlive())
			{
				continue;
			}
			const float Dist = FVector::Dist(It->GetActorLocation(), Loc);
			if (Dist < 120.f)
			{
				bBlocked = true;
			}
			if (It->IsA<AArenaINV_Monster>())
			{
				NearestMonster = FMath::Min(NearestMonster, Dist);
			}
		}
		float Score = NearestMonster + FMath::FRandRange(0.f, 900.f) - (bBlocked ? 100000.f : 0.f);
		if (Score > BestScore)
		{
			BestScore = Score;
			Best = Start;
		}
	}
	return Best;
}

bool UArenaRules_INV::CanRespawn(AController* Controller) const
{
	if (IsMonsterController(Controller))
	{
		return false;
	}
	if (Phase == EWavePhase::Done)
	{
		return false;
	}
	if (Phase == EWavePhase::Active)
	{
		const AArenaPlayerState* PS = Controller ? Controller->GetPlayerState<AArenaPlayerState>() : nullptr;
		return PS && !PS->bEliminated;
	}
	return true;
}

bool UArenaRules_INV::CanPickUp(AArenaCharacter* Character, AArenaPickup* Pickup) const
{
	return Character && !Character->IsA<AArenaINV_Monster>();
}

// =============================================================================================
// Combat / scoring
// =============================================================================================

bool UArenaRules_INV::AreOnSameTeam(const AController* A, const AController* B) const
{
	if (!A || !B)
	{
		return false;
	}
	const bool bBeastA = IsMonsterController(A), bBeastB = IsMonsterController(B);
	const AArenaINV_Monster* const First = bBeastA ? Cast<AArenaINV_Monster>(A->GetPawn()) : nullptr, * const Second = bBeastB ? Cast<AArenaINV_Monster>(B->GetPawn()) : nullptr;
	return bBeastA == bBeastB && (!First || !Second || First->IsKinOf(*Second)); // (monsters have no team: the kinds are at odds with each other)
}

float UArenaRules_INV::ModifyDamage(float Damage, AController* InstigatorController, AArenaCharacter* Victim) const
{
	if (!GameMode || !GameMode->IsPlaying() || !Victim)
	{
		return 0.f;
	}
	// Invasion.ReduceDamage; what DeathMatch's makes of it then is in ArenaDamage::GetSkillScale
	const AArenaINV_MonsterController* const Beast = Cast<AArenaINV_MonsterController>(InstigatorController);
	const bool bSelf = InstigatorController && InstigatorController == Victim->GetController();
	const bool bInstagib = GameMode->IsInstagib() && InstigatorController && !Beast;
	if (const AArenaINV_Monster* const Hurt = Cast<AArenaINV_Monster>(Victim))
	{
		const AArenaINV_Monster* const Its = Beast ? Beast->GetMonster() : nullptr;
		return Its && Hurt->IsKinOf(*Its) ? 0.f : bInstagib ? 1000.f : Damage;
	}
	if (InstigatorController && !bSelf && (!Beast || IsProtected(*Victim)))
	{
		return 0.f; // (a team mate)
	}
	if (bInstagib)
	{
		return 0.f;
	}
	const auto Share = [&Damage](float Part) { Damage = FMath::FloorToFloat(FMath::FloorToFloat(Damage) * Part); };
	const bool bEasyOnBot = !Victim->GetController() || !Victim->GetController()->IsA<APlayerController>() ? GetDifficulty() <= 3.f : false;
	if (Beast)
	{
		const float Skill = Beast->GetSkill() + (CountPeople() > 4 ? 1.f : 0.f);
		if (Skill < 7.f)
		{
			Share(Skill <= 3.f ? 0.25f + 0.05f * Skill : 0.4f + 0.1f * (Skill - 3.f));
		}
		if (bEasyOnBot && Skill <= 3.f)
		{
			Share(0.25f + 0.15f * Skill);
		}
	}
	else if (bSelf)
	{
		Share(bEasyOnBot && AArenaGameMode::IsAlone(GetWorld()) ? 0.25f : 0.5f);
	}
	return Damage;
}

bool UArenaRules_INV::ScoreKill(AController* Killer, AController* Victim, bool bHeadshot)
{
	if (IsMonsterController(Victim))
	{
		const AArenaINV_Monster* M = Victim ? Cast<AArenaINV_Monster>(Victim->GetPawn()) : nullptr;
		AArenaPlayerState* KillerPS = Killer ? Killer->GetPlayerState<AArenaPlayerState>() : nullptr;
		if (M && KillerPS && !IsMonsterController(Killer))
		{
			const int32 Points = M->GetDef().Points;
			KillerPS->Kills++;
			KillerPS->AddScore(float(Points));
			if (GameMode)
			{
				GameMode->AddTeamScore(0, Points);
			}
			if (AArenaCharacter* KillerPawn = Cast<AArenaCharacter>(Killer->GetPawn()))
			{
				KillerPawn->AwardAdrenaline(float(Points));
			}
		}
		return true;
	}

	// One of the team went down: that costs ten points, and one more if nobody else is to blame
	const auto Lose = [this](AArenaPlayerState& Whose, int32 Points)
	{
		Whose.AddScore(-float(Points));
		GameMode->AddTeamScore(0, -Points);
	};
	AArenaPlayerState* const VictimPS = Victim ? Victim->GetPlayerState<AArenaPlayerState>() : nullptr;
	if (VictimPS && GameMode)
	{
		VictimPS->Deaths++;
		Lose(*VictimPS, 10);
		if (!Killer || Killer == Victim)
		{
			VictimPS->Suicides++;
			Lose(*VictimPS, 1);
		}
		else if (AArenaPlayerState* const Mate = IsMonsterController(Killer) ? nullptr : Killer->GetPlayerState<AArenaPlayerState>())
		{
			Lose(*Mate, 10);
		}
	}
	return true;
}

void UArenaRules_INV::OnKilled(AController* Killer, AController* Victim, AArenaCharacter* VictimPawn, const FString& WeaponName, bool bHeadshot)
{
	UWorld* World = GetWorld();
	for (TActorIterator<AArenaINV_MonsterController> It(World); It; ++It)
	{
		It->OnKilled(Killer, VictimPawn);
	}
	if (AArenaINV_Monster* M = Cast<AArenaINV_Monster>(VictimPawn))
	{
		++TotalKills;
		LastKillTime = World->GetTimeSeconds();
		Monsters.Remove(M);
		const APlayerState* KPS = Killer ? Killer->GetPlayerState<APlayerState>() : nullptr;
		UE_LOG(LogOpenUT2k4, Log, TEXT("Invasion: %s slain by %s [%s] - wave %d, %d left"), M->GetDef().Name,
			KPS ? *KPS->GetPlayerName() : TEXT("?"), *WeaponName, Wave, Monsters.Num());
		return;
	}

	AArenaPlayerState* PS = Victim ? Victim->GetPlayerState<AArenaPlayerState>() : nullptr;
	const APlayerState* KPS = Killer ? Killer->GetPlayerState<APlayerState>() : nullptr;
	UE_LOG(LogOpenUT2k4, Log, TEXT("Invasion: player %s killed by %s [%s] on wave %d"), PS ? *PS->GetPlayerName() : TEXT("?"),
		KPS ? *KPS->GetPlayerName() : TEXT("?"), *WeaponName, Wave);
	if (Phase != EWavePhase::Active || !PS)
	{
		return; // between waves: normal respawn
	}
	PS->Lives = 0;
	PS->bEliminated = true;
	ArenaMessages::Send(World, TEXT("SkaarjPack.InvasionMessage"), 1, PS);
	if (GameMode)
	{
		GameMode->CancelRespawn(Victim);
		int32 Total = 0;
		const int32 Alive = CountAlivePlayers(&Total);
		if (Alive == 1)
		{
			GameMode->BroadcastCenterMessage(TEXT("Last one standing!"), ArenaINVRules::DangerColor, 2.5f, TEXT("S_Countdown"));
		}
		GameMode->SendCenterMessage(Victim, TEXT("You are down - you return when the wave is cleared"), ArenaINVRules::DangerColor, 4.f);
	}
}

void UArenaRules_INV::CheckEndConditions()
{
	AArenaGameState* GS = GetGameState();
	if (!GameMode || !GS || !GS->IsPlaying() || Phase != EWavePhase::Active)
	{
		return;
	}
	int32 Total = 0;
	if (CountAlivePlayers(&Total) == 0 && Total > 0)
	{
		Phase = EWavePhase::Done;
		UE_LOG(LogOpenUT2k4, Log, TEXT("Invasion: team wiped out on wave %d"), Wave);
		GameMode->EndMatch(FString::Printf(TEXT("The swarm overran the team on wave %d"), Wave), -1, nullptr);
	}
}

bool UArenaRules_INV::HasWon(const AArenaPlayerState& Player) const
{
	const AArenaGameState* const GS = GetGameState();
	return GS && GS->WinningPlayer; // (EndMatch names the best of them then)
}

void UArenaRules_INV::AnnounceEnd() const
{
	// Invasion.PlayEndOfMatchMessage
	const AArenaGameState* const GS = GetGameState();
	const int32 Survived = Wave - StartWaveOption;
	const FString Word = GS && GS->WinningPlayer ? ArenaMessages::GetGameValue(GetWorld(), TEXT("EndGameSoundName"), 0)
		: Survived <= 0 ? ArenaMessages::GetGameValue(GetWorld(), TEXT("AltEndGameSoundName"), 1)
		: ArenaMessages::GetGameValue(GetWorld(), TEXT("InvasionEnd"), FMath::Min(5, Survived / 3));
	using ArenaMessages::FValue;
	ArenaMessages::Call(GetWorld(), ArenaMessages::FTo(), TEXT("PlayRewardAnnouncement"), { FValue::Name(*Word), FValue::Byte(1), FValue::Bool(true) });
}

void UArenaRules_INV::OnTimeLimitReached()
{
	if (GameMode && Phase != EWavePhase::Done)
	{
		Phase = EWavePhase::Done;
		GameMode->EndMatch(FString::Printf(TEXT("Time ran out on wave %d"), Wave), -1, nullptr);
	}
}

// =============================================================================================
// Bots
// =============================================================================================

bool UArenaRules_INV::GetBotObjective(AArenaBotController* Bot, FArenaBotObjective& OutGoal)
{
	if (Phase != EWavePhase::Active || !Bot)
	{
		return false; // between waves: collect items
	}
	const AArenaCharacter* P = Bot->GetArenaPawn();
	if (!P)
	{
		return false;
	}
	AArenaINV_Monster* Nearest = nullptr;
	float BestDist = TNumericLimits<float>::Max();
	for (const TWeakObjectPtr<AArenaINV_Monster>& Weak : Monsters)
	{
		AArenaINV_Monster* M = Weak.Get();
		if (M && M->IsAlive())
		{
			const float D = FVector::DistSquared(M->GetActorLocation(), P->GetActorLocation());
			if (D < BestDist)
			{
				BestDist = D;
				Nearest = M;
			}
		}
	}
	if (!Nearest)
	{
		return false;
	}
	OutGoal = FArenaBotObjective(Nearest->GetActorLocation(), Nearest, 0.55f, EArenaBotAction::Attack);
	OutGoal.bTrackActor = true;
	return true;
}

float UArenaRules_INV::GetBotEnemyWeight(AArenaBotController* Bot, AArenaCharacter* Candidate) const
{
	if (const AArenaINV_Monster* M = Cast<AArenaINV_Monster>(Candidate))
	{
		// Those who fly and throw chip from range: deal with them; the boss is worth focusing too
		const FArenaINVMonsterDef& Def = M->GetDef();
		return Def.bBoss ? 0.8f : Def.bFlying ? 0.85f : Def.Kind == EArenaINVKind::Krall ? 0.9f : 1.f;
	}
	return 1.f;
}

// =============================================================================================
// HUD
// =============================================================================================

bool UArenaRules_INV::DrawScoreInfo(AArenaHUD* HUD, UCanvas* Canvas)
{
	const AArenaGameState* GS = GetGameState();
	const AArenaINV_WaveState* WS = AArenaINV_WaveState::Get(HUD);
	if (!HUD || !GS || !WS)
	{
		return false;
	}
	if (HUD->IsUTHud())
	{
		// HudInvasion: the monster radar instead of the team scores
		TArray<FVector> RadarDots;
		for (TActorIterator<AArenaINV_Monster> It(HUD->GetWorld()); It; ++It)
		{
			if (It->IsAlive())
			{
				RadarDots.Add(It->GetActorLocation());
			}
		}
		// a UT2004 server's monsters (Net/UE2NetWorld.cpp)
		for (TActorIterator<AUE2NetPawn> It(HUD->GetWorld()); It; ++It)
		{
			if (It->bNetMonster && !It->IsNetDead())
			{
				RadarDots.Add(It->GetActorLocation());
			}
		}
		HUD->DrawUTInvasionRadar(RadarDots);
		return true;
	}
	const FArenaDraw& D = HUD->GetDraw();
	if (WS->bNetDriven || ArenaUE2World::IsUE2NetWorld(HUD->GetWorld()))
	{
		// a UT2004 server's world: the server sends the wave number only (InvasionGameReplicationInfo.WaveNumber); its
		// countdowns and wave messages come as its messages (InvasionMessage, InvasionTimerMessage)
		const float PW = D.S(170.f);
		const float PH = D.S(72.f);
		const float X = D.W() - D.S(24.f) - PW;
		const float Top = D.S(24.f);
		D.Panel(X, Top, PW, PH, ArenaINVRules::WaveColor);
		D.Text(TEXT("WAVE"), X + D.S(18.f), Top + D.S(10.f), ArenaHudStyle::TextDim(), D.S(14.f));
		D.Text(WS->bNetDriven && WS->Wave > 0 ? FString::FromInt(WS->Wave) : FString(TEXT("--")), X + D.S(18.f), Top + D.S(26.f), ArenaHudStyle::TextWhite(), D.S(36.f));
		return true;
	}
	const float PW = D.S(270.f);
	const float PH = D.S(124.f);
	const float Right = D.W() - D.S(24.f);
	const float X = Right - PW;
	const float Top = D.S(24.f);
	const FLinearColor Accent = WS->bWaveActive ? ArenaINVRules::WaveColor : ArenaHudStyle::AccentBlue();
	D.Panel(X, Top, PW, PH, Accent);

	const float L = X + D.S(18.f);
	const float R = Right - D.S(16.f);
	D.Text(TEXT("WAVE"), L, Top + D.S(10.f), ArenaHudStyle::TextDim(), D.S(14.f));
	D.Text(FString::Printf(TEXT("%d / %d"), FMath::Max(WS->Wave, WS->bWaveActive ? 1 : WS->Wave), WS->NumWaves), L, Top + D.S(26.f), ArenaHudStyle::TextWhite(), D.S(36.f));

	if (WS->bWaveActive)
	{
		const float LabelW = D.Text(TEXT("MONSTERS"), R, Top + D.S(10.f), ArenaHudStyle::TextDim(), D.S(14.f), EArenaAlign::Right);
		ArenaArtHUD::DrawSpriteCentered(D, ArenaArtHUD::Sprites::Skull(), R - LabelW - D.S(14.f), Top + D.S(18.f), D.S(20.f), FLinearColor(1.f, 1.f, 1.f, 0.85f));
		D.Text(FString::FromInt(WS->MonstersRemaining), R, Top + D.S(26.f), ArenaINVRules::DangerColor, D.S(36.f), EArenaAlign::Right);
		const float Frac = WS->MonstersTotal > 0 ? 1.f - float(WS->MonstersRemaining) / float(WS->MonstersTotal) : 0.f;
		D.Bar(L, Top + D.S(72.f), PW - D.S(34.f), D.S(6.f), Frac, ArenaINVRules::WaveColor);
	}
	else
	{
		D.Text(TEXT("NEXT WAVE"), R, Top + D.S(10.f), ArenaHudStyle::TextDim(), D.S(14.f), EArenaAlign::Right);
		D.Text(GS->IsPlaying() ? FString::Printf(TEXT("%d s"), WS->Countdown) : FString(TEXT("--")), R, Top + D.S(26.f),
			WS->bNextWaveBoss ? ArenaINVRules::BossColor : ArenaHudStyle::ShieldColor(), D.S(36.f), EArenaAlign::Right);
	}

	// Team lives: one pip per team member, lit while alive
	const float RowY = Top + D.S(86.f);
	D.Text(FString::Printf(TEXT("TEAM %d / %d"), WS->PlayersAlive, WS->PlayersTotal), L, RowY, ArenaHudStyle::TextDim(), D.S(14.f));
	const float PipSize = D.S(10.f);
	float PipX = L + D.S(96.f);
	for (int32 i = 0; i < WS->PlayersTotal && i < 12; ++i)
	{
		const bool bAlive = i < WS->PlayersAlive;
		D.Rect(PipX, RowY + D.S(3.f), PipSize, PipSize, bAlive ? ArenaHudStyle::HealthColor() : ArenaHudStyle::WithAlpha(ArenaINVRules::DangerColor, 0.5f));
		PipX += PipSize + D.S(4.f);
	}
	D.Text(FString::Printf(TEXT("%d pts"), GS->TeamScores[0]), R, RowY, ArenaHudStyle::TextWhite(), D.S(14.f), EArenaAlign::Right);
	return true;
}

void UArenaRules_INV::DrawHUD(AArenaHUD* HUD, UCanvas* Canvas)
{
	const AArenaGameState* GS = GetGameState();
	const AArenaINV_WaveState* WS = AArenaINV_WaveState::Get(HUD);
	// a UT2004 server's world: no local wave countdown or boss (the server's messages say when a wave comes)
	if (!HUD || !GS || !WS || GS->Phase == EArenaMatchPhase::Ended || WS->bNetDriven || ArenaUE2World::IsUE2NetWorld(HUD->GetWorld()))
	{
		return;
	}
	const FArenaDraw& D = HUD->GetDraw();
	const float CX = D.W() * 0.5f;
	if (HUD->IsUTHud())
	{
		// the countdown between waves in the style of UT2004's critical event messages (0,160,255, font size 1, 83 % height)
		if (GS->IsPlaying() && !WS->bWaveActive && WS->Countdown > 0)
		{
			const int32 Font = ArenaHudFonts::FontSizeIndex(D.UTClipX(), 1);
			const FString Text = FString::Printf(TEXT("Wave %d in %d"), WS->Wave + 1, WS->Countdown);
			const FVector2D S = D.TextSizeUT(Font, Text);
			D.TextUT(Font, Text, CX - S.X * 0.5f, HUD->GetUTFrame().ScreenY(0.83f) - S.Y * 1.5f, FArenaDraw::UTColor(FColor(0, 160, 255, 255)));
		}
		return;
	}

	// Countdown between waves
	if (GS->IsPlaying() && !WS->bWaveActive && WS->Countdown > 0)
	{
		// Ends just above the centre message area (which starts at 24 % of the height)
		const float SubY = D.H() * 0.24f - D.S(26.f);
		const float Y = SubY - D.S(42.f);
		D.Text(FString::Printf(TEXT("WAVE %d IN %d"), WS->Wave + 1, WS->Countdown), CX, Y, ArenaHudStyle::TextWhite(), D.S(34.f), EArenaAlign::Center);
		const FString Sub = WS->bNextWaveBoss ? FString(TEXT("Boss wave - a Cindermaw is coming")) : FString(TEXT("Grab weapons and armour while you can"));
		D.Text(Sub, CX, SubY, WS->bNextWaveBoss ? ArenaINVRules::BossColor : ArenaHudStyle::TextDim(), D.S(16.f), EArenaAlign::Center);
	}

	// Boss health bar under the timer
	if (WS->BossHealth >= 0.f)
	{
		const float BW = D.S(520.f);
		const float BX = CX - BW * 0.5f;
		const float BY = D.S(100.f);
		D.Panel(BX - D.S(8.f), BY - D.S(6.f), BW + D.S(16.f), D.S(40.f), ArenaINVRules::BossColor);
		D.Text(WS->BossName.ToUpper(), CX, BY - D.S(2.f), ArenaINVRules::BossColor, D.S(13.f), EArenaAlign::Center);
		D.Bar(BX, BY + D.S(16.f), BW, D.S(10.f), WS->BossHealth, ArenaINVRules::BossColor);
	}
}

FString UArenaRules_INV::GetScoreboardExtra(const AArenaPlayerState* Player) const
{
	return Player && Player->bEliminated ? FString(TEXT("DOWN")) : FString();
}

FString UArenaRules_INV::GetScoreboardHeaderExtra(const AArenaGameState* GS) const
{
	const AArenaINV_WaveState* WS = AArenaINV_WaveState::Get(GS);
	if (!WS || !GS)
	{
		return FString();
	}
	return FString::Printf(TEXT("Wave %d / %d   |   Team points %d"), WS->Wave, WS->NumWaves, GS->TeamScores[0]);
}

FString UArenaRules_INV::GetDeadScreenMessage(const AArenaPlayerState* Player) const
{
	if (Player && Player->bEliminated)
	{
		return TEXT("Down for this wave - back when it is cleared");
	}
	return TEXT("Press FIRE to respawn");
}
