#include "ArenaFluid.h"
#include "ArenaBakedLight.h"
#include "ArenaDrawOrder.h"
#include "ArenaRuntimeContent.h"
#include "Async/ParallelFor.h"
#include "Engine/World.h"

/**
 * UT2004's water, measured: a script wrote down the heights of its points, and pictures of white surfaces under suns and lamps
 * gave the normals. The heights come out within 0.000004 units, also of the surfaces of DM-Gael and CTF-Face3.
 *
 * Grid       FluidXSize x FluidYSize points around the Location, FluidGridSpacing apart. Hexagonal: the rows are nearer to each
 *            other (x sqrt(3) / 2) and every second one starts half a point later. The PrePivot has no effect.
 * Step       every 1 / UpdateRate seconds (of time x FluidTimeScale), with c = FluidSpeed x step / spacing and n neighbours (4, or 6):
 *            next = (1 - FluidDamping x step) x ((2 - n c^2) x now - before + c^2 x the sum of the neighbours).
 *            The rim and the points in the ClampBitmap stay at 0.
 * Pushes     before a step: FluidNoiseFrequency x step (rounded down) points get FluidNoiseStrength, and every
 *            FluidSurfaceOscillator gives Strength x sin(2 pi (Frequency x time + Phase / 256)). A push adds strength x step x
 *            sqrt(1 - (distance / radius)^2). On hexagonal grids the distance is taken from where a point would be if every
 *            second column and not every second row was moved. WarmUpTime seconds are over at the start; it rests out of view.
 * Look       the state before the newest one is drawn, without anything in between, height x FluidHeightScale. The texture lies
 *            on it UTiles x VTiles times, plus the offsets. FluidColor and the Alpha values do nothing. Seen from above only.
 * Normal     x and y: minus the sum of the neighbours' heights x their direction / (2 x spacing), which is 1.5 times the slope on
 *            hexagonal grids. z: 1, but -1 on square grids except at the rim: these are lit from below.
 * Light      bUnlit (the default): full brightness. Otherwise suns and lamps, without ambient light and AmbientGlow. The
 *            strength of a lamp is calculated for a surface at the origin of the world (FArenaActorLook::LocalSize), so there is
 *            next to nothing of it. Blended surfaces are drawn with the meshes, by the distance of their middle.
 */

namespace ArenaFluidLocal
{
	using namespace ArenaUE2World;

	/** Half the height of UE2's bounding box. */
	constexpr double HalfHeight = 5.0;
}

// ---------------------------------------------------------------------------------------------
// Grid
// ---------------------------------------------------------------------------------------------

void FArenaFluidGrid::Reset(const TArray<uint32>& Clamped)
{
	const int32 Num = Columns * Rows;
	for (TArray<float>& H : Heights)
	{
		H.Init(0.f, Num);
	}
	Newest = 0;
	Fixed.Reset();
	IsFixed.Init(false, Num);
	for (int32 i = 0; i < Num; ++i)
	{
		const int32 Row = i / Columns, Column = i % Columns;
		if (Row == 0 || Column == 0 || Row == Rows - 1 || Column == Columns - 1)
		{
			IsFixed[i] = true;
		}
		else if (Clamped.IsValidIndex(i / 32) && (Clamped[i / 32] >> (i % 32)) & 1)
		{
			IsFixed[i] = true;
			Fixed.Add(i);
		}
	}
}

void FArenaFluidGrid::Step()
{
	const float Pull = FMath::Square(Speed * Time / Spacing), Keep = 1.f - Damping * Time, Own = 2.f - (bHexagonal ? 6.f : 4.f) * Pull;
	const float* Now = Heights[Newest].GetData();
	float* Next = Heights[1 - Newest].GetData(); // (still the state before)
	for (int32 Row = 1; Row < Rows - 1; ++Row)
	{
		const float *H = Now + Row * Columns, *Before = H - Columns, *After = H + Columns;
		float* RESTRICT Out = Next + Row * Columns;
		if (bHexagonal)
		{
			const int32 Side = Row % 2 ? 1 : -1;
			for (int32 i = 1; i < Columns - 1; ++i)
			{
				Out[i] = Keep * (Own * H[i] - Out[i] + Pull * (H[i - 1] + H[i + 1] + Before[i] + After[i] + Before[i + Side] + After[i + Side]));
			}
		}
		else
		{
			for (int32 i = 1; i < Columns - 1; ++i)
			{
				Out[i] = Keep * (Own * H[i] - Out[i] + Pull * (H[i - 1] + H[i + 1] + Before[i] + After[i]));
			}
		}
	}
	for (const int32 i : Fixed)
	{
		Next[i] = 0.f;
	}
	Newest = 1 - Newest;
}

void FArenaFluidGrid::PokePoint(int32 Column, int32 Row, float Strength)
{
	const int32 Index = Row * Columns + Column;
	if (Column >= 0 && Column < Columns && Row >= 0 && Row < Rows && !IsFixed[Index])
	{
		Heights[Newest][Index] += Strength * Time;
	}
}

void FArenaFluidGrid::Poke(const FVector2f& Place, float Strength, float Radius)
{
	if (Radius <= 0.f)
	{
		const int32 Row = FMath::RoundToInt(Place.Y / RowSpacing());
		PokePoint(FMath::RoundToInt(Place.X / Spacing - (bHexagonal && Row % 2 ? 0.5f : 0.f)), Row, Strength);
		return;
	}
	const int32 LastRow = FMath::Min(Rows - 2, FMath::FloorToInt((Place.Y + Radius) / RowSpacing())), LastColumn = FMath::Min(Columns - 2, FMath::FloorToInt((Place.X + Radius) / Spacing));
	for (int32 Row = FMath::Max(1, FMath::CeilToInt((Place.Y - Radius) / RowSpacing())); Row <= LastRow; ++Row)
	{
		for (int32 i = FMath::Max(1, FMath::CeilToInt((Place.X - Radius) / Spacing) - 1); i <= LastColumn; ++i)
		{
			const FVector2f Point((i + (bHexagonal && i % 2 ? 0.5f : 0.f)) * Spacing, Row * RowSpacing());
			const float Share = 1.f - (Point - Place).SizeSquared() / (Radius * Radius);
			if (Share > 0.f)
			{
				PokePoint(i, Row, Strength * FMath::Sqrt(Share));
			}
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Component
// ---------------------------------------------------------------------------------------------

UArenaMovingMeshComponent::FVertices UArenaFluidComponent::MakeVertices() const
{
	const int32 Columns = Grid.Columns;
	FVertices Out;
	const TArray<float>& Drawn = Grid.Drawn();
	if (Drawn.Num() == 0)
	{
		return Out;
	}
	Out.SetNum(Columns * Grid.Rows);
	const FVector2f Corner = -0.5f * Grid.Size();
	const float Slope = HeightScale / (2.f * Grid.Spacing), Up = bLitFromBelow ? -1.f : 1.f;
	ParallelFor(TEXT("ArenaFluid"), Grid.Rows, 32, [&](int32 Row)
	{
		const bool bMoved = Grid.bHexagonal && Row % 2;
		const float X = Corner.X + (bMoved ? 0.5f * Grid.Spacing : 0.f), Y = Corner.Y + Row * Grid.RowSpacing();
		const float* H = Drawn.GetData() + Row * Columns;
		for (int32 i = 0; i < Columns; ++i)
		{
			FVector3f Normal = FVector3f::UpVector;
			if (Row > 0 && Row < Grid.Rows - 1 && i > 0 && i < Columns - 1)
			{
				const float *Before = H - Columns, *After = H + Columns;
				Normal.X = H[i - 1] - H[i + 1];
				Normal.Y = Before[i] - After[i];
				Normal.Z = Up;
				if (Grid.bHexagonal)
				{
					// the points of the next rows on the left and on the right
					const int32 Left = bMoved ? i : i - 1;
					Normal.X += 0.5f * (Before[Left] + After[Left] - Before[Left + 1] - After[Left + 1]);
					Normal.Y = 0.8660254f * (Before[Left] + Before[Left + 1] - After[Left] - After[Left + 1]);
				}
				Normal.X *= Slope;
				Normal.Y *= Slope;
				Normal *= FMath::InvSqrt(Normal.SizeSquared());
			}
			Out.Set(Row * Columns + i, FVector3f(X + i * Grid.Spacing, Y, H[i] * HeightScale) * ArenaUE2World::Scale, Normal);
		}
	});
	return Out;
}

void UArenaFluidComponent::GetShape(TArray<uint32>& OutIndices, TArray<FVector2f>& OutUVs) const
{
	const int32 Columns = Grid.Columns, Num = Columns * Grid.Rows;
	const FVector2f Size = Grid.Size() + FVector2f(Grid.bHexagonal ? 0.5f * Grid.Spacing : 0.f, 0.f);
	OutUVs.SetNumUninitialized(Num);
	for (int32 i = 0; i < Num; ++i)
	{
		const int32 Row = i / Columns;
		const FVector2f Place(((i % Columns) + (Grid.bHexagonal && Row % 2 ? 0.5f : 0.f)) * Grid.Spacing, Row * Grid.RowSpacing());
		OutUVs[i] = FVector2f(Place.X / Size.X * Tiles.X + Tiles.Z, Place.Y / Size.Y * Tiles.Y + Tiles.W);
	}
	OutIndices.Reserve(6 * (Columns - 1) * (Grid.Rows - 1));
	for (int32 Row = 0; Row < Grid.Rows - 1; ++Row)
	{
		for (int32 i = 0; i < Columns - 1; ++i)
		{
			// the diagonal: from this point to the next one of the next row, but between equal triangles on a hexagonal grid
			const uint32 A = Row * Columns + i, B = A + 1, C = A + Columns, D = C + 1;
			if (Grid.bHexagonal && Row % 2 == 0)
			{
				OutIndices.Append({ A, C, B, B, C, D });
			}
			else
			{
				OutIndices.Append({ A, C, D, A, D, B });
			}
		}
	}
}

FBoxSphereBounds UArenaFluidComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	const FVector2f Half = Grid.Size() * 0.5f;
	return FBoxSphereBounds(FVector::ZeroVector, FVector(Half.X + (Grid.bHexagonal ? 0.5f * Grid.Spacing : 0.f), Half.Y, ArenaFluidLocal::HalfHeight) * ArenaUE2World::Scale,
		FVector(Half.X, Half.Y, 0.0).Size() * ArenaUE2World::Scale).TransformBy(LocalToWorld);
}

// ---------------------------------------------------------------------------------------------
// Actor
// ---------------------------------------------------------------------------------------------

AArenaFluid::AArenaFluid()
{
	PrimaryActorTick.bCanEverTick = true;
	Surface = CreateDefaultSubobject<UArenaFluidComponent>(TEXT("Surface"));
	RootComponent = Surface;
	SetActorEnableCollision(false);
}

void AArenaFluid::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	using namespace ArenaUE2World;
	const FArenaUE2Props& P = Desc.Props;
	Tag = Desc.Tag;
	FArenaFluidGrid& Grid = Surface->Grid;
	Grid.Columns = FMath::Clamp(int32(P.Num(TEXT("FluidXSize"), 48.0)), 2, 1024);
	Grid.Rows = FMath::Clamp(int32(P.Num(TEXT("FluidYSize"), 48.0)), 2, 1024);
	Grid.Spacing = FMath::Max(float(P.Num(TEXT("FluidGridSpacing"), 24.0)), 0.1f);
	Grid.bHexagonal = int32(P.Num(TEXT("FluidGridType"), 1.0)) != 0; // (0: FGT_Square)
	Grid.Speed = float(P.Num(TEXT("FluidSpeed"), 170.0));
	Grid.Damping = float(P.Num(TEXT("FluidDamping"), 0.5));
	Grid.Time = 1.f / FMath::Clamp(float(P.Num(TEXT("UpdateRate"), 50.0)), 0.1f, 1000.f);
	TArray<uint32> Clamped;
	for (const TSharedPtr<FJsonValue>& V : P.Array(TEXT("ClampBitmap")))
	{
		Clamped.Add(uint32(int64(V->AsNumber())));
	}
	Grid.Reset(Clamped);

	Surface->HeightScale = float(P.Num(TEXT("FluidHeightScale"), 1.0));
	Surface->Tiles = FVector4f(float(P.Num(TEXT("UTiles"), 1.0)), float(P.Num(TEXT("VTiles"), 1.0)), float(P.Num(TEXT("UOffset"))), float(P.Num(TEXT("VOffset"))));
	Surface->CullDistance = float(P.Num(TEXT("CullDistance"))) * Scale;
	Surface->SetMaterial(0, ArenaRuntimeContent::LoadMaterialByObjectPath(Desc.Skins.Num() > 0 ? Desc.Skins[0] : FString()));
	SetActorScale3D(Desc.DrawScale3D * Desc.DrawScale);
	SetActorHiddenInGame(Desc.bHidden);
	Surface->ShowShape();

	TimeScale = FMath::Max(float(P.Num(TEXT("FluidTimeScale"), 1.0)), 0.f);
	NoiseFrequency = float(P.Num(TEXT("FluidNoiseFrequency"), 60.0));
	NoiseStrength = FVector2f(P.Range(TEXT("FluidNoiseStrength"), FVector2D(-70.0, 70.0)));
	WarmUpTime = float(P.Num(TEXT("WarmUpTime"), 2.0));
	ShootStrength = float(P.Num(TEXT("ShootStrength"), -50.0));
	bTouches = P.Bool(TEXT("bCollideActors"), true) && ShootStrength != 0.f;
	if (int32(P.Num(TEXT("Physics"))) == 5) // PHYS_Rotating
	{
		Turning = P.Rot(TEXT("RotationRate"));
		Start = Desc.Rotation;
	}

	Look = FArenaActorLook();
	Look.bUnlit = P.Bool(TEXT("bUnlit"), true);
	Look.bDynamicLights = P.Bool(TEXT("bUseDynamicLights"));
	Look.bSpecialLit = P.Bool(TEXT("bSpecialLit"));
	Look.MaxLights = uint8(FMath::Clamp(int32(P.Num(TEXT("MaxLights"), 4.0)), 0, FArenaActorLight::MaxLights));
	Look.bProjectors = false;
	Look.LocalSize = 0.5f * Grid.Size().GetMax() * Scale;
	Look.bZoneLight = false;
	Surface->bLitFromBelow = !Grid.bHexagonal && UArenaBakedLightSubsystem::IsActive(this);
	if (UArenaBakedLightSubsystem* Baked = UArenaBakedLightSubsystem::Get(this))
	{
		if (Look.bUnlit)
		{
			Baked->SetFullBright(Surface, EArenaSurfaceKind::Plain);
		}
	}
	if (UArenaDrawOrder* Order = UArenaDrawOrder::Get(this))
	{
		Order->AddActorMesh(*Surface, Desc.Json, Desc.Props.Bool(TEXT("bDisableSorting")));
	}
}

void AArenaFluid::AddOscillator(const FOscillator& Oscillator)
{
	Oscillators.Add(Oscillator);
}

void AArenaFluid::BeginPlay()
{
	Super::BeginPlay();
	for (int32 i = FMath::Clamp(FMath::RoundToInt(WarmUpTime / Surface->Grid.Time), 0, 2000); i > 0; --i)
	{
		Step();
	}
	Surface->ShowVertices();
}

void AArenaFluid::Step()
{
	FArenaFluidGrid& Grid = Surface->Grid;
	for (int32 i = Grid.Columns > 2 && Grid.Rows > 2 ? int32(NoiseFrequency * Grid.Time) : 0; i > 0; --i)
	{
		Grid.PokePoint(FMath::RandRange(1, Grid.Columns - 2), FMath::RandRange(1, Grid.Rows - 2), FMath::FRandRange(NoiseStrength.X, NoiseStrength.Y));
	}
	Clock += Grid.Time;
	for (const FOscillator& O : Oscillators)
	{
		Pling(O.Place, O.Strength * float(FMath::Sin(UE_DOUBLE_TWO_PI * (FMath::Fmod(O.Frequency * Clock, 1.0) + O.Phase))), O.Radius);
	}
	Grid.Step();
}

void AArenaFluid::Pling(const FVector& Place, float Strength, float Radius)
{
	FArenaFluidGrid& Grid = Surface->Grid;
	const FVector Local = Surface->GetComponentTransform().InverseTransformPosition(Place) / ArenaUE2World::Scale;
	Grid.Poke(FVector2f(float(Local.X), float(Local.Y)) + Grid.Size() * 0.5f, Strength, Radius / ArenaUE2World::Scale);
}

void AArenaFluid::Touch()
{
	const FTransform& Place = Surface->GetComponentTransform();
	const FVector Half = FVector(FVector2D(Surface->Grid.Size() * 0.5f), ArenaFluidLocal::HalfHeight) * ArenaUE2World::Scale * Place.GetScale3D().GetAbs();
	const FTransform Unscaled(Place.GetRotation(), Place.GetLocation());
	TArray<TWeakObjectPtr<const AActor>> Now;
	const auto Check = [&](const AActor& Actor, float Share)
	{
		float Radius = 0.f, HalfHeight = 0.f;
		Actor.GetSimpleCollisionCylinder(Radius, HalfHeight);
		const FVector At = Unscaled.InverseTransformPosition(Actor.GetActorLocation()).GetAbs();
		if (At.X < Half.X + Radius && At.Y < Half.Y + Radius && At.Z < Half.Z + HalfHeight)
		{
			if (!Touching.Contains(&Actor))
			{
				Pling(Actor.GetActorLocation(), ShootStrength * Share, Radius);
			}
			Now.Add(&Actor);
		}
	};
	UArenaMovingMeshComponent::ForEachToucher(*GetWorld(), Check);
	Touching = MoveTemp(Now);
}

void AArenaFluid::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!Turning.IsZero())
	{
		Turned += Turning * DeltaTime;
		SetActorRotation(Start + Turned);
	}
	if (!Surface->WasRecentlyRendered(0.25f) && GetGameTimeSinceCreation() > 2.f)
	{
		return;
	}
	if (bTouches)
	{
		Touch();
	}
	Rollover += DeltaTime * TimeScale;
	const int32 Steps = FMath::FloorToInt(Rollover / Surface->Grid.Time);
	Rollover -= Steps * Surface->Grid.Time;
	for (int32 i = FMath::Min(Steps, 50); i > 0; --i)
	{
		Step();
	}
	if (Steps > 0)
	{
		Surface->ShowVertices();
	}
}

void AArenaFluidOscillator::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	FluidInfo = Desc.Props.Str(TEXT("FluidInfo"));
	Oscillator.Place = Desc.Location;
	Oscillator.Strength = float(Desc.Props.Num(TEXT("Strength"), 10.0));
	Oscillator.Radius = float(Desc.Props.Num(TEXT("Radius"))) * ArenaUE2World::Scale;
	Oscillator.Frequency = float(Desc.Props.Num(TEXT("Frequency"), 1.0));
	Oscillator.Phase = float(Desc.Props.Num(TEXT("Phase")) / 256.0);
}

void AArenaFluidOscillator::PostInitUE2()
{
	// (object references may come as "Map.Name")
	int32 Dot = INDEX_NONE;
	const FString Name = FluidInfo.FindLastChar(TEXT('.'), Dot) ? FluidInfo.RightChop(Dot + 1) : FluidInfo;
	if (AArenaFluid* Fluid = Cast<AArenaFluid>(ArenaUE2World::FindActorByName(GetWorld(), Name)))
	{
		Fluid->AddOscillator(Oscillator);
	}
}
