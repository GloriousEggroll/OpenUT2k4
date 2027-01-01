// How bots use vehicles, by the rules of UT2004's scripts (Vehicle.BotDesireability, SquadAI, ONSSquadAI, AssaultSquadAI)
#include "ArenaONS_Vehicle.h"
#include "OpenUT2k4.h"
#include "ArenaArtVehicles.h"
#include "ArenaBotController.h"
#include "ArenaDamage.h"
#include "ArenaGameMode.h"
#include "ArenaNavGraph.h"
#include "ArenaONS_PowerNode.h"
#include "ArenaRules_ONS.h"
#include "ArenaArt.h"
#include "ArenaScriptEffects.h"
#include "ArenaPlayerController.h"
#include "Camera/CameraComponent.h"
#include "Components/BoxComponent.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "ArenaSPData.h"
#include "ArenaUE2World.h"
#include "Engine/World.h"
#include "EngineUtils.h"

const AArenaONS_Vehicle::FBotData& AArenaONS_Vehicle::GetBotData() const
{
	static TMap<FString, FBotData> Known;
	const ArenaArtVehicles::FVehicleArt* const Art = ArenaArtVehicles::Find(VehicleType);
	const FString Class = Art ? FString(Art->UE2Class) : FString();
	if (const FBotData* const Its = Known.Find(Class))
	{
		return *Its;
	}
	FBotData New;
	const auto Read = [&Class](const TCHAR* Name, float Default)
	{
		const FString Value = Class.IsEmpty() ? FString() : ArenaSP::GetStockValue(Class, Name);
		return Value.IsEmpty() ? Default : FCString::Atof(*Value);
	};
	New.Desireability = Read(TEXT("MaxDesireability"), New.Desireability);
	New.GetOutDist = Read(TEXT("ObjectiveGetOutDist"), New.GetOutDist) * ArenaUE2World::Scale;
	New.Body.Radius = Read(TEXT("CollisionRadius"), New.Body.Radius);
	New.Body.Height = Read(TEXT("CollisionHeight"), New.Body.Height);
	return Known.Add(Class, New);
}

void AArenaONS_Vehicle::SetPower(int32 NewTeam, const AArenaONS_PowerNode* By)
{
	// ONSPowerCore.UpdateCloseActors, ONSStationaryWeaponPawn.SetTeamNum
	PowerNode = By;
	if (NewTeam == Team || !HasAuthority())
	{
		return;
	}
	if (NewTeam == INDEX_NONE)
	{
		EjectAll();
	}
	Team = NewTeam;
	Restore();
	UpdateTeamLook();
}

void AArenaONS_Vehicle::Restore()
{
	bWrecked = false;
	RestoreTime = 0.0;
	Health = MaxHealth;
	LastDamager.Reset();
	ShowWrecked(false);
}

void AArenaONS_Vehicle::ShowWrecked(bool bNow)
{
	const ArenaArtVehicles::FVehicleArt* const Art = ArtRig.IsValid() ? ArtRig.Art : nullptr;
	if (bNow && !StandWreck && Art && Art->Wreck)
	{
		StandWreck = NewObject<UStaticMeshComponent>(this);
		StandWreck->SetStaticMesh(ArenaArt::Load<UStaticMesh>(Art->Wreck));
		StandWreck->SetupAttachment(Body);
		StandWreck->SetRelativeTransform(FTransform(FQuat::Identity, Art->MeshOffset, FVector(Art->Scale)));
		StandWreck->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		StandWreck->RegisterComponent();
	}
	if (StandWreck)
	{
		StandWreck->SetVisibility(bNow);
	}
	if (ArtRig.GetGun(0))
	{
		ArtRig.GetGun(0)->SetVisibility(!bNow, true);
	}
	SetActorEnableCollision(!bNow);
}

FVector AArenaONS_Vehicle::GetStandEye(const FRotator& View) const
{
	// ONSWeaponPawn.SpecialCalcFirstPersonView
	const FString Class = UArenaScriptEffects::GetClassOf(*this);
	FVector Offset = FVector::ZeroVector;
	Offset.InitFromString(ArenaSP::GetStockValue(Class, TEXT("FPCamPos")));
	const FName Bone(*ArenaSP::GetStockValue(Class, TEXT("CameraBone")));
	const UPoseableMeshComponent* const Gun = ArtRig.IsValid() ? ArtRig.GetGun(0) : nullptr;
	return (Gun ? Gun->GetSocketLocation(Bone) : GetActorLocation()) + View.RotateVector(Offset * ArenaUE2World::Scale);
}

void AArenaONS_Vehicle::ShowCabin(bool bNow)
{
	// ONSManualGunPawn.ActivateOverlay, Vehicle.DrawHUD: in a game of his own the gunner sees another cockpit than the gun's
	UPoseableMeshComponent* const Gun = ArtRig.IsValid() ? ArtRig.GetGun(0) : nullptr;
	const FString Class = UArenaScriptEffects::GetClassOf(*this);
	if (!Gun || bNow == bCabin)
	{
		return;
	}
	bCabin = bNow;
	const FName Cockpit(TEXT("TurretCockpit"));
	if (bNow && !Cabin)
	{
		FString Mesh = ArenaSP::GetStockValue(ArenaSP::GetStockValue(Class, TEXT("HUDOverlayClass")), TEXT("Mesh")), Package, Name;
		USkeletalMesh* const Asset = Mesh.Split(TEXT("."), &Package, &Name) ? ArenaArt::Load<USkeletalMesh>(*FString::Printf(TEXT("SkeletalMeshes/%s/%s"), *Package, *Name)) : nullptr;
		if (!Asset)
		{
			return;
		}
		Cabin = NewObject<UPoseableMeshComponent>(this);
		Cabin->SetSkinnedAssetAndUpdate(Asset);
		Cabin->SetupAttachment(Camera);
		FVector Offset = FVector::ZeroVector;
		Offset.InitFromString(ArenaSP::GetStockValue(Class, TEXT("HUDOverlayOffset")));
		Cabin->SetRelativeLocation(Offset * ArenaUE2World::Scale);
		Cabin->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Cabin->SetCastShadow(false);
		ArenaUE2World::SetFirstPerson(*Cabin, true);
		Cabin->SetOnlyOwnerSee(true);
		Cabin->RegisterComponent();
	}
	if (Cabin)
	{
		Cabin->SetVisibility(bNow);
	}
	bNow ? Gun->HideBoneByName(Cockpit, PBO_None) : Gun->UnHideBoneByName(Cockpit);
}

void AArenaONS_Vehicle::FitCabin()
{
	// (AArenaWeapon::ApplyViewFOV; it gets nearer with the zoom as Vehicle.DrawHUD has it)
	const AArenaPlayerController* const Viewer = Cast<AArenaPlayerController>(GetController());
	const FString Class = UArenaScriptEffects::GetClassOf(*this);
	const float Own = FMath::Max(FCString::Atof(*ArenaSP::GetStockValue(Class, TEXT("HUDOverlayFOV"))), 1.f);
	const float Aspect = Camera->AspectRatio > 0.f ? Camera->AspectRatio : 16.f / 9.f;
	const float Zoomed = Viewer ? Viewer->GetZoom().DesiredFOV / FMath::Max(Viewer->GetZoom().DefaultFOV, 1.f) : 1.f;
	Camera->SetEnableFirstPersonFieldOfView(true);
	Camera->SetFirstPersonFieldOfView(FMath::Clamp(FMath::RadiansToDegrees(2.f * FMath::Atan(FMath::Tan(FMath::DegreesToRadians(Own * Zoomed * 0.5f)) * 0.75f * Aspect)), 1.f, 170.f));
}

AActor* AArenaONS_Vehicle::GetBotPriority(AController& Who, AActor* Enemy)
{
	const int32 Gun = GetGunOf(0);
	AArenaONS_PowerNode* const Goal = AITargetNode.Get();
	if (Gun == INDEX_NONE)
	{
		return nullptr;
	}
	const auto IsGood = [this, &Who, Gun](const AArenaONS_PowerNode* Node) { return Node && Node->IsAttackableBy(Team) && CanAttack(Gun, Who, *Node); };
	if (GetArms().Guns[Gun].Kind != FArenaVehicleGun::EKind::Mortar)
	{
		if (!IsGood(Goal))
		{
			return nullptr;
		}
		// ONSPowerCore.KillEnemyFirst
		bool bHelped = false;
		for (int32 Seat = 1; Seat < GetNumSeats(); ++Seat)
		{
			bHelped |= GetSeatCharacter(Seat) != nullptr;
		}
		const AArenaBotController* const Bot = Cast<AArenaBotController>(&Who);
		const bool bEnemyFirst = Enemy && !Goal->IsCore() && Goal->IsUnderAttack() && Goal->GetHealthFraction() >= 0.25f && !bHelped
			&& ((Bot && Bot->GetAggressiveness() > 0.4f) || GetWorld()->GetTimeSeconds() - LastDamageTime < 1.f);
		return bEnemyFirst ? nullptr : Goal;
	}
	// ONSSquadAI.CheckVehicle of who drives artillery: the goal, enemies, other nodes, vehicles that matter
	if (IsGood(Goal))
	{
		return Goal;
	}
	if (Enemy)
	{
		return Enemy;
	}
	const AArenaGameMode* const Mode = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	if (const UArenaRules_ONS* const Rules = Mode ? Cast<UArenaRules_ONS>(Mode->GetRules()) : nullptr)
	{
		for (AArenaONS_PowerNode* const Node : Rules->GetNodes())
		{
			if (Node != Goal && IsGood(Node))
			{
				return Node;
			}
		}
	}
	for (TActorIterator<AArenaONS_Vehicle> It(GetWorld()); It; ++It)
	{
		if (It->GetController() && It->GetTeam() != Team && It->GetSpec().Mode != EArenaONS_DriveMode::Flyer && It->IsImportant() && CanAttack(Gun, Who, **It))
		{
			return *It;
		}
	}
	return nullptr;
}

bool AArenaONS_Vehicle::IsImportant() const
{
	// (ImportantVehicle, IsArtillery)
	const ArenaArtVehicles::FVehicleArt* const Art = ArenaArtVehicles::Find(VehicleType);
	const FString Class = Art ? FString(Art->UE2Class) : FString();
	return FindSpecial(FArenaVehicleGun::EKind::Mortar) != INDEX_NONE || ArenaSP::IsKindOf(Class, TEXT("Onslaught.ONSHoverTank")) || ArenaSP::IsKindOf(Class, TEXT("OnslaughtFull.ONSMobileAssaultStation"));
}

float AArenaONS_Vehicle::GetBotRating(int32 ForTeam, bool bDefends) const
{
	const double Now = GetWorld()->GetTimeSeconds();
	const bool bOwn = Team == ForTeam;
	if (bWrecked || Health <= 0.f || (bOwn && Now < TeamUseTime) || Now < LostTime || (IsLocked() && !bOwn))
	{
		return 0.f;
	}
	if (bDefends && (FindSpecial(FArenaVehicleGun::EKind::Mortar) != INDEX_NONE || FindSpecial(FArenaVehicleGun::EKind::Implosion) != INDEX_NONE))
	{
		return 0.f; // (ONSArtillery, ONSMobileAssaultStation)
	}
	return GetBotData().Desireability * 0.5f * (1.f + GetHealthFraction());
}

void AArenaONS_Vehicle::LeaveByRule(const TCHAR* Why, float TeamUse, float Lost)
{
	const double Now = GetWorld()->GetTimeSeconds();
	if (Input.bUse || Now - EnterTime < 0.6)
	{
		return;
	}
	Input.bUse = true;
	TeamUseTime = TeamUse > 0.f ? Now + TeamUse : TeamUseTime;
	LostTime = Lost > 0.f ? Now + Lost : LostTime;
	UE_LOG(LogOpenUT2k4, Log, TEXT("Vehicle bot: %s gets out of the %s: %s"), *GetNameSafe(GetController()), *GetVehicleName(), Why);
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("Vehicle bot: it was at %s (%s), driven for %.1f s, on its way to %s, point %d of %d"), *(GetActorLocation() / ArenaUE2World::Scale).ToCompactString(), *GetActorRotation().ToCompactString(),
		Now - EnterTime, *(AIDestination / ArenaUE2World::Scale).ToCompactString(), AIPathIndex, AIPath.Num());
}

void AArenaONS_Vehicle::DecideToLeave(AController& Who)
{
	if (IsStand())
	{
		if (AITargetNode.Get() != GetPowerNode() || bAIAttackNode)
		{
			LeaveByRule(TEXT("is wanted elsewhere"), 0.f, 0.f); // (Bot.FindBestPathToward)
		}
		return;
	}
	const FBotData& Its = GetBotData();
	const FVector Here = GetActorLocation();
	const bool bFlies = GetSpec().Mode == EArenaONS_DriveMode::Flyer;
	constexpr double Unit = ArenaUE2World::Scale;
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleLeave), false, this);
	if (const AArenaONS_PowerNode* const Node = AITargetNode.Get())
	{
		const FVector There = Node->GetActorLocation();
		const double Far = FVector::Dist(Here, There);
		if (bAIAttackNode && Node->IsAttackableBy(Team))
		{
			// (its driver has no gun: he goes on on foot)
			if (GetGunOf(0) == INDEX_NONE && Far < Its.GetOutDist && ArenaDamage::IsFree(GetWorld(), Here, Node->GetAimPoint(), Query))
			{
				LeaveByRule(TEXT("no gun to attack with"), 6.f, 0.f);
			}
		}
		else if (Node->IsNeutral() || Node->IsConstructing() || Node->GetTeam() != Team)
		{
			// ONSSquadAI.FindPathToObjective
			if (Far < Its.GetOutDist && Here.Z - There.Z < 500.0 * Unit && ArenaDamage::IsFree(GetWorld(), Here, Node->GetAimPoint(), Query))
			{
				LeaveByRule(TEXT("at the node"), 6.f, 0.f);
			}
		}
		else if (Far < 1600.0 * Unit && !AITarget.IsValid())
		{
			LeaveByRule(TEXT("defends the node"), 6.f, 0.f); // (ONSSquadAI.CheckVehicle)
		}
	}
	else if (AIGoal.bGetOut && AIGoal.Point != INDEX_NONE)
	{
		// SquadAI.FindPathToObjective: at the objective's VehiclePath
		const FArenaRoads* const Roads = FArenaRoads::Get(GetWorld());
		if (Roads && Roads->HasReached(Here, Its.Body, AIGoal.Point) && !bAIHolds)
		{
			LeaveByRule(TEXT("at the objective's road"), 14.f, 0.f);
		}
	}
	else if (AIGoal.bGetOut && FVector::Dist2D(Here, AIDestination) < (Its.Body.Radius + 200.0) * Unit && !bAIHolds)
	{
		LeaveByRule(TEXT("at the objective"), 6.f, 0.f);
	}
	if (bAINoWay && !bFlies && !bAIHolds && !(AITargetNode.IsValid() && AITarget.IsValid()))
	{
		LeaveByRule(TEXT("no road there"), 0.f, 20.f); // (Bot.FindBestPathToward)
	}
	else if (AIStuckCount > 3)
	{
		// SquadAI.CheckVehicle (in an Assault team nobody gives a vehicle up)
		if (AIGoal.bMayBail)
		{
			LeaveByRule(TEXT("stuck"), 0.f, 20.f);
		}
		AIStuckCount = 0;
		AINextRepathTime = 0.f;
	}
	else if (const AArenaBotController* const Bot = Cast<AArenaBotController>(&Who); Bot && AIGoal.bMayBail && GetHealthFraction() < 0.125f && Bot->GetSkill() > 4.f + 7.f * FMath::FRand())
	{
		LeaveByRule(TEXT("about to blow up"), 0.f, 10.f);
	}
}

void AArenaONS_Vehicle::RepathAI(const FVector& Destination)
{
	AIPath.Reset();
	AIPathIndex = 0;
	bAINoWay = bAIOnRoad = false;
	UWorld* const World = GetWorld();
	if (!World || GetSpec().Mode == EArenaONS_DriveMode::Flyer || IsStand())
	{
		return;
	}
	if (const FArenaRoads* const Roads = FArenaRoads::Get(World))
	{
		const AArenaONS_PowerNode* const Node = AITargetNode.Get();
		const int32 Goal = Node ? Roads->Find(Node->UE2SourceName) : AIGoal.Point != INDEX_NONE ? AIGoal.Point : Roads->FindAt(Destination, 300.0);
		bAINoWay = !Roads->FindWay(*this, GetBotData().Body, Goal, Destination, Node ? Node : AIGoal.At.Get(), AIPath);
		bAIOnRoad = !bAINoWay;
		return;
	}
	const AArenaGameMode* const GM = World->GetAuthGameMode<AArenaGameMode>();
	AArenaNavGraph* const Nav = GM ? GM->GetNavGraph() : nullptr;
	TArray<EArenaNavLinkType> Links;
	TArray<FVector> Path;
	if (Nav && Nav->FindPath(GetActorLocation(), Destination, Path, Links))
	{
		AIPath = MoveTemp(Path);
	}
}
