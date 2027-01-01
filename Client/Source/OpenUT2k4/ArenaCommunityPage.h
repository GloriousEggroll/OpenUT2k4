#pragma once

#include "CoreMinimal.h"
#include "ArenaGUI2K4Pages.h"
#include "Net/UE2Demo.h"

/**
 * The Community page (UT2K4ModsAndDemos) with those of its tabs that need no server of Epic's: Demos (UT2K4Demos: what was
 * recorded with "demorec", here or in UT2004) and Movies (UT2K4Movies: the filmed maps). Its CONTENT button leads to our own
 * UT2004 Content screen.
 */
class FArenaCommunityPage
{
public:
	void OnOpened();
	enum class EResult : uint8 { Stay, Back, Content };
	EResult Draw(ArenaGUI2K4::FGUI& G, AHUD* Owner);

	int32 Tab = 0;

private:
	struct FDemo
	{
		FString File;
		FString Name;
		UE2Demo::FHeader Header;
		bool bRead = false;
		bool bGood = false;
		TArray<FString> Missing;
	};
	struct FMovie
	{
		FString Map;
		FString Title;
		FString Author;
		FString Description;
		FString Shot;
		/** A lesson (?Mode=), else a film */
		FString Mode;
	};
	void DrawDemos(ArenaGUI2K4::FGUI& G, const ArenaGUI2K4::FRect& Panel);
	void DrawMovies(ArenaGUI2K4::FGUI& G, const ArenaGUI2K4::FRect& Panel);
	void DrawShot(ArenaGUI2K4::FGUI& G, const ArenaGUI2K4::FRect& R, const FString& Material) const;
	void Watch();
	void Play(AHUD* Owner) const;

	double TabChangedAt = 0.0;
	TArray<FDemo> Demos;
	TArray<FMovie> Movies;
	int32 Demo = 0;
	int32 Movie = 0;
	bool bStart = false;
	FString Message;
};
