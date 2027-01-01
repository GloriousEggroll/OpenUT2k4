#pragma once

#include "CoreMinimal.h"
#include "../UScript/UScriptBridge.h"
#include "../UScript/UScriptCore.h"

#if OPENUT2K4_USCRIPT_ENABLED

/** Where the values lie that the script game server asks for all the time (Engine.Actor, Pawn, Controller), and what kinds of actors it tells apart. */
struct FArenaServerProps
{
	template <typename T>
	struct TValue
	{
		FUSPropRef Ref;
		T Get(const FUSObject* O, T Default = T()) const { return Ref.Get<T>(const_cast<FUSObject*>(O), Default); }
		void Set(FUSObject* O, T V) const { Ref.Set<T>(O, V); }
	};
	struct FFlag
	{
		FUSPropRef Ref;
		bool Get(const FUSObject* O) const { return Ref.Get<uint32>(const_cast<FUSObject*>(O)) != 0; }
		void Set(FUSObject* O, bool b) const { Ref.Set<uint32>(O, b ? 1u : 0u); }
	};

	TValue<float> CollisionRadius, CollisionHeight;
	FFlag bCollideActors, bCollideWorld, bBlockActors, bProjTarget, bBlockZeroExtentTraces, bBlockNonZeroExtentTraces, bWorldGeometry, bCollideWhenPlacing, bHurtEntry, bNetDirty,
		bShouldBaseAtStartup, bIgnoreOutOfWorld, bIgnoreEncroachers;
	TValue<FUSObject*> PendingTouch;
	FUSClass* Pawn = nullptr;
	FUSClass* Controller = nullptr;
	FUSClass* PlayerController = nullptr;
	FUSClass* Volume = nullptr;
	FUSClass* Mover = nullptr;
	FUSClass* Weapon = nullptr;
	FUSClass* Vehicle = nullptr;

	void Resolve();

	static bool Is(const FUSObject& O, const FUSClass* Of) { return Of && O.Class && O.Class->IsChildOf(Of); }
	bool IsPawn(const FUSObject& O) const { return Is(O, Pawn); }
	bool IsVolume(const FUSObject& O) const { return Is(O, Volume); }
	bool IsStatic(const FUSObject& O) const { return USProps().bStatic.Get<uint32>(const_cast<FUSObject*>(&O)) != 0; }
	FVector At(const FUSObject& O) const { return USProps().Location.Get<FUSVector>(const_cast<FUSObject*>(&O)).ToFVector(); }
	FVector Size(const FUSObject& O) const { return FVector(CollisionRadius.Get(&O), CollisionRadius.Get(&O), CollisionHeight.Get(&O)); }
	/** Whether Its is the one that has the other (Actor.Owner, up to the top). */
	bool Owns(const FUSObject& Its, const FUSObject* Other) const;
	/** Actor.Region: the zone, and its number in the level's tree. */
	FUSObject* GetZone(const FUSObject& O) const;
	void SetZone(FUSObject& O, FUSObject* Zone, int32 Number) const;

private:
	FUSPropRef Region;
	int32 ZoneAt = -1, NumberAt = -1;
	bool bResolved = false;
};

FArenaServerProps& ServerProps();

#endif // OPENUT2K4_USCRIPT_ENABLED
