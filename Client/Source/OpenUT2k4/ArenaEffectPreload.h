#pragma once

#include "CoreMinimal.h"

class UWorld;

/**
 * Loads before a match what its shots, hits and explosions will show and play, so that the first of each kind takes no longer
 * than those after it.
 *
 * What that is, UT2004's own classes say: the code and the defaults of the weapons, of the players and of the vehicles and
 * turrets of the map name their effects, sounds and marks, and the classes named there name others in turn.
 */
namespace ArenaEffectPreload
{
	/** Once the map is there. Roots: more classes to begin with ("Pkg.Class"), such as those of a server's mods. */
	OPENUT2K4_API void Load(UWorld& World, const TArray<FString>& Roots = {});
}
