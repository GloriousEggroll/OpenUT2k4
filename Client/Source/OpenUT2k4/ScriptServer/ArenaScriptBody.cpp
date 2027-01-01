#include "ArenaScriptBody.h"

#include "../ArenaCharacterMovement.h"
#include "../ArenaUE2World.h"
#include "../Net/UE2BoxPawn.h"
#include "Components/SkeletalMeshComponent.h"

AArenaScriptBody::AArenaScriptBody(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer.SetDefaultSubobjectClass<UArenaCharacterMovement>(ACharacter::CharacterMovementComponentName)
		.SetDefaultSubobjectClass<UUE2ServerBoxCollision>(ACharacter::CapsuleComponentName))
{
	PrimaryActorTick.bCanEverTick = false;
	bReplicates = false;
	bUseControllerRotationYaw = false;
	AutoPossessAI = EAutoPossessAI::Disabled;
	SpawnCollisionHandlingMethod = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	GetMesh()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	UArenaCharacterMovement& Move = GetMovement();
	Move.PrimaryComponentTick.bCanEverTick = false;
	Move.bRunPhysicsWithNoController = true;
	Move.bOrientRotationToMovement = false;
	Move.bEnablePhysicsInteraction = false;
	// (as for those who join our other games, AUE2BoxPawn)
	Move.MaxSimulationTimeStep = 0.15f;
	Move.bUE2ServerBraking = true;
	Move.bUE2MoveBackoff = true;
}

UArenaCharacterMovement& AArenaScriptBody::GetMovement() const
{
	return *CastChecked<UArenaCharacterMovement>(GetCharacterMovement());
}

void AArenaScriptBody::MoveBlockedBy(const FHitResult& Impact)
{
	Super::MoveBlockedBy(Impact);
	Hits.Add(Impact);
}

void AArenaScriptBody::Landed(const FHitResult& Hit)
{
	bLanded = true;
	LandingSpeed = GetMovement().Velocity;
	LandingNormal = Hit.ImpactNormal;
	Super::Landed(Hit);
}

void AArenaScriptBody::SetSize(double Radius, double HalfHeight)
{
	if (Wide != Radius || High != HalfHeight)
	{
		Wide = Radius;
		High = HalfHeight;
	}
	ApplySize(false);
}

void AArenaScriptBody::ApplySize(bool bRises)
{
	constexpr double S = ArenaUE2World::Scale, WalkExtraHeight = 4.78;
	const bool bWalking = GetMovement().IsMovingOnGround();
	const double Extra = bWalking ? WalkExtraHeight * S : 0.0;
	GetMovement().NearerToTerrain = bWalking ? 3.78 * S : 0.0;
	UUE2NetBoxCollision* const Box = CastChecked<UUE2NetBoxCollision>(GetCapsuleComponent());
	// (the engine's capsule is never wider than it is high)
	const double Old = Box->GetUnscaledCapsuleHalfHeight(), New = High + Extra, Around = FMath::Min(Wide, High);
	if (FMath::IsNearlyEqual(Old, New, 0.01) && FMath::IsNearlyEqual(Box->GetUnscaledCapsuleRadius(), Around, 0.01))
	{
		return;
	}
	Box->Lift = float(Extra);
	Box->SetCapsuleSize(float(Around), float(New));
	if (bRises && New > Old)
	{
		AddActorWorldOffset(FVector(0.0, 0.0, New - Old), false, nullptr, ETeleportType::TeleportPhysics);
	}
}

void AArenaScriptBody::OnMovementModeChanged(EMovementMode PrevMovementMode, uint8 PreviousCustomMode)
{
	Super::OnMovementModeChanged(PrevMovementMode, PreviousCustomMode);
	ApplySize(bLanded);
}

void AArenaScriptBody::Step(float DeltaSeconds, const FVector& Input)
{
	Hits.Reset();
	bLanded = false;
	GetMovement().SimulateNetStep(DeltaSeconds, Input);
}
