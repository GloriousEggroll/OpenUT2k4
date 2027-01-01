#include "ArenaBR_Ball.h"
#include "Engine/StaticMesh.h"
#include "Components/StaticMeshComponent.h"
#include "OpenUT2k4.h"
#include "ArenaAssets.h"
#include "ArenaArtItems.h"
#include "ArenaArt.h"
#include "ArenaBakedLight.h"
#include "ArenaMapPart.h"
#include "ArenaUE2World.h"
#include "ArenaCharacter.h"
#include "ArenaGameMode.h"
#include "ArenaRules_BR.h"
#include "ArenaRuntimeContent.h"
#include "ArenaScriptEffects.h"
#include "ArenaSounds.h"
#include "ArenaWeapons.h"
#include "ArenaSPData.h"
#include "Net/UE2ServerWorld.h"
#include "HAL/IConsoleManager.h"
#include "EngineUtils.h"
#include "Misc/FileHelper.h"
#include "ArenaBR_BallLauncher.h"
#include "ArenaBR_Goal.h"
#include "ArenaBotController.h"
#include "ArenaTypes.h"
#include "ArenaNavGraph.h"
#include "Components/StaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/World.h"
#include "GameFramework/Controller.h"

namespace ArenaBR
{
	static UArenaRules_BR* GetRulesBR(const UObject* WorldContext)
	{
		const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
		const AArenaGameMode* GM = World ? World->GetAuthGameMode<AArenaGameMode>() : nullptr;
		return GM ? Cast<UArenaRules_BR>(GM->GetRules()) : nullptr;
	}

	static const FLinearColor BallColor(1.f, 0.78f, 0.25f);
}

AArenaBR_Ball::AArenaBR_Ball()
{
	DisplayName = TEXT("Ball");
	UE2Class = TEXT("XGame.xBombFlag");
	AutoReturnTime = 25.f; // (MaxDropTime)
	Bounciness = 0.4f;     // (Elasticity)
	Radius = 24.f * float(ArenaUE2World::Scale);
	HalfHeight = 20.f * float(ArenaUE2World::Scale);
	RepickDelay = 1.f;     // (ThrowerTouchDelay)
	RestHeight = 55.f;
	CarryOffset = FVector(30.f, 28.f, 100.f);
	CarryScale = 0.75f;
	Tags.Add(ArenaNavIgnoreTag());
}

void AArenaBR_Ball::SetMapPlace(const FTransform& Place)
{
	MapPlace = Place;
}

bool AArenaBR_Ball::BuildMapModel()
{
	UStaticMesh* Mesh = ArenaArt::Load<UStaticMesh>(TEXT("StaticMeshes/E_Pickups/BombBall_FullBomb"));
	if (!MapPlace || !Mesh || !UArenaBakedLightSubsystem::IsActive(this))
	{
		return false;
	}
	if (MapParts.IsEmpty())
	{
		const auto Part = [this](const TCHAR* Path, double Height, double Scale, bool bUnlit)
		{
			if (AArenaMapPart* P = AArenaMapPart::Spawn(*this, Path, AArenaMapPart::MeshPlace(MapPlace->GetLocation(), MapPlace->Rotator(), FVector(0.0, 0.0, Height), FVector(Scale), FVector::ZeroVector)))
			{
				P->bUnlit = P->bMovingLights = bUnlit;
				MapParts.Add(P);
			}
		};
		Part(TEXT("StaticMeshes/XGame_rc/BallMesh"), 0.0, 3.0, true); // xBombSpawn
		Part(TEXT("StaticMeshes/XGame_rc/BombSpawnMesh"), -60.0, 1.5, false); // xBombBase
	}
	bOnMap = true;
	HomeHeight = float(MapPlace->GetLocation().Z - GetHomeLocation().Z);
	RestHeight = 20.f * float(ArenaUE2World::Scale); // (CollisionHeight)
	CarryOffset = FVector(0.f, 0.f, 105.f); // (the bone "spine")
	CarryScale = 1.f;
	AddModelPart(Mesh, FVector::ZeroVector, FVector(100.f), nullptr, true);
	Light->SetVisibility(false);
	return true;
}

void AArenaBR_Ball::UpdateMapModel(int32 CarrierTeam)
{
	UStaticMeshComponent* Part = ModelParts.Num() > 0 ? ModelParts[0].Get() : nullptr;
	const bool bTeam = CarrierTeam == 0 || CarrierTeam == 1;
	UStaticMesh* Mesh = Part ? ArenaArt::Load<UStaticMesh>(bTeam ? TEXT("StaticMeshes/XGame_rc/BombEffectMesh") : TEXT("StaticMeshes/E_Pickups/BombBall_FullBomb")) : nullptr;
	if (!Mesh)
	{
		return;
	}
	UMaterialInterface* Icon = ArenaArtItems::LoadMaterial(!bTeam ? TEXT("Materials/XGameShaders/BRShaders_BombIconYS")
		: CarrierTeam == 1 ? TEXT("Materials/XGameShaders/BRShaders_BombIconBS") : TEXT("Materials/XGameShaders/BRShaders_BombIconRS"));
	Part->EmptyOverrideMaterials();
	Part->SetStaticMesh(Mesh);
	Part->SetRelativeTransform(AArenaMapPart::MeshPlace(FVector::ZeroVector, FRotator::ZeroRotator, FVector::ZeroVector, FVector(bTeam ? 1.0 : 1.5), FVector(2.0, 0.0, 0.5)));
	Part->SetMaterial(0, bTeam ? Icon : nullptr);
	for (int32 i = 1; i < Part->GetNumMaterials(); ++i)
	{
		Part->SetMaterial(i, Icon);
	}
}

void AArenaBR_Ball::BuildModel()
{
	for (UStaticMeshComponent* Part : ModelParts)
	{
		if (Part)
		{
			Part->DestroyComponent();
		}
	}
	ModelParts.Reset();

	using namespace ArenaBR;
	// Imported ball (and its spawn pad at home), else a core sphere with two crossing bands; plus a soft glow shell
	const ArenaArtItems::FBombingRunArt& Art = ArenaArtItems::GetBombingRunArt();
	if (SpawnPad)
	{
		SpawnPad->DestroyComponent();
		SpawnPad = nullptr;
	}
	if (BuildMapModel())
	{
		ModelParts[0]->SetOwnerNoSee(true);
		BeaconTeam = -2;
		UpdateBeaconColor();
		return;
	}
	if (UStaticMeshComponent* Ball = ArenaArtItems::AddItemMesh(this, Model, Art.Ball, 1.f, true))
	{
		ModelParts.Add(Ball);
		// The pad stays at the home spot (the actor root, RestHeight above the floor).
		ArenaArtItems::FItemMesh Pad = Art.SpawnPad;
		Pad.Offset = FVector(0.f, 0.f, -RestHeight);
		SpawnPad = ArenaArtItems::AddItemMesh(this, GetRootComponent(), Pad, 1.f, false);
	}
	else
	{
		AddModelPart(ArenaAssets::Sphere(), FVector::ZeroVector, FVector(40.f), ArenaAssets::MakeSurface(this, BallColor, 0.25f, 0.7f, BallColor * 0.35f), true);
		UMaterialInterface* BandMat = ArenaAssets::MakeSurface(this, FLinearColor(0.08f, 0.08f, 0.1f), 0.4f, 0.8f);
		AddModelPart(ArenaAssets::Cylinder(), FVector::ZeroVector, FVector(43.f, 43.f, 5.f), BandMat, false);
		if (UStaticMeshComponent* Band2 = AddModelPart(ArenaAssets::Cylinder(), FVector::ZeroVector, FVector(43.f, 43.f, 5.f), BandMat, false))
		{
			Band2->SetRelativeRotation(FRotator(90.f, 0.f, 0.f));
		}
	}
	CoreGlowMaterial = ArenaAssets::MakeGlow(this, BallColor, 3.f, 0.35f);
	AddModelPart(ArenaAssets::Sphere(), FVector::ZeroVector, FVector(54.f), CoreGlowMaterial, false);

	// Beacon: a tall thin light column so everybody can find the ball (tinted by the carrier's team)
	BeaconMaterial = ArenaAssets::MakeGlow(this, BallColor, 4.f, 0.45f);
	AddModelPart(ArenaAssets::Cylinder(), FVector(0.f, 0.f, 420.f), FVector(10.f, 10.f, 760.f), BeaconMaterial, false);
	AddModelPart(ArenaAssets::Cone(), FVector(0.f, 0.f, 830.f), FVector(40.f, 40.f, 40.f), BeaconMaterial, false);

	// The carrier sees the ball in its launcher instead of the world model
	for (UStaticMeshComponent* Part : ModelParts)
	{
		if (Part)
		{
			Part->SetOwnerNoSee(true);
		}
	}
	Light->SetLightColor(BallColor);
	BeaconTeam = -2;
	UpdateBeaconColor();
}

void AArenaBR_Ball::UpdateBeaconColor()
{
	const int32 CarrierTeam = (IsCarried() && Carrier) ? Carrier->GetTeam() : -1;
	if (CarrierTeam == BeaconTeam)
	{
		return;
	}
	BeaconTeam = CarrierTeam;
	if (bOnMap)
	{
		UpdateMapModel(CarrierTeam);
		return;
	}
	const FLinearColor Col = (CarrierTeam == 0 || CarrierTeam == 1) ? ArenaTeam::Color(CarrierTeam) : ArenaBR::BallColor;
	if (BeaconMaterial)
	{
		BeaconMaterial->SetVectorParameterValue(TEXT("Color"), Col);
	}
	if (CoreGlowMaterial)
	{
		CoreGlowMaterial->SetVectorParameterValue(TEXT("Color"), Col);
	}
	if (Light)
	{
		Light->SetLightColor(Col);
	}
}

FString AArenaBR_Ball::GetCarrierHudText() const
{
	return TEXT("BALL IN HAND  -  FIRE: PASS   ALT-FIRE: LOCK TEAMMATE");
}

float AArenaBR_Ball::GetReturnCountdown() const
{
	return IsHome() || IsCarried() ? 0.f : FMath::Max(0.f, GetAutoReturnTime() - GetTimeLoose());
}

void AArenaBR_Ball::SetNetMesh(UStaticMesh* Mesh, float DrawScale)
{
	UStaticMeshComponent* Part = ModelParts.Num() > 0 ? ModelParts[0].Get() : nullptr;
	if (!Part)
	{
		return;
	}
	if (!OwnBallMesh)
	{
		OwnBallMesh = Part->GetStaticMesh();
		OwnBallTransform = Part->GetRelativeTransform();
	}
	if (Mesh)
	{
		if (Part->GetStaticMesh() != Mesh)
		{
			Part->SetStaticMesh(Mesh);
		}
		Part->SetRelativeTransform(FTransform(OwnBallTransform.GetRotation(), FVector::ZeroVector, FVector(FMath::Max(0.1f, DrawScale))));
	}
	else if (Part->GetStaticMesh() != OwnBallMesh)
	{
		Part->SetStaticMesh(OwnBallMesh);
		Part->SetRelativeTransform(OwnBallTransform);
	}
}

void AArenaBR_Ball::ClearThrowInfo()
{
	LastThrower.Reset();
	LastThrowerTeam = -1;
	HomingTarget.Reset();
	bThrown = bSeeks = false;
}

bool AArenaBR_Ball::CanBePickedUpBy(AArenaCharacter* Character) const
{
	if (!Super::CanBePickedUpBy(Character))
	{
		return false;
	}
	const int32 T = Character->GetTeam();
	return T == 0 || T == 1;
}

bool AArenaBR_Ball::IsWorthGoing(const AArenaCharacter& Who) const
{
	return &Who != LastCarrier.Get() || !bThrown
		|| GetTimeLoose() >= RepickDelay - FVector::Dist(GetObjectLocation(), Who.GetPlace()) / (440.0 * ArenaUE2World::Scale);
}

// ---------------------------------------------------------------------------------------------
// Thrown and passed
// ---------------------------------------------------------------------------------------------

void AArenaBR_Ball::LaunchFrom(AArenaCharacter* Thrower, const FVector& Start, const FVector& Velocity, AArenaCharacter* InHomingTarget)
{
	LastThrower = Thrower ? Thrower->GetController() : nullptr;
	LastThrowerTeam = Thrower ? Thrower->GetTeam() : -1;
	HomingTarget = InHomingTarget != Thrower ? InHomingTarget : nullptr;
	bThrown = true;
	Throw(Start, Velocity, Thrower ? Thrower->GetController() : nullptr);
	SetOwner(nullptr);
	bGlides = bSeeks = HomingTarget.IsValid();
	SeekAge = 0.f;
	if (GetCarryState() == EArenaCarryState::InFlight)
	{
		StartTrail(HomingTarget.IsValid() ? LastThrowerTeam : -1);
	}
}

bool AArenaBR_Ball::GetPassTarget(FVector& OutPlace, double& OutHalfHeight) const
{
#if !UE_BUILD_SHIPPING
	if (TestTarget)
	{
		OutPlace = *TestTarget;
		OutHalfHeight = 44.0 * ArenaUE2World::Scale;
		return true;
	}
#endif
	const AArenaCharacter* const Its = HomingTarget.Get();
	if (!Its)
	{
		return false;
	}
	OutPlace = Its->GetPlace();
	OutHalfHeight = Its->GetHalfHeight();
	return true;
}

void AArenaBR_Ball::SteerFlight(float DeltaSeconds)
{
	// xBombFlag.Dropped.Tick, SeekInterval 0.05
	if (!bSeeks || IsNetDriven())
	{
		return;
	}
	constexpr double Scale = ArenaUE2World::Scale;
	SeekTime += DeltaSeconds;
	SeekAge += DeltaSeconds;
	if (SeekTime >= 0.05f)
	{
		SeekTime -= 0.05f;
		FVector Place;
		double Height = 0.0;
		if (GetPassTarget(Place, Height))
		{
			const FVector Here = Model->GetComponentLocation();
			const FVector Dir = (Place + FVector(0.0, 0.0, Height * 0.5) - Here).GetSafeNormal();
			FlightAcceleration = Dir * (1.25 * ThrowSpeed);
			if (FVector::Dist(Here, Place) < 250.0 * Scale)
			{
				FlightVelocity += FlightAcceleration * (10.0 * DeltaSeconds);
				if ((Dir | FlightVelocity.GetSafeNormal()) < 0.9)
				{
					FlightAcceleration *= 0.4;
				}
			}
			if (SeekAge > 4.f)
			{
				bSeeks = bGlides = false;
			}
		}
		else
		{
			bSeeks = bGlides = false;
		}
	}
	if (bGlides)
	{
		FlightVelocity += FlightAcceleration * (10.0 * DeltaSeconds);
	}
	else
	{
		bSeeks = false;
		FlightAcceleration = FVector::ZeroVector;
		const double Up = FlightVelocity.Z;
		FlightVelocity.Z = 0.0;
		if (FlightVelocity.Size() > 800.0 * Scale)
		{
			FlightVelocity = FlightVelocity.GetSafeNormal() * (800.0 * Scale);
			FlightVelocity.Z = FMath::Min(100.0 * Scale, Up);
		}
	}
}

void AArenaBR_Ball::HitWall(const FVector& Normal)
{
	FVector Place;
	double Height = 0.0;
	if (bSeeks && GetPassTarget(Place, Height) && ((FlightAcceleration | Normal) < 0.0 || (FlightVelocity | (Place - Model->GetComponentLocation())) < 0.0))
	{
		bSeeks = bGlides = false;
	}
	PlayBounce();
	Super::HitWall(Normal);
	if (FlightVelocity.Size() < 300.0 * ArenaUE2World::Scale)
	{
		StopTrail();
	}
}

void AArenaBR_Ball::PlayBounce() const
{
	static const TCHAR* const Sound = TEXT("WeaponSounds.Misc.ball_bounce_v3a");
	static const float Volume = FCString::Atof(*ArenaSP::GetStockValue(TEXT("XGame.xBombFlag"), TEXT("TransientSoundVolume")));
	static const float Reach = FCString::Atof(*ArenaSP::GetStockValue(TEXT("XGame.xBombFlag"), TEXT("TransientSoundRadius")));
	if (IsNetDriven())
	{
		return; // (the server sends it)
	}
	ArenaSounds::Play(GetWorld(), ArenaRuntimeContent::LoadSoundByObjectPath(Sound), GetObjectLocation(), Volume > 0.f ? Volume : 0.3f, Reach > 0.f ? Reach : 300.f);
	UE2ServerHooks::VehicleSound(*this, Sound, Volume > 0.f ? Volume : 0.3f, Reach > 0.f ? Reach : 300.f);
}

void AArenaBR_Ball::OnFlown(const FVector& From, const FVector& To)
{
	if (UArenaRules_BR* const Rules = ArenaBR::GetRulesBR(this))
	{
		Rules->OnBallFlightSegment(this, From, To);
	}
}

void AArenaBR_Ball::OnTouched(AArenaCharacter* Character)
{
	// xBombFlag.ValidHolder: it bounces off a shield, but not at once off that of the one who threw it
	FVector Normal;
	if (!IsHome() && Character && !(Character == LastCarrier.Get() && GetWorld()->GetTimeSeconds() < NoRepickUntil)
		&& Character->CheckShieldReflect(GetObjectLocation(), Normal, 0))
	{
		if (AWeap_Gauntlet* const Shield = Cast<AWeap_Gauntlet>(Character->GetCurrentWeapon()))
		{
			++Shield->ReflectCount; // (DoReflectEffect: it is seen and heard, but costs nothing)
		}
		FlightVelocity = FMath::GetReflectionVector(FlightVelocity, Normal) * (Bounciness * 2.5);
		RandSpin();
		return;
	}
	Super::OnTouched(Character);
}

// ---------------------------------------------------------------------------------------------
// Its trail
// ---------------------------------------------------------------------------------------------

void AArenaBR_Ball::StartTrail(int32 Team)
{
	StopTrail();
	UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this);
	if (!Effects)
	{
		return;
	}
	UArenaScriptEffects::FActor Its;
	Its.Class = TEXT("XGame.BombTrail");
	Its.Location = GetObjectLocation();
	if (Team == 0 || Team == 1)
	{
		// xBombFlag.Throw: a pass is drawn in the team's colour
		const TCHAR* const Colors[2] = { TEXT("(R=255,G=0,B=0,A=255)"), TEXT("(R=0,G=0,B=255,A=255)") };
		Its.Values.Emplace(TEXT("mColorRange[0]"), Colors[Team]);
		Its.Values.Emplace(TEXT("mColorRange[1]"), Colors[Team]);
	}
	Effects->Keep(Its, Trail, [Me = TWeakObjectPtr<const AArenaBR_Ball>(this)](FArenaKeptEffect& Out)
	{
		const AArenaBR_Ball* const Ball = Me.Get();
		if (Ball)
		{
			Out.Places.Emplace(TEXT("Location"), Ball->GetObjectLocation());
		}
		return Ball != nullptr;
	});
}

void AArenaBR_Ball::StopTrail()
{
	if (Trail != 0)
	{
		if (UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this))
		{
			Effects->Drop(Trail);
		}
		Trail = 0;
	}
}

void AArenaBR_Ball::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	StopTrail();
	Super::EndPlay(EndPlayReason);
}

// ---------------------------------------------------------------------------------------------
// What becomes of it
// ---------------------------------------------------------------------------------------------

void AArenaBR_Ball::OnPickedUp(AArenaCharacter* Character)
{
	SetOwner(Character);
	HomingTarget.Reset();
	StopTrail();
	if (AController* const By = Character->GetController())
	{
		if (WasTakenFromHome())
		{
			Assists.Reset();
		}
		Assists.AddUnique(By);
	}
	AArenaBR_BallLauncher::GiveTo_BR(Character);
	UpdateBeaconColor();
	if (UArenaRules_BR* Rules = ArenaBR::GetRulesBR(this))
	{
		Rules->OnBallPickedUp(this, Character);
	}
}

void AArenaBR_Ball::OnDropped(AController* By)
{
	SetOwner(nullptr);
	if (!bThrown)
	{
		HomingTarget.Reset();
	}
	UpdateBeaconColor();
	if (UArenaRules_BR* Rules = ArenaBR::GetRulesBR(this))
	{
		Rules->OnBallDropped(this, By, bThrown);
	}
}

void AArenaBR_Ball::OnReturned(AController* By)
{
	SetOwner(nullptr);
	ClearThrowInfo();
	StopTrail();
	UpdateBeaconColor();
	if (UArenaRules_BR* Rules = ArenaBR::GetRulesBR(this))
	{
		Rules->OnBallReturned(this);
	}
}

void AArenaBR_Ball::OnLanded()
{
	bSeeks = false;
	HomingTarget.Reset();
	StopTrail();
}

void AArenaBR_Ball::Tick(float DeltaSeconds)
{
	if (IsHome() || IsCarried())
	{
		StopTrail();
	}
	Super::Tick(DeltaSeconds);
	// (xBombFlag.bOwnerNoSee: whoever looks through the carrier's eyes doesn't see it; from behind it is there)
	if (GetOwner() != Carrier)
	{
		SetOwner(Carrier);
	}
	for (UStaticMeshComponent* const Part : ModelParts)
	{
		if (Part && Carrier)
		{
			Part->SetOwnerNoSee(Carrier->GetMesh()->bOwnerNoSee);
		}
	}
	UpdateBeaconColor();
}

#if !UE_BUILD_SHIPPING
void AArenaBR_Ball::Compare(const FString& File)
{
	TArray<FString> Lines;
	if (!FFileHelper::LoadFileToStringArray(Lines, *File))
	{
		UE_LOG(LogOpenUT2k4, Display, TEXT("BallTest: no %s"), *File);
		return;
	}
	const auto ToV = [](const FString& Text)
	{
		TArray<FString> P;
		Text.ParseIntoArray(P, TEXT(","));
		return P.Num() == 3 ? FVector(FCString::Atod(*P[0]), FCString::Atod(*P[1]), FCString::Atod(*P[2])) : FVector::ZeroVector;
	};
	constexpr double Scale = ArenaUE2World::Scale;
	const FVector Home = MapPlace ? MapPlace->GetLocation() : GetHomeLocation();
	double Most = 0.0, HitAt = 0.0;
	FVector Hit = FVector::ZeroVector;
	int32 Test = -1, Steps = 0, Told = 0;
	const auto Sum = [&]
	{
		if (Test >= 0)
		{
			UE_LOG(LogOpenUT2k4, Display, TEXT("BallTest: %d: %d steps, at most %.2f units away"), Test, Steps, Most);
		}
	};
	for (const FString& Line : Lines)
	{
		TArray<FString> W;
		Line.ParseIntoArrayWS(W);
		if (W.Num() > 3 && W[0] == TEXT("BALLTEST") && W[2] != TEXT("home"))
		{
			Sum();
			Test = FCString::Atoi(*W[1]);
			Most = HitAt = 0.0;
			Steps = Told = 0;
			TestTarget.Reset();
			for (const FString& Word : W)
			{
				if (Word.StartsWith(TEXT("T=")))
				{
					TestTarget = Home + ToV(Word.Mid(2)) * Scale;
				}
				else if (Word.StartsWith(TEXT("M=")))
				{
					HitAt = 1.0;
					Hit = ToV(Word.Mid(2)) * (Scale / 100.0);
				}
			}
			SendHome();
			Throw(Home + ToV(W[2]) * Scale, ToV(W[3]) * Scale, nullptr);
			bGlides = bSeeks = TestTarget.IsSet();
			SeekAge = SeekTime = 0.f;
		}
		else if (W.Num() > 12 && W[0] == TEXT("BALL") && FCString::Atoi(*W[1]) == Test)
		{
			const FVector Its(FCString::Atod(*W[6]), FCString::Atod(*W[7]), FCString::Atod(*W[8]));
			if (GetCarryState() == EArenaCarryState::InFlight)
			{
				TickFlight(FMath::RoundToFloat(FCString::Atof(*W[4]) * 200.f) / 200.f); // (it is cut off, not rounded)
			}
			if (HitAt > 0.0 && FCString::Atod(*W[2]) >= HitAt)
			{
				HitAt = 0.0;
				Push(Hit);
			}
			++Steps;
			const FVector Ours = (GetObjectLocation() - Home) / Scale;
			const double Off = FVector::Dist(Ours, Its);
			if (Off > FMath::Max(Most * 1.5, 0.3) && Told++ < 3)
			{
				UE_LOG(LogOpenUT2k4, Display, TEXT("BallTest: %d %s: ours %s v %s, theirs %s v %s %s %s"), Test, *W[2], *Ours.ToString(), *(FlightVelocity / Scale).ToString(), *Its.ToString(), *W[10], *W[11], *W[12]);
			}
			Most = FMath::Max(Most, Off);
			UE_LOG(LogOpenUT2k4, Verbose, TEXT("BallStep: %d %s: %s v %s, theirs %s v %s %s %s"), Test, *W[2], *Ours.ToString(), *(FlightVelocity / Scale).ToString(), *Its.ToString(), *W[10], *W[11], *W[12]);
		}
	}
	Sum();
	TestTarget.Reset();
	SendHome();
}

static FAutoConsoleCommandWithWorldAndArgs GArenaUE2Ball(TEXT("arena.UE2Ball"), TEXT("arena.UE2Ball give | throw <red|blue>: a player who has joined, or else the own one, gets Bombing Run's ball, or has thrown it at that goal (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		AArenaCharacter* Who = nullptr;
		for (TActorIterator<AArenaCharacter> It(World); It; ++It)
		{
			// (one who has joined goes before the host)
			const AController* const By = It->IsAlive() ? It->GetController() : nullptr;
			Who = By && !By->IsA<AArenaBotController>() && (!Who || !By->IsLocalPlayerController()) ? *It : Who;
		}
		TActorIterator<AArenaBR_Ball> Ball(World);
		if (!Who || !Ball || Args.IsEmpty())
		{
			return;
		}
		if (Ball->GetCarrier() != Who)
		{
			Ball->SendHome();
		}
		if (Args[0] == TEXT("give"))
		{
			Ball->PickUp(Who);
			return;
		}
		for (TActorIterator<AArenaBR_Goal> It(World); It; ++It)
		{
			if (Args.Num() > 1 && It->GetTeam() == (Args[1] == TEXT("blue") ? 1 : 0))
			{
				// from the side of the middle of the map
				const FVector Way = It->GetFacingDirection() * (((Ball->GetHomeLocation() - It->GetHoopCenter()) | It->GetFacingDirection()) < 0.0 ? -1.0 : 1.0);
				Ball->PickUp(Who);
				Ball->LaunchFrom(Who, It->GetHoopCenter() + Way * 900.0, Way * -2600.0 + FVector(0.0, 0.0, 160.0), nullptr);
			}
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GArenaTestBall(TEXT("arena.TestBall"), TEXT("arena.TestBall <file>: repeats logged throws of Bombing Run's ball (development)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		for (TActorIterator<AArenaBR_Ball> It(World); It && Args.Num() > 0; ++It)
		{
			It->Compare(Args[0]);
		}
	}));
#endif
