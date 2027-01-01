#include "ArenaCoronas.h"
#include "ArenaBakedLight.h"
#include "ArenaEmitters.h"
#include "ArenaPickup.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeContentPrivate.h"
#include "ArenaUE2Looks.h"
#include "ArenaUE2World.h"
#include "OpenUT2k4.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/Texture2D.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "SceneView.h"

namespace ArenaCoronasLocal
{
	/** Half the width of a corona with DrawScale 1, over its distance times tan(half the horizontal 4:3 field of view). */
	constexpr double HalfWidth = 0.512;
	/** Fading in or out, per second. */
	constexpr float FadeRate = 2.77f;
	/** CoronaRotation 1 turns by this many rotator units per UE2 unit of distance. */
	constexpr double SpinPerUnit = 16.384;
	constexpr double RotatorToRadians = UE_DOUBLE_PI / 32768.0;
	/** Most line checks per frame. */
	constexpr int32 MaxTraces = 160;

	/** The colour of a halo in UE2's own (gamma) values. */
	FColor ColorOf(double Hue, double Saturation)
	{
		const FVector3f C = UArenaBakedLightSubsystem::HueColor(Hue, Saturation);
		auto Byte = [](float V) { return uint8(FMath::RoundToInt(255.f * FMath::Clamp(V, 0.f, 1.f))); };
		return FColor(Byte(C.X), Byte(C.Y), Byte(C.Z));
	}
	/** Whether the way from From, seen from the middle of an upright cylinder, meets it. From inside it only does towards the axis. */
	bool CrossesCylinder(const FVector& From, const FVector& Way, double Radius, double HalfHeight)
	{
		const double Along = From.X * Way.X + From.Y * Way.Y, Outside = From.SizeSquared2D() - Radius * Radius, Length = Way.SizeSquared2D();
		if (Outside <= 0.0 && FMath::Abs(From.Z) <= HalfHeight)
		{
			return Along < 0.0;
		}
		double Start = 0.0, End = 1.0;
		if (Length > UE_DOUBLE_SMALL_NUMBER)
		{
			const double Square = Along * Along - Length * Outside;
			if (Square < 0.0)
			{
				return false;
			}
			Start = FMath::Max(Start, (-Along - FMath::Sqrt(Square)) / Length);
			End = FMath::Min(End, (-Along + FMath::Sqrt(Square)) / Length);
		}
		else if (Outside > 0.0)
		{
			return false;
		}
		if (FMath::Abs(Way.Z) > UE_DOUBLE_SMALL_NUMBER)
		{
			const double Middle = -From.Z / Way.Z, Half = HalfHeight / FMath::Abs(Way.Z);
			Start = FMath::Max(Start, Middle - Half);
			End = FMath::Min(End, Middle + Half);
		}
		else if (FMath::Abs(From.Z) > HalfHeight)
		{
			return false;
		}
		return Start < End;
	}
	UTexture2D* LoadSheet(const FString& Path)
	{
		if (UTexture2D* Tex = ArenaRuntimeContent::LoadTextureByObjectPath(Path, true))
		{
			return Tex;
		}
		for (const FString& Base : ArenaRuntimePrivate::MaterialBaseTextures({ Path }))
		{
			if (UTexture2D* Tex = ArenaRuntimeContent::LoadTextureByObjectPath(Base, true))
			{
				return Tex;
			}
		}
		return nullptr;
	}
}

bool UArenaCoronaSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UArenaCoronaSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UArenaCoronaSubsystem, STATGROUP_Tickables);
}

void UArenaCoronaSubsystem::Switch(FName Tag, bool bOn)
{
	for (FCorona& C : Coronas)
	{
		if (!Tag.IsNone() && C.Tag == Tag)
		{
			C.bOff = !bOn;
		}
	}
}

void UArenaCoronaSubsystem::Begin(const TSharedPtr<FJsonObject>& Map)
{
	using namespace ArenaCoronasLocal;
	bHeadlights = ArenaUE2Looks::HasHeadlights(Map);
	const TArray<TSharedPtr<FJsonValue>>* Actors = nullptr;
	if (!Map.IsValid() || !Map->TryGetArrayField(TEXT("actors"), Actors) || Coronas.Num() > 0)
	{
		return;
	}
	const TSharedPtr<FJsonObject>* Defaults = nullptr;
	Map->TryGetObjectField(TEXT("class_defaults"), Defaults);
	constexpr double Scale = ArenaUE2World::Scale;
	for (const TSharedPtr<FJsonValue>& V : *Actors)
	{
		const TSharedPtr<FJsonObject> Record = V.IsValid() ? V->AsObject() : nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Chain = nullptr;
		if (!Record.IsValid() || !Record->TryGetArrayField(TEXT("class_chain"), Chain))
		{
			continue;
		}
		const bool bLight = Chain->ContainsByPredicate([](const TSharedPtr<FJsonValue>& C) { return C->AsString() == TEXT("Light"); });
		const TSharedPtr<FJsonObject>*Own = nullptr, *Class = nullptr;
		Record->TryGetObjectField(TEXT("properties"), Own);
		if (Defaults)
		{
			(*Defaults)->TryGetObjectField(Record->GetStringField(TEXT("class")), Class);
		}
		const FArenaUE2Props P = FArenaUE2Props::Merge(Class ? *Class : nullptr, Own ? *Own : nullptr);
		// (a script may switch one on that has a name of its own)
		const FName Tag = P.Name(TEXT("Tag"));
		const bool bOn = P.Bool(TEXT("bCorona"));
		if (!bOn && (Tag.IsNone() || Tag == FName(*Record->GetStringField(TEXT("class")))))
		{
			continue;
		}
		const TArray<TSharedPtr<FJsonValue>>& Skins = P.Array(TEXT("Skins"));
		const FString Skin = Skins.Num() > 0 ? FArenaUE2Props::ToString(Skins[0]) : FString();
		if (Skin.IsEmpty() || Skin == TEXT("None"))
		{
			continue; // (nothing to draw in UT2004 either)
		}
		const int32 Sheet = GetSheet(Skin);
		if (Sheet == INDEX_NONE)
		{
			continue;
		}
		FCorona& C = Coronas.AddDefaulted_GetRef();
		C.Tag = Tag;
		C.bOff = !bOn;
		C.Location = P.Vec(TEXT("Location")) * Scale;
		C.Color = ColorOf(P.Num(TEXT("LightHue")), P.Num(TEXT("LightSaturation")));
		const FVector Scale3D = P.Vec(TEXT("DrawScale3D"), FVector::OneVector);
		C.Scale = FVector2D(Scale3D) * (HalfWidth * P.Num(TEXT("DrawScale"), 1.0));
		if (Scale3D.X != Scale3D.Y)
		{
			C.Plate = P.Rot(TEXT("Rotation")).Quaternion();
		}
		C.Min = P.Num(TEXT("MinCoronaSize")) * Scale;
		C.Max = bLight ? FMath::Max(C.Min, P.Num(TEXT("MaxCoronaSize"), 1000.0) * Scale) : UE_DOUBLE_BIG_NUMBER;
		const double Radius = P.Num(TEXT("LightRadius"), bLight ? 64.0 : 0.0);
		C.Range = Radius > 0.0 ? 25.0 * (Radius + 1.0) * Scale : UE_DOUBLE_BIG_NUMBER; // (0: seen from anywhere)
		C.Angle = P.Num(TEXT("CoronaRotationOffset")) * RotatorToRadians;
		C.Spin = P.Num(TEXT("CoronaRotation")) * SpinPerUnit * RotatorToRadians / Scale;
		if (P.Bool(TEXT("bDirectionalCorona")))
		{
			C.Direction = P.Rot(TEXT("Rotation")).Vector();
		}
		if (!P.Bool(TEXT("bStatic"), bLight))
		{
			C.Ride.AttachTag = P.Name(TEXT("AttachTag"));
		}
		C.Sheet = Sheet;
	}
	if (Coronas.Num() > 0)
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("Coronas: %d, %d textures"), Coronas.Num(), Sheets.Num());
	}
}

int32 UArenaCoronaSubsystem::GetSheet(const FString& Texture)
{
	if (const int32* Known = SheetOf.Find(Texture))
	{
		return *Known;
	}
	int32& Out = SheetOf.Add(Texture, INDEX_NONE);
	UMaterialInterface* Master = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_ArenaCorona.M_ArenaCorona"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	UTexture2D* Tex = Master ? ArenaCoronasLocal::LoadSheet(Texture) : nullptr;
	if (Tex && !Holder)
	{
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		Holder = GetWorld()->SpawnActor<AActor>(Params);
		if (Holder)
		{
			Holder->Tags.Add(UArenaBakedLightSubsystem::OverlayTag);
		}
	}
	if (Tex && Holder)
	{
		UArenaParticleComponent* Comp = NewObject<UArenaParticleComponent>(Holder);
		UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(Master, Comp);
		ArenaRuntimeContent::SetMaterialTexture(*Material, TEXT("Base"), Tex);
		Comp->SetTranslucentSortPriority(ArenaUE2World::DrawHalos);
		Comp->RegisterComponent();
		Comp->SetParticleMaterial(Material);
		Out = Sheets.Add(Comp);
		Used.Add(false);
	}
	return Out;
}

void UArenaCoronaSubsystem::UpdateVehicles()
{
	using namespace ArenaCoronasLocal;
	constexpr double Scale = ArenaUE2World::Scale;
	Coronas.RemoveAllSwap([](const FCorona& C) { return C.Vehicle.IsStale(); });
	ArenaUE2Looks::ForEachVehicle(GetWorld(), [&](const AActor& Vehicle)
	{
		FArenaVehicleState State;
		const FArenaVehicleLook* Look = Vehicles.Contains(&Vehicle) ? nullptr : ArenaUE2Looks::VehicleLookOf(Vehicle, State);
		if (!Look || !State.bDriven)
		{
			return;
		}
		Vehicles.Add(&Vehicle);
		const auto Add = [&](const FVector& Offset, const FString& Texture, double Size, double Max, double Radius, bool bBrake)
		{
			const int32 Sheet = Texture.IsEmpty() ? INDEX_NONE : GetSheet(Texture);
			if (Sheet != INDEX_NONE)
			{
				FCorona& C = Coronas.AddDefaulted_GetRef();
				C.Sheet = Sheet;
				C.Scale = FVector2D(HalfWidth * Size);
				C.Max = Max * Scale;
				C.Range = 25.0 * (Radius + 1.0) * Scale;
				C.Spin = 10.0 * SpinPerUnit * RotatorToRadians / Scale;
				C.Vehicle = &Vehicle;
				C.Offset = Offset * Scale;
				C.bBrake = bBrake;
			}
		};
		for (const FVector& Offset : Look->Headlights)
		{
			Add(Offset, Look->HeadlightTexture, 0.4, Look->HeadlightSize, 100.0, false);
		}
		for (const FVector& Offset : Look->BrakeLights)
		{
			Add(Offset, Look->BrakeTexture, 0.3, 50.0, 64.0, true);
		}
	});
	for (FCorona& C : Coronas)
	{
		if (const AActor* Vehicle = C.Vehicle.Get())
		{
			FArenaVehicleState State;
			C.bOff = !ArenaUE2Looks::VehicleLookOf(*Vehicle, State) || !State.bDriven || Vehicle->IsHidden() || (C.bBrake && !State.bBrakes && !State.bReverses);
			const FTransform Frame = ArenaUE2Looks::VehicleFrameOf(*Vehicle);
			C.Location = Frame.TransformPosition(C.Offset);
			C.Direction = Frame.GetUnitAxis(EAxis::X) * (C.bBrake ? -1.0 : 1.0);
			C.Color = C.bBrake ? ColorOf(255.0, State.bBrakes ? 48.0 : 255.0) : State.Team == 0 ? ColorOf(255.0, 240.0) : ColorOf(128.0, 175.0);
		}
	}
}

void UArenaCoronaSubsystem::Tick(float DeltaTime)
{
	using namespace ArenaCoronasLocal;
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	if (bHeadlights)
	{
		UpdateVehicles();
	}
	if (Coronas.Num() == 0)
	{
		return;
	}
	TArray<TArray<UArenaParticleComponent::FDrawParticle>, TInlineAllocator<16>> Shown;
	TArray<FBox, TInlineAllocator<16>> Bounds;
	Shown.SetNum(Sheets.Num());
	Bounds.Init(FBox(ForceInit), Sheets.Num());

	const APlayerController* PC = World->GetFirstPlayerController();
	const ULocalPlayer* Player = PC ? PC->GetLocalPlayer() : nullptr;
	FSceneViewProjectionData View;
	if (Player && Player->ViewportClient && Player->ViewportClient->Viewport && Player->GetProjectionData(Player->ViewportClient->Viewport, View) && View.ProjectionMatrix.M[1][1] > 0.0)
	{
		const FMatrix ToScreen = View.ComputeViewProjectionMatrix();
		const FVector Eye = View.ViewOrigin;
		const FVector Forward = View.ViewRotationMatrix.GetColumn(2);
		const double Zoom = 4.0 / 3.0 / View.ProjectionMatrix.M[1][1];
		const double Now = World->GetTimeSeconds();
		FCollisionQueryParams Params(SCENE_QUERY_STAT(ArenaCorona), true);
		// (the own body does not hide what one sees with its eyes, nor does the vehicle one looks out of; seen from behind, they do)
		for (const AActor* Own : { PC->GetViewTarget(), static_cast<AActor*>(PC->GetPawn()) })
		{
			if (Own && FVector::DistSquared(Own->GetActorLocation(), Eye) < FMath::Square(150.0))
			{
				Params.AddIgnoredActor(Own);
			}
		}
		TArray<FOverlapResult> Around;
		World->OverlapMultiByChannel(Around, Eye, FQuat::Identity, ECC_Weapon, FCollisionShape::MakeSphere(0.1f), Params);
		for (const FOverlapResult& Body : Around)
		{
			const UPrimitiveComponent* const Part = Body.GetComponent();
			if (Part && Part->GetOwner() && Part->GetCollisionObjectType() != ECC_WorldStatic)
			{
				Params.AddIgnoredActor(Part->GetOwner());
			}
		}
		TArray<FVector4, TInlineAllocator<128>> Items; // (middle, radius)
		TArray<double, TInlineAllocator<128>> Heights;
		for (TActorIterator<AArenaPickup> It(World); It; ++It)
		{
			const FArenaPickupItem& Item = It->GetItem();
			if (Item.IsSet() && !Item.bLocker && Item.Radius > 0.f && It->IsAvailable())
			{
				Items.Add(FVector4(Item.Place, Item.Radius));
				Heights.Add(Item.HalfHeight);
			}
		}
		const auto IsBehindItem = [&](const FVector& To)
		{
			for (int32 i = 0; i < Items.Num(); ++i)
			{
				if (CrossesCylinder(Eye - FVector(Items[i]), To - Eye, Items[i].W, Heights[i]))
				{
					return true;
				}
			}
			return false;
		};
		int32 Traces = 0;
		const int32 First = NextCorona < Coronas.Num() ? NextCorona : 0;
		for (int32 n = 0; n < Coronas.Num(); ++n)
		{
			const int32 Index = (First + n) % Coronas.Num();
			FCorona& C = Coronas[Index];
			if (!C.Ride.AttachTag.IsNone())
			{
				FTransform Frame(C.Location);
				C.Ride.Follow(World, Frame);
				C.Location = Frame.GetLocation();
			}
			const FVector ToLight = C.Location - Eye;
			const double Distance = ToLight.Size();
			const FVector4 Screen = ToScreen.TransformFVector4(FVector4(C.Location, 1.0));
			const bool bOnScreen = Screen.W > 0.0 && FMath::Abs(Screen.X) <= Screen.W && FMath::Abs(Screen.Y) <= Screen.W;
			double Size = 1.0;
			if (!C.Direction.IsZero())
			{
				Size = Distance > 0.0 ? -(C.Direction | ToLight) / Distance : 0.0;
			}
			bool bVisible = bOnScreen && Distance < C.Range && Distance > 1.0 && Size > 0.0 && !C.bOff;
			if (bVisible && Now >= C.NextTrace && Traces < MaxTraces)
			{
				++Traces;
				FCollisionQueryParams Others = Params;
				Others.AddIgnoredActor(C.Vehicle.Get());
				C.bClear = !World->LineTraceTestByChannel(Eye, C.Location, ECC_Weapon, Others) && !IsBehindItem(C.Location);
				NextCorona = Index + 1;
				C.NextTrace = Now + (Coronas.Num() > MaxTraces ? 0.03 : 0.0);
			}
			bVisible &= C.bClear;
			C.Fade = FMath::Clamp(C.Fade + (bVisible ? DeltaTime : -DeltaTime) * FadeRate, 0.f, 1.f);
			if (C.Fade <= 0.f || !bOnScreen || Size <= 0.0)
			{
				continue;
			}
			const double Grows = Distance * Zoom * Size;
			const FVector2D Half(FMath::Clamp(Grows * C.Scale.X, C.Min, C.Max), FMath::Clamp(Grows * C.Scale.Y, C.Min, C.Max));
			UArenaParticleComponent::FDrawParticle Quad;
			Quad.Location = FVector3f(C.Location);
			Quad.Size = FVector2f(Half);
			float Strength = C.Fade;
			if (C.Plate)
			{
				Quad.Facing = UArenaParticleComponent::EFacing::Fixed;
				Quad.U = FVector3f(C.Plate->GetAxisX());
				Quad.V = FVector3f(C.Plate->GetAxisY());
				Quad.UV = FVector4f(0.f, 0.f, 1.f, 1.f);
				Strength *= FMath::Sqrt(FMath::Max(0.f, 1.f - float((Forward ^ C.Plate->GetAxisZ()).Size())));
			}
			else
			{
				Quad.Angle = float(FMath::Fmod(C.Angle + C.Spin * Distance, UE_DOUBLE_TWO_PI));
			}
			Quad.Color = C.Color;
			Quad.Color.A = uint8(FMath::RoundToInt(255.f * Strength));
			Shown[C.Sheet].Add(Quad);
			Bounds[C.Sheet] += FBox::BuildAABB(C.Location, FVector(Half.Size()));
		}
	}
	for (int32 i = 0; i < Sheets.Num(); ++i)
	{
		if (Sheets[i] && (Shown[i].Num() > 0 || Used[i]))
		{
			Used[i] = Shown[i].Num() > 0;
			Sheets[i]->SetParticles(MoveTemp(Shown[i]));
			Sheets[i]->SetWorldBounds(Bounds[i], Bounds[i].GetCenter());
		}
	}
}
