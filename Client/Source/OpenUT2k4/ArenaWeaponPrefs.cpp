#include "ArenaWeaponPrefs.h"
#include "ArenaCacheRecords.h"
#include "ArenaUserSettings.h"
#include "OpenUT2k4.h"
#include "UScript/ArenaUScript.h"
#include "UScript/UScriptBridge.h"
#include "UScript/UScriptRuntime.h"

namespace ArenaWeaponPrefsLocal
{
	uint32 Revision = 1;
	TArray<ArenaWeaponPrefs::FCrosshair> Crosshairs;

	const TCHAR* const HudClass = TEXT("Engine.HUD");
	const TCHAR* const HudBaseClass = TEXT("XInterface.HudBase");

	/** The defaults of a class of the game or of a mod; null: there is none. */
	FUSObject* Defaults(const FString& Class)
	{
#if OPENUT2K4_USCRIPT_ENABLED
		FUSClass* C = !Class.IsEmpty() && ArenaUScript::EnsureRuntime() ? FUSRuntime::Get().FindClass(Class) : nullptr;
		return C ? C->GetDefaultObject() : nullptr;
#else
		return nullptr;
#endif
	}

#if OPENUT2K4_USCRIPT_ENABLED
	bool ReadBool(const FUSObject* O, const TCHAR* Name) { return (USValues::Read<uint32>(O, Name) & 1) != 0; }

	FColor ReadColor(const FUSObject* O, const TCHAR* Name)
	{
		const FUSColor C = USValues::Read<FUSColor>(O, Name);
		return FColor(C.R, C.G, C.B, C.A);
	}

	void PutColor(FUSObject* O, const TCHAR* Name, const FColor& Color)
	{
		FUSColor C;
		C.R = Color.R;
		C.G = Color.G;
		C.B = Color.B;
		C.A = Color.A;
		USValues::Put(O, Name, C);
	}

	void Save(FUSObject* O)
	{
		FUSClass* C = O ? O->Class : nullptr;
		if (C)
		{
			FUSRuntime::Get().SaveConfig(C, O->Data);
		}
	}
#endif

	int32 FindCrosshair(const FString& Texture)
	{
		return Texture.IsEmpty() ? INDEX_NONE : ArenaWeaponPrefs::GetCrosshairs().IndexOfByPredicate(
			[&Texture](const ArenaWeaponPrefs::FCrosshair& C) { return C.Texture.Equals(Texture, ESearchCase::IgnoreCase); });
	}

	/** There used to be one crosshair for all weapons, from a list of our own. Whoever had chosen one keeps it as the common one. */
	void CarryOver()
	{
		static bool bDone = false;
		if (bDone)
		{
			return;
		}
		static const TCHAR* const Old[] = { TEXT("Cross1"), TEXT("Cross2"), TEXT("Cross3"), TEXT("Cross4"), TEXT("Cross5"), TEXT("Dot"), TEXT("Pointer"),
			TEXT("Bracket1"), TEXT("Bracket2"), TEXT("Circle1"), TEXT("Circle2"), TEXT("Triad1"), TEXT("Triad2"), TEXT("Triad3") };
		UArenaUserSettings* U = UArenaUserSettings::Get();
		const int32 Chosen = U ? U->Crosshair - 1 : INDEX_NONE;
		if (Chosen >= 0 && (ArenaWeaponPrefs::GetCrosshairs().IsEmpty() || !Defaults(HudClass)))
		{
			return; // (the game's content is not there yet)
		}
		bDone = true;
		if (Chosen < 0)
		{
			return;
		}
		const int32 Index = Chosen < UE_ARRAY_COUNT(Old) ? FindCrosshair(FString(TEXT("Crosshairs.HUD.Crosshair_")) + Old[Chosen]) : INDEX_NONE;
		if (Index != INDEX_NONE)
		{
			ArenaWeaponPrefs::FCommon Common = ArenaWeaponPrefs::GetCommon();
			Common.bEachOwn = false;
			Common.Crosshair.Index = Index;
			ArenaWeaponPrefs::SetCommon(Common);
		}
		U->Crosshair = 0;
		U->Save();
	}
}

const TArray<ArenaWeaponPrefs::FCrosshair>& ArenaWeaponPrefs::GetCrosshairs()
{
	TArray<FCrosshair>& List = ArenaWeaponPrefsLocal::Crosshairs;
	static double RetryAt = 0.0;
	const double Now = FPlatformTime::Seconds();
	if (List.IsEmpty() && Now >= RetryAt)
	{
		RetryAt = Now + 3.0; // (content can appear while the game runs)
		for (const ArenaCacheRecords::FRecord& R : ArenaCacheRecords::Read(TEXT("Crosshair")))
		{
			const FString Texture = R.FindRef(TEXT("CrosshairTexture"));
			if (!Texture.IsEmpty() && !List.ContainsByPredicate([&Texture](const FCrosshair& C) { return C.Texture.Equals(Texture, ESearchCase::IgnoreCase); }))
			{
				List.Add({ R.FindRef(TEXT("FriendlyName")), Texture });
			}
		}
	}
	return List;
}

TArray<ArenaWeaponPrefs::FWeapon> ArenaWeaponPrefs::GetWeapons()
{
	TArray<FWeapon> List;
	TMap<FString, int32> Order;
#if OPENUT2K4_USCRIPT_ENABLED
	const FUSClass* WeaponClass = ArenaUScript::EnsureRuntime() ? FUSRuntime::Get().FindClass(TEXT("Engine.Weapon")) : nullptr;
	for (const ArenaCacheRecords::FRecord& R : ArenaCacheRecords::Read(TEXT("Weapon")))
	{
		const FString Class = R.FindRef(TEXT("ClassName"));
		const FUSObject* W = ArenaWeaponPrefsLocal::Defaults(Class);
		if (!W || !W->Class || !WeaponClass || !W->Class->IsChildOf(WeaponClass) || Order.Contains(Class))
		{
			continue;
		}
		Order.Add(Class, USValues::Read<uint8>(W, TEXT("Priority")));
		// (one that is in no list, of a mod's weapon, joins it: WeaponListInitialized)
		const FString Texture = USValues::Read<FString>(W, TEXT("CustomCrosshairTextureName"));
		if (!Texture.IsEmpty() && GetCrosshairs().Num() > 0 && ArenaWeaponPrefsLocal::FindCrosshair(Texture) == INDEX_NONE)
		{
			ArenaWeaponPrefsLocal::Crosshairs.Add({ Texture.Mid(Texture.Find(TEXT("."), ESearchCase::IgnoreCase, ESearchDir::FromEnd) + 1), Texture });
		}
		List.Add({ Class, ArenaCacheRecords::LocRef(R.FindRef(TEXT("FriendlyName")), R.FindRef(TEXT("FallbackName"))),
			ArenaCacheRecords::LocRef(R.FindRef(TEXT("Description")), R.FindRef(TEXT("FallbackDesc"))) });
	}
#endif
	// UT2K4Tab_WeaponPref.CompareWeaponPriority
	List.StableSort([&Order](const FWeapon& A, const FWeapon& B)
	{
		const int32 PA = Order[A.Class], PB = Order[B.Class];
		return PA != PB ? PA > PB : A.Name < B.Name;
	});
	return List;
}

ArenaWeaponPrefs::FPrefs ArenaWeaponPrefs::Get(const FString& Class)
{
	FPrefs P;
#if OPENUT2K4_USCRIPT_ENABLED
	if (const FUSObject* W = ArenaWeaponPrefsLocal::Defaults(Class))
	{
		P.Priority = USValues::Read<uint8>(W, TEXT("Priority"));
		P.bSwap = USValues::Read<uint8>(W, TEXT("ExchangeFireModes")) == 1;
		P.bHasClassic = USValues::Read<FUSObject*>(W, TEXT("OldMesh")) != nullptr;
		P.bClassic = P.bHasClassic && ArenaWeaponPrefsLocal::ReadBool(W, TEXT("bUseOldWeaponMesh"));
		// (its texture decides, not the number; what has neither is hidden)
		const int32 Named = ArenaWeaponPrefsLocal::FindCrosshair(USValues::Read<FString>(W, TEXT("CustomCrosshairTextureName")));
		const int32 Number = USValues::Read<int32>(W, TEXT("CustomCrosshair"));
		P.Crosshair.Index = Named != INDEX_NONE ? Named : (GetCrosshairs().IsValidIndex(Number) ? Number : GetCrosshairs().Num());
		P.Crosshair.Color = ArenaWeaponPrefsLocal::ReadColor(W, TEXT("CustomCrosshairColor"));
		P.Crosshair.Scale = USValues::Read<float>(W, TEXT("CustomCrosshairScale"), 1.f);
	}
#endif
	return P;
}

void ArenaWeaponPrefs::Set(const FString& Class, const FPrefs& P, bool bSave)
{
#if OPENUT2K4_USCRIPT_ENABLED
	if (FUSObject* W = ArenaWeaponPrefsLocal::Defaults(Class))
	{
		USValues::Put<uint8>(W, TEXT("Priority"), P.Priority);
		USValues::Put<uint8>(W, TEXT("ExchangeFireModes"), P.bSwap ? 1 : 0);
		USValues::Put<uint32>(W, TEXT("bUseOldWeaponMesh"), P.bClassic ? 1u : 0u);
		// UT2K4Tab_WeaponPref.SaveSettings
		const bool bHidden = !GetCrosshairs().IsValidIndex(P.Crosshair.Index);
		USValues::Put<FString>(W, TEXT("CustomCrosshairTextureName"), bHidden ? FString() : GetCrosshairs()[P.Crosshair.Index].Texture);
		USValues::Put<int32>(W, TEXT("CustomCrosshair"), bHidden ? -1 : P.Crosshair.Index);
		ArenaWeaponPrefsLocal::PutColor(W, TEXT("CustomCrosshairColor"), bHidden ? FColor(0, 0, 0, 0) : P.Crosshair.Color);
		USValues::Put<float>(W, TEXT("CustomCrosshairScale"), P.Crosshair.Scale);
		++ArenaWeaponPrefsLocal::Revision;
		if (bSave)
		{
			ArenaWeaponPrefsLocal::Save(W);
		}
	}
#endif
}

ArenaWeaponPrefs::FCommon ArenaWeaponPrefs::GetCommon()
{
	ArenaWeaponPrefsLocal::CarryOver();
	FCommon C;
#if OPENUT2K4_USCRIPT_ENABLED
	if (const FUSObject* H = ArenaWeaponPrefsLocal::Defaults(ArenaWeaponPrefsLocal::HudClass))
	{
		C.Crosshair.Index = USValues::Read<int32>(H, TEXT("CrosshairStyle"));
		C.Crosshair.Color = ArenaWeaponPrefsLocal::ReadColor(H, TEXT("CrosshairColor"));
		C.Crosshair.Scale = USValues::Read<float>(H, TEXT("CrosshairScale"), 1.f);
		if (!ArenaWeaponPrefsLocal::ReadBool(H, TEXT("bCrosshairShow")))
		{
			C.Crosshair.Index = GetCrosshairs().Num();
		}
	}
	if (const FUSObject* B = ArenaWeaponPrefsLocal::Defaults(ArenaWeaponPrefsLocal::HudBaseClass))
	{
		C.bEachOwn = ArenaWeaponPrefsLocal::ReadBool(B, TEXT("bUseCustomWeaponCrosshairs"));
	}
#endif
	return C;
}

void ArenaWeaponPrefs::SetCommon(const FCommon& C, bool bSave)
{
#if OPENUT2K4_USCRIPT_ENABLED
	FUSObject* H = ArenaWeaponPrefsLocal::Defaults(ArenaWeaponPrefsLocal::HudClass);
	FUSObject* B = ArenaWeaponPrefsLocal::Defaults(ArenaWeaponPrefsLocal::HudBaseClass);
	if (H && B)
	{
		// all HUDs share these values (globalconfig); HudBase's own is saved from what HudBase has of them
		for (FUSObject* O : { H, B })
		{
			USValues::Put<int32>(O, TEXT("CrosshairStyle"), C.Crosshair.Index);
			ArenaWeaponPrefsLocal::PutColor(O, TEXT("CrosshairColor"), C.Crosshair.Color);
			USValues::Put<float>(O, TEXT("CrosshairScale"), C.Crosshair.Scale);
			USValues::Put<uint32>(O, TEXT("bCrosshairShow"), C.bEachOwn || GetCrosshairs().IsValidIndex(C.Crosshair.Index) ? 1u : 0u);
		}
		USValues::Put<uint32>(B, TEXT("bUseCustomWeaponCrosshairs"), C.bEachOwn ? 1u : 0u);
		++ArenaWeaponPrefsLocal::Revision;
		if (bSave)
		{
			ArenaWeaponPrefsLocal::Save(B);
		}
	}
#endif
}

void ArenaWeaponPrefs::Reset()
{
#if OPENUT2K4_USCRIPT_ENABLED
	auto ResetClass = [](const FString& Class, TConstArrayView<const TCHAR*> Names)
	{
		if (const FUSObject* O = ArenaWeaponPrefsLocal::Defaults(Class))
		{
			for (const TCHAR* Name : Names)
			{
				FUSRuntime::Get().ResetConfig(O->Class, Name);
			}
		}
	};
	ResetClass(ArenaWeaponPrefsLocal::HudClass, { TEXT("CrosshairStyle"), TEXT("bCrosshairShow"), TEXT("CrosshairColor"), TEXT("CrosshairOpacity"), TEXT("CrosshairScale") });
	ResetClass(ArenaWeaponPrefsLocal::HudBaseClass, { TEXT("bUseCustomWeaponCrosshairs") });
	for (const FWeapon& W : GetWeapons())
	{
		ResetClass(W.Class, { TEXT("Priority"), TEXT("ExchangeFireModes"), TEXT("bUseOldWeaponMesh"), TEXT("CustomCrosshairScale"), TEXT("CustomCrosshairTextureName"),
			TEXT("CustomCrosshair"), TEXT("CustomCrosshairColor") });
	}
	++ArenaWeaponPrefsLocal::Revision;
#endif
}

uint32 ArenaWeaponPrefs::GetRevision()
{
	return ArenaWeaponPrefsLocal::Revision;
}

bool ArenaWeaponPrefs::GetCrosshair(const FString& WeaponClass, FString& OutTexture, FColor& OutColor, float& OutScale)
{
	ArenaWeaponPrefsLocal::CarryOver();
	const TArray<FCrosshair>& List = GetCrosshairs();
#if OPENUT2K4_USCRIPT_ENABLED
	const FUSObject* H = ArenaWeaponPrefsLocal::Defaults(ArenaWeaponPrefsLocal::HudClass);
	if (List.IsEmpty() || !H || !ArenaWeaponPrefsLocal::ReadBool(H, TEXT("bCrosshairShow")))
	{
		return false;
	}
	const FUSObject* B = ArenaWeaponPrefsLocal::Defaults(ArenaWeaponPrefsLocal::HudBaseClass);
	const FUSObject* W = B && ArenaWeaponPrefsLocal::ReadBool(B, TEXT("bUseCustomWeaponCrosshairs")) ? ArenaWeaponPrefsLocal::Defaults(WeaponClass) : nullptr;
	const int32 Own = W ? USValues::Read<int32>(W, TEXT("CustomCrosshair")) : -1;
	if (Own != -1 && Own != List.Num())
	{
		OutColor = ArenaWeaponPrefsLocal::ReadColor(W, TEXT("CustomCrosshairColor"));
		OutScale = USValues::Read<float>(W, TEXT("CustomCrosshairScale"), 1.f);
		OutTexture = USValues::Read<FString>(W, TEXT("CustomCrosshairTextureName"));
		if (OutTexture.IsEmpty())
		{
			OutTexture = List[FMath::Clamp(Own, 0, List.Num() - 1)].Texture;
		}
		return true;
	}
	// (a weapon whose own is hidden has the common one)
	OutColor = ArenaWeaponPrefsLocal::ReadColor(H, TEXT("CrosshairColor"));
	OutScale = USValues::Read<float>(H, TEXT("CrosshairScale"), 1.f);
	OutTexture = List[FMath::Clamp(USValues::Read<int32>(H, TEXT("CrosshairStyle")), 0, List.Num() - 1)].Texture;
	return true;
#else
	return false;
#endif
}

bool ArenaWeaponPrefs::SwapsFire(const FString& WeaponClass)
{
#if OPENUT2K4_USCRIPT_ENABLED
	const FUSObject* W = ArenaWeaponPrefsLocal::Defaults(WeaponClass);
	return W && USValues::Read<uint8>(W, TEXT("ExchangeFireModes")) != 0;
#else
	return false;
#endif
}

bool ArenaWeaponPrefs::UsesClassic(const FString& WeaponClass)
{
#if OPENUT2K4_USCRIPT_ENABLED
	const FUSObject* W = ArenaWeaponPrefsLocal::Defaults(WeaponClass);
	return W && ArenaWeaponPrefsLocal::ReadBool(W, TEXT("bUseOldWeaponMesh")) && USValues::Read<FUSObject*>(W, TEXT("OldMesh"));
#else
	return false;
#endif
}

int32 ArenaWeaponPrefs::GetPriority(const FString& WeaponClass)
{
#if OPENUT2K4_USCRIPT_ENABLED
	const FUSObject* W = ArenaWeaponPrefsLocal::Defaults(WeaponClass);
	return W ? int32(USValues::Read<uint8>(W, TEXT("Priority"))) : -1;
#else
	return -1;
#endif
}
