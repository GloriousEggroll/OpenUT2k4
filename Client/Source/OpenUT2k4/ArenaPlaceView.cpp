#include "ArenaPlaceView.h"

#include "ArenaDamage.h"
#include "ArenaScriptEffects.h"
#include "ArenaCharacter.h"
#include "ArenaUE2World.h"
#include "ArenaViewShake.h"
#include "OpenUT2k4.h"
#include "Camera/CameraTypes.h"
#include "Components/PrimitiveComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "SceneView.h"
#include "SceneViewExtension.h"

namespace ArenaPlaceViewLocal
{
	/** UE2 draws what is bOwnerNoSee unless one looks out of its owner, and what is bOnlyOwnerSee only then: from behind (bBehindView) nobody does. */
	class FWhole final : public FWorldSceneViewExtension
	{
	public:
		FWhole(const FAutoRegister& Auto, UWorld* World)
			: FWorldSceneViewExtension(Auto, World)
		{
		}

		virtual void SetupView(FSceneViewFamily& Family, FSceneView& View) override
		{
			const AArenaCharacter* const Seen = Cast<AArenaCharacter>(View.ViewActor.Get());
			if (Seen && !Seen->IsViewedInFirstPerson())
			{
				View.ViewActor = nullptr;
			}
		}
	};
}

// ---------------------------------------------------------------------------------------------
// AArenaPlaceView
// ---------------------------------------------------------------------------------------------

AArenaPlaceView::AArenaPlaceView()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

const AActor* AArenaPlaceView::GetWatched(const UWorld* World)
{
	const APlayerController* const Player = World ? World->GetFirstPlayerController() : nullptr;
	const AActor* const Seen = Player ? Player->GetViewTarget() : nullptr;
	const AArenaPlaceView* const Place = Cast<AArenaPlaceView>(Seen);
	const AArenaCharacter* const Someone = Cast<AArenaCharacter>(Seen);
	return Place ? Place->Of.Get() : Someone ? Someone->AsViewTarget() : Seen;
}

FVector AArenaPlaceView::GetPivot(const FVector& Place)
{
	return Place + FVector(0.0, 0.0, 12.0 * ArenaUE2World::Scale);
}

void AArenaPlaceView::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	if (UArenaViews* const Views = Camera.IsEmpty() ? nullptr : UArenaViews::Get(this))
	{
		const FTransform Frame = Views->GetFrame(Camera);
		SetActorLocationAndRotation(GetPivot(Frame.GetLocation()), Frame.GetRotation());
	}
	APlayerController* const Player = GetWorld()->GetFirstPlayerController();
	if (bFixed && Player)
	{
		Player->SetControlRotation(GetActorRotation()); // (GameEnded.PlayerMove)
	}
	const FRotator View = Player ? Player->GetControlRotation() : GetActorRotation();
	if (const AActor* const Its = Wreck.IsSet() ? Of.Get() : nullptr)
	{
		constexpr double S = ArenaUE2World::Scale;
		constexpr double Speed = 500.0 * S, Wide = 40.0 * S; // (Vehicle.CameraSpeed)
		Wreck->Distance = FMath::FInterpConstantTo(Wreck->Distance, Wreck->Goal, double(DeltaTime), Speed);
		const FVector At = Its->GetActorLocation() + Its->GetActorQuat().RotateVector(Wreck->LookAt) + Wreck->Above;
		FHitResult Hit;
		const bool bInWay = ArenaDamage::TraceBox(GetWorld(), At, At - View.Vector() * Wreck->Distance, FVector(Wide), FCollisionQueryParams(SCENE_QUERY_STAT(ArenaWreckView), false, Its), Hit, false, UArenaScriptEffects::GetClassOf(*Its));
		SetActorLocation(At - View.Vector() * (bInWay ? double(Hit.Distance) : Wreck->Distance));
		ArenaViewShake::SeesVehicle(GetWorld());
	}
	const double Room = Distance > 0.0 ? GetRoomBehind(*GetWorld(), GetActorLocation(), View, Distance, this) : 0.0;
	OutResult.Location = GetActorLocation() - View.Vector() * Room;
	OutResult.Rotation = View;
	OutResult.bUseFirstPersonParameters = false;
}

double AArenaPlaceView::GetRoomBehind(const UWorld& World, const FVector& Place, const FRotator& Look, double Distance, const AActor* Seen)
{
	constexpr double S = ArenaUE2World::Scale;
	FHitResult Hit;
	const FVector End = Place - Look.Vector() * (Distance + 30.0 * S);
	return ArenaDamage::TraceBox(&World, Place, End, FVector(10.0 * S), FCollisionQueryParams(SCENE_QUERY_STAT(ArenaBehindView), false, Seen), Hit) ? FMath::Min(double(Hit.Distance), Distance) : Distance;
}

// ---------------------------------------------------------------------------------------------
// UArenaViews
// ---------------------------------------------------------------------------------------------

UArenaViews* UArenaViews::Get(const UObject* WorldContext)
{
	const UWorld* const World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UArenaViews>() : nullptr;
}

bool UArenaViews::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UArenaViews::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	Whole = FSceneViewExtensions::NewExtension<ArenaPlaceViewLocal::FWhole>(&InWorld);
}

void UArenaViews::Deinitialize()
{
	Whole.Reset();
	Super::Deinitialize();
}

void UArenaViews::Begin(const TSharedPtr<FJsonObject>& Map)
{
	Cameras.Reset();
	EndScene.Reset();
	const TArray<TSharedPtr<FJsonValue>>* Actors = nullptr;
	if (!Map.IsValid() || !Map->TryGetArrayField(TEXT("actors"), Actors))
	{
		return;
	}
	const TSharedPtr<FJsonObject>* Defaults = nullptr;
	Map->TryGetObjectField(TEXT("class_defaults"), Defaults);
	constexpr double Scale = ArenaUE2World::Scale;
	for (const TSharedPtr<FJsonValue>& V : *Actors)
	{
		const TSharedPtr<FJsonObject> Record = V.IsValid() ? V->AsObject() : nullptr;
		FString Class;
		if (!Record.IsValid() || !Record->TryGetStringField(TEXT("class"), Class) || !Class.StartsWith(TEXT("ASCinematic_")))
		{
			continue;
		}
		const TSharedPtr<FJsonObject>*Own = nullptr, *Its = nullptr;
		Record->TryGetObjectField(TEXT("properties"), Own);
		if (Defaults)
		{
			(*Defaults)->TryGetObjectField(Class, Its);
		}
		const FArenaUE2Props P = FArenaUE2Props::Merge(Its ? *Its : nullptr, Own ? *Own : nullptr);
		FString Tag;
		Record->TryGetStringField(TEXT("tag"), Tag);
		if (Class == TEXT("ASCinematic_SceneManager"))
		{
			if (Tag.Equals(TEXT("OutroScene"), ESearchCase::IgnoreCase))
			{
				EndScene = FScene{ P.Name(TEXT("CameraTag")), P.Name(TEXT("EventSceneStarted")), P.Name(TEXT("EventSceneEnded")) };
			}
			continue;
		}
		FArenaMapCamera& C = Cameras.AddDefaulted_GetRef();
		Record->TryGetStringField(TEXT("name"), C.Name);
		C.Tag = FName(*Tag);
		C.Next = P.Name(TEXT("NextCameraTag"));
		C.Viewing = P.Name(TEXT("EventViewingCamera"));
		const float Length = float(P.Num(TEXT("ShotLength"), 2.0));
		C.Length = Length == 0.f ? 2.f : Length;
		C.bActive = P.Bool(TEXT("bInitiallyActive"), true);
		const FArenaUE2Props Default = FArenaUE2Props::Merge(Its ? *Its : nullptr, nullptr);
		C.Radius = Default.Num(TEXT("CollisionRadius"), 22.0) * Scale;
		C.Lift = (Default.Num(TEXT("CollisionHeight"), 22.0) - P.Num(TEXT("CollisionHeight"), 22.0)) * Scale;
		C.Frame = FTransform(P.Rot(TEXT("Rotation")), P.Vec(TEXT("Location")) * Scale);
		C.Ride.AttachTag = P.Name(TEXT("AttachTag"));
	}
	if (Cameras.Num() > 0)
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("Map cameras: %d%s"), Cameras.Num(), EndScene.IsSet() ? TEXT(", with a scene for the attackers' victory") : TEXT(""));
	}
}

const FArenaMapCamera* UArenaViews::FindCamera(const FString& Name) const
{
	return Cameras.FindByPredicate([&Name](const FArenaMapCamera& C) { return C.Name.Equals(Name, ESearchCase::IgnoreCase); });
}

const FArenaMapCamera* UArenaViews::FindTagged(FName Tag) const
{
	return Tag.IsNone() ? nullptr : Cameras.FindByPredicate([Tag](const FArenaMapCamera& C) { return C.Tag == Tag; });
}

FTransform UArenaViews::GetFrame(const FString& Name)
{
	FArenaMapCamera* const C = const_cast<FArenaMapCamera*>(FindCamera(Name));
	if (!C)
	{
		return FTransform::Identity;
	}
	FTransform Frame = C->Frame;
	C->Ride.Follow(GetWorld(), Frame);
	Frame.AddToTranslation(FVector(0.0, 0.0, C->Lift));
	return Frame;
}
