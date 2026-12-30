#pragma once

#include "CoreMinimal.h"

class FCanvasTileItem;
class FCanvasTriangleItem;
class UTexture;

/**
 * How UT2004 lays a picture over the screen. It counts with the bytes of the picture, the colour of the tile and the screen, UE5's
 * canvas with the light they stand for: there a dark tint gets too dark, and what lies between two texels too bright (the fine dark
 * lines of the scopes by a third).
 */
namespace ArenaCanvasBlend
{
	/** s: the colour of the picture times that of the tile, a: its alpha times the tile's, D: what is there. All measured. */
	enum class EBlend : uint8
	{
		/** s a + D (1 - a) */
		Alpha,
		/** s */
		Opaque,
		/** 2 s D */
		Modulate,
		/** s + D (1 - s) */
		Screen,
		/** s + D */
		Add,
		/** s a + D */
		Brighten,
		/** D (1 - s) */
		Darken,
		/** s + D (1 - a) */
		Premultiplied
	};

	/**
	 * Item, a tile with Texture in that DrawColor, is drawn this way; AlphaRef: only where a (0 to 255) is above it, -1: everywhere.
	 * In the editor, whose modules can't reach the canvas' own shader, only nearly.
	 */
	void Set(FCanvasTileItem& Item, EBlend Blend, UTexture* Texture, const FColor& Color = FColor::White, int32 AlphaRef = -1);
	void Set(FCanvasTriangleItem& Item, EBlend Blend, UTexture* Texture, const FColor& Color = FColor::White, int32 AlphaRef = -1);
}
