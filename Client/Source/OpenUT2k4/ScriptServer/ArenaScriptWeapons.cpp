#include "ArenaScriptServer.h"
#include "ArenaScriptProps.h"

#if OPENUT2K4_USCRIPT_ENABLED

/*
 * What the original does in every step for a weapon that is held (measured with a weapon that logs all of it, 24 cases of holding, tapping, both buttons, delayed
 * starts and stops, 55 ms steps): Weapon.Tick, WeaponTick, then for one fire mode after the other its Timer, ModeTick, and the shot that is due. The rules of a shot
 * itself (ammo, NextFireTime, sounds) are script: WeaponFire.ModeDoFire. The weapon's ClientState and bEndOfRound don't matter here.
 */

namespace
{
	void Tell(FUSObject& Whom, const TCHAR* Event, TFunctionRef<void(FUSParms&)> Fill)
	{
		if (FUSFunction* const F = USVM::FindFunction(&Whom, FName(Event)))
		{
			FUSParms Parms(F);
			Fill(Parms);
			Parms.Call(&Whom);
		}
	}

	bool Has(FUSObject& O, const TCHAR* Name) { return USValues::Read<uint32>(&O, Name) != 0; }
	void Mark(FUSObject& O, const TCHAR* Name, bool b) { USValues::Put<uint32>(&O, Name, b ? 1u : 0u); }
}

void FUSServerGame::TickWeapon(FUSObject& Weapon, float DeltaSeconds)
{
	const auto IsHeld = [&]
	{
		const FUSObject* const Holder = Weapon.IsPendingKill() ? nullptr : USValues::Read<FUSObject*>(&Weapon, TEXT("Instigator"));
		return Holder && !Holder->IsPendingKill() && USValues::Read<FUSObject*>(const_cast<FUSObject*>(Holder), TEXT("Weapon")) == &Weapon;
	};
	if (!IsHeld())
	{
		return;
	}
	Tell(Weapon, TEXT("WeaponTick"), [&](FUSParms& Parms) { Parms.Float(DeltaSeconds); });
	for (int32 i = 0; i < 2; ++i)
	{
		FUSObject* const Mode = IsHeld() ? USValues::ReadAt<FUSObject*>(&Weapon, TEXT("FireMode"), i) : nullptr;
		if (!Mode)
		{
			continue;
		}
		const float Now = USProps().TimeSeconds.Get<float>(Level);
		// ---- its timer: once in a step at most, the next one counts from when this one was due ----
		if (const float Interval = USValues::Read<float>(Mode, TEXT("TimerInterval")); Interval > 0.f)
		{
			if (const float Due = USValues::Read<float>(Mode, TEXT("NextTimerPop")); Due < Now)
			{
				if (Has(*Mode, TEXT("bTimerLoop")))
				{
					USValues::Put<float>(Mode, TEXT("NextTimerPop"), Due + Interval);
				}
				else
				{
					USValues::Put<float>(Mode, TEXT("TimerInterval"), 0.f);
				}
				Tell(*Mode, TEXT("Timer"), [](FUSParms&) {});
			}
		}
		Tell(*Mode, TEXT("ModeTick"), [&](FUSParms& Parms) { Parms.Float(DeltaSeconds); });
		if (!IsHeld())
		{
			return;
		}
		// ---- the shot ----
		const bool bFires = Has(*Mode, TEXT("bIsFiring")), bOnRelease = Has(*Mode, TEXT("bFireOnRelease")), bOneEach = Has(*Mode, TEXT("bWaitForRelease"));
		const float Next = USValues::Read<float>(Mode, TEXT("NextFireTime")), Held = USValues::Read<float>(Mode, TEXT("HoldTime")), Longest = USValues::Read<float>(Mode, TEXT("MaxHoldTime"));
		if (Has(*Mode, TEXT("bNowWaiting")))
		{
			// (until the button goes down, for one that shoots when it is let go; until it is let go, for the others)
			if (bFires == bOnRelease && Next <= Now)
			{
				Mark(*Mode, TEXT("bNowWaiting"), false);
				Tell(*Mode, TEXT("ModeHoldFire"), [](FUSParms&) {});
				USValues::Put<float>(Mode, TEXT("HoldTime"), USValues::Read<float>(Mode, TEXT("HoldTime")) + DeltaSeconds);
			}
		}
		else if (Next < Now && (bOnRelease ? !bFires || (Longest > 0.f && Held >= Longest) : bFires))
		{
			Tell(*Mode, TEXT("ModeDoFire"), [](FUSParms&) {});
			Mark(*Mode, TEXT("bNowWaiting"), bOneEach);
		}
		else if (bOneEach)
		{
			USValues::Put<float>(Mode, TEXT("HoldTime"), Held + DeltaSeconds);
		}
		if (!IsHeld())
		{
			return;
		}
		// ---- what a player's client asked for while it couldn't be done ----
		Mark(*Mode, TEXT("bInstantStop"), false);
		const bool bStart = Has(*Mode, TEXT("bServerDelayStartFire"));
		if (!bStart && Has(*Mode, TEXT("bServerDelayStopFire")))
		{
			Mark(*Mode, TEXT("bServerDelayStopFire"), false);
			Tell(Weapon, TEXT("StopFire"), [i](FUSParms& Parms) { Parms.Int(i); });
		}
		else if (bStart && USValues::Read<float>(Mode, TEXT("NextFireTime")) <= Now + USValues::Read<float>(Mode, TEXT("PreFireTime")))
		{
			bool bStarted = false;
			if (FUSFunction* const F = USVM::FindFunction(&Weapon, FName(TEXT("StartFire"))))
			{
				FUSParms Parms(F);
				Parms.Int(i);
				Parms.Call(&Weapon);
				bStarted = Parms.ReturnBool();
			}
			if (bStarted)
			{
				Mark(*Mode, TEXT("bServerDelayStartFire"), false);
				USValues::Put<float>(Mode, TEXT("ServerStartFireTime"), Now);
			}
		}
	}
}

#endif // OPENUT2K4_USCRIPT_ENABLED
