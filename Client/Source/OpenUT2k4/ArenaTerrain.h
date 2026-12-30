#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Engine/AssetUserData.h"
#include "ArenaTerrain.generated.h"

class UMaterialInterface;

/** On the solid component of a terrain: the layer UT2004 takes each square of it for (the material a trace names there). */
UCLASS(Transient)
class UArenaTerrainFloor : public UAssetUserData
{
	GENERATED_BODY()

public:
	/** World place (cm) of the first vertex and the length of a square's sides. */
	FVector2D Corner = FVector2D::ZeroVector;
	FVector2D Side = FVector2D::UnitVector;
	/** Squares along both sides, and the number of the layer of each. */
	FIntPoint Size = FIntPoint::ZeroValue;
	TArray<uint8> Squares;
	TArray<FString> Materials;

	/** The material (its object path) below or above Location; empty beside the terrain. */
	FString GetMaterialAt(const FVector& Location) const;
};

/** The look of UE2 terrain: texture layers that cover each other by their alpha maps (M_ImportedTerrain). */
namespace ArenaTerrain
{
	/** What the terrain (a map.json "terrains" marker) shows, for PrefetchMaterials. */
	void AppendMaterials(const TSharedPtr<FJsonObject>& Terrain, TArray<FString>& Out);

	/** The material of a terrain of Width * Height vertices, and what it is to walk on. Both null when it has no layer to draw. Game thread. */
	UMaterialInterface* CreateMaterial(const TSharedPtr<FJsonObject>& Terrain, int32 Width, int32 Height, UArenaTerrainFloor*& OutFloor);
}
