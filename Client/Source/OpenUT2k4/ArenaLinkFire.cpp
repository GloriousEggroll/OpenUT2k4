#include "ArenaLinkFire.h"
#include "ArenaAS_Turret.h"
#include "ArenaCharacter.h"
#include "ArenaGameMode.h"
#include "ArenaMover.h"
#include "ArenaONS_PowerNode.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaRuntimeContent.h"
#include "ArenaSPData.h"
#include "ArenaScriptEffects.h"
#include "ArenaSounds.h"
#include "ArenaUE2World.h"
#include "ArenaWeapons.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Controller.h"

namespace ArenaLinkFireLocal
{
	constexpr double S = ArenaUE2World::Scale;

	/** Every beam that has hold of somebody: who holds it, and whom it has. */
	using FLinks = TArray<TPair<const APawn*, const APawn*>, TInlineAllocator<16>>;

	FLinks GetAll(const UWorld* World)
	{
		FLinks Out;
		for (TActorIterator<AWeap_ArcLinker> It(World); It; ++It)
		{
			const APawn* const Linked = It->IsBeamFiring() ? It->GetLinkedPawn() : nullptr;
			const APawn* const Holder = Linked ? It->GetArenaOwner() : nullptr;
			if (Holder)
			{
				Out.Emplace(Holder, Linked);
			}
		}
		for (TActorIterator<AArenaAS_Turret> It(World); It; ++It)
		{
			if (const APawn* const Linked = It->GetLinkedPawn())
			{
				Out.Emplace(*It, Linked);
			}
		}
		return Out;
	}

	bool HasLinkGun(const APawn& Pawn)
	{
		if (const AArenaCharacter* const Player = Cast<AArenaCharacter>(&Pawn))
		{
			return Cast<AWeap_ArcLinker>(Player->GetCurrentWeapon()) != nullptr;
		}
		const AArenaAS_Turret* const Turret = Cast<AArenaAS_Turret>(&Pawn);
		return Turret && Turret->HasLinkGun();
	}

	bool IsAlive(const APawn& Pawn)
	{
		if (const AArenaCharacter* const Player = Cast<AArenaCharacter>(&Pawn))
		{
			return Player->IsAlive();
		}
		if (const AArenaAS_Turret* const Turret = Cast<AArenaAS_Turret>(&Pawn))
		{
			return !Turret->IsDestroyedTurret() && Turret->GetHealth() > 0.f;
		}
		const AArenaONS_Vehicle* const Vehicle = Cast<AArenaONS_Vehicle>(&Pawn);
		return Vehicle && !Vehicle->IsDestroyedVehicle() && Vehicle->GetHealth() > 0.f;
	}

	/** LinkFire.IsLinkable. */
	bool IsLinkable(const APawn& Pawn, const FArenaLinkFire::FHolder& Holder)
	{
		if (!HasLinkGun(Pawn))
		{
			return !Pawn.IsA<AArenaCharacter>() && !Pawn.IsA<AArenaONS_PowerNode>() && FArenaLinkFire::CanMend(Pawn, Holder.Team);
		}
		// no rings of links: whoever that one links to must not lead back
		const FLinks All = GetAll(Pawn.GetWorld());
		const APawn* At = &Pawn;
		for (int32 i = 0; i < 32 && At; ++i)
		{
			const TPair<const APawn*, const APawn*>* const Next = All.FindByPredicate([At](const TPair<const APawn*, const APawn*>& Link) { return Link.Key == At; });
			At = Next && Next->Value != &Pawn ? Next->Value : nullptr;
			if (At == Holder.Pawn)
			{
				return false;
			}
		}
		const AArenaGameMode* const GM = Pawn.GetWorld()->GetAuthGameMode<AArenaGameMode>();
		if (const AArenaAS_Turret* const Turret = Cast<AArenaAS_Turret>(&Pawn))
		{
			return GM && GM->IsTeamGame() && Turret->GetTeam() == Holder.Team;
		}
		return GM && GM->AreOnSameTeam(Holder.Controller, Pawn.GetController());
	}
}

int32 FArenaLinkFire::GetLinks(const APawn& Of)
{
	// LinkFire.AddLink: every beam that has hold of one adds 1 and its own links
	const ArenaLinkFireLocal::FLinks All = Of.GetWorld() ? ArenaLinkFireLocal::GetAll(Of.GetWorld()) : ArenaLinkFireLocal::FLinks();
	TArray<const APawn*, TInlineAllocator<16>> Fed = { &Of };
	for (int32 i = 0; i < Fed.Num(); ++i)
	{
		for (const TPair<const APawn*, const APawn*>& Link : All)
		{
			if (Link.Value == Fed[i])
			{
				Fed.AddUnique(Link.Key);
			}
		}
	}
	return Fed.Num() - 1;
}

FVector FArenaLinkFire::GetHold(const AActor& Its)
{
	if (const AArenaCharacter* const Player = Cast<AArenaCharacter>(&Its))
	{
		return Player->GetPlace() + FVector(0.0, 0.0, Player->BaseEyeHeight * 0.5);
	}
	FVector Place;
	FRotator Turn;
	UArenaScriptEffects::GetPlaceOf(Its, Place, Turn);
	// (Pawn.PreBeginPlay)
	const FString Class = UArenaScriptEffects::GetClassOf(Its);
	const double Eyes = FCString::Atod(*ArenaSP::GetStockValue(Class, TEXT("BaseEyeHeight")));
	return Place + FVector(0.0, 0.0, (Eyes != 0.0 ? Eyes : 0.8 * FCString::Atod(*ArenaSP::GetStockValue(Class, TEXT("CollisionHeight")))) * 0.5 * ArenaLinkFireLocal::S);
}

bool FArenaLinkFire::CanMend(const AActor& Actor, int32 Team)
{
	if (const AArenaONS_Vehicle* const Vehicle = Cast<AArenaONS_Vehicle>(&Actor))
	{
		return Vehicle->CanMend(Team);
	}
	if (const AArenaAS_Turret* const Turret = Cast<AArenaAS_Turret>(&Actor))
	{
		return Turret->CanMend(Team);
	}
	const AArenaONS_PowerNode* const Node = Cast<AArenaONS_PowerNode>(&Actor);
	return Node && Node->CanMend(Team);
}

bool FArenaLinkFire::Mend(AActor& Actor, int32 Amount, AController* Healer)
{
	if (AArenaONS_Vehicle* const Vehicle = Cast<AArenaONS_Vehicle>(&Actor))
	{
		return Vehicle->Mend(Amount, Healer);
	}
	if (AArenaAS_Turret* const Turret = Cast<AArenaAS_Turret>(&Actor))
	{
		return Turret->Mend(Amount, Healer);
	}
	AArenaONS_PowerNode* const Node = Cast<AArenaONS_PowerNode>(&Actor);
	return Node && Node->Mend(Amount, Healer);
}

void FArenaLinkFire::LetGo()
{
	Linked.Reset();
	bHitSomething = bLockedOn = bOfTeam = false;
}

bool FArenaLinkFire::Tick(const FHolder& Holder, float DeltaSeconds, bool bShot, FTrace Trace, FHurt Hurt)
{
	using namespace ArenaLinkFireLocal;
	UWorld* const World = Holder.Pawn ? Holder.Pawn->GetWorld() : nullptr;
	if (!World)
	{
		return true;
	}
	/** LinkFlexibility, LinkBreakDelay, MakeLinkSound. */
	constexpr double Flexibility = 0.64;
	constexpr float BreakDelay = 0.5f;
	const int32 Links = GetLinks(*Holder.Pawn);
	const double Range = (Holder.Range + 250.0 * S * Links) * (Linked.IsValid() ? 1.5 : 1.0);
	const float Factor = 1.5f * float(Links) + 1.f;

	// (what it hurts is pushed that way, too: the holder's look for as long as it has hold of somebody)
	FVector Way = Holder.Aim, To = Holder.Start + Holder.Aim * Range;
	if (const APawn* const Its = Linked.Get())
	{
		const FVector Hold = GetHold(*Its), There = Hold - Holder.Start;
		if (IsAlive(*Its) && (There.GetSafeNormal() | Holder.Looks) >= Flexibility && There.Size() <= 1.5 * Range)
		{
			Way = Holder.Looks;
			To = Hold;
		}
		else
		{
			Linked.Reset();
		}
	}

	FHitResult Hit;
	bHitSomething = Trace(To, Hit);
	End = bHitSomething ? FVector(Hit.ImpactPoint) : To;
	Normal = bHitSomething ? FVector(Hit.ImpactNormal) : FVector::ZeroVector;
	AActor* const Other = bHitSomething ? Hit.GetActor() : nullptr;
	bool bCosts = true, bMendsNode = false;
	if (bHitSomething)
	{
		APawn* const Its = Cast<APawn>(Other);
		if (Its && IsLinkable(*Its, Holder))
		{
			if (Linked != Its)
			{
				// (LinkFire.SetLinkTo)
				Linked = Its;
				ArenaSounds::Play(World, ArenaRuntimeContent::LoadSoundByObjectPath(TEXT("WeaponSounds.LinkGun.LinkActivated")), Its->GetActorLocation(), ArenaSounds::DefaultVolume);
			}
			BreakTime = BreakDelay;
		}
		else
		{
			if (Linked.IsValid())
			{
				if (BreakTime <= 0.f)
				{
					Linked.Reset();
				}
				else
				{
					BreakTime -= DeltaSeconds;
				}
			}
			if (bShot)
			{
				bLockedOn = Other && !Other->IsRootComponentStatic() && !Other->IsA<AArenaMover>();
				const bool bVehicle = Other && (Other->IsA<AArenaONS_Vehicle>() || Other->IsA<AArenaAS_Turret>());
				const int32 Damage = FMath::FloorToInt32(float(Holder.Damage) * Factor * (bVehicle ? Holder.OnVehicles : 1.f));
				if (Other && Other->IsA<AArenaONS_PowerNode>() && CanMend(*Other, Holder.Team))
				{
					Linked.Reset();
					bMendsNode = true;
					bCosts = Mend(*Other, Damage, Holder.Controller);
				}
				else if (Other)
				{
					Hurt(Hit, Way, float(Damage));
				}
			}
		}
	}
	// (vehicles are mended for as long as they are linked, whatever it meets on its way)
	if (APawn* const Its = bShot ? Linked.Get() : nullptr; Its && !Its->IsA<AArenaCharacter>())
	{
		bCosts = Mend(*Its, FMath::FloorToInt32(float(Holder.Damage) * Factor) * Holder.Times, Holder.Controller);
	}
	bOfTeam = Holder.Team >= 0 && (Linked.IsValid() || bMendsNode || (Other && CanMend(*Other, Holder.Team)));
	return bCosts;
}
