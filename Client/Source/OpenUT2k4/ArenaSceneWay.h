#pragma once

#include "CoreMinimal.h"

/** How the camera of a SceneManager goes, measured frame by frame in UT2004's tutorials (Docs/GameModes.md, "Tutorials"). */
namespace ArenaSceneWay
{
	/** ActionMoveCamera, PATHSTYLE_Bezier. */
	inline FVector Curve(const FVector& From, const FVector& Leave, const FVector& Arrive, const FVector& To, double Share)
	{
		const double Left = 1.0 - Share;
		return From * (Left * Left * Left) + Leave * (3.0 * Left * Left * Share) + Arrive * (3.0 * Left * Share * Share) + To * (Share * Share * Share);
	}
	/** It starts slowly and ends slowly: faster and faster for the first half of the time, slower and slower for the other. */
	inline double Ease(double Share)
	{
		return Share <= 0.0 ? 0.0 : Share >= 1.0 ? 1.0 : Share < 0.5 ? 2.0 * Share * Share : 1.0 - 2.0 * FMath::Square(1.0 - Share);
	}
}
