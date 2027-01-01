// The script game server: what UT2004's engine does with an actor's Physics. See ArenaScriptServer.h.

#include "ArenaScriptServer.h"

#if OPENUT2K4_USCRIPT_ENABLED

#include "ArenaScriptBody.h"
#include "ArenaScriptMinds.h"
#include "ArenaScriptHull.h"
#include "ArenaScriptProps.h"
#include "../ArenaCharacterMovement.h"
#include "../ArenaMover.h"
#include "../ArenaUE2World.h"
#include "../ArenaWorldZones.h"
#include "../Net/UE2NetScriptMovement.h"
#include "../UScript/UScriptRuntime.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"

namespace
{
	constexpr double S = ArenaUE2World::Scale;
	enum : uint8 { PHYS_None, PHYS_Walking, PHYS_Falling, PHYS_Swimming, PHYS_Flying, PHYS_Rotating, PHYS_Projectile, PHYS_Interpolating, PHYS_MovingBrush, PHYS_Spider,
		PHYS_Trailer, PHYS_Ladder, PHYS_RootMotion, PHYS_Karma, PHYS_KarmaRagDoll };
	constexpr double MinFloorZ = 0.7;

	bool AskController(FUSObject* Controller, const TCHAR* Event, TFunctionRef<void(FUSParms&)> Fill)
	{
		FUSFunction* const F = Controller && !Controller->IsPendingKill() ? USVM::FindFunction(Controller, FName(Event)) : nullptr;
		if (!F)
		{
			return false;
		}
		FUSParms Parms(F);
		Fill(Parms);
		Parms.Call(Controller);
		return Parms.ReturnBool();
	}

	void TellPawn(FUSObject& Pawn, const TCHAR* Event, TFunctionRef<void(FUSParms&)> Fill)
	{
		if (FUSFunction* const F = Pawn.IsPendingKill() ? nullptr : USVM::FindFunction(&Pawn, FName(Event)))
		{
			FUSParms Parms(F);
			Fill(Parms);
			Parms.Call(&Pawn);
		}
	}

	EMovementMode ModeOf(uint8 Physics)
	{
		switch (Physics)
		{
		case PHYS_Walking: case PHYS_Spider: return MOVE_Walking;
		case PHYS_Falling: case PHYS_KarmaRagDoll: return MOVE_Falling;
		case PHYS_Swimming: return MOVE_Swimming;
		case PHYS_Ladder: return MOVE_Custom;
		default: return MOVE_None;
		}
	}
}

// =============================================================================================
// Bodies
// =============================================================================================

AArenaScriptBody* FUSServerGame::BodyOf(FUSObject& Pawn, bool bMake)
{
	if (const TWeakObjectPtr<AArenaScriptBody>* const Its = PawnBodies.Find(&Pawn); Its && Its->IsValid())
	{
		return Its->Get();
	}
	if (!bMake || !World.IsValid())
	{
		return nullptr;
	}
	FActorSpawnParameters How;
	How.ObjectFlags |= RF_Transient;
	How.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AArenaScriptBody* const Body = World->SpawnActor<AArenaScriptBody>(ServerProps().At(Pawn) * S, FRotator::ZeroRotator, How);
	if (Body)
	{
		PawnBodies.Add(&Pawn, Body);
		OfMap.Add(Body, &Pawn);
		Bodies.Add(Body);
	}
	return Body;
}

void FUSServerGame::ForgetBody(FUSObject& Pawn)
{
	TWeakObjectPtr<AArenaScriptBody> Its;
	if (PawnBodies.RemoveAndCopyValue(&Pawn, Its) && Its.IsValid())
	{
		OfMap.Remove(Its.Get());
		Bodies.Remove(Its.Get());
		Its->Destroy();
	}
}

void FUSServerGame::PlaceBody(FUSObject& Pawn)
{
	const FArenaServerProps& P = ServerProps();
	AArenaScriptBody* const Body = BodyOf(Pawn, P.bCollideActors.Get(&Pawn) && USProps().Physics.Get<uint8>(&Pawn) != PHYS_Karma);
	if (!Body)
	{
		return;
	}
	const FVector At = P.At(Pawn) * S;
	Body->SetSize(P.CollisionRadius.Get(&Pawn) * S, P.CollisionHeight.Get(&Pawn) * S);
	if (!Body->GetActorLocation().Equals(At, 0.01))
	{
		Body->SetActorLocation(At, false, nullptr, ETeleportType::TeleportPhysics);
	}
	const bool bBlocks = P.bCollideActors.Get(&Pawn) && P.bBlockActors.Get(&Pawn);
	Body->GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Pawn, bBlocks ? ECR_Block : ECR_Ignore);
	Body->GetCapsuleComponent()->SetCollisionEnabled(bBlocks || P.bCollideWorld.Get(&Pawn) ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
}

bool FUSServerGame::RidesNatively(const FUSObject& Pawn) const
{
	const TWeakObjectPtr<AArenaScriptBody>* const Its = PawnBodies.Find(&Pawn);
	return Its && Its->IsValid() && (*Its)->GetMovementBase() && ((*Its)->GetMovementBase()->GetOwner()->IsA<AArenaMover>() || (*Its)->GetMovementBase()->GetOwner()->IsA<AArenaScriptHull>());
}

void FUSServerGame::Crouch(FUSObject& Pawn)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	const bool bWants = USValues::Read<uint32>(&Pawn, TEXT("bWantsToCrouch")) != 0 && USValues::Read<uint32>(&Pawn, TEXT("bCanCrouch")) != 0
		&& E.Physics.Get<uint8>(&Pawn) == PHYS_Walking;
	const bool bIs = E.bIsCrouched.Get<uint32>(&Pawn) != 0;
	if (bWants == bIs)
	{
		return;
	}
	const FUSObject* const Usual = Pawn.Class->GetDefaultObject();
	const float High = P.CollisionHeight.Get(Usual), Wide = P.CollisionRadius.Get(Usual), Low = E.CrouchHeight.Get<float>(&Pawn);
	const float Round = USValues::Read<float>(&Pawn, TEXT("CrouchRadius"), Wide);
	const float Less = High - Low;
	FVector At = P.At(Pawn);
	if (bWants)
	{
		At.Z -= Less;
	}
	else
	{
		At.Z += Less;
		FHit Hit;
		// (not where it would be with its head in something)
		if (TraceLevel(&Pawn, P.At(Pawn), At + FVector(0.0, 0.0, Less), FVector(Wide, Wide, Low), Hit))
		{
			return;
		}
	}
	P.CollisionRadius.Set(&Pawn, bWants ? Round : Wide);
	P.CollisionHeight.Set(&Pawn, bWants ? Low : High);
	E.bIsCrouched.Set<uint32>(&Pawn, bWants ? 1u : 0u);
	E.Location.Set<FUSVector>(&Pawn, FUSVector(At));
	TellPawn(Pawn, bWants ? TEXT("StartCrouch") : TEXT("EndCrouch"), [Less](FUSParms& Parms) { Parms.Float(Less); });
}

void FUSServerGame::MoveBody(FUSObject& Pawn, float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	const uint8 Physics = E.Physics.Get<uint8>(&Pawn);
	const FVector Before = P.At(Pawn);
	Crouch(Pawn);
	AArenaScriptBody* const Body = BodyOf(Pawn, true);
	if (!Body || Pawn.IsPendingKill())
	{
		return;
	}
	UArenaCharacterMovement& Move = Body->GetMovement();

	// ---- as script has it ----
	const auto Speed = [&](const TCHAR* Name) { return USValues::Read<float>(&Pawn, Name); };
	// (a pawn led by the computer goes as fast as it is told to: DesiredSpeed)
	FUSObject* const Controller = E.PawnController.Get<FUSObject*>(&Pawn);
	const float Share = Controller && !FArenaServerProps::Is(*Controller, P.PlayerController) ? FMath::Clamp(Speed(TEXT("DesiredSpeed")), 0.f, 1.f) : 1.f;
	const bool bCrouched = E.bIsCrouched.Get<uint32>(&Pawn) != 0, bSlow = USValues::Read<uint32>(&Pawn, TEXT("bIsWalking")) != 0;
	float Ground = E.GroundSpeed.Get<float>(&Pawn);
	if (Physics == PHYS_Walking || Physics == PHYS_Spider)
	{
		Ground *= Share * (bCrouched ? Speed(TEXT("CrouchedPct")) : bSlow ? Speed(TEXT("WalkingPct")) : 1.f);
	}
	Move.MaxWalkSpeed = Ground * float(S);
	Move.MaxSwimSpeed = E.WaterSpeed.Get<float>(&Pawn) * Share * float(S);
	Move.MaxAcceleration = FMath::Max(Speed(TEXT("AccelRate")), 1.f) * float(S);
	Move.AirControl = E.AirControl.Get<float>(&Pawn);
	Move.JumpZVelocity = E.JumpZ.Get<float>(&Pawn) * float(S);
	Move.LadderSpeed = Speed(TEXT("LadderSpeed")) * float(S);
	Move.Buoyancy = FMath::Clamp(USValues::Read<float>(&Pawn, TEXT("Buoyancy")) / FMath::Max(USValues::Read<float>(&Pawn, TEXT("Mass"), 100.f), 1.f), 0.f, 2.f);
	// (no pawn walks off a ledge that it may not leave)
	Move.bUE2Walking = bSlow && !bCrouched && USValues::Read<uint32>(&Pawn, TEXT("bCanWalkOffLedges")) == 0;
	Move.WalkingPct = 1.f;
	Move.bStopAtLedges = USValues::Read<uint32>(&Pawn, TEXT("bAvoidLedges")) != 0 && USValues::Read<uint32>(&Pawn, TEXT("bStopAtLedges")) != 0;
	if (Physics == PHYS_Ladder)
	{
		if (const FUSObject* const Ladder = USValues::Read<FUSObject*>(&Pawn, TEXT("OnLadder")))
		{
			Move.LadderClimbDir = USValues::Read<FUSVector>(Ladder, TEXT("ClimbDir")).ToFVector();
		}
	}
	const EMovementMode Mode = ModeOf(Physics);
	const uint8 Custom = Mode == MOVE_Custom ? UArenaCharacterMovement::CustomLadder : uint8(0);
	Body->bLanded = false;
	if (Move.MovementMode != Mode || (Mode == MOVE_Custom && Move.CustomMovementMode != Custom))
	{
		Move.SetMovementMode(Mode, Custom);
	}
	PlaceBody(Pawn);
	const FVector Was = E.Velocity.Get<FUSVector>(&Pawn).ToFVector();
	Move.Velocity = Was * S;

	// ---- the step ----
	const FVector Thrust = E.Acceleration.Get<FUSVector>(&Pawn).ToFVector() * S;
	Body->Step(DeltaSeconds, Thrust / Move.MaxAcceleration);

	// ---- and back ----
	FVector There = Body->GetActorLocation() / S;
	// what else is in its way (pawns' bodies meet each other)
	FHit Else;
	if (P.bCollideActors.Get(&Pawn))
	{
		for (FUSObject* const Its : TArray<FUSObject*>(GetColliding()))
		{
			double Time = 1.0;
			FVector Normal;
			if (Its != &Pawn && !Its->IsPendingKill() && !PawnBodies.Contains(Its) && !HullOf(*Its) && !(SolidOf(*Its) && SolidOf(*Its)->IsAny()) && Blocks(Pawn, *Its) && !IsJoined(&Pawn, Its) && Meets(Pawn, Before, There, *Its, Time, Normal) && Time < Else.Time)
			{
				Else.Time = Time;
				Else.Normal = Normal;
				Else.Actor = Its;
			}
		}
		if (Else.Actor)
		{
			// (up to it, and along it)
			const FVector Rest = (There - Before) * (1.0 - Else.Time);
			There = FMath::Lerp(Before, There, Else.Time) + Rest - Else.Normal * FMath::Min(Rest | Else.Normal, 0.0) + Else.Normal * 0.1;
			Move.Velocity -= Else.Normal * FMath::Min(Move.Velocity | Else.Normal, 0.0);
		}
	}
	E.Location.Set<FUSVector>(&Pawn, FUSVector(There));
	const uint8 Now = Move.IsMovingOnGround() ? uint8(PHYS_Walking) : Move.IsFalling() ? uint8(PHYS_Falling) : Move.IsSwimming() ? uint8(PHYS_Swimming) : Physics;
	const FVector Goes = Move.Velocity / S;
	const TArray<FHitResult> Hits = Body->Hits;
	const bool bLanded = Body->bLanded && Physics != PHYS_Walking;
	const FUSVector Floor(Body->LandingNormal);
	const FVector LandingSpeed = Body->LandingSpeed / S;

	if (bLanded)
	{
		// (Landed asks how fast it came down)
		E.Velocity.Set<FUSVector>(&Pawn, FUSVector(LandingSpeed));
		// (measured on power nodes and vehicles: it bumps into what it lands on, then it lands)
		if (FUSObject* const Under = ActorUnder(*Body))
		{
			Bump(Pawn, *Under);
		}
		if (!Pawn.IsPendingKill() && E.Physics.Get<uint8>(&Pawn) == Physics)
		{
			SetBaseNatively(Pawn, *Body);
		}
		if (!Pawn.IsPendingKill() && E.Physics.Get<uint8>(&Pawn) == Physics)
		{
			if (!AskController(Controller, TEXT("NotifyLanded"), [&Floor](FUSParms& Parms) { Parms.Vector(Floor); }))
			{
				TellPawn(Pawn, TEXT("Landed"), [&Floor](FUSParms& Parms) { Parms.Vector(Floor); });
			}
		}
		if (!Pawn.IsPendingKill() && E.Physics.Get<uint8>(&Pawn) == Physics)
		{
			SetPhysics(Pawn, Now, E.Base.Get<FUSObject*>(&Pawn), Body->LandingNormal);
			E.Velocity.Set<FUSVector>(&Pawn, FUSVector(FVector(Goes.X, Goes.Y, 0.0)));
			if (Controller && USValues::Read<uint32>(Controller, TEXT("bNotifyPostLanded")) != 0)
			{
				TellPawn(*Controller, TEXT("NotifyPostLanded"), [](FUSParms&) {});
			}
		}
	}
	else
	{
		E.Velocity.Set<FUSVector>(&Pawn, FUSVector(Goes));
		if (Now == PHYS_Falling && (Physics == PHYS_Walking || Physics == PHYS_Spider))
		{
			AskController(Controller, TEXT("MayFall"), [](FUSParms&) {});
			SetBase(Pawn, nullptr);
			if (!Pawn.IsPendingKill() && E.Physics.Get<uint8>(&Pawn) == Physics)
			{
				E.Physics.Set<uint8>(&Pawn, PHYS_Falling);
				TellPawn(Pawn, TEXT("Falling"), [](FUSParms&) {});
			}
		}
		else if (Physics == PHYS_Walking || Physics == PHYS_Ladder)
		{
			FUSObject* const Under = ActorUnder(*Body);
			const bool bSteppedOn = Under && Now == Physics && Under != E.Base.Get<FUSObject*>(&Pawn);
			SetBaseNatively(Pawn, *Body);
			// (measured on power nodes: whoever steps up onto one bumps into it at its side, and once more when raised)
			for (int32 i = 0; bSteppedOn && i < 2 && !Pawn.IsPendingKill() && !Under->IsPendingKill() && E.Physics.Get<uint8>(&Pawn) == Physics; ++i)
			{
				Bump(Pawn, *Under);
			}
			if (Now != Physics && !Pawn.IsPendingKill() && Physics == PHYS_Ladder)
			{
				SetPhysics(Pawn, Now);
			}
		}
		if (Physics == PHYS_Falling && Controller && !Controller->IsPendingKill() && Was.Z > 0.0 && Goes.Z <= 0.0 && USValues::Read<uint32>(Controller, TEXT("bNotifyApex")) != 0)
		{
			USValues::Put<uint32>(Controller, TEXT("bNotifyApex"), 0u);
			TellPawn(*Controller, TEXT("NotifyJumpApex"), [](FUSParms&) {});
		}
	}

	// whom and what it ran into
	TArray<FUSObject*, TInlineAllocator<4>> Told;
	const auto Met = [&](FUSObject* Its, const FVector& Normal)
	{
		if (Pawn.IsPendingKill() || Told.Contains(Its))
		{
			return;
		}
		Told.Add(Its);
		if (!Its || Its == Level || P.bWorldGeometry.Get(Its))
		{
			const bool bFalls = Physics == PHYS_Falling;
			if (bFalls && Normal.Z >= MinFloorZ)
			{
				return;
			}
			MeetWall(Pawn, Normal, Its ? Its : Level, Was);
		}
		else
		{
			Bump(Pawn, *Its);
			// (measured with cars, bikes, raptors and tanks: a vehicle is a wall as well to who walks into it)
			if (!Pawn.IsPendingKill() && !Its->IsPendingKill() && Physics == PHYS_Walking && HullOf(*Its))
			{
				MeetWall(Pawn, Normal, Its, Was);
			}
		}
	};
	for (const FHitResult& Hit : Hits)
	{
		if (!Hit.bStartPenetrating && (Hit.ImpactNormal.Z < MinFloorZ || Cast<AArenaScriptBody>(Hit.GetActor())))
		{
			Met(FindScript(Hit.GetActor()), Hit.ImpactNormal);
		}
	}
	if (Else.Actor)
	{
		Met(Else.Actor, Else.Normal);
	}
	if (!Pawn.IsPendingKill())
	{
		Moved(Pawn, Before);
	}
}

void FUSServerGame::MeetWall(FUSObject& Pawn, const FVector& Normal, FUSObject* Wall, const FVector& Speed)
{
	FUSObject* const Controller = USProps().PawnController.Get<FUSObject*>(&Pawn);
	const FUSVector Out(Normal);
	const bool bDirectly = USValues::Read<uint32>(&Pawn, TEXT("bDirectHitWall")) != 0;
	const auto Fill = [&](FUSParms& Parms) { Parms.Vector(Out).Object(Wall); };
	if (Controller && !bDirectly)
	{
		if (USProps().Physics.Get<uint8>(&Pawn) == PHYS_Falling)
		{
			if (USValues::Read<uint32>(Controller, TEXT("bNotifyFallingHitWall")) != 0)
			{
				AskController(Controller, TEXT("NotifyFallingHitWall"), Fill);
			}
			return;
		}
		// (Controller.MinHitWall: how squarely)
		const FVector Way = USProps().Acceleration.Get<FUSVector>(&Pawn).ToFVector();
		const bool bVehicle = Wall && HullOf(*Wall);
		if ((!bVehicle && ((Way.IsNearlyZero() ? Speed : Way).GetSafeNormal() | Normal) > USValues::Read<float>(Controller, TEXT("MinHitWall"), -1.f)) || AskController(Controller, TEXT("NotifyHitWall"), Fill))
		{
			return;
		}
		if (!Controller->IsPendingKill() && !Pawn.IsPendingKill())
		{
			bVehicle ? Minds->MeetsVehicle(*Controller, *Wall) : Minds->MeetsWall(*Controller, Normal);
		}
	}
	TellPawn(Pawn, TEXT("HitWall"), Fill);
}

void FUSServerGame::Bump(FUSObject& One, FUSObject& Other)
{
	const auto Tell = [this](FUSObject& Whom, FUSObject& Of)
	{
		if (Whom.IsPendingKill() || Of.IsPendingKill())
		{
			return;
		}
		const auto Fill = [&Of](FUSParms& Parms) { Parms.Object(&Of); };
		if (!ServerProps().IsPawn(Whom) || !AskController(USProps().PawnController.Get<FUSObject*>(&Whom), TEXT("NotifyBump"), Fill))
		{
			TellPawn(Whom, TEXT("Bump"), Fill);
		}
	};
	Tell(One, Other);
	Tell(Other, One);
}

FUSObject* FUSServerGame::ActorUnder(const AArenaScriptBody& Body) const
{
	const UPrimitiveComponent* const Under = Body.GetMovementBase();
	FUSObject* const Its = Under ? FindScript(Under->GetOwner()) : nullptr;
	return Its && Its != Level && !Its->IsPendingKill() && !ServerProps().bWorldGeometry.Get(Its) ? Its : nullptr;
}

void FUSServerGame::SetBaseNatively(FUSObject& Pawn, const AArenaScriptBody& Body)
{
	const UPrimitiveComponent* const Under = Body.GetMovementBase();
	FUSObject* const Its = Under ? FindScript(Under->GetOwner()) : nullptr;
	if (Its && Its != USProps().Base.Get<FUSObject*>(&Pawn))
	{
		SetBase(Pawn, Its);
	}
}

// =============================================================================================
// Everything else that moves
// =============================================================================================

void FUSServerGame::MoveFreely(FUSObject& Actor, float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	const uint8 Physics = E.Physics.Get<uint8>(&Actor);
	const FVector Rate = UE2NetScriptMovement::Speed(&Actor, DeltaSeconds, Level);
	FVector Way = Rate * DeltaSeconds;
	for (int32 Tries = 0; Tries < 3 && !Way.IsNearlyZero(); ++Tries)
	{
		FHit Hit;
		Move(Actor, Way, E.Rotation.Get<FUSRotator>(&Actor), Hit);
		if (Hit.Time >= 1.0 || Actor.IsPendingKill() || E.Physics.Get<uint8>(&Actor) != Physics)
		{
			return;
		}
		const FUSVector Normal(Hit.Normal);
		const bool bGeometry = !Hit.Actor || Hit.Actor == Level || P.bWorldGeometry.Get(Hit.Actor) || IsWallTo(Actor, *Hit.Actor);
		const bool bBounces = USValues::Read<uint32>(&Actor, TEXT("bBounce")) != 0;
		if (Physics == PHYS_Falling && !bBounces && Hit.Normal.Z >= MinFloorZ)
		{
			// (Actor.Landed; what it lies on takes it along)
			if (Hit.Actor)
			{
				SetBase(Actor, Hit.Actor);
			}
			TellPawn(Actor, TEXT("Landed"), [&Normal](FUSParms& Parms) { Parms.Vector(Normal); });
			if (!Actor.IsPendingKill() && E.Physics.Get<uint8>(&Actor) == PHYS_Falling)
			{
				SetPhysics(Actor, PHYS_None);
			}
			return;
		}
		if (bGeometry || Physics == PHYS_Projectile)
		{
			TellPawn(Actor, TEXT("HitWall"), [&](FUSParms& Parms) { Parms.Vector(Normal).Object(Hit.Actor ? Hit.Actor : Level); });
		}
		if (Actor.IsPendingKill() || E.Physics.Get<uint8>(&Actor) != Physics)
		{
			return;
		}
		if (bBounces)
		{
			// where its HitWall sends it, with the time that is left
			Way = E.Velocity.Get<FUSVector>(&Actor).ToFVector() * DeltaSeconds * (1.0 - Hit.Time);
			if ((Way | Hit.Normal) < 0.0)
			{
				return;
			}
			DeltaSeconds *= float(1.0 - Hit.Time);
			continue;
		}
		const FVector Goes = E.Velocity.Get<FUSVector>(&Actor).ToFVector();
		if (const double Into = Goes | Hit.Normal; Into < 0.0)
		{
			E.Velocity.Set<FUSVector>(&Actor, FUSVector(Goes - Into * Hit.Normal));
		}
		Way *= 1.0 - Hit.Time;
		Way -= Hit.Normal * FMath::Min(Way | Hit.Normal, 0.0);
	}
}

void FUSServerGame::FlyPawn(FUSObject& Pawn, float DeltaSeconds)
{
	const FArenaServerProps& P = ServerProps();
	const FVector Before = P.At(Pawn), Extent = P.Size(Pawn), Was = USProps().Velocity.Get<FUSVector>(&Pawn).ToFVector();
	FUSObject* Met = nullptr;
	UE2NetScriptMovement::Fly(&Pawn, DeltaSeconds, [&](const FVector& Here, const FVector& There, double& OutFree, FVector& OutNormal)
	{
		FHit Hit;
		TraceLevel(&Pawn, Here, There, Extent, Hit);
		for (FUSObject* const Its : TArray<FUSObject*>(GetColliding()))
		{
			double Time = 1.0;
			FVector Normal;
			if (Its != &Pawn && !Its->IsPendingKill() && Blocks(Pawn, *Its) && !IsJoined(&Pawn, Its) && Meets(Pawn, Here, There, *Its, Time, Normal) && Time < Hit.Time)
			{
				Hit.Time = Time;
				Hit.Normal = Normal;
				Hit.Actor = Its;
			}
		}
		if (Hit.Time >= 1.0)
		{
			return false;
		}
		Met = Hit.Actor;
		OutFree = Hit.Time * FVector::Dist(Here, There);
		OutNormal = Hit.Normal;
		return true;
	}, [&](const FVector& Normal)
	{
		if (!Met || Met == Level || P.bWorldGeometry.Get(Met))
		{
			MeetWall(Pawn, Normal, Met ? Met : Level, USProps().Velocity.Get<FUSVector>(&Pawn).ToFVector());
		}
		else if (!Met->IsPendingKill())
		{
			Bump(Pawn, *Met);
		}
	});
	if (!Pawn.IsPendingKill())
	{
		PlaceBody(Pawn);
		Minds->Bank(Pawn, Was, DeltaSeconds);
		Moved(Pawn, Before);
	}
}

void FUSServerGame::MoveBrush(FUSObject& Mover, float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	const FVector From = P.At(Mover);
	const FUSRotator Stood = E.Rotation.Get<FUSRotator>(&Mover);
	const float Alpha = USValues::Read<float>(&Mover, TEXT("PhysAlpha"));
	bool bArrived = false;
	UE2NetScriptMovement::ToKey(&Mover, DeltaSeconds, bArrived);
	const FVector To = P.At(Mover);
	const FUSRotator Stands = E.Rotation.Get<FUSRotator>(&Mover);
	if (To != From || !(Stands == Stood))
	{
		// (Move takes what rides on it along: from where it was)
		E.Location.Set<FUSVector>(&Mover, FUSVector(From));
		E.Rotation.Set<FUSRotator>(&Mover, Stood);
		AArenaMover* const Native = Cast<AArenaMover>(NativeOf(Mover));
		if (Native)
		{
			Native->SetNetRest(To * S, USUnits::FromUE2(Stands));
		}
		if (Encroaches(Mover, Native, To - From))
		{
			if (Native)
			{
				Native->SetNetRest(From * S, USUnits::FromUE2(Stood));
			}
			USValues::Put<float>(&Mover, TEXT("PhysAlpha"), Alpha);
			return;
		}
		if (Mover.IsPendingKill())
		{
			return;
		}
		FHit Hit;
		const bool bCollides = P.bCollideWorld.Get(&Mover);
		P.bCollideWorld.Set(&Mover, false);
		Move(Mover, To - From, Stands, Hit);
		P.bCollideWorld.Set(&Mover, bCollides);
	}
	if (bArrived && !Mover.IsPendingKill())
	{
		USValues::Put<uint32>(&Mover, TEXT("bInterpolating"), 0u);
		USActors::CallEvent(&Mover, TEXT("KeyFrameReached"));
	}
}

bool FUSServerGame::Encroaches(FUSObject& Mover, const AArenaMover* Native, const FVector& Way)
{
	const FArenaServerProps& P = ServerProps();
	if (!Native)
	{
		return false;
	}
	TInlineComponentArray<UPrimitiveComponent*> Parts(Native);
	const FBox Around = Native->GetComponentsBoundingBox(false).ExpandBy(4.0 * S);
	for (FUSObject* const Its : TArray<FUSObject*>(GetColliding()))
	{
		if (Its->IsPendingKill() || P.IsVolume(*Its) || !P.bCollideWorld.Get(Its) || P.bIgnoreEncroachers.Get(Its) || !Around.IsInside(P.At(*Its) * S) || RidesNatively(*Its) || IsJoined(&Mover, Its))
		{
			continue;
		}
		const FVector Size = (P.Size(*Its) - FVector(0.5)).ComponentMax(FVector(0.5)) * S;
		const auto IsIn = [&](const FVector& At)
		{
			for (const UPrimitiveComponent* const Part : Parts)
			{
				if (Part->IsQueryCollisionEnabled() && Part->OverlapComponent(At * S, FQuat::Identity, FCollisionShape::MakeBox(Size)))
				{
					return true;
				}
			}
			return false;
		};
		if (!IsIn(P.At(*Its)))
		{
			continue;
		}
		// it is pushed along, if there is room
		FHit Hit;
		const FVector Aside = Way + Way.GetSafeNormal() * 1.0;
		TraceLevel(Its, P.At(*Its), P.At(*Its) + Aside, FVector::ZeroVector, Hit);
		if (IsIn(P.At(*Its) + Aside) == false && Place(*Its, P.At(*Its) + Aside))
		{
			continue;
		}
		// it is crushed, or stops the mover
		if (FUSFunction* const F = USVM::FindFunction(&Mover, TEXT("EncroachingOn")))
		{
			FUSParms Parms(F);
			Parms.Object(Its).Call(&Mover);
			if (Parms.ReturnBool())
			{
				return true;
			}
		}
		if (!Its->IsPendingKill() && !Mover.IsPendingKill())
		{
			TellPawn(*Its, TEXT("EncroachedBy"), [&Mover](FUSParms& Parms) { Parms.Object(&Mover); });
		}
	}
	return false;
}

void FUSServerGame::Turn(FUSObject& Pawn, float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	FUSObject* const Controller = E.PawnController.Get<FUSObject*>(&Pawn);
	if (!Controller || Controller->IsPendingKill() || FArenaServerProps::Is(*Controller, P.PlayerController))
	{
		return; // (players' pawns stand as their ServerMove has them)
	}
	Minds->Turn(Pawn, *Controller, DeltaSeconds);
}

// =============================================================================================

void FUSServerGame::Move(FUSObject& Actor, float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	const uint8 Physics = E.Physics.Get<uint8>(&Actor);
	const bool bPawn = P.IsPawn(Actor);
	if (Physics == PHYS_None || DeltaSeconds <= 0.f)
	{
		return;
	}
	switch (Physics)
	{
	case PHYS_Walking: case PHYS_Swimming: case PHYS_Spider: case PHYS_Ladder:
		if (bPawn)
		{
			MoveBody(Actor, DeltaSeconds);
		}
		break;
	case PHYS_Falling: case PHYS_KarmaRagDoll:
		if (bPawn)
		{
			MoveBody(Actor, DeltaSeconds);
			break;
		}
		if (Physics == PHYS_Falling)
		{
			UE2NetScriptMovement::Turn(&Actor, DeltaSeconds);
			MoveFreely(Actor, DeltaSeconds);
		}
		break;
	case PHYS_Projectile:
		UE2NetScriptMovement::Turn(&Actor, DeltaSeconds);
		MoveFreely(Actor, DeltaSeconds);
		break;
	case PHYS_Flying:
		if (bPawn)
		{
			FlyPawn(Actor, DeltaSeconds);
		}
		break;
	case PHYS_Rotating:
	{
		const FUSRotator Was = E.Rotation.Get<FUSRotator>(&Actor);
		UE2NetScriptMovement::Turn(&Actor, DeltaSeconds);
		const FUSRotator Now = E.Rotation.Get<FUSRotator>(&Actor);
		if (!(Was == Now) && P.bWorldGeometry.Get(&Actor))
		{
			if (AArenaMover* const Native = Cast<AArenaMover>(NativeOf(Actor)))
			{
				Native->SetNetRest(P.At(Actor) * S, USUnits::FromUE2(Now));
			}
			E.Rotation.Set<FUSRotator>(&Actor, Was);
			FHit Hit;
			Move(Actor, FVector::ZeroVector, Now, Hit);
		}
		break;
	}
	case PHYS_MovingBrush:
		if (USValues::Read<uint32>(&Actor, TEXT("bInterpolating")) != 0)
		{
			MoveBrush(Actor, DeltaSeconds);
		}
		break;
	case PHYS_Trailer:
		if (FUSObject* const Owner = E.Owner.Get<FUSObject*>(&Actor); Owner && !Owner->IsPendingKill() && !E.Base.Get<FUSObject*>(&Actor))
		{
			FVector There = P.At(*Owner);
			if (USValues::Read<uint32>(&Actor, TEXT("bTrailerPrePivot")) != 0)
			{
				There += USValues::Read<FUSVector>(&Actor, TEXT("PrePivot")).ToFVector();
			}
			if (USValues::Read<uint32>(&Actor, TEXT("bTrailerSameRotation")) != 0)
			{
				E.Rotation.Set<FUSRotator>(&Actor, E.Rotation.Get<FUSRotator>(Owner));
			}
			Place(Actor, There, true);
		}
		break;
	case PHYS_Karma:
		MoveHull(Actor, DeltaSeconds);
		break;
	default:
		break;
	}
	if (!Actor.IsPendingKill())
	{
		CheckKillZ(Actor);
	}
}

void FUSServerGame::CheckKillZ(FUSObject& Actor)
{
	const FArenaServerProps& P = ServerProps();
	const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(World.Get());
	if (!Zones || P.bIgnoreOutOfWorld.Get(&Actor) || P.bWorldGeometry.Get(&Actor))
	{
		return;
	}
	const FVector At = P.At(Actor);
	const FUSObject* const Zone = P.GetZone(Actor);
	const double Below = Zones->GetKillZAt(At * S) / S;
	const bool bGrace = Zone && USValues::Read<uint32>(Zone, TEXT("bSoftKillZ")) != 0 && USProps().Physics.Get<uint8>(&Actor) != PHYS_Walking;
	if (At.Z >= Below - (bGrace ? 2000.0 : 0.0))
	{
		return;
	}
	const uint8 Kind = USValues::Read<uint8>(Zone, TEXT("KillZType"));
	TellPawn(Actor, TEXT("FellOutOfWorld"), [Kind](FUSParms& Parms) { Parms.Byte(Kind); });
}

void FUSServerGame::SetPhysics(FUSObject& Actor, uint8 NewPhysics, FUSObject* Floor, const FVector& FloorNormal)
{
	const FUSEngineProps& E = USProps();
	if (E.Physics.Get<uint8>(&Actor) == NewPhysics)
	{
		return;
	}
	if (E.Physics.Get<uint8>(&Actor) == PHYS_Karma)
	{
		ForgetHull(Actor);
	}
	E.Physics.Set<uint8>(&Actor, NewPhysics);
	switch (NewPhysics)
	{
	case PHYS_Karma:
		ForgetBody(Actor);
		break;
	case PHYS_None:
		E.Velocity.Set<FUSVector>(&Actor, FUSVector());
		E.Acceleration.Set<FUSVector>(&Actor, FUSVector());
		break;
	case PHYS_Falling: case PHYS_Flying: case PHYS_Swimming: case PHYS_Projectile: case PHYS_Ladder:
		// (whoever is in the air stands on nothing)
		if (E.Base.Get<FUSObject*>(&Actor) && ServerProps().IsPawn(Actor))
		{
			SetBase(Actor, nullptr);
		}
		break;
	default:
		if (Floor)
		{
			SetBase(Actor, Floor);
		}
		break;
	}
}

void FUSServerGame::SetBase(FUSObject& Actor, FUSObject* NewBase)
{
	const FUSEngineProps& E = USProps();
	FUSObject* const Old = E.Base.Get<FUSObject*>(&Actor);
	NewBase = NewBase && !NewBase->IsPendingKill() ? NewBase : nullptr;
	for (const FUSObject* On = NewBase; On; On = E.Base.Get<FUSObject*>(const_cast<FUSObject*>(On)))
	{
		if (On == &Actor)
		{
			return; // (not onto what stands on it)
		}
	}
	if (Old == NewBase)
	{
		return;
	}
	USActors::SetBase(&Actor, NewBase);
	if (Old && !Old->IsPendingKill())
	{
		TellPawn(*Old, TEXT("Detach"), [&Actor](FUSParms& Parms) { Parms.Object(&Actor); });
	}
	if (NewBase && !NewBase->IsPendingKill() && !Actor.IsPendingKill())
	{
		TellPawn(*NewBase, TEXT("Attach"), [&Actor](FUSParms& Parms) { Parms.Object(&Actor); });
	}
	if (!Actor.IsPendingKill())
	{
		USActors::CallEvent(&Actor, TEXT("BaseChange"));
	}
}

#endif // OPENUT2K4_USCRIPT_ENABLED
