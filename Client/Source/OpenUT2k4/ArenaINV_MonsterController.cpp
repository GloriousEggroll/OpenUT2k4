#include "ArenaINV_MonsterController.h"
#include "OpenUT2k4.h"
#include "ArenaCharacter.h"
#include "ArenaCharacterMovement.h"
#include "ArenaDamage.h"
#include "ArenaScriptEffects.h"
#include "ArenaGameMode.h"
#include "ArenaINV_Monster.h"
#include "ArenaNavGraph.h"
#include "ArenaPlayerController.h"
#include "ArenaSPData.h"
#include "ArenaTypes.h"
#include "ArenaUE2World.h"
#include "ArenaRules_INV.h"
#include "ArenaWeapon.h"
#include "ArenaWeaponHand.h"
#include "ArenaWeapons.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "CollisionQueryParams.h"
#include "GameFramework/PhysicsVolume.h"

namespace ArenaINVAI
{
	constexpr double Unit = ArenaUE2World::Scale;
	constexpr double TurnToDeg = 360.0 / 65536.0;
	constexpr double RepathInterval = 2.5;
	/** Nav graph nodes sit at floor + standard capsule half height. */
	constexpr float NavNodeHeight = ArenaTuning::CapsuleHalfHeight;
	/** One that flies goes its way so high above it (cm). */
	constexpr double FlyHeight = 140.0;
	// constants of MonsterController
	constexpr double MaxStakeOutDist = 2000.0, MinStrafeDist = 200.0, HeightAdvantage = 320.0, MinViewDist = 200.0, MaxStepHeight = 35.0, CombatStyle = 0.2, AimError = 600.0;

	double Rnd() { return FMath::FRand(); }

	/** Trace(…, false) from there to there: what of the level is met. */
	bool HitWorld(const UWorld& World, const FVector& From, const FVector& To, FHitResult& Hit)
	{
		FCollisionResponseParams R;
		R.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
		R.CollisionResponse.SetResponse(ECC_PhysicsBody, ECR_Ignore);
		R.CollisionResponse.SetResponse(ECC_Projectile, ECR_Ignore);
		return World.LineTraceSingleByChannel(Hit, From, To, ECC_Visibility, FCollisionQueryParams(SCENE_QUERY_STAT(INVMonsterSight), false), R);
	}

	/** Weapon.SuggestDefenseStyle of what one holds, and bMeleeWeapon. */
	double GetDefenseStyle(const AArenaCharacter& Its)
	{
		static const TMap<FString, double> Styles = { { TEXT("ClassicSniperRifle"), 0.2 }, { TEXT("SniperRifle"), 0.2 }, { TEXT("Redeemer"), -1.0 }, { TEXT("LinkGun"), -0.4 },
			{ TEXT("FlakCannon"), -0.4 }, { TEXT("ShieldGun"), -0.8 }, { TEXT("Painter"), 2.0 }, { TEXT("ONSAVRiL"), 0.5 } };
		const AArenaWeapon* const Held = Its.GetCurrentWeapon();
		const double* const Found = Held ? Styles.Find(FPaths::GetExtension(ArenaWeaponHand::UE2WeaponClass(Held->GetClass()))) : nullptr;
		return Found ? *Found : 0.0;
	}

	bool HoldsShieldGun(const AArenaCharacter& Its)
	{
		return Its.GetCurrentWeapon() && Its.GetCurrentWeapon()->IsA<AWeap_Gauntlet>();
	}

	bool IsPlayer(const AArenaCharacter& Its) { return !Its.IsA<AArenaINV_Monster>(); }

	bool IsOver(const UWorld& World)
	{
		const AArenaGameMode* const GM = World.GetAuthGameMode<AArenaGameMode>();
		return GM && !GM->IsPlaying();
	}

	FVector GetEye(const AArenaCharacter& Its)
	{
		return Its.GetPlace() + FVector(0.0, 0.0, Its.BaseEyeHeight);
	}
}

using namespace ArenaINVAI;

AArenaINV_MonsterController::AArenaINV_MonsterController()
{
	PrimaryActorTick.bCanEverTick = true;
	bWantsPlayerState = false; // the Invasion rules create a hidden (inactive) player state for kill messages
	bAttachToPawn = false;
}

AArenaINV_Monster* AArenaINV_MonsterController::GetMonster() const
{
	return Cast<AArenaINV_Monster>(GetPawn());
}

double AArenaINV_MonsterController::Now() const
{
	return GetWorld()->GetTimeSeconds();
}

bool AArenaINV_MonsterController::IsFalling() const
{
	const ACharacter* const M = GetCharacter();
	return M && M->GetCharacterMovement()->IsFalling();
}

const TCHAR* AArenaINV_MonsterController::GetMode() const
{
	static const TCHAR* const Names[] = { TEXT("None"), TEXT("RestFormation"), TEXT("Hunting"), TEXT("Charging"), TEXT("TacticalMove"), TEXT("RangedAttack"), TEXT("StakeOut"),
		TEXT("WaitForAnim"), TEXT("WaitingForLanding") };
	return Names[int32(State)];
}

bool AArenaINV_MonsterController::IsFree(const UWorld& World, const FVector& From, const FVector& To)
{
	FHitResult Hit;
	return !HitWorld(World, From, To, Hit);
}

void AArenaINV_MonsterController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	LastProgressTime = float(Now());
	LookAt = Now() + 0.2 * Rnd();
	PaceTimer(GetCombatTime());
	if (InPawn)
	{
		LastPosition = InPawn->GetActorLocation();
		SetControlRotation(InPawn->GetActorRotation());
		LookTo(nullptr, LastPosition + InPawn->GetActorForwardVector() * 500.0);
	}
	SetSkill(Skill);
}

void AArenaINV_MonsterController::OnUnPossess()
{
	Super::OnUnPossess();
	State = EState::None;
	// Monsters live for one pawn: the controller (and its hidden player state) goes away shortly after.
	SetLifeSpan(0.5f);
}

void AArenaINV_MonsterController::ResetAfterTeleport()
{
	Path.Reset();
	PathLinks.Reset();
	NextRepathTime = 0.0;
	StuckTime = 0.f;
	LastProgressTime = float(Now());
	if (const APawn* const P = GetPawn())
	{
		LastPosition = P->GetActorLocation();
	}
}

void AArenaINV_MonsterController::SetSkill(float InSkill)
{
	Skill = FMath::Clamp(InSkill, 0.f, 7.f);
	if (AArenaINV_Monster* const M = GetMonster())
	{
		// (SetMaxDesiredSpeed; it goes for how fast it falls, too)
		M->SetSpeedShare(State == EState::TacticalMove && Skill < 4.f ? 0.4f + 0.08f * Skill : Skill > 3.f ? 1.f : 0.6f + 0.1f * Skill);
	}
}

double AArenaINV_MonsterController::GetTurnRate() const
{
	return Skill > 7.f ? 90000.0 : Skill >= 4.f ? 20000.0 + 7000.0 * Skill : 30000.0 + 4000.0 * Skill;
}

// ---------------------------------------------------------------------------------------------
// The frame
// ---------------------------------------------------------------------------------------------

void AArenaINV_MonsterController::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	AArenaINV_Monster* const M = GetMonster();
	if (!M || M->IsDead())
	{
		return;
	}
	if (bJumpHeld)
	{
		M->StopJumping();
		bJumpHeld = false;
	}
	if (State == EState::None)
	{
		Decide(); // (Possess)
	}
	if (AArenaCharacter* const Its = Enemy.Get(); !Its || Its->IsDead())
	{
		Enemy = nullptr;
	}
	if (bLandedNow)
	{
		bLandedNow = false;
		if (State == EState::WaitForLanding)
		{
			bJustLanded = true;
			Decide();
		}
	}
	if (Now() >= LookAt)
	{
		LookAt = Now() + 0.12 + 0.08 * Rnd();
		Look(*M);
	}
	MayFall(*M);
	TickMove(*M, DeltaSeconds);
	Run();
	if (Now() >= TimerAt && !M->IsDead())
	{
		OnTimer(*M); // (after its state's code, as every actor's)
	}
	TickJumps(*M, DeltaSeconds);
	if (!M->CanStrafe() && (M->GetCharacterMovement()->IsFlying() || M->GetCharacterMovement()->IsSwimming()))
	{
		M->Drive = M->GetBodyRotation().Vector(); // (measured: who can't strafe goes where it looks in the air, whatever it is about)
	}
	FVector Input = M->Drive;
	const uint32 Before = Changes;
	MeetOthers(*M, DeltaSeconds, Input);
	if (Changes != Before)
	{
		Run(); // (what it does about whom it met begins at once)
	}
	if (GetMonster() == M && !Input.IsNearlyZero())
	{
		M->AddMovementInput(Input, 1.f);
	}

	// Progress tracking (the rules recall monsters that make none for a long time)
	if (const FVector Loc = M->GetActorLocation(); FVector::DistSquared(Loc, LastPosition) > FMath::Square(150.0))
	{
		LastPosition = Loc;
		LastProgressTime = float(Now());
	}
}

void AArenaINV_MonsterController::UpdateControlRotation(float DeltaTime, bool bUpdatePawn)
{
	AArenaINV_Monster* const M = GetMonster();
	if (!M || M->IsDead())
	{
		return;
	}
	const FVector To = GetLookPlace() - M->GetPlace();
	if (To.IsNearlyZero(1.0))
	{
		return;
	}
	// Measured: it turns as fast as its controller (not its pawn) says, and a quarter slower until it has faced a new enemy
	const FRotator Want = To.Rotation();
	const double Most = GetTurnRate() * TurnToDeg * (bEnemyAcquired ? 1.0 : 0.75) * DeltaTime;
	FRotator R = GetControlRotation().GetNormalized();
	R.Yaw = FMath::FixedTurn(R.Yaw, Want.Yaw, Most);
	R.Pitch = FMath::FixedTurn(R.Pitch, Want.Pitch, Most);
	R.Roll = 0.0;
	SetControlRotation(R);
	if (bUpdatePawn)
	{
		M->FaceRotation(R, DeltaTime);
	}
	if (Focus.IsValid() && Focus == Enemy && FMath::Abs(FMath::FindDeltaAngleDegrees(R.Yaw, Want.Yaw)) < 1.0)
	{
		bEnemyAcquired = true;
	}
}

void AArenaINV_MonsterController::LookTo(AArenaCharacter* Whom, const FVector& Where)
{
	Focus = Whom;
	FocalPoint = Whom ? Whom->GetPlace() : Where;
}

FVector AArenaINV_MonsterController::GetLookPlace() const
{
	const AArenaCharacter* const Its = Focus.Get();
	return Its ? Its->GetPlace() : FocalPoint;
}

// ---------------------------------------------------------------------------------------------
// States
// ---------------------------------------------------------------------------------------------

void AArenaINV_MonsterController::Go(EState New, int32 At)
{
	const uint32 Mine = ++Changes;
	const bool bOther = New != State;
	if (bOther)
	{
		EndState();
		if (Mine != Changes)
		{
			return;
		}
	}
	State = New;
	Step = At;
	Wait = EWait::None;
	Move = EMove::None;
	if (bOther)
	{
		bTellsUnseen = bTellsBump = true;
		BeginState();
	}
}

void AArenaINV_MonsterController::BeginState()
{
	AArenaINV_Monster* const M = GetMonster();
	UArenaCharacterMovement* const Its = M ? Cast<UArenaCharacterMovement>(M->GetCharacterMovement()) : nullptr;
	if (!Its)
	{
		return;
	}
	switch (State)
	{
	case EState::Rest:
		Enemy = nullptr;
		Its->bStopAtLedges = Its->bUE2Walking = true;
		break;
	case EState::TacticalMove:
		bForcedDirection = false;
		Its->bStopAtLedges = true;
		SetSkill(Skill);
		break;
	case EState::RangedAttack:
		StopStartTime = Now();
		bHasFired = false;
		M->Drive = FVector::ZeroVector;
		if (!Target.IsValid())
		{
			Target = Enemy;
		}
		break;
	case EState::StakeOut:
		StopStartTime = Now();
		M->Drive = FVector::ZeroVector;
		if (Enemy.IsValid())
		{
			LookTo(nullptr, bEnemyInfoValid ? LastSeenPos : Enemy->GetPlace());
			if (!bEnemyInfoValid || !HasClearShot(FocalPoint) || (Now() - LastSeenTime > 6.0 && Rnd() < 0.5))
			{
				FindStakeOutView(*M);
			}
		}
		break;
	case EState::WaitForLanding:
		bJustLanded = false;
		break;
	default:
		break;
	}
}

void AArenaINV_MonsterController::EndState()
{
	AArenaINV_Monster* const M = GetMonster();
	UArenaCharacterMovement* const Its = M ? Cast<UArenaCharacterMovement>(M->GetCharacterMovement()) : nullptr;
	if (!Its)
	{
		return;
	}
	Its->bStopAtLedges = false;
	if (State == EState::Rest || State == EState::TacticalMove)
	{
		Its->bUE2Walking = false;
		State = EState::None;
		SetSkill(Skill);
	}
}

void AArenaINV_MonsterController::Sleep(double Seconds, int32 Next)
{
	WakeAt = Now() + Seconds;
	SleptIn = GFrameCounter;
	Await(EWait::Sleep, Next);
}

void AArenaINV_MonsterController::Await(EWait What, int32 Next)
{
	Wait = What;
	Step = Next;
}

bool AArenaINV_MonsterController::IsWaiting(const AArenaINV_Monster& M)
{
	switch (Wait)
	{
	case EWait::None:
		return false;
	case EWait::Sleep:
		// (as UT2004's: not in the same frame, then in the one that comes nearest to its time)
		if (SleptIn == GFrameCounter || WakeAt - Now() >= 0.5 * GetWorld()->GetDeltaSeconds() || WakeAt <= 0.0)
		{
			return true;
		}
		break;
	case EWait::Turn: // (FinishRotation)
		if (const FVector To = GetLookPlace() - M.GetPlace();
			!To.IsNearlyZero(1.0) && FMath::Abs(FMath::FindDeltaAngleDegrees(GetControlRotation().Yaw, To.Rotation().Yaw)) > 2000.0 * TurnToDeg)
		{
			return true;
		}
		break;
	case EWait::Land:
		if (IsFalling())
		{
			return true;
		}
		break;
	case EWait::Move:
	case EWait::Forever:
		return true;
	}
	Wait = EWait::None;
	return false;
}

void AArenaINV_MonsterController::Run()
{
	// (as in UE2 the code goes on until it has to wait for something)
	for (int32 i = 0; i < 8; ++i)
	{
		AArenaINV_Monster* const M = GetMonster();
		if (!M || M->IsDead() || State == EState::None || IsWaiting(*M))
		{
			return;
		}
		RunStep(*M);
	}
}

void AArenaINV_MonsterController::RunStep(AArenaINV_Monster& M)
{
	const uint32 Mine = Changes;
	const auto DecideOr = [this, Mine](int32 Next)
	{
		Decide();
		if (Mine == Changes)
		{
			Sleep(0.1, Next); // (nothing came of it)
		}
	};
	AArenaCharacter* const Its = Enemy.Get();
	const auto AwaitLanding = [&](int32 Next)
	{
		if (IsFalling())
		{
			LookTo(Its, Its ? FVector::ZeroVector : GetLookPlace());
			Await(EWait::Land, Next);
		}
		else
		{
			Step = Next;
		}
	};

	switch (State)
	{
	case EState::Rest:
		switch (Step)
		{
		case 0:
			Await(EWait::Land, 1);
			break;
		case 1: // Camping
			M.Drive = FVector::ZeroVector;
			LookTo(nullptr, FMath::VRand() * Unit);
			LookAlongWall(M);
			Await(EWait::Turn, 2);
			break;
		case 2:
			Sleep(3.0 + Rnd(), 3);
			break;
		case 3: // Moving
			Await(EWait::Land, 4);
			break;
		case 4:
			if (!TestDirection(M, FMath::VRand()))
			{
				TestDirection(M, FMath::VRand());
			}
			Step = 5;
			break;
		case 5:
			if (M.IsAttacking())
			{
				Sleep(0.5, 5);
			}
			else
			{
				WalkTo(Destination, nullptr, 6);
			}
			break;
		default:
			if (M.GetDef().bCanFly && M.GetCharacterMovement()->IsMovingOnGround())
			{
				M.GetCharacterMovement()->SetMovementMode(MOVE_Flying);
			}
			DecideOr(0);
			break;
		}
		break;

	case EState::Charging:
		switch (Step)
		{
		case 0:
			AwaitLanding(1);
			break;
		case 1:
			if (!Its)
			{
				DecideOr(1);
			}
			else if (M.IsAttacking())
			{
				Sleep(0.35, 1);
			}
			else if (!FindWay(M, false))
			{
				Go(EState::TacticalMove);
			}
			else
			{
				WalkToward(1.0, 2);
			}
			break;
		default:
			DecideOr(1);
			break;
		}
		break;

	case EState::TacticalMove:
		switch (Step)
		{
		case 0:
			AwaitLanding(1);
			break;
		case 1:
			if (Its)
			{
				PickTacticalPlace(M);
				Step = 2;
			}
			else
			{
				DecideOr(1);
			}
			break;
		case 2: // DoMove
			Step = M.CanStrafe() ? 4 : 3;
			break;
		case 3: // WaitForAnim
			if (M.IsAttacking())
			{
				Sleep(0.5, 3);
			}
			else
			{
				WalkTo(Destination, nullptr, 5);
			}
			break;
		case 4: // DoStrafeMove
			WalkTo(Destination, Its, 5);
			break;
		case 5:
			if (Its && bForcedDirection && Now() - StartTacticalTime < 0.2)
			{
				if (Skill > 2.0 + 3.0 * Rnd())
				{
					bMustCharge = true;
					DecideOr(9);
				}
				else
				{
					AttackFromAfar(Its);
				}
			}
			else
			{
				const bool bDone = !Its || IsEnemyVisible() || !IsFree(*GetWorld(), Its->GetPlace(), LastSeeingPos) || M.PrefersMelee() || !M.CanStrafe();
				Step = bDone ? 9 : 6;
			}
			break;
		case 6: // RecoverEnemy
			Sleep(0.1 + 0.2 * Rnd(), 7);
			break;
		case 7:
			Destination = LastSeeingPos + (LastSeeingPos - M.GetPlace()).GetSafeNormal() * (4.0 * M.GetDef().Radius * Unit);
			WalkTo(Destination, Its, 8);
			break;
		case 8:
			Step = 9;
			FireAt(Its);
			break;
		default:
			DecideOr(9);
			break;
		}
		break;

	case EState::RangedAttack:
		switch (Step)
		{
		case 0:
			if (!Target.IsValid())
			{
				DecideOr(0);
				break;
			}
			bHasFired = false;
			LookTo(Target.Get());
			Sleep(0.001, 1); // (the next frame)
			break;
		case 1:
			if (const AArenaCharacter* const Whom = Target.Get(); Whom
				&& FVector::DotProduct(M.GetActorForwardVector().GetSafeNormal2D(), (Whom->GetPlace() - M.GetPlace()).GetSafeNormal2D()) < 0.93)
			{
				Await(EWait::Turn, 2);
			}
			else
			{
				Step = 2;
			}
			break;
		case 2:
			bHasFired = true;
			Sleep(0.1, 3);
			if (Target == Enemy)
			{
				FireAtEnemy();
			}
			else
			{
				FireAt(Target.Get());
			}
			break;
		case 3:
			if (M.PrefersMelee() || !Target.IsValid() || Target != Enemy || M.IsBoss())
			{
				DecideOr(0);
				break;
			}
			LookTo(Target.Get());
			Sleep(0.2 + (0.5 + 0.5 * Rnd()) * 0.4 * (7.0 - Skill), 4);
			break;
		default:
			DecideOr(0);
			break;
		}
		break;

	case EState::Hunting:
		switch (Step)
		{
		case 0:
			Await(EWait::Land, 1);
			break;
		case 1:
			Step = 2;
			if (Its && CanSee(*Its))
			{
				SeePlayer(*Its);
			}
			break;
		case 2:
			if (M.IsAttacking())
			{
				Sleep(0.35, 2);
				break;
			}
			PickHuntingPlace(M);
			if (Mine != Changes)
			{
				break;
			}
			if (Now() - ChallengeTime > 10.0)
			{
				ChallengeTime = Now();
				M.Challenge();
			}
			if (Step == 2)
			{
				WalkToward(10.0, 3);
			}
			break;
		case 4: // AdjustFromWall
			WalkTo(Destination, nullptr, 0);
			break;
		case 5:
			WalkTo(Destination, nullptr, 3);
			break;
		default:
			DecideOr(0);
			break;
		}
		break;

	case EState::StakeOut:
		switch (Step)
		{
		case 0:
			M.Drive = FVector::ZeroVector;
			LookTo(nullptr, GetLookPlace());
			Await(EWait::Turn, 1);
			break;
		case 1:
			Sleep(1.0 + Rnd(), 2);
			break;
		default:
			DecideOr(0);
			break;
		}
		break;

	case EState::WaitForAnim:
	case EState::WaitForLanding:
		Await(EWait::Forever, 0);
		break;

	case EState::None:
		break;
	}
}

void AArenaINV_MonsterController::OnAnimEnd()
{
	if (const AArenaINV_Monster* const M = GetMonster(); M && State == EState::WaitForAnim && !M->IsAttacking())
	{
		Decide();
	}
}

void AArenaINV_MonsterController::OnLanded()
{
	bLandedNow = true;
	AArenaINV_Monster* const M = GetMonster();
	if (!M)
	{
		return;
	}
	M->Drive = FVector::ZeroVector; // (measured: whoever lands stops running, unless a move goes on)
	// (NotifyLanded: it lands beyond where it wanted to go)
	if (Wait == EWait::Move && Move == EMove::Toward && FVector::DotProduct(M->GetVelocity(), ((bToEnemy && Enemy.IsValid() ? Enemy->GetPlace() : MoveGoal) - M->GetPlace()).GetSafeNormal2D()) < 0.0)
	{
		MoveUntil = 0.0;
	}
}

void AArenaINV_MonsterController::FlyOff(const FVector& Where)
{
	Destination = Where;
	Go(EState::TacticalMove, 2);
}

void AArenaINV_MonsterController::StandStill()
{
	if (const AArenaINV_Monster* const M = GetMonster())
	{
		Destination = M->GetPlace();
		Go(EState::TacticalMove, 3);
	}
}

void AArenaINV_MonsterController::NoteStrike()
{
	LastStrikeTime = LastProgressTime = float(Now());
}

// ---------------------------------------------------------------------------------------------
// Decisions
// ---------------------------------------------------------------------------------------------

void AArenaINV_MonsterController::Decide()
{
	AArenaINV_Monster* const M = GetMonster();
	if (!M || M->IsDead() || Deciding > 3)
	{
		return;
	}
	ChooseAttackCounter = ChooseAttackTime == Now() ? ChooseAttackCounter + 1 : 0;
	ChooseAttackTime = Now();
	if (M->GetDef().bTryToWalk && M->IsInAir() && Deciding == 0 && ChooseAttackCounter == 0)
	{
		TryToWalk(*M);
	}
	++Deciding;
	DecideNow(*M);
	--Deciding;
}

void AArenaINV_MonsterController::TryToWalk(AArenaINV_Monster& M)
{
	// just above ground: so it lands
	const double Radius = M.GetDef().Radius * Unit, Height = AArenaINV_Monster::GetHeight(M) * Unit;
	FHitResult Hit;
	if (!M.GetPhysicsVolume()->bWaterVolume
		&& ArenaDamage::TraceBox(GetWorld(), M.GetPlace(), M.GetPlace() - FVector(0.0, 0.0, 100.0 * Unit), FVector(Radius, Radius, Height), FCollisionQueryParams(SCENE_QUERY_STAT(INVMonsterLand), false, &M), Hit, false, UArenaScriptEffects::GetClassOf(M))
		&& Hit.ImpactNormal.Z > 0.7)
	{
		M.Descend();
	}
}

void AArenaINV_MonsterController::DecideNow(AArenaINV_Monster& M)
{
	bHasFired = false;
	if (M.IsRooted() && M.IsAttacking())
	{
		M.Drive = FVector::ZeroVector;
		Go(EState::WaitForAnim);
		return;
	}
	if (M.GetCharacterMovement()->MovementMode == MOVE_None)
	{
		M.GetCharacterMovement()->SetMovementMode(M.GetDef().bFlying ? MOVE_Flying : MOVE_Falling);
	}
	if (IsFalling() && !(State == EState::WaitForLanding && bJustLanded))
	{
		if (State == EState::WaitForLanding)
		{
			BeginState();
		}
		else
		{
			Go(EState::WaitForLanding);
		}
		return;
	}
	const AArenaCharacter* Its = Enemy.Get();
	if (Its && (Its->IsDead() || (IsPlayer(*Its) && IsOver(*GetWorld()))))
	{
		Enemy = nullptr;
	}
	if (!Enemy.IsValid() || !IsEnemyVisible())
	{
		FindNewEnemy();
	}
	if (Enemy.IsValid())
	{
		FightEnemy(M, true);
	}
	else
	{
		Go(EState::Rest);
	}
}

void AArenaINV_MonsterController::FightEnemy(AArenaINV_Monster& M, bool bCanCharge)
{
	if (Enemy == FailedHuntEnemy && FailedHuntTime == Now())
	{
		if (!IsPlayer(*Enemy))
		{
			FindNewEnemy();
		}
		if (Enemy == FailedHuntEnemy)
		{
			if (!IsEnemyVisible() && LastRespawnTime != Now() && Now() - LastSeenTime > 15.0)
			{
				// (it hasn't got at anybody for long: it turns up somewhere else)
				LastRespawnTime = Now();
				EnemyVisibilityTime = -1.0;
				const AArenaGameMode* const GM = GetWorld()->GetAuthGameMode<AArenaGameMode>();
				if (UArenaRules_INV* const Rules = GM ? Cast<UArenaRules_INV>(GM->GetRules()) : nullptr; Rules && !Rules->IsSeen(M))
				{
					Rules->PutElsewhere(M);
				}
			}
			if (!IsEnemyVisible())
			{
				Go(EState::Rest);
				return;
			}
			bCanCharge = false;
		}
	}
	AArenaCharacter& Its = *Enemy;
	const bool bOldForcedCharge = bMustCharge;
	bMustCharge = false;
	const FVector To = (Its.GetPlace() - M.GetPlace()) / Unit;
	const double Distance = To.Size();
	double Aggression = 1.5 * Rnd() - 0.8 + 2.0 * CombatStyle + Rnd() * FVector::DotProduct((Its.GetVelocity() - M.GetVelocity()).GetSafeNormal(), To.GetSafeNormal());
	Aggression += 2.0 * GetDefenseStyle(Its);
	if (Distance > MaxStakeOutDist)
	{
		Aggression += 0.5;
	}
	bool bFarAway = false;
	if (!M.IsInAir())
	{
		if (To.Z < -HeightAdvantage)
		{
			Aggression = FMath::Max(0.0, Aggression - 1.0 + CombatStyle);
		}
		else if (Skill < 4.f && Distance > 0.65 * MaxStakeOutDist)
		{
			bFarAway = true;
			Aggression += 0.5;
		}
		else if (To.Z > AArenaINV_Monster::GetHeight(M)) // below enemy
		{
			Aggression += CombatStyle;
		}
	}
	if (!IsEnemyVisible())
	{
		if (bCanCharge)
		{
			Go(EState::Hunting);
		}
		else
		{
			HoldPlace();
		}
		return;
	}

	Target = Enemy;
	if (M.PrefersMelee() || (bCanCharge && bOldForcedCharge) || (bCanCharge && Skill < 5.f && bFarAway && Aggression > 1.0 && Rnd() < 0.5))
	{
		Go(EState::Charging);
		return;
	}
	if (Rnd() > 0.17 * (Skill - 1.0) && !DefendsMelee(Distance))
	{
		AttackFromAfar(&Its);
		return;
	}
	if (bCanCharge && Aggression > 1.0)
	{
		Go(EState::Charging);
		return;
	}
	if (!M.CanStrafe())
	{
		AttackFromAfar(&Its);
		return;
	}
	if (M.GetDef().bCanDodge && Rnd() < 0.7 && Rnd() * Skill > 3.0)
	{
		TryToDuck(M, FRotationMatrix(M.GetBodyRotation()).GetUnitAxis(EAxis::Y) * (Rnd() < 0.5 ? -1.0 : 1.0));
	}
	Go(EState::TacticalMove);
}

void AArenaINV_MonsterController::AttackFromAfar(AArenaCharacter* Whom)
{
	Target = Whom;
	Go(EState::RangedAttack);
}

void AArenaINV_MonsterController::HoldPlace()
{
	const AArenaINV_Monster* const M = GetMonster();
	if (State == EState::StakeOut && M && Enemy.IsValid())
	{
		// (twice in a row)
		LookTo(nullptr, bEnemyInfoValid ? LastSeenPos : Enemy->GetPlace());
		if (Rnd() < 0.3 || !IsFree(*GetWorld(), FocalPoint + FVector(0.0, 0.0, 0.9 * Enemy->GetHalfHeight()), M->GetPlace() + FVector(0.0, 0.0, 0.8 * M->GetHalfHeight())))
		{
			FindStakeOutView(*M);
		}
	}
	Go(EState::StakeOut);
}

bool AArenaINV_MonsterController::TryToDuck(AArenaINV_Monster& M, FVector Way)
{
	if (M.GetPhysicsVolume()->bWaterVolume)
	{
		return false;
	}
	Way.Z = 0.0;
	const double Radius = M.GetDef().Radius * Unit;
	const FVector Half(Radius, Radius, M.GetHalfHeight()), Own = M.GetPlace();
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(INVMonsterDuck), false, &M);
	FHitResult Hit;
	bool bHit = false;
	for (int32 Side = 0;; ++Side)
	{
		bHit = ArenaDamage::TraceBox(GetWorld(), Own, Own + Way * (240.0 * Unit), Half, Query, Hit, false, UArenaScriptEffects::GetClassOf(M));
		if (!bHit || FVector::Dist(Hit.Location, Own) > 150.0 * Unit)
		{
			break;
		}
		if (Side == 1)
		{
			return false;
		}
		Way *= -1.0;
	}
	const FVector There = bHit ? FVector(Hit.Location) : Own + Way * (240.0 * Unit);
	if (!ArenaDamage::TraceBox(GetWorld(), There, There - FVector(0.0, 0.0, MaxStepHeight * Unit), Half, Query, Hit, false, UArenaScriptEffects::GetClassOf(M)))
	{
		return false;
	}
	M.Evade(Way.GetSafeNormal());
	return true;
}

bool AArenaINV_MonsterController::TryStrafe(AArenaINV_Monster& M, FVector Way)
{
	const double Radius = M.GetDef().Radius * Unit;
	const FVector Half(Radius, Radius, M.GetHalfHeight()), Own = M.GetPlace();
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(INVMonsterStrafe), false, &M);
	FHitResult Hit;
	if (ArenaDamage::TraceBox(GetWorld(), Own, Own + Way * (MinStrafeDist * Unit), Half, Query, Hit, false, UArenaScriptEffects::GetClassOf(M)))
	{
		Way *= -1.0;
		if (ArenaDamage::TraceBox(GetWorld(), Own, Own + Way * (MinStrafeDist * Unit), Half, Query, Hit, false, UArenaScriptEffects::GetClassOf(M)))
		{
			return false;
		}
	}
	const FVector There = Own + Way * (MinStrafeDist * Unit);
	if (M.GetCharacterMovement()->IsMovingOnGround() && !ArenaDamage::TraceBox(GetWorld(), There, There - FVector(0.0, 0.0, MaxStepHeight * Unit), Half, Query, Hit, false, UArenaScriptEffects::GetClassOf(M)))
	{
		return false;
	}
	Destination = Own + Way * (2.0 * MinStrafeDist * Unit);
	Go(EState::TacticalMove, 4);
	return true;
}

// ---------------------------------------------------------------------------------------------
// Attacks
// ---------------------------------------------------------------------------------------------

double AArenaINV_MonsterController::GetCombatTime() const
{
	return 1.2 - 0.09 * Skill;
}

void AArenaINV_MonsterController::PaceTimer(double Seconds)
{
	TimerPace = Seconds;
	TimerAt = Now() + Seconds;
}

void AArenaINV_MonsterController::OnTimer(AArenaINV_Monster& M)
{
	TimerAt = FMath::Max(TimerAt + TimerPace, Now());
	switch (State)
	{
	case EState::Rest:
	case EState::StakeOut:
		bTellsBump = true;
		PaceTimer(GetCombatTime());
		break;
	case EState::Hunting:
		PaceTimer(GetCombatTime());
		StopFiring();
		break;
	case EState::Charging:
	case EState::TacticalMove:
		bTellsBump = true;
		Target = Enemy;
		FireAtEnemy();
		break;
	case EState::RangedAttack:
		if (M.PrefersMelee())
		{
			PaceTimer(GetCombatTime());
			StopFiring();
			Decide();
		}
		else
		{
			FireAtEnemy();
		}
		break;
	case EState::WaitForLanding:
		if (Focus == Enemy)
		{
			FireAtEnemy();
		}
		else
		{
			PaceTimer(GetCombatTime());
		}
		break;
	default: // (who waits for the end of an attack has no code for it: afterwards it tries at the old pace again)
		break;
	}
}

void AArenaINV_MonsterController::FireAtEnemy()
{
	if (Enemy.IsValid())
	{
		PaceTimer(0.1); // (UT2004 thinks that it never succeeds, so it goes on trying)
		FireAt(Enemy.Get());
	}
	else
	{
		PaceTimer(GetCombatTime());
	}
}

void AArenaINV_MonsterController::FireAt(AArenaCharacter* Whom)
{
	AArenaINV_Monster* const M = GetMonster();
	Whom = Whom ? Whom : Enemy.Get();
	if (M && Whom && Focus == Whom && !Whom->IsDead())
	{
		Target = Whom;
		M->Attack(*Whom);
	}
}

void AArenaINV_MonsterController::StopFiring()
{
	if (State == EState::RangedAttack && bHasFired)
	{
		bHasFired = false;
		Decide();
	}
}

bool AArenaINV_MonsterController::IsStopped() const
{
	const AArenaINV_Monster* const M = GetMonster();
	return State == EState::RangedAttack || State == EState::StakeOut || (M && M->IsRooted());
}

bool AArenaINV_MonsterController::DefendsMelee(double Distance) const
{
	const AArenaCharacter* const Its = Enemy.Get();
	return Its && Distance < 1000.0 && HoldsShieldGun(*Its);
}

double AArenaINV_MonsterController::GetAimError(const AArenaCharacter& Whom, double Distance, bool bDefendsMelee) const
{
	// MonsterController.AdjustAimError
	const AArenaINV_Monster& M = *GetMonster();
	const FVector To = Whom.GetPlace() - M.GetPlace(), Moves = Whom.GetVelocity();
	double Error = AimError * (Whom.IsHardToSee() ? 2.5 : 1.0);
	Error *= FMath::Min(5.0, 12.0 - 11.0 * FVector::DotProduct(To.GetSafeNormal(), (To + 1.2 * Moves - M.GetVelocity()).GetSafeNormal()));
	Error *= bDefendsMelee ? 0.5 : 1.0;
	Error *= Moves.IsNearlyZero(1.0) ? 0.6 : 1.0;
	if (IsStopped() && Now() > StopStartTime)
	{
		Error *= Skill > 4.f ? 0.9 : 1.0;
		Error *= FMath::Clamp((2.0 - 0.08 * Skill - Rnd()) / (Now() - StopStartTime + 0.4), 0.7, 1.0);
	}
	Error *= bDefendsMelee ? 1.0 : 3.3 - 0.37 * (Skill + 0.5 * Rnd());
	if ((Skill < 7.f || Rnd() < 0.5) && Now() - LastPainTime < 0.2)
	{
		Error *= 1.3;
	}
	Error *= IsFalling() || Whom.GetCharacterMovement()->IsFalling() ? 1.6 : 1.0;
	Error *= AcquireTime > Now() - 0.5 - 0.6 * (7.0 - Skill) ? 1.5 : 1.0;
	return FMath::FRandRange(-Error, Error);
}

FRotator AArenaINV_MonsterController::AdjustAim(const FVector& Start, const AArenaCharacter* Whom) const
{
	const AArenaINV_Monster* const M = GetMonster();
	const UWorld& World = *GetWorld();
	Whom = Whom ? Whom : Enemy.Get();
	if (!M || !Whom)
	{
		return GetControlRotation();
	}
	FHitResult Hit;
	if (State == EState::StakeOut)
	{
		FVector Spot = GetLookPlace();
		if (HitWorld(World, Start, Spot, Hit))
		{
			const FVector Beside = Spot + Hit.ImpactNormal * (2.0 * Whom->GetHalfHeight());
			Spot = IsFree(World, Start, Beside) ? Beside : Spot;
		}
		return (Spot - Start).Rotation();
	}

	const FVector There = Whom->GetPlace();
	const double Height = Whom->GetHalfHeight(), Distance = FVector::Dist(There, M->GetPlace()) / Unit, Speed = FMath::Max(double(M->GetDef().Shot.Speed), 1.0);
	const bool bFalls = Whom->GetCharacterMovement()->IsFalling();
	double Error = GetAimError(*Whom, Distance, Whom == Enemy.Get() && DefendsMelee(Distance));
	FVector Spot = There;
	if (Skill >= 4.f)
	{
		// it leads
		FVector Moves = Whom->GetVelocity();
		const double Seconds = Distance * Unit / Speed;
		if (bFalls)
		{
			Moves.Z = FMath::Min(Moves.Z + FMath::Max(-400.0, -950.0 * FMath::Min(1.0, Seconds)) * Unit, 0.0);
		}
		Spot += FMath::Min(1.0, 0.7 + 0.6 * Rnd()) * Seconds * Moves;
		Spot.Z = FMath::Min(There.Z, Spot.Z);
		bool bClean = IsFree(World, Start, Spot);
		if (!bFalls && Rnd() < 0.55 && FVector::Dist(Spot, Start) > 1000.0 * Unit)
		{
			bClean = bClean && FVector::DotProduct(Whom->GetActorForwardVector(), Whom->GetVelocity().GetSafeNormal()) >= 0.71;
		}
		if (!bClean)
		{
			Spot = Rnd() < 0.3 ? There : 0.5 * (Spot + There);
		}
	}
	Spot.Z = There.Z;
	bool bClean = IsFree(World, Start, Spot);
	if (!bClean)
	{
		Spot.Z = There.Z + 0.9 * Height;
		bClean = IsFree(World, Start, Spot);
	}
	if (!bClean && Whom == Enemy.Get() && bEnemyInfoValid)
	{
		Spot = LastSeenPos;
		Spot.Z -= M->GetPlace().Z >= LastSeenPos.Z ? 0.4 * Height : 0.0;
		if (HitWorld(World, Start, Spot, Hit))
		{
			Spot = LastSeenPos + Hit.ImpactNormal * (2.0 * Height);
		}
	}

	FRotator Aim = (Spot - Start).Rotation();
	const double Yaw = Aim.Yaw, Own = GetControlRotation().Yaw;
	Error *= TurnToDeg;
	// (ScriptedController.SetFireYaw: no farther aside than 45 degrees)
	const auto Bound = [Own](double Its) { return Own + FMath::Clamp(FMath::FindDeltaAngleDegrees(Own, Its), -45.0, 45.0); };
	Aim.Yaw = Bound(Yaw + Error);
	const double Ahead = FMath::Min(FVector::Dist(Spot, Start), 400.0 * Unit);
	Spot = Start + Aim.Vector() * Ahead;
	if (HitWorld(World, Start, Spot, Hit))
	{
		bool bBlocked = true;
		if (Hit.ImpactNormal.Z < 0.7)
		{
			Aim.Yaw = Bound(Yaw - Error);
			Spot = Start + Aim.Vector() * Ahead;
			bBlocked = HitWorld(World, Start, Spot, Hit);
		}
		if (bBlocked)
		{
			Spot += Hit.ImpactNormal * (2.0 * Height);
			if (Skill >= 4.f && HitWorld(World, Start, Spot, Hit))
			{
				Spot += Hit.ImpactNormal * Height;
			}
			Aim = (Spot - Start).Rotation();
		}
	}
	return Aim;
}

void AArenaINV_MonsterController::OnHurt(APawn* By, float Damage)
{
	AArenaINV_Monster* const M = GetMonster();
	if (!M || M->IsDead() || Damage <= 0.f)
	{
		return;
	}
	LastPainTime = Now();
	AArenaCharacter* const Other = Cast<AArenaCharacter>(By);
	// (DamageAttitudeTo)
	if (Other && Other != M && SetEnemy(Other, true))
	{
		Decide();
	}
	if (State == EState::Charging && Enemy.IsValid() && Rnd() * Damage >= 0.15 * CombatStyle * M->Health)
	{
		// (StrafeFromDamage)
		FVector Way = FVector::CrossProduct((Enemy->GetPlace() - M->GetPlace()).GetSafeNormal(), FVector::UpVector).GetSafeNormal();
		TryStrafe(*M, FVector::DotProduct(M->GetVelocity(), Way) > 0.0 ? -Way : Way);
	}
	else if (State == EState::StakeOut)
	{
		if (Other && Other == Enemy.Get())
		{
			AcquireTime = Now();
		}
		Decide();
	}
}

// ---------------------------------------------------------------------------------------------
// Enemies
// ---------------------------------------------------------------------------------------------

bool AArenaINV_MonsterController::HasLineOfSight(const AArenaCharacter& Other) const
{
	const AArenaINV_Monster* const M = GetMonster();
	if (!M)
	{
		return false;
	}
	const FVector Eye = GetEye(*M);
	return IsFree(*GetWorld(), Eye, Other.GetPlace()) || IsFree(*GetWorld(), Eye, GetEye(Other));
}

bool AArenaINV_MonsterController::CanSee(const AArenaCharacter& Other) const
{
	const AArenaINV_Monster* const M = GetMonster();
	if (!M)
	{
		return false;
	}
	const FVector To = Other.GetPlace() - M->GetPlace();
	const double Distance = To.Size() / Unit, Edge = Skill < 2.f ? 0.7 : Skill > 5.f ? 0.0 : 1.0 - 0.2 * Skill;
	return Distance < 12000.0 && !(Other.IsHardToSee() && Distance > 350.0) && FVector::DotProduct(To.GetSafeNormal(), GetControlRotation().Vector()) > Edge && HasLineOfSight(Other);
}

bool AArenaINV_MonsterController::IsEnemyVisible()
{
	const AArenaCharacter* const Its = Enemy.Get();
	if (EnemyVisibilityTime != Now())
	{
		EnemyVisibilityTime = Now();
		bEnemyIsVisible = Its && HasLineOfSight(*Its);
	}
	return bEnemyIsVisible;
}

void AArenaINV_MonsterController::RememberEnemy()
{
	const AArenaINV_Monster* const M = GetMonster();
	if (M && Enemy.IsValid())
	{
		LastSeenTime = Now();
		LastSeenPos = Enemy->GetPlace();
		LastSeeingPos = M->GetPlace();
		bEnemyInfoValid = true;
	}
}

void AArenaINV_MonsterController::ChangeEnemy(AArenaCharacter& New, bool bSeen)
{
	Enemy = &New;
	EnemyVisibilityTime = -1.0;
	bEnemyAcquired = false;
	AcquireTime = Now();
	LastSeenTime = -1000.0;
	bEnemyInfoValid = false;
	if (bSeen)
	{
		RememberEnemy();
	}
	if (const AArenaINV_Monster* const M = GetMonster())
	{
		M->Challenge();
	}
}

bool AArenaINV_MonsterController::FindNewEnemy()
{
	const AArenaINV_Monster* const M = GetMonster();
	if (!M || IsOver(*GetWorld()))
	{
		return false;
	}
	AArenaCharacter* Best = nullptr;
	double BestDistance = 0.0;
	bool bSeesBest = false;
	for (TActorIterator<AArenaCharacter> It(GetWorld()); It; ++It)
	{
		if (It->IsDead() || !IsPlayer(**It) || !It->GetController())
		{
			continue;
		}
		const double Distance = FVector::Dist(It->GetPlace(), M->GetPlace());
		if (!Best)
		{
			Best = *It;
			BestDistance = Distance;
			bSeesBest = CanSee(**It);
		}
		else if (!bSeesBest || Distance < BestDistance)
		{
			const bool bSees = CanSee(**It);
			if (bSees || (!bSeesBest && Distance < BestDistance))
			{
				Best = *It;
				BestDistance = Distance;
				bSeesBest = bSees;
			}
		}
	}
	if (!Best || Best == Enemy.Get())
	{
		return false;
	}
	ChangeEnemy(*Best, bSeesBest);
	return true;
}

bool AArenaINV_MonsterController::SetEnemy(AArenaCharacter* New, bool bHates)
{
	const AArenaINV_Monster* const M = GetMonster();
	if (!M || !New || New->IsDead() || New == Enemy.Get() || New == M || !New->GetController() || (IsPlayer(*New) && IsOver(*GetWorld())))
	{
		return false;
	}
	bool bNewMonster = false;
	if (const AArenaINV_Monster* const Other = Cast<AArenaINV_Monster>(New))
	{
		int32 People = 0;
		for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
		{
			++People;
		}
		bNewMonster = bHates && People < 4 && !M->IsKinOf(*Other);
		if (!bNewMonster)
		{
			return false;
		}
	}
	if ((bNewMonster && HasLineOfSight(*New)) || !Enemy.IsValid() || !IsEnemyVisible())
	{
		ChangeEnemy(*New, CanSee(*New));
		return true;
	}
	if (!CanSee(*New) || (!bHates && !IsPlayer(*Enemy) && IsPlayer(*New)))
	{
		return false;
	}
	const double Distance = FVector::Dist(Enemy->GetPlace(), M->GetPlace()) / Unit;
	if (Distance < M->GetDef().MeleeRange || Distance <= 1.7 * FVector::Dist(New->GetPlace(), M->GetPlace()) / Unit)
	{
		return false;
	}
	ChangeEnemy(*New, true);
	return true;
}

void AArenaINV_MonsterController::Look(AArenaINV_Monster& M)
{
	// (what the engine tells: EnemyNotVisible, SeePlayer)
	if (AArenaCharacter* const Its = Enemy.Get())
	{
		if (HasLineOfSight(*Its))
		{
			RememberEnemy();
			bTellsUnseen = true;
		}
		else if (bTellsUnseen)
		{
			LoseSight();
		}
	}
	const bool bBlind = State == EState::Charging || State == EState::TacticalMove || State == EState::RangedAttack || State == EState::WaitForAnim || State == EState::None;
	if (bBlind || IsOver(*GetWorld()))
	{
		return;
	}
	TArray<AArenaCharacter*, TInlineAllocator<16>> Seen;
	for (TActorIterator<AArenaCharacter> It(GetWorld()); It; ++It)
	{
		if (!It->IsDead() && IsPlayer(**It) && It->GetController() && CanSee(**It))
		{
			Seen.Add(*It);
		}
	}
	const uint32 Mine = Changes;
	for (AArenaCharacter* const Its : Seen)
	{
		if (Mine == Changes)
		{
			SeePlayer(*Its);
		}
	}
}

void AArenaINV_MonsterController::SeePlayer(AArenaCharacter& Seen)
{
	AArenaINV_Monster* const M = GetMonster();
	const auto NoteSeen = [this]()
	{
		EnemyVisibilityTime = Now();
		bEnemyIsVisible = true;
		RememberEnemy();
	};
	if (State == EState::Hunting && &Seen == Enemy.Get())
	{
		if (Now() - ChallengeTime > 7.0)
		{
			ChallengeTime = Now();
			M->Challenge();
		}
		NoteSeen();
		LookTo(&Seen);
		Decide();
		return;
	}
	if (State == EState::StakeOut)
	{
		if (&Seen == Enemy.Get())
		{
			NoteSeen();
			if (Rnd() < 0.5)
			{
				LookTo(&Seen);
				FireAt(&Seen);
			}
			Decide();
		}
		else if (SetEnemy(&Seen))
		{
			NoteSeen();
			Decide();
		}
		return;
	}
	if ((ChooseAttackCounter < 2 || ChooseAttackTime != Now()) && SetEnemy(&Seen))
	{
		Decide();
	}
	if (&Seen == Enemy.Get())
	{
		NoteSeen();
	}
}

void AArenaINV_MonsterController::LoseSight()
{
	// EnemyNotVisible
	EnemyVisibilityTime = Now();
	bEnemyIsVisible = false;
	switch (State)
	{
	case EState::Charging:
	case EState::RangedAttack:
		Decide();
		break;
	case EState::TacticalMove:
		bTellsUnseen = false;
		if (IsFree(*GetWorld(), Enemy->GetPlace(), LastSeeingPos) && bEnemyInfoValid)
		{
			Go(EState::TacticalMove, 6);
		}
		else
		{
			Decide();
		}
		break;
	default:
		break;
	}
}

bool AArenaINV_MonsterController::HasClearShot(const FVector& Where) const
{
	const AArenaINV_Monster* const M = GetMonster();
	const AArenaCharacter* const Its = Enemy.Get();
	const UWorld& World = *GetWorld();
	return M && Its && FVector::Dist(Its->GetPlace(), Where) <= MaxStakeOutDist * Unit && IsFree(World, GetEye(*M), Where) && IsFree(World, GetEye(*Its), Where)
		&& IsFree(World, M->GetPlace(), Where + FVector(0.0, 0.0, 0.9 * Its->GetHalfHeight()));
}

void AArenaINV_MonsterController::OnKilled(const AController* Killer, const APawn* Killed)
{
	AArenaINV_Monster* const M = GetMonster();
	if (!M || M->IsDead())
	{
		return;
	}
	if (Killer == this)
	{
		M->Celebrate();
	}
	const AArenaCharacter* const Its = Cast<AArenaCharacter>(Killed);
	if (Its && (Its == Enemy.Get() || (!Enemy.IsValid() && IsPlayer(*Its))))
	{
		Enemy = nullptr;
		FindNewEnemy();
	}
}

void AArenaINV_MonsterController::ReportNoise(APawn& Maker, const FVector& Location, float Loudness)
{
	AArenaCharacter* const Its = Cast<AArenaCharacter>(&Maker);
	for (TActorIterator<AArenaINV_MonsterController> It(Maker.GetWorld()); Its && It; ++It)
	{
		// (HearNoise; Pawn.HearingThreshold 2800, through walls as far as our bots do)
		const AArenaINV_Monster* const M = It->GetMonster();
		const bool bDeaf = It->State == EState::Charging || It->State == EState::TacticalMove || It->State == EState::RangedAttack || It->State == EState::WaitForAnim || It->State == EState::None;
		const double Range = 2800.0 * Unit * FMath::Sqrt(Loudness);
		if (!M || M == Its || M->IsDead() || bDeaf || Its == It->Enemy.Get())
		{
			continue;
		}
		const double Distance = FVector::Dist(M->GetPlace(), Location);
		if (Distance < Range && (Distance < Range * 0.35 || IsFree(*M->GetWorld(), GetEye(*M), Location)) && (It->ChooseAttackCounter < 2 || It->ChooseAttackTime != It->Now()) && It->SetEnemy(Its))
		{
			It->Decide();
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Ways
// ---------------------------------------------------------------------------------------------

void AArenaINV_MonsterController::PickTacticalPlace(AArenaINV_Monster& M)
{
	// TacticalMove.PickDestination
	const bool bWalks = M.GetCharacterMovement()->IsMovingOnGround();
	bChangeDir = false;
	FVector At = (Enemy->GetPlace() - M.GetPlace()).GetSafeNormal();
	const FVector Side = FVector::CrossProduct(At, FVector::UpVector) * FVector(1.0, 1.0, bWalks ? 0.0 : 1.0);
	At.Z = bWalks ? 0.0 : FMath::Max(0.0, At.Z);
	const double Share = FMath::Max(0.4 * Rnd() - 0.2, FMath::Clamp(2.0 * Rnd() - 0.65, -0.7, 0.7));
	FVector Ahead = At * Share;
	if (M.GetDef().bCanFly)
	{
		Ahead.Z += (M.GetPlace().Z - Enemy->GetPlace().Z < 1000.0 * Unit ? 1.0 : -0.7) * Rnd();
	}
	const FVector Aside = Side * (FMath::Max(0.0, 1.0 - FMath::Abs(Share)) * (bStrafeDir ? -1.0 : 1.0));
	bStrafeDir = !bStrafeDir;
	if (!TryDirection(M, Ahead + Aside, false) && !TryDirection(M, Ahead - Aside, false))
	{
		bForcedDirection = true;
		StartTacticalTime = Now();
		TryDirection(M, Ahead + Aside, true);
	}
}

bool AArenaINV_MonsterController::TryDirection(AArenaINV_Monster& M, const FVector& Way, bool bForced)
{
	// EngageDirection
	const double Radius = M.GetDef().Radius, Height = AArenaINV_Monster::GetHeight(M);
	const FVector Own = M.GetPlace(), Least = Own + Way * (MinStrafeDist * Unit);
	if (!bForced)
	{
		const FCollisionQueryParams Query(SCENE_QUERY_STAT(INVMonsterEngage), false, &M);
		FVector Half = FVector(Radius, Radius, FMath::Max(6.0, Height - Radius)) * Unit;
		FHitResult Hit;
		if (ArenaDamage::TraceBox(GetWorld(), Own, Least, Half, Query, Hit, false, UArenaScriptEffects::GetClassOf(M)))
		{
			return false;
		}
		if (M.GetCharacterMovement()->IsMovingOnGround())
		{
			Half.X = Half.Y = FMath::Min(14.0, 0.5 * Radius) * Unit;
			if (!ArenaDamage::TraceBox(GetWorld(), Least, Least - FVector(0.0, 0.0, (Radius + MaxStepHeight) * Unit), Half, Query, Hit, false, UArenaScriptEffects::GetClassOf(M)))
			{
				return false;
			}
		}
	}
	const double Distance = FVector::Dist(Enemy->GetPlace(), Own) / Unit;
	Destination = Least + Way * ((0.5 * MinStrafeDist + FMath::Min(Distance, MinStrafeDist * (Rnd() + Rnd()))) * Unit);
	return true;
}

void AArenaINV_MonsterController::PickHuntingPlace(AArenaINV_Monster& M)
{
	// Hunting.PickDestination; Step 2: it goes toward somebody or the next point of its way (FindWay), 5: to Destination
	AArenaCharacter* const Its = Enemy.Get();
	if (!Its)
	{
		Decide();
		return;
	}
	if (CanReach(M, *Its))
	{
		Destination = Its->GetPlace();
		Step = 5;
		return;
	}
	const UWorld& World = *GetWorld();
	const FVector Eye = GetEye(M), Own = M.GetPlace();
	const double Radius = M.GetDef().Radius * Unit;
	const bool bSeesLast = bEnemyInfoValid && IsFree(World, Eye, LastSeenPos);
	if (FindWay(M, true))
	{
		return;
	}
	if (!bEnemyInfoValid)
	{
		Enemy = nullptr;
		Decide();
		return;
	}
	Destination = LastSeeingPos;
	bEnemyInfoValid = false;
	Step = 5;
	if (IsFree(World, Eye, Its->GetPlace()) && FVector::Dist(Own, Destination) > Radius)
	{
		SeePlayer(*Its);
		return;
	}
	FVector Next = LastSeenPos - Its->GetVelocity().GetSafeNormal() * Radius;
	Next.Z = LastSeenPos.Z + M.GetHalfHeight() - Its->GetHalfHeight();
	if (IsFree(World, Eye, Next))
	{
		Destination = Next;
	}
	else if (bSeesLast)
	{
		if (FVector::Dist2D(Own, LastSeenPos) < Radius)
		{
			Go(EState::StakeOut);
			return;
		}
		Destination = LastSeenPos;
	}
	else
	{
		// (FindViewSpot)
		const FVector Side = FRotationMatrix(GetControlRotation()).GetUnitAxis(EAxis::Y);
		Destination = Own + Side * (2.5 * Radius) * (IsFree(World, Own + Side * (2.0 * Radius), Its->GetPlace()) ? 1.0 : -1.0);
		Step = 4;
	}
}

bool AArenaINV_MonsterController::TestDirection(const AArenaINV_Monster& M, const FVector& Way)
{
	const FVector Own = M.GetPlace();
	const double Radius = M.GetDef().Radius * Unit;
	FVector Pick = Way * (MinStrafeDist * (1.0 + 2.0 * Rnd()) * Unit);
	FHitResult Hit;
	Destination = Own + Pick;
	if (HitWorld(*GetWorld(), Own, Own + Pick + Way * (1.5 * Radius), Hit))
	{
		Destination = Hit.Location + (Hit.ImpactNormal - Way) * (2.0 * Radius);
		if (!IsFree(*GetWorld(), Own, Destination))
		{
			return false;
		}
	}
	Pick = Destination - Own;
	Pick.Z = M.GetCharacterMovement()->IsMovingOnGround() ? 0.0 : Pick.Z;
	return Pick.Size() > MinStrafeDist * Unit;
}

void AArenaINV_MonsterController::LookAlongWall(const AArenaINV_Monster& M)
{
	// NearWall
	const UWorld& World = *GetWorld();
	const FVector Ahead = GetControlRotation().Vector(), Eye = GetEye(M);
	FHitResult Hit;
	if (!HitWorld(World, Eye, Eye + Ahead * (MinViewDist * Unit), Hit))
	{
		return;
	}
	const FVector Along = FVector::CrossProduct(Hit.ImpactNormal, FVector::UpVector).GetSafeNormal() * (MinViewDist * Unit * (Rnd() < 0.5 ? -1.0 : 1.0));
	LookTo(nullptr, M.GetPlace() + (IsFree(World, Eye, Eye + Along) ? Along : IsFree(World, Eye, Eye - Along) ? -Along : Ahead * (-300.0 * Unit)));
}

void AArenaINV_MonsterController::FindStakeOutView(const AArenaINV_Monster& M)
{
	// FindNewStakeOutDir
	const AArenaGameMode* const GM = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	const AArenaNavGraph* const Nav = GM ? GM->GetNavGraph() : nullptr;
	if (!Nav || !Enemy.IsValid())
	{
		return;
	}
	const FVector Own = M.GetPlace(), Eye = GetEye(M), At = (Enemy->GetPlace() - Own).GetSafeNormal();
	double Best = 0.0;
	for (const FArenaNavNode& Node : Nav->GetNodes())
	{
		const FVector Way = Node.Location - Own;
		const double Distance = Way.Size() / Unit;
		if (Distance < MaxStakeOutDist && Distance > MinStrafeDist)
		{
			const double Value = FVector::DotProduct(At, Way.GetSafeNormal()) + Rnd();
			if (Value > Best && IsFree(*GetWorld(), Eye, Node.Location))
			{
				Best = Value;
				LookTo(nullptr, Node.Location + FVector(0.0, 0.0, 0.5 * M.GetHalfHeight()));
			}
		}
	}
}

bool AArenaINV_MonsterController::IsWalkableStraight(const AArenaINV_Monster& M, const FVector& To) const
{
	// Pawn.actorReachable: it goes there in thought, with its whole body, up and down the steps on the way
	constexpr double Stride = 120.0, Longest = 6000.0, Deepest = 260.0, Shrink = 2.0;
	const UCapsuleComponent& Body = *M.GetCapsuleComponent();
	const UCharacterMovementComponent& Mover = *M.GetCharacterMovement();
	const double Up = Mover.MaxStepHeight, HalfHeight = Body.GetScaledCapsuleHalfHeight();
	FCollisionQueryParams Query(SCENE_QUERY_STAT(INVMonsterWalk), false, &M);
	FCollisionResponseParams Meets;
	Body.InitSweepCollisionParams(Query, Meets);
	Meets.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
	const FCollisionShape Shape = FCollisionShape::MakeCapsule(FMath::Max(Body.GetScaledCapsuleRadius() - float(Shrink), 10.f), float(HalfHeight - Shrink));
	const auto Sweep = [&](const FVector& From, const FVector& Where, FHitResult& Hit)
	{
		return GetWorld()->SweepSingleByChannel(Hit, From, Where, FQuat::Identity, ECC_Pawn, Shape, Query, Meets) && !Hit.bStartPenetrating;
	};
	FVector At = M.GetActorLocation();
	double Left = FVector::Dist2D(At, To);
	if (Left > Longest)
	{
		return false;
	}
	const FVector Way = (To - At).GetSafeNormal2D();
	FHitResult Hit;
	if (FMath::Abs(To.Z - At.Z) < Up && !Sweep(At + FVector(0.0, 0.0, Up), FVector(To.X, To.Y, At.Z + Up), Hit))
	{
		// (nothing in the way: only the floor is left to be looked at)
		bool bFloor = true;
		for (double Gone = 0.0; Gone < Left && bFloor; Gone += Stride)
		{
			const FVector P = At + Way * Gone;
			bFloor = GetWorld()->LineTraceSingleByChannel(Hit, P, P - FVector(0.0, 0.0, HalfHeight + Up), ECC_Pawn, Query, Meets);
		}
		if (bFloor)
		{
			return true;
		}
	}
	for (int32 Steps = 0; Left > 1.0 && Steps < 80; ++Steps)
	{
		const FVector High = At + FVector(0.0, 0.0, Sweep(At, At + FVector(0.0, 0.0, Up), Hit) ? Hit.Distance : Up);
		double Gone = FMath::Min(Left, Stride);
		if (Sweep(High, High + Way * Gone, Hit))
		{
			// (a slope that it can climb is no obstacle, if it gets on at all)
			if (Hit.Distance < 5.f || Hit.ImpactNormal.Z < Mover.GetWalkableFloorZ())
			{
				return false;
			}
			Gone = Hit.Distance;
		}
		const FVector Over = High + Way * Gone;
		if (!Sweep(Over, Over - FVector(0.0, 0.0, Up + Deepest), Hit))
		{
			return false; // (a pit)
		}
		At = Hit.Location;
		Left -= Gone;
	}
	return FMath::Abs(At.Z - To.Z) < HalfHeight + ArenaTuning::CapsuleHalfHeight;
}

bool AArenaINV_MonsterController::CanReach(const AArenaINV_Monster& M, const AArenaCharacter& Other) const
{
	if (M.IsInAir())
	{
		return !GetWorld()->SweepTestByObjectType(M.GetPlace(), Other.GetPlace(), FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic),
			FCollisionShape::MakeSphere(FMath::Min(M.GetCapsuleComponent()->GetScaledCapsuleRadius(), 40.f)), FCollisionQueryParams(SCENE_QUERY_STAT(INVMonsterReach), false, &M));
	}
	return IsFree(*GetWorld(), M.GetPlace(), Other.GetPlace()) && IsWalkableStraight(M, Other.GetActorLocation());
}

void AArenaINV_MonsterController::Repath(const AArenaINV_Monster& M, const FVector& Goal)
{
	const AArenaGameMode* GM = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	AArenaNavGraph* Nav = GM ? GM->GetNavGraph() : nullptr;
	NextRepathTime = Now() + RepathInterval * FMath::FRandRange(0.8, 1.2);
	PathGoal = Goal;
	Path.Reset();
	PathLinks.Reset();
	// The graph lives at standard capsule height: query from our feet + that height.
	bPathFailed = !Nav || Nav->NumNodes() == 0 || !Nav->FindPath(M.GetFeetLocation() + FVector(0.f, 0.f, NavNodeHeight), Goal, Path, PathLinks);
}

bool AArenaINV_MonsterController::FindWay(AArenaINV_Monster& M, bool bReachChecked)
{
	AArenaCharacter& Its = *Enemy;
	bToEnemy = bJumpLink = false;
	if (!bReachChecked && CanReach(M, Its))
	{
		Path.Reset();
		PathLinks.Reset();
		bToEnemy = true;
		return true;
	}
	const FVector Goal = Its.GetActorLocation(), Own = M.GetActorLocation();
	if (Path.Num() == 0 || bPathFailed || Now() >= NextRepathTime || FVector::DistSquared(Goal, PathGoal) > FMath::Square(400.0))
	{
		Repath(M, Goal);
	}
	const bool bFlies = M.IsInAir();
	const double Feet = M.GetFeetLocation().Z + NavNodeHeight, Reach = FMath::Max(90.0, M.GetDef().CapsuleRadius + 50.0);
	while (Path.Num() > 0)
	{
		const double Above = Feet - Path[0].Z;
		if (FVector::Dist2D(Own, Path[0]) >= Reach || Above <= (bFlies ? -200.0 : -60.0) || Above >= (bFlies ? 500.0 : 160.0))
		{
			break;
		}
		Path.RemoveAt(0);
		PathLinks.RemoveAt(0);
	}
	if (Path.Num() > 0)
	{
		MoveGoal = Path[0] + FVector(0.0, 0.0, bFlies ? FlyHeight : 0.0);
		bJumpLink = PathLinks[0] == EArenaNavLinkType::Jump;
		return true;
	}
	if (!bPathFailed)
	{
		bToEnemy = true; // (our network ends here: the rest of the way is straight)
		return true;
	}
	FailedHuntTime = Now();
	FailedHuntEnemy = Enemy;
	return false;
}

AArenaCharacter* AArenaINV_MonsterController::GetFacing(double Strafing)
{
	// FaceActor
	AArenaCharacter* const Its = Enemy.Get();
	const AArenaINV_Monster* const M = GetMonster();
	if (!Its || !M || bToEnemy)
	{
		return Its; // (also if it hasn't seen him for long: he is what it goes to)
	}
	if (Now() - LastSeenTime > 4.0 - Strafing)
	{
		return nullptr;
	}
	const double Along = FVector::DotProduct((Its->GetPlace() - M->GetPlace()).GetSafeNormal2D(), (MoveGoal - M->GetPlace()).GetSafeNormal2D());
	if (Along > 0.85)
	{
		return Its;
	}
	return Skill < 2.0 + Rnd() || Along < 0.3 || Skill < (5.0 + Strafing) * Rnd() || 0.4 * Along + 0.8 < Rnd() ? nullptr : Its;
}

FVector AArenaINV_MonsterController::AvoidObstacles(const AArenaINV_Monster& M, const FVector& Way) const
{
	const FVector Own = M.GetActorLocation();
	const FCollisionQueryParams Q(SCENE_QUERY_STAT(INVFlyerAvoid), false, &M);
	FHitResult Hit;
	if (!GetWorld()->SweepSingleByObjectType(Hit, Own, Own + Way * 200.0, FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionShape::MakeSphere(M.GetCapsuleComponent()->GetScaledCapsuleRadius()), Q)
		|| Hit.bStartPenetrating)
	{
		return Way;
	}
	// Slide along the obstacle and climb a little
	FVector Slide = FVector::VectorPlaneProject(Way, Hit.ImpactNormal);
	if (Slide.IsNearlyZero())
	{
		Slide = FVector::CrossProduct(Hit.ImpactNormal, FVector::UpVector);
	}
	return (Slide.GetSafeNormal() + Hit.ImpactNormal * 0.5 + FVector(0.0, 0.0, Hit.ImpactNormal.Z < -0.5 ? 0.0 : 0.4)).GetSafeNormal();
}

// ---------------------------------------------------------------------------------------------
// Moving
// ---------------------------------------------------------------------------------------------

void AArenaINV_MonsterController::WalkTo(const FVector& Where, AArenaCharacter* Facing, int32 Next)
{
	const AArenaINV_Monster& M = *GetMonster();
	MoveGoal = Where;
	bToEnemy = bJumpLink = false;
	Move = EMove::To;
	LookTo(Facing, Where);
	FVector Way = Where - M.GetPlace();
	Way.Z = M.IsInAir() ? Way.Z : 0.0;
	MoveUntil = Now() + 1.0 + 1.3 * Way.Size() / FMath::Max(M.GetCharacterMovement()->GetMaxSpeed(), 50.f);
	Await(EWait::Move, Next);
}

void AArenaINV_MonsterController::WalkToward(double Strafing, int32 Next)
{
	const AArenaINV_Monster& M = *GetMonster();
	Move = EMove::Toward;
	LookTo(GetFacing(Strafing), MoveGoal);
	MoveUntil = Now() + (bToEnemy ? 1.2 : 1.0 + 1.3 * FVector::Dist(MoveGoal, M.GetPlace()) / FMath::Max(M.GetCharacterMovement()->GetMaxSpeed(), 50.f));
	Await(EWait::Move, Next);
}

void AArenaINV_MonsterController::EndMove(bool bThere)
{
	if (AArenaINV_Monster* const M = bThere ? GetMonster() : nullptr)
	{
		M->Drive = FVector::ZeroVector;
	}
	Wait = EWait::None;
	Move = EMove::None;
	AdjustUntil = 0.0;
}

void AArenaINV_MonsterController::TickMove(AArenaINV_Monster& M, float DeltaSeconds)
{
	if (Wait != EWait::Move)
	{
		return;
	}
	const AArenaCharacter* const Its = Enemy.Get();
	const UCharacterMovementComponent& Mover = *M.GetCharacterMovement();
	if ((bToEnemy && !Its) || (Now() >= MoveUntil && !Mover.IsFalling()))
	{
		EndMove(false);
		return;
	}
	if (M.IsRooted() && Move == EMove::Toward)
	{
		// Measured: who follows somebody waits for the end of its attack, and doesn't ask meanwhile whether it has arrived; who goes to a place goes on
		M.Drive = FVector::ZeroVector;
		return;
	}
	const FVector Own = M.GetPlace();
	const bool bFlies = M.IsInAir() || Mover.IsSwimming();
	const bool bAside = Now() < AdjustUntil;
	// (measured: who flies at somebody aims at 0.7 of the height above his middle)
	const FVector Above(0.0, 0.0, bToEnemy && Mover.IsFlying() ? 0.7 * Its->GetHalfHeight() : 0.0);
	FVector Way = (bAside ? AdjustLoc : bToEnemy ? Its->GetPlace() + Above : MoveGoal) - Own;
	Way.Z = bFlies ? Way.Z : 0.0;
	// Measured: it has arrived at a place that lies within its own body (who walks only looks at the ground plan), and at
	// somebody when his body comes within its reach, or within one and a half times its own radius if it reaches farther
	const double Side = Way.Size2D(), Radius = M.GetHalfWidth(), Height = M.GetHalfHeight();
	const bool bThere = Side < Radius && (!bFlies || FMath::Abs(Way.Z) < Height);
	if (bAside)
	{
		AdjustUntil = bThere ? 0.0 : AdjustUntil;
	}
	else if (bToEnemy ? Side < Radius + Its->GetHalfWidth() + FMath::Min(1.5 * Radius, M.GetDef().MeleeRange * Unit) && FMath::Abs(Its->GetPlace().Z - Own.Z) < Height + Its->GetHalfHeight()
		: Move == EMove::To ? bThere
		// (the points of our own network)
		: FVector::Dist2D(MoveGoal, Own) < FMath::Max(90.0, M.GetDef().CapsuleRadius + 50.0) && FMath::Abs(MoveGoal.Z - Own.Z) < (bFlies ? 300.0 : 160.0))
	{
		EndMove(true);
		return;
	}
	M.Drive = Way.GetSafeNormal();
	if (bFlies && !bToEnemy)
	{
		M.Drive = AvoidObstacles(M, M.Drive);
	}
}

void AArenaINV_MonsterController::MayFall(const AArenaINV_Monster& M)
{
	UArenaCharacterMovement* const Mover = Cast<UArenaCharacterMovement>(M.GetCharacterMovement());
	const AArenaCharacter* const Its = Enemy.Get();
	if (State != EState::Charging || !bToEnemy || !Its || !Mover || Mover->bStopAtLedges || !Mover->IsMovingOnGround() || Mover->Velocity.IsNearlyZero(20.0))
	{
		return;
	}
	const UCapsuleComponent& Body = *M.GetCapsuleComponent();
	const FVector Ahead = M.GetActorLocation() + Mover->Velocity.GetSafeNormal2D() * (Body.GetScaledCapsuleRadius() + 0.1 * Mover->Velocity.Size2D());
	const FVector Down(0.0, 0.0, Body.GetScaledCapsuleHalfHeight() + Mover->MaxStepHeight + 10.0);
	if (!GetWorld()->LineTraceTestByObjectType(Ahead, Ahead - Down, FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionQueryParams(SCENE_QUERY_STAT(INVMonsterLedge), false, &M)) && !CanReach(M, *Its))
	{
		Mover->bStopAtLedges = true; // (until it is about something else: EndState)
		MoveUntil = 0.0;
	}
}

void AArenaINV_MonsterController::TickJumps(AArenaINV_Monster& M, float DeltaSeconds)
{
	// Our network's jumps, and getting unstuck
	const UCharacterMovementComponent& Mover = *M.GetCharacterMovement();
	const bool bMayJump = State == EState::Charging || State == EState::Hunting;
	const double Speed = M.GetVelocity().Size2D(), Full = Mover.MaxWalkSpeed;
	if (Mover.IsMovingOnGround() && Wait == EWait::Move && !M.IsRooted() && !bTouches && !M.Drive.IsNearlyZero() && Speed < 0.15 * Full)
	{
		StuckTime += DeltaSeconds;
	}
	else if (Speed > 0.4 * Full)
	{
		StuckTime = FMath::Max(0.f, StuckTime - DeltaSeconds);
	}
	if (Mover.IsMovingOnGround() && bMayJump && Now() >= NextJumpTime && Wait == EWait::Move && !M.IsRooted())
	{
		if ((bJumpLink && Path.Num() > 0 && FVector::Dist2D(M.GetActorLocation(), Path[0]) < 350.0) || StuckTime > 0.8f)
		{
			M.Jump();
			bJumpHeld = bWantDoubleJump = true;
			NextJumpTime = Now() + 0.9;
			if (StuckTime > 3.f)
			{
				// Really stuck: forget the path and try again
				Path.Reset();
				PathLinks.Reset();
				NextRepathTime = 0.0;
				StuckTime = 0.f;
			}
		}
	}
	else if (bWantDoubleJump && Mover.IsFalling() && M.GetVelocity().Z < 60.f)
	{
		bWantDoubleJump = false;
		if ((Path.Num() > 0 && Path[0].Z > M.GetFeetLocation().Z + NavNodeHeight + 40.f) || StuckTime > 0.8f)
		{
			M.Jump();
			bJumpHeld = true;
		}
	}
}

void AArenaINV_MonsterController::OnHitWall(const FVector& Normal)
{
	const AArenaINV_Monster* const M = GetMonster();
	// (HitWall is told only of what one runs into: MinHitWall)
	if (!M || State != EState::TacticalMove || Wait != EWait::Move || M->GetCharacterMovement()->IsFalling() || FVector::DotProduct(M->Drive, Normal) > -0.35 || Normal.Z > 0.7)
	{
		return;
	}
	if (!Enemy.IsValid())
	{
		Decide();
	}
	else if (bChangeDir || Rnd() < 0.5 || FVector::DotProduct(Enemy->GetPlace() - M->GetPlace(), Normal) < 0.0)
	{
		LookTo(Enemy.Get());
		Decide();
	}
	else
	{
		bChangeDir = true;
		MoveGoal = Destination = M->GetPlace() - Normal * (Rnd() * 500.0 * Unit);
	}
}

void AArenaINV_MonsterController::MeetOthers(AArenaINV_Monster& M, float DeltaSeconds, FVector& Input)
{
	bTouches = false;
	UCharacterMovementComponent& Mover = *M.GetCharacterMovement();
	const FVector Own = M.GetPlace();
	// (measured: a move ends 2 units before whom it runs into)
	const double Radius = M.GetHalfWidth(), Height = M.GetHalfHeight(), Short = 2.0 * Unit, Slack = 0.2 * Unit;
	const double Seconds = FMath::Max(double(DeltaSeconds), 1.e-4);
	for (TActorIterator<AArenaCharacter> It(GetWorld()); It; ++It)
	{
		AArenaCharacter& Other = **It;
		if (&Other == &M || Other.IsDead())
		{
			continue;
		}
		const FVector To = Other.GetPlace() - Own;
		const double Side = To.Size2D() - Radius - Other.GetHalfWidth(), Above = FMath::Abs(To.Z) - Height - Other.GetHalfHeight();
		if (const double Reach = Short + Slack + Mover.Velocity.Size() * Seconds; Side > Reach || Above > Reach)
		{
			continue;
		}
		// Its side, or its top or bottom: whichever lies farther off is what is met
		const bool bSide = Side >= Above;
		if (!bSide && !M.IsInAir())
		{
			continue; // (it stands on it, or is stood on: our capsules see to that)
		}
		const FVector Way = bSide ? To.GetSafeNormal2D() : FVector(0.0, 0.0, FMath::Sign(To.Z));
		const double Gap = (bSide ? Side : Above) - Short, Speed = FVector::DotProduct(Mover.Velocity, Way);
		if (Gap > FMath::Max(0.0, Speed) * Seconds + Slack)
		{
			continue;
		}
		bTouches = true;
		if (FVector::DotProduct(M.Drive, Way) > 0.0 || Speed > 1.0 || FVector::DotProduct(Other.GetVelocity(), Way) < -1.0)
		{
			OnBump(M, Other);
			if (!GetMonster() || M.IsDead())
			{
				return;
			}
			Input = M.Drive;
		}
		// It goes on pushing, but gets no farther than that; whom its blow pushes away it follows as fast as they fly (measured)
		const double Most = FMath::Max(0.0, FMath::Max(0.0, Gap) / Seconds + FVector::DotProduct(Other.GetVelocity(), Way));
		Mover.Velocity -= Way * FMath::Max(0.0, FVector::DotProduct(Mover.Velocity, Way) - Most);
		Input -= Way * FMath::Max(0.0, FVector::DotProduct(Input, Way));
	}
}

void AArenaINV_MonsterController::OnBump(AArenaINV_Monster& M, AArenaCharacter& Other)
{
	// NotifyBump, then Bump
	if (bTellsBump && State != EState::RangedAttack && State != EState::WaitForAnim)
	{
		if (State == EState::Charging && &Other == Enemy.Get())
		{
			AttackFromAfar(&Other);
		}
		else
		{
			bTellsBump = false;
			if (&Other != Enemy.Get() && Other.GetController())
			{
				if (SetEnemy(&Other))
				{
					Decide();
				}
				else if (const FVector Way = M.Drive.GetSafeNormal2D(), To = (Other.GetPlace() - M.GetPlace()).GetSafeNormal2D(); Wait == EWait::Move && FVector::DotProduct(Way, To) > 0.8)
				{
					// (AdjustAround)
					FVector Side(Way.Y, -Way.X, 0.0);
					Side *= FVector::DotProduct(Side, To) > 0.0 ? -1.0 : 1.0;
					AdjustLoc = M.GetPlace() + (0.5 * Way + Side) * (1.5 * Other.GetHalfWidth());
					AdjustUntil = Now() + 0.6;
				}
			}
		}
	}
	M.Bump(Other);
}
