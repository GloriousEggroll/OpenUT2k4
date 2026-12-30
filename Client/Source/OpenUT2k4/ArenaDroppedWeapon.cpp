#include "ArenaDroppedWeapon.h"

#include "ArenaCharacter.h"
#include "ArenaSPData.h"
#include "ArenaUE2World.h"
#include "ArenaWeapon.h"
#include "ArenaWeaponHand.h"
#include "ArenaWorldZones.h"
#include "Components/CapsuleComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SphereComponent.h"
#include "Engine/World.h"

namespace ArenaDroppedWeaponLocal
{
	/** Pickup.uc: SetTimer(8) in the states FallingPickup and Pickup, LifeSpan in FadeOut and altogether. */
	constexpr float StateSeconds = 8.f, FadeSeconds = 1.f, AllSeconds = 16.f;
	/** RotationRate.Yaw in the state FadeOut. */
	constexpr double FadeSpin = 60000.0 * 360.0 / 65536.0;

	double Number(const FString& Class, const TCHAR* Property, double Otherwise)
	{
		const FString Text = ArenaSP::GetStockValue(Class, Property);
		return Text.IsEmpty() ? Otherwise : FCString::Atod(*Text);
	}

	FVector Vector(const FString& Class, const TCHAR* Property, const FVector& Otherwise)
	{
		FVector Out;
		return Out.InitFromString(ArenaSP::GetStockValue(Class, Property)) ? Out : Otherwise;
	}
}

AArenaDroppedWeapon* AArenaDroppedWeapon::Drop(AArenaWeapon& Weapon, const FVector& From, const FVector& Velocity)
{
	using namespace ArenaDroppedWeaponLocal;
	UWorld* const World = Weapon.GetWorld();
	const FString Class = ArenaSP::GetStockValue(ArenaWeaponHand::UE2WeaponClass(Weapon.GetClass()), TEXT("PickupClass"));
	if (!World || Class.IsEmpty())
	{
		return nullptr;
	}
	const FTransform Place(From);
	AArenaDroppedWeapon* const It = World->SpawnActorDeferred<AArenaDroppedWeapon>(StaticClass(), Place, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!It)
	{
		return nullptr;
	}
	It->Setup(EArenaPickupType::Weapon, Weapon.GetClass());
	It->Fall.Place = From;
	It->Fall.Velocity = Velocity;
	It->Fall.Radius = Number(Class, TEXT("CollisionRadius"), 36.0) * ArenaUE2World::Scale;
	It->Fall.HalfHeight = Number(Class, TEXT("CollisionHeight"), 30.0) * ArenaUE2World::Scale;
	It->Fall.Spin.Yaw = 180.0; // (WeaponPickup.RotationRate)
	It->Trigger->SetSphereRadius(float(FVector(It->Fall.Radius, 0.0, It->Fall.HalfHeight).Size()) + 10.f, false); // (Touches says it exactly)
	It->Thrower = Weapon.GetArenaOwner();
	It->AmmoHeld[0] = Weapon.Ammo;
	It->AmmoHeld[1] = Weapon.AltAmmo;

	FArenaPickupItem Shown;
	Shown.Mesh = ArenaSP::GetStockValue(Class, TEXT("StaticMesh"));
	Shown.Scale = Vector(Class, TEXT("DrawScale3D"), FVector::OneVector) * Number(Class, TEXT("DrawScale"), 1.0);
	Shown.PrePivot = Vector(Class, TEXT("PrePivot"), FVector::ZeroVector) * ArenaUE2World::Scale;
	Shown.Place = From;
	Shown.Glow = uint8(FMath::Clamp(Number(Class, TEXT("AmbientGlow"), 128.0), 0.0, 255.0));
	Shown.bUnlit = ArenaSP::GetStockValue(Class, TEXT("bUnlit")).ToBool();
	Shown.CullDistance = float(Number(Class, TEXT("CullDistance"), 0.0) * ArenaUE2World::Scale);
	Shown.Radius = float(It->Fall.Radius);
	Shown.HalfHeight = float(It->Fall.HalfHeight);
	for (int32 i = 0; i < 8; ++i)
	{
		const FString Skin = ArenaSP::GetStockValue(Class, TEXT("Skins"), i);
		if (Skin.IsEmpty())
		{
			break;
		}
		Shown.Skins.Add(Skin);
	}
	It->SetItem(Shown);
	It->FinishSpawning(Place);
	return It;
}

void AArenaDroppedWeapon::BeginPlay()
{
	Super::BeginPlay();
	Light->SetVisibility(false);
	Show();
}

void AArenaDroppedWeapon::Show()
{
	Item.Place = Fall.Place;
	Item.Rotation = Fall.Turn;
	SetActorLocation(Fall.Place);
	ModelRoot->SetWorldLocationAndRotation(Fall.Place, Fall.Turn);
	ModelRoot->SetWorldScale3D(FVector(FMath::Max(Share, 0.01f)));
}

void AArenaDroppedWeapon::Tick(float DeltaSeconds)
{
	using namespace ArenaDroppedWeaponLocal;
	AActor::Tick(DeltaSeconds);
	if (!IsAvailable())
	{
		return;
	}
	StateTime += DeltaSeconds;
	if (GetGameTimeSinceCreation() >= AllSeconds + FadeSeconds || (bFading && StateTime >= FadeSeconds))
	{
		Destroy();
		return;
	}
	if (!bFading && StateTime >= StateSeconds)
	{
		bFading = true;
		bFalling = false;
		StateTime = 0.f;
	}
	if (bFading)
	{
		Share = 1.f - StateTime / FadeSeconds;
		Fall.Turn.Yaw = FRotator::NormalizeAxis(Fall.Turn.Yaw + FadeSpin * DeltaSeconds);
	}
	else if (bFalling)
	{
		const double Yaw = Fall.Turn.Yaw;
		if (const TOptional<FArenaFalling::FFloor> Floor = Fall.Fall(*GetWorld(), DeltaSeconds))
		{
			bFalling = false;
			StateTime = 0.f;
			const double Last = Fall.Turn.Yaw;
			Fall.Turn = FArenaFalling::LieOn(Floor->Normal, Yaw);
			Fall.Turn.Yaw = Last;
			if (UPrimitiveComponent* const On = Floor->On.Get(); On && On->Mobility == EComponentMobility::Movable)
			{
				SetActorLocation(Fall.Place);
				AttachToComponent(On, FAttachmentTransformRules::KeepWorldTransform); // (a lift takes it along)
			}
		}
		const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(this);
		if (Zones && Zones->HasBspTree() && Fall.Place.Z < Zones->GetKillZAt(Fall.Place))
		{
			Destroy();
			return;
		}
	}
	else if (GetRootComponent()->GetAttachParent())
	{
		Fall.Place = GetActorLocation();
	}
	Show();
	if (Thrower.IsValid() && !(bFalling && Touches(*Thrower)))
	{
		Thrower.Reset();
	}
	CheckOverlappingCharacters();
}

bool AArenaDroppedWeapon::Touches(const AArenaCharacter& Character) const
{
	const FVector Off = (Fall.Place - Character.GetActorLocation()).GetAbs();
	const UCapsuleComponent& Its = *Character.GetCapsuleComponent();
	return Off.Size2D() < Fall.Radius + Its.GetScaledCapsuleRadius() && Off.Z < Fall.HalfHeight + Its.GetScaledCapsuleHalfHeight();
}

bool AArenaDroppedWeapon::CanBeTouchedBy(const AArenaCharacter& Character) const
{
	if (&Character == Thrower.Get() || !Touches(Character))
	{
		return false;
	}
	const FVector Off = Fall.Place - Character.GetActorLocation(), Its = Character.GetVelocity();
	// WeaponPickup.ValidTouch: whoever throws it doesn't run into it at once
	if (bFalling && Fall.Velocity.Z > 0.0 && (Fall.Velocity | Its) > 0.0 && (Fall.Velocity | Off) > 0.0)
	{
		return false;
	}
	// Pickup.ValidTouch: not through a wall
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaDroppedWeaponTouch), false, this);
	Query.AddIgnoredActor(&Character);
	return !GetWorld()->LineTraceTestByObjectType(Character.GetActorLocation(), Fall.Place, FCollisionObjectQueryParams(ECC_WorldStatic), Query);
}

bool AArenaDroppedWeapon::GiveWeaponTo(AArenaCharacter& Character, bool bWeaponStay)
{
	// (Weapon.GiveAmmo: what the pickup holds, instead of what is in a new one)
	AArenaWeapon* Its = Character.FindWeapon(GetWeaponClass());
	const int32 Had[2] = { Its ? Its->Ammo : 0, Its ? Its->AltAmmo : 0 };
	if (Its ? !Its->OnRepeatPickup(bWeaponStay) : !Character.GiveWeapon(GetWeaponClass()))
	{
		return false;
	}
	const bool bNew = !Its;
	Its = Character.FindWeapon(GetWeaponClass());
	if (Its && (AmmoHeld[0] > 0 || AmmoHeld[1] > 0))
	{
		// (a new one may have got ammunition that was picked up before it)
		const int32 Extra = bNew ? FMath::Max(0, Its->Ammo - Its->InitialAmmo) : Had[0];
		Its->Ammo = FMath::Clamp(Extra + AmmoHeld[0], 0, Its->MaxAmmo);
		Its->AltAmmo = FMath::Clamp(Had[1] + AmmoHeld[1], 0, Its->AltMaxAmmo);
	}
	return true;
}
