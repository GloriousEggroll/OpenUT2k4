#include "ArenaWebProjectile.h"
#include "OpenUT2k4.h"
#include "ArenaCharacter.h"
#include "ArenaDamage.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaProjectileLook.h"
#include "ArenaScriptEffects.h"
#include "ArenaSPData.h"
#include "ArenaUE2World.h"
#include "ArenaVehicleGuns.h"
#include "Components/SphereComponent.h"
#include "EngineUtils.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "TimerManager.h"

namespace ArenaWebLocal
{
	const TCHAR* const Knot = TEXT("Onslaught.ONSRVWebProjectile");
	const TCHAR* const Leader = TEXT("Onslaught.ONSRVWebProjectileLeader");

	/** What the class of the one that leads says of all of them (UE2 units). */
	struct FRules
	{
		double Length = 50.0, Stiffness = 5.0, StuckStiffness = 50.0, Damping = 6.0, MostForce = 4500.0, MostLength = 1250.0, SlowsNeighbour = 2.0, Slows = 0.0;
		TArray<FVector2D> Gravity;
		bool bSucks = false;
		TArray<FString> SuckedTo;
		double SuckRange = 275.0, SuckForce = 6500.0, SuckSlows = 0.9;
		FVector SuckAt = FVector::ZeroVector;
		float Delay = 3.f, Extra = 1.5f;
		FString ExtraFor;
		bool bRead = false;
	};

	const FRules& GetRules()
	{
		static FRules R;
		if (!R.bRead && !ArenaSP::GetStockValue(Leader, TEXT("SpringLength")).IsEmpty())
		{
			R.bRead = true;
			const auto Read = [](const TCHAR* Name, double& Out, const TCHAR* Class = Leader)
			{
				const FString Text = ArenaSP::GetStockValue(Class, Name);
				Out = Text.IsEmpty() ? 0.0 : FCString::Atod(*Text);
			};
			Read(TEXT("SpringLength"), R.Length);
			Read(TEXT("SpringStiffness"), R.Stiffness);
			Read(TEXT("StuckSpringStiffness"), R.StuckStiffness);
			Read(TEXT("SpringDamping"), R.Damping);
			Read(TEXT("SpringMaxForce"), R.MostForce);
			Read(TEXT("SpringExplodeLength"), R.MostLength);
			Read(TEXT("ProjVelDamping"), R.Slows);
			Read(TEXT("ProjStuckNeighbourVelDamping"), R.SlowsNeighbour);
			Read(TEXT("SuckTargetRange"), R.SuckRange);
			Read(TEXT("SuckTargetForce"), R.SuckForce);
			Read(TEXT("SuckReduceVelFactor"), R.SuckSlows);
			R.bSucks = ArenaSP::GetStockValue(Leader, TEXT("bEnableSuckTargetForce")).ToBool();
			for (FString Class; !(Class = ArenaSP::GetStockValue(Leader, TEXT("SuckTargetClasses"), R.SuckedTo.Num())).IsEmpty();)
			{
				R.SuckedTo.Add(Class);
			}
			const FString At = ArenaSP::GetStockValue(Leader, TEXT("SuckTargetOffset"));
			R.SuckAt = FVector(FCString::Atod(*ArenaSP::StructField(At, TEXT("X"))), FCString::Atod(*ArenaSP::StructField(At, TEXT("Y"))), FCString::Atod(*ArenaSP::StructField(At, TEXT("Z"))));
			// (ProjGravityScale: not before 4 s, half of it from 5 s on)
			R.Gravity = { FVector2D(0.0, 0.0), FVector2D(4.0, 0.0), FVector2D(5.0, 0.5) };
			double Number = 0.0;
			Read(TEXT("ExplodeDelay"), Number, Knot);
			R.Delay = float(Number);
			Read(TEXT("ExtraDamageMultiplier"), Number, Knot);
			R.Extra = float(Number);
			R.ExtraFor = ArenaSP::GetStockValue(Knot, TEXT("ExtraDamageClass"));
		}
		return R;
	}

	double GetGravityShare(const FRules& R, double Age)
	{
		for (int32 i = 1; i < R.Gravity.Num(); ++i)
		{
			if (Age < R.Gravity[i].X)
			{
				return FMath::GetMappedRangeValueClamped(FVector2D(R.Gravity[i - 1].X, R.Gravity[i].X), FVector2D(R.Gravity[i - 1].Y, R.Gravity[i].Y), Age);
			}
		}
		return R.Gravity.Num() ? R.Gravity.Last().Y : 0.0;
	}
}
using namespace ArenaWebLocal;

void AArenaWebProjectile::Launch(AArenaONS_Vehicle& Vehicle, const FArenaVehicleGun& Gun, AController& By, const FVector& From, const FVector& Way, int32 Count)
{
	FArenaProjectileParams Params;
	if (!ReadClass(Knot, Params))
	{
		return;
	}
	Params.WeaponName = Vehicle.GetVehicleName();
	const AArenaCharacter* const Rider = Vehicle.GetSeatCharacter(Gun.Seat);
	const TSharedPtr<FWeb> All = MakeShared<FWeb>();
	All->Since = Vehicle.GetWorld()->GetTimeSeconds();
	All->Team = Vehicle.GetTeam();
	const FVector Right = (Way ^ FVector::UpVector).GetSafeNormal();
	const double Step = FMath::DegreesToRadians(Gun.Fan);
	for (int32 i = 0; i < Count; ++i)
	{
		const double Angle = -0.5 * Step * (Count - 1) + i * Step;
		const FVector Out = Way * FMath::Cos(Angle) + Right * FMath::Sin(Angle);
		const FTransform Place(Out.Rotation(), From);
		AArenaWebProjectile* const New = Vehicle.GetWorld()->SpawnActorDeferred<AArenaWebProjectile>(StaticClass(), Place, &Vehicle, &Vehicle, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (New)
		{
			New->Web = All;
			New->Number = All->Knots.Add(New);
			Params.UE2Class = i == 0 ? Leader : Knot;
			New->Init(Params, &By, Rider ? Rider->GetDamageScale() : 1.f);
			New->Movement->MaxSpeed = 0.f; // (the springs pull as fast as they do)
			New->FinishSpawning(Place);
			New->SetActorTickEnabled(true);
			if (i == 0)
			{
				New->Movement->Velocity += Vehicle.GetVelocity() * Gun.InheritsVelocity;
			}
		}
	}
}

void AArenaWebProjectile::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!Web.IsValid() || bExploded)
	{
		return;
	}
	if (Number == 0)
	{
		Step(DeltaSeconds);
	}
	if (Look && !bExploded)
	{
		const AArenaWebProjectile* const Next = Web->Knots.IsValidIndex(Number + 1) ? Web->Knots[Number + 1].Get() : nullptr;
		const FVector End = Next ? Next->GetActorLocation() : FVector::ZeroVector;
		Look->SetStrand(Next ? &End : nullptr);
	}
}

void AArenaWebProjectile::Step(float DeltaSeconds)
{
	using ArenaUE2World::Scale;
	const FRules& R = GetRules();
	const int32 Count = Web->Knots.Num();
	TArray<FVector, TInlineAllocator<8>> Forces;
	Forces.SetNumZeroed(Count);
	const auto Get = [this](int32 i) { return Web->Knots.IsValidIndex(i) && Web->Knots[i].IsValid() && !Web->Knots[i]->bExploded ? Web->Knots[i].Get() : nullptr; };
	const double Stiffness = Web->bStuck ? R.StuckStiffness : R.Stiffness;
	for (int32 i = 0; i + 1 < Count; ++i)
	{
		const AArenaWebProjectile* const A = Get(i);
		const AArenaWebProjectile* const B = Get(i + 1);
		if (!A || !B)
		{
			continue;
		}
		const FVector Way = B->GetActorLocation() - A->GetActorLocation();
		const double Length = Way.Size();
		if (Length > R.MostLength * Scale)
		{
			DetonateWeb();
			return;
		}
		const FVector Along = Way.GetSafeNormal();
		const FVector VA = A->bStuck ? FVector::ZeroVector : A->Movement->Velocity, VB = B->bStuck ? FVector::ZeroVector : B->Movement->Velocity;
		const FVector Pull = Along * FMath::Clamp(Stiffness * (Length - R.Length * Scale) + R.Damping * ((VB - VA) | Along), -R.MostForce * Scale, R.MostForce * Scale);
		Forces[i] += Pull - (B->bStuck ? VA * R.SlowsNeighbour : FVector::ZeroVector);
		Forces[i + 1] -= Pull + (A->bStuck ? VB * R.SlowsNeighbour : FVector::ZeroVector);
	}
	const double Falls = GetGravityShare(R, GetWorld()->GetTimeSeconds() - Web->Since) * GetWorld()->GetGravityZ();
	for (int32 i = 0; i < Count; ++i)
	{
		AArenaWebProjectile* const Knots = Get(i);
		if (!Knots || Knots->bStuck)
		{
			continue;
		}
		FVector& Velocity = Knots->Movement->Velocity;
		FVector Force = Forces[i] - Velocity * R.Slows + FVector(0.0, 0.0, Falls);
		if (R.bSucks)
		{
			for (TActorIterator<AArenaONS_Vehicle> It(GetWorld()); It; ++It)
			{
				if (It->IsDestroyedVehicle() || !It->HasDriver() || It->GetTeam() == Web->Team || !R.SuckedTo.ContainsByPredicate([Its = UArenaScriptEffects::GetClassOf(**It)](const FString& Class) { return ArenaSP::IsKindOf(Its, *Class); }))
				{
					continue;
				}
				FVector Its;
				FRotator Turn;
				UArenaScriptEffects::GetPlaceOf(**It, Its, Turn);
				// (bSymmetricSuckTarget: the nearer one of its two fans)
				const double Side = Turn.UnrotateVector(Knots->GetActorLocation() - Its).Y < 0.0 ? -1.0 : 1.0;
				const FVector To = Its + Turn.RotateVector(FVector(R.SuckAt.X, R.SuckAt.Y * Side, R.SuckAt.Z) * Scale) - Knots->GetActorLocation();
				if (To.Size() < R.SuckRange * Scale)
				{
					const FVector Way = To.GetSafeNormal(), Along = Way * (Velocity | Way);
					Velocity = Along + (Velocity - Along) * FMath::Pow(1.0 - R.SuckSlows, double(DeltaSeconds) * 10.0);
					Force += Way * R.SuckForce * Scale;
					break;
				}
			}
		}
		Velocity += Force * DeltaSeconds;
	}
}

void AArenaWebProjectile::Stick(AActor* To, const FHitResult& Hit)
{
	if (bStuck || bExploded)
	{
		return;
	}
	bStuck = true;
	StuckNormal = Hit.bBlockingHit ? FVector(Hit.ImpactNormal) : FVector::UpVector;
	Movement->StopMovementImmediately();
	Movement->SetComponentTickEnabled(false);
	Collision->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	bOnExtra = To && To->IsA<APawn>() && ArenaSP::IsKindOf(UArenaScriptEffects::GetClassOf(*To), *GetRules().ExtraFor);
	if (To && To->IsA<APawn>())
	{
		AttachToActor(To, FAttachmentTransformRules::KeepWorldTransform);
	}
	else if (UPrimitiveComponent* const Part = Hit.GetComponent(); Part && Part->GetMobility() == EComponentMobility::Movable)
	{
		AttachToComponent(Part, FAttachmentTransformRules::KeepWorldTransform);
	}
	Show(UArenaScriptEffects::EHappens::Wall, GetActorLocation(), StuckNormal, nullptr, true);
	if (Web.IsValid())
	{
		Web->bStuck = true;
	}
	GetWorldTimerManager().SetTimer(KindTimer, FTimerDelegate::CreateWeakLambda(this, [this]() { DetonateWeb(); }), GetRules().Delay, false);
}

void AArenaWebProjectile::OnCollisionHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	if (!bExploded && !bStuck && OtherActor != this && !IsInGrace(OtherActor) && !Cast<AArenaProjectile>(OtherActor))
	{
		Stick(OtherActor, Hit);
	}
}

void AArenaWebProjectile::OnCollisionOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult)
{
	const AArenaProjectile* const Other = Cast<AArenaProjectile>(OtherActor);
	if (!bExploded && !bStuck && Other && Other->GetParams().bProjTarget)
	{
		DetonateWeb();
	}
}

void AArenaWebProjectile::OnProjectileStopped(const FHitResult& ImpactResult)
{
	// (OnCollisionHit)
}

void AArenaWebProjectile::LifeSpanExpired()
{
	Destroy(); // (without a blast: Projectile's end)
}

void AArenaWebProjectile::DetonateWeb()
{
	const TSharedPtr<FWeb> All = Web; // (this one may go with it)
	if (!All.IsValid())
	{
		BlowUp();
		return;
	}
	for (int32 i = All->Knots.Num() - 1; i >= 0; --i)
	{
		if (AArenaWebProjectile* const Its = All->Knots[i].Get())
		{
			Its->BlowUp();
		}
	}
}

void AArenaWebProjectile::BlowUp()
{
	if (bExploded)
	{
		return;
	}
	bExploded = true;
	const FVector Place = GetActorLocation();
	Show(UArenaScriptEffects::EHappens::Explode, Place, StuckNormal);
	ArenaDamage::ApplyRadialDamage(GetWorld(), Place, Params.Damage * DamageScale * (bOnExtra ? GetRules().Extra : 1.f), Params.DamageRadius, Params.Momentum, InstigatorController.Get(), this, Params.WeaponName);
	Destroy();
}
