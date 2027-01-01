#include "ArenaDamage.h"
#include "ArenaCarryable.h"
#include "ArenaINV_MonsterController.h"
#include "OpenUT2k4.h"
#include "ArenaAssets.h"
#include "ArenaBreakable.h"
#include "ArenaMover.h"
#include "ArenaRuntimeMap.h"
#include "Components/StaticMeshComponent.h"
#include "ArenaAS_Turret.h"
#include "ArenaBotController.h"
#include "ArenaCharacter.h"
#include "ArenaGameMode.h"
#include "ArenaHitBoxes.h"
#include "ArenaLocalMessages.h"
#include "ArenaMessages.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaPlayerController.h"
#include "ArenaPlayerState.h"
#include "ArenaProjectile.h"
#include "ArenaSPData.h"
#include "ArenaScriptEffects.h"
#include "ArenaUE2World.h"
#include "ArenaVehicleShots.h"
#include "Components/SphereComponent.h"
#include "ArenaScriptEffects.h"
#include "ArenaWeaponEffects.h"
#include "ArenaWeapons.h"
#include "ArenaWorldZones.h"
#include "Net/UE2NetActors.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Engine/DamageEvents.h"
#include "Engine/OverlapResult.h"
#include "Components/PrimitiveComponent.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/Character.h"
#include "CollisionQueryParams.h"
#include "GameFramework/Controller.h"
#include "GameFramework/DamageType.h"
#include "GameFramework/Pawn.h"

namespace ArenaDamageLocal
{
	FString TypeDealt;
	const FArenaHitInfo* HitDealt = nullptr;
}

namespace
{
	/** True if A and B are on opposite sides (or teams don't apply). */
	bool AreEnemies(UWorld* World, AController* A, AController* B)
	{
		if (!A || !B || A == B)
		{
			return false;
		}
		if (World)
		{
			if (const AArenaGameMode* GM = World->GetAuthGameMode<AArenaGameMode>())
			{
				return !GM->AreOnSameTeam(A, B);
			}
		}
		const AArenaPlayerState* PA = A->GetPlayerState<AArenaPlayerState>();
		const AArenaPlayerState* PB = B->GetPlayerState<AArenaPlayerState>();
		if (PA && PB && PA->Team >= 0 && PA->Team == PB->Team)
		{
			return false;
		}
		return true;
	}

	/** Line of sight from Origin to Target ignoring pawns and projectiles. */
	bool HasRadialLOS(UWorld* World, const FVector& Origin, const FVector& Target, const AActor* Victim, const AActor* DamageCauser)
	{
		FCollisionQueryParams QP(SCENE_QUERY_STAT(ArenaRadialLOS), false);
		if (DamageCauser)
		{
			QP.AddIgnoredActor(DamageCauser);
		}
		if (Victim)
		{
			QP.AddIgnoredActor(Victim);
		}
		FCollisionResponseParams RP;
		RP.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
		RP.CollisionResponse.SetResponse(ECC_Projectile, ECR_Ignore);
		RP.CollisionResponse.SetResponse(ECC_PhysicsBody, ECR_Ignore);
		FHitResult Hit;
		return !World->LineTraceSingleByChannel(Hit, Origin, Target, ECC_Visibility, QP, RP);
	}
}

float ArenaDamage::ApplyDamage(AActor* Victim, float Damage, AController* InstigatorController, AActor* DamageCauser, const FArenaHitInfo& Info)
{
	if (!IsValid(Victim) || Damage <= 0.f)
	{
		return 0.f;
	}

	if (AArenaBreakable* const Thing = AArenaBreakable::Of(Victim))
	{
		Thing->Hurt(Damage, InstigatorController);
		return Damage;
	}
	if (AArenaCarryable* const Thing = Cast<AArenaCarryable>(Victim))
	{
		Thing->Push(Info.Momentum); // (it weighs what a player does)
		return 0.f;
	}
	if (AArenaCharacter* Char = Cast<AArenaCharacter>(Victim))
	{
		if (Char->IsDead())
		{
			// (a blast tells the bodies itself)
			if (!Info.bRadial)
			{
				const AActor* const By = InstigatorController ? InstigatorController->GetPawn() : DamageCauser;
				const FVector Place = Info.HitLocation.IsZero() ? Char->GetPlace() : Info.HitLocation;
				Char->StrikeBody(GetDamageType(DamageCauser, Info), Info.Momentum.IsNearlyZero() && By ? Place - By->GetActorLocation() : Info.Momentum, Place);
			}
			return 0.f;
		}
		AController* VictimController = Char->GetController();
		const bool bEnemy = AreEnemies(Char->GetWorld(), InstigatorController, VictimController)
			|| (InstigatorController && !VictimController && InstigatorController->GetPawn() != Char);
		const bool bProtected = Char->HasSpawnProtection();

		const TGuardValue<FString> Dealt(ArenaDamageLocal::TypeDealt, GetDamageType(DamageCauser, Info));
		const float Applied = Char->ReceiveArenaDamage(Damage, InstigatorController, DamageCauser, Info);

		if (bEnemy && !bProtected)
		{
			if (AArenaPlayerController* PC = Cast<AArenaPlayerController>(InstigatorController))
			{
				PC->NotifyHitEnemy(Applied > 0.f ? Applied : Damage, Info.bHeadshot);
			}
		}
		return Applied;
	}

	// Generic actor: plain point damage event.
	FPointDamageEvent Event;
	Event.Damage = Damage;
	Event.DamageTypeClass = UDamageType::StaticClass();
	Event.ShotDirection = Info.Momentum.GetSafeNormal();
	Event.HitInfo.Location = Event.HitInfo.ImpactPoint = Info.HitLocation.IsZero() ? Victim->GetActorLocation() : Info.HitLocation;
	const FString Type = GetDamageType(DamageCauser, Info);
	const TGuardValue<FString> Dealt(ArenaDamageLocal::TypeDealt, Type);
	const TGuardValue<const FArenaHitInfo*> Hit(ArenaDamageLocal::HitDealt, &Info);
	const float Taken = Victim->TakeDamage(Damage, Event, InstigatorController, DamageCauser);
	if (AArenaONS_Vehicle* Vehicle = Taken > 0.f ? Cast<AArenaONS_Vehicle>(Victim) : nullptr)
	{
		Vehicle->ShowHit(Type);
	}
	else if (AArenaAS_Turret* Turret = Taken > 0.f ? Cast<AArenaAS_Turret>(Victim) : nullptr)
	{
		Turret->ShowHit(Type);
	}
	return Taken;
}

const FString& ArenaDamage::GetTypeDealt()
{
	return ArenaDamageLocal::TypeDealt;
}

bool ArenaDamage::GetPushDealt(FVector& OutMomentum, FVector& OutPlace)
{
	const FArenaHitInfo* const Hit = ArenaDamageLocal::HitDealt;
	if (!Hit || Hit->Momentum.IsZero())
	{
		return false;
	}
	OutMomentum = Hit->Momentum;
	OutPlace = Hit->HitLocation;
	return true;
}

float ArenaDamage::GetVehicleScale(const FString& DamageType)
{
	static TMap<FString, float> Known;
	if (const float* const It = Known.Find(DamageType))
	{
		return *It;
	}
	const FString Text = DamageType.IsEmpty() ? FString() : ArenaSP::GetStockValue(DamageType, TEXT("VehicleDamageScaling"));
	return Text.IsEmpty() ? 1.f : Known.Add(DamageType, FCString::Atof(*Text));
}

void ArenaDamage::ScoreVehicle(const AActor& Vehicle, int32 Team, AController* Killer, const AController* Killed, bool bEjected, bool bScores)
{
	const UWorld* const World = Vehicle.GetWorld();
	AArenaPlayerState* const By = Killer ? Killer->GetPlayerState<AArenaPlayerState>() : nullptr;
	if (!World || !By || (!Killed && !bEjected))
	{
		return;
	}
	const ArenaMessages::FTo To = ArenaMessages::FTo::One(Killer);
	const AArenaPlayerState* const Its = Killed ? Killed->GetPlayerState<AArenaPlayerState>() : nullptr;
	if (bScores && Killer != Killed && By->Team != Team && ++By->VehiclesDestroyed > 2)
	{
		ArenaMessages::Send(World, TEXT("UT2k4Assault.Message_ASKillMessages"), 1, nullptr, nullptr, ArenaMessages::FValue(), To); // Wrecker!
	}
	UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(&Vehicle);
	if (!Killed && Effects && Killer->IsA<APlayerController>())
	{
		const FString Text = FString::Printf(TEXT("%s %s %s"), *ArenaMessages::GetGameValue(World, TEXT("YouDestroyed")), *Effects->GetVehicleName(UArenaScriptEffects::GetClassOf(Vehicle)),
			*ArenaMessages::GetGameValue(World, TEXT("YouDestroyedTrailer")));
		ArenaMessages::Call(World, To, TEXT("TeamMessage"), { ArenaMessages::FValue::Actor(By), ArenaMessages::FValue::Text(Text), ArenaMessages::FValue::Name(TEXT("CriticalEvent")) });
	}
	if (bScores)
	{
		By->AddScore(Its && Its->Team == By->Team ? -5.f : 5.f);
	}
}

float ArenaDamage::GetSkillScale(const AController* By, const APawn& Victim)
{
	const UWorld* const World = Victim.GetWorld();
	const AArenaGameMode* const GM = World ? World->GetAuthGameMode<AArenaGameMode>() : nullptr;
	if (!By || !GM || GM->GetBotSkill() > 3)
	{
		return 1.f;
	}
	const bool bAlone = AArenaGameMode::IsAlone(World);
	const AController* const Its = Victim.GetController();
	if (By == Its)
	{
		return bAlone && Its->PlayerState ? 0.5f : 1.f; // (Pawn.IsPlayerPawn: people and bots)
	}
	if (!Its || !Its->IsA<APlayerController>() || By->IsA<APlayerController>())
	{
		return 1.f;
	}
	// (TurretController.Possess, ASSentinelController)
	const AArenaAS_TurretController* const Turret = Cast<AArenaAS_TurretController>(By);
	if (!Turret && !bAlone)
	{
		return 1.f;
	}
	float Skill = float(GM->GetBotSkill());
	if (Turret)
	{
		Skill = Turret->Turret.IsValid() && Turret->Turret->GetTurretDesc().bKeepsOut ? 10.f : bAlone ? Skill : 6.f;
	}
	else if (const AArenaBotController* const Bot = Cast<AArenaBotController>(By))
	{
		Skill = Bot->GetSkill();
	}
	else if (const AArenaINV_MonsterController* const Beast = Cast<AArenaINV_MonsterController>(By))
	{
		Skill = Beast->GetSkill();
	}
	if (Skill > 3.f)
	{
		return 1.f;
	}
	const auto Slams = [](const APawn* Pawn)
	{
		const AArenaCharacter* const Player = Cast<AArenaCharacter>(Pawn);
		return Player && Cast<AWeap_Gauntlet>(Player->GetCurrentWeapon());
	};
	const APawn* const From = By->GetPawn();
	const bool bNear = Slams(From) || (From && Slams(&Victim) && FVector::Dist(From->GetActorLocation(), Victim.GetActorLocation()) < 600.0 * ArenaUE2World::Scale);
	return bNear ? 0.76f + 0.08f * Skill : 0.25f + 0.15f * Skill;
}

bool ArenaDamage::TraceShot(const UWorld* World, const FVector& From, const FVector& To, FCollisionQueryParams Query, FHitResult& Out)
{
	for (int32 Attempt = 0; Attempt < 6 && World->LineTraceSingleByChannel(Out, From, To, ECC_Weapon, Query); ++Attempt)
	{
		AActor* HitActor = Out.GetActor();
		const UPrimitiveComponent* HitComp = Out.GetComponent();
		const bool bThing = HitActor && (HitActor->IsA<APawn>() || HitActor->IsA<AArenaProjectile>());
		if (bThing || !HitComp || HitComp->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Block || HitComp->ComponentHasTag(ARENA_SHOT_BLOCKER_TAG))
		{
			return true;
		}
		if (HitActor)
		{
			Query.AddIgnoredActor(HitActor);
		}
		else
		{
			Query.AddIgnoredComponent(HitComp);
		}
	}
	Out = FHitResult(From, To);
	return false;
}

bool ArenaDamage::TraceLevel(const UWorld* World, const FVector& From, const FVector& To, FCollisionQueryParams Query, FHitResult& Out)
{
	for (int32 Attempt = 0; Attempt < 16 && TraceShot(World, From, To, Query, Out); ++Attempt)
	{
		const AActor* HitActor = Out.GetActor();
		const UPrimitiveComponent* HitComp = Out.GetComponent();
		if (!HitComp || !(ArenaHitBoxes::IsPart(*HitComp) || (HitActor && (HitActor->IsA<APawn>() || HitActor->IsA<AArenaProjectile>()))))
		{
			return true;
		}
		Query.AddIgnoredComponent(HitComp);
	}
	Out = FHitResult(From, To);
	return false;
}

bool ArenaDamage::IsFree(const UWorld* World, const FVector& From, const FVector& To, const FCollisionQueryParams& Query)
{
	FHitResult Hit;
	return !TraceLevel(World, From, To, Query, Hit) || (!Hit.bStartPenetrating && FVector::DistSquared(Hit.ImpactPoint, To) <= FMath::Square(0.01));
}

bool ArenaDamage::SeesPawn(const FVector& Eye, const FVector& From, const FVector& Place, double Radius, double Height, TFunctionRef<bool(const FVector&, const FVector&)> Free)
{
	constexpr double Close = 2000.0 * ArenaUE2World::Scale;
	if (Free(Eye, Place) || Free(Eye, Place + FVector(0.0, 0.0, 0.8 * Height)))
	{
		return true;
	}
	if (FVector::DistSquared(Place, From) > FMath::Square(Close))
	{
		return false;
	}
	// of the corners of its box the two that lie across the line of sight
	const FVector Way = Place - Eye;
	const FVector Side(Radius, Way.X * Way.Y > 0.0 ? -Radius : Radius, 0.0);
	return Free(Eye, Place + Side) || Free(Eye, Place - Side);
}

double ArenaDamage::GetLineGap(const FHitResult& Hit)
{
	const UStaticMeshComponent* const Mesh = Cast<UStaticMeshComponent>(Hit.GetComponent());
	const bool bMesh = Mesh && Mesh->GetStaticMesh() != ArenaAssets::Cylinder() && (Mesh->ComponentHasTag(ArenaRuntimeMap::MeshTag) || (Mesh->GetOwner() && Mesh->GetOwner()->IsA<AArenaMover>()) || ArenaHitBoxes::IsPart(*Mesh));
	return (bMesh ? 4.0 : 0.5) * ArenaUE2World::Scale;
}

bool ArenaDamage::TraceBox(const UWorld* World, const FVector& From, const FVector& To, const FVector& Half, FCollisionQueryParams Query, FHitResult& Out,
	bool bActors, const FString& Asker)
{
	const FVector Way = (To - From).GetSafeNormal();
	const double Length = FVector::Dist(From, To);
	const double Gap = FMath::Min(4.0 * ArenaUE2World::Scale, Length * 0.1);
	constexpr double LineGap = 0.5 * ArenaUE2World::Scale;
	const UArenaWorldZoneSubsystem* const Zones = World ? World->GetSubsystem<UArenaWorldZoneSubsystem>() : nullptr;
	Out = FHitResult(From, To);
	if (!World)
	{
		return false;
	}
	for (int32 i = 0; Zones && i < Zones->GetTerrain().Num(); ++i)
	{
		Query.AddIgnoredComponent(Zones->GetTerrain()[i].Get());
	}
	bool bMet = false;
	FHitResult Hit;
	for (int32 Tries = 0; Tries < 16 && !bMet && World->SweepSingleByChannel(Hit, From, To + Way * Gap, FQuat::Identity, ECC_Camera, FCollisionShape::MakeBox(Half), Query); ++Tries)
	{
		const UPrimitiveComponent* const Met = Hit.GetComponent();
		const AArenaBlockingVolume* const Volume = Cast<AArenaBlockingVolume>(Hit.GetActor());
		if (Met && (Volume ? !Volume->Blocks(Asker) : !bActors && Met->GetCollisionObjectType() != ECC_WorldStatic))
		{
			Query.AddIgnoredComponent(Met);
			continue;
		}
		bMet = true;
		Out = Hit;
		Out.Distance = float(FMath::Max(Hit.Distance - Gap, 0.0));
	}
	const FVector Below(0.0, 0.0, -Half.Z);
	if (Zones && Zones->MeetsTerrain(From + Below, (bMet ? From + Way * (Out.Distance + LineGap) : To) + Below, Hit))
	{
		bMet = true;
		Out = Hit;
		Out.Distance = float(FMath::Max(Hit.Distance - LineGap, 0.0));
	}
	if (bMet)
	{
		Out.Location = From + Way * Out.Distance;
		Out.Time = Length > 0.0 ? float(Out.Distance / Length) : 0.f;
	}
	return bMet;
}

bool ArenaDamage::FitsBox(const UWorld* World, const FVector& Middle, const FVector& Half, const FString& Asker)
{
	FHitResult Hit;
	if (TraceBox(World, Middle, Middle + FVector(0.0, 0.0, 0.01), Half, FCollisionQueryParams(SCENE_QUERY_STAT(ArenaFitsBox), false), Hit, false, Asker) && Hit.bStartPenetrating)
	{
		return false;
	}
	const UArenaWorldZoneSubsystem* const Zones = World ? World->GetSubsystem<UArenaWorldZoneSubsystem>() : nullptr;
	const FVector Up(0.0, 0.0, Half.Z);
	return !Zones || !Zones->MeetsTerrain(Middle + Up, Middle - Up, Hit);
}

const AArenaCharacter* ArenaDamage::TracePlayers(const UWorld* World, const FVector& From, const FVector& To, const FVector& Extent,
	TFunctionRef<bool(const AArenaCharacter&)> Skip, bool bFromInside, double& OutTime, FVector& OutNormal)
{
	const AArenaCharacter* Met = nullptr;
	const FVector Way = To - From;
	for (TActorIterator<AArenaCharacter> It(World); It; ++It)
	{
		const AUE2NetPawn* Net = Cast<AUE2NetPawn>(*It);
		if ((Net ? Net->IsNetDead() || Net->GetNetVehicle() != nullptr : It->IsHidden() || It->IsDead()) || Skip(**It))
		{
			continue;
		}
		const auto Take = [&](double Time, const FVector& Normal)
		{
			if (!Met || Time < OutTime)
			{
				Met = *It;
				OutTime = Time;
				OutNormal = Normal;
			}
		};
		const double Radius = It->GetHalfWidth() + Extent.X, Half = It->GetHalfHeight() + Extent.Z;
		const FVector Off = From - It->GetPlace();
		if (Off.SizeSquared2D() < FMath::Square(Radius) && FMath::Abs(Off.Z) < Half)
		{
			if (bFromInside)
			{
				Take(0.0, Off.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector));
			}
			continue;
		}
		// the way in through the side or an end
		const double A = Way.SizeSquared2D(), B = Off.X * Way.X + Off.Y * Way.Y, C = Off.SizeSquared2D() - FMath::Square(Radius), D = B * B - A * C;
		if (const double Time = A > 0.0 && D >= 0.0 ? (-B - FMath::Sqrt(D)) / A : -1.0; Time >= 0.0 && Time <= 1.0 && FMath::Abs(Off.Z + Way.Z * Time) <= Half)
		{
			Take(Time, (Off + Way * Time).GetSafeNormal2D());
		}
		const double End = Way.Z < 0.0 ? Half : -Half;
		if (const double Time = Way.Z != 0.0 ? (End - Off.Z) / Way.Z : -1.0; Time >= 0.0 && Time <= 1.0 && (Off + Way * Time).SizeSquared2D() <= FMath::Square(Radius))
		{
			Take(Time, FVector(0.0, 0.0, FMath::Sign(End)));
		}
	}
	return Met;
}

FString ArenaDamage::GetDamageType(const AActor* DamageCauser, const FArenaHitInfo& Info)
{
	if (!Info.DamageType.IsEmpty())
	{
		return Info.DamageType;
	}
	const AArenaProjectile* Projectile = Cast<AArenaProjectile>(DamageCauser);
	const FString Kind = Projectile ? ArenaWeaponEffects::FindDamageType(Projectile->GetUE2Class()) : FString();
	return Kind.IsEmpty() ? ArenaLocalMessages::GetDamageType(Info.WeaponName, Info.bHeadshot) : Kind;
}

void ArenaDamage::StrikeWall(AActor& Wall, float Damage, float Radius, float Momentum, const FVector& Way, AController* InstigatorController, AActor& Projectile,
	const FString& WeaponName, const FString& DamageType)
{
	FArenaHitInfo Info;
	Info.WeaponName = WeaponName;
	Info.DamageType = DamageType;
	Info.HitLocation = Projectile.GetActorLocation();
	Info.Momentum = Way.GetSafeNormal() * Momentum;
	ApplyDamage(&Wall, Damage, InstigatorController, &Projectile, Info);
	if (AArenaONS_Vehicle* const Vehicle = Cast<AArenaONS_Vehicle>(&Wall); Radius > 0.f && IsValid(Vehicle) && !Vehicle->IsDestroyedVehicle())
	{
		Vehicle->HurtRiders(Info.HitLocation, Damage, Radius, Momentum, InstigatorController, &Projectile, Info);
	}
}

void ArenaDamage::ApplyRadialDamage(UWorld* World, const FVector& Origin, float Damage, float Radius, float Momentum,
	AController* InstigatorController, AActor* DamageCauser, const FString& WeaponName, float SelfDamageScale, AActor* IgnoreActor, const FString& DamageType, float OnVehicles,
	int32 SparedTeam, float Lift, AActor* Touched)
{
	if (!World || Radius <= 0.f || (Damage <= 0.f && Momentum <= 0.f))
	{
		return;
	}

	FCollisionObjectQueryParams ObjParams;
	ObjParams.AddObjectTypesToQuery(ECC_Pawn);
	ObjParams.AddObjectTypesToQuery(ECC_WorldDynamic);
	ObjParams.AddObjectTypesToQuery(ECC_PhysicsBody);
	ObjParams.AddObjectTypesToQuery(ECC_Vehicle);

	FCollisionQueryParams QP(SCENE_QUERY_STAT(ArenaRadialDamage), false);
	if (DamageCauser)
	{
		QP.AddIgnoredActor(DamageCauser);
	}
	if (IgnoreActor)
	{
		QP.AddIgnoredActor(IgnoreActor);
	}

	// (who is dead already; on servers nothing on our side does that)
	TArray<AArenaCharacter*, TInlineAllocator<8>> Bodies;
	for (TActorIterator<AArenaCharacter> It(World); It; ++It)
	{
		if (It->IsDead() && *It != IgnoreActor && !ArenaUE2World::IsUE2NetWorld(World))
		{
			Bodies.Add(*It);
		}
	}

	// (a shell in the air: it goes off, with nothing else to it)
	TArray<AArenaProjectile*, TInlineAllocator<4>> Shells;
	for (TActorIterator<AArenaProjectile> It(World); It; ++It)
	{
		if (It->IsHurtByBlasts() && *It != DamageCauser && Damage > 0.f && FVector::Dist(It->GetActorLocation(), Origin) < Radius + It->Collision->GetScaledSphereRadius())
		{
			Shells.Add(*It);
		}
	}

	TArray<FOverlapResult> Overlaps;
	World->OverlapMultiByObjectType(Overlaps, Origin, FQuat::Identity, ObjParams, FCollisionShape::MakeSphere(Radius), QP);

	// Dedupe actors, keep the component closest to the origin for each.
	TMap<AActor*, TPair<UPrimitiveComponent*, float>> Victims;
	for (const FOverlapResult& O : Overlaps)
	{
		AActor* A = O.GetActor();
		UPrimitiveComponent* C = O.GetComponent();
		if (!IsValid(A) || A == DamageCauser || A == IgnoreActor || !A->CanBeDamaged())
		{
			continue;
		}
		float Dist = -1.f;
		if (C)
		{
			FVector Closest;
			Dist = C->GetDistanceToCollision(Origin, Closest);
		}
		if (Dist < 0.f)
		{
			Dist = FVector::Dist(Origin, A->GetActorLocation());
		}
		if (TPair<UPrimitiveComponent*, float>* Existing = Victims.Find(A))
		{
			if (Dist < Existing->Value)
			{
				*Existing = TPair<UPrimitiveComponent*, float>(C, Dist);
			}
		}
		else
		{
			Victims.Add(A, TPair<UPrimitiveComponent*, float>(C, Dist));
		}
	}

	if (IsValid(Touched) && Touched != IgnoreActor && Touched->CanBeDamaged() && !Victims.Contains(Touched))
	{
		Victims.Add(Touched, TPair<UPrimitiveComponent*, float>(nullptr, Radius));
	}

	APawn* InstigatorPawn = InstigatorController ? InstigatorController->GetPawn() : nullptr;
	if (!InstigatorPawn && DamageCauser)
	{
		InstigatorPawn = DamageCauser->GetInstigator();
	}

	for (const TPair<AActor*, TPair<UPrimitiveComponent*, float>>& V : Victims)
	{
		AActor* Victim = V.Key;
		if (!IsValid(Victim))
		{
			continue;
		}

		if (SparedTeam >= 0)
		{
			const AArenaCharacter* const Who = Cast<AArenaCharacter>(Victim);
			const AArenaONS_Vehicle* const What = Cast<AArenaONS_Vehicle>(Victim);
			if ((Who && ArenaONS::TeamOfCharacter(Who) == SparedTeam) || (What && What->GetTeam() == SparedTeam))
			{
				continue;
			}
		}

		// Line of sight to the centre, then to the upper body (feet behind a ledge still get hit).
		const AArenaCharacter* const Its = Cast<AArenaCharacter>(Victim);
		const AArenaONS_Vehicle* const Vehicle = Cast<AArenaONS_Vehicle>(Victim);
		FVector Centre = Its ? Its->GetPlace() : Victim->GetActorLocation();
		FVector2D VehicleSize = FVector2D::ZeroVector; // (CollisionRadius, CollisionHeight)
		if (Vehicle)
		{
			FRotator Turn;
			UArenaScriptEffects::GetPlaceOf(*Vehicle, Centre, Turn);
			const FString Class = UArenaScriptEffects::GetClassOf(*Vehicle);
			VehicleSize = FVector2D(FCString::Atod(*ArenaSP::GetStockValue(Class, TEXT("CollisionRadius"))), FCString::Atod(*ArenaSP::GetStockValue(Class, TEXT("CollisionHeight"))))
				* ArenaUE2World::Scale;
		}
		// Whom it reaches at all is decided by that middle alone, however wide they are (see AArenaONS_Vehicle::GetBlastMiddle).
		const bool bReaches = !(Its || Vehicle || Victim->IsA<AArenaAS_Turret>()) || FVector::Dist(Vehicle ? Vehicle->GetBlastMiddle() : Centre, Origin) < Radius;
		if (!bReaches && Victim != Touched)
		{
			continue;
		}
		bool bVisible = bReaches && HasRadialLOS(World, Origin, Centre, Victim, DamageCauser);
		if (!bVisible && bReaches)
		{
			const FVector Box = Victim->GetComponentsBoundingBox().GetExtent();
			bVisible = HasRadialLOS(World, Origin, Centre + FVector(0.f, 0.f, Box.Z * 0.75f), Victim, DamageCauser);
		}
		if (!bVisible && Victim != Touched)
		{
			continue;
		}

		// UE2 Actor.HurtRadius: damageScale = 1 - max(0, (dist - CollisionRadius) / DamageRadius) with dist to the
		// victim's centre (pawns) and the push along the line from the explosion to that centre.
		const bool bSelf = InstigatorPawn && Victim == InstigatorPawn;
		float Dist = FMath::Max(0.f, V.Value.Value);
		if (const ACharacter* VictimChar = Cast<ACharacter>(Victim))
		{
			Dist = FMath::Max(0.f, FVector::Dist(Centre, Origin) - (Its ? Its->GetHalfWidth() : VictimChar->GetCapsuleComponent()->GetScaledCapsuleRadius()));
		}
		else if (const AArenaAS_Turret* Turret = Cast<AArenaAS_Turret>(Victim))
		{
			Dist = FMath::Max(0.f, FVector::Dist(Centre, Origin) - Turret->GetTurretDesc().Size.X); // (its parts reach farther)
		}
		else if (Vehicle)
		{
			Dist = FMath::Max(0.f, FVector::Dist(Centre, Origin) - VehicleSize.X);
		}
		else if (const AArenaVehicleShield* Shield = Cast<AArenaVehicleShield>(Victim))
		{
			Dist = FMath::Max(0.f, FVector::Dist(Centre, Origin) - Shield->GetSize());
		}
		float Falloff = 1.f - FMath::Min(1.f, Dist / Radius);
		if (!bVisible)
		{
			const AArenaAS_Turret* const Turret = Cast<AArenaAS_Turret>(Victim);
			const FVector2D Size = Its ? FVector2D(Its->GetHalfWidth(), Its->GetHalfHeight()) : Turret ? FVector2D(Turret->GetTurretDesc().Size) : VehicleSize;
			Falloff = FMath::Max(Falloff, float(Size.X / FMath::Max(Size.X + Size.Y, 1.0)));
		}
		if (Falloff <= 0.f)
		{
			continue;
		}

		FVector Dir = Centre - Origin;
		Dir = Dir.SizeSquared() < 1.f ? FVector::UpVector : Dir.GetSafeNormal();
		if (Lift != 1.f)
		{
			Dir = FVector(Dir.X, Dir.Y, Dir.Z * Lift).GetSafeNormal();
		}

		FArenaHitInfo Info;
		Info.WeaponName = WeaponName;
		Info.DamageType = DamageType;
		Info.bRadial = true;
		Info.bHeadshot = false;
		// Launch velocity for a standard pawn (UE2 MomentumTransfer / Mass); the pawn applies the UE2 rules.
		Info.Momentum = Dir * Momentum * Falloff;
		{
			float R = 50.f, H = 88.f;
			if (const ACharacter* VC = Cast<ACharacter>(Victim))
			{
				VC->GetCapsuleComponent()->GetScaledCapsuleSize(R, H);
				R = Its ? Its->GetHalfWidth() : R;
				H = Its ? Its->GetHalfHeight() : H;
			}
			else if (const AArenaAS_Turret* Turret = Cast<AArenaAS_Turret>(Victim))
			{
				R = float(Turret->GetTurretDesc().Size.X);
				H = float(Turret->GetTurretDesc().Size.Y);
			}
			else if (Vehicle)
			{
				R = float(VehicleSize.X);
				H = float(VehicleSize.Y);
			}
			Info.HitLocation = Centre - 0.5f * (H + R) * Dir;
		}

		float Dmg = FMath::FloorToFloat(Damage * Falloff * (Vehicle || Victim->IsA<AArenaAS_Turret>() ? OnVehicles : 1.f));
		if (bSelf)
		{
			Dmg *= SelfDamageScale;
		}

		if (Dmg > 0.f)
		{
			ApplyDamage(Victim, Dmg, InstigatorController, DamageCauser, Info);
			if (AArenaONS_Vehicle* const Hurt = Cast<AArenaONS_Vehicle>(Victim); Hurt && IsValid(Hurt) && !Hurt->IsDestroyedVehicle() && InstigatorController)
			{
				Hurt->HurtRiders(Origin, Damage, Radius, Momentum, InstigatorController, DamageCauser, Info);
			}
		}
		else if (AArenaCharacter* Char = Cast<AArenaCharacter>(Victim))
		{
			// Pure momentum (e.g. zero self damage): still push the pawn.
			if (!Char->IsDead() && !Info.Momentum.IsNearlyZero())
			{
				Char->TakeMomentumUE2(Info.Momentum, bSelf);
			}
		}
	}

	for (TActorIterator<AArenaBreakable> It(World); It && !(DamageCauser && DamageCauser->IsA<AArenaBreakable>()); ++It)
	{
		if (const float Share = It->GetShare(Origin, Radius); Share > 0.f)
		{
			It->Hurt(Damage * Share, InstigatorController);
		}
	}
	for (TActorIterator<AArenaCarryable> It(World); It; ++It)
	{
		if (const float Share = It->GetShare(Origin, Radius); Share > 0.f)
		{
			It->Push((It->GetObjectLocation() - Origin).GetSafeNormal() * (Momentum * Share));
		}
	}
	for (AArenaProjectile* const Shell : Shells)
	{
		if (IsValid(Shell) && HasRadialLOS(World, Origin, Shell->GetActorLocation(), Shell, DamageCauser))
		{
			Shell->TakeProjectileDamage(InstigatorController, false);
		}
	}
	for (AArenaCharacter* const Body : Bodies)
	{
		const FVector Place = Body->GetPlace(), Way = Place - Origin;
		if (Way.Size() < Radius + Body->GetHalfWidth() && HasRadialLOS(World, Origin, Place, Body, DamageCauser))
		{
			FArenaHitInfo Info;
			Info.WeaponName = WeaponName;
			Info.DamageType = DamageType;
			Body->StrikeBody(GetDamageType(DamageCauser, Info), Way, Place);
		}
	}
}
