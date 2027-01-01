// What the special guns of vehicles shoot, and the shield of a Paladin (OnslaughtBP).
#include "ArenaVehicleShots.h"
#include "OpenUT2k4.h"
#include "ArenaBotController.h"
#include "ArenaCharacter.h"
#include "ArenaDamage.h"
#include "ArenaEmitters.h"
#include "ArenaHitBoxes.h"
#include "ArenaMessages.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaProjectileLook.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaSounds.h"
#include "ArenaSPData.h"
#include "ArenaUE2Effects.h"
#include "ArenaUE2World.h"
#include "ArenaVehicleGuns.h"
#include "ArenaWorldZones.h"
#include "Camera/CameraTypes.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SphereComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "Net/UE2ServerWorld.h"
#include "TimerManager.h"

namespace ArenaVehicleShotsLocal
{
	using ArenaUE2World::Scale;
	using EHappens = UArenaScriptEffects::EHappens;

	double Number(const FString& Class, const TCHAR* Name, double Default)
	{
		const FString Text = ArenaSP::GetStockValue(Class, Name);
		return Text.IsEmpty() ? Default : FCString::Atod(*Text);
	}

	/** Nothing of the level lies between (FastTrace). */
	bool Sees(const AActor& From, const FVector& Start, const FVector& End)
	{
		const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleShotSight), false, &From);
		return ArenaDamage::IsFree(From.GetWorld(), Start, End, Query);
	}

	bool IsInWater(const AActor& Actor)
	{
		const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(&Actor);
		const AArenaPhysicsVolume* const Volume = Zones && Zones->HasVolumes() ? Zones->GetPhysicsVolumeAt(Actor.GetActorLocation()) : nullptr;
		return Volume && Volume->bWaterVolume;
	}

	/** Vector.Normal of UE2. */
	FVector3f Normal(const FVector3f& V)
	{
		return V.SizeSquared() >= 1.e-8f ? V / V.Size() : FVector3f::ZeroVector;
	}

	void Play(const AActor& At, const TCHAR* Sound, float Volume, float Radius = 300.f)
	{
		ArenaSounds::Play(At.GetWorld(), ArenaRuntimeContent::LoadSoundByObjectPath(Sound), At.GetActorLocation(), Volume, Radius);
		UE2ServerHooks::VehicleSound(At, Sound, Volume, Radius);
	}
}
using namespace ArenaVehicleShotsLocal;

// =============================================================================================
// A Cicada's rocket
// =============================================================================================

AArenaVolleyRocket* AArenaVolleyRocket::Launch(AArenaONS_Vehicle& Vehicle, const FArenaProjectileParams& Params, const FTransform& From, AController* By, float DamageScale, const FWay& Way)
{
	AArenaVolleyRocket* const New = Vehicle.GetWorld()->SpawnActorDeferred<AArenaVolleyRocket>(StaticClass(), From, &Vehicle, &Vehicle, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!New)
	{
		return nullptr;
	}
	New->Its = Way;
	New->bFinal = !Way.Second.IsSet();
	New->Init(Params, By, DamageScale);
	// (bCollideActors False until its motor starts: only the level is in its way)
	New->Meets = New->Collision->GetCollisionResponseToChannels();
	FCollisionResponseContainer Level(ECR_Ignore);
	Level.SetResponse(ECC_WorldStatic, New->Meets.GetResponse(ECC_WorldStatic));
	New->Collision->SetCollisionResponseToChannels(Level);
	New->Movement->bRotationFollowsVelocity = false;
	New->Movement->MaxSpeed = 0.f;
	New->FinishSpawning(From);
	New->SetActorTickEnabled(true);
	New->Movement->Velocity = Way.Velocity;
	New->Motor = New->GetWorld()->GetTimeSeconds() + FMath::FRandRange(0.15, 0.3);
	const FString Class = New->GetUE2Class();
	New->Desired = float(Way.FromAxis > 0.f ? Way.FromAxis / Scale : Number(Class, TEXT("DesiredDistanceToAxis"), 250.0));
	New->Its.KillRange = float(Way.KillRange > 0.f ? Way.KillRange : Number(Class, TEXT("KillRange"), 3000.0) * Scale);
	return New;
}

void AArenaVolleyRocket::StartMotor()
{
	Collision->SetCollisionResponseToChannels(Meets);
	Movement->MaxSpeed = Params.MaxSpeed;
	Movement->Velocity = GetActorForwardVector() * Params.MaxSpeed;
	if (!bFinal)
	{
		const double Takes = FVector::Dist(Its.Target, GetActorLocation()) / Params.MaxSpeed;
		if (Sees(*this, GetActorLocation(), *Its.Second))
		{
			if (Takes < Its.SwitchTime * 0.9)
			{
				Its.Target = *Its.Second;
				bFinal = true;
			}
		}
		else if (Takes < Its.SwitchTime)
		{
			Its.SwitchTime = float(Takes * 0.9);
		}
		StartSpiral();
	}
	else if (FVector::Dist(GetActorLocation(), Its.Target) <= Its.KillRange)
	{
		State = EState::Homes;
		Next = GetWorld()->GetTimeSeconds() + 0.1;
	}
	else
	{
		StartSpiral();
	}
}

void AArenaVolleyRocket::StartSpiral()
{
	const FString Class = GetUE2Class();
	State = EState::Spirals;
	Inward = float(Number(Class, TEXT("InwardForceMag"), 25.0));
	bClockwise = FMath::FRand() > 0.5f;
	Origin = GetActorLocation();
	Axis = (Its.Target - Origin).GetSafeNormal();
	const APawn* const From = GetInstigator();
	Movement->Velocity = From ? FMath::Max(From->GetVelocity() | Axis, 0.0) * Axis : Axis * Params.Speed;
	if (IsInWater(*this))
	{
		Movement->Velocity *= 0.6;
	}
	Next = GetWorld()->GetTimeSeconds() + 0.1;
}

void AArenaVolleyRocket::Spiral()
{
	constexpr float Step = 0.1f;
	const FString Class = GetUE2Class();
	Inward += float(Number(Class, TEXT("InwardForceMagGrowthRate"), 0.0)) * Step;
	// (in numbers as small as UE2's: at first it is on its axis, and which way it leaves that is what their last digits say)
	const FVector3f Here(GetActorLocation() / Scale), Start(Origin / Scale), Along(Axis);
	const FVector3f Out = (Here - Start) - ((Here - Start) | Along) * Along, OutWay = Normal(Out);
	const FVector3f Around = float(Number(Class, TEXT("SpiralForceMag"), 800.0)) * (bClockwise ? -1.f : 1.f) * Normal(Along ^ OutWay);
	Accel = FVector(Around - Inward * (Out.Size() - Desired) * OutWay + float(Number(Class, TEXT("ForwardForceMag"), 15000.0)) * Along);
	Desired = FMath::Max(Desired - float(Number(Class, TEXT("DesiredDistanceDecayRate"), 500.0)) * Step, 0.f);
	SetActorRotation(Movement->Velocity.Rotation());
	if (!bFinal)
	{
		Its.SwitchTime -= Step;
		if (Its.SwitchTime <= 0.f)
		{
			bFinal = true;
			Its.SwitchTime = 0.f;
			Its.Target = *Its.Second;
			StartSpiral();
		}
	}
	else if (FVector::Dist(GetActorLocation(), Its.Target) <= Its.KillRange)
	{
		State = EState::Homes;
	}
}

void AArenaVolleyRocket::Home()
{
	FVector& Velocity = Movement->Velocity;
	if (First.IsZero())
	{
		First = Velocity.GetSafeNormal();
	}
	Accel = FVector::ZeroVector;
	const FVector Way = (Its.Target - GetActorLocation()).GetSafeNormal();
	if ((Way | First) > 0.0)
	{
		const double Speed = Velocity.Size();
		const FVector New = (Way * 0.5 * Speed + Velocity).GetSafeNormal();
		Velocity = Speed * New;
		Accel = 5.0 * New;
	}
	SetActorRotation(Velocity.Rotation());
}

void AArenaVolleyRocket::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bExploded)
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	if (State == EState::Thrown)
	{
		if (Look ? Look->HasMotorStarted() : Now >= Motor)
		{
			StartMotor();
		}
		return;
	}
	while (Now >= Next)
	{
		Next += 0.1;
		State == EState::Spirals ? Spiral() : Home();
	}
	Movement->Velocity = (Movement->Velocity + Accel * (Scale * DeltaSeconds)).GetClampedToMaxSize(Params.MaxSpeed);
}

// =============================================================================================
// A Paladin's ball
// =============================================================================================

void AArenaTankBall::BeginPlay()
{
	Super::BeginPlay();
	GetWorldTimerManager().ClearTimer(KindTimer); // (its PostBeginPlay leaves out that of ShockProjectile: it does not grow)
}

void AArenaTankBall::Explode(const FVector& HitLocation, const FVector& HitNormal, AActor* DirectHitActor, bool bWall)
{
	if (bExploded)
	{
		return;
	}
	if (const AArenaVehicleShield* const Shield = Cast<AArenaVehicleShield>(DirectHitActor); Shield && Shield->GetVehicle() && Shield->GetVehicle() == GetInstigator())
	{
		// ProximityExplode
		bExploded = true;
		Play(*this, TEXT("ONSBPSounds.ShockTank.ShockBallExplosion"), 1.f, 800.f);
		Shield->GetVehicle()->BlastAround(Shield->GetGun(), InstigatorController.Get());
		Destroy();
		return;
	}
	AActor* Wall = nullptr;
	const FVector Way = Movement->Velocity.GetSafeNormal();
	if (ArenaHitBoxes::IsWall(DirectHitActor))
	{
		// HitWall
		Wall = DirectHitActor;
		ArenaDamage::StrikeWall(*Wall, Params.Damage * DamageScale, Params.DamageRadius, Params.Momentum, Way, InstigatorController.Get(), *this, Params.WeaponName);
	}
	bExploded = true;
	const FVector N = HitNormal.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector), At = HitLocation + N * 4.f;
	Show(EHappens::Combo, At, N, DirectHitActor);
	ArenaDamage::ApplyRadialDamage(GetWorld(), At, Params.ComboDamage * DamageScale, Params.ComboRadius, Params.ComboMomentum, InstigatorController.Get(), this, Params.WeaponName, 1.f, Wall, Params.ComboType);
	Destroy();
}

// =============================================================================================
// A Cicada's decoy
// =============================================================================================

void AArenaDecoy::Explode(const FVector& HitLocation, const FVector& HitNormal, AActor* DirectHitActor, bool bWall)
{
	if (bExploded)
	{
		return;
	}
	bExploded = true;
	if (ArenaHitBoxes::IsWall(DirectHitActor))
	{
		// (Projectile.HitWall)
		FArenaHitInfo Info;
		Info.WeaponName = Params.WeaponName;
		Info.HitLocation = HitLocation;
		Info.Momentum = Movement->Velocity.GetSafeNormal() * Params.Momentum;
		ArenaDamage::ApplyDamage(DirectHitActor, Params.Damage * DamageScale, InstigatorController.Get(), this, Info);
	}
	Destroy();
}

void AArenaDecoy::OnCollisionHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	if (OtherActor != this && OtherActor != GetInstigator())
	{
		Explode(Hit.Location, Hit.ImpactNormal, OtherActor, true);
	}
}

void AArenaDecoy::OnCollisionOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult)
{
	if (OtherActor && OtherActor != GetInstigator() && !IsInGrace(OtherActor) && (OtherActor->IsA<APawn>() || ArenaHitBoxes::IsWall(OtherActor)))
	{
		Explode(GetActorLocation(), (GetActorLocation() - OtherActor->GetActorLocation()).GetSafeNormal(), OtherActor);
	}
}

void AArenaDecoy::LifeSpanExpired()
{
	bExploded = true;
	Destroy();
}

AArenaDecoy* AArenaDecoy::Find(const AArenaONS_Vehicle& Vehicle, const AActor& Missile)
{
	AArenaDecoy* Best = nullptr;
	for (TActorIterator<AArenaDecoy> It(Vehicle.GetWorld()); It; ++It)
	{
		if (It->GetOwner() == &Vehicle && !It->bExploded && (!Best || It->SpawnTime > Best->SpawnTime)
			&& FVector::Dist(Missile.GetActorLocation(), It->GetActorLocation()) <= Number(It->GetUE2Class(), TEXT("DecoyRange"), 2048.0) * Scale)
		{
			Best = *It;
		}
	}
	return Best;
}

// =============================================================================================
// The shells of an SPMA
// =============================================================================================

void AArenaMortarShell::BeginPlay()
{
	Super::BeginPlay();
	SetActorTickEnabled(true);
}

bool AArenaMortarShell::IsFoe(const AController* Who) const
{
	const AController* const Its = InstigatorController.Get();
	const int32 Team = ArenaONS::TeamOfController(Its);
	return !Who || !Its || (Who != Its && (Team < 0 || ArenaONS::TeamOfController(Who) != Team));
}

void AArenaMortarShell::SplitIn(float Seconds)
{
	if (Seconds > 0.f)
	{
		GetWorldTimerManager().SetTimer(SplitTimer, this, &AArenaMortarShell::Split, Seconds, false);
	}
}

void AArenaMortarShell::Split()
{
	if (bExploded)
	{
		return;
	}
	Play(*this, TEXT("ONSBPSounds.Artillery.ShellBrakingExplode"), float(Number(GetUE2Class(), TEXT("TransientSoundVolume"), 0.3)));
	UArenaScriptEffects::SpawnAt(this, TEXT("OnslaughtBP.ONSArtilleryShellSplit"), GetActorLocation(), GetActorRotation(), GetInstigator());
	FArenaProjectileParams Small = Params;
	if (FArenaProjectileParams Read; ReadClass(TEXT("OnslaughtBP.ONSArtilleryShellSmall"), Read))
	{
		Small = Read;
		Small.WeaponName = Params.WeaponName;
		Small.GravityScale = Params.GravityScale;
		Small.bNoTerminalVelocity = Small.bProjTarget = Small.bIgnoreInstigator = true;
	}
	for (int32 i = 0; i < 5; ++i)
	{
		const FTransform Place(GetActorRotation(), GetActorLocation());
		if (AArenaMortarShell* const New = GetWorld()->SpawnActorDeferred<AArenaMortarShell>(StaticClass(), Place, this, GetInstigator(), ESpawnActorCollisionHandlingMethod::AlwaysSpawn))
		{
			New->Init(Small, InstigatorController.Get(), DamageScale);
			New->FinishSpawning(Place);
			New->Movement->Velocity = Movement->Velocity + FMath::VRand() * 500.0 * Scale;
		}
	}
	AirBurst(); // (it is gone, and that is the way it goes: Destroyed)
}

void AArenaMortarShell::AirBurst()
{
	if (bExploded)
	{
		return;
	}
	bExploded = true;
	const FVector At = GetActorLocation();
	Show(EHappens::Gone, At, FVector::UpVector);
	HurtRadiusAt(At, FVector::UpVector, Params.Damage * DamageScale, Params.DamageRadius, Params.Momentum, Params.WeaponName, false);
	Destroy();
}

void AArenaMortarShell::TakeProjectileDamage(AController* DamageInstigator, bool bShockBeam)
{
	if (IsFoe(DamageInstigator))
	{
		AirBurst();
	}
}

void AArenaMortarShell::OnCollisionOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult)
{
	if (!Cast<AArenaMortarShell>(OtherActor))
	{
		Super::OnCollisionOverlap(OverlappedComp, OtherActor, OtherComp, OtherBodyIndex, bFromSweep, SweepResult);
	}
}

void AArenaMortarShell::LifeSpanExpired()
{
	AirBurst();
}

void AArenaMortarShell::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bExploded && !Movement->Velocity.IsNearlyZero() && Movement->IsComponentTickEnabled())
	{
		SetActorRotation(Movement->Velocity.Rotation()); // (bOrientToVelocity)
	}
}

// =============================================================================================
// The camera of an SPMA
// =============================================================================================

void AArenaMortarCamera::Belong(AArenaONS_Vehicle& InVehicle, int32 InGun)
{
	Vehicle = &InVehicle;
	Gun = InGun;
	Team = InVehicle.GetTeam();
	Stay = GetActorLocation();
}

void AArenaMortarCamera::AddValues(UArenaScriptEffects::FActor& Its) const
{
	Its.Values.Emplace(TEXT("bShotDown"), bShotDown ? TEXT("True") : TEXT("False"));
	Its.Values.Emplace(TEXT("TeamNum"), FString::FromInt(Team));
}

void AArenaMortarCamera::Deploy()
{
	if (bDeployed || bShotDown || bExploded)
	{
		return;
	}
	const UWorld* const World = GetWorld();
	bDeployed = true;
	Since = World->GetTimeSeconds();
	const AArenaBotController* const Bot = Cast<AArenaBotController>(InstigatorController.Get());
	NextCall = Since + 2.0 + (7.0 - (Bot ? Bot->GetSkill() : 4.0));
	Stay = GetActorLocation();
	Movement->StopMovementImmediately();
	Movement->ProjectileGravityScale = 0.f;
	Movement->bRotationFollowsVelocity = false;
	Movement->SetComponentTickEnabled(false);
	if (Look)
	{
		Look->PlayAnim(TEXT("Deploy"), false);
		AArenaEmitter* New = nullptr;
		const TCHAR* const Bones[] = { TEXT("BoosterRight"), TEXT("BoosterLeft"), TEXT("BoosterTop"), TEXT("BoosterBottom") };
		USkinnedMeshComponent* const Body = Cast<USkinnedMeshComponent>(Look->GetMesh());
		for (const TCHAR* const Bone : Bones)
		{
			const FName At = Body ? ArenaRuntimeSkeletal::FindBone(*Body, FName(Bone)) : NAME_None;
			New = At.IsNone() ? nullptr : ArenaUE2Effects::SpawnEmitter(GetWorld(), Team == 0 ? TEXT("OnslaughtBP.ONSArtilleryCamThrusterRed") : TEXT("OnslaughtBP.ONSArtilleryCamThrusterBlue"),
				Body->GetSocketLocation(At), Body->GetSocketRotation(At), 0.f);
			if (New)
			{
				New->AttachToComponent(Body, FAttachmentTransformRules::SnapToTargetNotIncludingScale, At);
				Thrusters.Add(New);
			}
		}
	}
	AArenaAmbientSound::FHum Now;
	Now.Sound = TEXT("ONSBPSounds.Artillery.CameraAmbient");
	Now.Volume = int32(Number(GetUE2Class(), TEXT("SoundVolume"), 255.0));
	Now.Radius = float(Number(GetUE2Class(), TEXT("SoundRadius"), 100.0));
	AArenaAmbientSound::Play(Hum, *GetRootComponent(), Now);

	const APlayerController* const Player = Cast<APlayerController>(InstigatorController.Get());
	UArenaScriptEffects* const Effects = Player && Player->IsLocalController() ? UArenaScriptEffects::Get(this) : nullptr;
	if (Effects && Vehicle.IsValid())
	{
		UArenaScriptEffects::FActor Its;
		Its.Class = TEXT("OnslaughtBP.ONSMortarTargetBeam");
		Its.Location = GetActorLocation();
		Its.bAsGame = true;
		FVector Home;
		FRotator Turn;
		UArenaScriptEffects::GetPlaceOf(*Vehicle, Home, Turn);
		Effects->Keep(Its, Marker, [Me = TWeakObjectPtr<AArenaMortarCamera>(this), Home](FArenaKeptEffect& Out)
		{
			const FArenaVehicleGunState* const State = Me.IsValid() && Me->Vehicle.IsValid() ? Me->Vehicle->GetGunState(Me->Gun) : nullptr;
			if (!State)
			{
				return false;
			}
			Out.Places.Emplace(TEXT("TargetLocation"), State->Mark);
			Out.Places.Emplace(TEXT("ArtilleryLocation"), Home);
			Out.Calls.Emplace(TEXT("SetStatus"), State->bCanHit);
			return true;
		});
	}
}

void AArenaMortarCamera::DeployForBot(AActor& Target)
{
	if (Movement->Velocity.Z > 0.0)
	{
		return;
	}
	const FVector Here = GetActorLocation();
	if (Highest < -1.e29)
	{
		Highest = Here.Z;
		Share = FMath::FRand();
		Share = Share < 0.5 ? 1.0 : Share;
	}
	if (Here.Z - TargetZ <= (0.2 + 0.8 * Share) * (Highest - TargetZ) && Sees(*this, Here, Target.GetActorLocation()))
	{
		Deploy();
	}
}

void AArenaMortarCamera::LetGo()
{
	if (AArenaONS_Vehicle* const Its = Vehicle.Get())
	{
		Its->LoseCamera(*this, Gun);
	}
}

void AArenaMortarCamera::ShotDown()
{
	if (bShotDown || bExploded)
	{
		return;
	}
	bShotDown = true;
	if (AArenaONS_Vehicle* const Its = Vehicle.Get())
	{
		Its->LoseCamera(*this, Gun);
	}
	Play(*this, TEXT("ONSBPSounds.Artillery.CameraShotDown"), 1.5f);
	// (PHYS_Falling)
	Movement->SetComponentTickEnabled(true);
	Movement->SetUpdatedComponent(Collision);
	Movement->ProjectileGravityScale = Params.GravityScale;
	SetLifeSpan(GetLifeSpan() > 0.f ? FMath::Min(GetLifeSpan(), 5.f) : 5.f);
}

void AArenaMortarCamera::AirBurst()
{
	if (bExploded)
	{
		return;
	}
	if (bShotDown)
	{
		Super::AirBurst();
		return;
	}
	bExploded = true;
	Show(EHappens::Gone, GetActorLocation(), FVector::UpVector);
	Destroy();
}

void AArenaMortarCamera::Explode(const FVector& HitLocation, const FVector& HitNormal, AActor* DirectHitActor, bool bWall)
{
	if (bExploded)
	{
		return;
	}
	if (bShotDown)
	{
		Super::Explode(HitLocation, HitNormal, DirectHitActor, bWall);
		return;
	}
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("Mortar camera ends at %s on %s (wall %d), %.2f s old, from %s"), *HitLocation.ToCompactString(), *GetNameSafe(DirectHitActor), bWall, GetGameTimeSinceCreation(),
		Vehicle.IsValid() ? *Vehicle->GetActorLocation().ToCompactString() : TEXT("nothing"));
	bExploded = true;
	Show(bWall ? EHappens::Wall : EHappens::Touch, HitLocation, HitNormal.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector), DirectHitActor);
	Destroy();
}

void AArenaMortarCamera::TakeProjectileDamage(AController* DamageInstigator, bool bShockBeam)
{
	if (IsFoe(DamageInstigator))
	{
		ShotDown();
	}
}

void AArenaMortarCamera::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bExploded)
	{
		return;
	}
	if (IsInWater(*this))
	{
		Explode(GetActorLocation(), FVector::UpVector, nullptr, true); // (PhysicsVolumeChange)
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	AArenaONS_Vehicle* const Its = Vehicle.Get();
	if (!bShotDown && (!Its || Its->IsDestroyedVehicle() || !Its->HasDriver()))
	{
		ShotDown();
	}
	if (bDeployed && Now < Since + 2.0)
	{
		// (DesiredRotation, RotationRate)
		const double Step = 15000.0 * 360.0 / 65536.0 * DeltaSeconds;
		const auto To = [Step](double From, double Goal) { return From + FMath::Clamp(FRotator::NormalizeAxis(Goal - From), -Step, Step); };
		const FRotator Turn = GetActorRotation();
		SetActorRotation(FRotator(To(Turn.Pitch, -90.0), To(Turn.Yaw, 0.0), To(Turn.Roll, 0.0)));
	}
	if (bShotDown)
	{
		return;
	}
	const APlayerController* const Player = Cast<APlayerController>(InstigatorController.Get());
	if (Now >= NextWords)
	{
		NextWords = Now + 2.0;
		if (Player && Player->IsLocalController() && Player->GetViewTarget() == this)
		{
			ArenaMessages::Send(GetWorld(), TEXT("Onslaught.ONSOnslaughtMessage"), bDeployed ? 33 : 34, nullptr, nullptr, ArenaMessages::FValue(), ArenaMessages::FTo::One(Player));
		}
	}
	if (!bDeployed)
	{
		if (AActor* const Target = InstigatorController.IsValid() && InstigatorController->IsA<AArenaBotController>() ? Its->GetAITarget() : nullptr)
		{
			DeployForBot(*Target);
		}
	}
	else if (Now >= NextCall)
	{
		// (those who have nobody in sight shoot at it)
		NextCall = Now + 1.0;
		for (TActorIterator<AArenaBotController> It(GetWorld()); It; ++It)
		{
			const APawn* const Body = It->GetPawn();
			if (Body && IsFoe(*It) && !It->IsBotFiring() && !It->IsEnemyVisible() && Sees(*Body, Body->GetPawnViewLocation(), GetActorLocation()))
			{
				It->SetShootTarget(this, 2.f);
				if (FMath::FRand() < 0.5f)
				{
					break;
				}
			}
		}
	}
}

FVector ArenaMortar::GetView(const AActor& Camera, const FRotator& Look)
{
	const FVector Here = Camera.GetActorLocation(), Place = Here + Look.RotateVector(FVector(-800.0, 0.0, 300.0) * Scale);
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaMortarCamera), false, &Camera);
	FHitResult Hit;
	return ArenaDamage::TraceBox(Camera.GetWorld(), Here, Place, FVector(10.0 * Scale), Query, Hit) ? FVector(Hit.Location) : Place;
}

void AArenaMortarCamera::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	// SpecialCalcView, seen from behind as from any vehicle (Vehicle.PointOfView)
	const APlayerController* const Player = Cast<APlayerController>(InstigatorController.Get());
	const FRotator Turn = Player ? Player->GetControlRotation() : GetActorRotation();
	OutResult.Location = ArenaMortar::GetView(*this, Turn);
	OutResult.Rotation = Turn;
}

void AArenaMortarCamera::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UArenaScriptEffects* const Effects = Marker != 0 ? UArenaScriptEffects::Get(this) : nullptr)
	{
		Effects->Drop(Marker);
	}
	for (const TWeakObjectPtr<AActor>& Thruster : Thrusters)
	{
		if (Thruster.IsValid())
		{
			Thruster->Destroy();
		}
	}
	if (EndPlayReason == EEndPlayReason::Destroyed)
	{
		LetGo();
		if (APlayerController* const Player = Cast<APlayerController>(InstigatorController.Get()); Player && Player->IsLocalController() && Player->GetPawn() && Player->GetViewTarget() == this)
		{
			Player->SetViewTarget(Player->GetPawn());
		}
	}
	Super::EndPlay(EndPlayReason);
}

// =============================================================================================
// The shield of a Paladin
// =============================================================================================

AArenaVehicleShield::AArenaVehicleShield()
{
	Wall = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Wall"));
	RootComponent = Wall;
	Wall->SetMobility(EComponentMobility::Movable);
	Wall->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Wall->SetVisibility(false);
	Wall->SetCastShadow(false);
}

AArenaVehicleShield* AArenaVehicleShield::Make(AArenaONS_Vehicle& Vehicle, int32 Gun, USceneComponent& On)
{
	const FString Class = TEXT("OnslaughtBP.ONSShockTankShield");
	UStaticMesh* const Mesh = ArenaRuntimeContent::LoadStaticMeshByObjectPath(TEXT("AW-2k4XP.Weapons.ShockShield"));
	if (!Mesh)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.Owner = &Vehicle;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AArenaVehicleShield* const New = Vehicle.GetWorld()->SpawnActor<AArenaVehicleShield>(StaticClass(), On.GetComponentTransform(), Params);
	if (New)
	{
		New->Vehicle = &Vehicle;
		New->Gun = Gun;
		New->Size = float(Number(Class, TEXT("CollisionRadius"), 650.0) * Scale);
		New->Wall->SetStaticMesh(Mesh);
		ArenaHitBoxes::MeetShots(*New->Wall);
		New->Wall->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		New->AttachToComponent(&On, FAttachmentTransformRules::SnapToTargetNotIncludingScale, ArenaRuntimeSkeletal::FindBone(On, TEXT("ElectroGun")));
		const FString Drawn = ArenaSP::GetStockValue(Class, TEXT("DrawScale3D"));
		const auto Axis = [&Drawn](const TCHAR* Key) { const FString Text = ArenaSP::StructField(Drawn, Key); return Text.IsEmpty() ? 1.0 : FCString::Atod(*Text); };
		New->SetActorScale3D(FVector(Axis(TEXT("X")), Axis(TEXT("Y")), Axis(TEXT("Z"))));
	}
	return New;
}

void AArenaVehicleShield::Raise(bool bNow)
{
	bUp = bNow;
	Wall->SetCollisionEnabled(bUp ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
}

bool AArenaVehicleShield::IsBetween(const FVector& From, const FVector& To) const
{
	FHitResult Hit;
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleShield), true);
	return bUp && Wall->LineTraceComponent(Hit, From, To, Query);
}

float AArenaVehicleShield::TakeDamage(float DamageAmount, FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser)
{
	AArenaONS_Vehicle* const Its = Vehicle.Get();
	return bUp && Its ? Its->HitShield(Gun, DamageAmount, EventInstigator) : 0.f;
}
