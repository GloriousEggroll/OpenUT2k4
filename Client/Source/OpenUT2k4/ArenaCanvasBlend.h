#pragma once

#include "CoreMinimal.h"

class FCanvasTileItem;
class UTexture;

/**
 * How UT2004 lays a picture over the screen where UE5's canvas knows no such way: a FinalBlend's FrameBufferBlending and the
 * canvas' STY_Modulated. S is the tile's colour (texture x DrawColor), a its alpha, D the screen; all as they are shown (gamma values):
 *
 *   Modulate   2 S D       half grey leaves the screen as it is, more than that BRIGHTENS it: the glass of the scopes
 *   Darken     D (1 - S)
 *   Brighten   S a + D
 *
 * What lies between two texels is a mixture of their bytes in UT2004, not of the light they stand for: the scopes are drawn with fine
 * dark lines, and would be a third too bright otherwise.
 */
namespace ArenaCanvasBlend
{
	enum class EBlend : uint8 { Modulate, Darken, Brighten };

	/** Item, a tile with Texture in that DrawColor, is drawn this way. In the editor, whose modules can't reach the canvas' own shader, only nearly. */
	void Set(FCanvasTileItem& Item, EBlend Blend, UTexture* Texture, const FColor& Color = FColor::White);
}
