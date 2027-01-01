#include "ArenaONS_GunPlace.h"
#include "OpenUT2k4.h"
#include "ArenaArtVehicles.h"
#include "ArenaGameMode.h"
#include "ArenaONS_PowerNode.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaRules_ONS.h"
#include "Engine/World.h"

AArenaONS_GunPlace::AArenaONS_GunPlace()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = 0.1f;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void AArenaONS_GunPlace::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	Class = TEXT("Onslaught.") + Desc.Class;
	if (ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		PrimaryActorTick.bStartWithTickEnabled = false; // (the server's are there; it starts to tick after this)
	}
}

void AArenaONS_GunPlace::ResetUE2()
{
	if (AArenaONS_Vehicle* const Its = Gun.Get())
	{
		Its->SetPower(INDEX_NONE, nullptr);
	}
}

void AArenaONS_GunPlace::PutUp()
{
	const AArenaGameMode* const Mode = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	const UArenaRules_ONS* const Rules = Mode ? Cast<UArenaRules_ONS>(Mode->GetRules()) : nullptr;
	if (!Rules || Rules->GetNodes().IsEmpty())
	{
		return;
	}
	bTried = true;
	// (ONSPowerCore.ClosestTo)
	double Least = TNumericLimits<double>::Max();
	for (AArenaONS_PowerNode* const Its : Rules->GetNodes())
	{
		if (const double Far = Its ? FVector::Dist(Its->GetActorLocation(), GetActorLocation()) : Least; Far < Least)
		{
			Least = Far;
			Node = Its;
		}
	}
	const TOptional<EArenaONS_VehicleType> Type = ArenaArtVehicles::FindType(Class);
	if (!Type || !Node.IsValid())
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("ONS: no gun %s"), *Class);
		return;
	}
	const FTransform At(GetActorRotation(), GetActorLocation());
	Gun = GetWorld()->SpawnActorDeferred<AArenaONS_Vehicle>(AArenaONS_Vehicle::StaticClass(), At, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (Gun.IsValid())
	{
		Gun->InitVehicle(*Type, -1, nullptr);
		Gun->FinishSpawning(At);
	}
}

void AArenaONS_GunPlace::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bTried)
	{
		PutUp();
	}
	AArenaONS_Vehicle* const Its = Gun.Get();
	const AArenaONS_PowerNode* const By = Node.Get();
	if (Its && By)
	{
		Its->SetPower(By->IsActive() && !By->IsNeutral() ? By->GetTeam() : INDEX_NONE, By);
	}
}
