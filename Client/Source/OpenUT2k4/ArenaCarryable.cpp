#include "ArenaCarryable.h"
#include "OpenUT2k4.h"
#include "ArenaAssets.h"
#include "ArenaCharacter.h"
#include "ArenaGameState.h"
#include "ArenaTypes.h"
#include "ArenaWorldZones.h"
#include "ArenaDamage.h"
#include "ArenaHitBoxes.h"
#include "ArenaMover.h"
#include "ArenaUE2World.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Controller.h"
#include "GameFramework/WorldSettings.h"

AArenaCarryable::AArenaCarryable()
{
	PrimaryActorTick.bCanEverTick = true;

	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Movable);
	RootComponent = Root;

	Model = CreateDefaultSubobject<USceneComponent>(TEXT("Model"));
	Model->SetupAttachment(Root);

	Target = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Target"));
	Target->SetupAttachment(Root);
	Target->SetUsingAbsoluteLocation(true);
	Target->SetUsingAbsoluteRotation(true);
	Target->SetUsingAbsoluteScale(true);
	Target->SetHiddenInGame(true);
	Target->SetCastShadow(false);
	Target->SetCanEverAffectNavigation(false);
	Target->SetGenerateOverlapEvents(false);
	Target->SetCollisionObjectType(ECC_WorldDynamic);
	Target->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Target->SetCollisionResponseToAllChannels(ECR_Ignore);
	Target->SetCollisionResponseToChannel(ECC_Weapon, ECR_Block);
	Target->SetCollisionResponseToChannel(ECC_Projectile, ECR_Block);
	Target->ComponentTags.Add(ARENA_SHOT_BLOCKER_TAG);

	Light = CreateDefaultSubobject<UPointLightComponent>(TEXT("Light"));
	Light->SetupAttachment(Model);
	Light->SetMobility(EComponentMobility::Movable);
	Light->IntensityUnits = ELightUnits::Unitless;
	Light->Intensity = 6000.f;
	Light->AttenuationRadius = 450.f;
	Light->CastShadows = false;
}

void AArenaCarryable::BeginPlay()
{
	Super::BeginPlay();
	HomeLocation = GetActorLocation();
	Model->SetRelativeLocation(FVector(0.f, 0.f, RestHeight));
	Target->SetStaticMesh(ArenaAssets::Cylinder());
	Target->SetWorldScale3D(FVector(Radius / 50.f, Radius / 50.f, HalfHeight / 50.f));
	BuildModel();
	bModelBuilt = true;
	Turn = Model->GetComponentRotation();
	ShowTarget();
}

void AArenaCarryable::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ReleaseFromCarrier();
	Super::EndPlay(EndPlayReason);
}

void AArenaCarryable::SetTeam(int32 InTeam)
{
	Team = (InTeam == 0 || InTeam == 1) ? InTeam : -1;
	if (bModelBuilt)
	{
		BuildModel();
	}
}

void AArenaCarryable::SetHomeLocation(const FVector& FloorLocation)
{
	HomeLocation = FloorLocation;
	SetActorLocation(FloorLocation);
	if (CarryState == EArenaCarryState::Home)
	{
		PlaceModel(HomeLocation + FVector(0.f, 0.f, GetHomeHeight()), GetActorRotation().Yaw);
	}
}

// ---------------------------------------------------------------------------------------------
// Model
// ---------------------------------------------------------------------------------------------

UStaticMeshComponent* AArenaCarryable::AddModelPart(UStaticMesh* Mesh, const FVector& Location, const FVector& SizeCm, UMaterialInterface* Material, bool bShadow)
{
	if (!Mesh)
	{
		return nullptr;
	}
	UStaticMeshComponent* Part = NewObject<UStaticMeshComponent>(this);
	Part->SetMobility(EComponentMobility::Movable);
	Part->SetStaticMesh(Mesh);
	Part->SetupAttachment(Model);
	Part->SetRelativeTransform(FTransform(FRotator::ZeroRotator, Location, SizeCm / 100.f));
	Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Part->SetCollisionResponseToAllChannels(ECR_Ignore);
	Part->SetGenerateOverlapEvents(false);
	Part->SetCanEverAffectNavigation(false);
	Part->SetCastShadow(bShadow);
	if (Material)
	{
		Part->SetMaterial(0, Material);
	}
	Part->RegisterComponent();
	ModelParts.Add(Part);
	return Part;
}

void AArenaCarryable::BuildModel()
{
	for (UStaticMeshComponent* Part : ModelParts)
	{
		if (Part)
		{
			Part->DestroyComponent();
		}
	}
	ModelParts.Reset();

	const FLinearColor Col = ArenaTeam::Color(Team);
	AddModelPart(ArenaAssets::Sphere(), FVector::ZeroVector, FVector(36.f), ArenaAssets::MakeSurface(this, Col, 0.3f, 0.6f, Col * 0.4f), true);
	AddModelPart(ArenaAssets::Sphere(), FVector::ZeroVector, FVector(46.f), ArenaAssets::MakeGlow(this, Col, 3.f, 0.35f), false);
	Light->SetLightColor(Col);
}

FString AArenaCarryable::GetCarrierHudText() const
{
	return FString::Printf(TEXT("YOU HAVE THE %s"), *DisplayName.ToUpper());
}

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------

bool AArenaCarryable::IsMatchPlaying() const
{
	const UWorld* World = GetWorld();
	const AArenaGameState* GS = World ? World->GetGameState<AArenaGameState>() : nullptr;
	return GS && GS->IsPlaying();
}

FVector AArenaCarryable::GetObjectLocation() const
{
	if (CarryState == EArenaCarryState::Carried && IsValid(Carrier))
	{
		return Carrier->GetActorLocation();
	}
	return Model ? Model->GetComponentLocation() : GetActorLocation();
}

float AArenaCarryable::GetTimeLoose() const
{
	return (CarryState == EArenaCarryState::Dropped || CarryState == EArenaCarryState::InFlight) && GetWorld() ? GetWorld()->GetTimeSeconds() - DroppedTime : 0.f;
}

void AArenaCarryable::PlaceModel(const FVector& WorldLocation, float Yaw)
{
	Model->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
	Model->AttachToComponent(RootComponent, FAttachmentTransformRules::KeepWorldTransform);
	Turn = FRotator(0.f, Yaw, 0.f);
	Model->SetWorldLocationAndRotation(WorldLocation, Turn);
	Model->SetWorldScale3D(FVector::OneVector);
	Touching.Reset();
	ShowTarget();
}

void AArenaCarryable::ShowTarget()
{
	const bool bThere = CarryState != EArenaCarryState::Carried && !bDisabled && !bNetDriven;
	Target->SetCollisionEnabled(bThere ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
	Target->SetWorldLocation(Model->GetComponentLocation());
}

void AArenaCarryable::ReleaseFromCarrier()
{
	if (Carrier)
	{
		if (Carrier->CarriedObject == this)
		{
			Carrier->CarriedObject = nullptr;
		}
		LastCarrier = Carrier;
		Carrier = nullptr;
	}
}

// ---------------------------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------------------------

bool AArenaCarryable::PickUp(AArenaCharacter* Character)
{
	if (!Character || !HasAuthority() || Character->CarriedObject || CarryState == EArenaCarryState::Carried)
	{
		return false;
	}
	Carrier = Character;
	LastHolder = Character->GetController();
	bTakenFromHome = CarryState == EArenaCarryState::Home;
	Character->CarriedObject = this;
	CarryState = EArenaCarryState::Carried;
	FlightVelocity = FlightAcceleration = FVector::ZeroVector;
	bGlides = false;
	Touching.Reset();
	ShowTarget();

	USceneComponent* AttachParent = Character->BodyRoot ? Character->BodyRoot.Get() : Character->GetRootComponent();
	Model->AttachToComponent(AttachParent, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
	Model->SetRelativeLocationAndRotation(CarryOffset, CarryRotation);
	Model->SetRelativeScale3D(FVector(CarryScale));

	OnPickedUp(Character);
	return true;
}

void AArenaCarryable::Drop(AController* By)
{
	if (CarryState != EArenaCarryState::Carried)
	{
		return;
	}
	if (bNetDriven)
	{
		// a UT2004 server's object whose carrier went away here first (its pawn closed): rest where it is until the
		// server's next word, no rules
		const FVector At = Model->GetComponentLocation();
		ReleaseFromCarrier();
		CarryState = EArenaCarryState::Dropped;
		DroppedTime = GetWorld()->GetTimeSeconds();
		PlaceModel(At, Model->GetComponentRotation().Yaw);
		return;
	}
	AArenaCharacter* OldCarrier = Carrier;
	AController* CarrierController = IsValid(OldCarrier) ? OldCarrier->GetController() : nullptr;
	const FVector From = IsValid(OldCarrier) ? OldCarrier->GetPlace() : Model->GetComponentLocation();
	const float Yaw = IsValid(OldCarrier) ? OldCarrier->GetActorRotation().Yaw : 0.f;
	// (Pawn.Died and GameInfo.DiscardInventory: 0.5 * Velocity; whoever leaves the game: 0)
	const FVector Velocity = IsValid(OldCarrier) && !OldCarrier->IsActorBeingDestroyed() ? OldCarrier->GetVelocity() * 0.5 : FVector::ZeroVector;
	ReleaseFromCarrier();

	CarryState = EArenaCarryState::InFlight;
	DroppedTime = GetWorld()->GetTimeSeconds();
	NoRepickUntil = 0.f;
	PlaceModel(From, Yaw);
	FlightVelocity = Velocity;
	FlightAcceleration = FVector::ZeroVector;
	bGlides = false;
	if (OldCarrier)
	{
		Touching.Add(OldCarrier);
	}
	OnDropped(By ? By : CarrierController);
}

void AArenaCarryable::Throw(const FVector& Start, const FVector& Velocity, AController* By)
{
	if (!HasAuthority())
	{
		return;
	}
	const bool bWasCarried = CarryState == EArenaCarryState::Carried;
	ReleaseFromCarrier();
	CarryState = EArenaCarryState::InFlight;
	bDisabled = false;
	PlaceModel(Start, Velocity.Rotation().Yaw);
	FlightVelocity = Velocity;
	FlightAcceleration = FVector::ZeroVector;
	bGlides = false;
	DroppedTime = GetWorld()->GetTimeSeconds();
	NoRepickUntil = DroppedTime + RepickDelay;
	if (bWasCarried)
	{
		OnDropped(By);
	}
}

void AArenaCarryable::ReturnHome(AController* By)
{
	if (CarryState == EArenaCarryState::Home)
	{
		return;
	}
	SendHome();
	OnReturned(By);
}

void AArenaCarryable::SendHome(bool bDisable)
{
	ReleaseFromCarrier();
	CarryState = EArenaCarryState::Home;
	bDisabled = bDisable;
	Model->SetVisibility(!bDisable, true);
	FlightVelocity = FlightAcceleration = FVector::ZeroVector;
	bGlides = false;
	Spin = FRotator::ZeroRotator;
	NoRepickUntil = 0.f;
	PlaceModel(HomeLocation + FVector(0.f, 0.f, GetHomeHeight()), GetActorRotation().Yaw);
}

void AArenaCarryable::SetNetState(EArenaCarryState NewState, AArenaCharacter* NewCarrier, const FVector& Location, const FVector& Velocity, bool bFalls)
{
	bNetDriven = true;
	if (NewState == EArenaCarryState::Carried && IsValid(NewCarrier))
	{
		if (Carrier == NewCarrier && CarryState == EArenaCarryState::Carried)
		{
			return;
		}
		ReleaseFromCarrier();
		Carrier = NewCarrier;
		if (!NewCarrier->CarriedObject)
		{
			NewCarrier->CarriedObject = this;
		}
		CarryState = EArenaCarryState::Carried;
		FlightVelocity = FVector::ZeroVector;
		USceneComponent* AttachParent = NewCarrier->BodyRoot ? NewCarrier->BodyRoot.Get() : NewCarrier->GetRootComponent();
		Model->AttachToComponent(AttachParent, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
		Model->SetRelativeLocationAndRotation(CarryOffset, CarryRotation);
		Model->SetRelativeScale3D(FVector(CarryScale));
	}
	else
	{
		const bool bWasCarried = CarryState == EArenaCarryState::Carried;
		ReleaseFromCarrier();
		switch (NewState)
		{
		case EArenaCarryState::InFlight:
			if (bWasCarried || CarryState != EArenaCarryState::InFlight)
			{
				PlaceModel(Location, Velocity.Rotation().Yaw);
				DroppedTime = GetWorld()->GetTimeSeconds();
			}
			else
			{
				Model->SetWorldLocation(Location);
			}
			CarryState = EArenaCarryState::InFlight;
			FlightVelocity = Velocity;
			bGlides = !bFalls;
			break;
		case EArenaCarryState::Dropped:
			if (bWasCarried || CarryState == EArenaCarryState::Home)
			{
				DroppedTime = GetWorld()->GetTimeSeconds();
				PlaceModel(Location, Model->GetComponentRotation().Yaw);
			}
			CarryState = EArenaCarryState::Dropped;
			FlightVelocity = FVector::ZeroVector;
			bGlides = false;
			Model->SetWorldLocation(Location);
			break;
		default:
			CarryState = EArenaCarryState::Home;
			FlightVelocity = FVector::ZeroVector;
			PlaceModel(HomeLocation + FVector(0.f, 0.f, GetHomeHeight()), GetActorRotation().Yaw);
			break;
		}
	}
	ShowTarget();
	OnNetStateChanged();
}

// ---------------------------------------------------------------------------------------------
// Touch
// ---------------------------------------------------------------------------------------------

bool AArenaCarryable::CanBePickedUpBy(AArenaCharacter* Character) const
{
	if (!Character || !Character->IsAlive() || Character->CarriedObject || bDisabled || !IsMatchPlaying())
	{
		return false;
	}
	if (Character == LastCarrier.Get() && GetWorld()->GetTimeSeconds() < NoRepickUntil)
	{
		return false;
	}
	return true;
}

void AArenaCarryable::OnTouched(AArenaCharacter* Character)
{
	if (CanBePickedUpBy(Character))
	{
		PickUp(Character);
	}
}

void AArenaCarryable::TryTouch(AArenaCharacter* Character)
{
	if (!Character || !Character->IsAlive() || !HasAuthority() || bNetDriven || CarryState == EArenaCarryState::Carried)
	{
		return;
	}
	OnTouched(Character);
}

bool AArenaCarryable::Touches(const AArenaCharacter& Character, const FVector& From, const FVector& To) const
{
	// upright cylinders: when its middle is within the other's cylinder made wider and higher by its own
	const FVector Place = Character.GetPlace(), A = From - Place, Way = To - From;
	const double Reach = Radius + Character.GetHalfWidth(), Rise = HalfHeight + Character.GetHalfHeight();
	double Begin = 0.0, End = 1.0;
	if (FMath::Abs(Way.Z) < UE_KINDA_SMALL_NUMBER)
	{
		if (FMath::Abs(A.Z) >= Rise)
		{
			return false;
		}
	}
	else
	{
		const double T1 = (-Rise - A.Z) / Way.Z, T2 = (Rise - A.Z) / Way.Z;
		Begin = FMath::Max(Begin, FMath::Min(T1, T2));
		End = FMath::Min(End, FMath::Max(T1, T2));
	}
	if (Begin > End)
	{
		return false;
	}
	const FVector2D Flat(A.X, A.Y), Go(Way.X, Way.Y);
	const double Nearest = Go.SizeSquared() > UE_KINDA_SMALL_NUMBER ? FMath::Clamp(-(Flat | Go) / Go.SizeSquared(), Begin, End) : Begin;
	return (Flat + Go * Nearest).SizeSquared() < FMath::Square(Reach);
}

void AArenaCarryable::CheckTouches(const FVector& From, const FVector& To)
{
	if (bDisabled || bNetDriven || !HasAuthority() || !IsMatchPlaying())
	{
		return;
	}
	TArray<AArenaCharacter*, TInlineAllocator<8>> New;
	for (TActorIterator<AArenaCharacter> It(GetWorld()); It; ++It)
	{
		AArenaCharacter* const Its = *It;
		// (who sits in a vehicle is no body that anything touches)
		if (!Its->IsAlive() || !Its->GetController() || !Touches(*Its, From, To))
		{
			Touching.Remove(Its);
			continue;
		}
		const bool bKnown = Touching.Contains(Its);
		if (!Touches(*Its, To, To))
		{
			Touching.Remove(Its); // (gone past)
		}
		else
		{
			Touching.Add(Its);
		}
		if (!bKnown)
		{
			New.Add(Its);
		}
	}
	New.Sort([&From](const AArenaCharacter& A, const AArenaCharacter& B) { return FVector::DistSquared(A.GetPlace(), From) < FVector::DistSquared(B.GetPlace(), From); });
	for (AArenaCharacter* const Its : New)
	{
		if (CarryState == EArenaCarryState::Carried || bDisabled)
		{
			return;
		}
		TryTouch(Its);
	}
}

void AArenaCarryable::TouchAgain(AArenaCharacter& Character)
{
	const FVector Here = Model->GetComponentLocation();
	if (CarryState != EArenaCarryState::Carried && Touches(Character, Here, Here))
	{
		TryTouch(&Character);
	}
}

// ---------------------------------------------------------------------------------------------
// Shots
// ---------------------------------------------------------------------------------------------

void AArenaCarryable::Push(const FVector& Velocity)
{
	// xBombFlag.TakeDamage
	if (Velocity.IsZero() || CarryState == EArenaCarryState::Home || CarryState == EArenaCarryState::Carried || bNetDriven || !HasAuthority())
	{
		return;
	}
	CarryState = EArenaCarryState::InFlight;
	bGlides = false;
	FlightVelocity += Velocity;
}

float AArenaCarryable::GetShare(const FVector& Origin, double Reach) const
{
	if (CarryState == EArenaCarryState::Home || CarryState == EArenaCarryState::Carried || bDisabled || Reach <= 0.0)
	{
		return 0.f;
	}
	const FVector Here = Model->GetComponentLocation();
	const double Far = FVector::Dist(Here, Origin);
	if (Far >= Reach + Radius || !ArenaDamage::IsFree(GetWorld(), Origin, Here, FCollisionQueryParams(SCENE_QUERY_STAT(ArenaCarryableBlast), false, this)))
	{
		return 0.f;
	}
	return float(1.0 - FMath::Max(0.0, (Far - Radius) / Reach));
}

// ---------------------------------------------------------------------------------------------
// Flight
// ---------------------------------------------------------------------------------------------

void AArenaCarryable::RandSpin()
{
	constexpr double Most = 30000.0 * 360.0 / 65536.0;
	Spin = FRotator(FMath::FRandRange(-Most, Most), FMath::FRandRange(-Most, Most), FMath::FRandRange(-Most, Most));
}

void AArenaCarryable::Land()
{
	CarryState = EArenaCarryState::Dropped;
	FlightVelocity = FlightAcceleration = FVector::ZeroVector;
	bGlides = false;
	ShowTarget();
	OnLanded();
	const FVector Here = Model->GetComponentLocation();
	const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(this);
	const AArenaPhysicsVolume* const Volume = Zones && Zones->HasVolumes() ? Zones->GetPhysicsVolumeAt(Here) : nullptr;
	if (!bNetDriven && Volume && Volume->bPainCausing)
	{
		ReturnHome(nullptr);
	}
}

void AArenaCarryable::HitWall(const FVector& Normal)
{
	FlightVelocity = FMath::GetReflectionVector(FlightVelocity, Normal) * Bounciness;
	RandSpin();
	if (FlightVelocity.Size() < 20.0 * ArenaUE2World::Scale && Normal.Z >= 0.7)
	{
		Land();
	}
}

void AArenaCarryable::TickFlight(float DeltaSeconds)
{
	UWorld* const World = GetWorld();
	SteerFlight(DeltaSeconds);
	const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(this);
	const FVector Half(Radius, Radius, HalfHeight);

	// PHYS_Falling does a step of more than 0.05 s in equal parts; PHYS_Projectile doesn't
	const int32 Parts = bGlides ? 1 : FMath::Clamp(FMath::CeilToInt32(DeltaSeconds / 0.05f - 0.001f), 1, 20);
	for (int32 Part = 0; Part < Parts && CarryState == EArenaCarryState::InFlight; ++Part)
	{
		double Left = DeltaSeconds / Parts;
		// A pass that a wall ends within its step: it goes on for what is left of that as it flew, then falls for as long, but gets as far
		// by that as in a whole step (measured)
		double Again = 0.0;
		bool bAsBefore = false;
		for (int32 Hits = 0; Hits < 6 && Left > 1.0e-5 && CarryState == EArenaCarryState::InFlight; ++Hits)
		{
			const FVector From = Model->GetComponentLocation();
			const bool bFlies = bGlides || bAsBefore;
			if (bFlies)
			{
				FlightVelocity += FlightAcceleration * Left;
				const double Most = FlightAcceleration.Size();
				FlightVelocity = Most > 0.0 ? FlightVelocity.GetClampedToMaxSize(Most) : FlightVelocity;
			}
			else
			{
				// what bounces falls at half the gravity, and its own pull counts by half, too; it goes on with what it has after the step
				FlightVelocity = ArenaWorldZones::NewFallVelocity(World, From, FlightVelocity, ArenaTuning::BounceGravityScale, float(Left), EArenaFalls::Bouncing)
					+ FlightAcceleration * (0.5 * Left);
			}
			FVector Go = FlightVelocity;
			if (const AArenaPhysicsVolume* const Volume = Zones && Zones->HasVolumes() ? Zones->GetPhysicsVolumeAt(From) : nullptr; Volume && Volume->bMoveProjectiles)
			{
				Go += Volume->ZoneVelocity;
			}
			const double Time = !bFlies && Again < 0.0 ? DeltaSeconds : Left;
			const FVector To = From + Go * Time;
			FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaCarryableFlight), false, this);
			FHitResult Hit;
			// what moves looks 2 units farther than it goes, and stops that much before what it meets (measured)
			constexpr double Ahead = 2.0 * ArenaUE2World::Scale;
			const FVector Way = (To - From).GetSafeNormal();
			const double Length = FVector::Dist(From, To);
			bool bHit = ArenaDamage::TraceBox(World, From, To + Way * Ahead, Half, Query, Hit, false, UE2Class);
			if (bHit && !Hit.bStartPenetrating)
			{
				const double Free = FMath::Max(double(Hit.Distance) - Ahead, 0.0);
				bHit = Free < Length;
				Hit.Location = From + Way * Free;
				Hit.Time = Length > 0.0 ? float(Free / Length) : 0.f;
			}
			// movers are no part of the level, but in its way like that
			FHitResult Lift;
			if (World->SweepSingleByObjectType(Lift, From, bHit ? FVector(Hit.Location) : To, FQuat::Identity, FCollisionObjectQueryParams(ECC_WorldDynamic), FCollisionShape::MakeBox(Half), Query)
				&& Cast<AArenaMover>(Lift.GetActor()) && !Lift.bStartPenetrating)
			{
				Hit = Lift;
				bHit = true;
			}
			const FVector Now = !bHit ? To : Hit.bStartPenetrating ? From : FVector(Hit.Location);
			Turn += (bFlies ? FRotator::ZeroRotator : Spin) * (bHit ? Time * Hit.Time : Time);
			Turn.Normalize();
			Model->SetWorldLocationAndRotation(Now, bGlides && !FlightAcceleration.IsNearlyZero() ? FlightAcceleration.Rotation() : Turn);
			Target->SetWorldLocation(Now);
			if (!bNetDriven)
			{
				OnFlown(From, Now);
				CheckTouches(From, Now);
			}
			if (CarryState != EArenaCarryState::InFlight)
			{
				return; // (somebody has it, or it scored)
			}
			if (!bHit)
			{
				if (!bAsBefore)
				{
					break;
				}
				bAsBefore = false;
				Left = Again;
				Again = -1.0;
				continue;
			}
			if (Hit.bStartPenetrating)
			{
				// partly inside of something: it gets out, and on as if it weren't there
				Model->AddWorldOffset(Hit.Normal * (Hit.PenetrationDepth + 0.1) + ((FlightVelocity | Hit.Normal) > 0.0 ? FlightVelocity * Left : FVector::ZeroVector));
				if ((FlightVelocity | Hit.Normal) >= 0.0)
				{
					break;
				}
			}
			Left *= 1.0 - (Hit.bStartPenetrating ? 0.0 : double(Hit.Time));
			const bool bWasPass = bGlides;
			UE_LOG(LogOpenUT2k4, VeryVerbose, TEXT("Ball: wall %s, %s of %s"), *Hit.ImpactNormal.ToString(), *Hit.Normal.ToString(), *GetNameSafe(Hit.GetComponent()));
			HitWall(Hit.ImpactNormal);
			bAsBefore = bWasPass && !bGlides;
			Again = bAsBefore ? Left : 0.0;
		}
	}
	if (bNetDriven || CarryState != EArenaCarryState::InFlight)
	{
		return; // (the server says where it is)
	}
	const AWorldSettings* const WS = World->GetWorldSettings();
	const FVector Here = Model->GetComponentLocation();
	const float KillZ = Zones && Zones->HasBspTree() ? Zones->GetKillZAt(Here) : WS ? WS->KillZ : -100000.f;
	if (Here.Z < KillZ)
	{
		ReturnHome(nullptr); // (FellOutOfWorld)
	}
}

void AArenaCarryable::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!HasAuthority())
	{
		return;
	}
	if (bNetDriven)
	{
		// a UT2004 server's object: only its flight is simulated between the server's updates
		if (CarryState == EArenaCarryState::InFlight)
		{
			TickFlight(DeltaSeconds);
		}
		return;
	}
	if (CarryState == EArenaCarryState::Carried)
	{
		if (!IsValid(Carrier) || Carrier->IsDead())
		{
			Drop(nullptr);
		}
		return;
	}
	if (CarryState == EArenaCarryState::InFlight)
	{
		TickFlight(DeltaSeconds);
	}
	else
	{
		const FVector Here = Model->GetComponentLocation();
		CheckTouches(Here, Here);
	}
	if (GetAutoReturnTime() > 0.f && GetTimeLoose() >= GetAutoReturnTime())
	{
		ReturnHome(nullptr);
	}
}
