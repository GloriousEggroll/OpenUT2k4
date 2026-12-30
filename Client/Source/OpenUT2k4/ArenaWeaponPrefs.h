#pragma once

#include "CoreMinimal.h"

/**
 * What the player sets on UT2004's Settings | Weapons (ArenaWeaponSettingsTab.h): which weapon counts as better (Priority), its fire
 * buttons swapped (ExchangeFireModes), its classic model (bUseOldWeaponMesh) and a crosshair of its own; and the common crosshair.
 * UT2004 keeps these as `config` defaults of the weapon classes, of Engine.HUD and of XInterface.HudBase. So do we, in the same classes
 * of the script runtime, and in our own UE2Config/User.ini under the same names (FUSRuntime::SaveConfig): a mod's weapons have
 * theirs like the game's own, and scripts that read or change them (a mod's HUD, a mutator) see the same values.
 * Without the game's scripts there are no weapons in the list, and nothing is swapped.
 */
namespace ArenaWeaponPrefs
{
	/** The crosshairs to choose from (CacheManager.GetCrosshairList): what they are called, and their texture ("Crosshairs.HUD.Crosshair_Dot"). */
	struct FCrosshair
	{
		FString Name;
		FString Texture;
	};
	const TArray<FCrosshair>& GetCrosshairs();

	/** The weapons of the list (CacheManager.GetWeaponList), as they are sorted there: the best first. */
	struct FWeapon
	{
		FString Class;
		FString Name;
		FString Description;
	};
	TArray<FWeapon> GetWeapons();

	struct FLook
	{
		/** its place in GetCrosshairs(); GetCrosshairs().Num(): hidden */
		int32 Index = 0;
		FColor Color = FColor::White;
		float Scale = 1.f;
	};

	struct FPrefs
	{
		uint8 Priority = 0;
		bool bSwap = false;
		bool bClassic = false;
		/** there is a classic model of it */
		bool bHasClassic = false;
		FLook Crosshair;
	};
	FPrefs Get(const FString& Class);
	/** Takes effect at once; bSave: also for the next time. */
	void Set(const FString& Class, const FPrefs& Prefs, bool bSave = true);

	struct FCommon
	{
		/** each weapon has its own crosshair ("Custom Weapon Crosshairs"): this one is for where there is none */
		bool bEachOwn = true;
		FLook Crosshair;
	};
	FCommon GetCommon();
	void SetCommon(const FCommon& Common, bool bSave = true);

	/** UT2K4Tab_WeaponPref.ResetClicked: all of it as the game came. */
	void Reset();
	/** Changes with every change made here (what copies the values looks at it). */
	uint32 GetRevision();

	/**
	 * What HudCDeathmatch.DrawCrosshair draws for the weapon in the hands (WeaponClass empty: for none): the texture, of which it
	 * shows the first 64 x 64 texels at a size of 65 * 0.75 / 2 * OutScale HUD units. False: no crosshair.
	 */
	bool GetCrosshair(const FString& WeaponClass, FString& OutTexture, FColor& OutColor, float& OutScale);
	/** Its fire buttons are swapped: Fire starts its second fire mode, Alt-Fire the first. */
	bool SwapsFire(const FString& WeaponClass);
	/** It is shown with its classic model, and has one. */
	bool UsesClassic(const FString& WeaponClass);
	/** Controller.RateWeapon: the weapon with the greater one is better. Negative: not known. */
	int32 GetPriority(const FString& WeaponClass);
}
