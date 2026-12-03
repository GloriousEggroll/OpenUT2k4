#pragma once

#include "CoreMinimal.h"
#include "ArenaUserSettings.h"

class UWorld;

namespace ArenaGraphicsQuality
{
	enum ELevel : int32 { Low, Medium, High, NumLevels };

	struct FOption
	{
		FName Id;
		const TCHAR* Label;
		const TCHAR* Hint;
		int32 UArenaUserSettings::*Member;
	};

	TConstArrayView<FOption> Options();
	const FOption* Find(FName Id);
	int32 Clamp(int32 Value);
	const TCHAR* Label(int32 Level);

	void Apply();
	/** Queue render state changes outside HUD drawing. */
	void RequestApply();
	bool UsesLumen();
	int32 MaterialMipSkip();
	bool TextureRestartPending();

	extern const FName DecorationTag;
	void ApplyMeshDetail(UWorld* World);
}
