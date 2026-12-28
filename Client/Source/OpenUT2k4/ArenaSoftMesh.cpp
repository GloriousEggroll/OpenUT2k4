#include "ArenaSoftMesh.h"
#include "ArenaBakedLight.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeContentPrivate.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"

/**
 * UT2004's soft meshes, measured: a script wrote down the vertices of map objects and of test meshes in every frame, and a
 * simulation with these laws stays within 0.003 units over 580 frames.
 *
 * Move       a vertex only moves along the normal it has at rest: place = rest + normal x h. In every frame of dt seconds
 *            f = Tension x ((the mean of h over it and its neighbours) - h - RestTension x dt x h), v = (v + f) x (1 - Dampening x dt)
 *            and h = h + v x dt, h between the ends of MovementClamp. Neighbours share a triangle with it. The first part of f is
 *            no force but a speed, so in UE2 a mesh is stiffer at more frames per second: here it always moves as at 90 of them,
 *            the rate UT2004 limits itself to (LevelInfo.MaxClientFrameRate).
 * Noise      after every NoiseTimer seconds int(Noise x the number of vertices) of them, picked at random, get the speed
 *            Tension x NoiseForce. A random value of a range is Min - r x (Max - Min), r from 0 to 1.
 * Push       at the nearest vertex h loses strength x ForceAttenuation. With a radius (UE2 units before the mesh is scaled) all
 *            the vertices inside of it lose strength x ForceAttenuation x (distance / radius)^2. Players and projectiles that
 *            touch the actor push it with TouchStrength and their own radius.
 * Held       with bRigidEdges the vertices on the edges that belong to a single triangle. With a UV2Texture in the palettised
 *            format all the vertices where it is nearly black (below 9 of 255): so are the upper ends of the banners.
 *            CheckCollision, DampeningRange and ForceClamp do nothing.
 * Seams      where vertices are at the same place the first one is held, and the others, which go on moving, are drawn with its
 *            place and its normal.
 * Rest       it stops a second after it was last seen.
 * Look       the first skin, else the actor's Texture, on all sections; UV2Texture is not drawn. Normals: the sum of those of the
 *            triangles, by their size. Light: AmbientGlow, suns and lamps, but nothing of the zone's ambient light, and the
 *            strength of a lamp is calculated as if the mesh was at the origin of the world (FArenaActorLook::LocalSize). There
 *            are no line checks to the lamps unless bLightingVisibility is set (FArenaActorLook::bLineChecks). bUnlit leaves only the AmbientGlow. No projector shows on
 *            it. It is sorted and hidden (CullDistance) like other meshes.
 */

// ---------------------------------------------------------------------------------------------
// Body
// ---------------------------------------------------------------------------------------------

void FArenaSoftBody::Reset(bool bRigidEdges, TFunctionRef<bool(const FVertex&)> IsHeld)
{
	const int32 Num = Vertices.Num();
	Heights.Init(0.f, Num);
	Speeds.Init(0.f, Num);
	Pulls.Init(0.f, Num);
	Held.Init(false, Num);
	Twin.SetNumUninitialized(Num);

	TMap<FVector3f, int32> Places;
	for (int32 i = 0; i < Num; ++i)
	{
		const int32& First = Places.FindOrAdd(Vertices[i].Place, i);
		Twin[i] = First;
		if (First != i)
		{
			Held[First] = true;
		}
		if (IsHeld(Vertices[i]))
		{
			Held[i] = true;
		}
	}

	TArray<TArray<int32, TInlineAllocator<8>>> Near;
	Near.SetNum(Num);
	TMap<TPair<int32, int32>, int32> Edges;
	for (int32 t = 0; t + 2 < Indices.Num(); t += 3)
	{
		for (int32 k = 0; k < 3; ++k)
		{
			const int32 A = Indices[t + k], B = Indices[t + (k + 1) % 3];
			if (A != B)
			{
				Near[A].AddUnique(B);
				Near[B].AddUnique(A);
				++Edges.FindOrAdd(MakeTuple(FMath::Min(A, B), FMath::Max(A, B)));
			}
		}
	}
	for (const TPair<TPair<int32, int32>, int32>& E : Edges)
	{
		if (bRigidEdges && E.Value == 1)
		{
			Held[E.Key.Key] = true;
			Held[E.Key.Value] = true;
		}
	}
	FirstNeighbour.Reset(Num + 1);
	Neighbours.Reset();
	for (const auto& N : Near)
	{
		FirstNeighbour.Add(Neighbours.Num());
		Neighbours.Append(N);
	}
	FirstNeighbour.Add(Neighbours.Num());
}

void FArenaSoftBody::Step()
{
	const int32 Num = Vertices.Num();
	const float Keep = 1.f - Dampening * Time;
	for (int32 i = 0; i < Num; ++i)
	{
		float Sum = Heights[i];
		for (int32 k = FirstNeighbour[i]; k < FirstNeighbour[i + 1]; ++k)
		{
			Sum += Heights[Neighbours[k]];
		}
		Pulls[i] = Tension * (Sum / (1 + FirstNeighbour[i + 1] - FirstNeighbour[i]) - Heights[i] * (1.f + RestTension * Time));
	}
	for (int32 i = 0; i < Num; ++i)
	{
		if (Held[i])
		{
			Heights[i] = Speeds[i] = 0.f;
			continue;
		}
		Speeds[i] = (Speeds[i] + Pulls[i]) * Keep;
		Heights[i] = FMath::Clamp(Heights[i] + Speeds[i] * Time, Clamp.X, Clamp.Y);
	}
}

void FArenaSoftBody::Push(const FVector3f& Place, float Strength, float Radius)
{
	int32 Nearest = INDEX_NONE;
	float Best = UE_MAX_FLT;
	for (int32 i = 0; i < Vertices.Num(); ++i)
	{
		const float Distance = FVector3f::DistSquared(Vertices[i].Place + Vertices[i].Normal * Heights[i], Place);
		if (Radius > 0.f && Distance < Radius * Radius && !Held[i])
		{
			Heights[i] -= Strength * Distance / (Radius * Radius);
		}
		if (Distance < Best)
		{
			Best = Distance;
			Nearest = i;
		}
	}
	if (Radius <= 0.f && Nearest != INDEX_NONE && !Held[Nearest])
	{
		Heights[Nearest] -= Strength;
	}
}

void FArenaSoftBody::GetDrawn(float Ahead, TArray<FVector3f>& OutPlaces, TArray<FVector3f>& OutNormals) const
{
	const int32 Num = Vertices.Num();
	OutPlaces.SetNumUninitialized(Num);
	OutNormals.Init(FVector3f::ZeroVector, Num);
	for (int32 i = 0; i < Num; ++i)
	{
		OutPlaces[i] = Vertices[i].Place + Vertices[i].Normal * (Held[i] ? 0.f : FMath::Clamp(Heights[i] + Speeds[i] * Ahead, Clamp.X, Clamp.Y));
	}
	for (int32 t = 0; t + 2 < Indices.Num(); t += 3)
	{
		const uint32 A = Indices[t], B = Indices[t + 1], C = Indices[t + 2];
		const FVector3f Normal = (OutPlaces[C] - OutPlaces[A]) ^ (OutPlaces[B] - OutPlaces[A]);
		OutNormals[A] += Normal;
		OutNormals[B] += Normal;
		OutNormals[C] += Normal;
	}
	for (int32 i = 0; i < Num; ++i)
	{
		// (its twin comes earlier: that one is done)
		OutPlaces[i] = OutPlaces[Twin[i]];
		OutNormals[i] = Twin[i] != i ? OutNormals[Twin[i]] : OutNormals[i].GetSafeNormal(UE_SMALL_NUMBER, Vertices[i].Normal);
	}
}

// ---------------------------------------------------------------------------------------------
// Component
// ---------------------------------------------------------------------------------------------

UArenaMovingMeshComponent::FVertices UArenaSoftMeshComponent::MakeVertices() const
{
	TArray<FVector3f> Places, Normals;
	Body.GetDrawn(Ahead, Places, Normals);
	FVertices Out;
	Out.SetNum(Places.Num());
	for (int32 i = 0; i < Places.Num(); ++i)
	{
		Out.Set(i, Places[i] * ArenaUE2World::Scale, Normals[i]);
	}
	return Out;
}

void UArenaSoftMeshComponent::GetShape(TArray<uint32>& OutIndices, TArray<FVector2f>& OutUVs) const
{
	OutIndices = Body.Indices;
	OutUVs.Reserve(Body.Vertices.Num());
	for (const FArenaSoftBody::FVertex& V : Body.Vertices)
	{
		OutUVs.Add(V.UV);
	}
}

FBoxSphereBounds UArenaSoftMeshComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	return Box.IsValid ? FBoxSphereBounds(Box).TransformBy(LocalToWorld) : FBoxSphereBounds(LocalToWorld.GetLocation(), FVector::ZeroVector, 0.0);
}

// ---------------------------------------------------------------------------------------------
// Actor
// ---------------------------------------------------------------------------------------------

namespace ArenaSoftMeshLocal
{
	/** UE2's idea of a random value of a range. */
	float Pick(const FVector2f& Range)
	{
		return Range.X - FMath::FRand() * (Range.Y - Range.X);
	}

	/** The brightness of a palettised texture where a vertex has it. Nothing for other textures. */
	struct FMask
	{
		int32 Width = 0, Height = 0;
		TArray64<uint8> Pixels;

		explicit FMask(const FString& Texture)
		{
			FString Format;
			const TSharedPtr<FJsonObject> Info = Texture.IsEmpty() ? nullptr : ArenaRuntimePrivate::LoadJson(ArenaRuntimeContent::FindCacheFileByObjectPath(TEXT("textures"), Texture, TEXT(".json")));
			if (!Info.IsValid() || !Info->TryGetStringField(TEXT("format"), Format) || Format != TEXT("P8") || !ArenaRuntimePrivate::ReadPixels(Texture, Width, Height, Pixels))
			{
				Width = 0;
			}
		}

		bool IsBlack(const FVector2f& UV) const
		{
			if (Width <= 0)
			{
				return false;
			}
			const int32 X = FMath::Clamp(FMath::FloorToInt(UV.X * Width), 0, Width - 1), Y = FMath::Clamp(FMath::FloorToInt(UV.Y * Height), 0, Height - 1);
			return Pixels[4 * (int64(Y) * Width + X) + 2] < 9;
		}
	};
}

AArenaSoftMesh::AArenaSoftMesh()
{
	PrimaryActorTick.bCanEverTick = true;
	Mesh = CreateDefaultSubobject<UArenaSoftMeshComponent>(TEXT("Mesh"));
	RootComponent = Mesh;
	SetActorEnableCollision(false);
}

void AArenaSoftMesh::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	using namespace ArenaUE2World;
	using namespace ArenaSoftMeshLocal;
	const FArenaUE2Props& P = Desc.Props;
	const auto Range = [&P](const TCHAR* Name, double Min, double Max) { return FVector2f(P.Range(Name, FVector2D(Min, Max))); };
	const auto IsSet = [](const FString& Ref) { return !Ref.IsEmpty() && Ref != TEXT("None"); };
	Tag = Desc.Tag;
	FArenaSoftBody& Body = Mesh->Body;
	Body.Tension = float(P.Num(TEXT("Tension"), 0.4));
	Body.RestTension = float(P.Num(TEXT("RestTension"), 0.4));
	Body.Dampening = float(P.Num(TEXT("Dampening"), 0.5));
	Body.Clamp = Range(TEXT("MovementClamp"), -50.0, 50.0);
	Body.Clamp.Y = FMath::Max(Body.Clamp.X, Body.Clamp.Y);
	ForceAttenuation = float(P.Num(TEXT("ForceAttenuation"), 1.0));
	Noise = float(P.Num(TEXT("Noise"), 0.1));
	NoiseForce = Range(TEXT("NoiseForce"), -1.0, 1.0);
	NoiseTimer = Range(TEXT("NoiseTimer"), 2.0, 3.0);
	NoiseCounter = Pick(NoiseTimer);
	TouchStrength = P.Bool(TEXT("bCollideActors"), true) && P.Bool(TEXT("bUseCylinderCollision"), true) ? float(P.Num(TEXT("TouchStrength"))) : 0.f;
	Radius = float(P.Num(TEXT("CollisionRadius"), 80.0)) * Scale;
	HalfHeight = float(P.Num(TEXT("CollisionHeight"), 80.0)) * Scale;

	// the sections of the file have their own vertices: here they share them again
	const FString Path = IsSet(Desc.StaticMesh) ? Desc.StaticMesh : P.Str(TEXT("StaticMesh"));
	TMap<FArenaSoftBody::FVertex, int32> Known;
	FBox3f Local(ForceInit);
	for (const ArenaRuntimeContent::FMeshSection& S : ArenaRuntimeContent::ReadStaticMesh(Path))
	{
		TArray<int32> Numbers;
		Numbers.Reserve(S.Positions.Num());
		TSet<int32> Taken;
		for (int32 i = 0; i < S.Positions.Num(); ++i)
		{
			const FArenaSoftBody::FVertex V{ S.Positions[i] / Scale - FVector3f(Desc.PrePivot / Scale), S.Normals[i], S.UV0[i] };
			int32 Number = INDEX_NONE;
			if (const int32* Same = Known.Find(V); Same && !Taken.Contains(*Same))
			{
				Number = *Same;
			}
			else
			{
				Number = Body.Vertices.Add(V);
				Known.Add(V, Number);
				Local += V.Place;
			}
			Taken.Add(Number);
			Numbers.Add(Number);
		}
		for (const uint32 Index : S.Indices)
		{
			Body.Indices.Add(Numbers[Index]);
		}
	}
	const FString Second = P.Str(TEXT("UV2Texture"));
	const FMask Mask(IsSet(Second) ? Second : FString());
	Body.Reset(P.Bool(TEXT("bRigidEdges")), [&Mask](const FArenaSoftBody::FVertex& V) { return Mask.IsBlack(V.UV); });

	Mesh->Box = Local.IsValid ? FBox(FBox3f(Local.Min * Scale, Local.Max * Scale)) : FBox(ForceInit);
	Mesh->CullDistance = float(P.Num(TEXT("CullDistance"))) * Scale;
	const FString Skin = Desc.Skins.Num() > 0 && IsSet(Desc.Skins[0]) ? Desc.Skins[0] : P.Str(TEXT("Texture"));
	Mesh->SetMaterial(0, ArenaRuntimeContent::LoadMaterialByObjectPath(IsSet(Skin) ? Skin : FString(TEXT("Engine.S_Emitter"))));
	SetActorScale3D(Desc.DrawScale3D * Desc.DrawScale);
	SetActorHiddenInGame(Desc.bHidden);
	Mesh->ShowShape();

	Look = FArenaActorLook();
	Look.Glow = uint8(FMath::Clamp(int32(P.Num(TEXT("AmbientGlow"))), 0, 255));
	Look.bDynamicLights = P.Bool(TEXT("bUseDynamicLights"));
	Look.bSpecialLit = P.Bool(TEXT("bSpecialLit"));
	Look.bLineChecks = P.Bool(TEXT("bLightingVisibility"));
	Look.MaxLights = P.Bool(TEXT("bUnlit")) ? 0 : uint8(FMath::Clamp(int32(P.Num(TEXT("MaxLights"), 4.0)), 0, FArenaActorLight::MaxLights));
	Look.bProjectors = false;
	Look.LocalCentre = Mesh->Box.IsValid ? Mesh->Box.GetCenter() : FVector::ZeroVector;
	Look.LocalSize = Mesh->Box.IsValid ? float(FMath::Max(Mesh->Box.GetExtent().Size(), 1.0)) : 1.f;
	Look.bZoneLight = false;
}

void AArenaSoftMesh::Pling(const FVector& Place, float Strength, float InRadius)
{
	Mesh->Body.Push(FVector3f(Mesh->GetComponentTransform().InverseTransformPosition(Place) / ArenaUE2World::Scale), Strength * ForceAttenuation, InRadius);
}

void AArenaSoftMesh::Touch()
{
	TArray<TWeakObjectPtr<const AActor>> Now;
	UArenaMovingMeshComponent::ForEachToucher(*GetWorld(), [&](const AActor& Actor, float)
	{
		float TheirRadius = 0.f, TheirHalfHeight = 0.f;
		Actor.GetSimpleCollisionCylinder(TheirRadius, TheirHalfHeight);
		const FVector Apart = Actor.GetActorLocation() - GetActorLocation();
		if (Apart.SizeSquared2D() < FMath::Square(Radius + TheirRadius) && FMath::Abs(Apart.Z) < HalfHeight + TheirHalfHeight)
		{
			if (!Touching.Contains(&Actor))
			{
				Pling(Actor.GetActorLocation(), TouchStrength, TheirRadius / ArenaUE2World::Scale);
			}
			Now.Add(&Actor);
		}
	});
	Touching = MoveTemp(Now);
}

void AArenaSoftMesh::Stir()
{
	FArenaSoftBody& Body = Mesh->Body;
	NoiseCounter -= FArenaSoftBody::Time;
	if (NoiseCounter > 0.f)
	{
		return;
	}
	NoiseCounter = ArenaSoftMeshLocal::Pick(NoiseTimer);
	for (int32 i = FMath::Min(int32(Noise * Body.Vertices.Num()), 1 << 20); i > 0; --i)
	{
		Body.Kick(FMath::RandHelper(Body.Vertices.Num()), Body.Tension * ArenaSoftMeshLocal::Pick(NoiseForce));
	}
}

void AArenaSoftMesh::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (Mesh->Body.Vertices.Num() == 0 || !Mesh->WasRecentlyRendered(1.f))
	{
		return;
	}
	if (TouchStrength != 0.f)
	{
		Touch();
	}
	Mesh->Ahead += DeltaTime;
	const int32 Steps = FMath::FloorToInt(Mesh->Ahead / FArenaSoftBody::Time);
	Mesh->Ahead -= Steps * FArenaSoftBody::Time;
	for (int32 i = FMath::Min(Steps, 30); i > 0; --i)
	{
		Stir();
		Mesh->Body.Step();
	}
	Mesh->ShowVertices();
}
