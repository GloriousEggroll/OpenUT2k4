#include "UScriptMap.h"

#if OPENUT2K4_USCRIPT_ENABLED

#include "UScriptBridge.h"
#include "UScriptRuntime.h"
#include "UScriptWorld.h"
#include "../ArenaLocalMessages.h"
#include "../Convert/ArenaConvPackage.h"

namespace
{
	/** The actors in the level of a map's package, in its order. */
	TArray<int32> ListActors(FConvPackage& Map, int32 LevelIndex)
	{
		TArray<int32> Indices;
		FConvObject* const Level = Map.GetObject(LevelIndex);
		if (!Level)
		{
			return Indices;
		}
		FConvReader Reader = Level->NativeReader();
		const int32 Count = Reader.I32();
		Reader.I32(); // (what the array has room for)
		if (Reader.bError || Count < 0 || Count > Reader.Remaining())
		{
			return Indices;
		}
		TBitArray<> Seen(false, Map.Exports.Num());
		for (int32 i = 0; i < Count && !Reader.bError; ++i)
		{
			const int32 Ref = Reader.Index();
			if (Ref > 0 && Map.Exports.IsValidIndex(Ref - 1) && !Seen[Ref - 1])
			{
				Seen[Ref - 1] = true;
				Indices.Add(Ref - 1);
			}
		}
		if (Reader.bError)
		{
			Indices.Reset();
		}
		return Indices;
	}
}

TMap<int32, FUSObject*> USMap::LoadActors(FUSWorld& World, FUSObject& Level, FUSLinker& Linker, bool bOnServer, TFunctionRef<bool(FUSClass&)> Wanted)
{
	TMap<int32, FUSObject*> Actors;
	const FUSRuntime& RT = FUSRuntime::Get();
	const FUSEngineProps& P = USProps();
	FConvPackage& Map = *Linker.Pkg;
	FUSObject* const XLevel = P.XLevel.Get<FUSObject*>(&Level);
	const TArray<int32> Levels = Map.ExportsOfClass({ TEXT("Level") });
	const TArray<int32> Indices = XLevel && Levels.Num() > 0 ? ListActors(Map, Levels[0]) : TArray<int32>();
	if (Indices.IsEmpty())
	{
		return Actors;
	}
	// they refer to each other in any order, so all of them have to be there before the first one gets its values
	FUSObject* const Volume = P.PhysicsVolume.Get<FUSObject*>(&Level);
	Actors.Add(Levels[0], XLevel);
	TSet<int32> Things;
	int64 Room = 128 * 1024 * 1024;
	// (a server that nobody plays on has no use for what is only there to be seen)
	const bool bServer = P.NetMode.Get<uint8>(&Level) == 1;
	const uint32 LoadFor = bServer ? USFlags::RF_LoadForServer : USFlags::RF_LoadForClient, NotFor = bServer ? USFlags::RF_NotForServer : USFlags::RF_NotForClient;
	TArray<int32> All = Indices;
	if (bServer)
	{
		// what its actors have that is no actor, and that script asks: the steps of scripted sequences, the ways between the points of its paths
		FUSRuntime& Runtime = FUSRuntime::Get();
		const FUSClass* const Kinds[] = { Runtime.FindClass(TEXT("Gameplay.ScriptedAction")), Runtime.FindClass(TEXT("Engine.ReachSpec")) };
		for (int32 Ei = 0; Ei < Map.Exports.Num(); ++Ei)
		{
			const FUSClass* const Class = Linker.GetExportClass(Ei);
			for (const FUSClass* const Kind : Kinds)
			{
				if (Class && Kind && Class->IsChildOf(Kind))
				{
					Things.Add(Ei);
				}
			}
		}
		All.Append(Things.Array());
	}
	for (const int32 Ei : All)
	{
		if (Actors.Contains(Ei))
		{
			continue;
		}
		FUSObject*& Actor = Actors.Add(Ei, nullptr);
		const FConvExport& Export = Map.Exports[Ei];
		FUSClass* const Class = (Export.Flags & (LoadFor | NotFor)) == LoadFor ? Linker.GetExportClass(Ei) : nullptr;
		if (!Class || !Wanted(*Class) || !Class->EnsureLoaded() || (!Class->IsChildOf(RT.ActorClass) && !Things.Contains(Ei)))
		{
			continue;
		}
		if (Class == Level.Class)
		{
			Actor = &Level;
		}
		else if (Volume && Class == Volume->Class)
		{
			Actor = Volume;
		}
		else if (const int64 Size = sizeof(FUSObject) + int64(Class->PropertiesSize); Size <= Room)
		{
			Room -= Size;
			Actor = World.ConstructObject(Class, Level.Outer, FName(*Export.Name));
		}
	}
	// The names of places, objectives ... are those of the map's language file, where it has them (measured in UT2004: the objects of
	// AS-Glacier and DM-IronDeity, whose own texts differ).
	const auto Localize = [&Linker](FUSObject& Its)
	{
		const FString Package = Linker.PackageName.ToString();
		if (ArenaLocalMessages::HasLocalization(Package))
		{
			for (FUSProperty* const Property : Its.Class->AllProps)
			{
				if (Property->PropertyFlags & USFlags::CPF_Localized)
				{
					FUSRuntime::Get().ImportLocalized(Property, Package, Linker.Pkg->Exports[Its.ExportIndex].Name, Its.Data);
				}
			}
		}
	};
	// what the map says about its level: the list of its navigation points, the picture for Onslaught's radar ...
	if (const int32* Info = Actors.FindKey(&Level))
	{
		const uint8 NetMode = P.NetMode.Get<uint8>(&Level);
		Linker.LoadInstanceProperties(*Info, &Level, &Actors);
		Level.ExportIndex = *Info;
		Localize(Level);
		P.Level.Set<FUSObject*>(&Level, &Level);
		P.XLevel.Set<FUSObject*>(&Level, XLevel);
		P.PhysicsVolume.Set<FUSObject*>(&Level, Volume);
		P.NetMode.Set<uint8>(&Level, NetMode);
		P.TimeSeconds.Set<float>(&Level, 0.f);
	}
	FUSPropRef ClientAuthority;
	ClientAuthority.Resolve(RT.ActorClass, TEXT("bClientAuthoritative"));
	for (const TPair<int32, FUSObject*>& Item : Actors)
	{
		FUSObject* const Actor = Item.Value;
		if (!Actor)
		{
			continue;
		}
		Actor->Linker = &Linker;
		Actor->ExportIndex = Item.Key;
		if (Actor == &Level || Actor == XLevel || Actor == Volume)
		{
			continue;
		}
		const bool bLoaded = Linker.LoadInstanceProperties(Item.Key, Actor, &Actors);
		Localize(*Actor);
		if (Things.Contains(Item.Key))
		{
			continue;
		}
		if (!bLoaded)
		{
			UE_LOG(LogUScript, Warning, TEXT("%s of the map cannot be read, it is left out"), *Actor->GetPathName());
		}
		if (!bLoaded || (bOnServer && !P.bStatic.Get<uint32>(Actor) && !P.bNoDelete.Get<uint32>(Actor) && !Actor->IsA(TEXT("xEmitter"))))
		{
			World.MarkPendingKill(Actor);
			continue;
		}
		Actor->ObjectFlags = (Map.Exports[Item.Key].Flags & USFlags::RF_LoadMask) | USFlags::RF_HasStack;
		Actor->InitIdentityFields();
		P.Level.Set<FUSObject*>(Actor, &Level);
		P.XLevel.Set<FUSObject*>(Actor, XLevel);
		P.SetInitialVolume(Actor, Volume);
		if (bOnServer && !ClientAuthority.Get<uint32>(Actor))
		{
			const uint8 Role = P.Role.Get<uint8>(Actor);
			P.Role.Set<uint8>(Actor, P.RemoteRole.Get<uint8>(Actor));
			P.RemoteRole.Set<uint8>(Actor, Role);
		}
	}
	for (TPair<int32, FUSObject*>& Item : Actors)
	{
		Item.Value = Item.Value && !Item.Value->IsPendingKill() ? Item.Value : nullptr;
	}
	World.CleanupDestroyed();
	return Actors;
}

#endif // OPENUT2K4_USCRIPT_ENABLED
