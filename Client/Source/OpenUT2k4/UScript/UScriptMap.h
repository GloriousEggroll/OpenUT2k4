#pragma once

#include "CoreMinimal.h"
#include "UScriptCore.h"

#if OPENUT2K4_USCRIPT_ENABLED

class FUSLinker;
class FUSWorld;

/** What a map's package has in its level, as objects of a script world. */
namespace USMap
{
	/**
	 * Makes the actors whose class is Wanted, with their saved values and what they refer to; none of their events runs. The map's LevelInfo
	 * and DefaultPhysicsVolume are not made: their values go into Level and into the volume that it has.
	 * bOnServer: the map as the client of a server has it. Only what never moves or goes is there from the start (the server sends the
	 * rest), and that has the roles of a client.
	 * Returns the object of each actor in the map, by its place in the package. Null: not wanted.
	 */
	TMap<int32, FUSObject*> LoadActors(FUSWorld& World, FUSObject& Level, FUSLinker& Linker, bool bOnServer, TFunctionRef<bool(FUSClass&)> Wanted);
}

#endif // OPENUT2K4_USCRIPT_ENABLED
