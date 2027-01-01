#include "ArenaBreakable.h"
#include "OpenUT2k4.h"
#include "ArenaDamage.h"
#include "ArenaSPData.h"
#include "ArenaScriptEffects.h"
#include "CollisionQueryParams.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "HAL/IConsoleManager.h"

namespace ArenaBreakableLocal
{
	constexpr double Scale = ArenaUE2World::Scale;
	/** Actor.Bump: slower than that a player breaks nothing. */
	constexpr double BumpSpeed = 500.0 * Scale;
	/** DECO_Smashable.Broken: it stands again after that time, and if somebody is there, that much later. */
	constexpr double GoneTime = 30.0, WaitTime = 5.0;
}
using namespace ArenaBreakableLocal;

AArenaBreakable::AArenaBreakable()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

#if !UE_BUILD_SHIPPING
static FAutoConsoleCommandWithWorldAndArgs GArenaTestBreakables(TEXT("arena.TestBreakables"),
	TEXT("arena.TestBreakables: hits each thing of the map that breaks with a line shot of 10, then with a blast of 90 beside it, and says what became of it (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		int32 Met = 0, Broke = 0, All = 0;
		for (TActorIterator<AArenaBreakable> It(World); It; ++It)
		{
			++All;
			if (It->IsBroken())
			{
				continue; // (its neighbour's blast)
			}
			const FVector Here = It->GetActorLocation(), Beside = Here + FVector(120.0, 0.0, 10.0);
			FHitResult Hit;
			if (ArenaDamage::TraceShot(World, Beside, Here, FCollisionQueryParams(SCENE_QUERY_STAT(ArenaTestBreakables), false), Hit) && AArenaBreakable::Of(Hit.GetActor()) == *It)
			{
				++Met;
				ArenaDamage::ApplyDamage(Hit.GetActor(), 10.f, nullptr, nullptr, FArenaHitInfo());
			}
			const bool bEarly = It->IsBroken();
			ArenaDamage::ApplyRadialDamage(World, Beside, 90.f, 440.f, 0.f, nullptr, nullptr, FString());
			Broke += !bEarly && It->IsBroken() ? 1 : 0;
		}
		UE_LOG(LogOpenUT2k4, Display, TEXT("Breakable: TEST %d of them, line shots met %d, blasts broke %d"), All, Met, Broke);
	}));
#endif

void AArenaBreakable::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	UE2Name = Desc.Name;
	bBarrel = Desc.IsA(TEXT("DECO_ExplodingBarrel"));
	UE2Class = (bBarrel ? TEXT("UT2k4Assault.") : TEXT("OnslaughtBP.")) + Desc.Class;
	// (the map says only what differs from the class)
	const auto Value = [this, &Desc](const TCHAR* Name) { return Desc.Props.Has(Name) ? Desc.Props.Str(Name) : ArenaSP::GetStockValue(UE2Class, Name); };
	Health = FirstHealth = Desc.Props.Has(TEXT("Health")) ? float(Desc.Props.Num(TEXT("Health"))) : FCString::Atof(*Value(TEXT("Health")));
	bSingleShot = Value(TEXT("bNeedsSingleShot")).ToBool();
	bNotByPlayers = Value(TEXT("bImperviusToPlayer")).ToBool();
	Effect = Value(TEXT("EffectWhenDestroyed"));
	Radius = Desc.CollisionRadius;
	HalfHeight = Desc.CollisionHeight;
	BlastRadius = FCString::Atod(*Value(TEXT("RadiusDamage"))) * Scale;
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("Breakable: %s (%s), health %.0f, blast %.0f, breaks into %s"), *UE2Name, *UE2Class, Health, BlastRadius / Scale, *Effect);
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		if (*It != this && It->ActorHasTag(FName(*UE2Name)))
		{
			Parts.Add(*It);
			It->SetOwner(this);
			It->SetCanBeDamaged(true);
			TInlineComponentArray<UPrimitiveComponent*> Shapes(*It);
			for (UPrimitiveComponent* const Shape : Shapes)
			{
				// (measured: no vehicle, however slow, loses any speed at it)
				Shape->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Ignore);
				Shape->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Ignore);
			}
		}
	}
}

AArenaBreakable* AArenaBreakable::Of(const AActor* Part)
{
	return Part ? Cast<AArenaBreakable>(Part->GetOwner()) : nullptr;
}

void AArenaBreakable::AddParts(FCollisionQueryParams& Query) const
{
	for (const TWeakObjectPtr<AActor>& Part : Parts)
	{
		Query.AddIgnoredActor(Part.Get());
	}
}

void AArenaBreakable::LetThrough() const
{
	for (const TWeakObjectPtr<AActor>& Part : Parts)
	{
		if (AActor* const It = Part.Get())
		{
			It->SetActorEnableCollision(false);
		}
	}
}

void AArenaBreakable::Show(bool bNew)
{
	bBroken = !bNew;
	for (const TWeakObjectPtr<AActor>& Part : Parts)
	{
		if (AActor* const It = Part.Get())
		{
			It->SetActorHiddenInGame(!bNew || It->ActorHasTag(TEXT("ArenaCollisionOnly")));
			It->SetActorEnableCollision(bNew);
		}
	}
}

void AArenaBreakable::ResetUE2()
{
	Health = FirstHealth;
	Next = 0.0;
	Culprit.Reset();
	SetActorTickEnabled(false);
	Show(true);
}

void AArenaBreakable::SetNetBroken(bool bNew)
{
	if (bNew != bBroken)
	{
		if (bNew && !Effect.IsEmpty())
		{
			UArenaScriptEffects::SpawnAt(this, Effect, GetActorLocation(), GetActorRotation());
		}
		Show(!bNew);
	}
}

void AArenaBreakable::Hurt(float Damage, AController* By)
{
	if (bBroken || Health < 0.f || !HasAuthority() || ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		return;
	}
	Culprit = By ? By : Culprit.Get();
	const float Left = Health - float(int32(Damage));
	Health = bSingleShot && Left >= 0.f ? Health : Left;
	if (Health < 0.f)
	{
		Break(By);
	}
}

void AArenaBreakable::Break(AController* By)
{
	if (bBroken || ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		return;
	}
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("Breakable: %s breaks (%s)"), *UE2Name, *GetNameSafe(By));
	Health = -1.f;
	Culprit = By ? By : Culprit.Get();
	bBroken = true;
	if (bBarrel)
	{
		Blast(true);
	}
	if (!Effect.IsEmpty())
	{
		UArenaScriptEffects::SpawnAt(this, Effect, GetActorLocation(), GetActorRotation());
	}
	Show(false);
	Next = GetWorld()->GetTimeSeconds() + (bBarrel ? 0.2 : GoneTime);
	SetActorTickEnabled(true);
}

void AArenaBreakable::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const double Now = GetWorld()->GetTimeSeconds();
	if (Next <= 0.0 || Now < Next)
	{
		return;
	}
	Next = 0.0;
	if (bBarrel)
	{
		Blast(false);
	}
	else
	{
		for (TActorIterator<APawn> It(GetWorld()); It; ++It)
		{
			if (FVector::Dist(It->GetActorLocation(), GetActorLocation()) < Radius * 1.25 && It->GetActorEnableCollision())
			{
				Next = Now + WaitTime;
				return;
			}
		}
		ResetUE2();
	}
	SetActorTickEnabled(Next > 0.0);
}

void AArenaBreakable::Blast(bool bAbove)
{
	const FVector Here = GetActorLocation();
	constexpr float Damage = 100.f, Momentum = 256.f / 100.f * float(Scale);
	ArenaDamage::ApplyRadialDamage(GetWorld(), Here, Damage, float(BlastRadius), Momentum, Culprit.Get(), this, FString(), 1.f, nullptr, TEXT("UT2k4Assault.DamTypeExploBarrel"));
	for (TActorIterator<AArenaBreakable> It(GetWorld()); It; ++It)
	{
		// one after the other: only those right beside it (IsNearbyBarrel), those on top of it at once
		const FVector Off = Here - It->GetActorLocation();
		const bool bNear = FMath::Abs(Off.Z) <= HalfHeight * 2.67 && Off.Size2D() <= Radius * 2.25;
		if (*It != this && !It->bBroken && (!It->bBarrel || (bNear && (!bAbove || Off.Z < 0.0))))
		{
			It->Hurt(Damage * It->GetShare(Here, BlastRadius), Culprit.Get());
		}
	}
}

float AArenaBreakable::GetShare(const FVector& Origin, double Reach) const
{
	const double Far = FMath::Max(FVector::Dist(Origin, GetActorLocation()) - Radius, 0.0);
	if (bBroken || Reach <= 0.0 || Far >= Reach)
	{
		return 0.f;
	}
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaBreakable), false, this);
	AddParts(Query);
	return ArenaDamage::IsFree(GetWorld(), Origin, GetActorLocation(), Query) ? float(1.0 - Far / Reach) : 0.f;
}

void AArenaBreakable::Bump(const APawn& Who, const FVector& Velocity)
{
	if (bBroken || Velocity.SizeSquared() <= FMath::Square(BumpSpeed) || (bNotByPlayers && !bBarrel))
	{
		return;
	}
	if (bBarrel)
	{
		Hurt(float(Velocity.Size() / Scale * 0.03), Who.GetController());
	}
	else
	{
		Break(Who.GetController());
	}
}

void AArenaBreakable::Encroach(const APawn& Who)
{
	if (!bBroken)
	{
		Break(Who.GetController());
	}
}

bool AArenaBreakable::Reaches(const FTransform& Box, const FVector& Half) const
{
	const FVector Here = GetActorLocation(), Near = Box.TransformPositionNoScale(Box.InverseTransformPositionNoScale(Here).BoundToBox(-Half, Half));
	return FVector::DistSquared2D(Near, Here) < FMath::Square(Radius) && FMath::Abs(Near.Z - Here.Z) < HalfHeight;
}
