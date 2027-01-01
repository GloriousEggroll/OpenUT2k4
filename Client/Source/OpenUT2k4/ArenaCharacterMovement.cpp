#include "ArenaCharacterMovement.h"
#include "ArenaBreakable.h"
#include "ArenaCharacter.h"
#include "ArenaDamage.h"
#include "ArenaGameMode.h"
#include "ArenaTypes.h"
#include "ArenaUE2World.h"
#include "ArenaWorldZones.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/OverlapResult.h"
#include "Engine/StaticMesh.h"
#include "Misc/CommandLine.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "OpenUT2k4.h"
#include "GameFramework/Controller.h"
#include "GameFramework/PhysicsVolume.h"

UArenaCharacterMovement::UArenaCharacterMovement()
{
	GravityScale = ArenaTuning::GravityScale;
	MaxWalkSpeed = ArenaTuning::GroundSpeed;
	MaxWalkSpeedCrouched = ArenaTuning::GroundSpeed * ArenaTuning::CrouchedPct;
	MaxSwimSpeed = ArenaTuning::WaterSpeed;
	// PHYS_Flying uses AirSpeed (xPawn 440 UU/s, as GroundSpeed); flying monsters set their own
	MaxFlySpeed = ArenaTuning::GroundSpeed;
	MaxAcceleration = ArenaTuning::AccelRate;
	// UE2 braking: Velocity -= 2 * Velocity * dt * GroundFriction, no constant deceleration.
	BrakingDecelerationWalking = 0.f;
	BrakingDecelerationFalling = 0.f;
	BrakingDecelerationSwimming = 0.f;
	BrakingFrictionFactor = 2.f;
	GroundFriction = DefaultGroundFriction;
	AirControl = ArenaTuning::AirControl;
	AirControlBoostMultiplier = 1.f;
	AirControlBoostVelocityThreshold = 0.f;
	FallingLateralFriction = 0.f;
	JumpZVelocity = ArenaTuning::JumpZ;
	MaxStepHeight = ArenaTuning::MaxStepHeight;
	SetWalkableFloorZ(ArenaTuning::WalkableFloorZ);
	// UE2 pawns are cylinders: stand fully on ledges.
	bUseFlatBaseForFloorChecks = true;
	PerchRadiusThreshold = 0.f;
	bCanWalkOffLedges = true;
	bCanWalkOffLedgesWhenCrouching = false;
	// Lifts: UE2 adds only the base's vertical speed, and only when jumping (AArenaCharacter::DoJumpUE2).
	bImpartBaseVelocityX = false;
	bImpartBaseVelocityY = false;
	bImpartBaseVelocityZ = false;
	bImpartBaseAngularVelocity = false;
	// UE2 Pawn Buoyancy 99 / Mass 100; water jump: PlayerSwimming.NotifyPhysicsVolumeChange.
	Buoyancy = 0.99f;
	JumpOutOfWaterPitch = 11.25f;
	MaxOutOfWaterStepHeight = 1.1f * ArenaTuning::MaxStepHeight;
	OutofWaterZ = 840.f + 2.f * ArenaTuning::CapsuleRadius;
	bOrientRotationToMovement = false;
}

void UArenaCharacterMovement::UpdateBaseVelocity(float DeltaTime)
{
	UPrimitiveComponent* Base = CharacterOwner ? Cast<UPrimitiveComponent>(CharacterOwner->GetMovementBaseObject()) : nullptr;
	if (Base && Base->Mobility != EComponentMobility::Movable)
	{
		Base = nullptr;
	}
	const FVector Loc = Base ? Base->GetComponentLocation() : FVector::ZeroVector;
	// The base's own velocity when it reports one (AArenaMover), else its motion since the last physics step.
	const FVector Reported = Base ? Base->GetComponentVelocity() : FVector::ZeroVector;
	BaseVelocity = !Reported.IsNearlyZero() ? Reported
		: (Base && Base == TrackedBase.Get() && DeltaTime > UE_KINDA_SMALL_NUMBER) ? (Loc - TrackedBaseLocation) / DeltaTime : FVector::ZeroVector;
	TrackedBase = Base;
	TrackedBaseLocation = Loc;
}

void UArenaCharacterMovement::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	UpdateBaseVelocity(DeltaTime);
	if (MaxMoveTime > 0.f)
	{
		DeltaTime = FMath::Min(DeltaTime, MaxMoveTime);
	}
	if (AArenaCharacter* Char = Cast<AArenaCharacter>(CharacterOwner))
	{
		Char->PreMovementUpdate(DeltaTime);
	}
	ApplyVolumePreMove(DeltaTime);
	UpdateTerrainCollision();
	UpdateVehicleCollision();
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	ApplyZoneVelocity(DeltaTime);
}

bool UArenaCharacterMovement::MoveUpdatedComponentImpl(const FVector& Delta, const FQuat& NewRotation, bool bSweep, FHitResult* OutHit, ETeleportType Teleport)
{
	const double Size = Delta.Size();
	// walking: mostly horizontal moves only (the floor checks and step downs keep the floor distance); falling: all
	// (UE2 lands on a floor within 2 UU along the move, one step sooner than a plain sweep)
	if (!bUE2MoveBackoff || !bSweep || !UpdatedComponent || Size < UE_KINDA_SMALL_NUMBER || (MovementMode != MOVE_Falling && FMath::Abs(Delta.Z) > Delta.Size2D()))
	{
		return MoveExactly(Delta, NewRotation, bSweep, OutHit, Teleport);
	}
	// UE2 ULevel::MoveActor: TestAdjust = 2; trace Delta + 2 along it; a hit: Time = ((Size + 2) * Time - 2) / Size, or 0
	const double Adjust = 2.0 * ArenaUE2World::Scale;
	const FVector Dir = Delta / Size;
	const FVector Start = UpdatedComponent->GetComponentLocation();
	FHitResult Hit(1.f);
	const bool bMoved = MoveExactly(Delta + Dir * Adjust, NewRotation, true, &Hit, Teleport);
	if (Hit.bStartPenetrating)
	{
		if (OutHit)
		{
			*OutHit = Hit;
		}
		return bMoved;
	}
	double Travel = Size;
	if (Hit.bBlockingHit)
	{
		Travel = FMath::Max(0.0, double(Hit.Time) * (Size + Adjust) - Adjust);
		Hit.Time = float(Travel / Size);
		Hit.Distance = float(Travel);
	}
	// to Start + Dir * Travel (a short step back along the swept path: nothing to sweep)
	const FVector Back = Start + Dir * Travel - UpdatedComponent->GetComponentLocation();
	if (!Back.IsNearlyZero())
	{
		Super::MoveUpdatedComponentImpl(Back, NewRotation, false, nullptr, ETeleportType::None);
	}
	if (Hit.bBlockingHit)
	{
		Hit.Location = UpdatedComponent->GetComponentLocation();
		Hit.TraceEnd = Start + Delta;
	}
	if (OutHit)
	{
		*OutHit = Hit;
	}
	return bMoved;
}

bool UArenaCharacterMovement::MeetsExactly(FHitResult& OutHit, const FVector& Start, const FVector& End, double Radius, double HalfHeight) const
{
	const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(this);
	if (!Zones || !HasBoxCollision())
	{
		return false;
	}
	const FVector Down(0.0, 0.0, HalfHeight - NearerToTerrain), From = Start - Down, To = End - Down;
	const FBox Way = FBox(From.ComponentMin(To), From.ComponentMax(To)).ExpandBy(1.0);
	bool bMet = false;
	for (const TWeakObjectPtr<UPrimitiveComponent>& Part : Zones->GetTerrain())
	{
		UPrimitiveComponent* const Its = Part.Get();
		FHitResult Hit(1.f);
		FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaMeetsTerrain), true);
		Query.bReturnPhysicalMaterial = true;
		static const FName Ceiling(TEXT("ArenaCeiling")); // (Inverted: that one keeps meeting the box itself)
		if (Its && !Its->ComponentHasTag(Ceiling) && Its->Bounds.GetBox().Intersect(Way) && Its->LineTraceComponent(Hit, From, To, Query) && Hit.ImpactNormal.Z > 0.0 && FVector::DotProduct(Hit.ImpactNormal, To - From) < 0.0
			&& (!bMet || Hit.Time < OutHit.Time))
		{
			OutHit = Hit;
			OutHit.Normal = Hit.ImpactNormal;
			OutHit.Location = Hit.ImpactPoint + Down;
			OutHit.TraceStart = Start;
			OutHit.TraceEnd = End;
			OutHit.bBlockingHit = true;
			OutHit.bStartPenetrating = false;
			bMet = true;
		}
	}
	const FVector Delta = End - Start;
	const double Along = Delta.SizeSquared2D();
	for (const UArenaWorldZoneSubsystem::FCylinder& Its : Zones->GetCylinders())
	{
		if (const UPrimitiveComponent* const Shape = Its.Its.Get(); Shape && !Shape->IsCollisionEnabled())
		{
			continue; // (it broke)
		}
		// (the pawn's middle against a cylinder that is larger by the pawn's own)
		const FVector Off = Start - Its.Middle;
		const double Reach = Its.Radius + Radius, High = Its.HalfHeight + HalfHeight, Out = Off.SizeSquared2D() - Reach * Reach, Toward = Off.X * Delta.X + Off.Y * Delta.Y;
		double Time = -1.0;
		FVector Normal = FVector::ZeroVector;
		if (Toward < 0.0 && FMath::Square(Toward) >= Along * Out)
		{
			// (from a little inside of it on: at once)
			Time = Out > 0.0 ? (-Toward - FMath::Sqrt(FMath::Square(Toward) - Along * Out)) / Along : FMath::Abs(Off.Z) < High - 4.0 * ArenaUE2World::Scale ? 0.0 : -1.0;
			Normal = (Off + Time * Delta).GetSafeNormal2D();
			Time = Time <= 1.0 && FMath::Abs(Off.Z + Time * Delta.Z) < High ? Time : -1.0;
		}
		if (Time < 0.0 && Off.Z * Delta.Z < 0.0 && FMath::Abs(Off.Z) >= High)
		{
			// onto its top, or against its underside
			const double There = (FMath::Abs(Off.Z) - High) / FMath::Abs(Delta.Z);
			if (There <= 1.0 && (Off + There * Delta).SizeSquared2D() < Reach * Reach)
			{
				Time = There;
				Normal = FVector(0.0, 0.0, FMath::Sign(Off.Z));
			}
		}
		if (Time >= 0.0 && (!bMet || Time < OutHit.Time))
		{
			UPrimitiveComponent* const Body = Its.Its.Get();
			OutHit = FHitResult(Body ? Body->GetOwner() : nullptr, Body, Start + Time * Delta - Normal * (Normal.Z != 0.0 ? HalfHeight : Radius), Normal);
			OutHit.Time = float(Time);
			OutHit.Distance = float(Time * Delta.Size());
			OutHit.Location = Start + Time * Delta;
			OutHit.TraceStart = Start;
			OutHit.TraceEnd = End;
			OutHit.bBlockingHit = true;
			bMet = true;
		}
	}
	return bMet;
}

bool UArenaCharacterMovement::IsSeam(const FHitResult& Hit, const FVector& Dir, FVector& OutWall) const
{
	const FVector Ahead = Dir.GetSafeNormal2D();
	if (!Hit.bBlockingHit || Hit.bStartPenetrating || Ahead.IsZero())
	{
		return false;
	}
	// (the parts of the wall may lie in two of the map's pieces)
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaSeam), true, CharacterOwner);
	FCollisionResponseParams Response;
	InitCollisionParams(Query, Response);
	Query.bTraceComplex = true;
	const auto Meets = [&](const FVector& From, const FVector& To, FHitResult& Out) { return GetWorld()->LineTraceSingleByChannel(Out, From, To, UpdatedComponent->GetCollisionObjectType(), Query, Response); };
	for (const double Side : { 1.0, -1.0 })
	{
		const FVector Out = FVector(-Ahead.Y, Ahead.X, 0.0) * Side;
		FHitResult Before, Behind, Between;
		if (!Meets(Hit.ImpactPoint + Ahead + 3.0 * Out, Hit.ImpactPoint + Ahead - 3.0 * Out, Before) || !Meets(Hit.ImpactPoint - Ahead + 3.0 * Out, Hit.ImpactPoint - Ahead - 3.0 * Out, Behind))
		{
			continue;
		}
		const FVector Wall = Before.ImpactNormal;
		if ((Wall | Behind.ImpactNormal) < 0.9999 || FMath::Abs((Before.ImpactPoint - Behind.ImpactPoint) | Wall) > 0.05 || (Wall | Dir) < -0.01 || (Wall | Out) < 0.5)
		{
			continue;
		}
		const FVector On = Hit.ImpactPoint - ((Hit.ImpactPoint - Before.ImpactPoint) | Wall) * Wall;
		if (!Meets(On + 0.2 * Wall - 3.0 * Ahead, On + 0.2 * Wall + 3.0 * Ahead, Between) && !Meets(On + Wall - 3.0 * Ahead, On + Wall + 3.0 * Ahead, Between))
		{
			OutWall = Wall;
			return true;
		}
	}
	return false;
}

bool UArenaCharacterMovement::MovePastSeams(const FVector& Delta, const FQuat& NewRotation, FHitResult& OutHit, ETeleportType Teleport)
{
	const FVector Start = UpdatedComponent->GetComponentLocation(), Dir = Delta.GetSafeNormal();
	const double Size = Delta.Size();
	bool bMoved = Super::MoveUpdatedComponentImpl(Delta, NewRotation, true, &OutHit, Teleport);
	double Gone = OutHit.bBlockingHit ? OutHit.Time : 1.0;
	FVector Wall;
	for (int32 Seams = 0; Seams < 4 && Gone < 1.0 && IsSeam(OutHit, Dir, Wall); ++Seams)
	{
		Super::MoveUpdatedComponentImpl(0.1 * Wall, NewRotation, true, nullptr, Teleport);
		const double Left = 1.0 - Gone;
		OutHit = FHitResult(1.f);
		bMoved |= Super::MoveUpdatedComponentImpl(Delta * Left, NewRotation, true, &OutHit, Teleport);
		Gone += Left * (OutHit.bBlockingHit ? OutHit.Time : 1.0);
	}
	if (OutHit.bBlockingHit)
	{
		OutHit.Time = float(Gone);
		OutHit.Distance = float(Gone * Size);
		OutHit.TraceStart = Start;
		OutHit.TraceEnd = Start + Delta;
	}
	return bMoved;
}

bool UArenaCharacterMovement::MoveExactly(const FVector& Delta, const FQuat& NewRotation, bool bSweep, FHitResult* OutHit, ETeleportType Teleport)
{
	const double Size = Delta.Size();
	if (!bSweep || !UpdatedComponent || !CharacterOwner || Size < UE_KINDA_SMALL_NUMBER || !HasBoxCollision())
	{
		return Super::MoveUpdatedComponentImpl(Delta, NewRotation, bSweep, OutHit, Teleport);
	}
	const double Radius = CharacterOwner->GetSimpleCollisionRadius(), HalfHeight = CharacterOwner->GetSimpleCollisionHalfHeight();
	FHitResult Ground(1.f);
	if (!IsFalling() || Velocity.Z <= 0.0)
	{
		// (a place that a server has rounded, or a body that has just grown, may be a little under it)
		constexpr double Under = 6.0 * ArenaUE2World::Scale;
		const FVector At = UpdatedComponent->GetComponentLocation();
		if (MeetsExactly(Ground, At + FVector(0.0, 0.0, Under), At, Radius, HalfHeight) && Ground.Normal.Z > 0.0)
		{
			Super::MoveUpdatedComponentImpl(FVector(0.0, 0.0, Under * (1.0 - Ground.Time) + 0.1), NewRotation, true, nullptr, Teleport);
		}
	}
	const FVector Start = UpdatedComponent->GetComponentLocation();
	if (!MeetsExactly(Ground, Start, Start + Delta, Radius, HalfHeight))
	{
		FHitResult Hit(1.f);
		const bool bMoved = MovePastSeams(Delta, NewRotation, Hit, Teleport);
		if (OutHit)
		{
			*OutHit = Hit;
		}
		return bMoved;
	}
	// as far as that (the engine's sweeps stop a millimetre before what they meet), if nothing else is before it
	const double Until = FMath::Max(0.0, Ground.Time * Size - 0.1) / Size;
	FHitResult Other(1.f);
	const bool bMoved = MovePastSeams(Delta * Until, NewRotation, Other, Teleport);
	if (Other.bBlockingHit)
	{
		Other.Time *= float(Until);
		Other.TraceEnd = Start + Delta;
	}
	else
	{
		Other = Ground;
		Other.Time = float(Until);
		Other.Distance = float(Until * Size);
		Other.Location = UpdatedComponent->GetComponentLocation();
	}
	if (OutHit)
	{
		*OutHit = Other;
	}
	return bMoved;
}

void UArenaCharacterMovement::PhysCustom(float DeltaTime, int32 Iterations)
{
	if (CustomMovementMode != CustomLadder || !CharacterOwner || DeltaTime <= 0.f)
	{
		Super::PhysCustom(DeltaTime, Iterations);
		return;
	}
	// UE2 PlayerClimbing: Acceleration = aForward * ClimbDir; physLadder climbs at LadderSpeed, up when the acceleration
	// points along ClimbDir, down otherwise, and stops without input
	const FRotator Yaw(0.f, CharacterOwner->GetControlRotation().Yaw, 0.f);
	// the forward input (live), or the climb acceleration itself (net play replays moves with Accel = aForward * ClimbDir)
	const float Forward = float(FVector::DotProduct(Acceleration, Yaw.Vector()) + FVector::DotProduct(Acceleration, LadderClimbDir.GetSafeNormal()));
	const float Sign = FMath::Abs(Forward) < 1.f ? 0.f : FMath::Sign(Forward);
	Velocity = LadderClimbDir.GetSafeNormal() * LadderSpeed * Sign;
	if (Velocity.IsNearlyZero())
	{
		return;
	}
	FHitResult Hit;
	const FVector Delta = Velocity * DeltaTime;
	SafeMoveUpdatedComponent(Delta, UpdatedComponent->GetComponentQuat(), true, Hit);
	if (Hit.IsValidBlockingHit())
	{
		if (Velocity.Z < 0.f && Hit.ImpactNormal.Z >= GetWalkableFloorZ())
		{
			// climbed down onto the floor
			SetMovementMode(MOVE_Walking);
			return;
		}
		SlideAlongSurface(Delta, 1.f - Hit.Time, Hit.Normal, Hit, true);
	}
}

void UArenaCharacterMovement::SimulateNetStep(float DeltaTime, const FVector& InputVector)
{
	if (!HasValidData() || DeltaTime <= 0.f)
	{
		return;
	}
	UpdateBaseVelocity(DeltaTime);
	if (AArenaCharacter* Char = Cast<AArenaCharacter>(CharacterOwner))
	{
		Char->PreMovementUpdate(DeltaTime);
	}
	ApplyVolumePreMove(DeltaTime);
	UpdateTerrainCollision();
	UpdateVehicleCollision();
	// UCharacterMovementComponent::TickComponent for a locally controlled pawn: the input vector to an acceleration,
	// then PerformMovement
	ConsumeInputVector();
	ControlledCharacterMove(InputVector, DeltaTime);
	ApplyZoneVelocity(DeltaTime);
}

namespace ArenaTerrainLocal
{
	TAutoConsoleVariable<int32> CVarTerrainOneSided(TEXT("arena.UE2TerrainOneSided"), 1,
		TEXT("1: UE2 terrain blocks pawns from above only (UE2 behaviour); 0: from both sides."));

	struct FTerrainList
	{
		TArray<TWeakObjectPtr<UPrimitiveComponent>> Comps;
		double CheckedAt = -100.0;
	};
	TMap<TWeakObjectPtr<UWorld>, FTerrainList>& Lists()
	{
		static TMap<TWeakObjectPtr<UWorld>, FTerrainList> L;
		return L;
	}
	const TArray<TWeakObjectPtr<UPrimitiveComponent>>& TerrainOf(UWorld* World)
	{
		TMap<TWeakObjectPtr<UWorld>, FTerrainList>& L = Lists();
		for (auto It = L.CreateIterator(); It; ++It)
		{
			if (!It.Key().IsValid())
			{
				It.RemoveCurrent();
			}
		}
		FTerrainList& T = L.FindOrAdd(World);
		const double Now = World->GetTimeSeconds();
		if (T.Comps.Num() == 0 && Now - T.CheckedAt > 5.0)
		{
			T.CheckedAt = Now;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (It->ActorHasTag(TEXT("ArenaUE2Terrain")) || It->ActorHasTag(TEXT("ArenaCylinder")))
				{
					TInlineComponentArray<UPrimitiveComponent*> Prims(*It);
					for (UPrimitiveComponent* C : Prims)
					{
						T.Comps.Add(C);
					}
				}
			}
		}
		return T.Comps;
	}
}

void UArenaCharacterMovement::UpdateTerrainCollision()
{
	UPrimitiveComponent* Me = UpdatedPrimitive;
	UWorld* World = GetWorld();
	if (!Me || !World || !CharacterOwner)
	{
		return;
	}
	const TArray<TWeakObjectPtr<UPrimitiveComponent>>& Terrain = ArenaTerrainLocal::TerrainOf(World);
	const bool bOneSided = ArenaTerrainLocal::CVarTerrainOneSided.GetValueOnGameThread() != 0;
	if (Terrain.Num() == 0 && IgnoredTerrain.Num() == 0)
	{
		return;
	}
	const FVector Loc = UpdatedComponent->GetComponentLocation();
	const float R = CharacterOwner->GetSimpleCollisionRadius();
	const float H = CharacterOwner->GetSimpleCollisionHalfHeight();
	// the runtime map's pawn terrain comes in a copy per pawn shape (ArenaRuntimeMap PawnTerrain), and so do its cylinders: skip the other one
	static const FName CapsuleTag(TEXT("ArenaTerrainCapsule")), BoxTag(TEXT("ArenaTerrainBox")), CylinderTag(TEXT("ArenaCylinder"));
	const FName OtherShape = Me->GetCollisionShape().IsBox() ? CapsuleTag : BoxTag;
	TArray<TWeakObjectPtr<UPrimitiveComponent>> Below;
	for (const TWeakObjectPtr<UPrimitiveComponent>& Ptr : Terrain)
	{
		UPrimitiveComponent* T = Ptr.Get();
		if (!T)
		{
			continue;
		}
		if (T->GetOwner() && T->GetOwner()->ActorHasTag(OtherShape))
		{
			Below.Add(T);
			continue;
		}
		if (!bOneSided || (T->GetOwner() && T->GetOwner()->ActorHasTag(CylinderTag)))
		{
			continue;
		}
		const FBox B = T->Bounds.GetBox().ExpandBy(FVector(R + 50.f, R + 50.f, 0.f));
		if (Loc.X < B.Min.X || Loc.X > B.Max.X || Loc.Y < B.Min.Y || Loc.Y > B.Max.Y || Loc.Z - H > B.Max.Z)
		{
			continue;
		}
		// the surface over the pawn's cylinder: above its head somewhere and nowhere under its feet = under the terrain
		if (Loc.Z + H < B.Min.Z - 200.f)
		{
			continue;
		}
		bool bOver = false, bUnder = false;
		static const FVector2D Offsets[] = { FVector2D(0, 0), FVector2D(1, 0), FVector2D(-1, 0), FVector2D(0, 1), FVector2D(0, -1) };
		for (const FVector2D& O : Offsets)
		{
			const FVector P(Loc.X + O.X * (R + 20.f), Loc.Y + O.Y * (R + 20.f), 0.f);
			FHitResult Hit;
			FCollisionQueryParams Q(SCENE_QUERY_STAT(ArenaTerrainSide), true);
			if (T->LineTraceComponent(Hit, FVector(P.X, P.Y, B.Max.Z + 10.f), FVector(P.X, P.Y, Loc.Z - H - 2.f * MaxStepHeight), Q))
			{
				if (Hit.ImpactPoint.Z > Loc.Z + H - 5.f)
				{
					bOver = true;
				}
				else if (Hit.ImpactPoint.Z < Loc.Z - H + 5.f)
				{
					bUnder = true; // standing on it, or all the way through
				}
			}
		}
		// only in the air (a pawn walking under an overhang or into a bank keeps colliding as before); once passing through,
		// keep going until the surface is under the feet (a pawn half way through must not get stuck in it)
		if (IsFalling() && !bUnder && ((bOver && Velocity.Z > 0.f) || IgnoredTerrain.Contains(Ptr)))
		{
			Below.Add(T);
		}
	}
	for (const TWeakObjectPtr<UPrimitiveComponent>& Old : IgnoredTerrain)
	{
		if (UPrimitiveComponent* T = Old.Get(); T && !Below.Contains(Old))
		{
			Me->IgnoreComponentWhenMoving(T, false);
		}
	}
	for (const TWeakObjectPtr<UPrimitiveComponent>& New : Below)
	{
		if (UPrimitiveComponent* T = New.Get())
		{
			Me->IgnoreComponentWhenMoving(T, true);
		}
	}
#if !UE_BUILD_SHIPPING
	static const bool bLog = FParse::Param(FCommandLine::Get(), TEXT("UE2LogImpacts"));
	if (bLog && Below.Num() != IgnoredTerrain.Num())
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("UE2Report: %s passes through %d terrain chunk(s) from below at %s (%d chunks)"), *CharacterOwner->GetName(), Below.Num(),
			*Loc.ToCompactString(), Terrain.Num());
	}
#endif
	IgnoredTerrain = MoveTemp(Below);
}

void UArenaCharacterMovement::UpdateVehicleCollision()
{
	UPrimitiveComponent* const Me = UpdatedPrimitive;
	const UWorld* const World = GetWorld();
	if (!Me || !World || !ArenaUE2World::IsUE2NetWorld(World) || !Me->IsQueryCollisionEnabled())
	{
		return;
	}
	TArray<TWeakObjectPtr<UPrimitiveComponent>> Over;
	TArray<FOverlapResult> Found;
	World->OverlapMultiByObjectType(Found, Me->GetComponentLocation(), Me->GetComponentQuat(), FCollisionObjectQueryParams(ECC_WorldDynamic), Me->GetCollisionShape(-1.f),
		FCollisionQueryParams(SCENE_QUERY_STAT(ArenaVehicleOver), false, CharacterOwner));
	for (const FOverlapResult& Its : Found)
	{
		if (UPrimitiveComponent* const Part = Its.GetComponent(); Part && Part->ComponentHasTag(ARENA_SHOT_BLOCKER_TAG) && Part->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Block)
		{
			Over.AddUnique(Part);
		}
	}
	for (const TWeakObjectPtr<UPrimitiveComponent>& Old : IgnoredVehicles)
	{
		if (UPrimitiveComponent* const Part = Old.Get(); Part && !Over.Contains(Old))
		{
			Me->IgnoreComponentWhenMoving(Part, false);
		}
	}
	for (const TWeakObjectPtr<UPrimitiveComponent>& New : Over)
	{
		Me->IgnoreComponentWhenMoving(New.Get(), true);
	}
	IgnoredVehicles = MoveTemp(Over);
}

void UArenaCharacterMovement::ApplyVolumePreMove(float DeltaTime)
{
	const AArenaPhysicsVolume* V = Cast<AArenaPhysicsVolume>(GetPhysicsVolume());
	if (!V || !HasValidData() || (CharacterOwner && CharacterOwner->GetLocalRole() == ROLE_SimulatedProxy))
	{
		return;
	}
	// Gravity pointing up (BR-Colossus tubes: Gravity.Z = +1, BloodRun's wind: +0.1): nothing holds the pawn on the
	// floor, it floats and the rest of the gravity (or ZoneVelocity) carries it.
	if (IsMovingOnGround() && V->Gravity.Z > 0.f)
	{
		SetMovementMode(MOVE_Falling);
	}
	// UE2 physSwimming: Velocity += Gravity * dt * (1 - Buoyancy); the engine's swimming applies only the Z part
	else if (IsSwimming() && V->HasLateralGravity() && DeltaTime > 0.f)
	{
		const FVector G = V->GetGravityVector() * GravityScale * (1.f - FMath::Clamp(Buoyancy, 0.f, 1.f));
		Velocity += FVector(G.X, G.Y, 0.f) * DeltaTime;
	}
}

void UArenaCharacterMovement::ApplyZoneVelocity(float DeltaTime)
{
	const AArenaPhysicsVolume* V = Cast<AArenaPhysicsVolume>(GetPhysicsVolume());
	if (!V || V->ZoneVelocity.IsNearlyZero() || V->bBounceVelocity || DeltaTime <= 0.f || !HasValidData()
		|| !(IsMovingOnGround() || IsFalling()) || (CharacterOwner && CharacterOwner->GetLocalRole() == ROLE_SimulatedProxy))
	{
		return;
	}
	// UE2 physWalking / physFalling move by (Velocity + ZoneVelocity) * dt; Velocity itself is unchanged (so no
	// friction, speed clamp or air control acts on the zone's part). Swimming: CalcVelocity.
	FVector Delta = V->ZoneVelocity * DeltaTime;
	if (IsMovingOnGround())
	{
		Delta.Z = 0.f;
	}
	FHitResult Hit;
	SafeMoveUpdatedComponent(Delta, UpdatedComponent->GetComponentQuat(), true, Hit);
	if (Hit.IsValidBlockingHit())
	{
		SlideAlongSurface(Delta, 1.f - Hit.Time, Hit.Normal, Hit, true);
	}
}

FVector UArenaCharacterMovement::NewFallVelocity(const FVector& InitialVelocity, const FVector& Gravity, float DeltaTime) const
{
	const APhysicsVolume* const Here = GetPhysicsVolume();
	const AArenaPhysicsVolume* const V = Cast<AArenaPhysicsVolume>(Here);
	FVector Result = InitialVelocity;
	if (DeltaTime > 0.f)
	{
		// (GetGravityZ: the volume's Z, GravityScale, test overrides)
		FVector Pull = Gravity;
		if (V)
		{
			Result *= 1.0 - FMath::Min(V->GetFallFriction(false) * DeltaTime, 1.0);
			const double Share = V->GetPawnPullShare();
			const FVector Whole = V->GetGravityVector() * GravityScale;
			Pull.X += (Whole.X + FallPush.X) * Share;
			Pull.Y += (Whole.Y + FallPush.Y) * Share;
		}
		else
		{
			Pull += FVector(FallPush.X, FallPush.Y, 0.0);
		}
		Result += Pull * DeltaTime;
		// A horizontal speed above the maximum is bound to itself. One at or below it isn't: one step may take it past the maximum (a 3369 server's pawn jumping
		// forward at 440 UU/s goes on at 440 + AccelRate * AirControl * dt).
		const double Speed = InitialVelocity.Size2D(), Faster = Result.Size2D();
		if (Speed > GetMaxSpeed() && Faster > Speed)
		{
			Result.X *= Speed / Faster;
			Result.Y *= Speed / Faster;
		}
	}
	FallPush = FVector::ZeroVector;
	// (PhysFalling limits it. Whom another machine moves doesn't come by there)
	const bool bElsewhere = Here && CharacterOwner && CharacterOwner->GetLocalRole() == ROLE_SimulatedProxy;
	return bElsewhere ? Result.GetClampedToMaxSize(FMath::Abs(Here->TerminalVelocity)) : Result;
}

float UArenaCharacterMovement::GetGravityZ() const
{
	const AArenaPhysicsVolume* const V = Cast<AArenaPhysicsVolume>(GetPhysicsVolume());
	return Super::GetGravityZ() * (V ? float(V->GetPawnPullShare()) : 1.f);
}

void UArenaCharacterMovement::PhysFalling(float DeltaTime, int32 Iterations)
{
	Super::PhysFalling(DeltaTime, Iterations);
	if (const APhysicsVolume* const Here = HasValidData() && IsFalling() ? GetPhysicsVolume() : nullptr)
	{
		Velocity = Velocity.GetClampedToMaxSize(FMath::Abs(Here->TerminalVelocity));
	}
}

void UArenaCharacterMovement::ProcessLanded(const FHitResult& Hit, float remainingTime, int32 Iterations)
{
	const AArenaPhysicsVolume* V = Cast<AArenaPhysicsVolume>(GetPhysicsVolume());
	if (V && V->bBounceVelocity && !V->ZoneVelocity.IsNearlyZero() && CharacterOwner && CharacterOwner->GetLocalRole() != ROLE_SimulatedProxy)
	{
		// UE2 processLanded: no landing in a bounce zone, the pawn keeps falling with ZoneVelocity added (its speed
		// into the floor is dropped so it leaves the surface)
		Velocity = FVector::VectorPlaneProject(Velocity, Hit.ImpactNormal) + V->ZoneVelocity;
		return;
	}
	LandingVelocity = Velocity;
	Super::ProcessLanded(Hit, remainingTime, Iterations);
	LandingVelocity = FVector::ZeroVector;
}

void UArenaCharacterMovement::JumpOff(AActor* MovementBaseActor)
{
	AArenaCharacter* const Its = Cast<AArenaCharacter>(CharacterOwner);
	AArenaCharacter* const Under = Cast<AArenaCharacter>(MovementBaseActor);
	if (!Its || !Under || bPerformingJumpOff)
	{
		Super::JumpOff(MovementBaseActor);
		return;
	}
	bPerformingJumpOff = true;
	constexpr double Unit = ArenaUE2World::Scale;
	if (GetWorld()->GetAuthGameMode<AArenaGameMode>() && !ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		FArenaHitInfo Info;
		Info.WeaponName = TEXT("Crushed");
		Info.HitLocation = Its->GetPlace();
		Info.Momentum = LandingVelocity * (0.5 / 100.0);
		const double Damage = (1.0 - LandingVelocity.Z / Unit / 400.0) * Its->GetUE2Mass() / FMath::Max(1.f, Under->GetUE2Mass());
		ArenaDamage::ApplyDamage(Under, float(FMath::TruncToInt32(Damage)), Its->GetController(), Its, Info);
	}
	Velocity += FMath::VRand() * (100.0 * Unit + Its->GetHalfWidth());
	Velocity.Z = 200.0 * Unit + Its->GetHalfHeight();
	SetMovementMode(MOVE_Falling);
	bPerformingJumpOff = false;
}

bool UArenaCharacterMovement::HasBoxCollision() const
{
	return UpdatedPrimitive && UpdatedPrimitive->GetCollisionShape().IsBox();
}

bool UArenaCharacterMovement::IsWithinEdgeTolerance(const FVector& CapsuleLocation, const FVector& TestImpactPoint, const float CapsuleRadius) const
{
	if (!HasBoxCollision())
	{
		return Super::IsWithinEdgeTolerance(CapsuleLocation, TestImpactPoint, CapsuleRadius);
	}
	// the box's bottom face: a square of half size R (the box does not turn), less the engine's edge margin
	const FVector D = ProjectToGravityFloor(TestImpactPoint - CapsuleLocation);
	const double Reduced = FMath::Max(double(SWEEP_EDGE_REJECT_DISTANCE + UE_KINDA_SMALL_NUMBER), double(CapsuleRadius - SWEEP_EDGE_REJECT_DISTANCE));
	return FMath::Abs(D.X) < Reduced && FMath::Abs(D.Y) < Reduced;
}

bool UArenaCharacterMovement::IsValidLandingSpot(const FVector& CapsuleLocation, const FHitResult& Hit) const
{
	// UE2 physFalling: it lands on whatever its box meets that is level enough. On a slope that is the box's very edge, which the
	// engine leaves out: our pawn went on falling down the slope.
	if (HasBoxCollision() && Hit.IsValidBlockingHit() && IsWalkable(Hit))
	{
		FFindFloorResult Floor;
		FindFloor(CapsuleLocation, Floor, false);
		return Floor.IsWalkableFloor();
	}
	return Super::IsValidLandingSpot(CapsuleLocation, Hit);
}

bool UArenaCharacterMovement::FloorSweepTest(FHitResult& OutHit, const FVector& Start, const FVector& End, ECollisionChannel TraceChannel, const FCollisionShape& CollisionShape,
	const FCollisionQueryParams& Params, const FCollisionResponseParams& ResponseParam) const
{
	if (!HasBoxCollision() || !CollisionShape.IsCapsule())
	{
		return Super::FloorSweepTest(OutHit, Start, End, TraceChannel, CollisionShape, Params, ResponseParam);
	}
	// the engine's (shrunk) capsule as the box it stands for: half size (radius, radius, half height), axis-aligned.
	// A walkable contact of the box is the floor (also under a corner that the capsule's flat base does not reach);
	// otherwise (the box catches a step's edge, whose contact normal is not walkable) the engine's own floor sweep
	// decides, as before: with the box alone the pawn slid down stairs it pressed against.
	const FCollisionShape Box = FCollisionShape::MakeBox(FVector(CollisionShape.GetCapsuleRadius(), CollisionShape.GetCapsuleRadius(), CollisionShape.GetCapsuleHalfHeight()));
	FHitResult BoxHit(1.f);
	const bool bBoxHit = GetWorld()->SweepSingleByChannel(BoxHit, Start, End, FQuat::Identity, TraceChannel, Box, Params, ResponseParam);
	FHitResult Ground(1.f);
	const bool bGround = MeetsExactly(Ground, Start, End, CollisionShape.GetCapsuleRadius(), CollisionShape.GetCapsuleHalfHeight());
	if (bGround && (!bBoxHit || Ground.Time <= BoxHit.Time))
	{
		OutHit = Ground;
		return true;
	}
	if (bBoxHit && !BoxHit.bStartPenetrating && IsWalkable(BoxHit))
	{
		OutHit = BoxHit;
		return true;
	}
	if (Super::FloorSweepTest(OutHit, Start, End, TraceChannel, CollisionShape, Params, ResponseParam))
	{
		if (bGround && (Ground.Time < OutHit.Time || (OutHit.bStartPenetrating && IsWalkable(Ground))))
		{
			OutHit = Ground;
		}
		return true;
	}
	if (bGround && IsWalkable(Ground))
	{
		OutHit = Ground;
		return true;
	}
	OutHit = BoxHit;
	return bBoxHit;
}

float UArenaCharacterMovement::GetMaxSpeed() const
{
	switch (MovementMode)
	{
	case MOVE_Walking:
	case MOVE_NavWalking:
		if (IsCrouching())
		{
			return MaxWalkSpeed * ArenaTuning::CrouchedPct;
		}
		return bUE2Walking ? MaxWalkSpeed * WalkingPct : MaxWalkSpeed;
	case MOVE_Falling:
		// xPawn AirSpeed == GroundSpeed
		return MaxWalkSpeed;
	default:
		return Super::GetMaxSpeed();
	}
}

void UArenaCharacterMovement::MoveAlongFloor(const FVector& InVelocity, float DeltaSeconds, FStepDownResult* OutStepDownResult)
{
	Super::MoveAlongFloor(InVelocity, DeltaSeconds, OutStepDownResult);
	if (!HasBoxCollision() || !CharacterOwner || !UpdatedComponent || !IsMovingOnGround())
	{
		return;
	}
	const double Radius = CharacterOwner->GetSimpleCollisionRadius(), HalfHeight = CharacterOwner->GetSimpleCollisionHalfHeight();
	const FVector Start = UpdatedComponent->GetComponentLocation();
	FHitResult Ground(1.f);
	if (!MeetsExactly(Ground, Start, Start - FVector(0.0, 0.0, 4.0 * ArenaUE2World::Scale), Radius, HalfHeight) || Ground.ImpactNormal.Z < 0.08 || IsWalkable(Ground))
	{
		return;
	}
	// (measured: its own foot, 44 below it, goes 2.1 over the steep part, and ends 0.36 over the floor there)
	constexpr double Lift = 4.78 * ArenaUE2World::Scale, Over = 2.07 * ArenaUE2World::Scale, End = 0.36 * ArenaUE2World::Scale;
	MoveUpdatedComponent(FVector(0.0, 0.0, Over - (Lift - NearerToTerrain) - Ground.Time * 4.0 * ArenaUE2World::Scale), UpdatedComponent->GetComponentQuat(), true);
	FHitResult Below(1.f);
	TGuardValue<double> Foot(NearerToTerrain, Lift - End);
	MoveUpdatedComponent(FVector::VectorPlaneProject(FVector(0.0, 0.0, -MaxStepHeight), Ground.ImpactNormal), UpdatedComponent->GetComponentQuat(), true, &Below);
	if (!Below.bBlockingHit || !IsWalkable(Below))
	{
		MoveUpdatedComponent(Start - UpdatedComponent->GetComponentLocation(), UpdatedComponent->GetComponentQuat(), false);
		return;
	}
	bCameDown = true;
	if (OutStepDownResult)
	{
		OutStepDownResult->bComputedFloor = false;
	}
}

void UArenaCharacterMovement::AdjustFloorHeight()
{
	if (!bCameDown)
	{
		Super::AdjustFloorHeight();
	}
	bCameDown = false;
}

bool UArenaCharacterMovement::StepUp(const FVector& GravDir, const FVector& Delta, const FHitResult& InHit, FStepDownResult* OutStepDownResult)
{
	// ("Steps" in Docs/UE2Net.md.) Upright is what leans back by less than 4.6 degrees. Along anything that leans more, and is no floor, a walking pawn slides.
	// The surface's own normal: a capsule against a step's edge gets a slanted Normal where UE2's cylinder got a level one.
	constexpr float Upright = 0.08f;
	const float SurfaceZ = FVector::DotProduct(InHit.ImpactNormal, -GravDir);
	if (IsMovingOnGround() && SurfaceZ >= Upright && !IsWalkable(InHit))
	{
		return false;
	}
	// It raises itself by 2 units more than MaxStepHeight, from the 5.85 at which it walks above its floor: a step may be 42 units high, and not 43.
	const float Raise = MaxStepHeight + 2.f * ArenaUE2World::Scale;
	{
		TGuardValue<float> Reach(MaxStepHeight, Raise + 5.85f * ArenaUE2World::Scale);
		if (Super::StepUp(GravDir, Delta, InHit, OutStepDownResult))
		{
			if (OutStepDownResult)
			{
				// (down it goes no further than ever)
				OutStepDownResult->bComputedFloor = false;
			}
			return true;
		}
	}
	if (!IsMovingOnGround() || MaxStepHeight <= 0.f || GravDir.IsZero() || !UpdatedComponent || !CharacterOwner)
	{
		return false;
	}
	// UE2 stepUp steps against every barrier the pawn walks into (UE5 refuses where the step would end on a steep face
	// or in a corner); walkable slopes are the engine's ramp moves, overhangs facing down are left alone
	const float NormalZ = FVector::DotProduct(InHit.Normal, -GravDir);
	if (NormalZ < -0.08f || IsWalkable(InHit))
	{
		return false;
	}
	const FVector OldLocation = UpdatedComponent->GetComponentLocation();
	const FQuat Rot = UpdatedComponent->GetComponentQuat();
	FScopedMovementUpdate ScopedStep(UpdatedComponent, EScopedUpdate::DeferredUpdates);

	// step up - treat as vertical wall
	FHitResult UpHit(1.f);
	MoveUpdatedComponent(-GravDir * Raise, Rot, true, &UpHit);
	if (UpHit.bStartPenetrating || FVector::DotProduct(UpdatedComponent->GetComponentLocation() - OldLocation, -GravDir) < 1.f)
	{
		ScopedStep.RevertMove();
		return false;
	}
	// forward, then (UE2) slide along the barrier as if it were vertical
	FHitResult Hit(1.f);
	MoveUpdatedComponent(Delta, Rot, true, &Hit);
	if (Hit.bStartPenetrating)
	{
		ScopedStep.RevertMove();
		return false;
	}
	if (Hit.IsValidBlockingHit())
	{
		// (the engine's own StepUp says nothing about what it does not try to step onto, e.g. the side of a parked vehicle)
		CharacterOwner->MoveBlockedBy(Hit);
		// UE2: "Hit.Normal.Z = 0; treat barrier as vertical", then slide along it
		const FVector N = (Hit.Normal - (-GravDir) * FVector::DotProduct(Hit.Normal, -GravDir)).GetSafeNormal();
		FVector Slide = (Delta - N * FVector::DotProduct(Delta, N)) * (1.f - Hit.Time);
		if (FVector::DotProduct(Slide, Delta) >= 0.f && !Slide.IsNearlyZero())
		{
			FHitResult SlideHit(1.f);
			MoveUpdatedComponent(Slide, Rot, true, &SlideHit);
			if (SlideHit.IsValidBlockingHit() && !SlideHit.bStartPenetrating)
			{
				TwoWallAdjust(Slide, SlideHit, N);
				MoveUpdatedComponent(Slide, Rot, true, &SlideHit);
			}
		}
	}
	// and down again, along the wall if that leans back a little. If there is no floor by then, it goes on down to one in PhysWalking (downhill beside a
	// wall), or falls from here
	FHitResult DownHit(1.f);
	const FVector Down = GravDir * (Raise + 2.f * MAX_FLOOR_DIST);
	MoveUpdatedComponent(Down, Rot, true, &DownHit);
	if (DownHit.IsValidBlockingHit() && FVector::DotProduct(DownHit.Normal, -GravDir) < Upright)
	{
		const FVector Rest = FVector::VectorPlaneProject(Down * (1.f - DownHit.Time), DownHit.Normal);
		MoveUpdatedComponent(Rest, Rot, true, &DownHit);
	}
	if (DownHit.bStartPenetrating || (DownHit.bBlockingHit && FVector::DotProduct(DownHit.Normal, -GravDir) < Upright))
	{
		// it is still caught beside something upright (a round trunk that it leans on with a corner)
		ScopedStep.RevertMove();
		return false;
	}
	const bool bTooSteep = DownHit.IsValidBlockingHit() && !IsWalkable(DownHit);
	const FVector Went = UpdatedComponent->GetComponentLocation() - OldLocation;
	if (FVector::DotProduct(Went, -GravDir) < MAX_FLOOR_DIST)
	{
		// No higher than before, so it was no step: it slides along the barrier on its floor, unless it has got as far like this (over a ledge that is lower
		// than that, or along a wall). It hasn't where something else is in the way up there (under DM-Rankin's leaning planks).
		const FVector Side = ProjectToGravityFloor(InHit.Normal).GetSafeNormal();
		const FVector Slide = ProjectToGravityFloor(Delta - Side * FVector::DotProduct(Delta, Side));
		if (bTooSteep || ProjectToGravityFloor(Went).SizeSquared() < 0.96 * Slide.SizeSquared())
		{
			ScopedStep.RevertMove();
			return false;
		}
	}
	else if (bTooSteep)
	{
		// (the boards that lean on DM-Rankin's walls) A 3369 server's pawn slips off from where it has met the face, some 20 or 37 UU higher than before.
		SetMovementMode(MOVE_Falling);
	}
	++NumUE2StepUps;
	return true;
}

float UArenaCharacterMovement::GetUE2GroundFriction() const
{
	if (const AArenaPhysicsVolume* V = Cast<AArenaPhysicsVolume>(GetPhysicsVolume()))
	{
		return V->GroundFriction;
	}
	return DefaultGroundFriction;
}

void UArenaCharacterMovement::CalcVelocity(float DeltaTime, float Friction, bool bFluid, float BrakingDeceleration)
{
	if (bUE2Flying && IsFlying() && HasValidData() && DeltaTime >= MIN_TICK_TIME)
	{
		// UE2 calcVelocity as physFlying calls it: half of the volume's FluidFriction (0.3) turns it into its way and holds it back.
		// Measured: a manta is at 400 units/s after 0.53 s (AccelRate 800), a gasbag without thrust loses 0.30 of its speed in a second.
		const float Drag = FMath::Min(DeltaTime * 0.15f, 1.f);
		Velocity -= (Velocity - Acceleration.GetSafeNormal() * Velocity.Size()) * Drag;
		Velocity = (Velocity * (1.f - Drag) + Acceleration * DeltaTime).GetClampedToMaxSize(GetMaxSpeed());
		return;
	}
	const bool bWalkingMode = IsMovingOnGround();
	if (!HasValidData() || HasAnimRootMotion() || DeltaTime < MIN_TICK_TIME || bHasRequestedVelocity || bForceMaxAccel
		|| !(bWalkingMode || IsFalling() || IsSwimming())
		|| (CharacterOwner && CharacterOwner->GetLocalRole() == ROLE_SimulatedProxy))
	{
		// UE2 calcVelocity (also PHYS_Flying) has no analog speed cap: a partial input still reaches the full speed
		if (IsFlying() && !Acceleration.IsZero())
		{
			AnalogInputModifier = 1.f;
		}
		Super::CalcVelocity(DeltaTime, Friction, bFluid, BrakingDeceleration);
		return;
	}

	const bool bZeroAcceleration = Acceleration.IsZero();
	// UE2 APawn::calcVelocity has no analog speed cap (UE5's AnalogInputModifier): a partial input (gamepad stick)
	// accelerates more slowly (Acceleration scales with the input) but reaches the full speed, offline and in net play.
	const float MaxSpeed = GetMaxSpeed();

	if (IsFalling())
	{
		// (Acceleration is AccelRate * AirControl here, GetFallingLateralAcceleration. It goes with the gravity: NewFallVelocity follows right after this)
		FallPush = Acceleration;
		return;
	}

	// UE2 APawn::calcVelocity (walking: bBrake; swimming: bFluid with half the volume's FluidFriction, which physSwimming
	// passes for both the turn and the fluid drag; the full value turned the pawn twice as fast as a 3369 server's).
	if (IsSwimming())
	{
		Friction = GetPhysicsVolume() ? 0.5f * GetPhysicsVolume()->FluidFriction : Friction;
	}
	else
	{
		Friction = GetUE2GroundFriction();
	}
	Friction = FMath::Max(0.f, Friction);

	if (bZeroAcceleration)
	{
		if (!bFluid && bUE2ServerBraking && bWalkingMode)
		{
			// UE2 APawn::calcVelocity, braking (read from the 3369 server binary): 0.03 s steps of
			// V -= 2 * V * step * Friction, and the velocity is the time average of the steps' velocities (only those
			// still pointing the old way); zero below 10 UU/s
			const FVector Old = Velocity;
			FVector Average = FVector::ZeroVector;
			float Remaining = DeltaTime;
			while (Remaining > 0.03f)
			{
				Velocity -= Velocity * (0.06f * Friction);
				if ((Velocity | Old) > 0.f)
				{
					Average += Velocity * (0.03f / DeltaTime);
				}
				Remaining -= 0.03f;
			}
			Velocity -= (Velocity + Velocity) * Friction * Remaining;
			if ((Velocity | Old) > 0.f)
			{
				Average += Velocity * (Remaining / DeltaTime);
			}
			Velocity = Average;
			if ((Velocity | Old) < 0.f || Velocity.SizeSquared() < FMath::Square(20.f))
			{
				Velocity = FVector::ZeroVector;
			}
		}
		else if (!bFluid)
		{
			const FVector OldVelocity = Velocity;
			Velocity -= (2.f * Velocity) * FMath::Min(DeltaTime * Friction, 0.5f);
			if ((OldVelocity | Velocity) <= 0.f || Velocity.SizeSquared() < UE_KINDA_SMALL_NUMBER)
			{
				Velocity = FVector::ZeroVector;
			}
		}
	}
	else
	{
		const float VelSize = Velocity.Size();
		if (VelSize > 0.f)
		{
			const FVector AccelDir = Acceleration.GetSafeNormal();
			Velocity -= (Velocity - AccelDir * VelSize) * FMath::Min(DeltaTime * Friction, 1.f);
		}
	}

	if (bFluid)
	{
		Velocity *= 1.f - FMath::Min(Friction * DeltaTime, 1.f);
	}
	Velocity += Acceleration * DeltaTime;
	Velocity = Velocity.GetClampedToMaxSize(MaxSpeed);

	// UE2 physSwimming (read from the 3369 Engine.dll): a player's pawn (any pawn in a current over 300 UU/s) moves by
	// (Velocity + ZoneVelocity * 25 * dt) * dt and Velocity becomes that move, so the current builds up in Velocity
	// until fluid friction holds it (DM-Konosus-2k4's 35 UU/s water: a correction every move while swimming). The
	// engine's PhysSwimming moves by Velocity * dt and also sets Velocity from the move, so the current goes in here.
	const AArenaPhysicsVolume* Vol = bFluid ? Cast<AArenaPhysicsVolume>(GetPhysicsVolume()) : nullptr;
	if (Vol && Vol->bWaterVolume && !Vol->ZoneVelocity.IsNearlyZero()
		&& (CharacterOwner->IsPlayerControlled() || Vol->ZoneVelocity.SizeSquared() > FMath::Square(300.f * ArenaUE2World::Scale)))
	{
		Velocity += Vol->ZoneVelocity * (25.f * DeltaTime);
	}
}

bool UArenaCharacterMovement::CanCrouchInCurrentState() const
{
	if (!Super::CanCrouchInCurrentState())
	{
		return false;
	}
	// UE2 PlayerWalking.ProcessMove only changes crouching when not falling (a crouched pawn stays crouched in the air).
	return !IsFalling() || IsCrouching();
}

bool UArenaCharacterMovement::CanWalkOffLedges() const
{
	if (bUE2Walking || bStopAtLedges)
	{
		return false;
	}
	return Super::CanWalkOffLedges();
}

void UArenaCharacterMovement::PhysicsVolumeChanged(APhysicsVolume* NewVolume)
{
	if (const AArenaCharacter* const Pawn = Cast<AArenaCharacter>(CharacterOwner); Pawn && Pawn->IsRemote())
	{
		return; // (whether it swims comes from elsewhere: FUE2NetSimulatedPawn)
	}
	if (!HasValidData() || (NewVolume && NewVolume->bWaterVolume) || !IsSwimming())
	{
		Super::PhysicsVolumeChanged(NewVolume);
		return;
	}
	// Left the water (UE2 PlayerController.PlayerSwimming.NotifyPhysicsVolumeChange): falling; swimming forwards and
	// up (or looking up) against a low ledge jumps out with max(JumpZ, 420) + 2 * CollisionRadius.
	SetMovementMode(MOVE_Falling);
	const AController* C = CharacterOwner->GetController();
	const FRotator ViewRot = C ? C->GetControlRotation() : UpdatedComponent->GetComponentRotation();
	const FVector X = ViewRot.Vector();
	const bool bUpAndOut = (X | Acceleration) > 0.f && (Acceleration.Z > 0.f || FRotator::NormalizeAxis(ViewRot.Pitch) > JumpOutOfWaterPitch);
	FVector WallNormal(0.f);
	if (Velocity.Z > 0.f && bUpAndOut && CheckWaterJump(X, WallNormal))
	{
		const float Radius = CharacterOwner->GetCapsuleComponent()->GetScaledCapsuleRadius();
		Velocity.Z = FMath::Max(JumpZVelocity, 840.f) + 2.f * Radius;
		LastWaterJumpVz = Velocity.Z;
		++WaterJumps;
	}
}


FVector UArenaCharacterMovement::GetAirControl(float DeltaTime, float TickAirControl, const FVector& FallAcceleration)
{
	// UE2 APawn::physFalling: TestWalk = (AirControl * AccelRate * AccelDir + Velocity) * dt (horizontal); when that
	// move would hit a walkable floor (normal Z >= MINFLOORZ), air control is cut to 0.05 so it can't climb slopes.
	// When it would hit a wall, there is no air control at all for the step: a UT2004 server's pawn that jumps or
	// dodges while pressing into a wall keeps its horizontal velocity exactly (measured with -UE2NetPlayProbe against
	// a 3369 server: no drift towards the wall, no air control along it).
	if (TickAirControl > 0.05f && UpdatedComponent && CharacterOwner)
	{
		FVector TestWalk = (TickAirControl * GetMaxAcceleration() * FallAcceleration.GetSafeNormal() + Velocity) * DeltaTime;
		TestWalk.Z = 0.f;
		if (!TestWalk.IsNearlyZero())
		{
			FHitResult Hit;
			FCollisionQueryParams Params(SCENE_QUERY_STAT(ArenaAirControlSlope), false, CharacterOwner);
			FCollisionResponseParams ResponseParam;
			InitCollisionParams(Params, ResponseParam);
			const FVector Start = UpdatedComponent->GetComponentLocation();
			// the pawn's own collision shape (net play: the UE2 box, Net/UE2NetPlay.h UUE2NetBoxCollision)
			const FCollisionShape Shape = UpdatedPrimitive ? UpdatedPrimitive->GetCollisionShape() : GetPawnCapsuleCollisionShape(SHRINK_None);
			bool bMeets = GetWorld()->SweepSingleByChannel(Hit, Start, Start + TestWalk, UpdatedComponent->GetComponentQuat(), UpdatedComponent->GetCollisionObjectType(),
				Shape, Params, ResponseParam) && !Hit.bStartPenetrating;
			if (FHitResult Ground(1.f); MeetsExactly(Ground, Start, Start + TestWalk, CharacterOwner->GetSimpleCollisionRadius(), CharacterOwner->GetSimpleCollisionHalfHeight()) && (!bMeets || Ground.Time < Hit.Time))
			{
				Hit = Ground;
				bMeets = true;
			}
			if (bMeets)
			{
				TickAirControl = Hit.ImpactNormal.Z >= GetWalkableFloorZ() ? 0.05f : 0.f;
			}
		}
	}
	LastTickAirControl = TickAirControl;
	return TickAirControl * FallAcceleration;
}

void UArenaCharacterMovement::HandleImpact(const FHitResult& Hit, float TimeSlice, const FVector& MoveDelta)
{
	Super::HandleImpact(Hit, TimeSlice, MoveDelta);
	if (AArenaBreakable* const Thing = AArenaBreakable::Of(Hit.GetActor()); Thing && CharacterOwner && CharacterOwner->HasAuthority())
	{
		Thing->Bump(*CharacterOwner, Velocity);
	}
#if !UE_BUILD_SHIPPING
	static const bool bLog = FParse::Param(FCommandLine::Get(), TEXT("UE2LogImpacts"));
	if (bLog && IsFalling() && Velocity.Size() > 1500.f && CharacterOwner)
	{
		const UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(Hit.GetComponent());
		UE_LOG(LogOpenUT2k4, Log, TEXT("UE2Report: %s hit %s/%s (%s) at %s normal %s, speed %.0f"), *CharacterOwner->GetName(), *GetNameSafe(Hit.GetActor()),
			*GetNameSafe(Hit.GetComponent()), SMC ? *GetNameSafe(SMC->GetStaticMesh()) : TEXT("-"), *Hit.ImpactPoint.ToCompactString(),
			*Hit.ImpactNormal.ToCompactString(), Velocity.Size());
	}
#endif
}
