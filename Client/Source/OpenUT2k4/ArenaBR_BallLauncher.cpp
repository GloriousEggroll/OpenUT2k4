#include "ArenaBR_BallLauncher.h"
#include "OpenUT2k4.h"
#include "ArenaAssets.h"
#include "ArenaCharacter.h"
#include "ArenaGameMode.h"
#include "ArenaBR_Ball.h"
#include "ArenaDamage.h"
#include "ArenaMessages.h"
#include "ArenaUE2World.h"
#include "ArenaTranslocator.h"
#include "Net/UE2ServerPlayer.h"
#include "Net/UE2ServerWorld.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Controller.h"
#include "AIController.h"
#include "GameFramework/PlayerState.h"

namespace ArenaBR
{
	constexpr double Scale = ArenaUE2World::Scale;
	/** BallTarget.MaxDist, AimCone; how far the one who is locked may get (BallLauncher.Tick). */
	constexpr double LockRange = 4000.0 * Scale, LockCone = 20.0, LoseRange = 6000.0 * Scale;
	/** BallShoot.FireRate, BallTarget.FireRate */
	constexpr float FireRate = 0.25f;
}

AArenaBR_BallLauncher::AArenaBR_BallLauncher()
{
	WeaponName = TEXT("Ball Launcher");
	Slot = 0;
	MaxAmmo = 1;
	InitialAmmo = 1;
	AmmoPickupAmount = 0;
	bInfiniteAmmo = true;
	Priority = 5.f;
	PutDownTime = 0.2f;
	WeaponColor = FLinearColor(0.85f, 0.65f, 0.2f);
	MuzzleOffset = FVector(62.f, 14.f, -12.f);

	// Fire modes only describe the weapon for HUD / bots; StartFire is overridden.
	FArenaFireMode& P = FireModes[0];
	P.FireType = EArenaFireType::Projectile;
	P.Damage = 0.f;
	P.RefireTime = ArenaBR::FireRate;
	P.AmmoPerShot = 0;
	P.Color = FLinearColor(1.f, 0.8f, 0.3f);
	P.Projectile.Speed = AArenaBR_Ball::ThrowSpeed;
	P.Projectile.MaxSpeed = AArenaBR_Ball::ThrowSpeed;
	FArenaFireMode& A = FireModes[1];
	A.FireType = EArenaFireType::Zoom;
	A.AmmoPerShot = 0;
	A.Color = FLinearColor(0.3f, 1.f, 0.5f);
}

AArenaBR_Ball* AArenaBR_BallLauncher::GetCarriedBall() const
{
	return ArenaOwner ? Cast<AArenaBR_Ball>(ArenaOwner->GetCarriedObject()) : nullptr;
}

bool AArenaBR_BallLauncher::HasAmmo() const
{
	return !bRemoving && GetCarriedBall() != nullptr;
}

bool AArenaBR_BallLauncher::HasAmmoFor(uint8 Mode) const
{
	return Mode < 2 && HasAmmo();
}

void AArenaBR_BallLauncher::StartFire(uint8 Mode)
{
	if (Mode > 1 || !bEquipped || !ArenaOwner || ArenaOwner->IsDead() || !HasAuthority())
	{
		return;
	}
	// Bots never throw by holding fire at enemies: UArenaRules_BR decides their passes and shots.
	const AController* C = GetOwnerController();
	if (!C || C->IsA<AAIController>())
	{
		return;
	}
	if (Mode == 1)
	{
		bLocking = true;
	}
	else if (!bWaitsForRelease)
	{
		ThrowPass();
	}
}

void AArenaBR_BallLauncher::StopFire(uint8 Mode)
{
	if (Mode == 1 && bLocking)
	{
		// BallTarget.bFireOnRelease
		bLocking = false;
		if (bEquipped && ArenaOwner && ArenaOwner->IsAlive() && HasAuthority() && GetWorldTime() >= NextLockTime)
		{
			NextLockTime = GetWorldTime() + ArenaBR::FireRate;
			TryLock();
		}
	}
	else if (Mode == 0)
	{
		bWaitsForRelease = false;
	}
	Super::StopFire(Mode);
}

bool AArenaBR_BallLauncher::Launch(const FVector& Velocity, AArenaCharacter* HomingTarget, bool bDrains)
{
	AArenaBR_Ball* Ball = GetCarriedBall();
	const float Now = GetWorldTime();
	if (!Ball || !ArenaOwner || Now < NextActionTime)
	{
		return false;
	}
	NextActionTime = Now + ArenaBR::FireRate;
	// BallShoot.ModeDoFire with xBombingRun.bBallDrainsTransloc (on by default): the thrower's translocator is drained
	for (AArenaWeapon* W : ArenaOwner->GetWeapons())
	{
		if (AWeap_Translocator* T = bDrains ? Cast<AWeap_Translocator>(W) : nullptr)
		{
			T->DrainCharges();
		}
	}
	PlayFireEffects(0, 1.f);
	LockedTarget.Reset();
	// (xBombFlag.Throw: whatever the start of the shot is, Drop puts the ball where its holder is)
	Ball->LaunchFrom(ArenaOwner, ArenaOwner->GetPlace(), Velocity, HomingTarget);
	// The launcher removes itself on the next tick (the ball is gone)
	return true;
}

bool AArenaBR_BallLauncher::ThrowPass()
{
	FVector Eye, Dir;
	GetAim(Eye, Dir);
	AArenaCharacter* const Target = LockedTarget.Get();
	return Launch(Dir * AArenaBR_Ball::ThrowSpeed, Target && Target->IsAlive() ? Target : nullptr, true);
}

void AArenaBR_BallLauncher::SetLockedTarget(AArenaCharacter* Target)
{
	// BallLauncher.SetPassTarget
	static const TCHAR* const Locked = TEXT("WeaponSounds.BaseGunTech.BLockOn1");
	static const TCHAR* const Lost = TEXT("WeaponSounds.BaseGunTech.BSeekLost1");
	const auto Tell = [this](const AController* To, const TCHAR* Sound)
	{
		if (To && !To->IsA<AAIController>())
		{
			ArenaMessages::PlaySound(GetWorld(), Sound, ArenaMessages::FTo::One(To));
		}
	};
	AArenaCharacter* const Before = LockedTarget.Get();
	if (Before && Before != Target)
	{
		Tell(Before->GetController(), Lost);
	}
	LockedTarget = Target;
	Tell(GetOwnerController(), Target ? Locked : Lost);
	if (Target)
	{
		Tell(Target->GetController(), Locked);
	}
}

AArenaCharacter* AArenaBR_BallLauncher::TryLock()
{
	if (!ArenaOwner)
	{
		return nullptr;
	}
	// BallTarget.DoFireEffect
	FVector Eye, Dir;
	GetAim(Eye, Dir);
	const FVector Here = ArenaOwner->GetPlace();
	const double Cone = FMath::Cos(FMath::DegreesToRadians(ArenaBR::LockCone));
	AArenaCharacter* Best = nullptr;
	double BestWeight = 0.0;
	for (TActorIterator<AArenaCharacter> It(GetWorld()); It; ++It)
	{
		AArenaCharacter* const C = *It;
		if (C == ArenaOwner || !C->IsAlive() || !C->GetPlayerState() || C->GetTeam() != ArenaOwner->GetTeam())
		{
			continue;
		}
		const FVector To = C->GetPlace() - Here;
		const double Dist = To.Size(), Dot = To.GetSafeNormal() | Dir, Weight = (1.0 - Dist / ArenaBR::LockRange) * Dot;
		FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaBRLock), false, ArenaOwner);
		Query.AddIgnoredActor(C);
		if (Dot >= Cone && Dist <= ArenaBR::LockRange && Weight > BestWeight && ArenaDamage::IsFree(GetWorld(), Here, C->GetPlace(), Query))
		{
			BestWeight = Weight;
			Best = C;
		}
	}
	SetLockedTarget(Best);
	return Best;
}

FVector AArenaBR_BallLauncher::AdjustToss(double Speed, const FVector& Start, const FVector& End)
{
	// What Controller.SuggestFallVelocity answers, measured: sideways at that speed, and up as far as full gravity wants it for that
	// time, 50 more to something higher; no faster up than that speed, all of it slowed down if it is
	const auto Suggest = [](const FVector& To, const FVector& From, double Most)
	{
		const FVector Way = To - From;
		const double Dist = Way.Size2D(), Time = FMath::Max(Dist, 1.0) / Most;
		FVector V = FVector(Way.X, Way.Y, 0.0).GetSafeNormal() * Most;
		V.Z = 0.5 * 950.0 * Time + Way.Z / Time + (Way.Z > 0.0 ? 50.0 : 0.0);
		return V.Z > Most ? V * (Most / V.Z) : V;
	};
	// Controller.AdjustToss
	FVector Out;
	if (Start.Z > End.Z + 64.0)
	{
		const FVector Flat(End.X, End.Y, Start.Z);
		const double Dist = FVector::Dist(Flat, Start);
		if (Dist < 1.0)
		{
			return FVector(0.0, 0.0, -Speed);
		}
		Speed *= Dist / FVector::Dist(End, Start);
		Out = Suggest(Flat, Start, Speed);
		Out.Z += (End.Z - Start.Z) * Out.Size2D() / Dist;
	}
	else
	{
		Out = Suggest(End, Start, Speed);
	}
	return Out.GetSafeNormal() * Speed;
}

bool AArenaBR_BallLauncher::ThrowAt(const FVector& TargetPoint)
{
	return ArenaOwner && Launch(AdjustToss(AArenaBR_Ball::ThrowSpeed / ArenaBR::Scale, ArenaOwner->GetPlace() / ArenaBR::Scale, TargetPoint / ArenaBR::Scale) * ArenaBR::Scale, nullptr, false);
}

bool AArenaBR_BallLauncher::PassTo(AArenaCharacter* Teammate)
{
	if (!Teammate || !ArenaOwner)
	{
		return false;
	}
	// BallLauncher.BotFire: half as far ahead as he goes until then
	const FVector Here = ArenaOwner->GetPlace(), There = Teammate->GetPlace();
	const FVector Ahead = There + Teammate->GetVelocity() * (0.5 * FVector::Dist(There, Here) / AArenaBR_Ball::ThrowSpeed);
	return Launch(AdjustToss(AArenaBR_Ball::ThrowSpeed / ArenaBR::Scale, Here / ArenaBR::Scale, Ahead / ArenaBR::Scale) * ArenaBR::Scale, Teammate, false);
}

AArenaBR_BallLauncher* AArenaBR_BallLauncher::GiveTo_BR(AArenaCharacter* Character)
{
	if (!Character || Character->IsDead())
	{
		return nullptr;
	}
	AArenaBR_BallLauncher* Launcher = Cast<AArenaBR_BallLauncher>(Character->FindWeapon(AArenaBR_BallLauncher::StaticClass()));
	if (!Launcher || Launcher->bRemoving)
	{
		if (Launcher)
		{
			Character->RemoveWeapon(Launcher);
		}
		Character->GiveWeapon(AArenaBR_BallLauncher::StaticClass());
		Launcher = Cast<AArenaBR_BallLauncher>(Character->FindWeapon(AArenaBR_BallLauncher::StaticClass()));
	}
	if (Launcher)
	{
		Launcher->bRemoving = false;
		Launcher->LockedTarget.Reset();
		Launcher->bLocking = false;
		// BallLauncher.BringUp: "prevent shooting ball until button is released"
		Launcher->bWaitsForRelease = Character->IsFireButtonDown(0);
		Character->SwitchToWeapon(Launcher);
		Launcher->bInHands = false;
		Launcher->TellToTake();
	}
	return Launcher;
}

void AArenaBR_BallLauncher::TellToTake() const
{
	// xBombFlag.SetHolder, BallLauncher.Tick (nothing happens for those who play here)
	const AController* const By = ArenaOwner ? ArenaOwner->GetController() : nullptr;
	if (By && !bInHands)
	{
		UE2ServerHooks::Call(*By, TEXT("ClientSetWeapon"), { ArenaMessages::FValue::Asset(TEXT("XWeapons.BallLauncher")) });
	}
}

void AArenaBR_BallLauncher::RemoveFrom(AArenaCharacter* Character)
{
	if (!Character)
	{
		return;
	}
	TArray<AArenaBR_BallLauncher*> Launchers;
	for (AArenaWeapon* W : Character->GetWeapons())
	{
		if (AArenaBR_BallLauncher* Launcher = Cast<AArenaBR_BallLauncher>(W))
		{
			Launchers.Add(Launcher);
		}
	}
	for (AArenaBR_BallLauncher* Launcher : Launchers)
	{
		if (const AUE2RemoteController* const By = Character->IsAlive() ? Cast<AUE2RemoteController>(Character->GetController()) : nullptr)
		{
			if (!Launcher->bRemoving)
			{
				// xBombFlag.ClearHolder
				Launcher->bRemoving = true;
				Launcher->GoneAt = Launcher->GetWorldTime() + 1.0;
				UE2ServerHooks::Call(*By, TEXT("ClientSwitchToBestWeapon"), {});
				if (Character->GetCurrentWeapon() == Launcher)
				{
					Character->SwitchToBestWeapon();
				}
			}
			if (Launcher->GetWorldTime() < Launcher->GoneAt)
			{
				continue;
			}
		}
		Launcher->bRemoving = true;
		Character->RemoveWeapon(Launcher);
		Launcher->Destroy();
	}
}

void AArenaBR_BallLauncher::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bRemoving && GoneAt > 0.0 && ArenaOwner && HasAuthority())
	{
		RemoveFrom(ArenaOwner);
		return;
	}
	if (!ArenaOwner || bRemoving || !HasAuthority())
	{
		return;
	}
	if (!GetCarriedBall())
	{
		RemoveFrom(ArenaOwner);
		return;
	}
	// While the ball is held nothing else may be selected
	if (ArenaOwner->IsAlive() && ArenaOwner->GetCurrentWeapon() != this)
	{
		ArenaOwner->SwitchToWeapon(this);
	}
	bWaitsForRelease = bWaitsForRelease && ArenaOwner->IsFireButtonDown(0);
	if (GetWorldTime() >= NextTestTime)
	{
		NextTestTime = GetWorldTime() + 0.5f;
		TellToTake();
		if (const AArenaCharacter* const Target = LockedTarget.Get(); LockedTarget.IsStale() || (Target && (!Target->IsAlive() || !Target->GetController()
			|| FVector::Dist(Target->GetPlace(), ArenaOwner->GetPlace()) > ArenaBR::LoseRange)))
		{
			SetLockedTarget(nullptr);
		}
	}
	// BallLauncher.ModifyPawn: HealRate 5
	constexpr float HealthMax = 100.f;
	if (ArenaOwner->IsAlive() && ArenaOwner->Health < HealthMax && ArenaOwner->GetCurrentWeapon() == this)
	{
		HealAccum += 5.f * DeltaSeconds;
		if (HealAccum > 1.f)
		{
			ArenaOwner->Health = FMath::Min(HealthMax, FMath::FloorToFloat(ArenaOwner->Health + HealAccum));
			HealAccum -= FMath::FloorToFloat(HealAccum);
		}
	}
	if (LockGlow)
	{
		LockGlow->SetVisibility(bEquipped && LockedTarget.IsValid());
	}
	if (BallGlow && bEquipped)
	{
		const float S = 0.15f + 0.01f * FMath::Sin(GetWorldTime() * 6.f);
		BallGlow->SetRelativeScale3D(FVector(S));
	}
}

void AArenaBR_BallLauncher::BuildViewModel()
{
	const FLinearColor Dark(0.1f, 0.1f, 0.12f);
	// Grip body and a short cradle with two prongs holding the ball
	AddViewPart(ArenaAssets::Cube(), FVector(26.f, 14.f, -19.f), FRotator::ZeroRotator, FVector(0.30f, 0.08f, 0.08f), WeaponColor);
	AddViewPart(ArenaAssets::Cube(), FVector(22.f, 14.f, -26.f), FRotator(15.f, 0.f, 0.f), FVector(0.06f, 0.04f, 0.12f), Dark);
	AddViewPart(ArenaAssets::Cylinder(), FVector(44.f, 14.f, -17.f), FRotator(90.f, 0.f, 0.f), FVector(0.12f, 0.12f, 0.08f), Dark);
	AddViewPart(ArenaAssets::Cube(), FVector(54.f, 6.f, -13.f), FRotator(0.f, 12.f, 0.f), FVector(0.18f, 0.02f, 0.03f), WeaponColor);
	AddViewPart(ArenaAssets::Cube(), FVector(54.f, 22.f, -13.f), FRotator(0.f, -12.f, 0.f), FVector(0.18f, 0.02f, 0.03f), WeaponColor);
	AddViewPart(ArenaAssets::Cube(), FVector(30.f, 18.5f, -16.f), FRotator::ZeroRotator, FVector(0.2f, 0.005f, 0.012f), FireModes[0].Color, true);
	BallGlow = AddViewPart(ArenaAssets::Sphere(), FVector(62.f, 14.f, -12.f), FRotator::ZeroRotator, FVector(0.15f), FLinearColor(1.f, 0.78f, 0.25f), true);
	LockGlow = AddViewPart(ArenaAssets::Sphere(), FVector(34.f, 14.f, -12.5f), FRotator::ZeroRotator, FVector(0.03f), FireModes[1].Color, true);
	if (LockGlow)
	{
		LockGlow->SetVisibility(false);
	}
}
