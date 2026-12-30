#pragma once

#include "CoreMinimal.h"
#include "UScript/UScriptCore.h"

#if OPENUT2K4_USCRIPT_ENABLED

class FArenaScriptCanvas;

/**
 * What UT2004 draws over pawns, beneath its HUD: the names of team mates with a triangle, how sound vehicles are, and a sign on those that
 * let nobody of one's team in. Its engine does that. Its scripts only say how far one sees it (PlayerController.TeamBeaconMaxDist,
 * TeamBeaconPlayerInfoMaxDist) and with which textures. Who sees what, where it goes, how large it is and how that changes with the
 * distance has been measured in UT2004's client (Client/Docs/UE2Look.md, "Names and health bars"). All sizes are pixels: they do not grow
 * with the screen.
 */
namespace ArenaPawnMarks
{
	/** A pawn that is to be seen. A gunner's seat that is manned counts as well: it marks who sits in it unless he does so himself. */
	struct FPawn
	{
		FUSObject* Object = nullptr;
		/** Its Location as it is shown now (cm). */
		FVector Place = FVector::ZeroVector;
		bool bAlive = true;
		/** It holds a link gun. (Who sits in a vehicle holds nothing.) */
		bool bLinkGun = false;
	};

	/** While the canvas draws. PC: the player's controller. MarkItself: that of one whose script does it (Pawn.bScriptPostRender). */
	void Draw(FArenaScriptCanvas& Canvas, FUSObject& PC, TConstArrayView<FPawn> Pawns, TFunctionRef<void(const FPawn&)> MarkItself);
}

#endif // OPENUT2K4_USCRIPT_ENABLED
