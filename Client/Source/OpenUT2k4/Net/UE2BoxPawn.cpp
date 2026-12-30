#include "UE2BoxPawn.h"

#include "../ArenaCharacterMovement.h"
#include "../ArenaUE2World.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "PhysicsEngine/BodySetup.h"

bool UUE2NetBoxCollision::UseBox()
{
	static const bool bCapsule = FParse::Param(FCommandLine::Get(), TEXT("UE2NetCapsuleCollision"));
	return !bCapsule;
}

void UUE2NetBoxCollision::UpdateBodySetup()
{
	if (!UseBox())
	{
		Super::UpdateBodySetup();
		return;
	}
	if (!ShapeBodySetup || ShapeBodySetup->AggGeom.BoxElems.Num() != 1 || ShapeBodySetup->AggGeom.SphylElems.Num() != 0)
	{
		ShapeBodySetup = NewObject<UBodySetup>(this, NAME_None, RF_Transient);
		ShapeBodySetup->CollisionTraceFlag = CTF_UseSimpleAsComplex;
		ShapeBodySetup->AggGeom.BoxElems.Add(FKBoxElem());
		ShapeBodySetup->bNeverNeedsCookedCollisionData = true;
		bUseArchetypeBodySetup = false;
		BodyInstance.BodySetup = ShapeBodySetup;
	}
	SetBox(ShapeBodySetup->AggGeom.BoxElems[0]);
}

FCollisionShape UUE2NetBoxCollision::GetCollisionShape(float Inflation) const
{
	if (!UseBox())
	{
		return Super::GetCollisionShape(Inflation);
	}
	return FCollisionShape::MakeBox(FVector(GetScaledCapsuleRadius(), GetScaledCapsuleRadius(), GetScaledCapsuleHalfHeight())).Inflate(Inflation);
}

void UUE2NetBoxCollision::SetBox(FKBoxElem& Box) const
{
	// (what keeps it off the floor doesn't make its head any higher)
	Box.Center = FVector(0.0, 0.0, -0.5 * Lift);
	Box.X = 2.f * GetUnscaledCapsuleRadius();
	Box.Y = 2.f * GetUnscaledCapsuleRadius();
	Box.Z = 2.f * GetUnscaledCapsuleHalfHeight() - Lift;
}

void UUE2ServerBoxCollision::UpdateBodySetup()
{
	if (!UseBox())
	{
		Super::UpdateBodySetup();
		return;
	}
	if (!ShapeBodySetup || ShapeBodySetup->AggGeom.BoxElems.Num() != 1 || ShapeBodySetup->AggGeom.SphylElems.Num() != 1)
	{
		ShapeBodySetup = NewObject<UBodySetup>(this, NAME_None, RF_Transient);
		ShapeBodySetup->CollisionTraceFlag = CTF_UseSimpleAsComplex;
		ShapeBodySetup->AggGeom.BoxElems.Add_GetRef(FKBoxElem()).SetCollisionEnabled(ECollisionEnabled::NoCollision);
		ShapeBodySetup->AggGeom.SphylElems.Add(FKSphylElem());
		ShapeBodySetup->bNeverNeedsCookedCollisionData = true;
		bUseArchetypeBodySetup = false;
		BodyInstance.BodySetup = ShapeBodySetup;
	}
	// (a component moves with all its shapes, whether others meet them or not)
	SetBox(ShapeBodySetup->AggGeom.BoxElems[0]);
	FKSphylElem& Cylinder = ShapeBodySetup->AggGeom.SphylElems[0];
	Cylinder.SetTransform(FTransform::Identity);
	Cylinder.Radius = GetUnscaledCapsuleRadius();
	Cylinder.Length = 2.f * FMath::Max(0.f, GetUnscaledCapsuleHalfHeight() - Lift - GetUnscaledCapsuleRadius());
}

bool UUE2ServerBoxCollision::ComponentOverlapMultiImpl(TArray<FOverlapResult>& OutOverlaps, const UWorld* InWorld, const FVector& Pos, const FQuat& Rot, ECollisionChannel TestChannel,
	const FComponentQueryParams& Params, const FCollisionObjectQueryParams& ObjectQueryParams) const
{
	if (!UseBox() || !InWorld)
	{
		return Super::ComponentOverlapMultiImpl(OutOverlaps, InWorld, Pos, Rot, TestChannel, Params, ObjectQueryParams);
	}
	FComponentQueryParams Others = Params;
	Others.AddIgnoredComponent_LikelyDuplicatedRoot(this);
	const FCollisionShape Cylinder = FCollisionShape::MakeCapsule(GetScaledCapsuleRadius(), GetScaledCapsuleHalfHeight() - Lift);
	OutOverlaps.Reset();
	return ObjectQueryParams.IsValid() ? InWorld->OverlapMultiByObjectType(OutOverlaps, Pos, Rot, ObjectQueryParams, Cylinder, Others)
		: InWorld->OverlapMultiByChannel(OutOverlaps, Pos, Rot, TestChannel, Cylinder, Others, FCollisionResponseParams(GetCollisionResponseToChannels()));
}

AUE2BoxPawn::AUE2BoxPawn(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer.SetDefaultSubobjectClass<UUE2NetBoxCollision>(ACharacter::CapsuleComponentName))
{
	bStandsLow = false;
	Rise = 0.0;
	// the body (and its collision box) keeps facing +X; the view turns
	bUseControllerRotationYaw = !UUE2NetBoxCollision::UseBox();
	UArenaCharacterMovement* const Move = CastChecked<UArenaCharacterMovement>(GetCharacterMovement());
	// UE2 physWalking computes the velocity once per move (calcVelocity over the whole DeltaTime) and only splits the
	// movement; the engine's substeps (0.05 s) would accelerate and brake in smaller steps than the server
	Move->MaxSimulationTimeStep = 0.15f;
	Move->bUE2ServerBraking = true;
	// UE2 MoveActor's 2 UU back-off from what the pawn hits (test hook -UE2NetNoBackoff: without, for A/B runs)
	Move->bUE2MoveBackoff = !FParse::Param(FCommandLine::Get(), TEXT("UE2NetNoBackoff"));
}

float AUE2BoxPawn::GetMovementYaw() const
{
	return Controller ? float(Controller->GetControlRotation().Yaw) : Super::GetMovementYaw();
}

void AUE2BoxPawn::ApplyNetCollision()
{
	constexpr float S = ArenaUE2World::Scale, WalkExtraHeight = 4.78f;
	UCapsuleComponent* Cap = GetCapsuleComponent();
	UCharacterMovementComponent* CM = GetCharacterMovement();
	if (!Cap || !CM)
	{
		return;
	}
	const bool bWalking = CM->IsMovingOnGround();
	const float Extra = bWalking ? WalkExtraHeight : 0.f;
	// (a server's pawn walks 5.85 units above a floor, but 2.0 to 2.15 above a terrain)
	CastChecked<UArenaCharacterMovement>(CM)->NearerToTerrain = bWalking ? 3.78 * S : 0.0;
	const float Old = Cap->GetUnscaledCapsuleHalfHeight();
	const float Base = bIsCrouched ? 29.f : 44.f;
	const float New = (Base + Extra) * S;
	CM->SetCrouchedHalfHeight((29.f + Extra) * S);
	if (FMath::IsNearlyEqual(Old, New, 0.01f))
	{
		return;
	}
	if (UUE2NetBoxCollision* const Box = Cast<UUE2NetBoxCollision>(Cap))
	{
		Box->Lift = Extra * S;
	}
	Cap->SetCapsuleSize(25.f * S, New);
	if (New > Old && !bNoLandingLift)
	{
		// landed: the server's walking pawn rises above the point of contact
		AddActorWorldOffset(FVector(0.f, 0.f, New - Old), false, nullptr, ETeleportType::TeleportPhysics);
	}
}

void AUE2BoxPawn::OnEndCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust)
{
	Super::OnEndCrouch(HalfHeightAdjust, ScaledHalfHeightAdjust);
	ApplyNetCollision();
}

void AUE2BoxPawn::OnMovementModeChanged(EMovementMode PrevMovementMode, uint8 PreviousCustomMode)
{
	Super::OnMovementModeChanged(PrevMovementMode, PreviousCustomMode);
	if (PrevMovementMode == MOVE_Walking && GetCharacterMovement()->IsFalling())
	{
		// (nothing stands higher or lower in the air)
		if (!bNoLandingLift && Rise != 0.0)
		{
			AddActorWorldOffset(FVector(0.0, 0.0, Rise), false, nullptr, ETeleportType::TeleportPhysics);
		}
		StandAt(0.0);
	}
	ApplyNetCollision();
}

AUE2ServerPawn::AUE2ServerPawn(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer.SetDefaultSubobjectClass<UUE2ServerBoxCollision>(ACharacter::CapsuleComponentName))
{
	// (the box may be too tight where it starts, turned as the start is)
	SpawnCollisionHandlingMethod = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
}

void AUE2ServerPawn::Step(float DeltaTime, const FVector& Input)
{
	const FRotator Stands = GetActorRotation();
	if (UUE2NetBoxCollision::UseBox())
	{
		SetActorRotation(FRotator::ZeroRotator);
	}
	CastChecked<UArenaCharacterMovement>(GetCharacterMovement())->SimulateNetStep(DeltaTime, Input);
	SetActorRotation(Stands);
}

void AUE2ServerPawn::GoTo(const FVector& Place)
{
	constexpr double Rounding = 0.75 * ArenaUE2World::Scale;
	const FRotator Stands = GetActorRotation();
	if (UUE2NetBoxCollision::UseBox())
	{
		SetActorRotation(FRotator::ZeroRotator);
	}
	SetActorLocation(Place, true);
	if ((GetActorLocation() - Place).GetAbsMax() > Rounding)
	{
		SetActorLocation(Place, false, nullptr, ETeleportType::None);
	}
	SetActorRotation(Stands);
}

TOptional<double> AUE2ServerPawn::GetHeight() const
{
	FFindFloorResult Floor;
	GetCharacterMovement()->FindFloor(GetActorLocation(), Floor, false);
	return Floor.IsWalkableFloor() ? Floor.GetDistanceToFloor() / ArenaUE2World::Scale : TOptional<double>();
}

void AUE2ServerPawn::LandHere()
{
	UArenaCharacterMovement* const Move = CastChecked<UArenaCharacterMovement>(GetCharacterMovement());
	FFindFloorResult Floor;
	Move->FindFloor(GetActorLocation(), Floor, false);
	bNoLandingLift = true;
	Move->ProcessLanded(Floor.HitResult, 0.f, 0);
	bNoLandingLift = false;
}
