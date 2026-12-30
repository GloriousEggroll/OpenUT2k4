// UScript object instances: construction from class defaults, destruction and reference cleanup.

#include "UScriptWorld.h"
#if OPENUT2K4_USCRIPT_ENABLED
#include "UScriptBridge.h"
#include "UScriptRuntime.h"
#include "UScriptPresentation.h"
#include "../ArenaHits.h"
#include "../ArenaWorldZones.h"
#include "../Net/UE2NetModMenus.h"

namespace
{
	// UT2004's canonical Engine.Input alias table (System/DefUser.ini [Engine.Input]), which the retail
	// engine installs at runtime in UInput::StaticInitInput. Our Enhanced-Input client drives gameplay
	// directly and does not consult these aliases, so the legacy slots are otherwise left empty. But a
	// UT2004 server's UnrealScript - including a server-side input monitor - resolves a key's bound
	// command THROUGH this table (key -> binding name e.g. "Fire" -> alias command e.g. "Button bFire").
	// Without it, such script cannot tell that the player's fire key is a fire key. Publishing the stock
	// table reports that mapping truthfully (it is identical on every retail client); it is static config
	// describing what each alias MEANS and asserts no input - held-fire state is still driven only by a
	// real delivered key event - so a server monitor keeps working and still catches an input/fire hack.
	struct FUE2InputAlias { const TCHAR* Command; const TCHAR* Alias; };
	const FUE2InputAlias GUE2InputAliases[] = {
		{ TEXT("Button bFire | Fire"),                                          TEXT("Fire") },
		{ TEXT("Button bAltFire | AltFire"),                                    TEXT("AltFire") },
		{ TEXT("Axis aBaseY  Speed=+300.0"),                                    TEXT("MoveForward") },
		{ TEXT("Axis aBaseY  Speed=-300.0"),                                    TEXT("MoveBackward") },
		{ TEXT("Axis aBaseX Speed=-40.0"),                                      TEXT("TurnLeft") },
		{ TEXT("Axis aBaseX  Speed=+40.0"),                                     TEXT("TurnRight") },
		{ TEXT("Axis aStrafe Speed=-300.0"),                                    TEXT("StrafeLeft") },
		{ TEXT("Axis aStrafe Speed=+300.0"),                                    TEXT("StrafeRight") },
		{ TEXT("Jump | Axis aUp Speed=+300.0"),                                 TEXT("Jump") },
		{ TEXT("Button bDuck | Axis aUp Speed=-300.0"),                         TEXT("Duck") },
		{ TEXT("Button bLook"),                                                 TEXT("Look") },
		{ TEXT("Toggle bLook"),                                                 TEXT("LookToggle") },
		{ TEXT("ActivateItem"),                                                 TEXT("InventoryActivate") },
		{ TEXT("NextItem"),                                                     TEXT("InventoryNext") },
		{ TEXT("PrevItem"),                                                     TEXT("InventoryPrevious") },
		{ TEXT("Axis aLookUp Speed=+25.0"),                                     TEXT("LookUp") },
		{ TEXT("Axis aLookUp Speed=-25.0"),                                     TEXT("LookDown") },
		{ TEXT("Button bSnapLevel"),                                            TEXT("CenterView") },
		{ TEXT("Button bRun"),                                                  TEXT("Walking") },
		{ TEXT("Button bStrafe"),                                               TEXT("Strafe") },
		{ TEXT("NextWeapon"),                                                   TEXT("NextWeapon") },
		{ TEXT("Button bFreeLook"),                                             TEXT("FreeLook") },
		{ TEXT("ViewClass Pawn"),                                               TEXT("ViewTeam") },
		{ TEXT("Button bTurnToNearest"),                                        TEXT("TurnToNearest") },
		{ TEXT("Button bTurn180"),                                              TEXT("Turn180") },
		{ TEXT("ShowScores|OnRelease ShowScores"),                              TEXT("ScoreToggle") },
		{ TEXT("InGameChat"),                                                   TEXT("InGameChat") },
		{ TEXT("ServerInfo"),                                                   TEXT("ServerInfo") },
		{ TEXT("Button bVoiceTalk"),                                            TEXT("VoiceTalk") },
		{ TEXT("Speak Team|Button bVoiceTalk|OnRelease SpeakLast"),             TEXT("ToggleTeamChat") },
		{ TEXT("Speak Local|Button bVoiceTalk|OnRelease SpeakLast"),            TEXT("ToggleLocalChat") },
		{ TEXT("Speak Public|Button bVoiceTalk|OnRelease SpeakLast"),           TEXT("TogglePublicChat") },
		{ TEXT("Axis aBaseX SpeedBase=100.0 DeadZone=0.1"),                     TEXT("SpaceFighter_JoyX") },
		{ TEXT("Axis aLookUp SpeedBase=100.0 DeadZone=0.1"),                    TEXT("SpaceFighter_JoyY") },
		{ TEXT("Axis aUp Speed=+300.0 | Axis aStrafe SpeedBase=300.0 DeadZone=0.1"), TEXT("SpaceFighter_JoyV") },
		{ TEXT("Axis aBaseY SpeedBase=300.0 DeadZone=0.1 Invert=-1"),           TEXT("SpaceFighter_JoySlider1") },
	};

	// Fill Engine.Input.Aliases on the given device with the stock UT2004 table. Idempotent: writes the
	// same values each time. Trailing slots (ArrayDim is 40) stay empty (Alias=None), as in DefUser.ini.
	void PopulateInputAliases(FUSObject* Device)
	{
		if (!Device || !Device->Data) return;
		FUSProperty* Arr = Device->FindProperty(TEXT("Aliases"));
		if (!Arr || Arr->Type != EUSType::Struct || !Arr->Struct || Arr->ElementSize <= 0) return;
		FUSProperty* CmdP = Arr->Struct->FindPropertyByName(TEXT("Command"));
		FUSProperty* AliasP = Arr->Struct->FindPropertyByName(TEXT("Alias"));
		if (!CmdP || CmdP->Type != EUSType::Str || !AliasP || AliasP->Type != EUSType::Name) return;
		const int32 Count = FMath::Min<int32>(Arr->ArrayDim, UE_ARRAY_COUNT(GUE2InputAliases));
		for (int32 I = 0; I < Count; ++I)
		{
			uint8* Slot = Device->Data + Arr->Offset + I * Arr->ElementSize;
			*reinterpret_cast<FString*>(Slot + CmdP->Offset) = GUE2InputAliases[I].Command;
			*reinterpret_cast<FName*>(Slot + AliasP->Offset) = FName(GUE2InputAliases[I].Alias);
		}
	}
}

FUSWorld::FUSWorld() = default;

void FUSWorld::BindLocalViewport(FUSObject* Viewport, FUSObject* Canvas)
{
	if (!Viewport || Viewport->World != this || !Viewport->IsA(TEXT("Viewport"))) return;
	LocalViewport = Viewport;
	ViewportCanvas = Canvas && Canvas->World == this ? Canvas : nullptr;
	if (!InputDevice)
	{
		InputDevice = ConstructObject(FUSRuntime::Get().FindClass(TEXT("Engine.Input")));
		PopulateInputAliases(InputDevice);
	}
	InvalidateInputBindings();
}

void FUSWorld::RefreshInputBindings()
{
	// A mod may read all 255 properties in one pass. Snapshot the live
	// mappings on first use each frame, never in shared class defaults.
	if (!InputDevice || !InputDevice->Data || InputFrame == GFrameCounter) return;
	InputFrame = GFrameCounter;
	TArray<FString> Values;
	UE2NetModMenus::GetInputBindings(GetPresentationWorld(), Values);
	const auto& Fields = FUSRuntime::Get().BindingProperties;
	for (int32 I = 0; I < Fields.Num(); ++I)
	{
		const FUSProperty* P = Fields[I];
		if (!P || P->Outer != InputDevice->Class) continue;
		FString& Text = *reinterpret_cast<FString*>(InputDevice->Data + P->Offset);
		Text = Values.IsValidIndex(I) ? MoveTemp(Values[I]) : FString();
	}
}

void FUSWorld::VisitNativeReferences(const FUSObject* Source, TFunctionRef<void(FUSObject*)> Visit) const
{
	if (!Source || !LocalViewport) return;
	if (Source == LocalViewport->Outer) Visit(LocalViewport);
	if (Source == LocalViewport)
	{
		if (ViewportCanvas) Visit(ViewportCanvas);
		if (InputDevice) Visit(InputDevice);
	}
	if (Source == InputDevice && FUSRuntime::Get().InputKeys) Visit(FUSRuntime::Get().InputKeys);
}

FUSWorld::~FUSWorld()
{
	FlushWarningRepeats();
	for (FUSObject* O : Objects)
	{
		USPresentation::Forget(O);
		if (O->Data && O->Class)
		{
			O->Class->DestroyValue(O->Data);
			FMemory::Free(O->Data);
			O->Data = nullptr;
		}
		delete O;
	}
	Objects.Reset();
}

void FUSWorld::FlushWarningRepeats()
{
	for (auto It = WarningRepeats.CreateIterator(); It; ++It)
	{
		if (It.Value() == 0)
		{
			It.RemoveCurrent();
			continue;
		}
		UE_LOG(LogUScript, Warning, TEXT("ScriptWarning: %s (repeated %llu more times)"), *It.Key(), It.Value());
		// Keep an active warning across intervals. The next occurrence starts its next count.
		It.Value() = 0;
	}
}

void FUSWorld::LogScriptWarning(const FString& Line)
{
	const double Now = FPlatformTime::Seconds();
	if (Now >= NextWarningFlush)
	{
		FlushWarningRepeats();
		NextWarningFlush = Now + 30.0;
	}
	if (uint64* Count = WarningRepeats.Find(Line))
	{
		++*Count;
		return;
	}
	// A script can include changing values in its messages. Bound the cache and still log new warnings.
	if (WarningRepeats.Num() < 256)
	{
		WarningRepeats.Add(Line, 0);
	}
	UE_LOG(LogUScript, Warning, TEXT("ScriptWarning: %s"), *Line);
}

FUSWorld& FUSWorld::ForCall(const FUSObject* Self, const FUSFrame& Stack)
{
	if (Self && Self->World) return *Self->World;
	// Static script calls run on class defaults, whose lifetime is process-wide.
	// Find the instance frame that made the call without changing those defaults.
	for (const FUSFrame* F = &Stack; F; F = F->PrevFrame)
	{
		if (F->Object && F->Object->World) return *F->Object->World;
	}
	return Transient();
}

FUSWorld& FUSWorld::Transient()
{
	static FUSWorld* W = new FUSWorld();
	return *W;
}

FUSObject* FUSWorld::ConstructObject(FUSClass* Class, FUSObject* Outer, FName Name, uint32 ObjectFlags)
{
	if (!Class || !Class->EnsureLoaded())
	{
		return nullptr;
	}
	FUSObject* O = new FUSObject();
	O->Class = Class;
	O->Outer = Outer ? Outer : FUSRuntime::Get().GetTransientPackage();
	O->World = this;
	O->Flags = USF_Transient;
	O->ObjectFlags = (ObjectFlags & ~USFlags::RF_HasStack) | ((Class->ClassFlags & USFlags::CLASS_Transient) ? USFlags::RF_Transient : 0u);
	if (FUSRuntime::Get().ActorClass && Class->IsChildOf(FUSRuntime::Get().ActorClass))
	{
		O->Flags |= USF_Actor;
		O->ObjectFlags |= USFlags::RF_Transactional; // ULevel::SpawnActor
	}
	if (Name == NAME_None && !bMakeNames)
	{
		// UE2 online Spawn and new may produce distinct instances with identical display names.
		// Keep the instances and their Outers independent, including for object iterators.
		Name = Class->Name;
		O->Flags |= USF_TransientName;
	}
	else if (Name == NAME_None)
	{
		// UE2 MakeUniqueObjectName appends digits without FName's UE5 underscore.
		// Strip an existing numeric suffix and respect explicit map object names.
		FString Base = Class->GetName();
		while (!Base.IsEmpty() && FChar::IsDigit(Base[Base.Len() - 1])) Base.LeftChopInline(1);
		int32& Counter = NameCounters.FindOrAdd(FName(*Base));
		do
		{
			const FString Suffix = FString::FromInt(Counter++);
			Name = FName(*(Base.Left(63 - Suffix.Len()) + Suffix));
		}
		while (FUSRuntime::Get().HasMetadataName(O->Outer, Name)
			|| (ExplicitNames.Contains(Name) && Objects.ContainsByPredicate([O, Name](const FUSObject* Other)
		{
			return Other->Outer == O->Outer && Other->Name == Name;
		})));
	}
	else ExplicitNames.Add(Name);
	O->Name = Name;
	const int32 Size = FMath::Max(Class->PropertiesSize, 8);
	O->Data = static_cast<uint8*>(FMemory::Malloc(Size, 16));
	FMemory::Memzero(O->Data, Size);
	if (Class->Defaults.Num() >= Class->PropertiesSize)
	{
		for (FUSProperty* P : Class->AllProps)
		{
			P->CopyComplete(O->Data + P->Offset, Class->Defaults.GetData() + P->Offset);
		}
		// a delegate of the class defaults ("OnClick=GUIButton.InternalOnClick") names the class: UE2 calls it on the instance
		static FUSClass* ClassClass = FUSRuntime::Get().GetIntrinsicClass(TEXT("Class"));
		for (FUSProperty* P : Class->RefProps)
		{
			if (P->Type != EUSType::Delegate)
			{
				continue;
			}
			for (int32 i = 0; i < P->ArrayDim; ++i)
			{
				FUSDelegate& D = *reinterpret_cast<FUSDelegate*>(O->Data + P->Offset + i * P->ElementSize);
				if (D.FunctionName == NAME_None)
				{
					D.Object = nullptr;
				}
				else if (!D.Object || (D.Object->Class == ClassClass && Class->IsChildOf(static_cast<FUSClass*>(D.Object))))
				{
					D.Object = O;
				}
			}
		}
	}
	if (O->Flags & USF_Actor) O->InitExecution();
	else O->InitIdentityFields();
	O->MetadataAtCreation = FUSRuntime::Get().GetMetadata().Num();
	O->Index = Objects.Add(O);
	return O;
}

void FUSObject::InitExecution()
{
	// UE2 initializes a state frame separately from constructing an object.
	// Plain objects, including metadata, never get one implicitly.
	if (!Class || !Data || !(Flags & USF_Transient) || (StateFrame && StateFrame->ActiveFrame)) return;
	if (!StateFrame) StateFrame = new FUSStateFrame();
	else *StateFrame = FUSStateFrame();
	StateFrame->StateNode = Class;
	StateFrame->CodeNode = Class;
	ObjectFlags |= USFlags::RF_HasStack;
	InitIdentityFields();
}

void FUSWorld::MarkPendingKill(FUSObject* Obj)
{
	if (Obj && !Obj->IsPendingKill() && Obj->World == this)
	{
		Obj->Flags |= USF_PendingKill;
		++PendingKillCount;
	}
}

void FUSWorld::CollectScriptGarbage()
{
	// UE2's mark worklist, restricted to this world. The runtime owns its
	// metadata for the life of the process. Host objects and actors have
	// native owners. Only unreferenced script allocations can be swept.
	TSet<FUSObject*> Candidates;
	TArray<FUSObject*> Work;
	auto Tag = [&](FUSObject* O)
	{
		if (!O || (O->Flags & (USF_PendingKill | USF_ClassDefault))) return;
		O->ObjectFlags |= USFlags::RF_TagGarbage;
		if (O->Flags & USF_ScriptOwned)
		{
			O->ObjectFlags |= USFlags::RF_Unreachable;
			Candidates.Add(O);
		}
		else
		{
			Work.Add(O);
		}
	};
	for (FUSObject* O : Objects) Tag(O);
	for (FUSObject* O : FUSRuntime::Get().GetMetadata()) Tag(O);

	auto Visit = [&](FUSObject* O)
	{
		// Only follow this world's pointers. Class defaults are shared by worlds.
		if (O && Candidates.Contains(O) && (O->ObjectFlags & USFlags::RF_Unreachable))
		{
			O->ObjectFlags &= ~USFlags::RF_Unreachable;
			Work.Add(O);
		}
	};
	bool bComplete = true;
	while (!Work.IsEmpty())
	{
		FUSObject* O = Work.Pop(EAllowShrinking::No);
		if (!(O->ObjectFlags & USFlags::RF_TagGarbage)) continue;
		O->ObjectFlags &= ~USFlags::RF_DebugSerialize;
		Visit(O->Outer);
		if (O->World == this) VisitNativeReferences(O, Visit);
		if (O->StateFrame) Visit(O->StateFrame->LatentObject);
		const FUSClass* Layout = O->Class;
		const uint8* Data = O->Data;
		if ((O->Flags & USF_Field) && Layout && Layout->Name == TEXT("Class"))
		{
			Layout = static_cast<const FUSClass*>(O);
			Data = Layout->Defaults.Num() >= Layout->PropertiesSize ? Layout->Defaults.GetData() : nullptr;
		}
		bool bSerialized = true;
		if (Data && Layout)
		{
			for (const FUSProperty* P : Layout->RefProps)
			{
				bSerialized &= P->VisitReferences(Data + P->Offset, Visit);
			}
		}
		if (bSerialized) O->ObjectFlags |= USFlags::RF_DebugSerialize;
		else bComplete = false;
		O->InitIdentityFields();
	}
	// A truncated or invalid property walk cannot prove that an object is dead.
	for (FUSObject* O : Candidates)
	{
		if (!(O->ObjectFlags & USFlags::RF_Unreachable)) continue;
		if (bComplete) MarkPendingKill(O);
		else O->ObjectFlags &= ~USFlags::RF_Unreachable;
	}
}

void FUSWorld::CleanupDestroyed()
{
	if (bCollectRequested)
	{
		bCollectRequested = false;
		CollectScriptGarbage();
	}
	if (PendingKillCount == 0)
	{
		return;
	}
	for (FUSObject* O : Objects)
	{
		if (O->IsPendingKill() || !O->Data || !O->Class)
		{
			continue;
		}
		for (FUSProperty* P : O->Class->RefProps)
		{
			for (int32 i = 0; i < P->ArrayDim; ++i)
			{
				P->CleanupRefs(O->Data + P->Offset + i * P->ElementSize);
			}
		}
		if (O->StateFrame && O->StateFrame->LatentObject && O->StateFrame->LatentObject->IsPendingKill())
		{
			O->StateFrame->LatentObject = nullptr;
		}
		if (O->Outer && O->Outer->IsPendingKill())
		{
			O->Outer = nullptr;
		}
	}
	int32 Write = 0;
	for (int32 Read = 0; Read < Objects.Num(); ++Read)
	{
		FUSObject* O = Objects[Read];
		if (O->IsPendingKill())
		{
			if (O == LocalViewport) LocalViewport = nullptr;
			if (O == ViewportCanvas) ViewportCanvas = nullptr;
			if (O == InputDevice) InputDevice = nullptr;
			if (O == Fluid) Fluid = nullptr;
			USPresentation::Forget(O);
			if (O->Data && O->Class)
			{
				O->Class->DestroyValue(O->Data);
				FMemory::Free(O->Data);
				O->Data = nullptr;
			}
			delete O;
			continue;
		}
		O->Index = Write;
		Objects[Write++] = O;
	}
	Objects.SetNum(Write);
	PendingKillCount = 0;
}

FUSObject* FUSWorld::SpawnActor(FUSClass* Class, FUSObject* Owner, FName Tag, const FUSVector* Location, const FUSRotator* Rotation, FUSObject* Spawner)
{
	return ConstructObject(Class, nullptr, NAME_None);
}

bool FUSWorld::DestroyActor(FUSObject* Actor)
{
	MarkPendingKill(Actor);
	return true;
}

FUSObject* FUSWorld::GetHitMaterial(const FHitResult& Hit)
{
	const int32 Surface = ArenaHits::GetSurfaceAt(Hit);
	if (FUSObject* const* Known = Surfaces.Find(Surface))
	{
		return *Known;
	}
	FUSObject* Material = ConstructObject(FUSRuntime::Get().FindClass(TEXT("Engine.Texture")), FUSRuntime::Get().GetTransientPackage());
	USValues::Put<uint8>(Material, TEXT("SurfaceType"), uint8(Surface));
	return Surfaces.Add(Surface, Material);
}

FUSObject* FUSWorld::GetWater(const AActor& Native, FUSObject* LevelInfo)
{
	if (const AArenaPhysicsVolume* Volume = Cast<AArenaPhysicsVolume>(&Native); Volume && !Volume->UE2Name.IsEmpty())
	{
		const FName Name(*Volume->UE2Name, FNAME_Find);
		for (FUSObject* O : Objects)
		{
			if (O->Name == Name && O->Outer == LevelInfo->Outer && !O->IsPendingKill() && O->IsA(TEXT("PhysicsVolume")))
			{
				return O;
			}
		}
	}
	if (!Fluid)
	{
		Fluid = ConstructObject(FUSRuntime::Get().FindClass(TEXT("Engine.FluidSurfaceInfo")), LevelInfo->Outer);
		if (Fluid)
		{
			USProps().Level.Set<FUSObject*>(Fluid, LevelInfo);
			USProps().XLevel.Set<FUSObject*>(Fluid, USProps().XLevel.Get<FUSObject*>(LevelInfo));
		}
	}
	return Fluid;
}

bool FUSWorld::HearsUpClose(const FUSObject& Actor, bool bAttenuate) const
{
	const FUSObject* const Player = bAttenuate ? nullptr : const_cast<FUSWorld*>(this)->GetLocalPlayerController();
	const FUSObject* const Seen = Player ? USValues::Read<FUSObject*>(Player, TEXT("ViewTarget"), nullptr) : nullptr;
	return Seen && (Seen == &Actor || USValues::Read<FUSObject*>(&Actor, TEXT("Owner"), nullptr) == Seen);
}

#endif // OPENUT2K4_USCRIPT_ENABLED
