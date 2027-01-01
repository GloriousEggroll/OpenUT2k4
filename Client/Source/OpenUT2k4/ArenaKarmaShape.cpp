#include "ArenaKarmaShape.h"

#include "ArenaUE2World.h"
#include "Chaos/Convex.h"
#include "Convert/ArenaConvPackage.h"
#include "OpenUT2k4.h"
#include "PhysicsEngine/BodySetup.h"
#include "UScript/UScriptRuntime.h"

namespace
{
	/** Karma counts in units of 50 of UT2004's. */
	constexpr double Metre = 50.0;

	FTransform ReadPlace(FConvReader& R)
	{
		// (four rows of four: the axes, and where it is)
		FVector Rows[4];
		for (FVector& Row : Rows)
		{
			float V[4];
			R.Raw(V, sizeof(V));
			Row = FVector(V[0], V[1], V[2]);
		}
		return FTransform(FMatrix(Rows[0], Rows[1], Rows[2], FVector::ZeroVector).ToQuat(), Rows[3] * Metre);
	}

	TUniquePtr<FArenaKarmaShape> ReadShape(FConvReader R)
	{
		TUniquePtr<FArenaKarmaShape> Out = MakeUnique<FArenaKarmaShape>();
		// ---- (measured in the files) no properties, six numbers of the tensor, the middle, then the parts by kind ----
		R.Index();
		float V[9];
		R.Raw(V, sizeof(V));
		Out->Inertia = FVector(V[0], V[3], V[5]);
		Out->Centre = FVector(V[6], V[7], V[8]);
		const auto Count = [&R] { const int32 N = R.Index(); return R.bError || N < 0 || N > 4096 ? 0 : N; };
		for (int32 i = Count(); i > 0 && !R.bError; --i)
		{
			FArenaKarmaShape::FPart& Its = Out->Balls.AddDefaulted_GetRef();
			Its.At = ReadPlace(R);
			Its.Size = FVector(R.F32() * Metre);
			Out->Bounds += FBox::BuildAABB(Its.At.GetLocation(), Its.Size);
		}
		for (int32 i = Count(); i > 0 && !R.bError; --i)
		{
			FArenaKarmaShape::FPart& Its = Out->Boxes.AddDefaulted_GetRef();
			Its.At = ReadPlace(R);
			float Edges[3];
			R.Raw(Edges, sizeof(Edges));
			Its.Size = FVector(Edges[0], Edges[1], Edges[2]) * Metre;
			Out->Bounds += FBox::BuildAABB(FVector::ZeroVector, 0.5 * Its.Size).TransformBy(Its.At);
		}
		for (int32 i = Count(); i > 0 && !R.bError; --i)
		{
			FArenaKarmaShape::FPart& Its = Out->Cylinders.AddDefaulted_GetRef();
			Its.At = ReadPlace(R);
			const float Radius = R.F32(), Length = R.F32();
			Its.Size = FVector(Radius, Radius, Length) * Metre;
			Out->Bounds += FBox::BuildAABB(FVector::ZeroVector, FVector(Its.Size.X, Its.Size.X, 0.5 * Its.Size.Z)).TransformBy(Its.At);
		}
		for (int32 i = Count(); i > 0 && !R.bError; --i)
		{
			const FTransform At = ReadPlace(R);
			TArray<FVector>& Its = Out->Hulls.AddDefaulted_GetRef();
			for (int32 k = Count(); k > 0 && !R.bError; --k)
			{
				float Corner[3];
				R.Raw(Corner, sizeof(Corner));
				Its.Add(At.TransformPosition(FVector(Corner[0], Corner[1], Corner[2]) * Metre));
				Out->Bounds += Its.Last();
			}
		}
		return !R.bError && Out->Bounds.IsValid ? MoveTemp(Out) : nullptr;
	}
}

const FArenaKarmaShape* FArenaKarmaShape::Find(const FString& StaticMesh)
{
	static TMap<FString, TUniquePtr<FArenaKarmaShape>> Known;
	if (const TUniquePtr<FArenaKarmaShape>* const Its = Known.Find(StaticMesh))
	{
		return Its->Get();
	}
	TUniquePtr<FArenaKarmaShape> New;
#if OPENUT2K4_USCRIPT_ENABLED
	FString Package, Name;
	FConvPackage* const File = StaticMesh.Split(TEXT("."), &Package, &Name) ? FUSRuntime::Get().OpenContent(Package) : nullptr;
	const int32 Mesh = File ? File->FindExport(Name, TEXT("StaticMesh")) : INDEX_NONE;
	if (const TArray<int32>* const Children = Mesh != INDEX_NONE ? File->Children(Mesh) : nullptr)
	{
		for (const int32 Child : *Children)
		{
			if (File->ExportClassName(Child) == TEXT("KMeshProps"))
			{
				New = ReadShape(File->ExportReader(Child));
				break;
			}
		}
	}
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("Karma shape of %s: %s"), *StaticMesh, New ? *FString::Printf(TEXT("%d balls, %d boxes, %d cylinders, %d hulls, %s"), New->Balls.Num(), New->Boxes.Num(),
		New->Cylinders.Num(), New->Hulls.Num(), *New->Bounds.ToString()) : TEXT("none"));
#endif
	return Known.Add(StaticMesh, MoveTemp(New)).Get();
}

UArenaKarmaShapeComponent::UArenaKarmaShapeComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetCanEverAffectNavigation(false);
	SetGenerateOverlapEvents(false);
	SetHiddenInGame(true);
	BodyInstance.bAutoWeld = true;
}

void UArenaKarmaShapeComponent::SetShape(const FArenaKarmaShape& Shape, const FVector& Scale)
{
	const FVector Large = Scale * ArenaUE2World::Scale;
	Setup = NewObject<UBodySetup>(this, NAME_None, RF_Transient);
	Setup->CollisionTraceFlag = CTF_UseSimpleAsComplex;
	Setup->bNeverNeedsCookedCollisionData = true;
	Local = FBox(Shape.Bounds.Min * Large, Shape.Bounds.Max * Large);
	for (const FArenaKarmaShape::FPart& Its : Shape.Boxes)
	{
		FKBoxElem& Box = Setup->AggGeom.BoxElems.AddDefaulted_GetRef();
		Box.SetTransform(FTransform(Its.At.GetRotation(), Its.At.GetLocation() * Large));
		const FVector Edges = Its.Size * Its.At.GetRotation().UnrotateVector(Large).GetAbs();
		Box.X = float(Edges.X);
		Box.Y = float(Edges.Y);
		Box.Z = float(Edges.Z);
	}
	for (const FArenaKarmaShape::FPart& Its : Shape.Balls)
	{
		FKSphereElem& Ball = Setup->AggGeom.SphereElems.AddDefaulted_GetRef();
		Ball.Center = Its.At.GetLocation() * Large;
		Ball.Radius = float(Its.Size.X * Large.GetAbs().GetMin());
	}
	const auto AddHull = [this](const TArray<FVector>& Corners)
	{
		TArray<Chaos::FConvex::FVec3Type> Points;
		for (const FVector& Corner : Corners)
		{
			Points.Add(Chaos::FConvex::FVec3Type(FVector3f(Corner)));
		}
		Chaos::FConvexPtr Convex(new Chaos::FConvex(Points, 0.f));
		if (Convex->NumPlanes() > 3)
		{
			FKConvexElem& Its = Setup->AggGeom.ConvexElems.AddDefaulted_GetRef();
			Its.VertexData = Corners;
			Its.UpdateElemBox();
			Its.SetConvexMeshObject(MoveTemp(Convex));
		}
	};
	for (const FArenaKarmaShape::FPart& Its : Shape.Cylinders)
	{
		TArray<FVector> Corners;
		constexpr int32 Sides = 16;
		for (int32 i = 0; i < 2 * Sides; ++i)
		{
			const double Angle = UE_DOUBLE_TWO_PI * (i / 2) / Sides;
			Corners.Add(Its.At.TransformPosition(FVector(Its.Size.X * FMath::Cos(Angle), Its.Size.X * FMath::Sin(Angle), (i & 1 ? 0.5 : -0.5) * Its.Size.Z)) * Large);
		}
		AddHull(Corners);
	}
	for (const TArray<FVector>& Its : Shape.Hulls)
	{
		TArray<FVector> Corners;
		for (const FVector& Corner : Its)
		{
			Corners.Add(Corner * Large);
		}
		AddHull(Corners);
	}
	Setup->CreatePhysicsMeshes();
}

FBoxSphereBounds UArenaKarmaShapeComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	return Local.IsValid ? FBoxSphereBounds(Local).TransformBy(LocalToWorld) : Super::CalcBounds(LocalToWorld);
}
