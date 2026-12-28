#include "ArenaBeams.h"
#include "ArenaBakedLight.h"
#include "ArenaCharacter.h"
#include "ArenaEmitters.h"
#include "ArenaMover.h"
#include "ArenaScriptEffects.h"
#include "ArenaUE2Effects.h"
#include "ArenaUE2World.h"
#include "ArenaWeapon.h"
#include "ArenaWeaponEffects.h"
#include "OpenUT2k4.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"

namespace ArenaBeamsLocal
{
	constexpr double S = ArenaUE2World::Scale;

	/** Actor.EffectIsRelevant: whether to spawn something at a place that is worth it up to so many units from the viewer. */
	bool IsRelevant(const UWorld* World, const FVector& Place, const AArenaCharacter* Shooter, bool bOwn, bool bNet, double Units)
	{
		if (bNet && bOwn)
		{
			return true;
		}
		if (bNet && !(Shooter && Shooter->WasRecentlyRendered(3.f)))
		{
			return false;
		}
		const APlayerController* Player = World->GetFirstPlayerController();
		const APlayerCameraManager* Camera = Player ? Player->PlayerCameraManager.Get() : nullptr;
		if (!Camera)
		{
			return false;
		}
		const FVector Way = Place - Camera->GetCameraLocation();
		const bool bBehind = !bOwn && (Way | Camera->GetCameraRotation().Vector()) < 0.0;
		return Way.SizeSquared() < FMath::Square((bBehind ? 1600.0 : Units) * S);
	}
}

// =================================================================================================
// Shock beams
// =================================================================================================

FVector ArenaBeams::GetStart(const AArenaCharacter& Shooter, const FVector& End, bool bFromEyes)
{
	using namespace ArenaBeamsLocal;
	if (Shooter.IsViewedInFirstPerson())
	{
		const AArenaWeapon* Weapon = Shooter.GetCurrentWeapon();
		return Weapon ? Weapon->GetEffectStart() : Shooter.GetActorLocation();
	}
	const USkeletalMeshComponent* Gun = Shooter.GetThirdPersonWeapon();
	if (FVector Tip; Gun && Gun->WasRecentlyRendered(1.f) && Shooter.GetThirdPersonMuzzle(Tip))
	{
		return Tip;
	}
	const FVector Here = Shooter.GetActorLocation();
	return Here + FVector(0.0, 0.0, bFromEyes ? Shooter.BaseEyeHeight : 0.0) + (End - Here).GetSafeNormal() * 25.0 * S;
}

bool ArenaBeams::Shoot(UWorld* World, const FString& Class, const FShot& Shot)
{
	using namespace ArenaBeamsLocal;
	FArenaUE2ActorDesc Desc;
	if (!World || Class.IsEmpty() || !ArenaUE2Effects::GetAnyClassDesc(Class, Desc))
	{
		return false;
	}
	const bool bFirstPerson = Shot.Shooter && Shot.Shooter->IsViewedInFirstPerson();
	const FVector Start = Shot.Shooter ? GetStart(*Shot.Shooter, Shot.End) : Shot.Start;
	const auto Beam = [&](const FString& Its)
	{
		AArenaEmitter* E = Its.IsEmpty() ? nullptr : ArenaUE2Effects::SpawnEmitter(World, Its, Start, (Shot.End - Start).Rotation());
		if (E)
		{
			E->SetEnd(Shot.End);
		}
		return E != nullptr;
	};
	if (!Beam(Class))
	{
		return false;
	}
	if (const FString Flash = Desc.Props.Str(bFirstPerson ? TEXT("MuzFlashClass") : TEXT("MuzFlash3Class")); Shot.Shooter && !Flash.IsEmpty())
	{
		ArenaUE2Effects::SpawnEmitter(World, Flash, Start, FRotator::ZeroRotator);
	}
	const bool bRed = Desc.IsA(TEXT("SuperShockBeamEffect"));
	const FVector Hit = Shot.End + Shot.Normal * 2.0 * S;
	if (!Shot.Normal.IsNearlyZero() && IsRelevant(World, Hit, Shot.Shooter, Shot.bOwn, Shot.bNet, 3000.0))
	{
		const FRotator Out = Shot.Normal.Rotation();
		ArenaUE2Effects::SpawnEmitter(World, bRed ? TEXT("XEffects.ShockImpactFlareB") : TEXT("XEffects.ShockImpactFlare"), Hit, Out);
		ArenaUE2Effects::SpawnEmitter(World, bRed ? TEXT("XEffects.ShockImpactRingB") : TEXT("XEffects.ShockImpactRing"), Hit, Out);
		UArenaScriptEffects::SpawnAt(World, TEXT("XEffects.ShockImpactScorch"), Hit, (-Shot.Normal).Rotation());
		ArenaUE2Effects::SpawnEmitter(World, bRed ? TEXT("XEffects.ShockExplosionCoreB") : TEXT("XEffects.ShockExplosionCore"), bRed ? Hit : Hit + Shot.Normal * 8.0 * S, Out);
	}
	if (bFirstPerson || FVector::DistSquared(Start, Shot.End) > FMath::Square(40.0 * S))
	{
		Beam(Desc.Props.Str(TEXT("CoilClass")));
	}
	// the red and the blue one are drawn twice
	if (bRed || Desc.IsA(TEXT("BlueSuperShockBeam")))
	{
		Beam(bRed ? TEXT("XWeapons.ExtraRedBeam") : TEXT("XWeapons.ExtraBlueBeam"));
	}
	return true;
}

bool ArenaBeams::Shoot(const AArenaWeapon& Weapon, uint8 Mode, const FHitResult* Hit, const FVector& End, const FVector* ThrownBackAt)
{
	const AArenaCharacter* Pawn = Weapon.GetArenaOwner();
	const ArenaWeaponEffects::FRules* Rules = Pawn && Mode < 2 && ArenaUE2Effects::IsAvailable() ? ArenaWeaponEffects::FindRules(Weapon) : nullptr;
	if (!Rules || !Rules->Modes[Mode].IsA(TEXT("ShockBeamFire")))
	{
		return false;
	}
	FShot Shot;
	Shot.End = End;
	if (const AActor* Other = Hit ? Hit->GetActor() : nullptr; Hit && (!Other || Other->IsRootComponentStatic() || Other->IsA<AArenaMover>()))
	{
		Shot.Normal = Hit->ImpactNormal;
	}
	Shot.Start = ThrownBackAt ? *ThrownBackAt : End;
	Shot.Shooter = ThrownBackAt ? nullptr : Pawn;
	Shot.bOwn = !ThrownBackAt && Pawn->IsPlayerControlled() && Pawn->IsLocallyControlled();
	const bool bBlue = Rules->Modes[Mode].IsA(TEXT("SuperShockBeamFire")) && Pawn->GetTeam() == 1;
	return Shoot(Weapon.GetWorld(), bBlue ? FString(TEXT("XWeapons.BlueSuperShockBeam")) : Rules->Modes[Mode].Beam, Shot);
}

// =================================================================================================
// The link gun's beam
// =================================================================================================

FArenaParticleParams* AArenaLinkBeam::FPart::Params() const
{
	AArenaEmitter* E = Emitter.Get();
	return E ? E->GetEmitterParams(0) : nullptr;
}

void AArenaLinkBeam::FPart::Destroy()
{
	if (AArenaEmitter* E = Emitter.Get())
	{
		E->Destroy();
	}
	Emitter = nullptr;
}

AArenaLinkBeam::AArenaLinkBeam()
{
	// after the camera and the guns
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

AArenaLinkBeam::FPart AArenaLinkBeam::Spawn(const FString& Class, const FString& Its)
{
	FPart Part;
	AArenaEmitter* E = ArenaUE2Effects::SpawnEmitter(GetWorld(), Class, GetActorLocation(), GetActorRotation(), 0.f, Its);
	if (const FArenaParticleParams* Params = E ? E->GetEmitterParams(0) : nullptr)
	{
		E->SetOwner(this);
		E->SetOnGun(false);
		E->AddTickPrerequisiteActor(this);
		Part.Emitter = E;
		Part.Class = MakeShared<const FArenaParticleParams>(*Params);
	}
	return Part;
}

AArenaLinkBeam* AArenaLinkBeam::Make(UWorld* World, const FString& Class, FAsk&& Ask)
{
	FArenaUE2ActorDesc Desc;
	if (!World || Class.IsEmpty() || !ArenaUE2Effects::GetAnyClassDesc(Class, Desc) || !Desc.IsA(TEXT("LinkBeamEffect")))
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Params.ObjectFlags |= RF_Transient;
	AArenaLinkBeam* New = World->SpawnActor<AArenaLinkBeam>(AArenaLinkBeam::StaticClass(), FTransform::Identity, Params);
	if (!New)
	{
		return nullptr;
	}
	New->Beam = New->Spawn(Class);
	if (!New->Beam || New->Beam.Class->Kind != FArenaParticleParams::EKind::Ray)
	{
		New->Destroy();
		return nullptr;
	}
	New->Ask = MoveTemp(Ask);
	New->Swing = Desc.Props.Num(TEXT("mWaveAmplitude"));
	New->Light = ArenaUE2Looks::ReadLight(Desc.Props);
	return New;
}

void AArenaLinkBeam::Adjust(const FState& Now)
{
	Links = Now.Links;
	Color = Now.Color;
	const double Scale = ArenaWeaponEffects::LinkScale(Links);
	Skin = FString::Printf(TEXT("XEffectMat.Link.LinkBeam%sFB"), Color == 1 ? TEXT("Red") : Color == 2 ? TEXT("Blue") : Links > 0 ? TEXT("Yellow") : TEXT("Green"));
	if (FArenaParticleParams* P = Beam.Params())
	{
		const double Times = Scale * 0.6 + 1.0;
		P->StartSizeMin = P->StartSizeMax = Beam.Class->StartSizeMin * Times;
		P->Old->WaveSpeed = float(Beam.Class->Old->WaveSpeed * Times);
		Beam.Emitter->SetSkin(Skin);
	}
	Light.Hue = Color == 1 ? 0.f : Color == 2 ? 160.f : Links > 0 ? 40.f : 100.f;
	Light.Brightness = float(180.0 + 40.0 * Scale);
	Light.Radius = float(6.0 + 3.0 * Scale);
	NumChildren = FMath::Min(Links + 1, int32(UE_ARRAY_COUNT(Children)));
	for (int32 i = 0; i < UE_ARRAY_COUNT(Children); ++i)
	{
		FPart& Child = Children[i];
		if (i >= NumChildren)
		{
			Child.Destroy();
			continue;
		}
		if (!Child)
		{
			Child = Spawn(TEXT("XWeapons.LinkBeamChild"));
		}
		if (FArenaParticleParams* P = Child.Params())
		{
			P->StartSizeMin = P->StartSizeMax = FVector(2.0 + 4.0 * (NumChildren - i));
		}
	}
	if (FArenaParticleParams* P = Sparks.Params())
	{
		// LinkSparks.SetLinkStatus
		P->StartSizeMin = Sparks.Class->StartSizeMin * (Scale + 1.0);
		P->StartSizeMax = Sparks.Class->StartSizeMax * (Scale + 1.0);
		P->Old->Speed = Sparks.Class->Old->Speed * (Scale * 0.7 + 1.0);
		P->LifetimeRange = FVector2D(Sparks.Class->LifetimeRange.X * (Scale + 1.0));
		Sparks.Emitter->SetRate(Sparks.Class->Old->Rate.X * (Scale + 1.0));
		Sparks.Emitter->SetSkin(Links == 0 ? TEXT("XEffectMat.Link.link_spark_green") : TEXT("XEffectMat.Link.link_spark_yellow"));
		Sparks.Emitter->SetActorHiddenInGame(Color > 0);
		SparksLight.Hue = Light.Hue;
		SparksLight.Brightness = Light.Brightness;
		SparksLight.Radius = Light.Radius - 3.f;
	}
	if (FArenaParticleParams* P = Flash.Params())
	{
		// (both ends of the range get the size of the lower one)
		P->StartSizeMin = P->StartSizeMax = Flash.Class->StartSizeMin * (Scale * 0.5 + 1.0);
		Flash.Emitter->SetSkin(ArenaWeaponEffects::LinkBeamSkin(Links, Color));
	}
	if (Color > 0 && Now.Linked && !Sphere)
	{
		Sphere = Spawn(TEXT("XEffects.LinkProtSphere"), Color == 2 ? TEXT("XEffectMat.Link.link_muz_blue") : FString());
	}
}

void AArenaLinkBeam::Shine(const FArenaUE2Light& Its, const FVector& Place, FName Slot)
{
	if (UArenaBakedLightSubsystem* Lights = UArenaBakedLightSubsystem::IsActive(GetWorld()) ? UArenaBakedLightSubsystem::Get(this) : nullptr)
	{
		FArenaUE2Light Now = Its;
		Now.Life = 0.1f; // (the next frame lights it again)
		Lights->AddLight(Now, Place, Slot == TEXT("Beam") ? GetRootComponent() : Sparks.Emitter->GetRootComponent(), Slot);
	}
}

void AArenaLinkBeam::Tick(float DeltaSeconds)
{
	using namespace ArenaBeamsLocal;
	Super::Tick(DeltaSeconds);
	FState Now;
	if (!Ask || !Ask(Now))
	{
		Destroy();
		return;
	}
	AArenaCharacter* Holder = Now.Holder;
	const bool bFirstPerson = Holder && Holder->IsViewedInFirstPerson();
	const AArenaWeapon* Weapon = bFirstPerson ? Holder->GetCurrentWeapon() : nullptr;
	const FVector Place = !Holder ? Now.Start : Weapon ? Weapon->GetLiveBeamStart() : ArenaBeams::GetStart(*Holder, Now.End, false);
	const FVector Way = (Now.End - Place).GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
	const APlayerController* Player = Holder ? Cast<APlayerController>(Holder->GetController()) : nullptr;
	const FRotator Turn = Player ? Player->GetControlRotation() : Way.Rotation();
	SetActorLocationAndRotation(Place, Turn);

	if (!Sparks && IsRelevant(GetWorld(), Now.End, Holder, Now.bOwn, Now.bNet, 1000.0) && (Now.bOwn || IsRelevant(GetWorld(), Place, Holder, Now.bOwn, false, 1000.0)))
	{
		Sparks = Spawn(TEXT("XEffects.LinkSparks"));
		if (FArenaUE2ActorDesc Desc; Sparks && ArenaUE2Effects::GetClassDesc(TEXT("XEffects.LinkSparks"), Desc))
		{
			SparksLight = ArenaUE2Looks::ReadLight(Desc.Props);
		}
	}
	// (the others have a flash on their gun, and with its first frame the beam gets its colours and the thin ones around it. That
	// in the hands of the viewer has neither before its number of links changes.)
	const bool bHasFlash = Now.bTurret ? !Now.bInside : Holder && !bFirstPerson;
	const bool bNewFlash = bHasFlash && !bFlash;
	if (Now.bTurret && bHasFlash && !Flash)
	{
		Flash = Spawn(TEXT("XEffects.LinkMuzFlashBeam3rd"));
	}
	else if (Now.bInside && Flash)
	{
		Flash.Emitter->Destroy();
		Flash = FPart();
	}
	bFlash = bHasFlash;
	if (Now.Links != Links || Now.Color != Color || bNewFlash)
	{
		Adjust(Now);
	}

	const FVector End = !Now.Linked ? Now.End : Now.Linked->GetActorLocation() - Way * 30.0 * S + FVector(0.0, 0.0, Holder && Now.Linked->IsA<AArenaCharacter>()
		? CastChecked<AArenaCharacter>(Now.Linked)->BaseEyeHeight * 0.5 : 0.0);

	// how far it swings: more with every move of the gun, less with time
	const bool bLinks = Color > 0;
	const FVector Ahead = Turn.Vector();
	if (Now.bLockedOn || bLinks)
	{
		Swing = FMath::Max(0.0, Swing - (Swing + 5.0) * 4.0 * DeltaSeconds);
	}
	else
	{
		const double Moved = ((Place - LastPlace) * FVector(1.0, 1.0, 5.0)).Size() / S, Turned = (Ahead - LastWay).Size();
		Swing = FMath::Min(16.0, FMath::Max(1.0, Swing - Swing * DeltaSeconds) + FMath::Max(Moved * 0.02, Turned * 4.0));
	}
	LastPlace = Place;
	LastWay = Ahead;

	const auto Show = [&](const FPart& Part, double Its, double WaveSpeed, bool bLockEnd)
	{
		if (FArenaParticleParams* P = Part.Params())
		{
			P->Old->Swing = float(Its * S);
			P->Old->WaveSpeed = float(WaveSpeed);
			P->Old->bLockEnd = bLockEnd;
			Part.Emitter->SetActorLocationAndRotation(Place, Turn);
			Part.Emitter->SetEnd(End);
		}
	};
	const FArenaParticleParams* Main = Beam.Params();
	const double WaveSpeed = Main ? Main->Old->WaveSpeed : 0.0;
	Show(Beam, Swing, WaveSpeed, Now.bLockedOn || bLinks);
	for (int32 i = 0; i < NumChildren; ++i)
	{
		const double Least = (i + 1) * 4.0;
		Show(Children[i], Least + Swing * (16.0 - Least) / 16.0, WaveSpeed * 0.6, bLinks);
		if (Children[i])
		{
			Children[i].Emitter->SetSkin(Skin);
		}
	}
	Shine(Light, Place, TEXT("Beam"));
	if (Sparks)
	{
		const FVector At = End - Way * 10.0 * S;
		Sparks.Emitter->SetActorLocationAndRotation(At, Now.bHitSomething ? Turn : (-Way).Rotation());
		if (!bLinks)
		{
			Shine(SparksLight, At, TEXT("Sparks"));
		}
	}
	if (Sphere)
	{
		const AArenaCharacter* Linked = Cast<AArenaCharacter>(Now.Linked);
		Sphere.Emitter->SetActorHiddenInGame(!bLinks || !Now.Linked);
		Sphere.Emitter->SetActorLocationAndRotation(End, Turn);
		if (FArenaParticleParams* P = Sphere.Params())
		{
			P->StartSizeMin = P->StartSizeMax = Sphere.Class->StartSizeMin * (Linked && Linked->IsViewedInFirstPerson() ? 20.0 / 35.0 : 1.0);
		}
	}
	if (UArenaHeldEffects* Held = bFlash ? UArenaHeldEffects::Of(Holder) : nullptr)
	{
		Held->HoldBeam(Place, Links, Color);
	}
	if (Flash)
	{
		Flash.Emitter->SetActorLocation(Place);
	}
	if (const double Time = GetWorld()->GetTimeSeconds(); Now.bHitSomething && Time - ScorchTime > 0.07)
	{
		ScorchTime = Time;
		FHitResult Hit;
		if (GetWorld()->LineTraceSingleByChannel(Hit, End - Way * 100.0 * S, End + Way * 100.0 * S, ECC_WorldStatic, FCollisionQueryParams(SCENE_QUERY_STAT(ArenaLinkScorch), false)))
		{
			UArenaScriptEffects::SpawnAt(this, TEXT("XEffects.LinkScorch"), Hit.ImpactPoint, (-Hit.ImpactNormal).Rotation());
		}
	}
}

void AArenaLinkBeam::EndPlay(const EEndPlayReason::Type Reason)
{
	// (the sparks that fly, fly on)
	for (const FPart* Part : { &Sparks, &Flash })
	{
		if (*Part)
		{
			Part->Emitter->Kill();
		}
	}
	Beam.Destroy();
	Sphere.Destroy();
	for (FPart& Child : Children)
	{
		Child.Destroy();
	}
	Super::EndPlay(Reason);
}
