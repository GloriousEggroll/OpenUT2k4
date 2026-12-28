#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

class UMaterialInterface;

/** The look of UE2 terrain: texture layers that cover each other by their alpha maps (M_ImportedTerrain). */
namespace ArenaTerrain
{
	/** What the terrain (a map.json "terrains" marker) shows, for PrefetchMaterials. */
	void AppendMaterials(const TSharedPtr<FJsonObject>& Terrain, TArray<FString>& Out);

	/** The material of a terrain of Width * Height vertices. Null when it has no layer to draw. Game thread. */
	UMaterialInterface* CreateMaterial(const TSharedPtr<FJsonObject>& Terrain, int32 Width, int32 Height);
}
