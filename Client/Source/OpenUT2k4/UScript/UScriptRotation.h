// UT2004's arithmetic of rotations, down to the last unit. Its scripts carry on with what these functions give, and some of it goes over the
// network cut to steps of 256 units: a space fighter whose yaw is 1791 instead of 1792 fires its rockets 1.4 degrees further to the left.
// Measured with the original client (Docs/UE2Net.md, "Rotations"): everything is computed in single precision, an angle's fraction is cut off.
#pragma once

#include "UScriptCore.h"

#if OPENUT2K4_USCRIPT_ENABLED

/** Object.Quat. It stands for the turn back: Turn(V, ToQuat(R)) is V << R. */
struct FUSQuat
{
	float X = 0.f, Y = 0.f, Z = 0.f, W = 1.f;
};

namespace USRotation
{
	/** What a rotation makes of the three directions ahead, right and up. */
	struct FAxes
	{
		FUSVector X, Y, Z;
	};

	FAxes GetAxes(const FUSRotator& R);

	/** V >> R */
	FUSVector Turn(const FUSVector& V, const FUSRotator& R);

	/** V << R */
	FUSVector TurnBack(const FUSVector& V, const FUSRotator& R);

	/** rotator(V). A full circle has 65535 units here, so a direction made from a rotation comes back one unit lower. */
	FUSRotator OfDirection(const FUSVector& V);

	/** OrthoRotation(X, Y, Z), where a full circle has its 65536 units. */
	FUSRotator OfAxes(const FAxes& Axes);

	FUSVector Normal(const FUSVector& V);

	FUSQuat ToQuat(const FUSRotator& R);
	FUSRotator OfQuat(const FUSQuat& Q);
	FUSQuat About(const FUSVector& Axis, float Angle);
	FUSQuat Multiply(const FUSQuat& A, const FUSQuat& B);
	FUSVector Turn(const FUSVector& V, const FUSQuat& Q);
}

#endif
