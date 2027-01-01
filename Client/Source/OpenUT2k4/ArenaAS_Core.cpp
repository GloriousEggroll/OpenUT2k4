#include "ArenaAS_Core.h"
#include "ArenaRuntimeSkeletal.h"
#include "OpenUT2k4.h"
#include "ArenaAS_Objective.h"
#include "ArenaAssets.h"
#include "ArenaBakedLight.h"
#include "ArenaCharacter.h"
#include "ArenaGameMode.h"
#include "ArenaGameRules.h"
#include "ArenaMapPart.h"
#include "ArenaMessages.h"
#include "ArenaRuntimeContent.h"
#include "ArenaSPData.h"
#include "ArenaUE2Looks.h"
#include "ArenaUE2World.h"
#include "Components/PointLightComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "EngineUtils.h"
#include "GameFramework/Controller.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"

namespace ArenaASCore
{
	const TCHAR* const Class = TEXT("UT2k4Assault.GameObject_EnergyCore");
	// (the class's own defaults)
	constexpr double DrawScale = 0.75;
	const FVector PrePivot(2.0, 0.0, 0.5);
	const FVector BoneOffset(25.0, 50.0, 0.0);
	const FRotator BoneTurn(0.0, 0.0, 90.0);
	const FName Bone(TEXT("spine"));
}

AArenaAS_Core::AArenaAS_Core()
{
	UE2Class = ArenaASCore::Class;
	DisplayName = TEXT("Power Core");
	AutoReturnTime = 25.f; // (GameObject.MaxDropTime)
	Radius = 24.f * ArenaUE2World::Scale;
	HalfHeight = 20.f * ArenaUE2World::Scale;
	RestHeight = HalfHeight;
	HomeHeight = 0.f;
	Bounciness = 0.f;
	RepickDelay = 0.f;
	CarryOffset = FVector(-50.f, 0.f, 110.f); // (without UT2004's skeletons)
	CarryScale = 1.f;
}

void AArenaAS_Core::SetSource(AArenaAS_Objective* InSpawn, const FTransform& InPlace, const FString& InMesh)
{
	Spawn = InSpawn;
	Place = InPlace;
	MeshPath = InMesh.IsEmpty() || InMesh == TEXT("None") ? ArenaSP::GetStockValue(TEXT("UT2k4Assault.ASOBJ_EnergyCore_Spawn"), TEXT("FlagMesh")) : InMesh;
}

void AArenaAS_Core::BeginPlay()
{
	Super::BeginPlay();
	// ASOBJ_EnergyCore_Spawn.SpawnFlag: XGame.xBombBase, 60 units below the objective
	if (UArenaBakedLightSubsystem::IsActive(this))
	{
		AArenaMapPart::Spawn(*this, TEXT("StaticMeshes/XGame_rc/BombSpawnMesh"), AArenaMapPart::MeshPlace(Place.GetLocation(), Place.Rotator(), FVector(0.0, 0.0, -60.0), FVector(1.5), FVector::ZeroVector));
	}
	SendHome(true);
}

void AArenaAS_Core::BuildModel()
{
	for (UStaticMeshComponent* const Part : ModelParts)
	{
		if (Part)
		{
			Part->DestroyComponent();
		}
	}
	ModelParts.Reset();
	UStaticMesh* const Mesh = MeshPath.IsEmpty() ? nullptr : ArenaRuntimeContent::LoadStaticMeshByObjectPath(MeshPath);
	if (!Mesh)
	{
		Super::BuildModel();
		return;
	}
	if (UStaticMeshComponent* const Part = AddModelPart(Mesh, FVector::ZeroVector, FVector(100.0), nullptr, true))
	{
		Part->SetRelativeTransform(AArenaMapPart::MeshPlace(FVector::ZeroVector, FRotator::ZeroRotator, FVector::ZeroVector, FVector(ArenaASCore::DrawScale), ArenaASCore::PrePivot));
		Part->SetOwnerNoSee(true);
	}
	const bool bMapLight = UArenaBakedLightSubsystem::IsActive(this);
	Light->SetVisibility(!bMapLight);
	Light->SetLightColor(FLinearColor(1.f, 0.94f, 0.f));
	if (bMapLight)
	{
		FArenaUE2Light Glow;
		Glow.Type = FArenaUE2Light::EType::Steady;
		Glow.Effect = FArenaUE2Light::EEffect::Quadratic;
		Glow.Hue = 40.f;
		Glow.Brightness = 200.f;
		Glow.Radius = 6.f;
		UArenaBakedLightSubsystem::Get(this)->AddLight(Glow, Model->GetComponentLocation(), Model, TEXT("Core"));
	}
}

void AArenaAS_Core::Appear()
{
	if (IsDisabled() && !bSpent)
	{
		SendHome(false);
	}
}

void AArenaAS_Core::Deliver()
{
	bSpent = true;
	SetOwner(nullptr);
	SendHome(true);
}

void AArenaAS_Core::ResetCore()
{
	bSpent = false;
	SetOwner(nullptr);
	SendHome(true);
}

bool AArenaAS_Core::CanBePickedUpBy(AArenaCharacter* Character) const
{
	return Super::CanBePickedUpBy(Character) && Spawn.IsValid() && !Character->CarriedFlag && Character->GetTeam() == 1 - Spawn->GetDefendingTeam();
}

void AArenaAS_Core::AttachToCarrier()
{
	AArenaCharacter* const Who = GetCarrier();
	SetOwner(Who);
	USkeletalMeshComponent* const Body = Who ? Who->GetMesh() : nullptr;
	if (Body && (Body->DoesSocketExist(ArenaASCore::Bone) || Body->GetBoneIndex(ArenaASCore::Bone) != INDEX_NONE))
	{
		Model->AttachToComponent(Body, FAttachmentTransformRules::SnapToTargetNotIncludingScale, ArenaASCore::Bone);
		Model->SetRelativeLocationAndRotation(ArenaRuntimeSkeletal::GetAttachOffset(ArenaASCore::BoneOffset, *Body, true), ArenaASCore::BoneTurn);
	}
}

void AArenaAS_Core::Tell(int32 Switch, const AController* Who) const
{
	ArenaMessages::Send(GetWorld(), TEXT("UT2k4Assault.Message_PowerCore"), Switch, Who ? Who->PlayerState.Get() : nullptr, nullptr, ArenaMessages::FValue::Actor(Spawn.Get()));
}

void AArenaAS_Core::OnPickedUp(AArenaCharacter* Character)
{
	AttachToCarrier();
	AController* const By = Character->GetController();
	Tell(3, By);
	UE_LOG(LogOpenUT2k4, Log, TEXT("AS: %s has taken %s"), By && By->PlayerState ? *By->PlayerState->GetPlayerName() : TEXT("?"), *MeshPath);
	if (Spawn.IsValid())
	{
		Spawn->CompleteByEvent(By);
	}
}

void AArenaAS_Core::OnDropped(AController* By)
{
	SetOwner(nullptr);
	const AArenaCharacter* const Was = LastCarrier.Get();
	if (!Was || !Was->IsAlive())
	{
		FlightVelocity = FVector::ZeroVector; // (HolderDied)
	}
	Tell(LastHolder.IsValid() ? 0 : 1, LastHolder.Get());
	UE_LOG(LogOpenUT2k4, Log, TEXT("AS: %s has been dropped at %s"), *MeshPath, *GetObjectLocation().ToCompactString());
}

void AArenaAS_Core::OnReturned(AController* By)
{
	Tell(4, nullptr);
	UE_LOG(LogOpenUT2k4, Log, TEXT("AS: %s is back at its place"), *MeshPath);
}

void AArenaAS_Core::OnNetStateChanged()
{
	bDisabled = false;
	Model->SetVisibility(true, true);
	if (IsCarried())
	{
		AttachToCarrier();
	}
	else
	{
		SetOwner(nullptr);
	}
}

void AArenaAS_Core::HitWall(const FVector& Normal)
{
	// PHYS_Falling without bounces: it lands on a floor and slides down what is steeper
	if (Normal.Z >= 0.7)
	{
		FlightVelocity = FVector::ZeroVector;
		Land();
		return;
	}
	FlightVelocity = FVector::VectorPlaneProject(FlightVelocity, Normal);
	FlightVelocity.Z = FMath::Min(FlightVelocity.Z, -1.0);
}

#if !UE_BUILD_SHIPPING
void AArenaAS_Core::TellPlace() const
{
	if (const AArenaCharacter* const Who = GetCarrier(); Who && Who->GetMesh())
	{
		// (as a mutator sees it in UT2004: from the middle of the player, in UT2004's units)
		const FTransform Its(FRotator(0.0, Who->GetActorRotation().Yaw, 0.0), Who->GetActorLocation());
		UE_LOG(LogOpenUT2k4, Display, TEXT("AS: the core hangs at %s, the bone %s, scale %s"), *(Its.InverseTransformPosition(Model->GetComponentLocation()) / ArenaUE2World::Scale).ToString(),
			*(Its.InverseTransformPosition(Who->GetMesh()->GetSocketLocation(ArenaASCore::Bone)) / ArenaUE2World::Scale).ToString(), *Model->GetComponentScale().ToString());
	}
}

static FAutoConsoleCommandWithWorld GArenaTestCore(TEXT("arena.TestCore"), TEXT("arena.TestCore: the own player gets Assault's energy core; once more: where it hangs (development)"),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		const APlayerController* const PC = World ? World->GetFirstPlayerController() : nullptr;
		AArenaCharacter* const Who = PC ? Cast<AArenaCharacter>(PC->GetPawn()) : nullptr;
		if (TActorIterator<AArenaAS_Core> It(World); It && Who)
		{
			if (It->IsCarried())
			{
				It->TellPlace();
				return;
			}
			It->ResetCore();
			It->Appear();
			// (to its place: not beside where it has to go)
			Who->TeleportTo(It->GetActorLocation() + FVector(0.0, 0.0, 200.0), Who->GetActorRotation(), false, true);
			It->PickUp(Who);
		}
	}));
#endif
