#pragma once

#include "CoreMinimal.h"
#include "ArenaGUI2K4.h"

/**
 * Settings > Weapons (UT2004's UT2K4Tab_WeaponPref): the weapons in the order in which they are preferred, to be changed with the
 * arrows or by dragging, each with its turning model, its description, its fire modes to swap, its classic model and a crosshair of
 * its own; and the crosshair for all of them. What is set here and where it is kept: ArenaWeaponPrefs.h.
 */
namespace ArenaWeaponSettingsTab
{
	/** The settings page has been opened: the first weapon is selected. */
	void Open();
	void Draw(ArenaGUI2K4::FGUI& G, const ArenaGUI2K4::FRect& Panel);
	/** DEFAULTS of the tab (UT2K4Tab_WeaponPref.ResetClicked). */
	void ResetDefaults();
#if !UE_BUILD_SHIPPING
	/** Test hooks: the turning weapon stands still at this yaw (65536: once around); a weapon by its place in the list. */
	void HoldAt(float Yaw);
	void Select(int32 Index);
#endif
}
