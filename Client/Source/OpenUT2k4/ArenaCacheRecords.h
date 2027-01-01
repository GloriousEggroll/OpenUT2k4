#pragma once

#include "CoreMinimal.h"

/**
 * UT2004's cache records: what the game and its mods offer to the menus, in the .ucl files of System, one per line:
 * Crosshair=(FriendlyName="Dot",CrosshairTexture=Crosshairs.HUD.Crosshair_Dot,ClassName=XInterface.DefaultCrosshairs).
 * Engine.CacheManager lists them for UT2004's menus and HUD.
 */
namespace ArenaCacheRecords
{
	/** Splits the text of a UE2 struct or array ("(A=1,B="x,y")", "("a","b")") at its top-level commas; quotes are kept. */
	TArray<FString> SplitTopLevel(const FString& In);
	FString Unquote(const FString& In);
	/** Key=Value pairs of a UE2 struct text; repeated keys keep the first value. */
	TMap<FString, FString> ParseStruct(const FString& In);
	/** "Pkg.Class.Key": what Pkg.int has under [Class] Key, else Fallback. */
	FString LocRef(const FString& Ref, const FString& Fallback);

	using FRecord = TMap<FString, FString>;
	/** All records of a kind ("Weapon", "Crosshair", "Mutator"): the game's own first, then its mods', then the player's own content. */
	TArray<FRecord> Read(const TCHAR* Kind);

	/** Script packages that no list names (no .ucl, no .int): UT2004 only knows those by ?Mutator= and ?game=. Of its install, and the player's own content. */
	const TArray<FString>& GetUnlisted();

	/** What packages say they have (the [Public] part of their .int files): Object=(Class=Class,MetaClass=Engine.Mutator,Name=...,Description="..."). */
	struct FPublic
	{
		FString Class, MetaClass, Name, Description;
	};
	const TArray<FPublic>& GetPublic();
	/** Those of a class ("Texture"), or the classes of a kind ("Engine.Mutator"). */
	TArray<const FPublic*> FindPublic(const FString& Class);
}
