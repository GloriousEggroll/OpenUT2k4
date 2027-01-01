#include "ArenaMapFigure.h"
#include "ArenaArt.h"
#include "ArenaMapPart.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaScriptAnim.h"
#include "Net/UE2NetModWeapons.h"
#include "OpenUT2k4.h"
#include "Animation/AnimSequence.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "TimerManager.h"

namespace ArenaMapFigureLocal
{
	/** What the scripts of the classes play. (Those that a map brings with it run their own: UScript/ArenaScriptActor.) */
	struct FPlays
	{
		const TCHAR* Class;
		const TCHAR* Resting;
		float Tween;
		const TCHAR* Waking;
	};
	const FPlays Plays[] = {
		{ TEXT("Shark"), TEXT("path"), 0.f, nullptr },
		{ TEXT("DECO_Convoy_BoxStraps"), TEXT("Wind"), 0.1f, nullptr },
		{ TEXT("TankVictim"), TEXT("Sleep"), 0.25f, TEXT("WakeUp") } };
	/** TankVictim: seconds that it stays awake. */
	constexpr float AwakeTime = 15.f;

	FString MeshOf(const FArenaUE2ActorDesc& Desc)
	{
		FString Path;
		return Desc.Json.IsValid() && Desc.Json->TryGetStringField(TEXT("mesh"), Path) && Path != TEXT("None") ? Path : FString();
	}
}

AArenaMapFigure::AArenaMapFigure()
{
	PrimaryActorTick.bCanEverTick = true;
	Mesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("Mesh"));
	RootComponent = Mesh;
	AArenaMapPart::SetUpMesh(*Mesh);
	FArenaScriptAnim::Prepare(*Mesh);
	// (a shark swims far away from where its mesh is stored: it has to be known where it is before it is seen)
	Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	SetActorEnableCollision(false);
}

bool AArenaMapFigure::Is(const FArenaUE2ActorDesc& Desc, const UWorld& World)
{
	double DrawType = 0.0;
	if (!Desc.Json.IsValid() || !Desc.Json->TryGetNumberField(TEXT("draw_type"), DrawType) || DrawType != 2.0 || Desc.bHidden || ArenaMapFigureLocal::MeshOf(Desc).IsEmpty())
	{
		return false;
	}
	// (a server sends its TankVictims, and what they play)
	return Desc.IsA(TEXT("Decoration")) || Desc.IsA(TEXT("StaticMeshActor")) || (Desc.IsA(TEXT("TankVictim")) && !ArenaUE2World::IsUE2NetWorld(&World));
}

void AArenaMapFigure::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	using namespace ArenaMapFigureLocal;
	Tag = Desc.Tag;
	const FString Path = MeshOf(Desc);
	Mesh->SetSkeletalMeshAsset(ArenaArt::Load<USkeletalMesh>(UE2NetModWeapons::ArtPathOf(TEXT("SkeletalMeshes"), Path)));
	if (!Mesh->GetSkeletalMeshAsset())
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("MapFigure: %s has no mesh %s"), *Desc.Name, *Path);
	}
	AnimPrefix = UE2NetModWeapons::AnimPrefixForMesh(Path);
	for (int32 i = 0; i < Desc.Skins.Num() && i < Mesh->GetNumMaterials(); ++i)
	{
		if (UMaterialInterface* Skin = Desc.Skins[i].IsEmpty() || Desc.Skins[i] == TEXT("None") ? nullptr : ArenaRuntimeContent::LoadMaterialByObjectPath(Desc.Skins[i]))
		{
			Mesh->SetMaterial(i, Skin);
		}
	}
	for (const FPlays& P : Plays)
	{
		if (Desc.IsA(P.Class))
		{
			Resting = P.Resting;
			RestTween = P.Tween;
			Waking = P.Waking;
			break;
		}
	}
	SetActorTransform(Desc.MeshTransform(Desc.Location, Desc.Rotation));

	Look = FArenaActorLook();
	Look.Glow = uint8(FMath::Clamp(int32(Desc.Props.Num(TEXT("AmbientGlow"))), 0, 255));
	Look.bUnlit = Desc.Props.Bool(TEXT("bUnlit"));
	Look.MaxLights = uint8(FMath::Clamp(int32(Desc.Props.Num(TEXT("MaxLights"), 4.0)), 0, 8));
	Look.bDynamicLights = Desc.Props.Bool(TEXT("bUseDynamicLights"));
	Look.bSpecialLit = Desc.Props.Bool(TEXT("bSpecialLit"));
	Look.bProjectors = Desc.Props.Bool(TEXT("bAcceptsProjectors"), true);
}

void AArenaMapFigure::BeginPlay()
{
	Super::BeginPlay();
	Sleep();
}

void AArenaMapFigure::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (Mesh->GetSkeletalMeshAsset())
	{
		ArenaRuntimeSkeletal::CoverPose(*Mesh);
	}
}

float AArenaMapFigure::Play(const TCHAR* Sequence, float Tween, bool bLoop)
{
	UAnimSequence* const Anim = AnimPrefix.IsEmpty() ? nullptr : ArenaArt::Load<UAnimSequence>(*(AnimPrefix + Sequence));
	return Anim ? FArenaScriptAnim::Play(*Mesh, Anim, 1.f, Tween, bLoop) : 0.f;
}

void AArenaMapFigure::Sleep()
{
	bResting = true;
	if (!Resting.IsEmpty() && Play(*Resting, RestTween, true) <= 0.f)
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("MapFigure: no animation %s%s"), *AnimPrefix, *Resting);
	}
}

void AArenaMapFigure::Trigger(AActor* Other, APawn* EventInstigator)
{
	if (!bResting || Waking.IsEmpty())
	{
		return;
	}
	bResting = false;
	if (const float Seconds = Play(*Waking, 0.f, false); Seconds > 0.f)
	{
		GetWorldTimerManager().SetTimer(Timer, this, &AArenaMapFigure::WokenUp, Seconds, false);
	}
}

void AArenaMapFigure::WokenUp()
{
	Play(TEXT("Idle"), 0.1f, true);
	GetWorldTimerManager().SetTimer(Timer, this, &AArenaMapFigure::Sleep, ArenaMapFigureLocal::AwakeTime, false);
}
