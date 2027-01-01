#include "ArenaRules_MUT.h"
#include "OpenUT2k4.h"
#include "ArenaGameMode.h"
#include "ArenaGameState.h"
#include "ArenaPlayerState.h"
#include "ArenaCharacter.h"
#include "ArenaBotController.h"
#include "ArenaHUD.h"
#include "ArenaPickup.h"
#include "ArenaMessages.h"
#include "ArenaSPData.h"
#include "ArenaWeapon.h"
#include "ArenaWeapons.h"
#include "ArenaAssets.h"
#include "Engine/Canvas.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "Kismet/GameplayStatics.h"
#include "ArenaUE2World.h"
#include "ArenaWeaponsExtra.h"
#include "GameFramework/CharacterMovementComponent.h"

ARENA_REGISTER_RULES(UArenaRules_MUT, "MUT", "Mutant");

namespace ArenaMUT
{
	constexpr float FeederCheckInterval = 0.5f;

	/** One of xMutantGame's numbers. */
	float GetNumber(const TCHAR* Property, float Fallback)
	{
		const FString Value = ArenaSP::GetStockValue(TEXT("BonusPack.xMutantGame"), Property);
		return Value.IsEmpty() ? Fallback : FCString::Atof(*Value);
	}
	int32 GetPoints(const TCHAR* Property, int32 Fallback) { return int32(GetNumber(Property, float(Fallback))); }

	enum EObjectiveTag : int32
	{
		TagHunt = 1,
		TagChaseMutant = 2
	};

	FLinearColor MutantColor() { return FLinearColor(0.75f, 0.2f, 1.f); }
	FLinearColor FeederColor() { return FLinearColor(0.35f, 1.f, 0.45f); }

	/** World marker: ring + label + distance when on screen, an arrow at the screen edge otherwise. */
	void DrawWorldMarker(AArenaHUD* HUD, UCanvas* Canvas, const FVector& WorldLoc, const FString& Label, const FLinearColor& Color)
	{
		APlayerController* PC = HUD ? HUD->GetOwningPlayerController() : nullptr;
		if (!PC || !Canvas)
		{
			return;
		}
		const FArenaDraw& D = HUD->GetDraw();
		FVector CamLoc;
		FRotator CamRot;
		PC->GetPlayerViewPoint(CamLoc, CamRot);
		const FVector Dir = WorldLoc - CamLoc;
		const int32 Meters = FMath::RoundToInt(Dir.Size() / 100.f);
		const FString Text = FString::Printf(TEXT("%s  %d m"), *Label, Meters);
		const float Margin = D.S(60.f);

		bool bOnScreen = false;
		FVector2D Screen(0.f, 0.f);
		if (FVector::DotProduct(Dir, CamRot.Vector()) > 10.f)
		{
			const FVector P = Canvas->Project(WorldLoc);
			Screen = FVector2D(P.X, P.Y);
			bOnScreen = Screen.X >= Margin && Screen.X <= D.W() - Margin && Screen.Y >= Margin && Screen.Y <= D.H() - Margin;
		}

		const float Pulse = 0.75f + 0.25f * FMath::Sin(HUD->Now() * 5.f);
		const FLinearColor C = ArenaHudStyle::WithAlpha(Color, Pulse);
		if (bOnScreen)
		{
			// Diamond + ring around the target
			const float R = D.S(16.f);
			D.Line(Screen.X, Screen.Y - R, Screen.X + R, Screen.Y, C, D.S(2.5f));
			D.Line(Screen.X + R, Screen.Y, Screen.X, Screen.Y + R, C, D.S(2.5f));
			D.Line(Screen.X, Screen.Y + R, Screen.X - R, Screen.Y, C, D.S(2.5f));
			D.Line(Screen.X - R, Screen.Y, Screen.X, Screen.Y - R, C, D.S(2.5f));
			D.Arc(Screen.X, Screen.Y, D.S(4.f), D.S(7.f), 0.f, 2.f * PI, C, 16);
			D.Text(Text, Screen.X, Screen.Y - D.S(44.f), C, D.S(16.f), EArenaAlign::Center);
			return;
		}

		const FRotationMatrix M(CamRot);
		FVector2D V(FVector::DotProduct(Dir, M.GetUnitAxis(EAxis::Y)), -FVector::DotProduct(Dir, M.GetUnitAxis(EAxis::Z)));
		if (V.SizeSquared() < 1.f)
		{
			V = FVector2D(0.f, 1.f);
		}
		V.Normalize();
		const FVector2D Center(D.W() * 0.5f, D.H() * 0.5f);
		const float HalfW = D.W() * 0.5f - Margin;
		const float HalfH = D.H() * 0.5f - Margin;
		const float T = FMath::Min(FMath::Abs(V.X) > KINDA_SMALL_NUMBER ? HalfW / FMath::Abs(V.X) : BIG_NUMBER,
			FMath::Abs(V.Y) > KINDA_SMALL_NUMBER ? HalfH / FMath::Abs(V.Y) : BIG_NUMBER);
		const FVector2D Pos = Center + V * T;
		const FVector2D Perp(-V.Y, V.X);
		const FVector2D Tip = Pos + V * D.S(18.f);
		const FVector2D A = Pos + Perp * D.S(12.f);
		const FVector2D B = Pos - Perp * D.S(12.f);
		const float Th = D.S(3.f);
		D.Line(Tip.X, Tip.Y, A.X, A.Y, C, Th);
		D.Line(Tip.X, Tip.Y, B.X, B.Y, C, Th);
		D.Line(A.X, A.Y, B.X, B.Y, C, Th);
		const FVector2D TextPos = Pos - V * D.S(36.f);
		D.TextMid(Text, TextPos.X, TextPos.Y, C, D.S(15.f), EArenaAlign::Center);
	}
}

// =============================================================================================
// Identity / queries
// =============================================================================================

FString UArenaRules_MUT::GetGoalText(int32 Goal) const
{
	return Goal > 0 ? FString::Printf(TEXT("First to %d points"), Goal) : FString();
}

bool UArenaRules_MUT::HasFlag(const AController* C, int32 Flag)
{
	const AArenaPlayerState* PS = C ? C->GetPlayerState<AArenaPlayerState>() : nullptr;
	return PS && (PS->ModeFlags & Flag) != 0;
}

AArenaPlayerState* UArenaRules_MUT::FindFlagged(const AArenaGameState* GS, int32 Flag)
{
	if (!GS)
	{
		return nullptr;
	}
	for (APlayerState* P : GS->PlayerArray)
	{
		AArenaPlayerState* PS = Cast<AArenaPlayerState>(P);
		if (PS && (PS->ModeFlags & Flag))
		{
			return PS;
		}
	}
	return nullptr;
}

// =============================================================================================
// Mutant status
// =============================================================================================

void UArenaRules_MUT::Equip(AArenaCharacter& Pawn) const
{
	// SetMutant: "something to start with", then EquipMutant and Weapon.SuperMaxOutAmmo
	Pawn.GiveHealth(150.f, 150.f);
	Pawn.GiveShield(100.f, ArenaTuning::MaxShield);
	const TSubclassOf<AArenaWeapon> Weapons[] = { AWeap_GooLauncher::StaticClass(), AWeap_ShardCannon::StaticClass(), AWeap_ArcLinker::StaticClass(), AWeap_RotaryGun::StaticClass(),
		AWeap_RocketLauncher::StaticClass(), AWeap_PulseRifle::StaticClass(), AWeap_RailRifle::StaticClass() };
	for (const TSubclassOf<AArenaWeapon>& Weapon : Weapons)
	{
		if (!Pawn.FindWeapon(Weapon) && !(GameMode && GameMode->IsInstagib()))
		{
			Pawn.GiveWeapon(Weapon);
		}
	}
	for (AArenaWeapon* const Weapon : Pawn.GetWeapons())
	{
		if (Weapon && !Weapon->bInfiniteAmmo && !Weapon->IsA<AWeap_WarheadLauncher>())
		{
			Weapon->Ammo = 999;
		}
	}
}

void UArenaRules_MUT::Teleport(AController& Controller, AArenaCharacter& Pawn) const
{
	// RandomTeleportMutant
	const AActor* const Start = GameMode->ChoosePlayerStart(&Controller);
	if (!Start)
	{
		return;
	}
	const FRotator Look(0.0, Start->GetActorRotation().Yaw, 0.0);
	bool bGone = false;
	for (double Up = 0.0; Up <= 40.0 && !bGone; Up += 8.0)
	{
		bGone = Pawn.TeleportTo(Start->GetActorLocation() + FVector(0.0, 0.0, Up * ArenaUE2World::Scale), Look);
	}
	if (bGone)
	{
		Controller.SetControlRotation(Look);
		Pawn.GetCharacterMovement()->StopMovementImmediately();
		using namespace ArenaMessages;
		ArenaMessages::Call(Controller.GetWorld(), FTo::One(&Controller), TEXT("ClientFlash"), { FValue::Float(0.1f), FValue::Vector(FVector(700.0, 0.0, 700.0)) });
	}
}

void UArenaRules_MUT::MakeMutant(AController* Controller)
{
	AArenaPlayerState* PS = Controller ? Controller->GetPlayerState<AArenaPlayerState>() : nullptr;
	AArenaCharacter* Pawn = Controller ? Cast<AArenaCharacter>(Controller->GetPawn()) : nullptr;
	if (!PS || !Pawn || Pawn->IsDead())
	{
		// (they have killed each other)
		if (Mutant.IsValid())
		{
			ClearMutant();
			TellMutant();
		}
		return;
	}
	if (Mutant.Get() != Controller)
	{
		ClearMutant();
	}
	Mutant = Controller;
	PS->ModeFlags |= FlagMutant;
	DegenAccum = 0.f;
	PS->MultiKillCount = 1; // (SetMutant: the kill that made him the Mutant counts for no further one)
	Pawn->SetMutated(true);
	Equip(*Pawn);
	Teleport(*Controller, *Pawn);
	TellMutant();
	UE_LOG(LogOpenUT2k4, Log, TEXT("MUT: %s is now the Mutant"), *PS->GetPlayerName());
}

void UArenaRules_MUT::ClearMutant()
{
	AController* Old = Mutant.Get();
	if (AArenaCharacter* OldPawn = Old ? Cast<AArenaCharacter>(Old->GetPawn()) : nullptr)
	{
		OldPawn->SetMutated(false);
	}
	if (const AArenaGameState* GS = GetGameState())
	{
		for (APlayerState* P : GS->PlayerArray)
		{
			if (AArenaPlayerState* PS = Cast<AArenaPlayerState>(P))
			{
				PS->ModeFlags &= ~FlagMutant;
			}
		}
	}
	if (Old)
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("MUT: the Mutant (%s) lost the status"), Old->PlayerState ? *Old->PlayerState->GetPlayerName() : TEXT("?"));
	}
	Mutant = nullptr;
}

void UArenaRules_MUT::TellMutant() const
{
	const AArenaGameState* const GS = GetGameState();
	if (!GS || GS->Phase == EArenaMatchPhase::Ended)
	{
		return;
	}
	const TCHAR* const Class = TEXT("BonusPack.MutantMessage");
	if (const AController* const Its = Mutant.Get())
	{
		ArenaMessages::Send(GetWorld(), Class, 0, nullptr, nullptr, ArenaMessages::FValue(), ArenaMessages::FTo::One(Its));
		ArenaMessages::Send(GetWorld(), Class, 1, Its->PlayerState, nullptr, ArenaMessages::FValue(), ArenaMessages::FTo::Others(Its));
	}
	else
	{
		ArenaMessages::Send(GetWorld(), Class, 2);
	}
}

void UArenaRules_MUT::UpdateBottomFeeder()
{
	const AArenaGameState* const GS = GetGameState();
	if (!GS)
	{
		return;
	}
	// ComparePRI: above zero, if A does better. More points are better, then fewer deaths, then to have come later.
	const auto Compare = [this](const AArenaPlayerState& A, const AArenaPlayerState& B)
	{
		if (A.GetScore() != B.GetScore())
		{
			return A.GetScore() > B.GetScore() ? 1 : -1;
		}
		return A.Deaths != B.Deaths ? B.Deaths - A.Deaths : FMath::Max(A.GetStartTime(), StartedAt) - FMath::Max(B.GetStartTime(), StartedAt);
	};
	AArenaPlayerState* const Old = FindFlagged(GS, FlagBottomFeeder);
	AArenaPlayerState* New = nullptr;
	const FString Wanted = GameMode ? UGameplayStatics::ParseOption(GameMode->OptionsString, TEXT("BottomFeeder")) : FString();
	const bool bWanted = Wanted.IsEmpty() || Wanted.ToBool(); // (bEnableBottomFeeder)
	for (APlayerState* const P : GS->PlayerArray)
	{
		AArenaPlayerState* const PS = Cast<AArenaPlayerState>(P);
		if (PS && bWanted && !PS->IsOnlyASpectator() && !(PS->ModeFlags & FlagMutant) && (!New || Compare(*New, *PS) > 0))
		{
			New = PS;
		}
	}
	if (New == Old)
	{
		return;
	}
	const auto Tell = [&](const AArenaPlayerState* PS, int32 Switch)
	{
		const AController* const Its = PS && GS->Phase != EArenaMatchPhase::Ended ? Cast<AController>(PS->GetOwner()) : nullptr;
		if (Its)
		{
			ArenaMessages::Send(GetWorld(), TEXT("BonusPack.MutantMessage"), Switch, nullptr, nullptr, ArenaMessages::FValue(), ArenaMessages::FTo::One(Its));
		}
	};
	if (Old)
	{
		Old->ModeFlags &= ~FlagBottomFeeder;
		Tell(Old, 4);
	}
	if (New)
	{
		New->ModeFlags |= FlagBottomFeeder;
		Tell(New, 3);
		UE_LOG(LogOpenUT2k4, Log, TEXT("MUT: bottom feeder is now %s (score %.0f)"), *New->GetPlayerName(), New->GetScore());
	}
}

// =============================================================================================
// Lifecycle
// =============================================================================================

void UArenaRules_MUT::Tick(float DeltaSeconds)
{
	AArenaGameState* GS = GetGameState();
	if (!GameMode || !GS)
	{
		return;
	}
	// (there is one before the match begins, as in UT2004)
	FeederCheckAccum += DeltaSeconds;
	if (FeederCheckAccum >= ArenaMUT::FeederCheckInterval && GS->Phase != EArenaMatchPhase::Ended)
	{
		FeederCheckAccum = 0.f;
		UpdateBottomFeeder();
	}
	if (!GS->IsPlaying())
	{
		StartedAt = FMath::CeilToInt32(GetWorld()->GetTimeSeconds());
		return;
	}

	if (!Mutant.IsExplicitlyNull())
	{
		AController* C = Mutant.Get();
		AArenaCharacter* Pawn = C ? Cast<AArenaCharacter>(C->GetPawn()) : nullptr;
		if (!Pawn || Pawn->IsDead() || !HasFlag(C, FlagMutant))
		{
			ClearMutant();
			TellMutant();
			UpdateBottomFeeder();
		}
		else
		{
			// (Tick, xMutantPawn.MutantDamage: he has to go on killing)
			const float Interval = FMath::Max(0.05f, ArenaMUT::GetNumber(TEXT("DegenInterval"), 0.8f));
			for (DegenAccum += DeltaSeconds; DegenAccum > Interval && !Pawn->IsDead(); DegenAccum -= Interval)
			{
				Pawn->Health -= 1.f;
				if (Pawn->Health <= 0.f)
				{
					Pawn->Suicide(TEXT("BonusPack.DamTypeMutant"));
				}
			}
		}
	}
}

void UArenaRules_MUT::OnPlayerLeft(AController* Controller)
{
	if (Controller && Mutant.Get() == Controller)
	{
		ClearMutant();
		TellMutant();
	}
	if (AArenaPlayerState* PS = Controller ? Controller->GetPlayerState<AArenaPlayerState>() : nullptr)
	{
		PS->ModeFlags = 0;
	}
	UpdateBottomFeeder();
}

void UArenaRules_MUT::OnPawnSpawned(AArenaCharacter* Character)
{
	// A fresh pawn is never the Mutant (status is lost on death)
	AArenaPlayerState* PS = Character ? Character->GetPlayerState<AArenaPlayerState>() : nullptr;
	if (PS && (PS->ModeFlags & FlagMutant) && Mutant.Get() != Character->GetController())
	{
		PS->ModeFlags &= ~FlagMutant;
	}
}

void UArenaRules_MUT::OnMatchEnd(const FString& WinnerText, int32 WinningTeam, APlayerState* WinningPlayer)
{
	UE_LOG(LogOpenUT2k4, Log, TEXT("MUT: match over: %s"), *WinnerText);
}

// =============================================================================================
// Combat / scoring
// =============================================================================================

bool UArenaRules_MUT::AreOnSameTeam(const AController* A, const AController* B) const
{
	if (!A || !B || A == B)
	{
		return false;
	}
	const AArenaPlayerState* PA = A->GetPlayerState<AArenaPlayerState>();
	const AArenaPlayerState* PB = B->GetPlayerState<AArenaPlayerState>();
	if (!PA || !PB)
	{
		return false;
	}
	// Before the first mutation it's a plain free-for-all
	if (!FindFlagged(GetGameState(), FlagMutant))
	{
		return false;
	}
	// The Mutant fights everyone, the Bottom Feeder may fight everyone; the rest are allies against the Mutant
	return ((PA->ModeFlags | PB->ModeFlags) & (FlagMutant | FlagBottomFeeder)) == 0;
}

bool UArenaRules_MUT::CanPickUp(AArenaCharacter* Character, AArenaPickup* Pickup) const
{
	// (PickupQuery)
	if (Character && Pickup && Character->IsMutated())
	{
		switch (Pickup->GetPickupType())
		{
		case EArenaPickupType::HealthVial:
		case EArenaPickupType::HealthPack:
		case EArenaPickupType::SuperHealth:
		case EArenaPickupType::ShieldSmall:
		case EArenaPickupType::ShieldLarge:
		case EArenaPickupType::DoubleDamage:
		case EArenaPickupType::Adrenaline:
			return false;
		default:
			break;
		}
	}
	return Super::CanPickUp(Character, Pickup);
}

double UArenaRules_MUT::RateStart(const APlayerStart& Start) const
{
	// RatePlayerStart: 10 more for each unit it is away from the Mutant, where chance makes up to 3000
	const APawn* const Its = Mutant.IsValid() ? Mutant->GetPawn() : nullptr;
	return Its ? 10.0 * 1200.0 / 3000.0 * FVector::Dist(Start.GetActorLocation(), Its->GetActorLocation()) / ArenaUE2World::Scale : 0.0;
}

bool UArenaRules_MUT::ScoreKill(AController* Killer, AController* Victim, bool bHeadshot)
{
	AArenaPlayerState* VictimPS = Victim ? Victim->GetPlayerState<AArenaPlayerState>() : nullptr;
	AArenaPlayerState* KillerPS = Killer ? Killer->GetPlayerState<AArenaPlayerState>() : nullptr;
	const bool bSuicide = !Killer || Killer == Victim;
	const bool bVictimMutant = VictimPS && (VictimPS->ModeFlags & FlagMutant);
	const bool bNoMutant = FindFlagged(GetGameState(), FlagMutant) == nullptr;

	if (VictimPS)
	{
		VictimPS->Deaths++;
	}
	const int32 Base = ArenaMUT::GetPoints(TEXT("BaseKillScore"), 2);

	if (bSuicide || !KillerPS)
	{
		if (bSuicide && VictimPS)
		{
			VictimPS->AddScore(-float(bVictimMutant ? ArenaMUT::GetPoints(TEXT("MutantSuicidePenalty"), 4) : Base));
			VictimPS->Suicides++;
		}
		if (bVictimMutant)
		{
			ClearMutant();
			TellMutant();
		}
		UpdateBottomFeeder();
		return true;
	}

	const bool bKillerMutant = (KillerPS->ModeFlags & FlagMutant) != 0;
	const bool bKillerFeeder = (KillerPS->ModeFlags & FlagBottomFeeder) != 0;
	KillerPS->Kills++;
	int32 Points = 0;
	if (bVictimMutant)
	{
		Points = FMath::Max(Base, FMath::TruncToInt32(0.5f * (VictimPS->GetScore() - KillerPS->GetScore())));
	}
	else if (bKillerMutant)
	{
		// (bots get no more for a multi kill)
		Points = KillerPS->IsABot() ? Base : VictimPS && (VictimPS->ModeFlags & FlagBottomFeeder) ? ArenaMUT::GetPoints(TEXT("BottomFeederKillScore"), 5)
			: FMath::Min(Base + FMath::Max(0, KillerPS->MultiKillCount - 1) * ArenaMUT::GetPoints(TEXT("MultiKillBonus"), 1), ArenaMUT::GetPoints(TEXT("MaxMultiKillScore"), 4));
		KillerPS->ObjectiveScore++;
		if (AArenaCharacter* const Body = Cast<AArenaCharacter>(Killer->GetPawn()))
		{
			Body->GiveHealth(ArenaMUT::GetNumber(TEXT("MutantKillHealthBonus"), 25.f), 150.f);
		}
	}
	else if (bNoMutant || bKillerFeeder)
	{
		Points = Base;
	}
	KillerPS->AddScore(float(Points));

	if (bVictimMutant)
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("MUT: %s killed the Mutant %s"), *KillerPS->GetPlayerName(), *VictimPS->GetPlayerName());
	}
	if (bVictimMutant || bNoMutant)
	{
		MakeMutant(Killer);
	}
	UpdateBottomFeeder();
	return true;
}

void UArenaRules_MUT::OnKilled(AController* Killer, AController* Victim, AArenaCharacter* VictimPawn, const FString& WeaponName, bool bHeadshot)
{
	// Status is lost on death even outside the Playing phase
	if (Victim && Mutant.Get() == Victim)
	{
		ClearMutant();
		UpdateBottomFeeder();
	}
}

// =============================================================================================
// Bots
// =============================================================================================

void UArenaRules_MUT::GetBotObjectives(AArenaBotController* Bot, TArray<FArenaBotObjective>& OutGoals)
{
	AArenaCharacter* Me = Bot ? Bot->GetArenaPawn() : nullptr;
	if (!Me || !Me->IsAlive())
	{
		return;
	}
	const bool bMeMutant = HasFlag(Bot, FlagMutant);
	const bool bMeFeeder = HasFlag(Bot, FlagBottomFeeder);
	AController* MutantC = Mutant.Get();
	AArenaCharacter* MutantPawn = MutantC ? Cast<AArenaCharacter>(MutantC->GetPawn()) : nullptr;
	if (MutantPawn && MutantPawn->IsDead())
	{
		MutantPawn = nullptr;
	}

	// Nearest valid prey (anyone for the Mutant / Feeder / before the first mutation)
	const FVector MyLoc = Me->GetActorLocation();
	AArenaCharacter* Nearest = nullptr;
	float NearestDist = BIG_NUMBER;
	for (TActorIterator<AArenaCharacter> It(GetWorld()); It; ++It)
	{
		AArenaCharacter* C = *It;
		if (C == Me || !C->IsAlive() || C == MutantPawn)
		{
			continue;
		}
		const float Dist = FVector::Dist(MyLoc, C->GetActorLocation());
		if (Dist < NearestDist)
		{
			NearestDist = Dist;
			Nearest = C;
		}
	}

	if (bMeMutant)
	{
		// Aggressive: always charging the closest victim
		if (Nearest)
		{
			FArenaBotObjective O(Nearest->GetActorLocation(), Nearest, 1.1f, EArenaBotAction::Attack, ArenaMUT::TagHunt);
			O.bTrackActor = true;
			OutGoals.Add(O);
		}
		return;
	}
	if (MutantPawn)
	{
		FArenaBotObjective O(MutantPawn->GetActorLocation(), MutantPawn, bMeFeeder ? 0.7f : 0.85f, EArenaBotAction::Attack, ArenaMUT::TagChaseMutant);
		O.bTrackActor = true;
		OutGoals.Add(O);
	}
	if (Nearest && (!MutantPawn || bMeFeeder))
	{
		FArenaBotObjective O(Nearest->GetActorLocation(), Nearest, 0.6f, EArenaBotAction::Attack, ArenaMUT::TagHunt);
		O.bTrackActor = true;
		OutGoals.Add(O);
	}
}

bool UArenaRules_MUT::UpdateBotObjective(AArenaBotController* Bot, FArenaBotObjective& Objective)
{
	const AArenaCharacter* Target = Cast<AArenaCharacter>(Objective.Actor.Get());
	if (!IsValid(Target) || Target->IsDead())
	{
		return false;
	}
	const bool bMutantExists = Mutant.IsValid();
	if (Objective.Tag == ArenaMUT::TagChaseMutant && !HasFlag(Target->GetController(), FlagMutant))
	{
		return false;
	}
	if (Objective.Tag == ArenaMUT::TagHunt && bMutantExists && !HasFlag(Bot, FlagMutant) && !HasFlag(Bot, FlagBottomFeeder))
	{
		return false; // a Mutant appeared: go after it instead
	}
	if (Objective.Tag == ArenaMUT::TagHunt && HasFlag(Target->GetController(), FlagMutant) && !HasFlag(Bot, FlagMutant))
	{
		return false; // prey turned into the Mutant: re-evaluate (chase objective)
	}
	return Super::UpdateBotObjective(Bot, Objective);
}

float UArenaRules_MUT::GetBotEnemyWeight(AArenaBotController* Bot, AArenaCharacter* Candidate) const
{
	if (!Candidate || HasFlag(Bot, FlagMutant))
	{
		return 1.f;
	}
	return HasFlag(Candidate->GetController(), FlagMutant) ? 0.25f : 1.f;
}

// =============================================================================================
// HUD
// =============================================================================================

void UArenaRules_MUT::DrawHUD(AArenaHUD* HUD, UCanvas* Canvas)
{
	const AArenaGameState* GS = GetGameState();
	APlayerController* PC = HUD ? HUD->GetOwningPlayerController() : nullptr;
	const AArenaPlayerState* MyPS = PC ? PC->GetPlayerState<AArenaPlayerState>() : nullptr;
	if (!GS || !MyPS || !Canvas)
	{
		return;
	}
	const FArenaDraw& D = HUD->GetDraw();
	const AArenaPlayerState* MutantPS = FindFlagged(GS, FlagMutant);
	const AArenaPlayerState* FeederPS = FindFlagged(GS, FlagBottomFeeder);
	if (HUD->IsUTHud())
	{
		FVector MutantLoc;
		const FVector* MutantLocPtr = nullptr;
		const APawn* MutantPawn = MutantPS && MutantPS != MyPS ? MutantPS->GetPawn() : nullptr;
		if (MutantPawn)
		{
			MutantLoc = MutantPawn->GetActorLocation();
			MutantLocPtr = &MutantLoc;
		}
		HUD->DrawUTMutant(MutantPS && MutantPS != MyPS ? MutantPS->GetPlayerName() : FString(), MutantLocPtr, FeederPS == MyPS);
		return;
	}
	const FLinearColor MutCol = ArenaMUT::MutantColor();

	// ---- panel under the score: who is the Mutant / Bottom Feeder ----
	const float Right = D.W() - D.S(24.f);
	const float PW = D.S(230.f);
	const float PH = D.S(84.f);
	const float X = Right - PW;
	const float Top = HUD->GetScoreInfoBottom() + D.S(8.f);
	D.Panel(X, Top, PW, PH, MutCol);
	D.Text(TEXT("MUTANT"), X + D.S(18.f), Top + D.S(8.f), ArenaHudStyle::TextDim(), D.S(13.f));
	D.Text(MutantPS ? (MutantPS == MyPS ? FString(TEXT("YOU")) : MutantPS->GetPlayerName()) : FString(TEXT("none - first kill mutates")),
		X + D.S(18.f), Top + D.S(22.f), MutantPS ? MutCol : ArenaHudStyle::TextDim(), D.S(MutantPS ? 20.f : 15.f));
	D.Text(TEXT("BOTTOM FEEDER"), X + D.S(18.f), Top + D.S(46.f), ArenaHudStyle::TextDim(), D.S(13.f));
	D.Text(FeederPS ? (FeederPS == MyPS ? FString(TEXT("YOU")) : FeederPS->GetPlayerName()) : FString(TEXT("-")),
		X + D.S(18.f), Top + D.S(60.f), FeederPS ? ArenaMUT::FeederColor() : ArenaHudStyle::TextDim(), D.S(16.f));

	// ---- Mutant locator ----
	if (MutantPS && MutantPS != MyPS)
	{
		const AArenaCharacter* MutantPawn = Cast<AArenaCharacter>(MutantPS->GetPawn());
		if (MutantPawn && MutantPawn->IsAlive() && MutantPawn != PC->GetViewTarget())
		{
			ArenaMUT::DrawWorldMarker(HUD, Canvas, MutantPawn->GetActorLocation() + FVector(0.f, 0.f, 130.f), TEXT("MUTANT"), MutCol);
		}
	}

	// ---- role banner ----
	if (GS->Phase == EArenaMatchPhase::Ended)
	{
		return;
	}
	const float Pulse = 0.65f + 0.35f * FMath::Sin(HUD->Now() * 4.f);
	if (MyPS == MutantPS)
	{
		D.Text(TEXT("YOU ARE THE MUTANT"), D.W() * 0.5f, D.S(150.f), ArenaHudStyle::WithAlpha(MutCol, Pulse), D.S(26.f), EArenaAlign::Center);
	}
	else if (MyPS == FeederPS)
	{
		D.Text(TEXT("BOTTOM FEEDER - anyone is fair game"), D.W() * 0.5f, D.S(150.f), ArenaHudStyle::WithAlpha(ArenaMUT::FeederColor(), Pulse), D.S(22.f), EArenaAlign::Center);
	}
	else if (MutantPS)
	{
		D.Text(TEXT("Hunt the Mutant"), D.W() * 0.5f, D.S(150.f), ArenaHudStyle::WithAlpha(ArenaHudStyle::TextWhite(), 0.7f), D.S(18.f), EArenaAlign::Center);
	}
}

FString UArenaRules_MUT::GetScoreboardExtra(const AArenaPlayerState* Player) const
{
	if (!Player)
	{
		return FString();
	}
	FString Role;
	if (Player->ModeFlags & FlagMutant)
	{
		Role = TEXT("MUTANT");
	}
	else if (Player->ModeFlags & FlagBottomFeeder)
	{
		Role = TEXT("FEEDER");
	}
	if (Player->ObjectiveScore > 0)
	{
		const FString Kills = FString::Printf(TEXT("%d as mutant"), Player->ObjectiveScore);
		Role = Role.IsEmpty() ? Kills : Role + TEXT("  ") + Kills;
	}
	return Role;
}

FString UArenaRules_MUT::GetScoreboardHeaderExtra(const AArenaGameState* GS) const
{
	const AArenaPlayerState* MutantPS = FindFlagged(GS, FlagMutant);
	return MutantPS ? FString::Printf(TEXT("Mutant: %s"), *MutantPS->GetPlayerName()) : FString(TEXT("No Mutant yet"));
}

#if !UE_BUILD_SHIPPING
static FAutoConsoleCommandWithWorld GArenaTestMutant(TEXT("arena.TestMutant"), TEXT("The own player becomes the Mutant, as by his first kill (development)."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		const AArenaGameMode* const Mode = World ? World->GetAuthGameMode<AArenaGameMode>() : nullptr;
		if (UArenaRules_MUT* const Rules = Mode ? Cast<UArenaRules_MUT>(Mode->GetRules()) : nullptr)
		{
			Rules->MakeMutant(World->GetFirstPlayerController());
		}
	}));
#endif
