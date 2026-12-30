#include "ArenaProjectors.h"
#include "ArenaBakedLight.h"
#include "ArenaDrawOrder.h"
#include "ArenaCharacter.h"
#include "ArenaFlag.h"
#include "ArenaMarks.h"
#include "ArenaMover.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaSilhouette.h"
#include "ArenaUE2Looks.h"
#include "ArenaUE2World.h"
#include "ArenaUserSettings.h"
#include "OpenUT2k4.h"
#include "Async/ParallelFor.h"
#include "ArenaSkybox.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "DynamicMeshBuilder.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "StaticMeshResources.h"

/*
 * UT2004's rules, measured in its own client with projectors on test surfaces:
 *
 * Texture        USize x DrawScale wide (UE2 units) at the projector in both directions, widening with FOV; u to the right,
 *                v down. It repeats or stops at its edges like the texture says. With FOV 0 it is VSize x DrawScale high, and
 *                on meshes it doesn't start at the projector but at the origin of the world: u = P | right / width,
 *                v = -P | up / height.
 * Frustum        a square around the projection, from the projector to MaxTraceDistance along its edges. With FOV 0 a diamond,
 *                whose corners are where the square's sides would be doubled: |y| + |z| <= width.
 * Coverage       a BSP polygon, terrain or mesh triangle unless all its corners are outside of the same side of the frustum.
 *                Only bClipBSP and bClipStaticMesh cut them. An actor that moves as a whole. With bDynamicAttach always BSP, cut
 *                at the sides, and every mesh whose bounding sphere it touches as a whole. FOV 0 leaves out all meshes, but
 *                not with bDynamicAttach. Meshes without collision (bCollideActors False) are always left out.
 * Strength       BSP, terrain and the static meshes of the level get the cosine between their normal and the projector,
 *                nothing from behind; of a mesh the cosine at its corners, blended across each triangle. Meshes that move,
 *                all meshes under one that isn't bStatic, and with bDynamicAttach terrain as well get something else that
 *                depends on where the camera looks: X / |(X, s, t)|, where X = the cosine and, with V = the normal + the
 *                camera's direction and k = tan(FOV / 2), s = V | right + k (V | projector), t = V | up - k (V | projector)
 *                (UE2_FACING). Seen from straight above the ground gets all of it. So a player's shadow on terrain is
 *                darkest from above. bProjectOnBackfaces: all of it, on BSP only in front.
 * Not bStatic    (marks on walls, DynamicProjector): a static mesh that one of them touches is covered as a whole, behind the
 *                projector and beyond its end too. So the scorch mark on a wall also shows on the board that leans there, but
 *                not with bClipStaticMesh (bullet holes, slime).
 * Fading         bGradient: where the strength is the cosine linear, from 1 at the projector to 0 at MaxTraceDistance. Where
 *                it depends on the camera by the alpha of GradientTexture, which with the default has 16 steps only: 1 at the
 *                projector, then 14/15 from 1/20 of the way on ...
 * Coming, going  AttachProjector(FadeInTime): linear, in real time, whatever the speed of the game. AbandonProjector(Lifetime):
 *                linear during its last second, of game time.
 * Twice          a bLevelStatic projector is drawn two times (the same map with the flag taken away shows it once).
 * Order          on a see-through mesh right after it, onto everything seen there. One with bDisableSorting is drawn before the
 *                light on the level, which then shines on what is seen through it as well.
 * Shadows        ShadowProjector: FOV = atan((2 x bounds + 160) / LightDistance) in whole degrees, 5 units above the actor's
 *                place, black, with fading; as a whole 1 - (distance from the camera / CullDistance)^2, in steps of 18/255.
 *                Not with the own eyes,
 *                and only of an actor that was in view during the last 4 seconds. The meshes with bActorShadows: the body and the weapon in its
 *                hands, not a vehicle's guns. Their picture is taken around the root bone, but thrown from the actor's place:
 *                the shadow is a little off, just as much as in UT2004.
 */
namespace ArenaProjectorsLocal
{
	constexpr double Scale = ArenaUE2World::Scale;

	/** Projector's default GradientTexture. */
	const TCHAR* const DefaultGradient = TEXT("Engine.GRADIENT_Fade");

	/** Gives a material the GradientTexture that "ProjRange" z = Fade asks for. Returns that z: 1 (linear) if there is no such texture. */
	float SetGradient(UMaterialInstanceDynamic& Material, int32 Fade, const FString& Path)
	{
		UTexture2D* Texture = Fade > 1 ? ArenaRuntimeContent::LoadTextureByObjectPath(Path, true, true) : nullptr;
		if (Texture)
		{
			Material.SetTextureParameterValue(TEXT("Gradient"), Texture);
		}
		return float(Texture ? Fade : FMath::Min(Fade, 1));
	}

	struct FCorner
	{
		FVector3d Pos;
		FVector3d Normal;
	};
	using FPolygon = TArray<FCorner, TInlineAllocator<12>>;

	/** The sides of a frustum in the projector's space: outside where N | P > D. */
	struct FSides
	{
		FVector3d N[6];
		double D[6];

		FSides(double Half, double Growth, double Far, bool bParallel)
		{
			for (int32 i = 0; i < 4; ++i)
			{
				const double Y = i == 0 ? 1.0 : i == 1 ? -1.0 : 0.0, Z = i == 2 ? 1.0 : i == 3 ? -1.0 : 0.0;
				N[i] = bParallel ? FVector3d(0.0, i & 1 ? 1.0 : -1.0, i & 2 ? 1.0 : -1.0) : FVector3d(-Growth, Y, Z);
				D[i] = bParallel ? 2.0 * Half : Half;
			}
			N[4] = FVector3d(-1.0, 0.0, 0.0);
			D[4] = 0.0;
			N[5] = FVector3d(1.0, 0.0, 0.0);
			D[5] = Far;
		}

		double Outside(int32 Side, const FVector3d& P) const { return (N[Side] | P) - D[Side]; }

		/** The first Num of them for a projector there, as planes in the space of a surface. */
		TArray<FPlane, TInlineAllocator<6>> In(const FTransform& Frame, const FTransform& Surface, int32 Num) const
		{
			TArray<FPlane, TInlineAllocator<6>> Out;
			for (int32 i = 0; i < Num; ++i)
			{
				const FVector World = Frame.GetRotation().RotateVector(N[i]);
				Out.Add(FPlane(Surface.GetRotation().UnrotateVector(World) * Surface.GetScale3D(), D[i] + (World | (Frame.GetLocation() - Surface.GetLocation()))));
			}
			return Out;
		}

		/** Every corner is beyond the same side. */
		bool Misses(const FPolygon& Polygon) const
		{
			for (int32 Side = 0; Side < 6; ++Side)
			{
				bool bAll = true;
				for (int32 i = 0; i < Polygon.Num() && bAll; ++i)
				{
					bAll = Outside(Side, Polygon[i].Pos) > 0.0;
				}
				if (bAll)
				{
					return true;
				}
			}
			return false;
		}

		bool Misses(const FSphere& Sphere) const
		{
			for (int32 Side = 0; Side < 6; ++Side)
			{
				if (Outside(Side, Sphere.Center) > Sphere.W * N[Side].Size())
				{
					return true;
				}
			}
			return false;
		}

		void Clip(FPolygon& Polygon) const
		{
			FPolygon In;
			for (int32 Side = 0; Side < 6 && Polygon.Num() >= 3; ++Side)
			{
				In = Polygon;
				Polygon.Reset();
				for (int32 i = 0; i < In.Num(); ++i)
				{
					const FCorner &A = In[i], &B = In[(i + 1) % In.Num()];
					const double DA = Outside(Side, A.Pos), DB = Outside(Side, B.Pos);
					if (DA <= 0.0)
					{
						Polygon.Add(A);
					}
					if ((DA <= 0.0) != (DB <= 0.0))
					{
						const double T = DA / (DA - DB);
						Polygon.Add({ FMath::Lerp(A.Pos, B.Pos, T), FMath::Lerp(A.Normal, B.Normal, T) });
					}
				}
			}
		}
	};
}

/** What a projector covers, in its own space. */
struct UArenaProjectorSubsystem::FPicked
{
	/** On what is always drawn, then on each mesh with a CullDistance and each see-through one. */
	struct FPart
	{
		ArenaRuntimeContent::FMeshSection Section;
		/** The texture starts at the origin of the world (meshes, FOV 0). */
		bool bWorldTexture = false;
		float CullDistance = 0.f;
		FBox CullBox = FBox(ForceInit);
		/** The see-through mesh it is on. */
		const UArenaMapMeshComponent* Mesh = nullptr;
	};
	TArray<FPart> Parts;
	int32 Polygons[4] = { 0, 0, 0, 0 };
};

UArenaProjectorSubsystem* UArenaProjectorSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UArenaProjectorSubsystem>() : nullptr;
}

bool UArenaProjectorSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UArenaProjectorSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UArenaProjectorSubsystem, STATGROUP_Tickables);
}

bool UArenaProjectorSubsystem::SetFrustum(FProjector& P, double DrawScale, double Fov, double Trace)
{
	using namespace ArenaProjectorsLocal;
	const FIntPoint Size = P.Texture.IsEmpty() ? FIntPoint::ZeroValue : ArenaRuntimeContent::GetMaterialSize(P.Texture);
	const double Width = Size.X * DrawScale;
	if (Width <= 0.0 || Trace <= 0.0)
	{
		return false;
	}
	P.Half = 0.5 * Width * Scale;
	P.HalfHeight = Fov <= 0.0 ? P.Half * Size.Y / Size.X : P.Half;
	P.Growth = FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(Fov, 0.0, 170.0) * 0.5));
	P.bParallel = Fov <= 0.0;
	P.Wider = FMath::Sqrt(0.5 * (1.0 + FMath::Square(double(Size.Y) / Size.X)));
	P.Length = Trace * Scale;
	// (UE2 goes MaxTraceDistance along the edges of the frustum, not along its axis)
	P.Far = P.Length * FMath::Sqrt((1.0 + FMath::Square(P.Growth)) / (1.0 + 2.0 * FMath::Square(P.Growth * P.Wider)));
	P.TexelsPerCm = Size.X / (2.0 * P.Half);
	return true;
}

void UArenaProjectorSubsystem::Begin(const TSharedPtr<FJsonObject>& Map)
{
	using namespace ArenaProjectorsLocal;
	const TArray<TSharedPtr<FJsonValue>>* Actors = nullptr;
	bHeadlights = ArenaUE2Looks::HasHeadlights(Map);
	if (Projectors.Num() > 0 || !UArenaBakedLightSubsystem::IsActive(this) || !Map.IsValid() || !Map->TryGetArrayField(TEXT("actors"), Actors))
	{
		return;
	}
	const TSharedPtr<FJsonObject>* Defaults = nullptr;
	Map->TryGetObjectField(TEXT("class_defaults"), Defaults);
	for (const TSharedPtr<FJsonValue>& V : *Actors)
	{
		const TSharedPtr<FJsonObject> Record = V.IsValid() ? V->AsObject() : nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Chain = nullptr;
		if (!Record.IsValid() || !Record->TryGetArrayField(TEXT("class_chain"), Chain)
			|| !Chain->ContainsByPredicate([](const TSharedPtr<FJsonValue>& C) { return C->AsString() == TEXT("Projector"); }))
		{
			continue;
		}
		const TSharedPtr<FJsonObject>*Own = nullptr, *Class = nullptr;
		Record->TryGetObjectField(TEXT("properties"), Own);
		if (Defaults && !(*Defaults)->TryGetObjectField(Record->GetStringField(TEXT("class")), Class))
		{
			(*Defaults)->TryGetObjectField(TEXT("Projector"), Class);
		}
		const FArenaUE2Props Props = FArenaUE2Props::Merge(Class ? *Class : nullptr, Own ? *Own : nullptr);
		FProjector P;
		P.Name = Record->GetStringField(TEXT("name"));
		P.Texture = Props.Str(TEXT("ProjTexture"));
		if (!SetFrustum(P, Props.Num(TEXT("DrawScale"), 1.0), Props.Num(TEXT("FOV")), Props.Num(TEXT("MaxTraceDistance"), 1000.0)))
		{
			continue;
		}
		P.Frame = FTransform(Props.Rot(TEXT("Rotation")), Props.Vec(TEXT("Location")) * Scale);
		P.MaterialOp = FMath::Clamp(int32(Props.Num(TEXT("MaterialBlendingOp"))), 0, 3);
		P.FrameOp = FMath::Clamp(int32(Props.Num(TEXT("FrameBufferBlendingOp"), 1.0)), 0, 3);
		P.Gradient = Props.Bool(TEXT("bGradient")) ? Props.Str(TEXT("GradientTexture")) : FString();
		P.bDynamicAttach = Props.Bool(TEXT("bDynamicAttach"));
		P.bBsp = P.bDynamicAttach || Props.Bool(TEXT("bProjectBSP"), true);
		P.bTerrain = Props.Bool(TEXT("bProjectTerrain"), true);
		P.bMeshes = Props.Bool(TEXT("bProjectStaticMesh"), true) && (!P.bParallel || P.bDynamicAttach);
		P.bActors = Props.Bool(TEXT("bProjectActor"), true) && !Props.Bool(TEXT("bLevelStatic"));
		P.bClipBsp = P.bDynamicAttach || Props.Bool(TEXT("bClipBSP"));
		P.bClipMeshes = Props.Bool(TEXT("bClipStaticMesh"));
		P.bOnUnlit = Props.Bool(TEXT("bProjectOnUnlit"));
		P.bOnAlpha = Props.Bool(TEXT("bProjectOnAlpha"));
		P.bBackfaces = Props.Bool(TEXT("bProjectOnBackfaces"));
		P.bTwice = Props.Bool(TEXT("bLevelStatic"));
		P.ProjectTag = Props.Name(TEXT("ProjectTag"));
		P.Ride.AttachTag = Props.Name(TEXT("AttachTag"));
		P.bMoves = !P.Ride.AttachTag.IsNone();
		P.bWholeMeshes = !Props.Bool(TEXT("bStatic"), true);
		P.CullDistance = Props.Num(TEXT("CullDistance")) * Scale;
		Finish(P);
		Projectors.Add(MoveTemp(P));
	}
}

void UArenaProjectorSubsystem::Finish(FProjector& P)
{
	P.Fade = P.Gradient.IsEmpty() || P.Gradient.EndsWith(TEXT("GRADIENT_Clip")) ? 0 : P.Gradient.EndsWith(TEXT("GRADIENT_Fade")) ? 3 : 2;
	const double Side = (P.Half + P.Growth * P.Far) * P.Wider * (P.bParallel ? 2.0 : 1.0);
	P.Bounds = FBox(FVector(0.0, -Side, -Side), FVector(P.Far, Side, Side)).TransformBy(P.Frame);
}

void UArenaProjectorSubsystem::AddSurface(const FArenaProjectorSurface& Surface)
{
	if (Surface.Positions.Num() > 0 && Surface.Normals.Num() == Surface.Positions.Num())
	{
		Surfaces.Add(Surface);
	}
}

void UArenaProjectorSubsystem::Pick(const FProjector& P, TConstArrayView<FArenaProjectorSurface> From, FPicked& Out) const
{
	using namespace ArenaProjectorsLocal;
	using EKind = FArenaProjectorSurface::EKind;
	const FSides Sides(P.Half * P.Wider, P.Growth * P.Wider, P.Far, P.bParallel);

	Out.Parts.SetNum(1);
	const FTransform ToLocal = P.Frame.Inverse();
	TArray<FVector3d> Pos;
	for (const FArenaProjectorSurface& Surface : From)
	{
		const bool bMesh = Surface.Kind == EKind::Mesh || Surface.Kind == EKind::Mover;
		if (Surface.Kind == EKind::Bsp ? !P.bBsp || (Surface.bUnlit && !P.bOnUnlit) || (Surface.bBlends && !P.bOnAlpha)
			: Surface.Kind == EKind::Terrain ? !P.bTerrain
			: !P.bMeshes || (!P.ProjectTag.IsNone() && Surface.Tag != P.ProjectTag) || (Surface.Kind == EKind::Mover && !P.bActors))
		{
			continue;
		}
		const FTransform& T = Surface.Transform;
		const bool bPlaced = !T.Equals(FTransform::Identity, 0.0);
		if (bMesh)
		{
			FBox Local(ForceInit);
			for (const FVector3f& V : Surface.Positions)
			{
				Local += FVector(V);
			}
			if (!Local.TransformBy(T).Intersect(P.Bounds))
			{
				continue;
			}
		}
		Pos.SetNumUninitialized(Surface.Positions.Num());
		FBox Box(ForceInit);
		for (int32 i = 0; i < Pos.Num(); ++i)
		{
			Pos[i] = ToLocal.TransformPosition(bPlaced ? T.TransformPosition(FVector(Surface.Positions[i])) : FVector(Surface.Positions[i]));
			Box += Pos[i];
		}
		if (Box.Max.X < 0.0 || Box.Min.X > P.Far)
		{
			continue;
		}
		int32 Part = 0;
		const bool bWorldTexture = bMesh && P.bParallel;
		if (Surface.CullDistance > 0.f || bWorldTexture || Surface.Mesh)
		{
			Part = Out.Parts.IndexOfByPredicate([&](const FPicked::FPart& Old)
			{
				return Old.CullDistance == Surface.CullDistance && Old.CullBox == Surface.CullBox && Old.bWorldTexture == bWorldTexture && Old.Mesh == Surface.Mesh;
			});
			if (Part == INDEX_NONE)
			{
				Part = Out.Parts.Num();
				FPicked::FPart& New = Out.Parts.AddDefaulted_GetRef();
				New.CullDistance = Surface.CullDistance;
				New.CullBox = Surface.CullBox;
				New.bWorldTexture = bWorldTexture;
				New.Mesh = Surface.Mesh;
			}
		}
		ArenaRuntimeContent::FMeshSection& S = Out.Parts[Part].Section;
		const auto NormalOf = [&](uint32 V)
		{
			FVector N(Surface.Normals[V]);
			if (bPlaced)
			{
				N = T.GetRotation().RotateVector(N * T.GetSafeScaleReciprocal(T.GetScale3D()));
			}
			return ToLocal.TransformVectorNoScale(N).GetSafeNormal();
		};
		// (UE2_FACING, in the material)
		const bool bFromView = Surface.Kind == EKind::Mover || (bMesh && (P.bDynamicAttach || P.bWholeMeshes)) || (Surface.Kind == EKind::Terrain && P.bDynamicAttach);
		const auto Add = [&](const FPolygon& Polygon)
		{
			const uint32 First = uint32(S.Positions.Num());
			for (const FCorner& C : Polygon)
			{
				S.Positions.Add(FVector3f(C.Pos));
				S.Normals.Add(FVector3f(C.Normal.GetSafeNormal()));
				S.UV0.Add(P.bBackfaces ? FVector2f(1.f, bFromView ? -1.f : 0.f) : bFromView ? FVector2f(0.f, 1.f) : FVector2f(float(FMath::Clamp(-C.Normal.X, 0.0, 1.0)), 0.f));
				S.UV1.Add(FVector2f(Surface.Kind == EKind::Terrain ? 1.f : 0.f, Surface.bBlends ? 1.f : 0.f));
			}
			for (int32 i = 2; i < Polygon.Num(); ++i)
			{
				S.Indices.Append({ First, First + uint32(i) - 1, First + uint32(i) });
			}
			++Out.Polygons[int32(Surface.Kind)];
		};

		const TConstArrayView<uint32> Idx = Surface.Indices;
		FPolygon Polygon;
		bool bWhole = false;
		if (bMesh && P.bDynamicAttach)
		{
			const FVector3d Centre = Box.GetCenter();
			double Radius = 0.0;
			for (const FVector3d& V : Pos)
			{
				Radius = FMath::Max(Radius, FVector3d::DistSquared(V, Centre));
			}
			if (Sides.Misses(FSphere(Centre, FMath::Sqrt(Radius))))
			{
				continue;
			}
			bWhole = true;
		}
		else if (Surface.Kind == EKind::Mover || (bMesh && P.bWholeMeshes))
		{
			// one triangle within reach is enough
			for (int32 i = 0; i + 2 < Idx.Num() && !bWhole; i += 3)
			{
				Polygon = { { Pos[Idx[i]], FVector3d::ZeroVector }, { Pos[Idx[i + 1]], FVector3d::ZeroVector }, { Pos[Idx[i + 2]], FVector3d::ZeroVector } };
				bWhole = !Sides.Misses(Polygon);
			}
			if (!bWhole)
			{
				continue;
			}
		}
		const bool bClip = Surface.Kind == EKind::Bsp ? P.bClipBsp : Surface.Kind == EKind::Mesh && P.bClipMeshes;
		for (int32 i = 0; i + 2 < Idx.Num();)
		{
			Polygon.Reset();
			for (int32 k = 0; k < 3; ++k)
			{
				Polygon.Add({ Pos[Idx[i + k]], FVector3d::ZeroVector });
			}
			const int32 Start = i;
			i += 3;
			int32 Last[3] = { Start, Start + 1, Start + 2 };
			if (Surface.Kind == EKind::Bsp)
			{
				// (v0, v2, v1), (v0, v3, v2) ...: the corners of the polygon come backwards
				bool bForward = false, bBackward = false;
				for (; i + 2 < Idx.Num() && Idx[i] == Idx[Start]; i += 3)
				{
					const bool bNext = !bBackward && Idx[i + 1] == Idx[Last[2]], bBefore = !bForward && Idx[i + 2] == Idx[Last[1]];
					if (!bNext && !bBefore)
					{
						break;
					}
					bForward |= bNext;
					bBackward |= bBefore && !bNext;
					if (bNext)
					{
						Polygon.Add({ Pos[Idx[i + 2]], FVector3d::ZeroVector });
					}
					else
					{
						Polygon.Insert({ Pos[Idx[i + 1]], FVector3d::ZeroVector }, 1);
					}
					Last[1] = i + 1;
					Last[2] = i + 2;
				}
			}
			if (!bWhole && Sides.Misses(Polygon))
			{
				continue;
			}
			if (Surface.Kind == EKind::Bsp)
			{
				// (one plane: any corner has its normal)
				const FVector3d N = NormalOf(Idx[Start]);
				if (N.X > -1e-3)
				{
					continue;
				}
				for (FCorner& C : Polygon)
				{
					C.Normal = N;
				}
			}
			else
			{
				bool bFaces = P.bBackfaces;
				for (int32 k = 0; k < 3; ++k)
				{
					Polygon[k].Normal = NormalOf(Idx[Start + k]);
					bFaces |= Polygon[k].Normal.X < 0.0;
					if (!bFromView)
					{
						// (no less than nothing at the corners, before anything is cut)
						Polygon[k].Normal.X = FMath::Min(Polygon[k].Normal.X, 0.0);
					}
				}
				if (!bFaces)
				{
					continue;
				}
			}
			if (bClip)
			{
				Sides.Clip(Polygon);
			}
			if (Polygon.Num() >= 3)
			{
				Add(Polygon);
			}
		}
	}
	for (FPicked::FPart& Part : Out.Parts)
	{
		Part.Section.Material = TEXT("None");
		Part.Section.bCollides = false;
	}
	Out.Parts.RemoveAll([](const FPicked::FPart& Part) { return Part.Section.Indices.Num() == 0; });
}

UMaterialInstanceDynamic* UArenaProjectorSubsystem::MakeMaterial(const FProjector& P, EDraw How)
{
	static const TCHAR* const Blends[] = { TEXT("Modulate"), TEXT("Modulate"), TEXT("Alpha"), TEXT("Add") };
	static const TCHAR* const Masters[] = { TEXT("M_ArenaProjected"), TEXT("M_ArenaProjector"), TEXT("M_ArenaMark") };
	UMaterialInstanceDynamic* M = ArenaRuntimeContent::CreateProjectorMaterial(P.Texture, FString(Masters[int32(How)]) + Blends[P.FrameOp], this);
	if (!M)
	{
		return nullptr;
	}
	M->SetVectorParameterValue(TEXT("ProjSize"), FLinearColor(float(P.Half), float(P.HalfHeight), float(P.Growth), float(P.Growth)));
	const float Fade = ArenaProjectorsLocal::SetGradient(*M, P.Fade, P.Gradient);
	M->SetVectorParameterValue(TEXT("ProjRange"), FLinearColor(float(P.Length), float(P.TexelsPerCm), Fade, 0.f));
	M->SetScalarParameterValue(TEXT("MaterialOp"), float(P.MaterialOp));
	if (How == EDraw::Box)
	{
		// one that moves is drawn onto everything in its frustum, the others only onto actors, there without an end
		const auto On = [&](bool b) { return P.bMoves && b ? 1.f : 0.f; };
		M->SetVectorParameterValue(TEXT("ProjRange"), FLinearColor(float(P.Length), float(P.TexelsPerCm), Fade, On(true)));
		M->SetVectorParameterValue(TEXT("Receivers"), FLinearColor(P.bActors ? 1.f : 0.f, On(P.bBsp), On(P.bMeshes), On(P.bTerrain)));
		M->SetScalarParameterValue(TEXT("Backfaces"), P.bBackfaces ? 1.f : 0.f);
		M->SetScalarParameterValue(TEXT("OnUnlit"), P.bOnUnlit ? 1.f : 0.f);
	}
	return M;
}

AActor* UArenaProjectorSubsystem::GetHolder()
{
	if (!Holder)
	{
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		Holder = GetWorld()->SpawnActor<AActor>(Params);
		if (Holder)
		{
			Holder->Tags.Add(UArenaBakedLightSubsystem::OverlayTag);
		}
	}
	return Holder;
}

UStaticMeshComponent* UArenaProjectorSubsystem::Draw(UStaticMesh* Mesh, UMaterialInstanceDynamic* Material, const FTransform& Transform, float CullDistance, const FBox& CullBox, const UArenaMapMeshComponent* After)
{
	if (!GetHolder() || !Mesh || !Material)
	{
		return nullptr;
	}
	UArenaMapMeshComponent* C = NewObject<UArenaMapMeshComponent>(Holder);
	C->CullDistance = CullDistance;
	C->CullBox = CullBox;
	C->SetStaticMesh(Mesh);
	C->SetWorldTransform(Transform);
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetGenerateOverlapEvents(false);
	C->SetCastShadow(false);
	C->SetCanEverAffectNavigation(false);
	C->bUseAsOccluder = false;
	C->bVisibleInRayTracing = false;
	C->SetTranslucentSortPriority(ArenaUE2World::DrawProjectors);
	if (UArenaDrawOrder* Order = After ? UArenaDrawOrder::Get(this) : nullptr)
	{
		Order->AddFollower(*After, *C);
	}
	for (int32 Slot = 0; Slot < FMath::Max(1, C->GetNumMaterials()); ++Slot)
	{
		C->SetMaterial(Slot, Material);
	}
	C->RegisterComponent();
	return C;
}

void UArenaProjectorSubsystem::Build()
{
	using namespace ArenaProjectorsLocal;
	KeepLevel();
	if (Projectors.Num() == 0)
	{
		Surfaces.Empty();
		return;
	}
	const double Start = FPlatformTime::Seconds();
	TArray<FPicked> Picked;
	Picked.SetNum(Projectors.Num());
	ParallelFor(Projectors.Num(), [&](int32 i)
	{
		if (!Projectors[i].bMoves)
		{
			Pick(Projectors[i], Surfaces, Picked[i]);
		}
	});
	Surfaces.Empty();
	int32 Drawn = 0, Triangles = 0, Polygons[4] = { 0, 0, 0, 0 };
	for (int32 i = 0; i < Projectors.Num(); ++i)
	{
		const FProjector& P = Projectors[i];
		UMaterialInstanceDynamic* Material = Picked[i].Parts.Num() > 0 ? MakeMaterial(P, EDraw::Level) : nullptr;
		if (!Material)
		{
			continue;
		}
		UMaterialInstanceDynamic* WorldMaterial = nullptr;
		for (int32 k = 0; k < Picked[i].Parts.Num(); ++k)
		{
			const FPicked::FPart& Part = Picked[i].Parts[k];
			UStaticMesh* Mesh = ArenaRuntimeContent::BuildStaticMesh(FString::Printf(TEXT("Projector_%s_%d"), *P.Name, k), { Part.Section });
			UMaterialInstanceDynamic* Look = Material;
			if (Part.bWorldTexture)
			{
				WorldMaterial = WorldMaterial ? WorldMaterial : MakeMaterial(P, EDraw::Level);
				Look = WorldMaterial;
				const FVector2f Shift = P.GetWorldShift();
				Look->SetVectorParameterValue(TEXT("ProjShift"), FLinearColor(Shift.X, Shift.Y, 0.f, 0.f));
			}
			for (int32 Pass = 0; Pass < (P.bTwice ? 2 : 1); ++Pass)
			{
				UStaticMeshComponent* C = Draw(Mesh, Look, P.Frame, Part.CullDistance, Part.CullBox, Part.Mesh);
				if (C && P.CullDistance > 0.0)
				{
					C->SetCullDistance(float(P.CullDistance));
				}
			}
			Triangles += Part.Section.Indices.Num() / 3;
		}
		++Drawn;
		for (int32 k = 0; k < 4; ++k)
		{
			Polygons[k] += Picked[i].Polygons[k];
		}
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Projectors: %d, %d on the level with %d BSP polygons, %d terrain, %d mesh and %d mover triangles (%d drawn) in %.3f s"),
		Projectors.Num(), Drawn, Polygons[0], Polygons[1], Polygons[2], Polygons[3], Triangles, FPlatformTime::Seconds() - Start);
}

FVector2f UArenaProjectorSubsystem::FProjector::GetWorldShift() const
{
	const FVector Place = Frame.GetLocation();
	return FVector2f(float(FMath::Frac((Place | Frame.GetUnitAxis(EAxis::Y)) / (2.0 * Half)) - 0.5), float(FMath::Frac(-(Place | Frame.GetUnitAxis(EAxis::Z)) / (2.0 * HalfHeight)) - 0.5));
}

void UArenaProjectorSubsystem::KeepLevel()
{
	using EKind = FArenaProjectorSurface::EKind;
	const double Start = FPlatformTime::Seconds();
	Level.Reset();
	Trees.Reset();
	TMap<const FVector3f*, int32> Known;
	TArray<bool> Fans;
	for (const FArenaProjectorSurface& S : Surfaces)
	{
		if (S.Kind == EKind::Mover)
		{
			continue; // (marks have no bProjectActor)
		}
		const int32* Old = Known.Find(S.Positions.GetData());
		const int32 Tree = Old ? *Old : Trees.Add(MakeUnique<FArenaPolygonTree>());
		if (!Old)
		{
			Known.Add(S.Positions.GetData(), Tree);
			Fans.Add(S.Kind == EKind::Bsp);
			Trees[Tree]->Positions = S.Positions;
			Trees[Tree]->Normals = S.Normals;
			Trees[Tree]->Indices = S.Indices;
		}
		FKept& Kept = Level.AddDefaulted_GetRef();
		Kept.Surface = S;
		Kept.Surface.Positions = Trees[Tree]->Positions;
		Kept.Surface.Normals = Trees[Tree]->Normals;
		Kept.Surface.Indices = {};
		Kept.Surface.Mesh = nullptr;
		Kept.Mesh = S.Mesh;
		Kept.Tree = Tree;
	}
	ParallelFor(Trees.Num(), [&](int32 i) { Trees[i]->Build(Fans[i]); }, EParallelForFlags::Unbalanced);
	SIZE_T Size = 0;
	int32 Triangles = 0;
	for (const TUniquePtr<FArenaPolygonTree>& Tree : Trees)
	{
		Size += Tree->GetAllocatedSize();
		Triangles += Tree->Indices.Num() / 3;
	}
	for (FKept& Kept : Level)
	{
		Kept.Bounds = Trees[Kept.Tree]->GetBounds().TransformBy(Kept.Surface.Transform);
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Projectors: %d surfaces kept for marks, %d different ones with %d triangles, %.1f MB, in %.3f s"),
		Level.Num(), Trees.Num(), Triangles, double(Size) / (1024.0 * 1024.0), FPlatformTime::Seconds() - Start);
}

struct UArenaProjectorSubsystem::FReached
{
	struct FGeometry
	{
		TArray<FVector3f> Positions, Normals;
		TArray<uint32> Indices;
	};
	TArray<TUniquePtr<FGeometry>, TInlineAllocator<8>> Geometry;
	TArray<FArenaProjectorSurface, TInlineAllocator<8>> Surfaces;
};

void UArenaProjectorSubsystem::Reach(const FProjector& P, FReached& Out) const
{
	using namespace ArenaProjectorsLocal;
	using EKind = FArenaProjectorSurface::EKind;
	const FSides Sides(P.Half * P.Wider, P.Growth * P.Wider, P.Far, P.bParallel);
	for (const FKept& Kept : Level)
	{
		if (!Kept.Bounds.Intersect(P.Bounds))
		{
			continue;
		}
		const FArenaPolygonTree& Tree = *Trees[Kept.Tree];
		TUniquePtr<FReached::FGeometry> G;
		const auto Take = [&](TConstArrayView<uint32> Indices)
		{
			if (!G)
			{
				G = MakeUnique<FReached::FGeometry>();
			}
			// (every polygon with corners of its own, so that the fans stay apart)
			const int32 First = G->Positions.Num();
			TArray<uint32, TInlineAllocator<16>> Old;
			for (const uint32 V : Indices)
			{
				int32 New = Old.Find(V);
				if (New == INDEX_NONE)
				{
					New = Old.Add(V);
					G->Positions.Add(Tree.Positions[V]);
					G->Normals.Add(Tree.Normals[V]);
				}
				G->Indices.Add(uint32(First + New));
			}
		};
		// a mesh that is covered as a whole gets it without an end in front and behind (its texture shows nothing at the sides)
		const bool bWhole = Kept.Surface.Kind == EKind::Mesh && (P.bDynamicAttach || (P.bWholeMeshes && !P.bClipMeshes));
		bool bTouched = !bWhole;
		if (bWhole)
		{
			Tree.Find(Sides.In(P.Frame, Kept.Surface.Transform, 6), [&](TConstArrayView<uint32>) { bTouched = true; });
		}
		if (bTouched)
		{
			Tree.Find(Sides.In(P.Frame, Kept.Surface.Transform, bWhole ? 4 : 6), Take);
		}
		if (G)
		{
			FArenaProjectorSurface& S = Out.Surfaces.Add_GetRef(Kept.Surface);
			S.Positions = G->Positions;
			S.Normals = G->Normals;
			S.Indices = G->Indices;
			S.Mesh = Kept.Mesh.Get();
			Out.Geometry.Add(MoveTemp(G));
		}
	}
}

UArenaMarksComponent* UArenaProjectorSubsystem::GetMarks(const FProjector& P, const UArenaMapMeshComponent* After)
{
	const FString Key = FString::Printf(TEXT("%s|%s|%d|%d|%.3f|%.3f|%.5f|%.2f|%p"), *P.Texture, P.Fade > 0 ? *P.Gradient : TEXT(""), P.FrameOp, P.MaterialOp, P.Half, P.HalfHeight, P.Growth, P.Length, After);
	if (UArenaMarksComponent* Old = Marks.FindRef(Key).Get())
	{
		return Old;
	}
	// (marks of ever new sizes: what is empty goes)
	if (Marks.Num() >= 64)
	{
		for (auto It = Marks.CreateIterator(); It; ++It)
		{
			UArenaMarksComponent* C = It.Value().Get();
			if (!C || C->NumMarks() == 0)
			{
				if (C)
				{
					C->DestroyComponent();
				}
				It.RemoveCurrent();
			}
		}
	}
	AActor* Owner = GetHolder();
	UMaterialInstanceDynamic* Material = Owner ? MakeMaterial(P, EDraw::Mark) : nullptr;
	if (!Material)
	{
		return nullptr;
	}
	UArenaMarksComponent* C = NewObject<UArenaMarksComponent>(Owner);
	C->SetLook(Material);
	if (UArenaDrawOrder* Order = After ? UArenaDrawOrder::Get(this) : nullptr)
	{
		Order->AddFollower(*After, *C);
	}
	C->RegisterComponent();
	Marks.Add(Key, C);
	return C;
}

int32 UArenaProjectorSubsystem::AddMark(const FArenaMark& Mark)
{
	FProjector P;
	P.Texture = Mark.Texture;
	if (Level.Num() == 0 || !SetFrustum(P, Mark.DrawScale, Mark.Fov, Mark.Trace))
	{
		return 0;
	}
	P.Frame = FTransform(Mark.Frame.GetRotation(), Mark.Frame.GetLocation());
	P.FrameOp = FMath::Clamp(Mark.FrameOp, 0, 3);
	P.MaterialOp = FMath::Clamp(Mark.MaterialOp, 0, 3);
	P.Gradient = Mark.Gradient;
	P.bDynamicAttach = Mark.bDynamicAttach;
	P.bBsp = Mark.bBsp || Mark.bDynamicAttach;
	P.bTerrain = Mark.bTerrain;
	P.bMeshes = Mark.bMeshes && (!P.bParallel || P.bDynamicAttach);
	P.bActors = false;
	P.bClipBsp = Mark.bClipBsp || Mark.bDynamicAttach;
	P.bClipMeshes = Mark.bClipMeshes;
	P.bOnUnlit = Mark.bOnUnlit;
	P.bOnAlpha = Mark.bOnAlpha;
	P.bBackfaces = Mark.bBackfaces;
	P.bWholeMeshes = Mark.bWholeMeshes;
	P.ProjectTag = Mark.ProjectTag;
	Finish(P);

	FReached Reached;
	Reach(P, Reached);
	FPicked Picked;
	Pick(P, Reached.Surfaces, Picked);
	if (Picked.Parts.Num() == 0)
	{
		return 0;
	}
	const int32 Id = ++LastMark;
	const float Now = float(GetWorld()->GetRealTimeSeconds());
	const FVector2f Times = Mark.FadeIn > 0.f ? FVector2f(Now, 1.f / Mark.FadeIn) : FVector2f(Now - 1.f, 1.f);
	const FVector Direction = P.Frame.GetUnitAxis(EAxis::X);
	const FColor Way = FLinearColor(Direction * 0.5 + 0.5).QuantizeRound();
	for (const FPicked::FPart& Part : Picked.Parts)
	{
		UArenaMarksComponent* C = GetMarks(P, Part.Mesh);
		if (!C)
		{
			continue;
		}
		const ArenaRuntimeContent::FMeshSection& S = Part.Section;
		// (where the texture starts at the origin of the world: as if the mark was there)
		const FVector2f Shift = Part.bWorldTexture ? P.GetWorldShift() * FVector2f(float(2.0 * P.Half), float(-2.0 * P.HalfHeight)) : FVector2f::ZeroVector;
		TArray<FDynamicMeshVertex> Vertices;
		Vertices.Reserve(S.Positions.Num());
		FBox Box(ForceInit);
		for (int32 i = 0; i < S.Positions.Num(); ++i)
		{
			const FVector Place = P.Frame.TransformPosition(FVector(S.Positions[i]));
			Box += Place;
			FDynamicMeshVertex& V = Vertices.Emplace_GetRef(FVector3f(Place));
			V.Color = Way;
			V.TangentZ = FVector3f(P.Frame.GetRotation().RotateVector(FVector(S.Normals[i])));
			// (packed, see build_projector_material in Tools/GenerateContent.py; the component adds the time it ends)
			V.TextureCoordinate[0] = FVector2f(S.UV0[i].X, Times.X);
			V.TextureCoordinate[1] = FVector2f((S.UV1[i].X > 0.5f ? 1.f : 0.f) + (S.UV1[i].Y > 0.5f ? 2.f : 0.f) + (S.UV0[i].Y > 0.5f ? 4.f : 0.f), Times.Y);
			V.TextureCoordinate[2] = FVector2f(S.Positions[i].Y, S.Positions[i].Z) + Shift;
			V.TextureCoordinate[3] = FVector2f(S.Positions[i].X, 0.f);
		}
		TArray<uint32> Indices = S.Indices;
		C->Put(Id, MoveTemp(Vertices), MoveTemp(Indices), Box);
	}
	return Id;
}

void UArenaProjectorSubsystem::LeaveMark(int32 Id, float Seconds)
{
	for (const TPair<FString, TWeakObjectPtr<UArenaMarksComponent>>& M : Marks)
	{
		if (UArenaMarksComponent* C = M.Value.Get())
		{
			C->SetEnd(Id, Seconds > 0.f ? GetWorld()->GetTimeSeconds() + Seconds : UArenaMarksComponent::Never);
		}
	}
}

void UArenaProjectorSubsystem::RemoveMark(int32 Id)
{
	for (const TPair<FString, TWeakObjectPtr<UArenaMarksComponent>>& M : Marks)
	{
		if (UArenaMarksComponent* C = M.Value.Get())
		{
			C->Remove(Id);
		}
	}
}

FString UArenaProjectorSubsystem::DescribeMarks() const
{
	FString Out = FString::Printf(TEXT("%d surfaces kept; %d looks of marks"), Level.Num(), Marks.Num());
	for (const TPair<FString, TWeakObjectPtr<UArenaMarksComponent>>& M : Marks)
	{
		if (const UArenaMarksComponent* C = M.Value.Get())
		{
			Out += FString::Printf(TEXT("; %s: %d with %d triangles"), *M.Key.Left(M.Key.Find(TEXT("|"))), C->NumMarks(), C->NumTriangles());
		}
	}
	return Out;
}

void UArenaProjectorSubsystem::ShowLevel(bool bShow)
{
	if (Holder)
	{
		Holder->SetActorHiddenInGame(!bShow);
	}
}

UArenaProjectorSubsystem::FBoxDraw UArenaProjectorSubsystem::MakeBox(UMaterialInstanceDynamic* Material)
{
	if (!BoxMesh)
	{
		ArenaRuntimeContent::FMeshSection Section;
		Section.Material = TEXT("None");
		Section.bCollides = false;
		for (int32 Axis = 0; Axis < 3; ++Axis)
		{
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				FVector3f N = FVector3f::ZeroVector, U = N, V = N;
				N[Axis] = float(Side);
				U[(Axis + 1) % 3] = 1.f;
				V[(Axis + 2) % 3] = float(Side);
				const uint32 First = uint32(Section.Positions.Num());
				for (const FVector3f& P : { N - U - V, N + U - V, N + U + V, N - U + V })
				{
					Section.Positions.Add(P);
					Section.Normals.Add(-N);
					Section.UV0.Add(FVector2f::ZeroVector);
				}
				// (U x V points outwards; Unreal's front faces are clockwise, so this is their inside)
				Section.Indices.Append({ First, First + 1, First + 2, First, First + 2, First + 3 });
			}
		}
		BoxMesh = ArenaRuntimeContent::BuildStaticMesh(TEXT("UE2ProjectorBox"), { Section });
	}
	FBoxDraw Out;
	Out.Comp = Draw(BoxMesh, Material, FTransform::Identity);
	Out.Material = Material;
	Out.Hide();
	return Out;
}

void UArenaProjectorSubsystem::FBoxDraw::Place(const FTransform& Frame, const FBox& Box) const
{
	UStaticMeshComponent* C = Comp.Get();
	UMaterialInstanceDynamic* M = Material.Get();
	if (C && M)
	{
		const FVector Centre = Box.GetCenter(), Extent = Box.GetExtent();
		C->SetWorldTransform(FTransform(Frame.GetRotation(), Frame.TransformPosition(Centre), Extent));
		M->SetVectorParameterValue(TEXT("BoxExtent"), FLinearColor(float(Extent.X), float(Extent.Y), float(Extent.Z)));
		M->SetVectorParameterValue(TEXT("BoxCentre"), FLinearColor(float(Centre.X), float(Centre.Y), float(Centre.Z)));
		C->SetVisibility(true);
	}
}

void UArenaProjectorSubsystem::FBoxDraw::Hide() const
{
	if (UStaticMeshComponent* C = Comp.Get())
	{
		C->SetVisibility(false);
	}
}

void UArenaProjectorSubsystem::FBoxDraw::Remove() const
{
	if (UStaticMeshComponent* C = Comp.Get())
	{
		C->DestroyComponent();
	}
}

void UArenaProjectorSubsystem::DrawBeams()
{
	using namespace ArenaProjectorsLocal;
	Beams.RemoveAllSwap([](const FBeam& B)
	{
		if (!B.Vehicle.IsValid())
		{
			B.Draw.Remove();
			return true;
		}
		return false;
	});
	// (Level.DetailMode DM_SuperHigh)
	const bool bOn = bHeadlights && UArenaUserSettings::Get()->LightingDetail > 1;
	ArenaUE2Looks::ForEachVehicle(GetWorld(), [&](const AActor& Vehicle)
	{
		FArenaVehicleState State;
		const FArenaVehicleLook* Look = ArenaUE2Looks::VehicleLookOf(Vehicle, State);
		FBeam* Beam = Beams.FindByPredicate([&](const FBeam& B) { return B.Vehicle == &Vehicle; });
		if (!bOn || !Look || !State.bDriven || Vehicle.IsHidden() || Look->BeamTexture.IsEmpty())
		{
			if (Beam)
			{
				Beam->Draw.Hide();
			}
			return;
		}
		if (!Beam)
		{
			Beam = &Beams.AddDefaulted_GetRef();
			Beam->Vehicle = &Vehicle;
			FProjector& P = Beam->Projector;
			P.Texture = Look->BeamTexture;
			P.MaterialOp = 1;
			P.FrameOp = 3;
			P.Fade = 3;
			P.Gradient = DefaultGradient;
			P.bOnUnlit = P.bOnAlpha = true;
			P.bMoves = true;
			if (SetFrustum(P, Look->BeamScale, 40.0, 2048.0))
			{
				Beam->Draw = MakeBox(MakeMaterial(P, EDraw::Box));
			}
			if (const UMeshComponent* Body = ArenaUE2Looks::VehicleBodyOf(Vehicle))
			{
				Beam->Start = FMath::Max(0.0, Body->CalcBounds(FTransform(FQuat::Identity, FVector::ZeroVector, Body->GetComponentScale())).GetBox().Max.X - Look->BeamOffset.X * Scale);
			}
		}
		const FProjector& P = Beam->Projector;
		const double Side = (P.Half + P.Growth * P.Far) * P.Wider;
		Beam->Draw.Place(FTransform(Look->BeamRotation, Look->BeamOffset * Scale) * ArenaUE2Looks::VehicleFrameOf(Vehicle),
			FBox(FVector(FMath::Min(Beam->Start, P.Far), -Side, -Side), FVector(P.Far, Side, Side)));
	});
}

void UArenaProjectorSubsystem::DrawMoving(const FVector& Camera)
{
	using namespace ArenaProjectorsLocal;
	TArray<TPair<AActor*, FBox>> Targets;
	if (const UArenaBakedLightSubsystem* Light = UArenaBakedLightSubsystem::Get(this))
	{
		Light->GetProjectorTargets(Targets);
	}
	for (int32 i = 0; i < Projectors.Num(); ++i)
	{
		FProjector& P = Projectors[i];
		FBox Box(ForceInit);
		if (P.bMoves)
		{
			P.Ride.Follow(GetWorld(), P.Frame);
			const double Side = (P.Half + P.Growth * P.Far) * (P.bParallel ? 1.0 : P.Wider);
			Box = FBox(FVector(0.0, -Side, -Side), FVector(P.Far, Side, Side));
		}
		else if (P.bActors && !P.bParallel && P.ProjectTag.IsNone())
		{
			const FSides Sides(P.Half * P.Wider, P.Growth * P.Wider, P.Far, P.bParallel);
			for (const TPair<AActor*, FBox>& T : Targets)
			{
				if (!T.Value.Intersect(P.Bounds))
				{
					continue;
				}
				FPolygon Corners;
				FBox Local(ForceInit);
				for (int32 k = 0; k < 8; ++k)
				{
					const FVector Corner(k & 1 ? T.Value.Max.X : T.Value.Min.X, k & 2 ? T.Value.Max.Y : T.Value.Min.Y, k & 4 ? T.Value.Max.Z : T.Value.Min.Z);
					Corners.Add({ P.Frame.InverseTransformPosition(Corner), FVector3d::ZeroVector });
					Local += Corners.Last().Pos;
				}
				if (!Sides.Misses(Corners))
				{
					Box += Local;
				}
			}
		}
		if (P.CullDistance > 0.0 && FVector::DistSquared(Camera, P.Frame.GetLocation()) > FMath::Square(P.CullDistance))
		{
			Box = FBox(ForceInit);
		}
		FBoxDraw* Shown = Boxes.Find(i);
		if (Box.IsValid)
		{
			if (!Shown)
			{
				Shown = &Boxes.Add(i, MakeBox(MakeMaterial(P, EDraw::Box)));
			}
			Shown->Place(P.Frame, Box);
		}
		else if (Shown)
		{
			Shown->Hide();
		}
	}
}

bool UArenaProjectorSubsystem::GetCaster(const AActor& Actor, FCaster& Out)
{
	if (Actor.IsHidden())
	{
		return false;
	}
	Out.Location = Actor.GetActorLocation();
	const auto Add = [&Out](const UMeshComponent* Mesh)
	{
		if (Mesh && Mesh->IsRegistered() && Mesh->IsVisible())
		{
			Out.Meshes.Add(Mesh);
		}
	};
	if (const AArenaCharacter* Character = Cast<AArenaCharacter>(&Actor))
	{
		const USkeletalMeshComponent* Body = Character->GetMesh();
		if (Character->GetCorpse().IsDissolving() || Character->IsInvisible() || !Body || !Body->GetSkeletalMeshAsset() || Character->IsViewedInFirstPerson())
		{
			return false;
		}
		Out.Location = Character->GetPlace();
		Add(Body);
		for (const USceneComponent* Child : Body->GetAttachChildren())
		{
			// the weapon in its hands (bActorShadows), but not a flag
			if (Child && !Cast<AArenaFlag>(Child->GetOwner()))
			{
				Add(Cast<USkinnedMeshComponent>(Child));
			}
		}
		Out.Radius = ArenaRuntimeSkeletal::GetRenderRadius(Body->GetSkeletalMeshAsset()) * Body->GetComponentScale().GetAbsMax();
	}
	else
	{
		FArenaVehicleState State;
		const FArenaVehicleLook* Look = ArenaUE2Looks::VehicleLookOf(Actor, State);
		const UMeshComponent* Body = Look && Look->bShadow ? ArenaUE2Looks::VehicleBodyOf(Actor) : nullptr;
		if (!Body)
		{
			return false;
		}
		Add(Body);
		Out.Location = ArenaUE2Looks::VehicleFrameOf(Actor).GetLocation();
		Out.Light = FVector(1.0, 1.0, 6.0);
		Out.LightDistance = 1200.0;
		Out.Range = Look->ShadowRange;
		// (Level.DetailMode DM_SuperHigh)
		Out.CullDistance = Look->ShadowCullDistance * (UArenaUserSettings::Get()->ShadowDetail > 1 ? 10.0 : 1.0);
		const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Body);
		Out.Radius = Skinned && Skinned->GetSkinnedAsset() ? ArenaRuntimeSkeletal::GetRenderRadius(Skinned->GetSkinnedAsset()) * Body->GetComponentScale().GetAbsMax()
			: Body->Bounds.SphereRadius / ArenaProjectorsLocal::Scale;
	}
	return Out.Meshes.Num() > 0 && Out.Meshes[0]->WasRecentlyRendered(4.f);
}

void UArenaProjectorSubsystem::DrawShadows(const FVector& Camera, const APlayerController* Viewer)
{
	using namespace ArenaProjectorsLocal;
	struct FJob
	{
		const AActor* Actor = nullptr;
		FTransform Frame;
		double Half = 0.0, Growth = 0.0, Range = 0.0, Strength = 1.0;
		TUniquePtr<FArenaSilhouette> Silhouette;
		TArray<uint8> Pixels;
		FBox2D Bounds = FBox2D(ForceInit);
		bool bAny = false;
	};
	TArray<FJob, TInlineAllocator<16>> Jobs;
	if (UArenaUserSettings::Get()->ShadowDetail > 0)
	{
		const FVector Ahead = Viewer && Viewer->PlayerCameraManager ? Viewer->PlayerCameraManager->GetCameraRotation().Vector() : FVector::ZeroVector;
		const auto Visit = [&](const AActor& Actor)
		{
			FCaster Caster;
			// (first what is cheap to tell)
			if (FVector::DistSquared(Camera, Actor.GetActorLocation()) > FMath::Square(15000.0 * Scale) || !GetCaster(Actor, Caster))
			{
				return;
			}
			FJob Job;
			const FVector Place = Caster.Location + FVector(0.0, 0.0, 5.0 * Scale);
			Job.Range = Caster.Range * Scale;
			// weaker and weaker up to CullDistance, in steps
			constexpr double Step = 18.0 / 255.0;
			Job.Strength = 1.0 - FMath::RoundToDouble(FVector::DistSquared(Camera, Caster.Location) / FMath::Square(Caster.CullDistance * Scale) / Step) * Step;
			if (Job.Strength <= 0.0 || ((Place - Camera) | Ahead) < -1.5 * Job.Range)
			{
				return;
			}
			const double Degrees = FMath::FloorToDouble(FMath::RadiansToDegrees(FMath::Atan2(Caster.Radius * 2.0 + 160.0, Caster.LightDistance)));
			Job.Actor = &Actor;
			Job.Frame = FTransform((-Caster.Light).Rotation(), Place);
			Job.Growth = FMath::Tan(FMath::DegreesToRadians(Degrees * 0.5));
			Job.Half = Caster.LightDistance * Scale * Job.Growth;
			FTransform Picture = Job.Frame;
			if (const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Caster.Meshes[0]))
			{
				const AArenaCharacter* Dead = Cast<AArenaCharacter>(&Actor);
				Picture.SetLocation(Dead && Dead->IsDead() ? Dead->GetPlace() : Skinned->GetBoneTransform(0).GetLocation());
			}
			Job.Silhouette = MakeUnique<FArenaSilhouette>(Picture, Caster.LightDistance * Scale, Job.Growth);
			for (const UMeshComponent* Mesh : Caster.Meshes)
			{
				Job.Silhouette->Add(*Mesh);
			}
			if (!Job.Silhouette->IsEmpty())
			{
				Jobs.Add(MoveTemp(Job));
			}
		};
		for (TActorIterator<AArenaCharacter> It(GetWorld()); It; ++It)
		{
			Visit(**It);
		}
		ArenaUE2Looks::ForEachVehicle(GetWorld(), Visit);
	}
	ParallelFor(Jobs.Num(), [&](int32 i) { Jobs[i].bAny = Jobs[i].Silhouette->Draw(Jobs[i].Pixels, Jobs[i].Bounds); });

	// everybody keeps the texture of the frame before
	TBitArray<> Used(false, Shadows.Num());
	TArray<int32, TInlineAllocator<16>> Mine;
	for (const FJob& Job : Jobs)
	{
		const int32 Found = Shadows.IndexOfByPredicate([&](const FShadow& S) { return S.Actor == Job.Actor; });
		Mine.Add(Found);
		if (Found != INDEX_NONE)
		{
			Used[Found] = true;
		}
	}
	for (int32 i = 0; i < Jobs.Num(); ++i)
	{
		FJob& Job = Jobs[i];
		if (!Job.bAny)
		{
			if (Mine[i] != INDEX_NONE)
			{
				Shadows[Mine[i]].Draw.Hide();
			}
			continue;
		}
		if (Mine[i] == INDEX_NONE)
		{
			Mine[i] = Used.Find(false);
			if (Mine[i] == INDEX_NONE)
			{
				UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/UT2004/M_ArenaPawnShadow.M_ArenaPawnShadow"), nullptr, LOAD_NoWarn | LOAD_Quiet);
				UTexture2D* Texture = Parent ? UTexture2D::CreateTransient(FArenaSilhouette::Size, FArenaSilhouette::Size, PF_G8) : nullptr; // (a name would make them one object)
				if (!Texture)
				{
					return;
				}
				Texture->SRGB = false;
				Texture->Filter = TF_Bilinear;
				Texture->AddressX = TA_Clamp;
				Texture->AddressY = TA_Clamp;
				Texture->NeverStream = true;
				Texture->UpdateResource();
				UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(Parent, this);
				Material->SetTextureParameterValue(TEXT("Shape"), Texture);
				Material->SetVectorParameterValue(TEXT("Receivers"), FLinearColor(0.f, 1.f, 1.f, 1.f));
				Mine[i] = Shadows.AddDefaulted();
				Shadows[Mine[i]].Draw = MakeBox(Material);
				Shadows[Mine[i]].Texture = Texture;
				Shadows[Mine[i]].Fade = SetGradient(*Material, 3, DefaultGradient);
				Used.Add(false);
			}
			Used[Mine[i]] = true;
			Shadows[Mine[i]].Actor = Job.Actor;
		}
		const FShadow& S = Shadows[Mine[i]];
		UTexture2D* Texture = S.Texture.Get();
		UMaterialInstanceDynamic* Material = S.Draw.Material.Get();
		if (!Texture || !Material)
		{
			continue;
		}
		TArray<uint8>* Pixels = new TArray<uint8>(MoveTemp(Job.Pixels));
		FUpdateTextureRegion2D* Region = new FUpdateTextureRegion2D(0, 0, 0, 0, FArenaSilhouette::Size, FArenaSilhouette::Size);
		Texture->UpdateTextureRegions(0, 1, Region, FArenaSilhouette::Size, 1, Pixels->GetData(), [Pixels](uint8*, const FUpdateTextureRegion2D* Regions)
		{
			delete Pixels;
			delete Regions;
		});
		Material->SetVectorParameterValue(TEXT("ProjSize"), FLinearColor(float(Job.Half), float(Job.Half), float(Job.Growth), float(Job.Growth)));
		Material->SetVectorParameterValue(TEXT("ProjRange"), FLinearColor(float(Job.Range), 1.f, S.Fade, 1.f));
		Material->SetScalarParameterValue(TEXT("Darkness"), float(Job.Strength));
		const double Far = Job.Range * FMath::Sqrt((1.0 + FMath::Square(Job.Growth)) / (1.0 + 2.0 * FMath::Square(Job.Growth)));
		FBox Box(ForceInit);
		for (const double X : { 0.0, Far })
		{
			const double Half = Job.Half + Job.Growth * X;
			Box += FVector(X, Job.Bounds.Min.X * Half, Job.Bounds.Min.Y * Half);
			Box += FVector(X, Job.Bounds.Max.X * Half, Job.Bounds.Max.Y * Half);
		}
		S.Draw.Place(Job.Frame, Box);
	}
	for (int32 i = 0; i < Shadows.Num(); ++i)
	{
		if (!Used[i])
		{
			Shadows[i].Draw.Hide();
			Shadows[i].Actor = nullptr;
		}
	}
}

void UArenaProjectorSubsystem::Tick(float DeltaTime)
{
	if (!UArenaBakedLightSubsystem::IsActive(this))
	{
		return;
	}
	const APlayerController* Viewer = GetWorld()->GetFirstPlayerController();
	const FVector Camera = Viewer && Viewer->PlayerCameraManager ? Viewer->PlayerCameraManager->GetCameraLocation() : FVector::ZeroVector;
	if (Projectors.Num() > 0)
	{
		DrawMoving(Camera);
	}
	DrawBeams();
	DrawShadows(Camera, Viewer);
	for (const TPair<FString, TWeakObjectPtr<UArenaMarksComponent>>& M : Marks)
	{
		if (UArenaMarksComponent* C = M.Value.Get())
		{
			C->Update(GetWorld()->GetTimeSeconds());
		}
	}
}
