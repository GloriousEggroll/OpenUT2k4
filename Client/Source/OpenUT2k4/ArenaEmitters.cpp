#include "ArenaEmitters.h"
#include "OpenUT2k4.h"
#include "ArenaArtFX.h"
#include "ArenaBakedLight.h"
#include "ArenaDrawOrder.h"
#include "ArenaMaterialProgram.h"
#include "ArenaPlaceView.h"
#include "ArenaRagdoll.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeContentPrivate.h"
#include "ArenaSkybox.h"
#include "ArenaSounds.h"
#include "ArenaViewShake.h"
#include "ArenaWorldZones.h"
#include "Components/AudioComponent.h"
#include "Components/StaticMeshComponent.h"
#include "DynamicMeshBuilder.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "MaterialShared.h"
#include "PrimitiveSceneProxy.h"
#include "PrimitiveViewRelevance.h"
#include "SceneInterface.h"
#include "SceneManagement.h"
#include "SceneView.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "UObject/StrongObjectPtr.h"
#include "PhysicsEngine/PhysicsSettings.h"

/*
 * UT2004's particles, measured in its own client with test effects.
 *
 * Birth      AutomaticInitialSpawning spawns MaxParticles evenly over a mean life, otherwise InitialParticlesPerSecond counts
 *            (none at 0). The first one comes after 1 / rate. RespawnDeadParticles: a dead one starts again at once.
 *            ParticlesPerSecond spawns more after that, each in place of the oldest. RelativeWarmupTime lives have passed when
 *            it starts, in whole steps of 1 / WarmupTicksPerSecond (less than one: none). A step can be longer than a life: what
 *            dies in it starts again as old as if it had right away, but what was born in that same step a whole step older.
 * Place      StartLocationOffset + shape: Box the StartLocationRange, Sphere a random direction x SphereRadiusRange, Polar the
 *            StartLocationPolarRange (azimuth, angle from +Z, radius), All the sum. UseRotationFrom turns that and the velocity,
 *            without it even a rotated actor's particles start along the world's axes. The actor's DrawScale has no effect.
 *            PTRS_Actor turns the ProjectionNormal of flat sprites as well (PTDU_Normal, not PTDU_UpAndNormal and the like).
 *            MeshSpawning adds a vertex of a mesh x MeshScaleRange (with UniformMeshScale its X for all axes): PTMS_Linear one
 *            after the other, PTMS_Random any; VelocityFromMesh adds the normal there x VelocityScaleRange to the velocity.
 *            AddLocationFromOtherEmitter adds the place of a particle of that emitter, AddVelocityFromOtherEmitter its velocity x
 *            AddVelocityMultiplierRange: the nth takes from n mod (so many as that emitter has started so far, at most its
 *            MaxParticles), from one that is gone as it was at its end.
 * Flight     each frame: v += Acceleration x dt, the place += v x dt, v -= VelocityLoss x v x dt, and then MaxAbsVelocity
 *            limits v. The frame it starts in moves it by its age but slows it down for all of dt. RotateVelocityLossRange:
 *            UseRotationFrom turns these three numbers like a vector, so some can get negative, and it gets faster there.
 *            VelocityScale (at its age before the step) only scales the way it moves, not v. What
 *            turns or stretches with its velocity (UseDirectionAs, ScaleSizeXByVelocity) follows the way it really moves. With
 *            GetVelocityDirectionFrom PTVD_AddRadial a negative radial velocity points outwards. The start and the velocity are
 *            turned (UseRotationFrom) before that; in relative coordinates all these directions are reversed.
 * Hits       UseCollision: whatever stops shots (bBlockZeroExtentTraces, UseSimpleLineCollision; no players) and is on the line
 *            from its last place to ExtentMultiplier x Size.X (a mesh: x its bounding box) ahead of the new one, along its
 *            velocity. So nothing beside it stops it. It stays there for the rest of the frame, half a unit (at static meshes a
 *            tenth of that line) before the place, and flies on with DampingFactorRange, per axis of the world, x
 *            (v - Acceleration / 2 dt) mirrored there.
 *            RotationDampingFactorRange x its spin. UseCollisionPlanes: the same at planes of the world, without a size. In
 *            relative coordinates it hits nothing. MaxCollisions: gone with that hit. SpawnFromOtherEmitter: each hit starts
 *            SpawnAmount particles of that emitter there, with SpawnedVelocityScaleRange x the surface's normal added.
 * Size       half the quad: StartSize, x SizeScale only without UseRegularSizeScale, which makes it StartSize / (age + 1).
 *            UseAbsoluteTimeForSizeScale: its times are seconds.
 * Colour     A fade takes colour away, it does not scale it (so what is dimmed anyway is gone long before its life ends):
 *            c = ColorScale x ColorMultiplier - (1 - f) x FadeOutFactor (or FadeInFactor), at least 0; f = the fade, which falls
 *            from 1 at FadeOutStartTime to 0 at the end of the life. While it fades out, FadeIn does not count.
 *            a = alpha of the texture, o = Opacity (above 1 it counts as 1), D = the picture behind:
 *            Regular       texture x c, opaque
 *            AlphaBlend    texture x C x A + D (1 - A), C = c without a fade, A = a x o x (ColorScale's alpha - (1 - f) x Factor.W)
 *            Modulated     2 x D x lerp(grey, texture, o x f), without a fade lerp(white, ...)
 *            Translucent   texture x c x o + D
 *            AlphaModulate texture x c + D (1 - a x o)
 *            Darken        D (1 - texture x c x o)
 *            Brighten      s + D (1 - s), s = texture x c x o
 * Texture    its v = 0 is at the bottom of a sprite, and the frames of a sheet follow each other column by column.
 * Spin       StartSpin turns clockwise, SpinsPerSecond counterclockwise with the probability SpinCCWorCW. A sprite that faces
 *            the viewer turns about the view direction, a flat one about its own normal.
 * Meshes     UseMeshBlendMode: the mesh's materials, lit like any actor. UseParticleColor multiplies them by 2 x c, and what is
 *            opaque blends with its alpha; its back is seen too, unless a FinalBlend with one side is around it. Without
 *            UseMeshBlendMode the mesh's texture is drawn like a sprite's, with its back if RenderTwoSided says so (which has
 *            no effect on the mesh's own materials). Such a mesh writes no depth, opaque or not: its triangles cover each other
 *            in the order of the file, and what is drawn after it is seen over it even where it lies behind. Only with ZWrite
 *            does it. All of them get the lights that reach the middle of the box around the
 *            actor's particles, to which a mesh adds its place +- the longest edge of its own box x the largest of its sizes.
 *            But how strong a lamp is there UE2 calculates in relative coordinates with their numbers as if these were places in
 *            the world: such a mesh gets the sun, and hardly ever a lamp (the fans of ONS-Urban).
 * Switches   Disabled: it stands still, and nothing of it is drawn. Trigger: with ResetOnTrigger a Reset first; then, with
 *            TriggerDisabled (the default), it is off if it was on and the other way round. SpawnOnTriggerRange adds so many
 *            particles, SpawnOnTriggerPPS of them per second. Reset: all particles are gone, it waits for InitialDelayRange and
 *            begins anew, and it is on: only what has never run yet is off again if it was saved so.
 * Copies     Several Emitters of a map can have the same particle emitter (AS-BP2-Jumpship's lamps, ONS-Adara's flares): n of them
 *            move it on n times per frame, so it is n times as fast. What switches one of them switches it for all.
 * Way        The n particles that a moving emitter starts in one frame start at 1/n, 2/n .. n/n of the way it made since the last one.
 * Rest       An emitter of the map stands still when it has not been in view for SecondsBeforeInactive (0: never does), and goes
 *            on from there. In view is it with the box around its particles, all emitters of the actor together, or with its
 *            location while it has none: steam whose source is behind the viewer never starts. Walls do not matter, solid space
 *            does. What appears in the game (bNoDelete is off) always goes on.
 *
 * xEmitter (angles, places and speeds along the world's axes, with mPosRelative along the actor's; it throws its particles the way
 * the actor looks):
 * Birth      mRegenRange particles per second, a new number out of the range all the time, as long as fewer than mMaxParticles
 *            live. With mRegenOnTime and mRegenOffTime it pauses in between, mRegenPause: only after the first time. A particle
 *            waits for mDelayRange before it shows. mStartParticles come at once, and with mRegen twice as many. Set later
 *            on it starts just as many; those for which there is no room do not come at all.
 * Flight     from r x mPosDev at mSpeedRange x (forward + q x mDirDev), r and q any two directions, so it starts on the surface of
 *            an ellipsoid. ST_Explode: at mSpeedRange x r, ST_ExplodeRing: the same with r only in the plane across the actor's X
 *            axis. mOwnerVelocityFactor x the Velocity that its Owner has then comes on top, however the emitter itself is carried.
 *            v += (0.35 x gravity x mMassRange - mAirResistance x v) dt.
 * Sprite     stands on its top left corner turned up, mSizeRange (+ mGrowthRate x age) x DrawScale is half its diagonal; gone at
 *            size 0. mSpinRange: degrees per second, counterclockwise. It shows any frame of its sheet but the last, row by row.
 * Colour     c = one random mix of mColorRange x mLifeColorMap (its bottom at the start), A = alpha of c, a that of the
 *            texture, f = the fade mAttenFunc over the life p, k = mAttenKa: InOut p / k, then (1 - p) / (1 - k); ExpInOut the
 *            same of mAttenKb - (1 - p)^2.
 *            Normal      texture x c x f, opaque
 *            Masked      the same where a x A x f is at least 0.5
 *            Translucent s + D (1 - s), s = texture x c x f
 *            Modulated   2 x D x texture
 *            Alpha       texture x c x a x f + D (1 - a x f)
 *            Additive    texture x c x f x a x A x f + D
 *            Subtractive D (1 - texture x c x f)
 *            The blending of a FinalBlend goes before all of these. mLifeColorMap needs a texture with a palette.
 *            ScaleGlow is a factor of f (not with Alpha), which is at most 1 then for a stream, but not for the colour of a beam.
 *            For all others only what is below 1 counts, whether they fade or not. The colour of a ColorModifier comes on top.
 * Line       a flare with the lower half of the texture, mSpawnVecB.X is half its diagonal, and from it back along the flight two
 *            bands with the upper half, mSpawnVecB.Z x speed long and mSizeRange wide to both sides: one to the left and right of
 *            the picture, one up and down, so they cross.
 * Bolt       (PT_Branch) one bolt from its location to mSpawnVecA, for which it waits with blockOnNet. Of its mStartParticles two in
 *            three are flares, half of them at each end, one on the other: the lower half of the texture, mSpawnVecB.X and .Y are
 *            half the diagonals. The rest are its bends: the line is halved from the start on, then its halves and so on, at
 *            0.4 .. 0.6 of the piece and +-mPosDev off. Each piece shows a tenth of the upper half of the texture (U) on three
 *            crossed strips, mSizeRange to both sides along the actor's axes. There is one more strip, 1 unit long, at every bend but
 *            as many as it has more than flares, the last ones made. Without mSpawnVecB.X all particles are its points. White, and
 *            f = 1 - p whatever mAttenuate says.
 * Stream     a band from the actor's place through its particles, the latest first, each as wide as mSizeRange + mGrowthRate x age to
 *            both sides (without DrawScale). It is two bands, one as the picture is wide and one as it is high. Each piece shows the
 *            upper half of the texture, U from the later end to the earlier one. The colours are those of the particles, only that
 *            the first piece is not faded at its beginning. At the actor's place a flare with the lower half, as with a line, but white.
 * Beam       bands from the actor's place to mSpawnVecA, mSizeRange[0] wide to both sides (without DrawScale), as many as mMaxParticles,
 *            or as mStartParticles without mRegen. They share half a turn, and turn mSpinRange[0] / 65536 times per second. The first one is wide along A x the beam's
 *            direction: A is Y, or Z where the beam's X is less than 0.57, or X where its Y is so, too. That is shorter than 1 where
 *            the beam runs aslant, k, and so all of them are narrower there and swing less. Each mRegenDist shows the
 *            texture once, V from the start on, the last piece as much of it as it is long. mBendStrength b: the joint i is at the
 *            distance i x mRegenDist, in a direction between the beam's and with b / (b + i) the actor's. Its end does not bend.
 *            mWaveAmplitude, W = 2 pi x mWaveFrequency x i, T = 2 pi x mWaveShift / 65536 x time, any r: each joint is off by
 *            sin(W + T + r1) + sin(4.93 W - 4 T + r2) / 2 across the first band, and by sin(1.23 W - T + r3) + sin(4 W + 4 T + r4) / 2
 *            along it, the first three less, and with mWaveLockEnd the last three too. f = (1 - p)^2, the start is black unless
 *            mAttenKa is 0. It takes the first value of every range (mLifeRange ...). There is only one: without mRegen it is gone
 *            after its life, faded or not. If it was born with mRegen it stays, black after its life, and gets older only while
 *            mAttenuate is on. Without mStartParticles there is none.
 *            With mMeshNodes 0 it is one copy of the mesh from each joint on instead, mirrored, as large as the actor and across the
 *            beam x mSizeRange[0] / k: not black at its start, not cut at its end, and it does not turn.
 * Disc       a sprite that stays flat in the plane across N, the way it flies at this moment. If it rests, or with mPosRelative,
 *            N is the actor's X axis. It shows its picture to who looks along N from the front, upright along the world's Z axis,
 *            or along Y where |N.z| > 0.57.
 * Mesh       mMeshNodes 0, turned like the actor, drawn with the skin like any mesh, with c x f as its light. On a bone half of
 *            what the lamps shine on the carrier comes on top (no ambient light, no glow); in all at most 1. mRandOrient turns
 *            it at random: with mPosRelative about the actor's X axis, else any way. A tile of the skin's sheet moves the texture
 *            by its place in the sheet: with mTileAnimation all of them, one after the other, else any but the last.
 * Rest       bSuspendWhenNotVisible (off for what appears in the game): it stands still after half a second. Its box is as large
 *            as its largest particle can get (mSizeRange[1] + mGrowthRate x mLifeRange[1]) around its location and its particles.
 */
namespace ArenaEmittersLocal
{
	TAutoConsoleVariable<float> CVarEmitterDistance(TEXT("arena.EmitterDistance"), 0.f,
		TEXT("UE2 emitters farther than this from the viewer (cm) pause and are not drawn (0 = no limit but their own CullDistance, like UT2004)."));
	TAutoConsoleVariable<int32> CVarEmitters(TEXT("arena.Emitters"), 1, TEXT("Draw UE2 map emitters (0 = off)."));

	using FParams = FArenaParticleParams;
	constexpr float S = ArenaUE2World::Scale;
	/** Longest step of the simulation. */
	constexpr float MaxStep = 1.f / 30.f;
	/** Seconds of flight that are tested for obstacles at once. */
	constexpr float HitTestTime = 0.1f;

	FVector RandIn(FRandomStream& R, const FVector& Mn, const FVector& Mx)
	{
		return FVector(R.FRandRange(Mn.X, Mx.X), R.FRandRange(Mn.Y, Mx.Y), R.FRandRange(Mn.Z, Mx.Z));
	}

	float RandRange(FRandomStream& R, const FVector2D& Rg)
	{
		return R.FRandRange(float(Rg.X), float(Rg.Y));
	}

	/** V turned about a unit axis: V cos + (Axis x V) sin. (V perpendicular to the axis.) */
	template <typename V>
	V Turned(const V& A, const V& Axis, float Angle)
	{
		return A * FMath::Cos(Angle) + V::CrossProduct(Axis, A) * FMath::Sin(Angle);
	}

	/** bMesh: for a mesh, which shows no back faces. */
	UMaterialInterface* ParticleParent(FParams::EStyle Style, bool bMesh)
	{
		// strong: once a map's emitters are gone nothing else references the parents, and a garbage-collected parent
		// left every later map's particles on the texture's opaque surface material (black squares)
		static TStrongObjectPtr<UMaterialInterface> Cache[8];
		static bool bTried[8] = {};
		const int32 Kind = Style == FParams::EStyle::Translucent || Style == FParams::EStyle::Brighten || Style == FParams::EStyle::Additive ? 0 : Style == FParams::EStyle::Modulated ? 2 : Style == FParams::EStyle::Darken ? 3 : 1;
		const int32 I = Kind + (bMesh ? 4 : 0);
		if (!bTried[I])
		{
			bTried[I] = true;
			const TCHAR* const Kinds[4] = { TEXT("Add"), TEXT("Alpha"), TEXT("Mod"), TEXT("Darken") };
			const FString Name = FString(TEXT("M_ArenaParticle")) + Kinds[Kind] + (bMesh ? TEXT("_1S") : TEXT(""));
			Cache[I].Reset(LoadObject<UMaterialInterface>(nullptr, *FString::Printf(TEXT("/Game/Materials/%s.%s"), *Name, *Name), nullptr, LOAD_NoWarn | LOAD_Quiet));
		}
		return Cache[I].Get();
	}

	/** How an actor with that Style and skin blends; bFadeAlphaOnly: see FXEmitter. */
	FParams::EStyle OldStyleOf(int32 RenderStyle, const FString& Skin, bool& bFadeAlphaOnly, bool bOnlySkin = false)
	{
		using EStyle = FParams::EStyle;
		// EFrameBufferBlending: Overwrite, Modulate, AlphaBlend, AlphaModulate_MightNotFogCorrectly, Translucent, Darken, Brighten, Invisible
		static const EStyle Blendings[7] = { EStyle::Regular, EStyle::Modulated, EStyle::AlphaBlend, EStyle::AlphaModulate, EStyle::Brighten, EStyle::Darken, EStyle::Additive };
		bFadeAlphaOnly = false;
		if (const int32 Blending = ArenaRuntimeContent::GetFrameBufferBlending(Skin); Blending >= 0 && Blending < 7)
		{
			return Blendings[Blending];
		}
		if (bOnlySkin)
		{
			return EStyle::Regular;
		}
		// ERenderStyle: None, Normal, Masked, Translucent, Modulated, Alpha, Additive, Subtractive, Particle, AlphaZ
		static const EStyle Styles[10] = { EStyle::Regular, EStyle::Regular, EStyle::Masked, EStyle::Brighten, EStyle::Modulated, EStyle::AlphaBlend, EStyle::Additive, EStyle::Darken, EStyle::Regular, EStyle::AlphaBlend };
		RenderStyle = FMath::Clamp(RenderStyle, 0, 9);
		bFadeAlphaOnly = RenderStyle == 5;
		return Styles[RenderStyle];
	}

	/** Null: there is no such mesh. */
	TSharedPtr<const FArenaParticleMesh> LoadParticleMesh(const FString& Path)
	{
		static TMap<FString, TSharedPtr<const FArenaParticleMesh>> Cache;
		TSharedPtr<const FArenaParticleMesh>& Found = Cache.FindOrAdd(Path.ToLower());
		if (!Found)
		{
			TSharedPtr<FArenaParticleMesh> Mesh = MakeShared<FArenaParticleMesh>();
			float Round = 0.f;
			for (const ArenaRuntimeContent::FMeshSection& Section : ArenaRuntimeContent::ReadStaticMesh(Path))
			{
				const int32 First = Mesh->Positions.Num();
				Mesh->Positions.Append(Section.Positions);
				Mesh->UVs.Append(Section.UV0);
				Mesh->UVs.SetNumZeroed(Mesh->Positions.Num());
				for (int32 i = 0; i + 2 < Section.Indices.Num(); i += 3)
				{
					const uint32 A = Section.Indices[i], B = Section.Indices[i + 1], C = Section.Indices[i + 2];
					Mesh->Indices.Append({ First + int32(A), First + int32(B), First + int32(C) });
					Round += FVector3f::CrossProduct(Section.Positions[B] - Section.Positions[A], Section.Positions[C] - Section.Positions[A]) | Section.Normals[A];
				}
			}
			Mesh->Front = Round < 0.f ? -1.f : 1.f;
			Found = Mesh;
		}
		return Found->Indices.Num() > 0 ? Found : nullptr;
	}

	UMaterialInstanceDynamic* CreateParticleMaterial(const FParams& P, UTexture* Texture, UObject* Outer)
	{
		UMaterialInterface* Parent = Texture ? ParticleParent(P.Style, P.Kind == FParams::EKind::Mesh && !P.bRenderTwoSided) : nullptr;
		UMaterialInstanceDynamic* MID = Parent ? UMaterialInstanceDynamic::Create(Parent, Outer) : nullptr;
		if (MID)
		{
			ArenaRuntimeContent::SetMaterialTexture(*MID, TEXT("Base"), Texture);
			MID->SetScalarParameterValue(TEXT("Screen"), P.Style == FParams::EStyle::Brighten ? 1.f : 0.f);
			MID->SetScalarParameterValue(TEXT("ByAlpha"), P.Style == FParams::EStyle::Additive ? 1.f : 0.f);
			MID->SetScalarParameterValue(TEXT("Cut"), P.Style == FParams::EStyle::Masked ? 1.f : 0.f);
			MID->SetScalarParameterValue(TEXT("Solid"), P.Style == FParams::EStyle::Regular ? 1.f : 0.f);
			MID->SetScalarParameterValue(TEXT("Premultiplied"), P.Style == FParams::EStyle::AlphaModulate ? 1.f : 0.f);
			MID->SetScalarParameterValue(TEXT("Frames"), P.bBlendBetweenSubdivisions && P.Kind != FParams::EKind::Mesh ? 1.f : 0.f);
		}
		return MID;
	}

	/** The particle texture: a texture, or the Base texture of a UE2 material (Shader, FinalBlend ...). */
	UTexture* LoadParticleTexture(const FString& Path)
	{
		if (Path.IsEmpty())
		{
			return nullptr;
		}
		if (UTexture2D* T = ArenaRuntimeContent::LoadTextureByObjectPath(Path, true))
		{
			return T;
		}
		if (UMaterialInterface* M = ArenaRuntimeContent::LoadMaterialByObjectPath(Path))
		{
			UTexture* T = nullptr;
			if (M->GetTextureParameterValue(FMaterialParameterInfo(TEXT("Base")), T) && T)
			{
				return T;
			}
		}
		return nullptr;
	}

	/**
	 * Whether every edge of a mesh has a triangle on both sides, so that nobody ever sees a back face. UE2's particles write
	 * depth also where they blend, so one layer of a closed mesh shows, two-sided or not. UE5 would blend its back over its front.
	 */
	bool IsClosed(const UStaticMesh& Mesh)
	{
		const FStaticMeshRenderData* Data = Mesh.GetRenderData();
		if (!Data || Data->LODResources.Num() == 0)
		{
			return false;
		}
		const FStaticMeshLODResources& LOD = Data->LODResources[0];
		const FPositionVertexBuffer& Positions = LOD.VertexBuffers.PositionVertexBuffer;
		const FIndexArrayView Indices = LOD.IndexBuffer.GetArrayView();
		TMap<FIntVector, int32> Points;
		TMap<TPair<int32, int32>, int32> Edges;
		for (int32 i = 0; i + 2 < Indices.Num(); i += 3)
		{
			int32 Corner[3];
			for (int32 k = 0; k < 3; ++k)
			{
				const FVector3f P = Positions.VertexPosition(Indices[i + k]) * 16.f;
				Corner[k] = Points.FindOrAdd(FIntVector(FMath::RoundToInt(P.X), FMath::RoundToInt(P.Y), FMath::RoundToInt(P.Z)), Points.Num());
			}
			for (int32 k = 0; k < 3; ++k)
			{
				const int32 A = Corner[k], B = Corner[(k + 1) % 3];
				if (A != B)
				{
					Edges.FindOrAdd({ FMath::Min(A, B), FMath::Max(A, B) }) += A < B ? 1 : -1;
				}
			}
		}
		for (const TPair<TPair<int32, int32>, int32>& Edge : Edges)
		{
			if (Edge.Value != 0)
			{
				return false;
			}
		}
		return Edges.Num() > 0;
	}

	/** Reads the points of a curve property: [{"RelativeTime": .., Value: ..}, ..]. */
	template <typename T, typename F>
	void ReadCurve(const FArenaUE2Props& P, const TCHAR* Name, TArenaParticleCurve<T>& Out, F&& Value)
	{
		Out.Repeats = float(P.Num(FString(Name) + TEXT("Repeats"), 0.0));
		for (const TSharedPtr<FJsonValue>& V : P.Array(Name))
		{
			FArenaUE2Props Point;
			Point.Obj = V->AsObject();
			if (Point.Obj.IsValid())
			{
				Out.Points.Emplace(float(Point.Num(TEXT("RelativeTime"), 0.0)), Value(Point));
			}
		}
	}

	FVector4f ReadFactor(const FArenaUE2Props& P, const TCHAR* Name)
	{
		FArenaUE2Props F;
		F.Obj = P.Object(Name);
		return F.Obj.IsValid() ? FVector4f(float(F.Num(TEXT("X"))), float(F.Num(TEXT("Y"))), float(F.Num(TEXT("Z"))), float(F.Num(TEXT("W")))) : FVector4f(1.f, 1.f, 1.f, 1.f);
	}

	template <typename E>
	E ReadEnum(const FArenaUE2Props& P, const TCHAR* Name, E Default, E Last)
	{
		const int32 V = int32(P.Num(Name, double(Default)));
		return V >= 0 && V <= int32(Last) ? E(V) : Default;
	}

	/** How much of an xEmitter's particle shows at a time of its life (0..1). */
	float FadeOf(const FParams::FXEmitter& X, float Time)
	{
		using EFade = FParams::FXEmitter::EFade;
		const auto InOut = [&X](float T)
		{
			return T < 0.f ? 0.f : T < X.FadeA ? T / X.FadeA : (1.f - T) / FMath::Max(1.f - X.FadeA, 1e-3f);
		};
		float Fade = 1.f;
		switch (X.Fade)
		{
		case EFade::InOut:
			Fade = InOut(Time);
			break;
		case EFade::ExpInOut:
			Fade = InOut(X.FadeB - FMath::Square(1.f - Time));
			break;
		case EFade::SmoothStep:
			Fade = Time < X.FadeA ? Time / X.FadeA : Time > X.FadeB ? (1.f - Time) / FMath::Max(1.f - X.FadeB, 1e-3f) : 1.f;
			break;
		case EFade::Pulse:
			Fade = 1.f - FMath::Cos(UE_HALF_PI * (1.f - FMath::Abs(2.f * Time - 1.f)));
			break;
		case EFade::Random:
			Fade = FMath::FRand();
			break;
		case EFade::Ray:
			Fade = FMath::Square(1.f - Time);
			break;
		default:
			break;
		}
		return FMath::Clamp(Fade, 0.f, 1.f);
	}

	/** bFull: whatever its age is, it is not faded. */
	FLinearColor OldToneOf(const FParams& P, const FArenaParticle& Pt, bool bFull = false)
	{
		const FParams::FXEmitter& X = *P.Old;
		const float Time = FMath::Clamp(Pt.Age / Pt.Life, 0.f, 1.f);
		FLinearColor C = (P.Kind == FParams::EKind::Ray ? X.ColorA : Pt.ColorMultiplier) * X.SkinColor; // (script changes a beam's while it shows)
		if (X.LifeColors.Num() > 0)
		{
			C *= X.LifeColors[FMath::Clamp(int32((1.f - Time) * X.LifeColors.Num()), 0, X.LifeColors.Num() - 1)];
		}
		float Fade = bFull ? 1.f : FadeOf(X, Time);
		if (X.bTileAnimation && P.Kind != FParams::EKind::Mesh)
		{
			Fade *= 1.f - FMath::Frac(Time * P.SubdivisionEnd);
		}
		if (!bFull && !X.bFadeAlphaOnly)
		{
			Fade = P.Kind == FParams::EKind::Ray ? Fade * X.Glow : P.Kind == FParams::EKind::Stream ? FMath::Min(Fade * X.Glow, 1.f) : Fade * FMath::Min(X.Glow, 1.f);
		}
		const float Strength = X.bFadeAlphaOnly ? 1.f : Fade;
		switch (P.Style)
		{
		case FParams::EStyle::Modulated:
			return FLinearColor::White;
		case FParams::EStyle::AlphaBlend:
		case FParams::EStyle::AlphaModulate:
		case FParams::EStyle::Additive:
		case FParams::EStyle::Masked:
			return FLinearColor(C.R * Strength, C.G * Strength, C.B * Strength, X.bFadeAlphaOnly ? Fade : C.A * FMath::Min(Fade, 1.f));
		default:
			return FLinearColor(C.R * Strength, C.G * Strength, C.B * Strength, 1.f);
		}
	}

	/** Colour and alpha of a particle for the particle materials, 1 = 255. */
	FLinearColor ToneOf(const FParams& P, const FArenaParticle& Pt)
	{
		if (P.Old)
		{
			return OldToneOf(P, Pt);
		}
		FLinearColor C = P.bUseColorScale && P.ColorScale.IsSet() ? P.ColorScale.At(Pt.Age / Pt.Life, FLinearColor::White) : FLinearColor::White;
		float Fade = 1.f;
		const FVector4f* Factor = nullptr;
		if (P.bFadeOut && Pt.Age > P.FadeOutStartTime)
		{
			Fade = 1.f - (Pt.Age - P.FadeOutStartTime) / FMath::Max(Pt.Life - P.FadeOutStartTime, 1e-3f);
			Factor = &P.FadeOutFactor;
		}
		else if (P.bFadeIn && Pt.Age < P.FadeInEndTime)
		{
			Fade = Pt.Age / P.FadeInEndTime;
			Factor = &P.FadeInFactor;
		}
		Fade = FMath::Clamp(Fade, 0.f, 1.f);
		const auto Faded = [Factor, Fade](float Value, int32 i) { return Factor ? FMath::Max(Value - (1.f - Fade) * (*Factor)[i], 0.f) : Value; };
		C *= Pt.ColorMultiplier;
		const float Strength = P.Style == FParams::EStyle::Regular || P.Style == FParams::EStyle::AlphaModulate ? 1.f : P.Opacity;
		switch (P.Style)
		{
		case FParams::EStyle::AlphaBlend:
			C.A = Faded(C.A, 3) * P.Opacity;
			break;
		case FParams::EStyle::Modulated:
			C = P.bFadeOut || P.bFadeIn ? FLinearColor(0.5f, 0.5f, 0.5f) : FLinearColor::White;
			C.A = P.Opacity * Fade;
			break;
		default:
			C.R = Faded(C.R, 0) * Strength;
			C.G = Faded(C.G, 1) * Strength;
			C.B = Faded(C.B, 2) * Strength;
			C.A = P.Style == FParams::EStyle::AlphaModulate ? P.Opacity : 1.f;
			break;
		}
		return FLinearColor(FMath::Clamp(C.R, 0.f, 1.f), FMath::Clamp(C.G, 0.f, 1.f), FMath::Clamp(C.B, 0.f, 1.f), FMath::Clamp(C.A, 0.f, 1.f));
	}

	bool IsInvisible(const FParams& P, const FLinearColor& Tone)
	{
		constexpr float Tiny = 0.5f / 255.f;
		switch (P.Style)
		{
		case FParams::EStyle::Regular:
		case FParams::EStyle::AlphaModulate:
			return false;
		case FParams::EStyle::Masked:
			return Tone.A < 0.5f;
		case FParams::EStyle::AlphaBlend:
		case FParams::EStyle::Modulated:
			return Tone.A < Tiny && (P.Style == FParams::EStyle::AlphaBlend || Tone.R < 0.75f);
		default:
			return FMath::Max3(Tone.R, Tone.G, Tone.B) * Tone.A < Tiny;
		}
	}

	FColor ToBytes(const FLinearColor& C)
	{
		const auto Byte = [](float V) { return uint8(FMath::RoundToInt(V * 255.f)); };
		return FColor(Byte(C.R), Byte(C.G), Byte(C.B), Byte(C.A));
	}

	/** Its size in UE2 units. */
	FVector SizeOf(const FParams& P, const FArenaParticle& Pt)
	{
		FVector Size = Pt.StartSize;
		if (P.Old)
		{
			Size += FVector(P.Old->Growth * FMath::Max(Pt.Age, 0.f));
		}
		if (P.bUseSizeScale)
		{
			Size *= P.bUseRegularSizeScale ? 1.f / (Pt.Age + 1.f) : P.SizeScale.IsSet() ? P.SizeScale.At(P.bSizeScaleInSeconds ? Pt.Age : Pt.Age / Pt.Life, 1.f) : 1.f;
		}
		if (P.bScaleXByVelocity || P.bScaleYByVelocity)
		{
			const double Speed = Pt.Way.Size() / S;
			Size.X *= P.bScaleXByVelocity ? Speed * P.SizeByVelocity.X : 1.0;
			Size.Y *= P.bScaleYByVelocity ? Speed * P.SizeByVelocity.Y : 1.0;
		}
		return Size;
	}

	/** First frame of its sheet and their number. */
	void FramesOf(const FParams& P, int32& First, int32& Num)
	{
		const int32 All = P.TextureUSubdivisions * P.TextureVSubdivisions;
		First = FMath::Clamp(P.SubdivisionStart, 0, All - 1);
		Num = FMath::Max(1, (P.SubdivisionEnd > 0 ? FMath::Min(P.SubdivisionEnd, All) : All) - First);
	}

	/** Texture coordinates of a frame at the lower left and the upper right corner of a sprite. */
	FVector4f FrameUV(const FParams& P, int32 Frame)
	{
		const float Du = 1.f / P.TextureUSubdivisions, Dv = 1.f / P.TextureVSubdivisions;
		if (P.Old)
		{
			const int32 Col = Frame % P.TextureUSubdivisions, Row = Frame / P.TextureUSubdivisions;
			return FVector4f(Col * Du, (Row + 1) * Dv, (Col + 1) * Du, Row * Dv);
		}
		const int32 Col = Frame / P.TextureVSubdivisions, Row = Frame % P.TextureVSubdivisions;
		return FVector4f(Col * Du, Row * Dv, (Col + 1) * Du, (Row + 1) * Dv);
	}

	/** The axis of the world beside which UE2 builds the breadth of what has only one direction. */
	const FVector& AxisBeside(const FVector& Way)
	{
		return FMath::Abs(Way.X) > 0.57 ? FVector::YAxisVector : FMath::Abs(Way.Y) > 0.57 ? FVector::ZAxisVector : FVector::XAxisVector;
	}

	/** The directions of a flat sprite's texture (UseDirectionAs PTDU_Normal, with N = the direction of flight PTDU_Forward). */
	void FlatAxes(const FVector& N, FVector& U, FVector& V)
	{
		const FVector& Ref = AxisBeside(N);
		U = -(Ref - N * (N | Ref)).GetSafeNormal();
		V = FVector::CrossProduct(Ref, N);
	}
}

// ---------------------------------------------------------------------------------------------
// FArenaParticleParams
// ---------------------------------------------------------------------------------------------

void FArenaParticleParams::Load(const FString& UE2Class, const TArray<FString>& Chain, const FArenaUE2Props& P)
{
	using namespace ArenaEmittersLocal;
	auto In = [&Chain, &UE2Class](const TCHAR* C)
	{
		return UE2Class.Equals(C, ESearchCase::IgnoreCase) || Chain.ContainsByPredicate([C](const FString& X) { return X.Equals(C, ESearchCase::IgnoreCase); });
	};
	Kind = In(TEXT("SparkEmitter")) ? EKind::Spark : In(TEXT("BeamEmitter")) ? EKind::Beam : In(TEXT("MeshEmitter")) ? EKind::Mesh : In(TEXT("TrailEmitter")) ? EKind::Trail : EKind::Sprite;
	Style = ReadEnum(P, TEXT("DrawStyle"), EStyle::Translucent, EStyle::Brighten);
	Axes = ReadEnum(P, TEXT("UseDirectionAs"), EAxes::None, EAxes::Scale);
	Shape = ReadEnum(P, TEXT("StartLocationShape"), EShape::Box, EShape::All);
	Space = ReadEnum(P, TEXT("CoordinateSystem"), ESpace::Independent, ESpace::Absolute);
	Turn = ReadEnum(P, TEXT("UseRotationFrom"), ETurn::None, ETurn::Normal);
	Aim = ReadEnum(P, TEXT("GetVelocityDirectionFrom"), EAim::None, EAim::Radial);
	bFollowsBones = int32(P.Num(TEXT("UseSkeletalLocationAs"), 0)) == 2 || P.Str(TEXT("UseSkeletalLocationAs")) == TEXT("PTSU_Location");
	bOnBones = bFollowsBones || int32(P.Num(TEXT("UseSkeletalLocationAs"), 0)) == 1 || P.Str(TEXT("UseSkeletalLocationAs")) == TEXT("PTSU_SpawnOffset");
	BoneScale = P.Vec(TEXT("SkeletalScale"), FVector::OneVector);
	BoneRange = P.Range(TEXT("RelativeBoneIndexRange"), FVector2D(0.f, 1.f));
	TexturePath = P.Str(TEXT("Texture"));
	if (TexturePath.StartsWith(TEXT("Engine.S_")))
	{
		TexturePath.Reset(); // editor icon default
	}
	MeshPath = P.Str(TEXT("StaticMesh"));

	MaxParticles = FMath::Clamp(int32(P.Num(TEXT("MaxParticles"), 10)), 0, 1000);
	bRespawnDeadParticles = P.Bool(TEXT("RespawnDeadParticles"), true);
	bAutomaticInitialSpawning = P.Bool(TEXT("AutomaticInitialSpawning"), true);
	InitialParticlesPerSecond = float(P.Num(TEXT("InitialParticlesPerSecond"), 0.0));
	ParticlesPerSecond = float(P.Num(TEXT("ParticlesPerSecond"), 0.0));
	WarmupTime = float(P.Num(TEXT("RelativeWarmupTime"), 0.0));
	WarmupTicksPerSecond = float(P.Num(TEXT("WarmupTicksPerSecond"), 0.0));
	bAutoDestroy = P.Bool(TEXT("AutoDestroy"));
	bAutoReset = P.Bool(TEXT("AutoReset"));
	AutoResetTimeRange = P.Range(TEXT("AutoResetTimeRange"));
	bTriggerDisabled = P.Bool(TEXT("TriggerDisabled"), true);
	TriggerSpawnRange = P.Range(TEXT("SpawnOnTriggerRange"));
	TriggerSpawnRate = float(P.Num(TEXT("SpawnOnTriggerPPS"), 0.0));
	bResetOnTrigger = P.Bool(TEXT("ResetOnTrigger"));
	bDisabled = P.Bool(TEXT("Disabled"));
	LifetimeRange = P.Range(TEXT("LifetimeRange"), FVector2D(4.f, 4.f));
	InitialDelayRange = P.Range(TEXT("InitialDelayRange"));
	SecondsBeforeInactive = float(P.Num(TEXT("SecondsBeforeInactive"), 1.0));

	StartLocationOffset = P.Vec(TEXT("StartLocationOffset")) * S;
	P.RangeVector(TEXT("StartLocationRange"), StartLocationMin, StartLocationMax);
	StartLocationMin *= S;
	StartLocationMax *= S;
	SphereRadiusRange = P.Range(TEXT("SphereRadiusRange")) * S;
	P.RangeVector(TEXT("StartLocationPolarRange"), PolarMin, PolarMax);
	const FVector ToPolar(2.0 * PI / 65536.0, 2.0 * PI / 65536.0, S);
	PolarMin *= ToPolar;
	PolarMax *= ToPolar;
	RotationOffset = P.Rot(TEXT("RotationOffset")).Quaternion();
	RotationNormal = P.Vec(TEXT("RotationNormal"), FVector::ForwardVector);
	LocationFrom = int32(P.Num(TEXT("AddLocationFromOtherEmitter"), -1));
	VelocityFrom = int32(P.Num(TEXT("AddVelocityFromOtherEmitter"), -1));
	P.RangeVector(TEXT("AddVelocityMultiplierRange"), VelocityFromMin, VelocityFromMax, FVector::OneVector);
	MeshSpawning = ReadEnum(P, TEXT("MeshSpawning"), EMeshSpawning::None, EMeshSpawning::Random);
	SpawnMeshPath = P.Str(TEXT("MeshSpawningStaticMesh"));
	P.RangeVector(TEXT("MeshScaleRange"), SpawnMeshScaleMin, SpawnMeshScaleMax, FVector::OneVector);
	bUniformSpawnMeshScale = P.Bool(TEXT("UniformMeshScale"), true);
	bVelocityFromMesh = P.Bool(TEXT("VelocityFromMesh"));
	P.RangeVector(TEXT("VelocityScaleRange"), MeshVelocityMin, MeshVelocityMax, FVector::OneVector);
	bUniformMeshVelocity = P.Bool(TEXT("UniformVelocityScale"), true);

	P.RangeVector(TEXT("StartVelocityRange"), StartVelocityMin, StartVelocityMax);
	StartVelocityMin *= S;
	StartVelocityMax *= S;
	StartVelocityRadialRange = P.Range(TEXT("StartVelocityRadialRange")) * S;
	Acceleration = P.Vec(TEXT("Acceleration")) * S;
	P.RangeVector(TEXT("VelocityLossRange"), VelocityLossMin, VelocityLossMax);
	bTurnVelocityLoss = P.Bool(TEXT("RotateVelocityLossRange"));
	MaxAbsVelocity = P.Vec(TEXT("MaxAbsVelocity")) * S;
	if (P.Bool(TEXT("UseVelocityScale")))
	{
		ReadCurve(P, TEXT("VelocityScale"), VelocityScale, [](const FArenaUE2Props& X) { return X.Vec(TEXT("RelativeVelocity")); });
	}
	bUseRevolution = P.Bool(TEXT("UseRevolution"));
	if (bUseRevolution)
	{
		P.RangeVector(TEXT("RevolutionCenterOffsetRange"), RevolutionCenterMin, RevolutionCenterMax);
		RevolutionCenterMin *= S;
		RevolutionCenterMax *= S;
		P.RangeVector(TEXT("RevolutionsPerSecondRange"), RevolutionsMin, RevolutionsMax);
		if (P.Bool(TEXT("UseRevolutionScale")))
		{
			ReadCurve(P, TEXT("RevolutionScale"), RevolutionScale, [](const FArenaUE2Props& X) { return X.Vec(TEXT("RelativeRevolution")); });
		}
	}

	P.RangeVector(TEXT("StartSizeRange"), StartSizeMin, StartSizeMax, FVector(Kind == EKind::Mesh ? 1.f : 100.f));
	bUniformSize = P.Bool(TEXT("UniformSize"));
	bUseSizeScale = P.Bool(TEXT("UseSizeScale"));
	bUseRegularSizeScale = P.Bool(TEXT("UseRegularSizeScale"), true);
	bSizeScaleInSeconds = P.Bool(TEXT("UseAbsoluteTimeForSizeScale"));
	ReadCurve(P, TEXT("SizeScale"), SizeScale, [](const FArenaUE2Props& X) { return float(X.Num(TEXT("RelativeSize"), 0.0)); });
	bScaleXByVelocity = P.Bool(TEXT("ScaleSizeXByVelocity"));
	bScaleYByVelocity = P.Bool(TEXT("ScaleSizeYByVelocity"));
	SizeByVelocity = P.Vec(TEXT("ScaleSizeByVelocityMultiplier"), FVector::OneVector);
	ProjectionNormal = P.Vec(TEXT("ProjectionNormal"), FVector::UpVector).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
	bSpinParticles = P.Bool(TEXT("SpinParticles"));
	P.RangeVector(TEXT("StartSpinRange"), StartSpinMin, StartSpinMax);
	P.RangeVector(TEXT("SpinsPerSecondRange"), SpinsPerSecondMin, SpinsPerSecondMax);
	SpinCCWorCW = P.Vec(TEXT("SpinCCWorCW"), FVector(0.5f));

	bUseColorScale = P.Bool(TEXT("UseColorScale"));
	ReadCurve(P, TEXT("ColorScale"), ColorScale, [](const FArenaUE2Props& X)
	{
		const FColor C = X.Color(TEXT("Color"), FColor(0, 0, 0, 0));
		return FLinearColor(C.R / 255.f, C.G / 255.f, C.B / 255.f, C.A / 255.f);
	});
	P.RangeVector(TEXT("ColorMultiplierRange"), ColorMultiplierMin, ColorMultiplierMax, FVector::OneVector);
	Opacity = FMath::Clamp(float(P.Num(TEXT("Opacity"), 1.0)), 0.f, 1.f);
	bFadeOut = P.Bool(TEXT("FadeOut"));
	bFadeIn = P.Bool(TEXT("FadeIn"));
	FadeOutStartTime = float(P.Num(TEXT("FadeOutStartTime"), 0.0));
	FadeInEndTime = float(P.Num(TEXT("FadeInEndTime"), 0.0));
	FadeOutFactor = ReadFactor(P, TEXT("FadeOutFactor"));
	FadeInFactor = ReadFactor(P, TEXT("FadeInFactor"));

	TextureUSubdivisions = FMath::Max(1, int32(P.Num(TEXT("TextureUSubdivisions"), 1)));
	TextureVSubdivisions = FMath::Max(1, int32(P.Num(TEXT("TextureVSubdivisions"), 1)));
	bBlendBetweenSubdivisions = P.Bool(TEXT("BlendBetweenSubdivisions"));
	bUseRandomSubdivision = P.Bool(TEXT("UseRandomSubdivision"));
	bUseSubdivisionScale = P.Bool(TEXT("UseSubdivisionScale"));
	for (const TSharedPtr<FJsonValue>& V : P.Array(TEXT("SubdivisionScale")))
	{
		SubdivisionScale.Add(float(V->AsNumber()));
	}
	SubdivisionStart = int32(P.Num(TEXT("SubdivisionStart"), 0));
	SubdivisionEnd = int32(P.Num(TEXT("SubdivisionEnd"), 0));

	bCollides = P.Bool(TEXT("UseCollision")) && Space != ESpace::Relative && Kind != EKind::Beam;
	P.RangeVector(TEXT("DampingFactorRange"), DampingMin, DampingMax, FVector::OneVector);
	Extent = P.Vec(TEXT("ExtentMultiplier"), FVector::OneVector);
	bDampSpin = P.Bool(TEXT("DampRotation"));
	P.RangeVector(TEXT("RotationDampingFactorRange"), SpinDampingMin, SpinDampingMax);
	if (P.Bool(TEXT("UseCollisionPlanes")) && Space != ESpace::Relative)
	{
		for (const TSharedPtr<FJsonValue>& V : P.Array(TEXT("CollisionPlanes")))
		{
			FArenaUE2Props X;
			X.Obj = V->AsObject();
			if (X.Obj.IsValid())
			{
				CollisionPlanes.Emplace(X.Num(TEXT("X"), 0.0), X.Num(TEXT("Y"), 0.0), X.Num(TEXT("Z"), 0.0), X.Num(TEXT("W"), 0.0) * S);
			}
		}
	}
	if (P.Bool(TEXT("UseMaxCollisions")))
	{
		MaxHits = P.Range(TEXT("MaxCollisions"));
	}
	HitStarts = int32(P.Num(TEXT("SpawnFromOtherEmitter"), -1));
	NumHitStarts = int32(P.Num(TEXT("SpawnAmount"), 0.0));
	if (P.Bool(TEXT("UseSpawnedVelocityScale")))
	{
		P.RangeVector(TEXT("SpawnedVelocityScaleRange"), HitVelocityMin, HitVelocityMax);
		HitVelocityMin *= S;
		HitVelocityMax *= S;
	}

	TimeBetweenSegmentsRange = P.Range(TEXT("TimeBetweenSegmentsRange"), FVector2D(0.1f, 0.1f));
	if (Kind == EKind::Beam)
	{
		BeamEnd = ReadEnum(P, TEXT("DetermineEndPointBy"), EBeamEnd::Velocity, EBeamEnd::DynamicDistance);
		BeamDistanceRange = P.Range(TEXT("BeamDistanceRange")) * S;
		for (const TSharedPtr<FJsonValue>& V : P.Array(TEXT("BeamEndPoints")))
		{
			FArenaUE2Props X;
			X.Obj = V->AsObject();
			if (X.Obj.IsValid())
			{
				FEndPoint& End = BeamEndPoints.AddDefaulted_GetRef();
				End.Actor = X.Name(TEXT("ActorTag"));
				X.RangeVector(TEXT("Offset"), End.Min, End.Max);
				End.Min *= S;
				End.Max *= S;
				End.Weight = float(X.Num(TEXT("Weight"), 0.0));
			}
		}
		const auto Noise = [&P](const TCHAR* Points, const TCHAR* Range, int32& OutPoints, FVector& Min, FVector& Max)
		{
			OutPoints = FMath::Clamp(int32(P.Num(Points, OutPoints)), 0, 64);
			P.RangeVector(Range, Min, Max);
			Min *= S;
			Max *= S;
		};
		Noise(TEXT("LowFrequencyPoints"), TEXT("LowFrequencyNoiseRange"), LowFrequencyPoints, LowNoiseMin, LowNoiseMax);
		Noise(TEXT("HighFrequencyPoints"), TEXT("HighFrequencyNoiseRange"), HighFrequencyPoints, HighNoiseMin, HighNoiseMax);
		BeamTextureUScale = float(P.Num(TEXT("BeamTextureUScale"), 1.0));
		BeamTextureVScale = float(P.Num(TEXT("BeamTextureVScale"), 1.0));
		RotatingSheets = FMath::Clamp(int32(P.Num(TEXT("RotatingSheets"), 0)), 0, 8);
	}
	else if (Kind == EKind::Trail)
	{
		TrailShade = ReadEnum(P, TEXT("TrailShadeType"), ETrailShade::None, ETrailShade::Life);
		bTrailFollows = P.Num(TEXT("TrailLocation"), 0.0) > 0.0; // PTTL_FollowEmitter
		TrailPoints = FMath::Clamp(int32(P.Num(TEXT("MaxPointsPerTrail"), 30)), 2, 1000);
		TrailStep = float(FMath::Max(P.Num(TEXT("DistanceThreshold"), 2.0), 0.1) * S);
		TrailPointLife = float(P.Num(TEXT("PointLifeTime"), 0.0));
		bTrailCrossed = P.Bool(TEXT("UseCrossedSheets"));
		TrailTwist = float(P.Num(TEXT("MaxTrailTwistAngle"), 16384) * UE_DOUBLE_PI / 32768.0);
	}
	bUseMeshBlendMode = P.Bool(TEXT("UseMeshBlendMode"), true);
	bUseParticleColor = P.Bool(TEXT("UseParticleColor"));
	bRenderTwoSided = P.Bool(TEXT("RenderTwoSided"));
	bZWrite = P.Bool(TEXT("ZWrite"));
}

void FArenaParticleParams::LoadXEmitter(const FArenaUE2Props& P, const FString& Skin, float DrawScale)
{
	using namespace ArenaEmittersLocal;
	const auto Pair = [&P](const TCHAR* Name, double Default)
	{
		return FVector2D(P.Num(Name, Default), P.Num(FString(Name) + TEXT("[1]"), Default));
	};
	FXEmitter& X = Old.Emplace();
	const int32 Type = int32(P.Num(TEXT("mParticleType"), 0.0)); // PT_Sprite, PT_Stream, PT_Line, PT_Disc, PT_Mesh, PT_Branch, PT_Beam
	Kind = Type == 4 ? EKind::Mesh : Type == 2 ? EKind::Line : Type == 5 ? EKind::Bolt : Type == 1 ? EKind::Stream : Type == 6 ? EKind::Ray : EKind::Sprite;
	X.bDisc = Type == 3;
	// ST_Sphere, ST_Line, ST_Disc, ST_Cylinder, ST_AimedSphere, ST_StaticMesh, ST_Explode, ST_ExplodeRing, ST_OwnerSkeleton
	const int32 SpawningType = int32(P.Num(TEXT("mSpawningType"), 0.0));
	X.Spawning = SpawningType == 6 ? FXEmitter::ESpawning::Explode : SpawningType == 7 ? FXEmitter::ESpawning::Ring : FXEmitter::ESpawning::Forward;
	Space = P.Bool(TEXT("mPosRelative")) ? ESpace::Relative : ESpace::Independent;
	TexturePath = Skin;
	if (Kind == EKind::Mesh || Kind == EKind::Ray)
	{
		MeshPath = P.Str(TEXT("mMeshNodes"));
	}
	// (a beam of meshes blends as its skin says, whatever the actor's Style is)
	Style = OldStyleOf(int32(P.Num(TEXT("Style"), 3.0)), Skin, X.bFadeAlphaOnly, Kind == EKind::Ray && !MeshPath.IsEmpty());
	if (Kind == EKind::Mesh)
	{
		Style = EStyle::Regular; // (the skin's own blending)
		bUseMeshBlendMode = false;
	}

	MaxParticles = FMath::Clamp(int32(P.Num(TEXT("mMaxParticles"), 50)), 0, 1000);
	X.bRegen = P.Bool(TEXT("mRegen"), true);
	bRespawnDeadParticles = X.bRegen;
	X.bPaused = P.Bool(TEXT("mRegenPause"));
	X.Rate = Pair(TEXT("mRegenRange"), 1.0);
	X.OnTime = Pair(TEXT("mRegenOnTime"), 0.0);
	X.OffTime = Pair(TEXT("mRegenOffTime"), 0.0);
	X.StartParticles = int32(P.Num(TEXT("mStartParticles"), 1)) * (X.bRegen ? 2 : 1);
	X.Delay = Pair(TEXT("mDelayRange"), 0.0);
	LifetimeRange = Pair(TEXT("mLifeRange"), 4.0);
	SecondsBeforeInactive = P.Bool(TEXT("bSuspendWhenNotVisible"), true) ? 0.5f : 0.f;
	X.Margin = float((Pair(TEXT("mSizeRange"), 10.0).Y + FMath::Max(P.Num(TEXT("mGrowthRate"), 0.0), 0.0) * LifetimeRange.Y) * S);

	X.PlaceSpread = P.Vec(TEXT("mPosDev")) * S;
	X.Speed = Pair(TEXT("mSpeedRange"), 40.0) * S;
	X.OwnerSpeed = float(P.Num(TEXT("mOwnerVelocityFactor"), 0.0));
	X.DirectionSpread = P.Vec(TEXT("mDirDev"));
	X.Mass = Pair(TEXT("mMassRange"), 0.0);
	VelocityLossMin = VelocityLossMax = FVector(P.Num(TEXT("mAirResistance"), 0.4));

	SetOldSize(Pair(TEXT("mSizeRange"), 10.0), P.Num(TEXT("mGrowthRate"), 0.0), DrawScale);
	bSpinParticles = true;
	X.bRandomTurn = P.Bool(TEXT("mRandOrient"));
	const FVector2D Spin = Pair(TEXT("mSpinRange"), 0.0) / 360.0;
	StartSpinMin.X = 0.125;
	StartSpinMax.X = X.bRandomTurn ? 1.125 : 0.125;
	SpinsPerSecondMin.X = -Spin.X;
	SpinsPerSecondMax.X = -Spin.Y;
	SpinCCWorCW = FVector::ZeroVector;
	if (Kind == EKind::Line || Kind == EKind::Stream)
	{
		const FVector Line = P.Vec(TEXT("mSpawnVecB"), FVector(0.0, 0.0, 0.05));
		X.Flare = float(Line.X) * S * UE_INV_SQRT_2;
		X.Trail = float(Line.Z);
	}
	else if (Kind == EKind::Ray)
	{
		// one particle stands for all the sheets. Of every range it takes the first value.
		LifetimeRange.Y = LifetimeRange.X;
		X.NumSheets = FMath::Min(X.bRegen ? MaxParticles : X.StartParticles, 16);
		MaxParticles = X.StartParticles = X.NumSheets > 0 && X.StartParticles > 0 ? 1 : 0;
		X.Turns = float(P.Num(TEXT("mSpinRange"), 0.0) / 65536.0);
		X.bDarkStart = P.Num(TEXT("mAttenKa"), 0.2) > 0.0;
		X.PieceScale = P.Vec(TEXT("DrawScale3D"), FVector::OneVector) * DrawScale;
		SetOldRay(P.Num(TEXT("mRegenDist"), 0.0), P.Num(TEXT("mBendStrength"), 0.0), P.Num(TEXT("mWaveAmplitude"), 0.0), P.Num(TEXT("mWaveFrequency"), 0.0), P.Num(TEXT("mWaveShift"), 0.0), P.Bool(TEXT("mWaveLockEnd")));
	}
	else if (Kind == EKind::Bolt)
	{
		// all its particles are one bolt: of three, two are the flares at its ends and one is a bend. Without a flare at the start
		// they are its points.
		const FVector2f Ends(FVector2D(P.Vec(TEXT("mSpawnVecB"), FVector(0.0, 0.0, 0.05))));
		const int32 Num = FMath::Min(MaxParticles, X.StartParticles);
		X.Flares = Ends * S * UE_INV_SQRT_2;
		X.NumFlares = Ends.X > 0.f ? FMath::Max(1, Num / 3) : 0;
		X.NumBends = Num - 2 * FMath::Max(1, X.NumFlares);
		MaxParticles = X.StartParticles = Num > 1 ? 1 : 0;
	}

	const FColor A = P.Color(TEXT("mColorRange"), FColor::White), B = P.Color(TEXT("mColorRange[1]"), FColor::White);
	X.ColorA = FLinearColor(A.R / 255.f, A.G / 255.f, A.B / 255.f, A.A / 255.f);
	X.ColorB = FLinearColor(B.R / 255.f, B.G / 255.f, B.B / 255.f, B.A / 255.f);
	if (Kind == EKind::Ray)
	{
		X.ColorB = X.ColorA;
	}
	X.Fade = P.Bool(TEXT("mAttenuate"), true) ? ReadEnum(P, TEXT("mAttenFunc"), FXEmitter::EFade::InOut, FXEmitter::EFade::None) : FXEmitter::EFade::None;
	X.FadeA = float(P.Num(TEXT("mAttenKa"), 0.2));
	X.FadeB = float(P.Num(TEXT("mAttenKb"), 1.0));
	X.Glow = float(FMath::Max(P.Num(TEXT("ScaleGlow"), 1.0), 0.0));
	if (Kind == EKind::Bolt)
	{
		// (always white, and less from the start on)
		X.ColorA = X.ColorB = FLinearColor::White;
		X.Fade = FXEmitter::EFade::InOut;
		X.FadeA = 0.f;
	}
	else if (Kind == EKind::Ray && X.Fade != FXEmitter::EFade::None)
	{
		X.Fade = FXEmitter::EFade::Ray;
	}
	int32 W, H;
	TArray64<uint8> Pixels;
	if (const FString Map = P.Str(TEXT("mLifeColorMap")); !Map.IsEmpty() && ArenaRuntimePrivate::ReadPixels(Map, W, H, Pixels))
	{
		for (int32 y = 0; y < H; ++y)
		{
			const uint8* Texel = &Pixels[int64(y) * W * 4]; // (blue first)
			X.LifeColors.Emplace(Texel[2] / 255.f, Texel[1] / 255.f, Texel[0] / 255.f);
		}
	}
	TextureUSubdivisions = FMath::Max(1, int32(P.Num(TEXT("mNumTileColumns"), 1)));
	TextureVSubdivisions = FMath::Max(1, int32(P.Num(TEXT("mNumTileRows"), 1)));
	X.bTileAnimation = P.Bool(TEXT("mTileAnimation"));
	bUseRandomSubdivision = !X.bTileAnimation;
	// (it never shows the last one, only a mesh does)
	SubdivisionEnd = FMath::Max(1, TextureUSubdivisions * TextureVSubdivisions - (Kind == EKind::Mesh && X.bTileAnimation ? 0 : 1));
}

void FArenaParticleParams::SetOldSize(const FVector2D& Range, double Growth, double DrawScale)
{
	// (a sprite stands on a corner, its size is half of its diagonal)
	const double Unit = Kind == EKind::Sprite ? DrawScale * UE_DOUBLE_INV_SQRT_2 : Kind == EKind::Stream || Kind == EKind::Ray ? 1.0 : DrawScale;
	StartSizeMin = FVector(Range.X * Unit);
	StartSizeMax = FVector((Kind == EKind::Ray ? Range.X : Range.Y) * Unit);
	bUniformSize = true;
	Old->Growth = Kind == EKind::Ray ? 0.f : float(Growth * Unit);
}

void FArenaParticleParams::SetOldRay(double Piece, double Bend, double Swing, double Waves, double WaveSpeed, bool bLockEnd)
{
	Old->Piece = float(Piece * ArenaEmittersLocal::S);
	Old->Bend = float(Bend);
	Old->Swing = float(Swing * ArenaEmittersLocal::S);
	Old->Waves = float(Waves);
	Old->WaveSpeed = float(WaveSpeed / 65536.0);
	Old->bLockEnd = bLockEnd;
}

// ---------------------------------------------------------------------------------------------
// UArenaParticleComponent and its scene proxy
// ---------------------------------------------------------------------------------------------

namespace ArenaEmittersLocal
{
	class FParticleSceneProxy final : public FPrimitiveSceneProxy
	{
	public:
		using FQuad = UArenaParticleComponent::FDrawParticle;
		using FRibbon = UArenaParticleComponent::FDrawRibbon;
		using FStrip = UArenaParticleComponent::FDrawStrip;
		using FTrail = UArenaParticleComponent::FDrawTrail;
		using FCopies = UArenaParticleComponent::FDrawMesh;
		using EFacing = UArenaParticleComponent::EFacing;

		FParticleSceneProxy(UArenaParticleComponent* InComponent)
			: FPrimitiveSceneProxy(InComponent)
			, Material(InComponent->Material)
		{
			if (Material)
			{
				MaterialRelevance = Material->GetRelevance_Concurrent(GetScene().GetShaderPlatform());
				MaterialProxy = Material->GetRenderProxy();
			}
			bVerifyUsedMaterials = false;
		}

		virtual SIZE_T GetTypeHash() const override
		{
			static size_t UniquePointer;
			return reinterpret_cast<size_t>(&UniquePointer);
		}

		void SetData_RenderThread(TArray<FQuad>&& InParticles, TArray<FRibbon>&& InRibbons, TArray<FStrip>&& InStrips, TArray<FCopies>&& InMeshes, TArray<FTrail>&& InTrails)
		{
			Particles = MoveTemp(InParticles);
			Ribbons = MoveTemp(InRibbons);
			Strips = MoveTemp(InStrips);
			Meshes = MoveTemp(InMeshes);
			Trails = MoveTemp(InTrails);
		}

		virtual void GetDynamicMeshElements(const TArray<const FSceneView*>& Views, const FSceneViewFamily& ViewFamily, uint32 VisibilityMap, FMeshElementCollector& Collector) const override
		{
			if (!MaterialProxy || Particles.Num() + Ribbons.Num() + Strips.Num() + Meshes.Num() + Trails.Num() == 0)
			{
				return;
			}
			for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ++ViewIndex)
			{
				if (!(VisibilityMap & (1 << ViewIndex)))
				{
					continue;
				}
				// (the view as seen from the place of the particles, which is not the world only in the sky zone)
				const FSceneView* View = Views[ViewIndex];
				const FMatrix ToPlace = GetLocalToWorld().Inverse();
				const FMatrix ViewToPlace = View->ViewMatrices.GetViewToWorld() * ToPlace;
				const FVector3f Right(FVector(ViewToPlace.TransformVector(FVector(1, 0, 0))).GetUnsafeNormal());
				const FVector3f Up(FVector(ViewToPlace.TransformVector(FVector(0, 1, 0))).GetUnsafeNormal());
				const FVector3f Forward(FVector(ViewToPlace.TransformVector(FVector(0, 0, 1))).GetUnsafeNormal());
				const FVector3f Eye(FVector(ToPlace.TransformPosition(View->ViewMatrices.GetViewOrigin())));
				// What is small and moves is marked for TSR, see ue2_small_particles in Tools/GenerateContent.py
				const bool bMarks = IsTSR(*View);
				const float Zoom = float(View->ViewMatrices.GetViewToClip().M[1][1]) * 0.5f, Pixel = 1.f / float(FMath::Max(View->UnscaledViewRect.Height(), 1));
				FDynamicMeshBuilder Builder(View->GetFeatureLevel(), 3); // (texture coordinates: this frame, the next, its share and the mark)
				for (const FStrip& R : Strips)
				{
					const FVector3f Picture[2] = { Right, Up };
					for (const FVector3f& Side : R.Sides.Num() > 0 ? TConstArrayView<FVector3f>(R.Sides) : TConstArrayView<FVector3f>(Picture))
					{
						AddStrip(Builder, R, Side);
					}
				}
				for (const FQuad& P : Particles)
				{
					FVector3f U = Right, V = Up;
					if (P.Facing == EFacing::Fixed)
					{
						U = P.U;
						V = P.V;
					}
					else if (P.Facing == EFacing::Up)
					{
						U = FVector3f::CrossProduct(P.U, P.Location - Eye).GetSafeNormal();
						V = -P.U;
					}
					else if (P.Facing == EFacing::Right)
					{
						U = P.U;
						V = FVector3f::CrossProduct(P.Location - Eye, P.U).GetSafeNormal();
					}
					if (P.Angle != 0.f && P.Facing != EFacing::Fixed)
					{
						U = Turned(U, -Forward, P.Angle);
						V = Turned(V, -Forward, P.Angle);
					}
					if (P.Facing == EFacing::Slanted)
					{
						U = P.U;
					}
					const float Away = (P.Location - Eye) | Forward;
					const FVector3f Step = P.Step.Get(FVector3f::ZeroVector);
					const bool bMark = bMarks && 2.f * FMath::Min(FMath::Abs(P.Size.X), FMath::Abs(P.Size.Y)) * Zoom < SmallShare * Away
						&& (!P.Step || (Step - Forward * (Step | Forward)).Size() * Zoom > 0.5f * Pixel * Away);
					AddQuad(Builder, P.Location, U * P.Size.X, V * P.Size.Y, P, bMark ? 1.f : 0.f);
					if (bMark && P.Step)
					{
						AddQuad(Builder, P.Location - Step, U * P.Size.X, V * P.Size.Y, P, 2.f);
					}
				}
				for (const FRibbon& R : Ribbons)
				{
					for (int32 Sheet = 0; Sheet < R.Sheets; ++Sheet)
					{
						AddRibbon(Builder, R, Eye, Sheet * UE_PI / R.Sheets);
					}
				}
				for (const FTrail& R : Trails)
				{
					AddTrail(Builder, R, Eye);
				}
				for (const FCopies& M : Meshes)
				{
					for (const FMatrix44f& Place : M.Places)
					{
						AddCopy(Builder, M, Place, Eye);
					}
				}
				FDynamicMeshBuilderSettings Settings;
				Settings.bDisableBackfaceCulling = true;
				Settings.bReceivesDecals = false;
				Settings.bIsFirstPerson = IsFirstPerson(); // (seen as the gun it belongs to)
				Builder.GetMesh(GetLocalToWorld(), MaterialProxy, SDPG_World, Settings, nullptr, ViewIndex, Collector);
			}
		}

		virtual FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const override
		{
			FPrimitiveViewRelevance Result;
			Result.bDrawRelevance = IsShown(View);
			Result.bDynamicRelevance = true;
			Result.bShadowRelevance = false;
			MaterialRelevance.SetPrimitiveViewRelevance(Result);
			Result.bVelocityRelevance = false;
			Result.bOutputsTranslucentVelocity &= IsTSR(*View);
			return Result;
		}

		virtual uint32 GetMemoryFootprint() const override { return sizeof(*this) + GetAllocatedSize() + Particles.GetAllocatedSize() + Ribbons.GetAllocatedSize() + Strips.GetAllocatedSize() + Meshes.GetAllocatedSize() + Trails.GetAllocatedSize(); }

	private:
		/** Of the picture's height: narrower ones are small. */
		static constexpr float SmallShare = 1.f / 60.f;

		static bool IsTSR(const FSceneView& View)
		{
			return View.AntiAliasingMethod == AAM_TSR && !(View.Family && View.Family->GetTemporalUpscalerInterface());
		}

		static int32 AddVertex(FDynamicMeshBuilder& Builder, const FVector3f& Location, const FVector3f& Tangent, const FVector3f& Normal, const FColor& Color, const FVector2f& UV,
			const FVector2f& NextUV, float Next, float Mark = 0.f)
		{
			FDynamicMeshVertex Vertex(Location, Tangent, Normal, UV, Color);
			Vertex.TextureCoordinate[1] = NextUV;
			Vertex.TextureCoordinate[2] = FVector2f(Next, Mark);
			return Builder.AddVertex(Vertex);
		}

		static void AddQuad(FDynamicMeshBuilder& Builder, const FVector3f& Location, const FVector3f& U, const FVector3f& V, const FQuad& P, float Mark)
		{
			const FVector3f Tangent = U.GetSafeNormal();
			const FVector3f Normal = FVector3f::CrossProduct(U, V).GetSafeNormal();
			const FVector4f &A = P.UV, &B = P.NextUV;
			const int32 First = AddVertex(Builder, Location - U - V, Tangent, Normal, P.Color, FVector2f(A.X, A.Y), FVector2f(B.X, B.Y), P.Next, Mark);
			AddVertex(Builder, Location - U + V, Tangent, Normal, P.Color, FVector2f(A.X, A.W), FVector2f(B.X, B.W), P.Next, Mark);
			AddVertex(Builder, Location + U + V, Tangent, Normal, P.Color, FVector2f(A.Z, A.W), FVector2f(B.Z, B.W), P.Next, Mark);
			AddVertex(Builder, Location + U - V, Tangent, Normal, P.Color, FVector2f(A.Z, A.Y), FVector2f(B.Z, B.Y), P.Next, Mark);
			Builder.AddTriangle(First, First + 1, First + 2);
			Builder.AddTriangle(First, First + 2, First + 3);
		}

		static void AddRibbon(FDynamicMeshBuilder& Builder, const FRibbon& R, const FVector3f& Eye, float Angle)
		{
			const int32 Num = R.Points.Num();
			int32 Last = INDEX_NONE;
			for (int32 i = 0; i < Num; ++i)
			{
				const FVector3f Along = (R.Points[FMath::Min(i + 1, Num - 1)] - R.Points[FMath::Max(i - 1, 0)]).GetSafeNormal();
				FVector3f Side = FVector3f::CrossProduct(R.Points[i] - Eye, Along).GetSafeNormal();
				Side = Angle != 0.f ? Turned(Side, Along, Angle) : Side;
				const FVector3f Normal = FVector3f::CrossProduct(Along, Side);
				const float U = FMath::Lerp(R.UV.X, R.UV.Z, float(i) / float(FMath::Max(Num - 1, 1)));
				const FVector2f Low(U, R.UV.Y), High(U, R.UV.W);
				const int32 V = AddVertex(Builder, R.Points[i] - Side * R.HalfWidth, Along, Normal, R.Color, Low, Low, 0.f);
				AddVertex(Builder, R.Points[i] + Side * R.HalfWidth, Along, Normal, R.Color, High, High, 0.f);
				if (Last != INDEX_NONE)
				{
					Builder.AddTriangle(Last, Last + 1, V + 1);
					Builder.AddTriangle(Last, V + 1, V);
				}
				Last = V;
			}
		}

		static void AddStrip(FDynamicMeshBuilder& Builder, const FStrip& R, const FVector3f& Side)
		{
			for (int32 i = 0; i + 1 < R.Points.Num(); ++i)
			{
				const FStrip::FPoint &A = R.Points[i], &B = R.Points[i + 1];
				const float Share = i + 2 == R.Points.Num() ? R.LastShare : 1.f;
				const FVector3f Along = (B.Location - A.Location).GetSafeNormal(), Normal = FVector3f::CrossProduct(Along, Side).GetSafeNormal();
				const FVector2f EndLow = FMath::Lerp(R.UV[0], R.UV[2], Share), EndHigh = FMath::Lerp(R.UV[1], R.UV[3], Share);
				const int32 First = AddVertex(Builder, A.Location - Side * A.HalfWidth, Along, Normal, A.Color, R.UV[0], R.UV[0], 0.f);
				AddVertex(Builder, A.Location + Side * A.HalfWidth, Along, Normal, A.Color, R.UV[1], R.UV[1], 0.f);
				AddVertex(Builder, B.Location + Side * B.HalfWidth, Along, Normal, B.Color, EndHigh, EndHigh, 0.f);
				AddVertex(Builder, B.Location - Side * B.HalfWidth, Along, Normal, B.Color, EndLow, EndLow, 0.f);
				Builder.AddTriangle(First, First + 1, First + 2);
				Builder.AddTriangle(First, First + 2, First + 3);
			}
		}

		static void AddTrail(FDynamicMeshBuilder& Builder, const FTrail& R, const FVector3f& Eye)
		{
			const int32 Num = R.Points.Num();
			for (int32 Sheet = 0; Sheet < (R.bCrossed ? 2 : 1); ++Sheet)
			{
				int32 Last = INDEX_NONE;
				for (int32 i = 0; i < Num; ++i)
				{
					const FStrip::FPoint& P = R.Points[i];
					const FVector3f Along = (R.Points[FMath::Max(i - 1, 0)].Location - R.Points[FMath::Min(i + 1, Num - 1)].Location).GetSafeNormal();
					// (one that goes straight up or down has no width)
					const FVector3f Flat = FVector3f::CrossProduct(Along, FVector3f::UpVector).GetSafeNormal(), Upright = FVector3f::CrossProduct(Flat, Along);
					FVector3f Side = Sheet == 0 ? Upright : Flat;
					if (!R.bCrossed)
					{
						const float Angle = R.Twist * (1.f - ((P.Location - Eye).GetSafeNormal() | Flat));
						Side = Upright * FMath::Cos(Angle) + Flat * FMath::Sin(Angle);
					}
					const FVector3f Normal = FVector3f::CrossProduct(Along, Side);
					const FVector2f Low(float(i) / Num, 0.f), High(float(i) / Num, 1.f);
					const int32 V = AddVertex(Builder, P.Location - Side * P.HalfWidth, Along, Normal, P.Color, Low, Low, 0.f);
					AddVertex(Builder, P.Location + Side * P.HalfWidth, Along, Normal, P.Color, High, High, 0.f);
					if (Last != INDEX_NONE)
					{
						Builder.AddTriangle(Last, Last + 1, V + 1);
						Builder.AddTriangle(Last, V + 1, V);
					}
					Last = V;
				}
			}
		}

		static void AddCopy(FDynamicMeshBuilder& Builder, const FCopies& M, const FMatrix44f& Place, const FVector3f& Eye)
		{
			TArray<FVector3f, TInlineAllocator<64>> Corners;
			int32 First = INDEX_NONE;
			for (int32 i = 0; i < M.Mesh->Positions.Num(); ++i)
			{
				Corners.Add(FVector3f(Place.TransformPosition(M.Mesh->Positions[i])));
				const FVector2f& T = M.Mesh->UVs[i];
				const FVector2f UV(T.X * M.Move[0] + T.Y * M.Move[2] + M.Move[4], T.X * M.Move[1] + T.Y * M.Move[3] + M.Move[5]);
				const int32 Vertex = AddVertex(Builder, Corners.Last(), FVector3f::ForwardVector, FVector3f::UpVector, M.Color, UV, UV, 0.f);
				First = First == INDEX_NONE ? Vertex : First;
			}
			const TArray<int32>& Of = M.Mesh->Indices;
			for (int32 i = 0; i + 2 < Of.Num(); i += 3)
			{
				// (what is mirrored shows its inside, as UE2 does it)
				const FVector3f &A = Corners[Of[i]], &B = Corners[Of[i + 1]], &C = Corners[Of[i + 2]];
				if (M.bTwoSided || (FVector3f::CrossProduct(B - A, C - A) | (Eye - A)) * M.Mesh->Front > 0.f)
				{
					Builder.AddTriangle(First + Of[i], First + Of[i + 1], First + Of[i + 2]);
				}
			}
		}

		UMaterialInterface* Material = nullptr;
		const FMaterialRenderProxy* MaterialProxy = nullptr;
		FMaterialRelevance MaterialRelevance;
		TArray<FQuad> Particles;
		TArray<FRibbon> Ribbons;
		TArray<FStrip> Strips;
		TArray<FCopies> Meshes;
		TArray<FTrail> Trails;
	};
}

UArenaParticleComponent::UArenaParticleComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetGenerateOverlapEvents(false);
	CastShadow = false;
	bCastDynamicShadow = false;
	bReceivesDecals = false;
	SetCanEverAffectNavigation(false);
	bUseAsOccluder = false;
	bAffectDistanceFieldLighting = false;
	bVisibleInRayTracing = false;
	TranslucencySortPriority = ArenaUE2World::DrawParticles;
	// particles are in world space
	SetUsingAbsoluteLocation(true);
	SetUsingAbsoluteRotation(true);
	SetUsingAbsoluteScale(true);
}

void UArenaParticleComponent::SetParticleMaterial(UMaterialInterface* InMaterial)
{
	Material = InMaterial;
	MarkRenderStateDirty();
}

void UArenaParticleComponent::SetWorldBounds(const FBox& Box, const FVector& Center)
{
	if (!Box.IsValid)
	{
		return;
	}
	const FVector Half = (Box.Max - Center).ComponentMax(Center - Box.Min);
	const FBox Tight = FBox::BuildAABB(Center, Half);
	const double Near = FMath::Max(2.0, 0.02 * Half.GetMax());
	if (!WorldBounds.IsValid || !WorldBounds.GetCenter().Equals(Center, Near) || !WorldBounds.IsInside(Tight) || WorldBounds.GetVolume() > Tight.ExpandBy(400.f).GetVolume() * 8.0)
	{
		WorldBounds = Tight.ExpandBy(200.f);
		UpdateBounds();
		MarkRenderTransformDirty();
	}
}

void UArenaParticleComponent::SetParticles(TArray<FDrawParticle>&& InParticles, TArray<FDrawRibbon>&& InRibbons, TArray<FDrawStrip>&& InStrips, TArray<FDrawMesh>&& InMeshes,
	TArray<FDrawTrail>&& InTrails)
{
	if (ArenaEmittersLocal::FParticleSceneProxy* Proxy = static_cast<ArenaEmittersLocal::FParticleSceneProxy*>(SceneProxy))
	{
		ENQUEUE_RENDER_COMMAND(ArenaParticleData)([Proxy, Quads = MoveTemp(InParticles), Ribbons = MoveTemp(InRibbons), Strips = MoveTemp(InStrips), Meshes = MoveTemp(InMeshes),
			Trails = MoveTemp(InTrails)](FRHICommandListImmediate&) mutable
		{
			Proxy->SetData_RenderThread(MoveTemp(Quads), MoveTemp(Ribbons), MoveTemp(Strips), MoveTemp(Meshes), MoveTemp(Trails));
		});
	}
}

FPrimitiveSceneProxy* UArenaParticleComponent::CreateSceneProxy()
{
	return Material ? new ArenaEmittersLocal::FParticleSceneProxy(this) : nullptr;
}

FBoxSphereBounds UArenaParticleComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	if (WorldBounds.IsValid)
	{
		return FBoxSphereBounds(WorldBounds);
	}
	return FBoxSphereBounds(LocalToWorld.GetLocation(), FVector(100.f), 100.f);
}

void UArenaParticleComponent::SetSky(const AArenaSkybox* InSky)
{
	Sky = InSky;
	if (UMaterialInstanceDynamic* Dynamic = Cast<UMaterialInstanceDynamic>(Material))
	{
		Dynamic->SetScalarParameterValue(TEXT("Sky"), InSky ? 1.f : 0.f); // (for its fog)
	}
}

void UArenaParticleComponent::UpdateBounds()
{
	Super::UpdateBounds();
	if (const AArenaSkybox* Box = Sky.Get())
	{
		Bounds = Bounds.TransformBy(Box->GetZoneToWorld());
	}
}

FMatrix UArenaParticleComponent::GetRenderMatrix() const
{
	const AArenaSkybox* Box = Sky.Get();
	return Box ? Box->GetZoneToWorld() : FMatrix::Identity;
}

void UArenaParticleComponent::GetUsedMaterials(TArray<UMaterialInterface*>& OutMaterials, bool bGetDebugMaterials) const
{
	if (Material)
	{
		OutMaterials.Add(Material);
	}
}

bool UArenaParticleComponent::SetSkin(const FString& TexturePath, int32 RenderStyle, float Gain)
{
	using namespace ArenaEmittersLocal;
	FArenaParticleParams P;
	bool bFadeAlphaOnly;
	P.Style = OldStyleOf(RenderStyle, TexturePath, bFadeAlphaOnly);
	UMaterialInstanceDynamic* const Mat = CreateParticleMaterial(P, LoadParticleTexture(TexturePath), this);
	if (Mat)
	{
		Mat->SetVectorParameterValue(TEXT("Tint"), FLinearColor(Gain, Gain, Gain, 1.f));
		SetParticleMaterial(Mat);
	}
	return Mat != nullptr;
}

bool UArenaActorSpriteComponent::SetSprite(const FString& TexturePath, int32 RenderStyle)
{
	using namespace ArenaEmittersLocal;
	FArenaParticleParams P;
	bool bFadeAlphaOnly;
	P.Style = OldStyleOf(RenderStyle, TexturePath, bFadeAlphaOnly);
	UTexture* Texture = LoadParticleTexture(TexturePath);
	UMaterialInterface* Mat = CreateParticleMaterial(P, Texture, this);
	if (!Mat)
	{
		return false;
	}
	Half = Texture->GetSurfaceWidth() * 0.5 * S;
	SetParticleMaterial(Mat);
	return true;
}

void UArenaActorSpriteComponent::Show(const FVector& Place, double DrawScale, const FVector& DrawScale3D)
{
	FDrawParticle Quad;
	Quad.Location = FVector3f(Place);
	Quad.Size = FVector2f(FVector2D(DrawScale3D.X, DrawScale3D.Y) * (Half * DrawScale));
	SetWorldBounds(FBox::BuildAABB(Place, FVector(Quad.Size.GetAbsMax() * UE_SQRT_2)), Place);
	SetParticles({ Quad });
}

// ---------------------------------------------------------------------------------------------
// AArenaEmitter
// ---------------------------------------------------------------------------------------------

AArenaEmitter::AArenaEmitter()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Rng.GenerateNewSeed();
}

float AArenaEmitter::GetMaxDistance()
{
	return ArenaEmittersLocal::CVarEmitterDistance.GetValueOnGameThread();
}

void AArenaEmitter::AddEmitter(const FArenaParticleParams& Params)
{
	FEmitterState& E = Emitters.AddDefaulted_GetRef();
	E.P = Params;
}

void AArenaEmitter::Share(int32 Index, const FString& Path)
{
	static TMap<FString, TWeakPtr<FSharedPart>> Parts;
	if (Path.IsEmpty())
	{
		return;
	}
	TWeakPtr<FSharedPart>& Known = Parts.FindOrAdd(Path);
	TSharedPtr<FSharedPart> Part = Known.Pin();
	if (!Part || Part->World != GetWorld())
	{
		Part = MakeShared<FSharedPart>();
		Part->World = GetWorld();
		Part->LastSeen = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
		Known = Part;
	}
	Part->Owners.Emplace(this, Index);
	Emitters[Index].Shared = Part;
}

void AArenaEmitter::ForEachOwner(int32 Index, TFunctionRef<void(AArenaEmitter&, int32)> Do)
{
	if (const TSharedPtr<FSharedPart> Part = Emitters[Index].Shared; Part && Part->Owners.Num() > 1)
	{
		for (const auto& [Owner, Its] : Part->Owners)
		{
			if (AArenaEmitter* Emitter = Owner.Get(); Emitter && Emitter->Emitters.IsValidIndex(Its))
			{
				Do(*Emitter, Its);
			}
		}
		return;
	}
	Do(*this, Index);
}

void AArenaEmitter::SetSeen(double Time)
{
	LastSeen = Time;
	for (const FEmitterState& E : Emitters)
	{
		if (E.Shared)
		{
			E.Shared->LastSeen = Time;
		}
	}
}

void AArenaEmitter::SetEmitterDisabled(int32 Index, bool bDisabled)
{
	if (Emitters.IsValidIndex(Index))
	{
		FEmitterState& E = Emitters[Index];
		E.P.bDisabled = bDisabled;
		E.bActive = !bDisabled && (E.Comp || E.Meshes.Num() > 0 || IsFollowed(E));
	}
}

void AArenaEmitter::ChangeEmitter(int32 Index, const FArenaParticleParams& Params)
{
	if (!Emitters.IsValidIndex(Index))
	{
		return;
	}
	FEmitterState& E = Emitters[Index];
	const FArenaParticleParams Before = MoveTemp(E.P);
	E.P = Params;
	if (E.Comp && (E.P.TexturePath != Before.TexturePath || E.P.Style != Before.Style))
	{
		SetSpriteMaterial(E);
	}
	if (E.P.bDisabled != Before.bDisabled)
	{
		SetEmitterDisabled(Index, E.P.bDisabled);
	}
}

void AArenaEmitter::SetPaused(bool bPaused)
{
	for (FEmitterState& E : Emitters)
	{
		E.bPaused = bPaused;
	}
}

int32 AArenaEmitter::NumLiveParticles() const
{
	int32 N = 0;
	for (const FEmitterState& E : Emitters)
	{
		for (const FArenaParticle& P : E.Particles)
		{
			N += P.bAlive ? 1 : 0;
		}
	}
	return N;
}

FString AArenaEmitter::Describe(bool bParticles) const
{
	const double Unseen = GetWorld() ? GetWorld()->GetTimeSeconds() - LastSeen : 0.0;
	FString Out = FString::Printf(TEXT("%s%s at %s%s, unseen for %.1f s:"), *UE2Name, bPlaced ? TEXT("") : TEXT(" (spawned)"), *GetActorLocation().ToCompactString(), bFar ? TEXT(" far") : bInSolid ? TEXT(" in solid space") : TEXT(""), Unseen);
	for (const FEmitterState& E : Emitters)
	{
		int32 Alive = 0;
		float Spread = 0.f, Speed = 0.f;
		const FVector Center = E.P.Space == FArenaParticleParams::ESpace::Relative ? FVector::ZeroVector : GetActorLocation();
		for (const FArenaParticle& P : E.Particles)
		{
			Alive += P.bAlive ? 1 : 0;
			Spread = P.bAlive ? FMath::Max(Spread, float(FVector::Dist(P.Location, Center))) : Spread;
			Speed = P.bAlive ? FMath::Max(Speed, float(P.Velocity.Size())) : Speed;
		}
		Out += FString::Printf(TEXT(" [%s%s%s %d/%d alive, %d spawned, within %.0f cm, up to %.0f cm/s, %s]"), E.bActive ? TEXT("") : TEXT("inactive "), E.bFinished ? TEXT("finished ") : TEXT(""),
			E.Delay > 0.f ? TEXT("waiting ") : TEXT(""), Alive, E.P.MaxParticles, E.Spawned, Spread, Speed, *(E.P.TexturePath.IsEmpty() ? E.P.MeshPath : E.P.TexturePath));
		for (int32 i = 0; bParticles && i < E.Particles.Num(); ++i)
		{
			// (hits, age, place, speed, size in UE2 units, frame, colour)
			const FArenaParticle& P = E.Particles[i];
			const FVector Place = P.Location / ArenaUE2World::Scale, Velocity = P.Velocity / ArenaUE2World::Scale;
			if (P.bAlive)
			{
				const FVector Size = ArenaEmittersLocal::SizeOf(E.P, P);
				const FLinearColor Tone = ArenaEmittersLocal::ToneOf(E.P, P);
				Out += FString::Printf(TEXT(" <%d %d %.2f %.1f,%.1f,%.1f %.1f,%.1f,%.1f %.1f,%.1f,%.1f %d %.2f,%.2f,%.2f,%.2f>"), i, P.Hits, P.Age, Place.X, Place.Y, Place.Z, Velocity.X, Velocity.Y, Velocity.Z,
					Size.X, Size.Y, Size.Z, P.Frame, Tone.R, Tone.G, Tone.B, Tone.A);
			}
		}
	}
	return Out;
}

void AArenaEmitter::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	UE2Name = Desc.Name;
	Tag = Desc.Tag;
	bAutoReset = Desc.Props.Bool(TEXT("AutoReset"));
	TimeTillResetRange = Desc.Props.Range(TEXT("TimeTillResetRange"));
	CullDistance = float(Desc.Props.Num(TEXT("CullDistance"), 0.0)) * ArenaUE2World::Scale;
	AmbientGlow = uint8(FMath::Clamp(Desc.Props.Num(TEXT("AmbientGlow"), 0.0), 0.0, 255.0));
	Skins = Desc.Skins;
	// (an xEmitter also with what the level's own actors spawn while it loads: Level.bStartup)
	bPlaced = Desc.Index != INDEX_NONE || (Desc.IsA(TEXT("xEmitter")) && GetWorld() && !GetWorld()->HasBegunPlay());
	if (Desc.IsA(TEXT("xEmitter")))
	{
		FArenaParticleParams P;
		P.LoadXEmitter(Desc.Props, Skins.Num() > 0 && !Skins[0].IsEmpty() ? Skins[0] : Desc.Props.Str(TEXT("Texture")), Desc.DrawScale);
		AddEmitter(P);
	}
	else
	{
		for (const TSharedPtr<FJsonValue>& V : Desc.Props.Array(TEXT("Emitters")))
		{
			FString Class;
			TArray<FString> Chain;
			FArenaUE2Props Props;
			// (an emitter that cannot be read keeps its place: others refer to it by number)
			FArenaParticleParams P;
			P.bDisabled = true;
			P.bTriggerDisabled = false;
			if (Desc.GetSubobject(FArenaUE2Props::ToString(V), Class, Chain, Props))
			{
				P = FArenaParticleParams();
				P.Load(Class, Chain, Props);
			}
			AddEmitter(P);
			if (Desc.Index != INDEX_NONE)
			{
				Share(Emitters.Num() - 1, FArenaUE2Props::ToString(V));
			}
		}
	}
	bUnseen = Desc.bHidden;
}

void AArenaEmitter::BeginPlay()
{
	using namespace ArenaEmittersLocal;
	Super::BeginPlay();
	if (UArenaEventSubsystem* Events = UArenaEventSubsystem::Get(this))
	{
		Events->RegisterActor(this, Tag);
	}
	AArenaSkybox* SkyBox = nullptr;
	if (Tags.Contains(FName(TEXT("ArenaSkyZone"))))
	{
		TActorIterator<AArenaSkybox> It(GetWorld());
		SkyBox = It ? *It : nullptr;
	}
	Sky = SkyBox;
	LastSeen = GetWorld()->GetTimeSeconds();
	if (bUnseen)
	{
		SetActorHiddenInGame(true);
		SetActorTickEnabled(false);
		return;
	}
	if (UArenaDrawOrder* Order = UArenaDrawOrder::Get(this))
	{
		FirstSlot = Order->TakeSlots(*this, Emitters.Num());
	}
	for (FEmitterState& E : Emitters)
	{
		const FArenaParticleParams& P = E.P;
		E.Delay = RandRange(Rng, P.InitialDelayRange);
		E.bActive = !P.bDisabled;
		E.bOffAfterReset = P.bDisabled;
		for (double& Phase : E.Phases)
		{
			Phase = Rng.FRand();
		}
		if (P.MeshSpawning != FArenaParticleParams::EMeshSpawning::None && !P.SpawnMeshPath.IsEmpty())
		{
			E.MeshPoints = ArenaRuntimeContent::LoadStaticMeshPoints(P.SpawnMeshPath);
		}
		if (P.Kind == FArenaParticleParams::EKind::Mesh)
		{
			BuildMeshes(E);
			for (int32 i = 0; i < E.Meshes.Num(); ++i)
			{
				const FMeshParticle& M = E.Meshes[i];
				M.Comp->SetTranslucencySortDistanceOffset(GetSortOffset(E) * (1.f + 0.01f * i));
				if (SkyBox)
				{
					SkyBox->AddSkyPrimitive(M.Comp.Get());
				}
			}
			continue;
		}
		UArenaParticleComponent* C = NewObject<UArenaParticleComponent>(this);
		E.Comp = C;
		if (!SetSpriteMaterial(E))
		{
			E.Comp = nullptr;
			E.bActive = E.bActive && IsFollowed(E);
			continue;
		}
		C->SetWorldBounds(FBox(GetActorLocation(), GetActorLocation()), GetActorLocation());
		C->SetTranslucencySortDistanceOffset(GetSortOffset(E));
		C->SetupAttachment(RootComponent);
		C->RegisterComponent();
		ParticleComps.Add(C);
		if (SkyBox)
		{
			SkyBox->AddSkyPrimitive(C);
		}
	}
}

float AArenaEmitter::GetSortOffset(const FEmitterState& E) const
{
	return float(-0.25 * (1 + FirstSlot + (&E - Emitters.GetData())) * (Sky.IsValid() && Sky->IsDirect() ? AArenaSkybox::Distance : 1.0));
}

int32 AArenaEmitter::GetMeshPriority() const
{
	return Emitters.Num() > 0 && Emitters[0].P.Old ? ArenaUE2World::DrawMeshParticles : ArenaUE2World::DrawParticles;
}

TArray<int32, TInlineAllocator<8>> AArenaEmitter::GetSolidParts() const
{
	TArray<int32, TInlineAllocator<8>> Parts;
	for (int32 i = 0; i < Emitters.Num() && !bFar && !bInSolid && !IsHidden(); ++i)
	{
		if (Emitters[i].bDrawn && Emitters[i].bSolid && !Emitters[i].P.Old)
		{
			Parts.Add(i);
		}
	}
	return Parts;
}

void AArenaEmitter::ForEachDrawn(TFunctionRef<void(int32 Part, UPrimitiveComponent& Comp, EDrawnAs As)> Do) const
{
	for (int32 i = 0; i < Emitters.Num(); ++i)
	{
		if (Emitters[i].Comp)
		{
			Do(i, *Emitters[i].Comp, EDrawnAs::Particle);
		}
		for (const FMeshParticle& M : Emitters[i].Meshes)
		{
			if (UStaticMeshComponent* C = M.Comp.Get())
			{
				Do(i, *C, M.bSolid ? EDrawnAs::Solid : Emitters[i].P.bUseMeshBlendMode ? EDrawnAs::Surface : EDrawnAs::Particle);
			}
		}
	}
}

bool AArenaEmitter::SetSpriteMaterial(FEmitterState& E)
{
	using namespace ArenaEmittersLocal;
	UMaterialInterface* Mat = CreateParticleMaterial(E.P, LoadParticleTexture(E.P.TexturePath), this);
	if (Mat)
	{
		E.Comp->SetParticleMaterial(Mat);
	}
	if (E.P.Old)
	{
		E.P.Old->SkinColor = ArenaRuntimeContent::GetModifierColor(E.P.TexturePath);
	}
	if (E.P.Kind == FArenaParticleParams::EKind::Stream || E.P.Kind == FArenaParticleParams::EKind::Ray)
	{
		E.TextureSteps = ArenaRuntimeContent::GetTextureSteps(E.P.TexturePath);
	}
	if (E.P.Kind == FArenaParticleParams::EKind::Ray && !E.P.MeshPath.IsEmpty())
	{
		E.Piece = LoadParticleMesh(E.P.MeshPath);
		const UMaterialInterface* Skin = ArenaRuntimeContent::LoadMaterialByObjectPath(E.P.TexturePath);
		E.bTwoSided = Skin && Skin->IsTwoSided();
		return Mat && E.Piece;
	}
	return Mat != nullptr;
}

TMap<int32, FString> AArenaEmitter::GetSlotSkins(const FEmitterState& E) const
{
	TMap<int32, FString> Out;
	for (int32 i = 0; i < Skins.Num(); ++i)
	{
		if (const int32 Slot = ArenaRuntimeContent::GetStaticMeshSlotForSection(E.P.MeshPath, i); Slot != INDEX_NONE && !Skins[i].IsEmpty() && Skins[i] != TEXT("None"))
		{
			Out.FindOrAdd(Slot, Skins[i]);
		}
	}
	return Out;
}

void AArenaEmitter::SetOldMeshMaterials(FEmitterState& E, FMeshParticle& M)
{
	UStaticMeshComponent* C = M.Comp.Get();
	if (!C)
	{
		return;
	}
	const TMap<int32, FString> SlotSkins = GetSlotSkins(E);
	const int32 NumSlots = C->GetNumMaterials();
	M.Solid.SetNum(NumSlots);
	E.TileOffsets.SetNumZeroed(NumSlots);
	for (int32 Slot = 0; Slot < NumSlots; ++Slot)
	{
		const FString* Own = SlotSkins.Find(Slot);
		if (!Own && M.Solid[Slot].IsValid())
		{
			continue;
		}
		const FString Path = Own ? *Own : ArenaRuntimeContent::GetSourcePath(C->GetMaterial(Slot));
		// (on a level with UE2's light the particle's colour is its light, UArenaBakedLightSubsystem::LightParticle)
		UMaterialInterface* Material = ArenaRuntimeContent::LoadMaterialByObjectPath(Path, UArenaBakedLightSubsystem::IsActive(this) ? ArenaRuntimeContent::EMaterialVariant::None : ArenaRuntimeContent::EMaterialVariant::Unlit);
		UMaterialInstanceDynamic* MID = Material ? ArenaRuntimeContent::CreateMaterialInstance(Material, this) : nullptr;
		MeshMaterials.RemoveSwap(M.Solid[Slot].Get());
		MeshMaterials.Add(MID);
		M.Solid[Slot] = MID;
		C->SetMaterial(Slot, MID);
		E.TileOffsets[Slot] = FLinearColor(0.f, 0.f, 0.f, 0.f);
		if (MID)
		{
			MID->GetVectorParameterValue(FMaterialParameterInfo(TEXT("UVOffsetPan")), E.TileOffsets[Slot]);
		}
	}
	M.Blended = M.Solid;
}

void AArenaEmitter::SetSkin(const FString& Skin)
{
	if (Skins.Num() > 0 && Skins[0].Equals(Skin, ESearchCase::IgnoreCase))
	{
		return;
	}
	Skins.SetNum(FMath::Max(1, Skins.Num()));
	Skins[0] = Skin;
	for (FEmitterState& E : Emitters)
	{
		if (!E.P.Old)
		{
			continue;
		}
		E.P.TexturePath = Skin;
		for (FMeshParticle& M : E.Meshes)
		{
			SetOldMeshMaterials(E, M);
		}
		if (E.Comp)
		{
			SetSpriteMaterial(E);
		}
	}
}

void AArenaEmitter::SetMesh(const FString& Mesh)
{
	for (FEmitterState& E : Emitters)
	{
		if (!E.P.Old || E.P.MeshPath.Equals(Mesh, ESearchCase::IgnoreCase))
		{
			continue;
		}
		E.P.MeshPath = Mesh;
		if (E.P.Kind == FArenaParticleParams::EKind::Ray && E.Comp)
		{
			SetSpriteMaterial(E);
		}
		UStaticMesh* Asset = E.P.Kind == FArenaParticleParams::EKind::Mesh ? ArenaRuntimeContent::LoadStaticMeshByObjectPath(Mesh) : nullptr;
		if (!Asset)
		{
			continue;
		}
		if (E.Meshes.Num() == 0)
		{
			BuildMeshes(E);
			E.bActive = !E.P.bDisabled;
			continue;
		}
		SetMeshSize(E, *Asset);
		for (FMeshParticle& M : E.Meshes)
		{
			if (UStaticMeshComponent* C = M.Comp.Get())
			{
				C->EmptyOverrideMaterials();
				C->SetStaticMesh(Asset);
				M.Solid.Reset();
				SetOldMeshMaterials(E, M);
			}
		}
	}
}

bool AArenaEmitter::IsFollowed(const FEmitterState& E) const
{
	const int32 Index = int32(&E - Emitters.GetData());
	return E.P.HitStarts >= 0 || Emitters.ContainsByPredicate([Index](const FEmitterState& Other) { return Other.P.LocationFrom == Index || Other.P.VelocityFrom == Index; });
}

void AArenaEmitter::SetTexture(int32 Index, const FString& Texture)
{
	if (Emitters.IsValidIndex(Index) && !Emitters[Index].P.TexturePath.Equals(Texture, ESearchCase::IgnoreCase))
	{
		Emitters[Index].P.TexturePath = Texture;
		if (Emitters[Index].Comp)
		{
			SetSpriteMaterial(Emitters[Index]);
		}
	}
}

void AArenaEmitter::SetOnGun(bool bNowInView)
{
	SetTickGroup(TG_PostUpdateWork);
	bInView = bNowInView;
	for (UPrimitiveComponent* Comp : ParticleComps)
	{
		ArenaUE2World::SetFirstPerson(*Comp, bInView);
	}
	for (UPrimitiveComponent* Comp : MeshParticleComps)
	{
		ArenaUE2World::SetFirstPerson(*Comp, bInView);
	}
}

void AArenaEmitter::SetBeforeGun(int32 Number)
{
	// (each has two priorities, one for its meshes and one for the rest)
	constexpr int32 Last = ArenaUE2World::DrawParticles + 1;
	for (UPrimitiveComponent* Comp : ParticleComps)
	{
		Comp->SetTranslucentSortPriority(ArenaUE2World::DrawFirstPerson + ArenaUE2World::DrawParticles - Last - 2 * (Number - 1));
	}
	for (UPrimitiveComponent* Comp : MeshParticleComps)
	{
		Comp->SetTranslucentSortPriority(ArenaUE2World::DrawFirstPerson + GetMeshPriority() - Last - 2 * (Number - 1));
	}
}

double AArenaEmitter::GetReach() const
{
	double Reach = 0.0;
	for (const FEmitterState& E : Emitters)
	{
		const FArenaParticleParams& P = E.P;
		const double Life = P.GetLongestLife();
		const double Size = P.StartSizeMax.GetAbsMax() + (P.Old ? FMath::Max(P.Old->Growth, 0.f) * Life : 0.0);
		const double Way = P.Old ? P.Old->PlaceSpread.Size() + FMath::Max(FMath::Abs(P.Old->Speed.X), FMath::Abs(P.Old->Speed.Y)) * (1.0 + P.Old->DirectionSpread.Size()) * Life
			: P.StartLocationOffset.Size() + FMath::Max(P.StartLocationMin.Size(), P.StartLocationMax.Size()) + FMath::Max(P.StartVelocityMin.Size(), P.StartVelocityMax.Size()) * Life;
		Reach = FMath::Max(Reach, Way + Size * (P.Kind == FArenaParticleParams::EKind::Mesh ? E.MeshReach : UE_DOUBLE_SQRT_2 * ArenaUE2World::Scale));
	}
	return Reach;
}

void AArenaEmitter::SetRate(double PerSecond)
{
	for (FEmitterState& E : Emitters)
	{
		if (E.P.Old)
		{
			E.P.Old->Rate = FVector2D(PerSecond);
		}
	}
}

void AArenaEmitter::SpawnParticles(int32 Num, int32 Index)
{
	for (int32 n = 0; n < Emitters.Num(); ++n)
	{
		FEmitterState& E = Emitters[n];
		if (E.P.Old || E.P.MaxParticles <= 0 || !E.bActive || (Index != INDEX_NONE && Index != n))
		{
			continue;
		}
		E.Particles.SetNum(E.P.MaxParticles);
		for (int32 i = 0; i < Num; ++i)
		{
			SpawnParticle(E, E.Particles[E.Spawned++ % E.P.MaxParticles], 0.f, GetActorLocation());
		}
		E.bFinished = false;
	}
}

bool AArenaEmitter::HasParticles() const
{
	return Emitters.ContainsByPredicate([](const FEmitterState& E)
	{
		return E.bActive && (E.Burst > 0 || E.Particles.ContainsByPredicate([](const FArenaParticle& P) { return P.bAlive; }));
	});
}

void AArenaEmitter::SetMeshSize(FEmitterState& E, const UStaticMesh& Mesh)
{
	const FBox Box = Mesh.GetBoundingBox();
	E.MeshExtent = Box.GetExtent();
	E.MeshReach = FVector::Max(Box.Min.GetAbs(), Box.Max.GetAbs()).Size();
	E.MeshEdge = E.MeshExtent.GetMax() * 2.0;
}

void AArenaEmitter::BuildMeshes(FEmitterState& E)
{
	using namespace ArenaEmittersLocal;
	using ArenaRuntimeContent::EMaterialVariant;
	const FArenaParticleParams& P = E.P;
	UStaticMesh* Mesh = P.MeshPath.IsEmpty() ? nullptr : P.Old ? ArenaRuntimeContent::LoadStaticMeshByObjectPath(P.MeshPath)
		: ArenaRuntimeContent::LoadParticleMeshByObjectPath(P.MeshPath);
	if (!Mesh)
	{
		E.bActive = false;
		return;
	}
	SetMeshSize(E, *Mesh);
	const bool bClosed = IsClosed(*Mesh);
	const TMap<int32, FString> SlotSkins = GetSlotSkins(E);
	for (int32 i = 0; i < FMath::Min(P.MaxParticles, 48); ++i)
	{
		UStaticMeshComponent* C = NewObject<UArenaMapMeshComponent>(this);
		C->SetStaticMesh(Mesh);
		C->SetMobility(EComponentMobility::Movable);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCastShadow(false);
		C->SetUsingAbsoluteLocation(true);
		C->SetUsingAbsoluteRotation(true);
		C->SetUsingAbsoluteScale(true);
		C->SetTranslucentSortPriority(GetMeshPriority());
		C->SetupAttachment(RootComponent);
		C->SetVisibility(false);
		FMeshParticle& M = E.Meshes.AddDefaulted_GetRef();
		M.Comp = C;
		if (P.Old)
		{
			SetOldMeshMaterials(E, M);
			if (const UArenaBakedLightSubsystem* Lighting = UArenaBakedLightSubsystem::Get(this))
			{
				Lighting->LightParticle(*C, FLinearColor::Black, nullptr);
			}
		}
		for (int32 Slot = 0; !P.Old && Slot < C->GetNumMaterials(); ++Slot)
		{
			const FString* Own = SlotSkins.Find(Slot);
			const FString Path = Own ? *Own : ArenaRuntimeContent::GetSourcePath(C->GetMaterial(Slot));
			const auto Instance = [this](UMaterialInterface* Material)
			{
				UMaterialInstanceDynamic* MID = Material ? ArenaRuntimeContent::CreateMaterialInstance(Material, this) : nullptr;
				MeshMaterials.Add(MID);
				return MID;
			};
			const bool bBoth = P.bUseMeshBlendMode ? !bClosed && P.bUseParticleColor && !FArenaMaterialProgram::GetSides(Path).bFinalBlend : P.bRenderTwoSided;
			const EMaterialVariant Sides = EMaterialVariant::Movable | (bBoth ? EMaterialVariant::TwoSided : EMaterialVariant::None);
			const TArray<FName> Colors = ArenaRuntimeContent::GetParticleColors(Path);
			const EMaterialVariant Look = Colors.Num() > 0 ? Sides | EMaterialVariant::Particle : Sides;
			if (P.bUseMeshBlendMode && !P.bUseParticleColor)
			{
				if (Colors.Num() > 0)
				{
					UMaterialInstanceDynamic* MID = Instance(ArenaRuntimeContent::LoadMaterialByObjectPath(Path, Look));
					M.Colored.Emplace(MID, Colors);
					C->SetMaterial(Slot, MID);
				}
				else if (!Path.IsEmpty() && (Own || FArenaMaterialProgram::AsksForSecondUV(Path)))
				{
					C->SetMaterial(Slot, ArenaRuntimeContent::LoadMaterialByObjectPath(Path, Sides));
				}
				continue;
			}
			// a particle's colour, or without the mesh's blending: like a sprite with its texture. What writes its depth is opaque as
			// long as nothing is transparent, so that the mesh hides its own back.
			const bool bOwn = P.bUseMeshBlendMode;
			const bool bAlpha = ArenaRuntimeContent::HasAlpha(Path);
			UTexture* Texture = Path.IsEmpty() ? nullptr : ArenaRuntimeContent::LoadTextureByObjectPath(Path, true);
			UMaterialInstanceDynamic* Blended = nullptr;
			if (!bOwn && !Texture)
			{
				// (UE2 draws nothing then)
				UMaterialInstanceDynamic* Nothing = CreateParticleMaterial(FArenaParticleParams(), LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture")), this);
				if (Nothing)
				{
					Nothing->SetVectorParameterValue(TEXT("Tint"), FLinearColor(0.f, 0.f, 0.f, 0.f));
				}
				C->SetMaterial(Slot, Nothing);
				M.Blended.AddDefaulted();
				M.Solid.AddDefaulted();
				MeshMaterials.Add(Nothing);
				continue;
			}
			if (bOwn)
			{
				Blended = Instance(ArenaRuntimeContent::LoadMaterialByObjectPath(Path, Look | EMaterialVariant::Blended));
			}
			else if (!P.bZWrite || P.Style != FArenaParticleParams::EStyle::Regular)
			{
				Blended = CreateParticleMaterial(P, Texture, this);
				MeshMaterials.Add(Blended);
			}
			UMaterialInstanceDynamic* Solid = nullptr;
			if (bOwn ? !bAlpha : P.bZWrite && (P.Style == FArenaParticleParams::EStyle::Regular || (P.Style == FArenaParticleParams::EStyle::AlphaBlend && !bAlpha)))
			{
				Solid = Instance(ArenaRuntimeContent::LoadMaterialByObjectPath(Path, !bOwn ? Sides | EMaterialVariant::Unlit | EMaterialVariant::Opaque : Texture ? Look | EMaterialVariant::Opaque : Look));
			}
			if (bOwn && Colors.Num() > 0)
			{
				M.Colored.Emplace(Blended, Colors);
				M.Colored.Emplace(Solid, Colors);
			}
			M.Blended.Add(Blended ? Blended : Solid);
			M.Solid.Add(Solid ? Solid : Blended);
			C->SetMaterial(Slot, M.Solid.Last().Get());
		}
		C->RegisterComponent();
		MeshParticleComps.Add(C);
	}
	if (UArenaDrawOrder* Order = P.Old ? nullptr : UArenaDrawOrder::Get(this))
	{
		Order->AddEmitter(*this);
	}
}

void AArenaEmitter::ResetEmitter(int32 Index)
{
	if (Emitters.IsValidIndex(Index))
	{
		ForEachOwner(Index, [](AArenaEmitter& Owner, int32 Its) { Owner.ResetOwn(Its); });
	}
}

void AArenaEmitter::ResetOwn(int32 Index)
{
	FEmitterState& E = Emitters[Index];
	ResetEmitter(E);
	if (E.P.bDisabled != E.bOffAfterReset)
	{
		SetEmitterDisabled(Index, E.bOffAfterReset);
	}
}

void AArenaEmitter::ResetEmitter(FEmitterState& E)
{
	for (FArenaParticle& P : E.Particles)
	{
		P.bAlive = false;
	}
	E.Spawned = 0;
	E.Burst = 0;
	E.bFinished = false;
	E.bWarm &= !E.P.Old;
	E.Delay = ArenaEmittersLocal::RandRange(Rng, E.P.InitialDelayRange);
}

FVector AArenaEmitter::GetOldGravity() const
{
	const UArenaWorldZoneSubsystem* Zones = GetWorld() ? GetWorld()->GetSubsystem<UArenaWorldZoneSubsystem>() : nullptr;
	const FVector G = Zones ? Zones->GetGravityAt(GetActorLocation()) : FVector(0.0, 0.0, GetWorld()->GetGravityZ());
	// (the project's default gravity stands for UE2's 950 units per second squared)
	return 0.35 * G * (ArenaUE2World::UE2DefaultGravity * ArenaUE2World::Scale / UPhysicsSettings::Get()->DefaultGravityZ);
}

void AArenaEmitter::SpawnParticle(FEmitterState& E, FArenaParticle& Pt, float Age, const FVector& Place)
{
	using namespace ArenaEmittersLocal;
	const FArenaParticleParams& P = E.P;
	const bool bRelative = P.Space == FArenaParticleParams::ESpace::Relative;
	const FTransform Frame(GetActorQuat(), bRelative ? GetActorLocation() : Place);

	// place, from the actor
	FVector Start = P.StartLocationOffset;
	const bool bAll = P.Shape == FArenaParticleParams::EShape::All;
	if (bAll || P.Shape == FArenaParticleParams::EShape::Box)
	{
		Start += RandIn(Rng, P.StartLocationMin, P.StartLocationMax);
	}
	if (bAll || P.Shape == FArenaParticleParams::EShape::Sphere)
	{
		Start += FVector(Rng.GetUnitVector()) * RandRange(Rng, P.SphereRadiusRange);
	}
	if (bAll || P.Shape == FArenaParticleParams::EShape::Polar)
	{
		const FVector Polar = RandIn(Rng, P.PolarMin, P.PolarMax);
		Start += FVector(FMath::Sin(Polar.Y) * FMath::Cos(Polar.X), FMath::Sin(Polar.Y) * FMath::Sin(Polar.X), FMath::Cos(Polar.Y)) * Polar.Z;
	}
	// velocity
	FVector Velocity = RandIn(Rng, P.StartVelocityMin, P.StartVelocityMax);
	if (E.MeshPoints && E.MeshPoints->Num() > 0)
	{
		const bool bLinear = P.MeshSpawning == FArenaParticleParams::EMeshSpawning::Linear;
		const TPair<FVector3f, FVector3f>& Point = (*E.MeshPoints)[bLinear ? E.NextMeshPoint++ % E.MeshPoints->Num() : Rng.RandHelper(E.MeshPoints->Num())];
		const FVector Scale = RandIn(Rng, P.SpawnMeshScaleMin, P.SpawnMeshScaleMax);
		Start += FVector(Point.Key) * (P.bUniformSpawnMeshScale ? FVector(Scale.X) : Scale);
		if (P.bVelocityFromMesh)
		{
			const FVector Speed = RandIn(Rng, P.MeshVelocityMin, P.MeshVelocityMax) * S;
			Velocity += FVector(Point.Value) * (P.bUniformMeshVelocity ? FVector(Speed.X) : Speed);
		}
	}
	Pt.Acceleration = P.Acceleration;
	Pt.ColorMultiplier = FLinearColor(RandIn(Rng, P.ColorMultiplierMin, P.ColorMultiplierMax));
	if (P.Old)
	{
		const FArenaParticleParams::FXEmitter& X = *P.Old;
		using ESpawning = FArenaParticleParams::FXEmitter::ESpawning;
		FVector Way(Rng.GetUnitVector());
		if (X.Spawning == ESpawning::Ring)
		{
			const double Angle = Rng.FRand() * UE_DOUBLE_TWO_PI;
			Way = FVector(0.0, FMath::Cos(Angle), FMath::Sin(Angle));
		}
		Start = Way * X.PlaceSpread;
		if (X.Spawning == ESpawning::Forward)
		{
			Way = (bRelative ? FVector::ForwardVector : GetActorForwardVector()) + FVector(Rng.GetUnitVector()) * X.DirectionSpread;
		}
		Velocity = Way * RandRange(Rng, X.Speed) + (bRelative ? Frame.GetRotation().UnrotateVector(OwnerVelocity) : OwnerVelocity) * X.OwnerSpeed;
		Pt.Acceleration = GetOldGravity() * RandRange(Rng, X.Mass);
		Pt.ColorMultiplier = FMath::Lerp(X.ColorA, X.ColorB, Rng.FRand());
		if (bRelative)
		{
			Pt.Acceleration = Frame.GetRotation().UnrotateVector(Pt.Acceleration);
		}
		if (P.Kind == FArenaParticleParams::EKind::Bolt)
		{
			Start = Velocity = Pt.Acceleration = FVector::ZeroVector;
			MakeBolt(P, Pt);
		}
		else if (P.Kind == FArenaParticleParams::EKind::Ray)
		{
			Start = Velocity = Pt.Acceleration = FVector::ZeroVector;
		}
	}
	FQuat Turn = FQuat::Identity;
	switch (P.Turn)
	{
	case FArenaParticleParams::ETurn::Actor: Turn = Frame.GetRotation() * P.RotationOffset; break;
	case FArenaParticleParams::ETurn::Offset: Turn = P.RotationOffset; break;
	case FArenaParticleParams::ETurn::Normal: Turn = P.RotationNormal.Rotation().Quaternion(); break;
	default: break;
	}
	FVector Origin = P.Space == FArenaParticleParams::ESpace::Independent ? Frame.GetLocation() : FVector::ZeroVector;
	if (const USkeletalMeshComponent* Mesh = P.bOnBones ? E.Skeleton.Get() : nullptr; Mesh && Mesh->GetNumBones() > 1)
	{
		// (measured: every bone is as likely as any other, and the last one never comes)
		const int32 Last = Mesh->GetNumBones() - 1;
		Pt.Bone = FMath::Clamp(int32(RandRange(Rng, P.BoneRange) * Last), 0, Last - 1);
		const FVector BoneAt = GetBonePlace(E, *Mesh, Pt.Bone);
		if (ArenaRagdoll::IsLimp(*Mesh))
		{
			Origin = bRelative ? Frame.InverseTransformPosition(BoneAt) : BoneAt;
		}
		else
		{
			Origin += Turn.RotateVector(BoneAt);
		}
	}
	Start = Turn.RotateVector(Start);
	Velocity = Turn.RotateVector(Velocity);
	// (with relative coordinates the direction is the other way round, for all three)
	const FVector Outwards = Start.GetSafeNormal() * (bRelative ? -1.0 : 1.0);
	switch (P.Aim)
	{
	case FArenaParticleParams::EAim::StartAndOwner: Velocity *= Outwards; break;
	case FArenaParticleParams::EAim::OwnerAndStart: Velocity *= -Outwards; break;
	case FArenaParticleParams::EAim::Radial: Velocity -= Outwards * RandRange(Rng, P.StartVelocityRadialRange); break;
	default: break;
	}
	Pt.Location = Origin + Start;
	Pt.Velocity = Velocity;
	Pt.Center = Origin + RandIn(Rng, P.RevolutionCenterMin, P.RevolutionCenterMax);

	// what it takes from a particle of another emitter
	E.Followed += P.LocationFrom >= 0 || P.VelocityFrom >= 0 ? 1 : 0;
	const auto Other = [this, &E](int32 Index, bool& bLocal) -> const FArenaParticle*
	{
		const FEmitterState* From = Emitters.IsValidIndex(Index) ? &Emitters[Index] : nullptr;
		const int32 Num = From ? FMath::Min(From->Spawned, From->Particles.Num()) : 0;
		bLocal = From && From->P.Space == FArenaParticleParams::ESpace::Relative;
		return Num > 0 ? &From->Particles[E.Followed % Num] : nullptr;
	};
	bool bLocal = false;
	if (const FArenaParticle* From = P.LocationFrom >= 0 ? Other(P.LocationFrom, bLocal) : nullptr)
	{
		const FVector Offset = bLocal ? Frame.GetRotation().RotateVector(From->Location) : From->Location - Frame.GetLocation();
		Pt.Location += bRelative ? Frame.GetRotation().UnrotateVector(Offset) : Offset;
	}
	if (const FArenaParticle* From = P.VelocityFrom >= 0 ? Other(P.VelocityFrom, bLocal) : nullptr)
	{
		const FVector Taken = bLocal == bRelative ? From->Velocity : bRelative ? Frame.GetRotation().UnrotateVector(From->Velocity) : Frame.GetRotation().RotateVector(From->Velocity);
		Pt.Velocity += Taken * RandIn(Rng, P.VelocityFromMin, P.VelocityFromMax);
	}

	Pt.VelocityLoss = RandIn(Rng, P.VelocityLossMin, P.VelocityLossMax);
	if (P.bTurnVelocityLoss)
	{
		Pt.VelocityLoss = Turn.RotateVector(Pt.VelocityLoss);
	}
	Pt.Revolution = FVector::ZeroVector; // (none yet in the step it starts in)
	Pt.StartSize = RandIn(Rng, P.StartSizeMin, P.StartSizeMax);
	if (P.bUniformSize)
	{
		Pt.StartSize = FVector(Pt.StartSize.X);
	}
	Pt.Life = FMath::Max(0.01f, RandRange(Rng, P.LifetimeRange));
	Pt.Spin = Pt.SpinRate = FVector::ZeroVector;
	if (P.bSpinParticles)
	{
		Pt.Spin = RandIn(Rng, P.StartSpinMin, P.StartSpinMax);
		Pt.SpinRate = RandIn(Rng, P.SpinsPerSecondMin, P.SpinsPerSecondMax);
		for (int32 i = 0; i < 3; ++i)
		{
			Pt.SpinRate[i] *= Rng.FRand() < P.SpinCCWorCW[i] ? -1.0 : 1.0;
		}
	}
	if (P.Old && P.Kind == FArenaParticleParams::EKind::Mesh)
	{
		const FRotator Stand = bRelative ? FRotator::ZeroRotator : GetActorRotation();
		Pt.Spin = P.Old->bRandomTurn ? RandIn(Rng, FVector::ZeroVector, bRelative ? FVector::UpVector : FVector::OneVector) : FVector(Stand.Yaw, Stand.Pitch, Stand.Roll) / 360.0;
		Pt.SpinRate = FVector(0.0, 0.0, -Pt.SpinRate.X);
	}
	int32 FirstFrame, NumFrames;
	FramesOf(P, FirstFrame, NumFrames);
	Pt.Frame = P.bUseRandomSubdivision ? FirstFrame + Rng.RandHelper(NumFrames) : FirstFrame;

	Pt.BeamActor = NAME_None;
	Pt.BeamNoise.Reset();
	if (P.Kind == FArenaParticleParams::EKind::Beam)
	{
		const FArenaParticleParams::FEndPoint* Point = P.BeamEndPoints.Num() > 0 ? &P.BeamEndPoints[0] : nullptr;
		float Weights = 0.f;
		for (const FArenaParticleParams::FEndPoint& X : P.BeamEndPoints)
		{
			// (each with its share of the weights so far replaces the one before)
			Weights += X.Weight;
			Point = X.Weight > 0.f && Rng.FRand() * Weights < X.Weight ? &X : Point;
		}
		const FVector Offset = Point ? RandIn(Rng, Point->Min, Point->Max) : FVector::ZeroVector;
		switch (P.BeamEnd)
		{
		case FArenaParticleParams::EBeamEnd::Velocity:
			Pt.BeamEnd = Pt.Location + Pt.Velocity * Pt.Life;
			break;
		case FArenaParticleParams::EBeamEnd::Distance:
			Pt.BeamEnd = Pt.Location + Pt.Velocity.GetSafeNormal() * RandRange(Rng, P.BeamDistanceRange);
			break;
		case FArenaParticleParams::EBeamEnd::DynamicDistance:
			Pt.BeamEnd = Pt.Velocity.GetSafeNormal(); // (its length is what BeamDistanceRange is while it shows)
			break;
		case FArenaParticleParams::EBeamEnd::Actor:
			Pt.BeamActor = Point ? Point->Actor : NAME_None;
			Pt.BeamEnd = Pt.BeamActor.IsNone() ? Pt.Location + Offset : Offset;
			break;
		case FArenaParticleParams::EBeamEnd::Absolute:
			Pt.BeamEnd = bRelative ? Frame.InverseTransformPositionNoScale(Offset) : Offset;
			break;
		case FArenaParticleParams::EBeamEnd::Trace:
		{
			const FVector From = bRelative ? Frame.TransformPositionNoScale(Pt.Location) : Pt.Location;
			const FVector To = From + (bRelative ? Frame.TransformVectorNoScale(Offset) : Offset);
			FHitResult Hit;
			const FVector End = GetWorld()->LineTraceSingleByObjectType(Hit, From, To, ECC_WorldStatic) ? FVector(Hit.ImpactPoint) : To;
			Pt.BeamEnd = bRelative ? Frame.InverseTransformPositionNoScale(End) : End;
			break;
		}
		default:
			Pt.BeamEnd = Pt.Location + Offset;
			break;
		}
		// noise: a coarse line, and on it the points of the beam
		const int32 Num = FMath::Max(2, FMath::Max(P.HighFrequencyPoints, P.HighNoiseMin == P.HighNoiseMax && P.HighNoiseMin.IsZero() ? P.LowFrequencyPoints : 0));
		const bool bLow = !P.LowNoiseMin.IsZero() || !P.LowNoiseMax.IsZero(), bHigh = !P.HighNoiseMin.IsZero() || !P.HighNoiseMax.IsZero();
		if (bLow || bHigh)
		{
			TArray<FVector, TInlineAllocator<16>> Low;
			for (int32 i = 0; i < FMath::Max(2, P.LowFrequencyPoints); ++i)
			{
				Low.Add(i == 0 || !bLow ? FVector::ZeroVector : RandIn(Rng, P.LowNoiseMin, P.LowNoiseMax));
			}
			for (int32 i = 0; i < Num; ++i)
			{
				const double At = double(i) / (Num - 1) * (Low.Num() - 1);
				const int32 Before = FMath::Min(int32(At), Low.Num() - 2);
				Pt.BeamNoise.Add(FVector3f(FMath::Lerp(Low[Before], Low[Before + 1], At - Before) + (i == 0 || !bHigh ? FVector::ZeroVector : RandIn(Rng, P.HighNoiseMin, P.HighNoiseMax))));
			}
		}
		Pt.Velocity = FVector::ZeroVector;
	}
	Pt.bAlive = true;
	Pt.bLies = Pt.bWillHit = false;
	Pt.FreeUntil = 0.f;
	Pt.Hits = 0;
	Pt.LastHit = P.MaxHits.GetMax() > 0.0 ? FMath::Max(1, FMath::RoundToInt(RandRange(Rng, P.MaxHits))) : 0;
	Pt.Age = P.Old ? -RandRange(Rng, P.Old->Delay) : FMath::Min(Age, Pt.Life * 0.99f);
	MoveParticle(E, Pt, Pt.Age, E.Step);
	Pt.Revolution = P.bUseRevolution ? RandIn(Rng, P.RevolutionsMin, P.RevolutionsMax) * UE_DOUBLE_TWO_PI : FVector::ZeroVector;
	if (P.Kind == FArenaParticleParams::EKind::Trail)
	{
		Pt.TrailFrom = Place;
		BeginTrail(E, Pt, Place);
	}
}

FVector AArenaEmitter::GetTrailHead(const FEmitterState& E, const FArenaParticle& Pt, const FVector& Place) const
{
	return E.P.Space == FArenaParticleParams::ESpace::Relative ? Place + GetActorQuat().RotateVector(Pt.Location) : Pt.Location + (E.P.bTrailFollows ? Place - Pt.TrailFrom : FVector::ZeroVector);
}

void AArenaEmitter::BeginTrail(const FEmitterState& E, FArenaParticle& Pt, const FVector& Place)
{
	Pt.TrailEnd = GetTrailHead(E, Pt, Place);
	Pt.TrailShare = Rng.FRand();
	Pt.bTrailWorn = false;
	Pt.Trail.Reset();
	Pt.Trail.Add({ Pt.TrailEnd, ArenaEmittersLocal::ToneOf(E.P, Pt), float(ArenaEmittersLocal::SizeOf(E.P, Pt).X), Pt.Age, Rng.FRand() });
}

void AArenaEmitter::ResetTrail(int32 Index)
{
	if (!Emitters.IsValidIndex(Index) || Emitters[Index].P.Kind != FArenaParticleParams::EKind::Trail)
	{
		return;
	}
	for (FArenaParticle& Pt : Emitters[Index].Particles)
	{
		if (Pt.bAlive)
		{
			BeginTrail(Emitters[Index], Pt, GetActorLocation());
		}
	}
}

bool AArenaEmitter::LayTrail(const FEmitterState& E, FArenaParticle& Pt)
{
	using namespace ArenaEmittersLocal;
	const FArenaParticleParams& P = E.P;
	const FVector Way = GetTrailHead(E, Pt, WayTo) - Pt.TrailEnd;
	const double Length = Way.Size();
	if (Length > P.TrailStep)
	{
		const FVector Step = Way / Length * P.TrailStep;
		const int32 Num = FMath::FloorToInt32(FMath::Min(Length / P.TrailStep, 1.e6));
		for (int32 i = FMath::Max(1, Num - P.TrailPoints + 1); i <= Num; ++i)
		{
			Pt.Trail.Add({ Pt.TrailEnd + Step * i, ToneOf(P, Pt), float(SizeOf(P, Pt).X), Pt.Age, Pt.TrailShare });
			Pt.TrailShare = Rng.FRand();
		}
		Pt.TrailEnd += Step * Num;
	}
	int32 Old = 0;
	while (P.TrailPointLife > 0.f && Old < Pt.Trail.Num() && Pt.Age - Pt.Trail[Old].Born > P.TrailPointLife)
	{
		++Old;
	}
	Pt.bTrailWorn |= Old > 0;
	Pt.Trail.RemoveAt(0, FMath::Max(Old, Pt.Trail.Num() - (P.TrailPoints - 1)), EAllowShrinking::No);
	return !Pt.bTrailWorn || Pt.Trail.Num() > 1 || (E.bActive && !E.bFinished);
}

void AArenaEmitter::MakeBolt(const FArenaParticleParams& P, FArenaParticle& Pt)
{
	// It is halved again and again: each piece from the start on, then each of the new ones, until it has all its bends. A bend is
	// near the middle of its piece and up to mPosDev off along each axis.
	const FArenaParticleParams::FXEmitter& X = *P.Old;
	const auto Point = [](const FVector& Place, float Strip) { return FVector4f(FVector3f(Place), Strip); };
	Pt.Bolt = { Point(FVector::ZeroVector, 0.f), Point(EndPlace.Get(GetActorLocation()) - GetActorLocation(), 0.f) };
	int32 Made = 0;
	while (Made < X.NumBends)
	{
		for (int32 i = 0; i + 1 < Pt.Bolt.Num() && Made < X.NumBends; i += 2, ++Made)
		{
			const FVector Middle = FMath::Lerp(FVector(Pt.Bolt[i]), FVector(Pt.Bolt[i + 1]), Rng.FRandRange(0.4f, 0.6f)) + ArenaEmittersLocal::RandIn(Rng, -X.PlaceSpread, X.PlaceSpread);
			Pt.Bolt.Insert(Point(Middle, Made < X.NumFlares - 1 ? 1.f : 0.f), i + 1);
		}
	}
}

void AArenaEmitter::MoveParticle(const FEmitterState& E, FArenaParticle& Pt, float Dt, float Air) const
{
	const FArenaParticleParams& P = E.P;
	const float Time = FMath::Max(Pt.Age - Dt, 0.f) / Pt.Life; // (when this step began)
	const FVector Scale = P.VelocityScale.IsSet() ? P.VelocityScale.At(Time, FVector::OneVector) : FVector::OneVector;
	if ((Dt <= 0.f && (Air <= 0.f || P.Old)) || P.Kind == FArenaParticleParams::EKind::Beam)
	{
		Pt.Way = Pt.Velocity * Scale + FVector::CrossProduct(Pt.Revolution, Pt.Location - Pt.Center);
		return;
	}
	const FVector Before = Pt.Location;
	for (int32 i = 0; i < 3; ++i)
	{
		double& V = Pt.Velocity[i];
		if (P.Old)
		{
			V += (Pt.Acceleration[i] - FMath::Min(Pt.VelocityLoss[i], 1.0 / Dt) * V) * Dt;
			Pt.Location[i] += V * Dt;
			continue;
		}
		// it moves before the air slows it down, so that it always comes V / Loss far, however long the frames are
		const double Loss = Pt.VelocityLoss[i] * Air;
		const bool bStops = Loss >= 2.0; // (UE2 throws it to and fro, farther and farther)
		V += Pt.Acceleration[i] * Dt;
		Pt.Location[i] += V * Scale[i] * (bStops ? FMath::Min(double(Dt), 1.0 / Pt.VelocityLoss[i]) : double(Dt));
		V *= bStops ? 0.0 : 1.0 - Loss;
		if (P.MaxAbsVelocity[i] > 0.0)
		{
			V = FMath::Clamp(V, -P.MaxAbsVelocity[i], P.MaxAbsVelocity[i]);
		}
	}
	if (!Pt.Revolution.IsZero())
	{
		const FVector Turn = (P.RevolutionScale.IsSet() ? Pt.Revolution * P.RevolutionScale.At(Time, FVector::OneVector) : Pt.Revolution) * Dt;
		const double Angle = Turn.Size();
		if (Angle > 0.0)
		{
			const FVector Axis = Turn / Angle, Arm = Pt.Location - Pt.Center;
			Pt.Location = Pt.Center + Arm * FMath::Cos(Angle) + FVector::CrossProduct(Axis, Arm) * FMath::Sin(Angle) + Axis * ((Axis | Arm) * (1.0 - FMath::Cos(Angle)));
		}
	}
	Pt.Way = Dt > 0.f ? (Pt.Location - Before) / Dt : Pt.Velocity * Scale;
}

void AArenaEmitter::LookAhead(const FEmitterState& E, FArenaParticle& Pt, const FVector& From, float Dt) const
{
	using namespace ArenaEmittersLocal;
	const FArenaParticleParams& P = E.P;
	// its flight is nearly straight for a while (at most 1 cm and 3 degrees off), if nothing but its acceleration and air
	// resistance turns it
	float Time = Dt;
	FVector To = Pt.Location, Way = Pt.Velocity;
	if (!P.VelocityScale.IsSet() && Pt.Revolution.IsZero() && P.MaxAbsVelocity.IsZero())
	{
		const float Pull = FMath::Max(1.f, float(Pt.Acceleration.GetAbsMax()));
		Time = FMath::Clamp(FMath::Min(FMath::Sqrt(8.f / Pull), 0.05f * float(Pt.Velocity.Size()) / Pull), Dt, FMath::Max(Dt, HitTestTime));
		for (int32 i = 0; i < 3 && Time > Dt; ++i)
		{
			// (the sum of the steps of MoveParticle, the first of which it has just made)
			const double Loss = Pt.VelocityLoss[i], A = Pt.Acceleration[i], V = Pt.Way[i], Rest = FMath::Pow(FMath::Max(0.0, 1.0 - Loss * Dt), double(Time) / Dt);
			const bool bLoses = FMath::Abs(Loss) > 0.01;
			To[i] = From[i] + (bLoses ? A / Loss * Time + (V - A / Loss) * (1.0 - Rest) / Loss : V * Time + 0.5 * A * Time * (Time - Dt));
			Way[i] = bLoses ? A / Loss + (V - A / Loss) * Rest : V + A * Time;
		}
	}
	Pt.FreeUntil = Pt.Age - Dt + Time;
	Pt.bWillHit = false;
	Pt.HitWay = (To - From).GetSafeNormal();
	if (Pt.HitWay.IsZero())
	{
		return;
	}
	// the line runs ahead of it by its size
	const FVector Ahead = Way.GetSafeNormal() * P.Extent * SizeOf(P, Pt).X * (P.Kind == FArenaParticleParams::EKind::Mesh ? E.MeshExtent : FVector(S));
	const FVector End = To + Ahead, Line = (End - From).GetSafeNormal();
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaParticle), false, this);
	FCollisionResponseParams Solid(ECR_Ignore);
	Solid.CollisionResponse.SetResponse(ECC_WorldStatic, ECR_Block);
	Solid.CollisionResponse.SetResponse(ECC_WorldDynamic, ECR_Block);
	FHitResult Hit;
	if (GetWorld()->LineTraceSingleByChannel(Hit, From, End, ECC_Weapon, Query, Solid) && !Hit.bStartPenetrating)
	{
		Pt.bWillHit = true;
		Pt.HitNormal = Hit.ImpactNormal;
		const double Steep = Pt.HitNormal | Line;
		if (Steep > 0.0)
		{
			Pt.HitNormal *= -1.0;
		}
		// static meshes stop it a tenth of the frame's line before the place, the level half a unit before the surface
		const bool bMesh = Hit.GetActor() && Hit.GetActor()->ActorHasTag(TEXT("ArenaMapMesh"));
		const double Back = bMesh ? 0.1 * (FVector::Dist(From, To) * Dt / Time + Ahead.Size()) : 0.5 * S / FMath::Max(0.1, FMath::Abs(Steep));
		Pt.HitFrom = Hit.Location - Ahead;
		Pt.HitPlace = Pt.HitFrom - Line * Back;
	}
}

bool AArenaEmitter::Collide(FEmitterState& E, FArenaParticle& Pt, const FVector& Before, float Dt)
{
	using namespace ArenaEmittersLocal;
	const FArenaParticleParams& P = E.P;
	FVector Place = FVector::ZeroVector, Normal = FVector::ZeroVector;
	for (const FPlane& Plane : P.CollisionPlanes)
	{
		const double From = Plane.PlaneDot(Before), To = Plane.PlaneDot(Pt.Location);
		if (From > 0.0 && To <= 0.0)
		{
			Normal = Plane.GetNormal();
			Place = FMath::Lerp(Before, Pt.Location, From / (From - To)) + Normal * 0.02;
			Pt.bWillHit = Pt.bLies = false;
			break;
		}
	}
	if (P.bCollides && Normal.IsZero())
	{
		if (Pt.Age > Pt.FreeUntil && !Pt.bWillHit)
		{
			LookAhead(E, Pt, Before, Dt);
		}
		if (Pt.bWillHit && ((Pt.Location - Pt.HitFrom) | Pt.HitWay) >= 0.0)
		{
			Place = Pt.HitPlace;
			Normal = Pt.HitNormal;
		}
	}
	if (Normal.IsZero())
	{
		return true;
	}
	Pt.FreeUntil = 0.f;
	Pt.Location = Place;
	Pt.Velocity = (Pt.Velocity - Pt.Acceleration * (0.5 * Dt)).MirrorByVector(Normal) * RandIn(Rng, P.DampingMin, P.DampingMax);
	Pt.Way = Pt.Velocity;
	if (P.bDampSpin)
	{
		// (its angle is the rate x its age, so it jumps)
		Pt.SpinRate *= RandIn(Rng, P.SpinDampingMin, P.SpinDampingMax);
	}
	++Pt.Hits;
	if (P.NumHitStarts > 0 && Emitters.IsValidIndex(P.HitStarts))
	{
		FEmitterState& Other = Emitters[P.HitStarts];
		if (Other.P.MaxParticles > 0 && Other.bActive)
		{
			Other.Particles.SetNum(Other.P.MaxParticles);
			const FVector Speed = Normal * RandIn(Rng, P.HitVelocityMin, P.HitVelocityMax);
			for (int32 i = 0; i < P.NumHitStarts; ++i)
			{
				FArenaParticle& New = Other.Particles[Other.Spawned++ % Other.P.MaxParticles];
				SpawnParticle(Other, New, 0.f, GetActorLocation());
				const bool bRelative = Other.P.Space == FArenaParticleParams::ESpace::Relative;
				const FVector Away = Place - (Other.P.Space == FArenaParticleParams::ESpace::Absolute ? FVector::ZeroVector : GetActorLocation());
				New.Location += bRelative ? GetActorQuat().UnrotateVector(Away) : Away;
				New.Center += bRelative ? GetActorQuat().UnrotateVector(Away) : Away;
				New.Velocity += bRelative ? GetActorQuat().UnrotateVector(Speed) : Speed;
			}
			Other.bFinished = false;
		}
	}
	// what only trembles on the ground hits the same place again and again, which needs no looking
	const double Press = -(Pt.Acceleration | Normal), Up = Pt.Velocity | Normal;
	if (Pt.bWillHit && !Pt.bLies && Press > 0.0 && Up * Up < 2.0 * Press && (Pt.Velocity - Normal * Up).SizeSquared() < 16.0 && (Pt.Acceleration + Normal * Press).Size() < 0.1 * Press)
	{
		Pt.bLies = true;
		Pt.HitFrom = Place - Normal * FMath::Max(0.1, (Place - Pt.HitFrom) | Normal);
		Pt.HitWay = -Normal;
	}
	Pt.bWillHit = Pt.bLies;
	return Pt.LastHit <= 0 || Pt.Hits < Pt.LastHit;
}

FVector AArenaEmitter::GetBonePlace(const FEmitterState& E, const USkeletalMeshComponent& Mesh, int32 Bone) const
{
	if (ArenaRagdoll::IsLimp(Mesh))
	{
		return Mesh.GetBoneTransform(Bone).GetLocation();
	}
	return ArenaRuntimeSkeletal::ToRawSpace(Mesh.GetSkeletalMeshAsset(), Mesh.GetBoneTransform(Bone, FTransform::Identity).GetLocation()) * E.P.BoneScale * ArenaUE2World::Scale;
}

void AArenaEmitter::FollowBones(FEmitterState& E) const
{
	const USkeletalMeshComponent* const Mesh = E.Skeleton.Get();
	const int32 Num = Mesh ? Mesh->GetNumBones() : 0;
	const bool bKnown = Num > 0 && E.BonePlaces.Num() == Num;
	TArray<FVector> Now;
	Now.Reserve(Num);
	for (int32 i = 0; i < Num; ++i)
	{
		Now.Add(GetBonePlace(E, *Mesh, i));
	}
	for (FArenaParticle& Pt : E.Particles)
	{
		if (bKnown && Pt.bAlive && Now.IsValidIndex(Pt.Bone))
		{
			Pt.Location += Now[Pt.Bone] - E.BonePlaces[Pt.Bone];
		}
	}
	E.BonePlaces = MoveTemp(Now);
}

void AArenaEmitter::Simulate(FEmitterState& E, float Dt)
{
	if (E.P.bFollowsBones)
	{
		FollowBones(E);
	}
	const FArenaParticleParams& P = E.P;
	if (E.Particles.Num() != P.MaxParticles)
	{
		E.Particles.SetNum(P.MaxParticles);
	}
	E.Step = Dt;
	if (P.Old)
	{
		SimulateOld(E, Dt);
		return;
	}
	const bool bRuns = E.bActive && !E.bFinished;
	int32 Alive = 0;
	for (FArenaParticle& Pt : E.Particles)
	{
		if (!Pt.bAlive)
		{
			continue;
		}
		Pt.Age += Dt;
		if (Pt.Age >= Pt.Life)
		{
			// RespawnDeadParticles: it starts again at once (a long step of a warm-up takes several lives)
			Pt.bAlive = false;
			if (!P.bRespawnDeadParticles || !bRuns)
			{
				continue;
			}
			SpawnParticle(E, Pt, Pt.Life > 0.f ? FMath::Min(FMath::Fmod(Pt.Age, Pt.Life), Dt) : 0.f, WayTo);
		}
		else
		{
			const FVector Before = Pt.Location;
			MoveParticle(E, Pt, Dt, Dt);
			if (P.CanHit() && !Collide(E, Pt, Before, Dt))
			{
				Pt.bAlive = false;
				if (!P.bRespawnDeadParticles || !bRuns)
				{
					continue;
				}
				SpawnParticle(E, Pt, 0.f, WayTo);
			}
			if (P.Kind == FArenaParticleParams::EKind::Trail && !LayTrail(E, Pt))
			{
				Pt.bAlive = false;
				continue;
			}
		}
		++Alive;
	}
	if (!bRuns || P.MaxParticles <= 0)
	{
		return;
	}
	if (E.Delay > 0.f)
	{
		E.Delay -= Dt;
		if (E.Delay > 0.f)
		{
			return;
		}
		Dt = -E.Delay;
	}
	// the first MaxParticles, then ParticlesPerSecond in place of the oldest
	const bool bFirst = E.Spawned < P.MaxParticles;
	const float Rate = bFirst ? P.GetFirstRate() : P.ParticlesPerSecond;
	if (E.OnTrigger > 0 && P.TriggerSpawnRate > 0.f)
	{
		E.SpawnAccum += P.TriggerSpawnRate * Dt;
		const int32 Due = FMath::Min(int32(E.SpawnAccum), E.OnTrigger);
		E.OnTrigger -= Due;
		E.SpawnAccum -= Due;
		for (int32 i = 0; i < Due; ++i)
		{
			SpawnParticle(E, E.Particles[E.Spawned++ % P.MaxParticles], FMath::Min((E.SpawnAccum + Due - 1 - i) / P.TriggerSpawnRate, Dt), GetPlaceOnWay(i, Due));
		}
		return;
	}
	if (Rate <= 0.f)
	{
		E.SpawnAccum = 0.f;
		if (!bFirst && !P.bRespawnDeadParticles && Alive == 0)
		{
			E.bFinished = true;
			if (P.bAutoReset)
			{
				ResetEmitter(E);
				E.Delay += ArenaEmittersLocal::RandRange(Rng, P.AutoResetTimeRange);
			}
		}
		return;
	}
	E.SpawnAccum += Rate * Dt;
	const int32 Due = FMath::Min(int32(E.SpawnAccum), bFirst ? P.MaxParticles - E.Spawned : P.MaxParticles);
	const float Rest = E.SpawnAccum - Due;
	E.SpawnAccum = bFirst && E.Spawned + Due >= P.MaxParticles ? 0.f : Rest;
	for (int32 i = 0; i < Due; ++i)
	{
		FArenaParticle& Pt = E.Particles[E.Spawned++ % P.MaxParticles];
		const FVector From = GetPlaceOnWay(i, Due);
		const float Age = FMath::Min((Rest + Due - 1 - i) / Rate, Dt);
		SpawnParticle(E, Pt, Age, From);
		if (Age > Pt.Life)
		{
			// gone in the very step it was born in (one of a warm-up is longer than some lives): the next one is a whole step older
			Pt.bAlive = false;
			if (P.bRespawnDeadParticles)
			{
				SpawnParticle(E, Pt, FMath::Fmod(Age + Dt, Pt.Life), From);
			}
		}
	}
}

void AArenaEmitter::SimulateOld(FEmitterState& E, float Dt)
{
	using namespace ArenaEmittersLocal;
	const FArenaParticleParams& P = E.P;
	const FArenaParticleParams::FXEmitter& X = *P.Old;
	const bool bRay = P.Kind == FArenaParticleParams::EKind::Ray;
	int32 Alive = 0;
	for (FArenaParticle& Pt : E.Particles)
	{
		if (Pt.bAlive)
		{
			Pt.Age += E.bEndless && X.Fade == FArenaParticleParams::FXEmitter::EFade::None ? 0.f : Dt;
			Pt.bAlive = (Pt.Age < Pt.Life && SizeOf(P, Pt).X > 0.0) || E.bEndless;
			const float Way = Pt.bAlive ? FMath::Min(Pt.Age, Dt) : 0.f;
			MoveParticle(E, Pt, Way, Way);
			Alive += Pt.bAlive ? 1 : 0;
		}
	}
	if (!E.bActive || ((bRay || P.Kind == FArenaParticleParams::EKind::Bolt) && !EndPlace))
	{
		return;
	}
	if (bRay)
	{
		E.Wave = FMath::Frac(E.Wave + X.WaveSpeed * Dt);
		E.Turn = FMath::Frac(E.Turn + X.Turns * Dt);
	}
	if (X.OnTime.GetMax() > 0.0 || X.OffTime.GetMax() > 0.0)
	{
		E.PauseTime -= Dt;
		if (E.PauseTime <= 0.f)
		{
			E.bPaused = !E.bPaused;
			E.PauseTime = RandRange(Rng, E.bPaused ? X.OffTime : X.OnTime);
		}
	}
	if (X.bRegen && !E.bPaused && !bRay)
	{
		E.SpawnAccum += RandRange(Rng, X.Rate) * Dt;
	}
	const int32 Num = FMath::Min(E.Particles.Num() - Alive, E.Burst + int32(E.SpawnAccum));
	for (int32 i = 0, New = 0; New < Num; ++i)
	{
		if (!E.Particles[i].bAlive)
		{
			SpawnParticle(E, E.Particles[i], 0.f, GetPlaceOnWay(New++, Num));
			E.Particles[i].Birth = E.Spawned++;
			E.bEndless = bRay && X.bRegen;
		}
	}
	Alive += Num;
	E.SpawnAccum -= FMath::Max(Num - E.Burst, 0);
	E.Burst = 0;
	E.SpawnAccum = FMath::Min(E.SpawnAccum, 1.f);
	E.bFinished = !X.bRegen && Alive == 0;
}

void AArenaEmitter::Burst(int32 Num)
{
	for (FEmitterState& E : Emitters)
	{
		E.Burst += E.P.Old ? Num : 0;
		E.bFinished &= !E.P.Old;
	}
}

void AArenaEmitter::SetDrawnWith(const UMeshComponent& Mesh)
{
	if (DrawnWith == &Mesh)
	{
		return;
	}
	DrawnWith = &Mesh;
	if (UArenaDrawOrder* Order = UArenaDrawOrder::Get(this))
	{
		for (UPrimitiveComponent* Comp : ParticleComps)
		{
			Order->AddCarried(Mesh, *Comp);
		}
		for (UPrimitiveComponent* Comp : MeshParticleComps)
		{
			Order->AddCarried(Mesh, *Comp);
		}
	}
}

void AArenaEmitter::SetOnBone(const UMeshComponent& Mesh)
{
	SetCarrier(&Mesh);
	const UMeshComponent* Whole = &Mesh;
	while (const UMeshComponent* Next = Whole->GetAttachSocketName().IsNone() ? nullptr : Cast<UMeshComponent>(Whole->GetAttachParent()))
	{
		Whole = Next;
	}
	SetDrawnWith(*Whole);
}

bool AArenaEmitter::IsDone() const
{
	return !HasParticles() && !Emitters.ContainsByPredicate([](const FEmitterState& E) { return E.bActive && !E.bFinished; });
}

void AArenaEmitter::Kill()
{
	bAutoReset = false;
	float Longest = 0.1f;
	for (FEmitterState& E : Emitters)
	{
		E.bFinished = true;
		E.P.bAutoReset = false;
		if (E.P.Old)
		{
			E.P.Old->bRegen = E.bEndless = false;
			E.Burst = 0;
		}
		// (a ribbon is gone with its last points, however long its particle would live)
		const float Life = E.P.GetLongestLife();
		Longest = FMath::Max(Longest, E.P.Kind == FArenaParticleParams::EKind::Trail && E.P.TrailPointLife > 0.f ? FMath::Min(Life, E.P.TrailPointLife + 0.1f) : Life);
	}
	SetLifeSpan(Longest);
}

void AArenaEmitter::Hide(FEmitterState& E)
{
	E.Now.Init();
	if (E.Comp)
	{
		E.Comp->SetParticles({}, {}, {}, {}, {});
	}
	for (const FMeshParticle& M : E.Meshes)
	{
		if (UStaticMeshComponent* C = M.Comp.Get())
		{
			C->SetVisibility(false);
		}
	}
}

void AArenaEmitter::DrawMeshes(FEmitterState& E)
{
	using namespace ArenaEmittersLocal;
	const FArenaParticleParams& P = E.P;
	const bool bRelative = P.Space == FArenaParticleParams::ESpace::Relative;
	const FTransform Frame(GetActorQuat(), GetActorLocation());
	int32 FirstTile, NumTiles;
	FramesOf(P, FirstTile, NumTiles);
	const UArenaBakedLightSubsystem* Lighting = P.Old && UArenaBakedLightSubsystem::IsActive(this) ? UArenaBakedLightSubsystem::Get(this) : nullptr;
	const FArenaActorLight* Lamps = Lighting && Carrier.IsValid() ? Lighting->GetLightOf(*Carrier) : nullptr;
	E.bSolid = false;
	for (int32 i = 0; i < E.Meshes.Num(); ++i)
	{
		FMeshParticle& M = E.Meshes[i];
		UStaticMeshComponent* C = M.Comp.Get();
		if (!C)
		{
			continue;
		}
		const FArenaParticle* Pt = E.Particles.IsValidIndex(i) && E.Particles[i].bAlive && E.Particles[i].Age >= 0.f ? &E.Particles[i] : nullptr;
		if (!Pt)
		{
			C->SetVisibility(false);
			continue;
		}
		const FVector Turns = Pt->Spin + Pt->SpinRate * Pt->Age;
		const FQuat Own = FRotator(Turns.Y * 360.0, Turns.X * 360.0, Turns.Z * 360.0).Quaternion();
		const FVector Location = bRelative ? Frame.TransformPositionNoScale(Pt->Location) : Pt->Location;
		C->SetWorldTransform(FTransform(bRelative ? Frame.GetRotation() * Own : Own, Eye + (Location - Eye) * Depth, SizeOf(P, *Pt) * Depth));
		for (const auto& [Material, Colors] : M.Colored)
		{
			for (const FName Color : Colors)
			{
				if (Material.IsValid())
				{
					Material->SetVectorParameterValue(Color, ToneOf(P, *Pt));
				}
			}
		}
		if (M.Solid.Num() > 0)
		{
			FLinearColor Tone = ToneOf(P, *Pt);
			if (Lighting)
			{
				Lighting->LightParticle(*C, Tone, Lamps);
				Tone = FLinearColor::White;
			}
			const bool bAlpha = P.Style == FArenaParticleParams::EStyle::AlphaBlend;
			const bool bBlended = (bAlpha && Tone.A < 0.998f) || (!P.Old && !P.bUseMeshBlendMode && (!P.bZWrite || (!bAlpha && P.Style != FArenaParticleParams::EStyle::Regular)));
			for (int32 Slot = 0; Slot < M.Solid.Num(); ++Slot)
			{
				UMaterialInstanceDynamic* Material = (bBlended ? M.Blended : M.Solid)[Slot].Get();
				if (!Material)
				{
					continue;
				}
				if (!P.bUseMeshBlendMode && bBlended)
				{
					Material->SetVectorParameterValue(TEXT("Tint"), Tone); // (M_ArenaParticle*)
				}
				else
				{
					// (the surface materials double it)
					const float Half = (P.bUseMeshBlendMode ? 1.f : 0.5f) * TimesDrawn;
					Material->SetVectorParameterValue(TEXT("ParticleColor"), FLinearColor(Tone.R * Half, Tone.G * Half, Tone.B * Half, bAlpha ? Tone.A : 1.f));
				}
				if (P.Old && NumTiles > 1 && E.TileOffsets.IsValidIndex(Slot))
				{
					const int32 Tile = P.bUseRandomSubdivision ? Pt->Frame : FirstTile + FMath::Min(int32(Pt->Age / Pt->Life * NumTiles), NumTiles - 1);
					const FLinearColor Place(float(Tile % P.TextureUSubdivisions) / P.TextureUSubdivisions, float(Tile / P.TextureUSubdivisions) / P.TextureVSubdivisions, 0.f, 0.f);
					Material->SetVectorParameterValue(TEXT("UVOffsetPan"), E.TileOffsets[Slot] + Place);
				}
				if (bBlended != M.bBlended)
				{
					C->SetMaterial(Slot, Material);
				}
			}
			M.bBlended = bBlended;
		}
		C->SetVisibility(!bInSolid && !bFar);
		M.bSolid = false;
		for (int32 Slot = 0; Slot < C->GetNumMaterials() && !M.bSolid; ++Slot)
		{
			const UMaterialInterface* Material = C->GetMaterial(Slot);
			M.bSolid = Material && !IsTranslucentBlendMode(Material->GetBlendMode());
		}
		E.bSolid |= M.bSolid;
		E.Now += P.Old ? AArenaSkybox::GetPlacedBounds(*C).GetBox() : FBox::BuildAABB(C->GetComponentLocation(), FVector(E.MeshEdge * C->GetComponentScale().GetAbsMax()));
	}
}

void AArenaEmitter::DrawBolt(const FArenaParticleParams& P, const FArenaParticle& Pt, const FColor& Color, TArray<UArenaParticleComponent::FDrawParticle>& Quads, FBox& Bounds) const
{
	using EFacing = UArenaParticleComponent::EFacing;
	const FArenaParticleParams::FXEmitter& X = *P.Old;
	const double Width = Pt.StartSize.X * ArenaUE2World::Scale;
	const FVector3f Base(GetActorLocation());
	// each piece shows a tenth of the upper half of the texture, on three strips whose sides are the actor's own axes
	const FVector3f Sides[3] = { FVector3f(GetActorForwardVector()), FVector3f(GetActorRightVector()), FVector3f(GetActorUpVector()) };
	const auto Strip = [&](const FVector3f& From, const FVector3f& Way, int32 Tenth)
	{
		UArenaParticleComponent::FDrawParticle D;
		D.Facing = EFacing::Fixed;
		D.Location = Base + From + Way * 0.5f;
		D.U = Way * 0.5f;
		D.Size = FVector2f(1.f, float(Width));
		D.Color = Color;
		D.UV = D.NextUV = FVector4f((Tenth % 10) * 0.1f, 0.5f, (Tenth % 10 + 1) * 0.1f, 0.f);
		for (const FVector3f& Side : Sides)
		{
			D.V = Side;
			Quads.Add(D);
		}
	};
	const FVector3f Last(Pt.Bolt.Last());
	for (int32 i = 0; i < Pt.Bolt.Num(); ++i)
	{
		const FVector3f Here(Pt.Bolt[i]);
		Bounds += FBox::BuildAABB(FVector(Base + Here), FVector(Width));
		if (i + 1 < Pt.Bolt.Num())
		{
			Strip(Here, FVector3f(Pt.Bolt[i + 1]) - Here, i);
		}
		if (Pt.Bolt[i].W > 0.f)
		{
			Strip(Here, (Last - Here).GetSafeNormal() * ArenaUE2World::Scale, 0);
		}
	}
	// the lower half is the flare
	UArenaParticleComponent::FDrawParticle Flare;
	Flare.Color = Color;
	Flare.Angle = UE_PI * 0.25f;
	Flare.UV = Flare.NextUV = FVector4f(0.f, 1.f, 1.f, 0.5f);
	for (int32 i = 0; i < 2; ++i)
	{
		Flare.Location = i == 0 ? Base : Base + Last;
		Flare.Size = FVector2f(X.Flares[i], X.Flares[i]);
		Bounds += FBox::BuildAABB(FVector(Flare.Location), FVector(X.Flares[i] * UE_SQRT_2));
		for (int32 k = 0; k < X.NumFlares && X.Flares[i] > 0.f; ++k)
		{
			Quads.Add(Flare);
		}
	}
}

namespace ArenaEmittersLocal
{
	/** Sets the texture coordinates of each piece of a strip; Steps: how its skin moves them. */
	void SetStripUV(UArenaParticleComponent::FDrawStrip& Strip, const FVector2f (&UV)[4], const double (&M)[9])
	{
		for (int32 i = 0; i < 4; ++i)
		{
			Strip.UV[i] = FVector2f(float(UV[i].X * M[0] + UV[i].Y * M[2] + M[4]), float(UV[i].X * M[1] + UV[i].Y * M[3] + M[5]));
		}
	}
}

void AArenaEmitter::DrawTrail(const FEmitterState& E, const FArenaParticle& Pt, TArray<UArenaParticleComponent::FDrawTrail>& Trails, FBox& Bounds) const
{
	using namespace ArenaEmittersLocal;
	using EShade = FArenaParticleParams::ETrailShade;
	const FArenaParticleParams& P = E.P;
	const int32 Num = Pt.Trail.Num() + 1;
	if (Num < (Pt.bTrailWorn ? 3 : 2))
	{
		return;
	}
	UArenaParticleComponent::FDrawTrail& Trail = Trails.AddDefaulted_GetRef();
	Trail.bCrossed = P.bTrailCrossed;
	Trail.Twist = P.TrailTwist;
	Trail.Points.Reserve(Num);
	for (int32 i = 0; i < Num; ++i)
	{
		// the first one is the particle itself
		const FArenaParticle::FTrailPoint* Point = i > 0 ? &Pt.Trail[Num - 1 - i] : nullptr;
		float Share = 1.f;
		switch (P.TrailShade)
		{
		case EShade::RandomOnce: Share = Point ? Point->Share : Pt.TrailShare; break;
		case EShade::Random: Share = FMath::FRand(); break;
		case EShade::Linear: Share = 1.f - float(i) / Num; break;
		case EShade::Life: Share = Point && P.TrailPointLife > 0.f ? FMath::Clamp(1.f - (Pt.Age - Point->Born) / P.TrailPointLife, 0.f, 1.f) : 1.f; break;
		default: break;
		}
		FLinearColor Tone = Point ? Point->Color : ToneOf(P, Pt);
		if (P.Style == FArenaParticleParams::EStyle::AlphaBlend || P.Style == FArenaParticleParams::EStyle::AlphaModulate)
		{
			Tone.A *= Share;
		}
		else
		{
			Tone = FLinearColor(Tone.R * Share, Tone.G * Share, Tone.B * Share, Tone.A);
		}
		const FVector Place = Eye + ((Point ? Point->Location : GetTrailHead(E, Pt, GetActorLocation())) - Eye) * Depth;
		const float HalfWidth = float((Point ? Point->Size : SizeOf(P, Pt).X) * S * Depth);
		Trail.Points.Add({ FVector3f(Place), HalfWidth, ToBytes(Tone) });
		Bounds += FBox::BuildAABB(Place, FVector(HalfWidth));
	}
}

void AArenaEmitter::DrawStream(const FEmitterState& E, TArray<UArenaParticleComponent::FDrawStrip>& Strips, TArray<UArenaParticleComponent::FDrawParticle>& Quads, FBox& Bounds) const
{
	using namespace ArenaEmittersLocal;
	const FArenaParticleParams& P = E.P;
	TArray<const FArenaParticle*, TInlineAllocator<64>> Line;
	for (const FArenaParticle& Pt : E.Particles)
	{
		if (Pt.bAlive && Pt.Age >= 0.f)
		{
			Line.Add(&Pt);
		}
	}
	if (Line.Num() == 0)
	{
		return;
	}
	Line.Sort([](const FArenaParticle& A, const FArenaParticle& B) { return A.Birth > B.Birth; });
	UArenaParticleComponent::FDrawStrip& Strip = Strips.AddDefaulted_GetRef();
	const auto Add = [&](const FVector& Place, const FArenaParticle& Pt, bool bFull)
	{
		const FVector Shown = Eye + (Place - Eye) * Depth;
		const double HalfWidth = SizeOf(P, Pt).X * S * Depth;
		Strip.Points.Add({ FVector3f(Shown), float(HalfWidth), ToBytes(OldToneOf(P, Pt, bFull)) });
		Bounds += FBox::BuildAABB(Shown, FVector(HalfWidth * UE_SQRT_2));
	};
	Add(GetActorLocation(), *Line[0], true);
	for (const FArenaParticle* Pt : Line)
	{
		Add(P.Space == FArenaParticleParams::ESpace::Relative ? GetActorLocation() + GetActorQuat().RotateVector(Pt->Location) : Pt->Location, *Pt, Pt == Line[0]);
	}
	double Move[9];
	ArenaMaterialAnim::Compose(E.TextureSteps, GetWorld()->GetTimeSeconds(), Move);
	SetStripUV(Strip, { FVector2f(0.f, 0.5f), FVector2f(0.f, 0.f), FVector2f(1.f, 0.5f), FVector2f(1.f, 0.f) }, Move);
	if (P.Old->Flare > 0.f)
	{
		// the lower half of the texture, white whatever the particles are
		UArenaParticleComponent::FDrawParticle Flare;
		Flare.Location = Strip.Points[0].Location;
		Flare.Size = FVector2f(P.Old->Flare * float(Depth), P.Old->Flare * float(Depth));
		Flare.Angle = UE_PI * 0.25f;
		Flare.UV = Flare.NextUV = FVector4f(0.f, 1.f, 1.f, 0.5f);
		Bounds += FBox::BuildAABB(FVector(Flare.Location), FVector(Flare.Size.X * UE_SQRT_2));
		Quads.Add(Flare);
	}
}

void AArenaEmitter::DrawRay(const FEmitterState& E, TArray<UArenaParticleComponent::FDrawStrip>& Strips, TArray<UArenaParticleComponent::FDrawMesh>& Meshes, FBox& Bounds) const
{
	using namespace ArenaEmittersLocal;
	const FArenaParticleParams& P = E.P;
	const FArenaParticleParams::FXEmitter& X = *P.Old;
	const FArenaParticle* Pt = E.Particles.FindByPredicate([](const FArenaParticle& A) { return A.bAlive && A.Age >= 0.f; });
	const FVector Start = GetActorLocation(), Whole = EndPlace.Get(Start) - Start;
	const double Length = Whole.Size();
	if (!Pt || Length < 0.01)
	{
		return;
	}
	const FLinearColor Tone = OldToneOf(P, *Pt);
	if (IsInvisible(P, Tone))
	{
		return;
	}
	// its sheets stand along the axes of the world, whatever the actor's rotation is
	const FVector Along = Whole / Length;
	const FVector& Axis = AxisBeside(Along);
	const FVector Side = FVector::CrossProduct(Axis, Along), Across = FVector::CrossProduct(Along, Side); // (shorter than 1 where it runs aslant)
	const double Pieces = X.Piece > 0.f ? FMath::Min(Length / X.Piece, 1000.0) : 1.0;
	const int32 NumPieces = FMath::Max(1, FMath::CeilToInt32(Pieces - 1e-4));
	const auto Joint = [&](double Index, bool bEnd)
	{
		const double Share = X.Bend > 0.f ? X.Bend / (X.Bend + Index) : 0.0;
		FVector Place = bEnd ? Start + Whole : Start + FMath::Lerp(Along, GetActorForwardVector(), Share) * (Length / Pieces * Index);
		if (X.Swing > 0.f)
		{
			const auto Wave = [&](int32 Which, double Waves, double Moves)
			{
				return FMath::Sin(UE_DOUBLE_TWO_PI * (Waves * X.Waves * Index + Moves * E.Wave + E.Phases[Which]));
			};
			const double Swing = X.Swing * FMath::Clamp(FMath::Min(Index, X.bLockEnd ? Pieces - Index : Index) / 3.0, 0.0, 1.0);
			Place += (Across * (Wave(0, 1.0, 1.0) + 0.5 * Wave(1, 4.93, -4.0)) + Side * (Wave(2, 1.23, -1.0) + 0.5 * Wave(3, 4.0, 4.0))) * Swing;
		}
		return Place;
	};
	const double Size = P.StartSizeMin.X; // (script changes it while it shows)
	double Move[9];
	ArenaMaterialAnim::Compose(E.TextureSteps, GetWorld()->GetTimeSeconds(), Move);
	if (E.Piece)
	{
		// a copy of the mesh from each joint on, the last one is not cut. (UE2 inverts a matrix with the sides in it: it is wider
		// where a band is narrower)
		const FVector Scale = X.PieceScale * FVector(1.0, Size, Size) * Depth / FVector(1.0, Side.SizeSquared(), Side.SizeSquared());
		UArenaParticleComponent::FDrawMesh& Copies = Meshes.AddDefaulted_GetRef();
		Copies.Mesh = E.Piece;
		Copies.bTwoSided = E.bTwoSided;
		Copies.Color = ToBytes(FLinearColor(Tone.R, Tone.G, Tone.B, 1.f));
		for (int32 i = 0; i < 6; ++i)
		{
			Copies.Move[i] = float(Move[i]);
		}
		const FBox Box(FBox3f(E.Piece->Positions));
		for (int32 i = 0; i < NumPieces; ++i)
		{
			const FMatrix Place(Along * Scale.X, Across * -Scale.Y, Side * -Scale.Z, Eye + (Joint(i, false) - Eye) * Depth);
			Copies.Places.Add(FMatrix44f(Place));
			Bounds += Box.TransformBy(Place);
		}
		return;
	}
	UArenaParticleComponent::FDrawStrip& Strip = Strips.AddDefaulted_GetRef();
	const float HalfWidth = float(Size * S * Depth);
	for (int32 i = 0; i <= NumPieces; ++i)
	{
		const FVector Place = Eye + (Joint(FMath::Min(double(i), Pieces), i == NumPieces) - Eye) * Depth;
		Strip.Points.Add({ FVector3f(Place), HalfWidth, i == 0 && X.bDarkStart ? FColor::Black : ToBytes(Tone) });
		Bounds += FBox::BuildAABB(Place, FVector(HalfWidth));
	}
	for (int32 i = 0; i < X.NumSheets; ++i)
	{
		const double Angle = UE_DOUBLE_PI * i / X.NumSheets + UE_DOUBLE_TWO_PI * E.Turn;
		Strip.Sides.Add(FVector3f(Side * FMath::Cos(Angle) + Across * FMath::Sin(Angle)));
	}
	Strip.LastShare = float(Pieces - (NumPieces - 1));
	SetStripUV(Strip, { FVector2f(0.f, 0.f), FVector2f(1.f, 0.f), FVector2f(0.f, 1.f), FVector2f(1.f, 1.f) }, Move);
}

void AArenaEmitter::Draw(FEmitterState& E)
{
	using namespace ArenaEmittersLocal;
	using EAxes = FArenaParticleParams::EAxes;
	using EKind = FArenaParticleParams::EKind;
	using EFacing = UArenaParticleComponent::EFacing;
	const FArenaParticleParams& P = E.P;
	E.Now.Init();
	if (P.Kind == EKind::Mesh)
	{
		DrawMeshes(E);
		return;
	}
	if (!E.Comp)
	{
		return;
	}
	TArray<UArenaParticleComponent::FDrawParticle> Quads;
	FBox Bounds(ForceInit);
	if (P.Kind == EKind::Stream || P.Kind == EKind::Ray)
	{
		TArray<UArenaParticleComponent::FDrawStrip> Strips;
		TArray<UArenaParticleComponent::FDrawMesh> Meshes;
		(P.Kind == EKind::Stream ? DrawStream(E, Strips, Quads, Bounds) : DrawRay(E, Strips, Meshes, Bounds));
		E.Now = Bounds;
		E.Comp->SetParticles(MoveTemp(Quads), {}, MoveTemp(Strips), MoveTemp(Meshes));
		return;
	}
	if (P.Kind == EKind::Trail)
	{
		TArray<UArenaParticleComponent::FDrawTrail> Trails;
		for (const FArenaParticle& Pt : E.Particles)
		{
			if (Pt.bAlive)
			{
				DrawTrail(E, Pt, Trails, Bounds);
			}
		}
		E.Now = Bounds;
		E.Comp->SetParticles({}, {}, {}, {}, MoveTemp(Trails));
		return;
	}
	TArray<UArenaParticleComponent::FDrawRibbon> Ribbons;
	(P.Kind == EKind::Beam ? Ribbons.Reserve(E.Particles.Num()) : Quads.Reserve(E.Particles.Num()));
	const bool bRelative = P.Space == FArenaParticleParams::ESpace::Relative;
	const FTransform Frame(GetActorQuat(), GetActorLocation());
	const auto ToWorld = [&](const FVector& V) { return Eye + ((bRelative ? Frame.TransformPositionNoScale(V) : V) - Eye) * Depth; };
	const auto DirToWorld = [&](const FVector& V) { return FVector3f(bRelative ? Frame.TransformVectorNoScale(V) : V); };
	int32 FirstFrame, NumFrames;
	FramesOf(P, FirstFrame, NumFrames);
	for (FArenaParticle& Pt : E.Particles)
	{
		if (!Pt.bAlive || Pt.Age < 0.f)
		{
			Pt.Drawn.Reset();
			continue;
		}
		FLinearColor Tone = ToneOf(P, Pt);
		if (TimesDrawn > 1 && P.Style == FArenaParticleParams::EStyle::Additive)
		{
			Tone = FLinearColor(Tone.R * TimesDrawn, Tone.G * TimesDrawn, Tone.B * TimesDrawn, Tone.A);
		}
		if (IsInvisible(P, Tone))
		{
			continue;
		}
		const float Time = Pt.Age / Pt.Life;
		const FVector Size = SizeOf(P, Pt) * S * Depth;
		const FVector Location = ToWorld(Pt.Location);
		// the frame of its sheet, and the share of the next one
		int32 Frame0 = Pt.Frame, Frame1 = Pt.Frame;
		float Next = 0.f;
		if (NumFrames > 1 && !P.bUseRandomSubdivision)
		{
			const float At = Time * NumFrames;
			int32 Index = int32(At);
			if (P.bUseSubdivisionScale)
			{
				Index = 0;
				for (const float Change : P.SubdivisionScale)
				{
					Index += Change <= Time ? 1 : 0;
				}
			}
			Index = FMath::Clamp(Index, 0, NumFrames - 1);
			Frame0 = Frame1 = FirstFrame + Index;
			if (P.bBlendBetweenSubdivisions && Index < NumFrames - 1)
			{
				++Frame1;
				Next = FMath::Frac(At);
			}
		}
		if (P.Kind == EKind::Bolt)
		{
			DrawBolt(P, Pt, ToBytes(Tone), Quads, Bounds);
			continue;
		}
		if (P.Kind == EKind::Beam)
		{
			FVector End = ToWorld(Pt.BeamEnd);
			if (!Pt.BeamActor.IsNone())
			{
				const UArenaEventSubsystem* Events = UArenaEventSubsystem::Get(this);
				FVector Place;
				if (!Events || !Events->FindPlace(Pt.BeamActor, Place))
				{
					continue;
				}
				End = Place + Pt.BeamEnd;
			}
			if (P.BeamEnd == FArenaParticleParams::EBeamEnd::DynamicDistance)
			{
				End = Location + FVector(DirToWorld(Pt.BeamEnd)) * (P.BeamDistanceRange.X * SizeOf(P, Pt).Y * Depth);
			}
			UArenaParticleComponent::FDrawRibbon& R = Ribbons.AddDefaulted_GetRef();
			const int32 Num = FMath::Max(2, Pt.BeamNoise.Num());
			for (int32 i = 0; i < Num; ++i)
			{
				const FVector Noise = Pt.BeamNoise.IsValidIndex(i) ? FVector(DirToWorld(FVector(Pt.BeamNoise[i]))) : FVector::ZeroVector;
				R.Points.Add(FVector3f(FMath::Lerp(Location, End, double(i) / (Num - 1)) + Noise));
				Bounds += FVector(R.Points.Last());
			}
			R.HalfWidth = float(Size.X);
			R.Sheets = FMath::Max(1, P.RotatingSheets);
			R.Color = ToBytes(Tone);
			R.UV = FVector4f(0.f, 0.f, P.BeamTextureUScale, P.BeamTextureVScale);
			continue;
		}
		UArenaParticleComponent::FDrawParticle D;
		D.Location = FVector3f(Location);
		D.Step = Pt.Drawn ? D.Location - *Pt.Drawn : TOptional<FVector3f>();
		Pt.Drawn = D.Location;
		D.Color = ToBytes(Tone);
		D.UV = FrameUV(P, Frame0);
		D.NextUV = FrameUV(P, Frame1);
		D.Next = Next;
		D.Size = FVector2f(float(Size.X), float(P.bUniformSize || P.Axes == EAxes::None ? Size.X : Size.Y));
		if (P.bScaleXByVelocity || P.bScaleYByVelocity)
		{
			D.Size.Y = float(P.Axes == EAxes::None ? Size.X : Size.Y);
		}
		const float Angle = float((Pt.Spin.X + Pt.SpinRate.X * Pt.Age) * UE_DOUBLE_TWO_PI);
		if (P.Kind == EKind::Line)
		{
			UArenaParticleComponent::FDrawParticle Flare = D;
			Flare.UV = Flare.NextUV = FVector4f(0.f, 1.f, 1.f, 0.5f);
			Flare.Size = FVector2f(1.f, 1.f) * P.Old->Flare * float(Depth);
			Flare.Angle = Angle;
			if (P.Old->Flare > 0.f)
			{
				Quads.Add(Flare);
			}
			const FVector3f Way = DirToWorld(Pt.Way) * P.Old->Trail * float(Depth);
			D.Facing = EFacing::Slanted;
			D.U = Way.GetSafeNormal();
			D.Size = FVector2f(Way.Size() * 0.5f, D.Size.Y);
			D.Location -= Way * 0.5f;
			D.UV = D.NextUV = FVector4f(0.f, 0.5f, 1.f, 0.f);
			UArenaParticleComponent::FDrawParticle Across = D;
			Across.Angle = UE_HALF_PI;
			Quads.Add(Across);
		}
		else if (P.Kind == EKind::Spark)
		{
			// a streak along the way it came
			const float Length = float(P.TimeBetweenSegmentsRange.X + P.TimeBetweenSegmentsRange.Y) * 0.5f;
			const FVector3f Way = DirToWorld(Pt.Way);
			D.Facing = EFacing::Right;
			D.U = Way.GetSafeNormal();
			D.Size = FVector2f(Way.Size() * FMath::Clamp(Length, 0.01f, 0.1f), FMath::Max(1.5f, D.Size.Y * 0.1f));
			D.Location -= D.U * D.Size.X;
		}
		else if (P.Axes != EAxes::None && P.Axes != EAxes::Scale)
		{
			const FVector Along = Pt.Way.GetSafeNormal();
			if (Along.IsZero() && P.Axes != EAxes::Normal)
			{
				continue; // (nothing to turn towards: UE2 draws nothing)
			}
			const FVector &N = P.ProjectionNormal;
			const FVector Flat = P.Axes == EAxes::Forward ? Along : P.Axes == EAxes::Normal && P.Turn == FArenaParticleParams::ETurn::Actor ? GetActorQuat().RotateVector(N) : N;
			if (P.Axes == EAxes::Up || P.Axes == EAxes::Right)
			{
				D.Facing = P.Axes == EAxes::Up ? EFacing::Up : EFacing::Right;
				D.U = DirToWorld(Along);
				D.Angle = Angle;
			}
			else
			{
				FVector U, V;
				switch (P.Axes)
				{
				case EAxes::UpAndNormal:
					U = FVector::CrossProduct(Along, N);
					V = -Along;
					break;
				case EAxes::RightAndNormal:
					U = Along;
					V = FVector::CrossProduct(N, Along);
					break;
				default:
					FlatAxes(Flat, U, V);
					break;
				}
				if (Angle != 0.f)
				{
					U = Turned(U, Flat, Angle);
					V = Turned(V, Flat, Angle);
				}
				D.Facing = EFacing::Fixed;
				D.U = DirToWorld(U);
				D.V = DirToWorld(V);
			}
		}
		else if (P.Old && P.Old->bDisc)
		{
			const FVector N = bRelative || Pt.Velocity.Size() < 0.015 * S ? GetActorForwardVector() : Pt.Velocity.GetSafeNormal();
			const FVector Upright = FMath::Abs(N.Z) > 0.57 ? FVector::RightVector : FVector::UpVector;
			const FVector3f Up((Upright - N * (Upright | N)).GetSafeNormal()), Left(N ^ FVector(Up));
			D.Facing = EFacing::Fixed;
			D.U = Left * FMath::Cos(Angle) - Up * FMath::Sin(Angle);
			D.V = Up * FMath::Cos(Angle) + Left * FMath::Sin(Angle);
		}
		else
		{
			D.Angle = Angle;
		}
		Bounds += FBox::BuildAABB(Location, FVector(FMath::Max(D.Size.X, D.Size.Y) * UE_SQRT_2));
		Quads.Add(D);
	}
	if (Ribbons.Num() > 0)
	{
		Bounds = Bounds.ExpandBy(P.StartSizeMax.X * S);
	}
	E.Now = Bounds;
	E.Comp->SetParticles(MoveTemp(Quads), MoveTemp(Ribbons));
}

void AArenaEmitter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (ArenaEmittersLocal::CVarEmitters.GetValueOnGameThread() == 0)
	{
		for (FEmitterState& E : Emitters)
		{
			if (E.Comp) E.Comp->SetVisibility(false);
		}
		return;
	}
	const double Time = GetWorld()->GetTimeSeconds();
	const bool bSky = Tags.Contains(FName(TEXT("ArenaSkyZone")));
	FBox Box = GetSeenBox();
	// nothing of it is drawn far away (not those of the sky zone)
	bool bNowFar = false;
	if (FVector View; !bSky && !bInView && (CullDistance > 0.f || GetMaxDistance() > 0.f) && ArenaArtFX::GetViewLocation(GetWorld(), View))
	{
		bNowFar = ArenaUE2World::IsTooFar(Box, CullDistance, View, AArenaPlayerCameraManager::GetFOV43(GetWorld()))
			|| (GetMaxDistance() > 0.f && FVector::DistSquared(View, GetActorLocation()) > FMath::Square(GetMaxDistance()));
	}
	if (bNowFar != bFar)
	{
		bFar = bNowFar;
		for (UPrimitiveComponent* Comp : ParticleComps)
		{
			Comp->SetVisibility(!bFar && !bInSolid);
		}
		for (UPrimitiveComponent* Comp : MeshParticleComps)
		{
			Comp->SetVisibility(false); // (Draw shows the living ones again)
		}
	}
	if (bInSolid && !SolidPlace.Equals(GetActorLocation(), 1.0))
	{
		SetInSolid(false); // (it rides on a mover: look again)
	}
	if (!bFar && !bInSolid)
	{
		const AArenaSkybox* Direct = Sky.IsValid() && Sky->IsDirect() ? Sky.Get() : nullptr;
		if (bSky && !Direct) // (a sky zone that is captured now and then does not tell)
		{
			SetSeen(Time);
		}
		else if (ArenaArtFX::IsInView(GetWorld(), Direct ? Box.TransformBy(Direct->GetZoneToWorld()) : Box))
		{
			SetSeen(Time);
		}
	}
	const float Dt = FMath::Min(DeltaSeconds, 0.25f);
	bool bAllFinished = Emitters.Num() > 0;
	const FVector Place = GetActorLocation(), Before = Time - LastTick < DeltaSeconds + 0.1 ? LastPlace : Place;
	LastPlace = Place;
	LastTick = Time;
	const auto Run = [this, &Place](FEmitterState& E, float Seconds, float Step, const FVector& From)
	{
		const int32 Steps = FMath::Clamp(FMath::CeilToInt(Seconds / Step - 0.01f), 1, 2000);
		for (int32 i = 0; i < Steps; ++i)
		{
			WayFrom = FMath::Lerp(From, Place, double(i) / Steps);
			WayTo = FMath::Lerp(From, Place, double(i + 1) / Steps);
			Simulate(E, Seconds / Steps);
		}
	};
	bool bRuns = false;
	for (FEmitterState& E : Emitters)
	{
		const int32 Times = E.Shared ? E.Shared->Owners.Num() : 1;
		if (bPlaced && E.P.SecondsBeforeInactive > 0.f && Time - FMath::Max(LastSeen, E.Shared ? E.Shared->LastSeen : 0.0) > E.P.SecondsBeforeInactive / Times)
		{
			bAllFinished = false;
			continue;
		}
		bRuns = true;
		if (!E.bActive)
		{
			if (E.bDrawn)
			{
				E.bDrawn = false;
				Hide(E);
			}
			continue;
		}
		E.bDrawn = true;
		E.bOffAfterReset = false;
		// (UE2 waits first, then it warms up)
		if (!E.bWarm && E.Delay < Dt)
		{
			E.bWarm = true;
			if (E.P.Old)
			{
				E.Burst += E.P.Old->StartParticles;
				E.bPaused = E.P.Old->bPaused;
			}
			// (only whole steps: 34 of the 56 emitters of the stock classes that ask for a warm-up get none)
			if (const int32 Ticks = FMath::FloorToInt32(E.P.WarmupTime * E.P.GetMeanLife() * E.P.WarmupTicksPerSecond + 1.e-4f); Ticks > 0)
			{
				const float Left = E.Delay, Step = 1.f / E.P.WarmupTicksPerSecond;
				E.Delay = 0.f;
				Run(E, Ticks * Step, FMath::Max(Step, ArenaEmittersLocal::MaxStep), Place);
				E.Delay = Left;
			}
		}
		Run(E, Dt, ArenaEmittersLocal::MaxStep, Before);
		for (int32 i = 1; i < Times; ++i)
		{
			Run(E, Dt, ArenaEmittersLocal::MaxStep, Place);
		}
		Draw(E);
		bAllFinished &= E.bFinished;
	}
	if (!bRuns)
	{
		return;
	}
	Box = GetSeenBox();
	const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(this);
	SetInSolid(!bInView && Zones && Zones->IsInSolid(Box));
	SeenMiddle = Box.GetCenter();
	for (UArenaParticleComponent* Comp : ParticleComps)
	{
		Comp->SetWorldBounds(Box, Box.GetCenter());
		SeenMiddle = Comp->GetMiddle(); // (it only follows larger changes)
	}
	if (GetMeshPriority() == ArenaUE2World::DrawParticles)
	{
		for (UStaticMeshComponent* Comp : MeshParticleComps)
		{
			if (Comp->IsVisible())
			{
				CastChecked<UArenaMapMeshComponent>(Comp)->SetSortPlace(SeenMiddle);
			}
		}
	}
	if (bAutoReset && bAllFinished)
	{
		if (ResetTimer < 0.f)
		{
			ResetTimer = ArenaEmittersLocal::RandRange(Rng, TimeTillResetRange);
		}
		ResetTimer -= Dt;
		if (ResetTimer <= 0.f)
		{
			ResetTimer = -1.f;
			for (FEmitterState& E : Emitters)
			{
				if (!E.P.bDisabled)
				{
					ResetEmitter(E);
				}
			}
		}
	}
}

void AArenaEmitter::SetInSolid(bool bNowInSolid)
{
	if (bNowInSolid == bInSolid)
	{
		return;
	}
	bInSolid = bNowInSolid;
	SolidPlace = GetActorLocation();
	for (UPrimitiveComponent* Comp : ParticleComps)
	{
		Comp->SetVisibility(!bFar && !bInSolid);
	}
	for (UPrimitiveComponent* Comp : MeshParticleComps)
	{
		Comp->SetVisibility(false); // (DrawMeshes shows the living ones again)
	}
}

FBox AArenaEmitter::GetSeenBox() const
{
	FBox Box(ForceInit);
	for (const FEmitterState& E : Emitters)
	{
		Box += E.Now;
		if (E.P.Old)
		{
			Box += FBox::BuildAABB(GetActorLocation(), FVector(E.P.Old->Margin));
		}
	}
	return Box.IsValid ? Box : FBox(GetActorLocation(), GetActorLocation());
}

FBox AArenaEmitter::GetLocalMeshBox() const
{
	FBox Box(ForceInit);
	for (const FEmitterState& E : Emitters)
	{
		if (E.P.Old || E.P.Kind != FArenaParticleParams::EKind::Mesh || E.P.Space != FArenaParticleParams::ESpace::Relative || !E.bDrawn)
		{
			continue;
		}
		for (const FArenaParticle& Pt : E.Particles)
		{
			if (Pt.bAlive && Pt.Age >= 0.f)
			{
				Box += FBox::BuildAABB(Pt.Location, FVector(E.MeshEdge * ArenaEmittersLocal::SizeOf(E.P, Pt).GetAbsMax()));
			}
		}
	}
	return Box;
}

void AArenaEmitter::Trigger(AActor* Other, APawn* EventInstigator)
{
	for (int32 i = 0; i < Emitters.Num(); ++i)
	{
		TriggerEmitter(i);
	}
}

void AArenaEmitter::TriggerEmitter(int32 Index)
{
	if (Emitters.IsValidIndex(Index))
	{
		ForEachOwner(Index, [](AArenaEmitter& Owner, int32 Its) { Owner.TriggerOwn(Its); });
	}
}

void AArenaEmitter::TriggerOwn(int32 Index)
{
	FEmitterState& E = Emitters[Index];
	if (E.P.Old)
	{
		E.bPaused = !E.bPaused;
		return;
	}
	if (E.P.bResetOnTrigger)
	{
		ResetOwn(Index);
	}
	if (E.P.bTriggerDisabled)
	{
		SetEmitterDisabled(Index, !E.P.bDisabled);
	}
	if (E.P.TriggerSpawnRange.GetMax() > 0.0)
	{
		E.OnTrigger += int32(ArenaEmittersLocal::RandRange(Rng, E.P.TriggerSpawnRange));
		E.bFinished = false;
	}
}

void AArenaEmitter::ResetUE2()
{
	for (int32 i = 0; i < Emitters.Num(); ++i)
	{
		if (!Emitters[i].P.Old)
		{
			ResetEmitter(i);
		}
	}
}

void AArenaEmitter::SetNetCounts(int32 Triggers, int32 Resets)
{
	// (NetworkEmitter.PostNetReceive)
	for (; NetTriggers < Triggers; ++NetTriggers)
	{
		Trigger(nullptr, nullptr);
	}
	NetTriggers = Triggers;
	if (NetResets != INDEX_NONE && Resets > NetResets)
	{
		ResetUE2();
	}
	NetResets = Resets;
}

// ---------------------------------------------------------------------------------------------
// AArenaAmbientSound
// ---------------------------------------------------------------------------------------------

AArenaAmbientSound::AArenaAmbientSound()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	PrimaryActorTick.TickInterval = 0.1f;
	Audio = CreateDefaultSubobject<UAudioComponent>(TEXT("Audio"));
	RootComponent = Audio;
	Audio->bAutoActivate = false;
	Audio->bAllowSpatialization = true;
	Audio->bOverrideAttenuation = true;
	SetHidden(true);
}

void AArenaAmbientSound::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	Tag = Desc.Tag;
	const FString Path = Desc.Props.Str(TEXT("AmbientSound"));
	USoundBase* Snd = Path.IsEmpty() ? nullptr : ArenaRuntimeContent::LoadLoopByObjectPath(Path);
	Setup(Snd, float(Desc.Props.Num(TEXT("SoundRadius"), 64.0)), uint8(FMath::Clamp(Desc.Props.Num(TEXT("SoundVolume"), 128.0), 0.0, 255.0)),
		uint8(FMath::Clamp(Desc.Props.Num(TEXT("SoundPitch"), 64.0), 1.0, 255.0)));
}

void AArenaAmbientSound::Play(TWeakObjectPtr<AArenaAmbientSound>& Hum, USceneComponent& At, const FHum& Now)
{
	USoundBase* Sound = Now.Sound.IsEmpty() || Now.Volume == 0 ? nullptr : ArenaRuntimeContent::LoadLoopByObjectPath(Now.Sound);
	AArenaAmbientSound* Has = Hum.Get();
	UWorld* World = At.GetWorld();
	if (!Sound || !World)
	{
		if (Has)
		{
			Has->Destroy();
		}
		Hum = nullptr;
		return;
	}
	if (!Has)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Params.ObjectFlags |= RF_Transient;
		Has = World->SpawnActor<AArenaAmbientSound>(AArenaAmbientSound::StaticClass(), At.GetComponentTransform(), Params);
		Hum = Has;
		if (!Has)
		{
			return;
		}
		Has->AttachToComponent(&At, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
		Has->bHum = true;
	}
	if (Has->Playing == Now)
	{
		return;
	}
	const bool bGoesOn = Has->Playing.Sound == Now.Sound && Has->Playing.Radius == Now.Radius;
	Has->Playing = Now;
	if (!bGoesOn)
	{
		Has->Setup(Sound, Now.Radius, Now.Volume, Now.Pitch, Now.Gain);
		return;
	}
	// (a charge that gets louder and higher)
	Has->SoundVolume = Now.Volume;
	Has->SoundPitch = Now.Pitch;
	Has->Scaling = Now.Gain;
	Has->UpdateLoudness();
	Has->Audio->SetPitchMultiplier(FMath::Clamp(Now.Pitch / 64.f, 0.25f, 4.f));
	Has->RunLoop();
	if (Has->IsOurs() != Has->bOurs)
	{
		Has->Begin();
	}
}

bool AArenaAmbientSound::IsOurs() const
{
	if (Playing.bOurs.IsSet())
	{
		return *Playing.bOurs;
	}
	const USceneComponent* const At = bHum ? Audio->GetAttachParent() : nullptr;
	return At && At->GetOwner() && AArenaPlaceView::GetWatched(GetWorld()) == At->GetOwner();
}

void AArenaAmbientSound::RunLoop()
{
	const double Now = GetWorld()->GetAudioTimeSeconds();
	ArenaSounds::RunLoop(Audio->GetAudioComponentID(), Now - LoopTime, Audio->PitchMultiplier);
	LoopTime = Now;
}

void AArenaAmbientSound::Begin()
{
	bOurs = IsOurs();
	Audio->Stop();
	Audio->bAllowSpatialization = !bOurs; // (the engine then knows neither its direction nor how far away it is)
	UpdateLoudness();
	Audio->Play();
}

void AArenaAmbientSound::EndPlay(const EEndPlayReason::Type Reason)
{
	ArenaSounds::EndLoop(Audio->GetAudioComponentID());
	Super::EndPlay(Reason);
}

void AArenaAmbientSound::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bHum && !Audio->GetAttachParent())
	{
		Destroy();
		return;
	}
	RunLoop();
	if (IsOurs() != bOurs)
	{
		Begin();
	}
	if (bOurs)
	{
		return;
	}
	if (const bool bNow = ArenaSounds::IsHidden(GetWorld(), GetActorLocation(), ArenaSounds::GetLoopEnd(SoundRadius)); bNow != bBehindWall)
	{
		bBehindWall = bNow;
		Audio->AdjustAttenuation(ArenaSounds::MakeLoopFalloff(SoundRadius, bBehindWall));
	}
	if (const bool bNow = ArenaSounds::IsInGround(GetWorld(), GetActorLocation()); bNow != bInGround)
	{
		bInGround = bNow;
		UpdateLoudness();
	}
}

void AArenaAmbientSound::UpdateLoudness()
{
	Audio->SetVolumeMultiplier(bInGround && !bOurs ? 0.f : SoundVolume / 255.f * Scaling * ArenaSounds::LoopVolume);
}

void AArenaAmbientSound::Setup(USoundBase* Sound, float InRadius, uint8 InVolume, uint8 InPitch, float Gain)
{
	AmbientSound = Sound;
	SoundRadius = InRadius;
	SoundVolume = InVolume;
	SoundPitch = InPitch;
	if (!Sound)
	{
		return;
	}
	Audio->Stop();
	bBehindWall = ArenaSounds::IsHidden(GetWorld(), GetActorLocation(), ArenaSounds::GetLoopEnd(SoundRadius));
	Audio->AdjustAttenuation(ArenaSounds::MakeLoopFalloff(SoundRadius, bBehindWall));
	Audio->SetSound(Sound);
	Scaling = Gain;
	bInGround = ArenaSounds::IsInGround(GetWorld(), GetActorLocation());
	Audio->SetPitchMultiplier(FMath::Clamp(SoundPitch / 64.f, 0.25f, 4.f));
	Audio->bIsUISound = false;
	LoopTime = GetWorld()->GetAudioTimeSeconds();
	ArenaSounds::StartLoop(Audio->GetAudioComponentID(), Audio->PitchMultiplier);
	Begin();
	SetActorTickEnabled(true);
}
