#pragma once

#include "CoreMinimal.h"

class UMeshComponent;

/**
 * The picture UT2004 takes of a player or vehicle for its shadow (ShadowProjector, ShadowBitmapMaterial): its meshes in their
 * pose as the light sees them, in one colour, 128 x 128 texels. Measured in UT2004 with cubes as shadow casters: a texel is
 * covered when its centre is, without smoothing, and the picture is then blurred with the weights 1 1 2 1 1 in both
 * directions.
 *
 * The meshes are drawn here on the CPU: a few thousand triangles into rows of 128 bits, a fraction of what a render target
 * of their own would cost.
 */
class FArenaSilhouette
{
public:
	static constexpr int32 Size = 128;

	/** Frame: at the projector, x away from the light. The light is Distance behind it and sees Slope (tangent) to each side. */
	FArenaSilhouette(const FTransform& Frame, double Distance, double Slope);

	/** Takes the present pose of a mesh (game thread). False without geometry that can be read. */
	bool Add(const UMeshComponent& Mesh);
	bool IsEmpty() const { return Parts.Num() == 0; }

	/**
	 * Draws them (any thread): Size x Size bytes, 255 = covered. OutBounds: what is covered, -1..1 over the picture, y up.
	 * False when nothing is.
	 */
	bool Draw(TArray<uint8>& OutPixels, FBox2D& OutBounds) const;

private:
	struct FGeometry;
	static TSharedPtr<const FGeometry, ESPMode::ThreadSafe> GetGeometry(const UObject* Mesh);

	struct FPart
	{
		TSharedPtr<const FGeometry, ESPMode::ThreadSafe> Geometry;
		/** From the mesh (in the pose of its bones) to the frame. */
		TArray<FMatrix44f> Bones;
	};
	TArray<FPart, TInlineAllocator<4>> Parts;
	FTransform Frame;
	float Distance;
	float Slope;
};
