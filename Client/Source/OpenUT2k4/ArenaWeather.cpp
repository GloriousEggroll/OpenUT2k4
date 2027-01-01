#include "ArenaWeather.h"
#include "ArenaBakedLight.h"
#include "ArenaEmitters.h"
#include "ArenaUE2World.h"
#include "ArenaWorldZones.h"
#include "OpenUT2k4.h"
#include "Dom/JsonObject.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "SceneView.h"

namespace ArenaWeatherLocal
{
	constexpr double Scale = ArenaUE2World::Scale;
	/** How far from the eye the middle of the weather is. */
	constexpr double Ahead = 300.0 * Scale;
	/** Snow: the most X and Y change at once, and what they may be without being slowed down, and how much they are. */
	constexpr double Drift = 20.0 * Scale, DriftLimit = 40.0 * Scale, DriftSlow = 0.75;
	/** Seconds of its way that a drop of rain is long. */
	constexpr double Streak = 0.03;
	/** The share of life left at which a particle is brightest. */
	constexpr float Brightest = 0.05f;
	/** The vertex colour counts twice. */
	constexpr float Gain = 2.f;
	/** Units: what is larger than this is brighter as well. */
	constexpr float PlainSize = 2.f;
	/** Places on the sky looked at in each picture, lines drawn to those in view, and seconds that the sky counts as seen after one came through. */
	constexpr int32 SkyTries = 256, SkyLines = 16;
	constexpr double SkyMemory = 0.5;

	TAutoConsoleVariable<bool> CVarWeather(TEXT("arena.Weather"), true, TEXT("Rain and snow of UT2004's maps."));

	/** A UE2 Range: min and max in either order. */
	FVector2D RangeOf(const TSharedPtr<FJsonObject>& In, const FVector2D& Default)
	{
		FVector2D Out = Default;
		if (In.IsValid())
		{
			In->TryGetNumberField(TEXT("Min"), Out.X);
			In->TryGetNumberField(TEXT("Max"), Out.Y);
		}
		return Out;
	}
	TSharedPtr<FJsonObject> Child(const TSharedPtr<FJsonObject>& In, const TCHAR* Name)
	{
		const TSharedPtr<FJsonObject>* Out = nullptr;
		return In.IsValid() && In->TryGetObjectField(Name, Out) ? *Out : nullptr;
	}
	double Any(const FVector2D& Range)
	{
		return FMath::Lerp(Range.X, Range.Y, double(FMath::FRand()));
	}
}

bool UArenaWeatherSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UArenaWeatherSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UArenaWeatherSubsystem, STATGROUP_Tickables);
}

void UArenaWeatherSubsystem::Begin(const TSharedPtr<FJsonObject>& Map, TArray<FVector>&& Sky)
{
	using namespace ArenaWeatherLocal;
	const TArray<TSharedPtr<FJsonValue>>* Actors = nullptr;
	if (!Map.IsValid() || !Map->TryGetArrayField(TEXT("actors"), Actors) || Weathers.Num() > 0 || GetWorld()->GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	const TSharedPtr<FJsonObject> Defaults = Child(Map, TEXT("class_defaults"));
	TMultiMap<FName, int32> Tagged; // (Tag -> actor index of the volumes)
	AActor* Holder = nullptr;
	TArray<FName> Tags;
	for (const TSharedPtr<FJsonValue>& V : *Actors)
	{
		const TSharedPtr<FJsonObject> Record = V.IsValid() ? V->AsObject() : nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Chain = nullptr;
		if (!Record.IsValid() || !Record->TryGetArrayField(TEXT("class_chain"), Chain))
		{
			continue;
		}
		const auto IsA = [Chain](const TCHAR* Class) { return Chain->ContainsByPredicate([Class](const TSharedPtr<FJsonValue>& C) { return C->AsString() == Class; }); };
		const TSharedPtr<FJsonObject> Own = Child(Record, TEXT("properties"));
		if (IsA(TEXT("SkyZoneInfo")) && Own.IsValid() && !SkyEye)
		{
			SkyEye = FArenaUE2Props::Merge(nullptr, Own).Vec(TEXT("Location")) * Scale;
		}
		if (IsA(TEXT("Volume")))
		{
			Tagged.Add(FName(Record->GetStringField(TEXT("tag"))), int32(Record->GetNumberField(TEXT("index"))));
		}
		if (!IsA(TEXT("xWeatherEffect")))
		{
			continue;
		}
		const TSharedPtr<FJsonObject> Class = Child(Defaults, *Record->GetStringField(TEXT("class")));
		const FArenaUE2Props P = FArenaUE2Props::Merge(Class, Own);
		const auto Struct = [&](const TCHAR* Name)
		{
			const TSharedPtr<FJsonObject> Mine = Child(Own, Name);
			return Mine.IsValid() ? Mine : Child(Class, Name);
		};
		const TArray<TSharedPtr<FJsonValue>>& Skins = P.Array(TEXT("Skins"));
		const FString Skin = Skins.Num() > 0 ? FArenaUE2Props::ToString(Skins[0]) : FString();
		if (P.Bool(TEXT("bHidden")) || Skin.IsEmpty() || Skin == TEXT("None"))
		{
			continue;
		}
		if (!Holder)
		{
			FActorSpawnParameters Params;
			Params.ObjectFlags |= RF_Transient;
			Holder = GetWorld()->SpawnActor<AActor>(Params);
			if (!Holder)
			{
				return;
			}
			Holder->Tags.Add(UArenaBakedLightSubsystem::OverlayTag);
		}
		UArenaParticleComponent* const Comp = NewObject<UArenaParticleComponent>(Holder);
		if (!Comp->SetSkin(Skin, int32(P.Num(TEXT("Style"), 3.0)), Gain))
		{
			UE_LOG(LogOpenUT2k4, Warning, TEXT("Weather: no texture %s"), *Skin);
			continue;
		}
		Comp->SetTranslucentSortPriority(ArenaUE2World::DrawParticles);
		Comp->RegisterComponent();
		Sheets.Add(Comp);

		FWeather& W = Weathers.AddDefaulted_GetRef();
		W.Name = Record->GetStringField(TEXT("name"));
		W.bRain = int32(P.Num(TEXT("WeatherType"), 1.0)) == 0; // (WT_Rain, WT_Snow, WT_Dust)
		W.MaxDistance = P.Num(TEXT("maxPclEyeDist"), 590.0) * Scale;
		W.Deviation = P.Num(TEXT("deviation"), 0.4);
		W.Glow = float(P.Num(TEXT("ScaleGlow"), 1.0));
		W.Columns = FMath::Clamp(int32(P.Num(TEXT("numCols"), 4.0)), 1, 64);
		W.Rows = FMath::Clamp(int32(P.Num(TEXT("numRows"), 4.0)), 1, 64);
		W.Direction = P.Vec(TEXT("spawnVel"), FVector::DownVector);
		const TSharedPtr<FJsonObject> Box = Struct(TEXT("Position"));
		const FVector2D X = RangeOf(Child(Box, TEXT("X")), FVector2D(-300.0, 300.0)), Y = RangeOf(Child(Box, TEXT("Y")), FVector2D(-300.0, 300.0)),
			Z = RangeOf(Child(Box, TEXT("Z")), FVector2D(-100.0, 300.0));
		W.From = FVector(X.X, Y.X, Z.X) * Scale;
		W.To = FVector(X.Y, Y.Y, Z.Y) * Scale;
		W.Speed = RangeOf(Struct(TEXT("Speed")), FVector2D(100.0, 200.0)) * Scale;
		W.Life = RangeOf(Struct(TEXT("Life")), FVector2D(3.0, 4.0));
		W.Size = RangeOf(Struct(TEXT("Size")), FVector2D(4.0, 5.0)) * Scale;
		W.Particles.SetNum(FMath::Clamp(int32(P.Num(TEXT("numParticles"), 1024.0)), 0, 20000));
		Tags.Add(FName(Record->GetStringField(TEXT("tag"))));
	}
	if (Weathers.Num() == 0)
	{
		return;
	}
	SkySurfaces = MoveTemp(Sky);
	// the volumes that keep it out
	TMap<int32, TSharedPtr<FJsonObject>> Shapes;
	const TArray<TSharedPtr<FJsonValue>>* Volumes = nullptr;
	if (const TSharedPtr<FJsonObject> Markers = Child(Map, TEXT("markers")); Markers.IsValid() && Markers->TryGetArrayField(TEXT("volumes"), Volumes))
	{
		for (const TSharedPtr<FJsonValue>& V : *Volumes)
		{
			double Index = -1.0;
			if (const TSharedPtr<FJsonObject> Marker = V.IsValid() ? V->AsObject() : nullptr; Marker.IsValid() && Marker->TryGetNumberField(TEXT("actor_index"), Index))
			{
				Shapes.Add(int32(Index), Marker);
			}
		}
	}
	for (int32 i = 0; i < Weathers.Num(); ++i)
	{
		FWeather& W = Weathers[i];
		TArray<int32> Its;
		Tagged.MultiFind(Tags[i], Its);
		for (const int32 Index : Its)
		{
			const TSharedPtr<FJsonObject>* const Marker = Shapes.Find(Index);
			FArenaBrushShape Shape;
			if (Marker && Shape.Load(*Marker) && Shape.IsValid())
			{
				W.Blockers.Add(MoveTemp(Shape));
			}
		}
		UE_LOG(LogOpenUT2k4, Log, TEXT("Weather: %s, %s, %d particles, %d of %d volumes keep it out"), *W.Name, W.bRain ? TEXT("rain") : TEXT("snow"), W.Particles.Num(),
			W.Blockers.Num(), Its.Num());
	}
}

void UArenaWeatherSubsystem::Start(const FWeather& W, FParticle& P, const FVector& Middle) const
{
	using namespace ArenaWeatherLocal;
	P.Location = Middle + FVector(Any({ W.From.X, W.To.X }), Any({ W.From.Y, W.To.Y }), Any({ W.From.Z, W.To.Z }));
	P.Velocity = W.Direction * Any(W.Speed);
	const double Seconds = FMath::Max(Any(W.Life), 0.01);
	P.Life = 1.f;
	P.PerSecond = float(1.0 / Seconds);
	P.Size = float(Any(W.Size));
	P.Frame = FMath::RandHelper(W.Columns * W.Rows);
	P.HitLife = 0.f;
	const FVector End = P.Location + P.Velocity * Seconds;
	const FBox Way(FVector::Min(P.Location, End), FVector::Max(P.Location, End));
	for (const FArenaBrushShape& Shape : W.Blockers)
	{
		double Time;
		FVector Normal;
		if (!Shape.Bounds.Intersect(Way))
		{
			continue;
		}
		if (Shape.Encompasses(P.Location))
		{
			P.HitLife = 1.f;
			return;
		}
		if (Shape.LineCheck(P.Location, End, Time, Normal))
		{
			P.HitLife = FMath::Max(P.HitLife, float(1.0 - Time));
		}
	}
}

bool UArenaWeatherSubsystem::IsSkyInView(const FMatrix& ToScreen, const FVector& Eye)
{
	using namespace ArenaWeatherLocal;
	// UT2004 follows the zone portals from the eye. Here lines through the open space of the level show the same: some places on the
	// sky are tried in each picture, so it takes a moment until a small opening is found or missed.
	const double Now = GetWorld()->GetTimeSeconds();
	const UArenaWorldZoneSubsystem* const Zones = GetWorld()->GetSubsystem<UArenaWorldZoneSubsystem>();
	const int32 Triangles = SkySurfaces.Num() / 3;
	int32 Lines = SkyLines;
	for (int32 Try = SkySeen < 0.0 ? 1 : 0; Zones && Triangles > 0 && Try < SkyTries && Lines > 0; ++Try)
	{
		// (first where it was last seen)
		const FVector* const Corner = &SkySurfaces[FMath::RandHelper(Triangles) * 3];
		const double A = FMath::Sqrt(FMath::FRand()), B = FMath::FRand();
		const FVector Point = Try == 0 ? SkySpot : Corner[0] * (1.0 - A) + Corner[1] * (A * (1.0 - B)) + Corner[2] * (A * B);
		const FVector4 C = ToScreen.TransformPosition(Point);
		if (C.W > 0.0 && FMath::Abs(C.X) <= C.W && FMath::Abs(C.Y) <= C.W)
		{
			--Lines;
			if (Zones->IsOpen(Eye, Point + (Eye - Point).GetSafeNormal()))
			{
				SkySeen = Now;
				SkySpot = Point;
				return true;
			}
		}
	}
	return SkySeen >= 0.0 && Now - SkySeen < SkyMemory;
}

void UArenaWeatherSubsystem::Tick(float DeltaTime)
{
	using namespace ArenaWeatherLocal;
	Super::Tick(DeltaTime);
	if (Weathers.Num() == 0)
	{
		return;
	}
	const APlayerController* const PC = GetWorld()->GetFirstPlayerController();
	const ULocalPlayer* const Player = PC ? PC->GetLocalPlayer() : nullptr;
	FSceneViewProjectionData View;
	if (!CVarWeather.GetValueOnGameThread() || !Player || !Player->ViewportClient || !Player->ViewportClient->Viewport
		|| !Player->GetProjectionData(Player->ViewportClient->Viewport, View))
	{
		for (UArenaParticleComponent* const Sheet : Sheets)
		{
			Sheet->SetVisibility(false);
		}
		return;
	}
	const FMatrix ToScreen = View.ComputeViewProjectionMatrix();
	const FVector Eye = View.ViewOrigin, Right = View.ViewRotationMatrix.GetColumn(0), Up = View.ViewRotationMatrix.GetColumn(1);
	const bool bSky = SkyEye && IsSkyInView(ToScreen, Eye);
	const FVector Before = bSky ? *SkyEye : LastEye.Get(Eye);
	const FVector Middle = Eye + (Eye - Before).GetSafeNormal() * Ahead;
	LastEye = Eye;
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("Weather: eye %s, %d sky corners, in view %d, its eye %s, middle %s off"), *(Eye / Scale).ToCompactString(), SkySurfaces.Num(),
		bSky, SkyEye ? *(*SkyEye / Scale).ToCompactString() : TEXT("none"), *((Middle - Eye) / Scale).ToCompactString());

	for (int32 i = 0; i < Weathers.Num(); ++i)
	{
		FWeather& W = Weathers[i];
		TArray<UArenaParticleComponent::FDrawParticle> Quads;
		Quads.Reserve(W.Particles.Num());
		FBox Bounds(ForceInit);
		for (FParticle& P : W.Particles)
		{
			const FVector Was = P.Location;
			P.Life -= P.PerSecond * DeltaTime;
			const bool bNew = P.Life <= 0.f || FVector::DistSquared(P.Location, Eye) >= FMath::Square(W.MaxDistance);
			if (bNew)
			{
				Start(W, P, Middle);
			}
			else if (P.Life >= P.HitLife)
			{
				P.Location += P.Velocity * DeltaTime;
				if (!W.bRain && FMath::FRand() < W.Deviation)
				{
					for (double* const V : { &P.Velocity.X, &P.Velocity.Y })
					{
						*V += FMath::FRandRange(-Drift, Drift);
						*V *= FMath::Abs(*V) > DriftLimit ? DriftSlow : 1.0;
					}
				}
			}
			if (P.Life < P.HitLife || P.HitLife >= 1.f)
			{
				continue;
			}
			const double Near = 1.0 - FVector::DistSquared(P.Location, Eye) / FMath::Square(W.MaxDistance);
			const float Share = P.Life < Brightest ? P.Life / Brightest : (1.f - P.Life) / (1.f - Brightest);
			const double Light = FMath::Min(Near * Share * FMath::Max(P.Size / (PlainSize * Scale), 1.0), 1.0) * W.Glow;
			const uint8 Tone = uint8(FMath::RoundToInt(255.0 * FMath::Clamp(Light, 0.0, 1.0)));
			if (Near <= 0.0 || Tone == 0)
			{
				continue;
			}
			UArenaParticleComponent::FDrawParticle& Quad = Quads.AddDefaulted_GetRef();
			Quad.Facing = UArenaParticleComponent::EFacing::Fixed;
			Quad.Color = FColor(Tone, Tone, Tone, 255);
			const float Left = float(P.Frame % W.Columns) / W.Columns, Top = float(P.Frame / W.Columns) / W.Rows;
			Quad.UV = Quad.NextUV = FVector4f(Left, Top, Left + 1.f / W.Columns, Top + 1.f / W.Rows);
			Quad.Step = FVector3f(P.Location - Was);
			if (bNew)
			{
				Quad.Step.Reset();
			}
			if (W.bRain)
			{
				const FVector Half = P.Velocity * (Streak * 0.5);
				Quad.Location = FVector3f(P.Location + Half);
				Quad.U = FVector3f(Right);
				Quad.V = FVector3f(Half.GetSafeNormal());
				Quad.Size = FVector2f(P.Size, Half.Size());
				Bounds += P.Location + 2.0 * Half;
			}
			else
			{
				// the picture's upper left corner is up, its upper right one to the right
				Quad.Location = FVector3f(P.Location);
				Quad.U = FVector3f(Right - Up) * 0.5f;
				Quad.V = FVector3f(-Right - Up) * 0.5f;
				Quad.Size = FVector2f(P.Size, P.Size);
			}
			Bounds += P.Location;
		}
		UArenaParticleComponent& Sheet = *Sheets[i];
		Sheet.SetVisibility(Quads.Num() > 0);
		if (Quads.Num() > 0)
		{
			Bounds = Bounds.ExpandBy(W.Size.GetMax());
			Sheet.SetParticles(MoveTemp(Quads));
			Sheet.SetWorldBounds(Bounds, Bounds.GetCenter());
		}
	}
}
