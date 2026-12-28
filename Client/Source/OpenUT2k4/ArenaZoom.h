#pragma once

#include "CoreMinimal.h"

/**
 * Who draws what a weapon shows over the view (Weapon.RenderOverlays), the optics of its zoom among it: its class of ours, nobody (it
 * shows the gun and has no optics), or the script of a server's weapon (Net/UE2NetScriptHUD), which may draw the gun with them.
 */
enum class EArenaOptics : uint8 { Own, None, Script, ScriptWithGun };

/**
 * A player's field of view and its zoom as UT2004 has them (Engine.PlayerController): both are the player's, not those of the weapon or
 * the seat that asks for the zoom. All angles are horizontal degrees of a 4:3 picture.
 *  - The button of the zoom goes down (ToggleZoomWithMax): a zoomed view goes back, any other starts to zoom. Level then grows from 0 by
 *    1 per second of game time while the button is held (StopZoom), at most to what the weapon allows, and the view shall have
 *    90 - 88 x Level degrees, whatever the player's own angle is.
 *  - What is seen follows once a frame: by 7 degrees or by 0.9 of the rest per second, whichever is more, and all the way when no more
 *    than 10 are left. So it follows the growing zoom at once, and going back takes about ten frames.
 *  - Level stays as it is after the zoom, until the next one starts: shots shake the view that much less (ArenaViewShake.h).
 * On a UT2004 server the server's own class of player controller does all this (FUE2NetScriptHUD::RunZoom): some zoom faster or farther.
 */
struct FArenaZoom
{
	/** PlayerController.ToggleZoom: how far UT2004's own weapons zoom (10.8 degrees). */
	static constexpr float Usual = 0.9f;

	/** The player's own angle, the one that the view shall have, and the one it has. */
	float DefaultFOV = 90.f;
	float DesiredFOV = 90.f;
	float FOVAngle = 90.f;
	/** ZoomLevel, DesiredZoomLevel, bZooming */
	float Level = 0.f;
	float MostLevel = 0.f;
	bool bGrows = false;

	bool IsZoomed() const { return DesiredFOV != DefaultFOV; }

	void Press(float Most)
	{
		if (IsZoomed())
		{
			End();
			return;
		}
		MostLevel = Most;
		Level = 0.f;
		bGrows = true;
	}

	void Release() { bGrows = false; }

	void End()
	{
		bGrows = false;
		DesiredFOV = DefaultFOV;
	}

	/** The view has the angle that it shall have, whatever it was before. */
	void Snap() { FOVAngle = DesiredFOV; }

	/** A frame of so many seconds of game time (AdjustView). */
	void Tick(float Seconds)
	{
		if (const float Rest = DesiredFOV - FOVAngle; Rest != 0.f)
		{
			FOVAngle += FMath::Sign(Rest) * FMath::Max(7.f, 0.9f * Seconds * FMath::Abs(Rest));
			if (FMath::Abs(DesiredFOV - FOVAngle) <= 10.f)
			{
				Snap();
			}
		}
		if (bGrows)
		{
			Level = FMath::Min(Level + Seconds, MostLevel);
			DesiredFOV = FMath::Clamp(90.f - Level * 88.f, 1.f, 179.f);
		}
	}
};
