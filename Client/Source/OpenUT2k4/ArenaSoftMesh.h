#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ArenaMovingMesh.h"
#include "ArenaUE2Looks.h"
#include "ArenaUE2World.h"
#include "ArenaSoftMesh.generated.h"

/** A UE2 mesh whose vertices swing along their normals and pull at each other. In UE2 units, before the actor is scaled. */
struct FArenaSoftBody
{
	struct FVertex
	{
		FVector3f Place, Normal;
		FVector2f UV;

		bool operator==(const FVertex& Other) const { return Place == Other.Place && Normal == Other.Normal && UV == Other.UV; }
		friend uint32 GetTypeHash(const FVertex& V) { return HashCombineFast(GetTypeHash(V.Place), GetTypeHash(V.UV)); }
	};
	TArray<FVertex> Vertices;
	TArray<uint32> Indices;

	float Tension = 0.4f;
	float RestTension = 0.4f;
	float Dampening = 0.5f;
	FVector2f Clamp = FVector2f(-50.f, 50.f);

	/** Lays the vertices at rest. IsHeld: these stay there, besides the ones at the edges (bRigidEdges). */
	void Reset(bool bRigidEdges, TFunctionRef<bool(const FVertex&)> IsHeld);
	void Step();
	/** Gives a vertex a speed. */
	void Kick(int32 Index, float Speed) { Speeds[Index] += Speed; }
	/** Pushes the vertices around a place, or with a radius of 0 the nearest one. */
	void Push(const FVector3f& Place, float Strength, float Radius);

	/** Places and normals to draw, Ahead seconds after the last step. */
	void GetDrawn(float Ahead, TArray<FVector3f>& OutPlaces, TArray<FVector3f>& OutNormals) const;
	const TArray<float>& GetHeights() const { return Heights; }
	int32 NumHeld() const { return Held.CountSetBits(); }

	/** Seconds of a step. */
	static constexpr float Time = 1.f / 90.f;

private:
	TArray<float> Heights, Speeds, Pulls;
	TBitArray<> Held;
	/** The vertex it is drawn as: another one at the same place that comes earlier, or itself. */
	TArray<int32> Twin;
	/** The vertices it shares a triangle with: Neighbours[FirstNeighbour[i]] to Neighbours[FirstNeighbour[i + 1] - 1]. */
	TArray<int32> FirstNeighbour, Neighbours;
};

/** Draws it. */
UCLASS()
class OPENUT2K4_API UArenaSoftMeshComponent : public UArenaMovingMeshComponent
{
	GENERATED_BODY()

public:
	FArenaSoftBody Body;
	/** Seconds since the last step. */
	float Ahead = 0.f;

	virtual FVertices MakeVertices() const override;
	virtual void GetShape(TArray<uint32>& OutIndices, TArray<FVector2f>& OutUVs) const override;
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;

private:
	friend class AArenaSoftMesh;
	/** Where the vertices rest (cm). */
	FBox Box = FBox(ForceInit);
};

/** UE2's xProcMesh: banners and other cloth, the curtains of teleporters, some water. The laws are in the .cpp. */
UCLASS(NotPlaceable)
class OPENUT2K4_API AArenaSoftMesh : public AActor, public IArenaUE2Actor
{
	GENERATED_BODY()

public:
	AArenaSoftMesh();
	virtual void InitFromUE2(const FArenaUE2ActorDesc& Desc) override;
	virtual FName GetUE2Tag() const override { return Tag; }
	virtual void Tick(float DeltaTime) override;

	/** UE2's ProcPling: a push at a place in the world. Radius in UE2 units before the mesh is scaled, 0: the nearest vertex. */
	void Pling(const FVector& Place, float Strength, float Radius);
	/** How it is lit. */
	const FArenaActorLook& GetLook() const { return Look; }

	UPROPERTY() TObjectPtr<UArenaSoftMeshComponent> Mesh;

private:
	/** Pushes it where players and projectiles come in. */
	void Touch();
	/** The next gust. */
	void Stir();

	FName Tag;
	FArenaActorLook Look;
	float ForceAttenuation = 1.f;
	float Noise = 0.1f;
	FVector2f NoiseForce = FVector2f(-1.f, 1.f), NoiseTimer = FVector2f(2.f, 3.f);
	float NoiseCounter = 0.f;
	float TouchStrength = 0.f;
	/** Its collision cylinder (cm). */
	float Radius = 0.f, HalfHeight = 0.f;
	TArray<TWeakObjectPtr<const AActor>> Touching;
};
