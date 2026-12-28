#include "UE2NetScriptHUD.h"
#include "UE2NetScriptMovement.h"

#include "UE2NetModMenus.h"
#include "../ArenaArt.h"
#include "../ArenaCanvasBlend.h"
#include "../ArenaContent.h"
#include "../ArenaEmitters.h"
#include "../ArenaHUD.h"
#include "../ArenaHudFonts.h"
#include "../ArenaRuntimeContent.h"
#include "../ArenaRuntimeMap.h"
#include "../ArenaUserSettings.h"
#include "../ArenaViewShake.h"
#include "../Convert/ArenaConvPackage.h"
#include "../UScript/ArenaUScript.h"
#include "../UScript/UScriptBridge.h"
#include "../UScript/UScriptCanvas.h"
#include "../UScript/UScriptCore.h"
#include "../UScript/UScriptGUI.h"
#include "../UScript/UScriptRuntime.h"
#include "../UScript/UScriptWorld.h"
#include "../UScript/UScriptPresentation.h"
#include "Algo/AnyOf.h"
#include "Algo/Find.h"
#include "Animation/AnimSequence.h"
#include "CanvasItem.h"
#include "Camera/PlayerCameraManager.h"
#include "Dom/JsonObject.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/StrongObjectPtr.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/HUD.h"
#include "Kismet/GameplayStatics.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "TextureResource.h"
#include "UE2NetConnection.h"
#include "UE2NetLog.h"
#include "UE2NetPackageMap.h"
#include "UE2NetModContent.h"
#include "UE2NetPlay.h"
#include "UE2NetScriptVisuals.h"
#include "UE2NetActors.h"
#include "UE2NetModWeapons.h"
#include "UE2NetWorld.h"

#if OPENUT2K4_USCRIPT_ENABLED

namespace UE2NetScriptHUDLocal
{
	FUE2NetScriptHUD* GInstance = nullptr;

	// ERenderStyle
	constexpr uint8 STY_Normal = 1;
	constexpr uint8 STY_Masked = 2;
	constexpr uint8 STY_Translucent = 3;
	constexpr uint8 STY_Modulated = 4;
	constexpr uint8 STY_Alpha = 5;
	constexpr uint8 STY_Additive = 6;
	// ENetRole
	constexpr uint8 UE2_ROLE_SimulatedProxy = 2;
	constexpr uint8 UE2_ROLE_AutonomousProxy = 3;
	constexpr uint8 UE2_ROLE_Authority = 4;
	// ENetMode
	constexpr uint8 UE2_NM_Client = 3;

	/** Packages kept out of the script mirror. AntiTCC uses its stock Security client path; other anti-cheat packages
	 * remain excluded until their check APIs are implemented. More with -UE2ScriptDeny=Pkg,Pkg. */
	const TCHAR* const DeniedPrefixes[] = { TEXT("itsfake"), TEXT("UTSecure"), TEXT("ACEv"), TEXT("AnthChecker"), TEXT("UTDC"),
		TEXT("SafeGame"), TEXT("TCCv"), TEXT("CheatGuard"), TEXT("AntiCheat") };

	/** Script packages of the game itself: their HUD classes are drawn by our native HUD (ArenaHUDUT). */
	const TCHAR* const StockScriptPackages[] = { TEXT("Engine"), TEXT("Core"), TEXT("XInterface"), TEXT("XGame"), TEXT("UnrealGame"), TEXT("Onslaught"),
		TEXT("OnslaughtFull"), TEXT("OnslaughtBP"), TEXT("UT2k4Assault"), TEXT("UT2k4AssaultFull"), TEXT("SkaarjPack"), TEXT("BonusPack"), TEXT("GUI2K4"),
		TEXT("Gameplay"), TEXT("XWeapons"), TEXT("XPickups"), TEXT("XEffects"), TEXT("Vehicles"), TEXT("UTClassic"), TEXT("XAdmin"), TEXT("xVoting") };

	bool IsDeniedPackage(const FString& Package)
	{
		for (const TCHAR* P : DeniedPrefixes)
		{
			if (Package.StartsWith(P, ESearchCase::IgnoreCase))
			{
				return true;
			}
		}
		static TArray<FString> Extra;
		static bool bParsed = false;
		if (!bParsed)
		{
			bParsed = true;
			FString List;
			if (FParse::Value(FCommandLine::Get(), TEXT("UE2ScriptDeny="), List))
			{
				List.ParseIntoArray(Extra, TEXT(","));
			}
		}
		for (const FString& P : Extra)
		{
			if (Package.StartsWith(P, ESearchCase::IgnoreCase))
			{
				return true;
			}
		}
		return false;
	}

	bool IsStockPackage(const FString& Package)
	{
		for (const TCHAR* P : StockScriptPackages)
		{
			if (Package.Equals(P, ESearchCase::IgnoreCase))
			{
				return true;
			}
		}
		return false;
	}

	bool ChainHas(const FUSClass* C, const TCHAR* Name)
	{
		int32 Guard = 0;
		for (; C && Guard < 64; C = C->GetSuperClass(), ++Guard)
		{
			if (C->Name == Name)
			{
				return true;
			}
		}
		return false;
	}

	/** "Name" or "Name[3]". */
	void SplitKey(const FString& Key, FString& OutName, int32& OutIndex)
	{
		OutIndex = 0;
		int32 Open = INDEX_NONE;
		if (Key.FindChar(TEXT('['), Open) && Key.EndsWith(TEXT("]")))
		{
			OutName = Key.Left(Open);
			OutIndex = FCString::Atoi(*Key.Mid(Open + 1));
			return;
		}
		OutName = Key;
	}

	/** Text without the UE2 colour codes (ESC R G B). */
	FString StripColourCodes(const FString& S)
	{
		FString Out;
		Out.Reserve(S.Len());
		for (int32 i = 0; i < S.Len(); ++i)
		{
			if (S[i] == 27)
			{
				i += 3;
				continue;
			}
			Out.AppendChar(S[i]);
		}
		return Out;
	}

	TSharedPtr<FJsonObject> ReadJson(const FString& File)
	{
		FString Text;
		TSharedPtr<FJsonObject> Root;
		if (!File.IsEmpty() && FFileHelper::LoadFileToString(Text, *File))
		{
			FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root);
		}
		return Root;
	}

	/** A material as the canvas draws it: its texture and how it is blended, turned or scaled. */
	struct FMatInfo
	{
		/** Weak: the content cache owns it (a freed texture is resolved again rather than drawn from freed memory) */
		TWeakObjectPtr<UTexture2D> Texture;
		/** UE2 size (texels of TextureCoords / U V) */
		float W = 0.f, H = 0.f;
		/** FinalBlend FrameBufferBlending (-1: none, the canvas Style decides) */
		int32 FrameBlend = -1;
		/** TexRotator: 0 fixed rotation (Yaw), 1 turning (Yaw per second), 2 oscillating */
		int32 RotType = -1;
		float RotYaw = 0.f;
		/** TexScaler / TexRotator offsets are applied around the texture centre (approximation) */
		float UScale = 1.f, VScale = 1.f;
		/** FadeColor in a Combiner: brightness pulse period (0: none) */
		float FadePeriod = 0.f;
		bool bResolved = false;
		double RetryAt = 0.0;
	};
}

using namespace UE2NetScriptHUDLocal;

// =================================================================================================
// The client script world
// =================================================================================================

/** UE2 client-side script world: mirrored actors (data) and the actors the HUD spawned (run). */
class FUE2NetMirrorWorld : public FUSWorld
{
public:
	FUSObject* Level = nullptr;
	/** Actor.Level is the LevelInfo. Actor.XLevel and GameEngine.GLevel refer to the level itself. */
	FUSObject* XLevel = nullptr;
	// The UE2 socket, channel management and package map live in our one
	// FUE2NetConnection. Give its live components their UE2 object identities.
	const FUE2NetConnection* Network = nullptr;
	FUSObject* DriverObj = nullptr;
	FUSObject* ConnectionObj = nullptr;
	FUSObject* PackageMapObj = nullptr;

	void BindNetwork(const FUE2NetConnection& Connection)
	{
		if (!Connection.IsOpen()) return;
		FUSRuntime& RT = FUSRuntime::Get();
		Network = &Connection;
		DriverObj = ConstructObject(RT.FindClass(TEXT("IpDrv.TcpNetDriver")));
		ConnectionObj = ConstructObject(RT.FindClass(TEXT("IpDrv.TcpipConnection")));
		if (!ConnectionObj) return;
		PackageMapObj = ConstructObject(RT.FindClass(TEXT("Engine.PackageMapLevel")), ConnectionObj);
		FUSPropRef Speed;
		if (Speed.Resolve(ConnectionObj->Class, TEXT("CurrentNetSpeed")) && Speed.Prop->Type == EUSType::Int)
		{
			Speed.Set<int32>(ConnectionObj, Connection.GetSettings().NetSpeed);
		}
	}

	virtual void VisitNativeReferences(const FUSObject* Source, TFunctionRef<void(FUSObject*)> Visit) const override
	{
		FUSWorld::VisitNativeReferences(Source, Visit);
		// Native Serialize edges are not stored in UnrealScript property data.
		// Walk the actual connection on demand, including package removals.
		if (!Source || !Network || !Network->IsOpen()) return;
		if (Source == XLevel)
		{
			if (DriverObj) Visit(DriverObj);
			for (FUSObject* Actor : GetObjects())
			{
				if ((Actor->Flags & USF_Actor) && !Actor->IsPendingKill() && USProps().XLevel.Get<FUSObject*>(Actor) == XLevel)
				{
					Visit(Actor);
				}
			}
		}
		else if (Source == DriverObj)
		{
			if (ConnectionObj) Visit(ConnectionObj);
			if (USProps().Role.Prop) Visit(USProps().Role.Prop);
			if (USProps().RemoteRole.Prop) Visit(USProps().RemoteRole.Prop);
		}
		else if (Source == ConnectionObj)
		{
			if (PackageMapObj) Visit(PackageMapObj);
		}
		else if (Source == PackageMapObj)
		{
			Network->GetPackageMap().VisitScriptReferences(Visit);
		}
	}

	FClientLevel Travel;
	virtual const FClientLevel* GetClientLevel() const override { return &Travel; }
	/** Our PlayerController's mirror (Level.GetLocalPlayerController). */
	FUSObject* LocalPC = nullptr;
	/** Actors spawned on our side (HUD, scoreboard, their helpers): ticked, timers, state code. */
	TArray<FUSObject*> LocalActors;
	/** Mirrored actors whose client Timer runs like on UE2's client (the GameReplicationInfo's clock). */
	TArray<FUSObject*> TimerOnly;
	/** Set while a mod actor's client code runs: what it spawns is a client-side actor of that code. */
	bool bClientScope = false;
	TFunction<void(FUSObject*)> OnClientSpawn;
	/** The map's UE world and where the mirror's actors are shown (sounds, traces and effects of script). */
	TWeakObjectPtr<UWorld> PresentationWorld;
	TFunction<bool(FUSObject*, FVector&)> PresentationLocation;
	TFunction<bool(FUSObject*, FName, FTransform&)> PresentationBone;
	TFunction<bool(FUSObject*, FUSFunction*)> RemoteFilter;
	TFunction<void(FUSObject*, FUSFunction*, uint8*)> RemoteSend;

	virtual FUSObject* GetLocalPlayerController() override
	{
		return LocalPC && !LocalPC->IsPendingKill() ? LocalPC : nullptr;
	}

	virtual bool ReplicatesLocalMovement(const FUSObject* PC) const override
	{
		return PC == LocalPC && FUE2NetPlay::Get() != nullptr;
	}

	virtual UWorld* GetPresentationWorld() override
	{
		return PresentationWorld.Get();
	}

	virtual bool GetPresentationLocation(FUSObject* Actor, FVector& OutLocation) override
	{
		return PresentationLocation && PresentationLocation(Actor, OutLocation);
	}

	virtual bool GetPresentationBone(FUSObject* Actor, FName Bone, FTransform& OutTransform) override
	{
		return PresentationBone && PresentationBone(Actor, Bone, OutTransform);
	}

	TFunction<FUSObject*(const AActor&)> MirrorOf;
	TFunction<void(FUSObject*, FName, float)> PresentationBoneScale;
	virtual void SetPresentationBoneScale(FUSObject* Actor, FName Bone, float Scale) override
	{
		if (PresentationBoneScale)
		{
			PresentationBoneScale(Actor, Bone, Scale);
		}
	}

	TFunction<AActor*(FUSObject*, const FVector&, const FVector&, const FVector&, TArray<AActor*>&, double&, FVector&)> InWay;
	virtual AActor* FindInWay(FUSObject* Actor, const FVector& From, const FVector& To, const FVector& Extent, TArray<AActor*>& OutKnown, double& OutTime, FVector& OutNormal) override
	{
		return InWay ? InWay(Actor, From, To, Extent, OutKnown, OutTime, OutNormal) : nullptr;
	}

	virtual FUSObject* GetHitActor(const AActor* Native) override
	{
		FUSObject* Mirror = Native && MirrorOf ? MirrorOf(*Native) : nullptr;
		return Mirror ? Mirror : Level;
	}

	virtual bool HasPresentationAnim(FUSObject* Actor, FName Sequence) override
	{
		FUSProperty* P = Actor && Actor->Data ? Actor->FindProperty(TEXT("Mesh")) : nullptr;
		const FUSObject* Mesh = P && P->Type == EUSType::Object ? *reinterpret_cast<FUSObject* const*>(Actor->Data + P->Offset) : nullptr;
		if (!Mesh || Sequence.IsNone())
		{
			return false;
		}
		const FString Key = Mesh->GetPathName() + TEXT("|") + Sequence.ToString();
		if (const bool* Hit = HasAnimCache.Find(Key))
		{
			return *Hit;
		}
		const FString Prefix = UE2NetModWeapons::AnimPrefixForMesh(Mesh->GetPathName());
		const bool bHas = !Prefix.IsEmpty() && ArenaArt::Load<UAnimSequence>(Prefix + Sequence.ToString()) != nullptr;
		HasAnimCache.Add(Key, bHas);
		return bHas;
	}
	TMap<FString, bool> HasAnimCache;

	virtual bool IsRemoteCall(FUSObject* Actor, FUSFunction* Function) override
	{
		return RemoteFilter && RemoteFilter(Actor, Function);
	}

	virtual void CallRemote(FUSObject* Actor, FUSFunction* Function, uint8* Parms) override
	{
		if (RemoteSend)
		{
			RemoteSend(Actor, Function, Parms);
		}
	}

	/**
	 * Our renderer casts the shadows: a pawn's code does not spawn its ShadowProjector (xPawn.bPlayerShadows,
	 * Monster/UnrealPawn bShadowCast). Mod pawns running their code made one per spawn, each failing to allocate its
	 * render texture ("InitShadow: Failed to allocate texture"), and they piled up in the mirror.
	 */
	static void NoScriptShadows(FUSObject* O)
	{
		for (const TCHAR* Name : { TEXT("bPlayerShadows"), TEXT("bShadowCast") })
		{
			FUSProperty* P = O ? O->FindProperty(FName(Name)) : nullptr;
			if (P && P->Type == EUSType::Bool && O->Data)
			{
				*reinterpret_cast<uint32*>(O->Data + P->Offset) = 0;
			}
		}
	}

	virtual FUSObject* SpawnActor(FUSClass* Class, FUSObject* Owner, FName Tag, const FUSVector* Location, const FUSRotator* Rotation, FUSObject* Spawner) override
	{
		FUSRuntime& RT = FUSRuntime::Get();
		if (!Class || !Class->EnsureLoaded() || (Class->ClassFlags & USFlags::CLASS_Abstract) || !RT.ActorClass || !Class->IsChildOf(RT.ActorClass)
			|| IsDeniedPackage(Class->GetPackageName().ToString()))
		{
			return nullptr;
		}
		FUSEngineProps& P = USProps();
		// Actors spawned through GetEntryLevel() belong to the menu level, separate from the match.
		FUSObject* SpawnLevel = Travel.Entry && Spawner && P.Level.Get<FUSObject*>(Spawner) == Travel.Entry ? Travel.Entry : Level;
		FUSObject* A = ConstructObject(Class, SpawnLevel->Outer, NAME_None);
		NoScriptShadows(A);
		if (!A)
		{
			return nullptr;
		}
		P.Level.Set<FUSObject*>(A, SpawnLevel);
		P.XLevel.Set<FUSObject*>(A, P.XLevel.Get<FUSObject*>(SpawnLevel));
		P.SetInitialVolume(A, P.PhysicsVolume.Get<FUSObject*>(SpawnLevel));
		P.Tag.Set<FName>(A, Class->Name);
		P.Role.Set<uint8>(A, UE2_ROLE_Authority);
		if (Location)
		{
			P.Location.Set<FUSVector>(A, *Location);
		}
		if (Rotation)
		{
			P.Rotation.Set<FUSRotator>(A, *Rotation);
		}
		P.SetActorOwner(A, Owner);
		if (A->IsPendingKill()) return nullptr;
		if (Spawner) P.Instigator.Set<FUSObject*>(A, P.Instigator.Get<FUSObject*>(Spawner));
		LocalActors.Add(A);
		if (bClientScope && OnClientSpawn)
		{
			OnClientSpawn(A);
		}
		USActors::BeginPlay(A);
		if (A->IsPendingKill()) return nullptr;
		if (!Tag.IsNone()) P.Tag.Set<FName>(A, Tag);
		return A;
	}

	/** Called when script destroys an actor (before it is freed): the client mirror forgets it (Mirrors, ChannelOf ...). */
	TFunction<void(FUSObject*)> OnDestroyed;

	virtual bool DestroyActor(FUSObject* Actor) override
	{
		if (!Actor || Actor == Level || Actor == Travel.Entry || Actor->IsPendingKill())
		{
			return false;
		}
		// UE2 ULevel::DestroyActor: a client cannot destroy a replicated actor it does not own the authority of (a torn off
		// one became ROLE_Authority; bNetTemporary ones are the client's to destroy)
		FUSEngineProps& P = USProps();
		if (P.bStatic.Get<uint32>(Actor) || P.bNoDelete.Get<uint32>(Actor)) return false;
		if (P.bPendingDelete.Get<uint32>(Actor)) return true;
		if (P.Role.Get<uint8>(Actor) < UE2_ROLE_Authority)
		{
			FUSProperty* Temp = Actor->FindProperty(TEXT("bNetTemporary"));
			if (!Temp || Temp->Type != EUSType::Bool || !*reinterpret_cast<const uint32*>(Actor->Data + Temp->Offset))
			{
				Refused = Actor;
				return false;
			}
		}
		P.bPendingDelete.Set<uint32>(Actor, 1u);
		USActors::CallEvent(Actor, TEXT("EndState"));
		USActors::CallEvent(Actor, TEXT("Destroyed"));
		P.NotifyOwner(Actor, TEXT("LostChild"));
		P.bDeleteMe.Set<uint32>(Actor, 1u);
		if (OnDestroyed)
		{
			OnDestroyed(Actor);
		}
		LocalActors.Remove(Actor);
		MarkPendingKill(Actor);
		return true;
	}

	virtual void KillEmitter(FUSObject* Emitter) override
	{
		// (FUE2NetScriptVisuals lets its particles finish and then tells that it is done)
		if (FUSProperty* P = Emitter->FindProperty(TEXT("AutoDestroy")); P && P->Type == EUSType::Bool && Emitter->Data)
		{
			*reinterpret_cast<uint32*>(Emitter->Data + P->Offset) = 1u;
			USPresentation::AddCall(Emitter, { USPresentation::FEmitterCall::EKind::Kill });
		}
	}
};

// =================================================================================================
// Canvas backend: our UCanvas with UT2004's fonts and the content cache's textures
// =================================================================================================

class FUE2NetCanvasBackend : public IUSCanvasBackend
{
public:
	UCanvas* Canvas = nullptr;
	APlayerController* PC = nullptr;
	float Time = 0.f;
	int32 MissingTextures = 0;

	virtual void DrawTile(FUSObject* Material, float X, float Y, float XL, float YL, float U, float V, float UL, float VL, const FColor& Color, uint8 Style) override
	{
		const FMatInfo& M = Resolve(Material);
		UTexture2D* Tex = M.Texture.Get();
		if (!Canvas || !Tex || M.W <= 0.f || M.H <= 0.f || XL == 0.f || YL == 0.f || Color.A == 0)
		{
			return;
		}
		const FTexture* Res = Tex->GetResource();
		if (!Res)
		{
			return;
		}
		// mirrored tiles: UE2 flips through a negative size or a negative UL / VL
		if (XL < 0.f)
		{
			X += XL;
			XL = -XL;
			U += UL;
			UL = -UL;
		}
		if (YL < 0.f)
		{
			Y += YL;
			YL = -YL;
			V += VL;
			VL = -VL;
		}
		FVector2D UV0(U / M.W, V / M.H), UV1((U + UL) / M.W, (V + VL) / M.H);
		if (M.UScale != 1.f || M.VScale != 1.f)
		{
			// TexScaler about the centre
			const FVector2D Mid = (UV0 + UV1) * 0.5;
			UV0 = Mid + (UV0 - Mid) / FVector2D(M.UScale, M.VScale);
			UV1 = Mid + (UV1 - Mid) / FVector2D(M.UScale, M.VScale);
		}
		FColor C = Color;
		if (M.FadePeriod > 0.f)
		{
			// a Combiner with a FadeColor (HUD pulses): the brightness goes up and down with the period
			const float S = 0.5f + 0.5f * FMath::Cos(PI * Time / M.FadePeriod);
			C = FColor(uint8(C.R * S), uint8(C.G * S), uint8(C.B * S), C.A);
		}
		FCanvasTileItem Item(FVector2D(X, Y), Res, FVector2D(XL, YL), UV0, UV1, FLinearColor(C));
		SetBlend(Item, M, C, Style);
		if (M.RotType >= 0)
		{
			float Deg = M.RotYaw * 360.f / 65536.f;
			if (M.RotType == 1)
			{
				Deg = FMath::Fmod(Time * Deg, 360.f);
			}
			else if (M.RotType == 2)
			{
				Deg = FMath::Sin(Time) * Deg;
			}
			Item.Rotation = FRotator(0.f, Deg, 0.f);
			Item.PivotPoint = FVector2D(0.5f, 0.5f);
		}
		Canvas->DrawItem(Item);
	}

	virtual void DrawText(FUSObject* Font, const FString& Text, float X, float Y, float ScaleX, float ScaleY, const FColor& Color, uint8 Style) override
	{
		UFont* F = FontFor(Font);
		if (!Canvas || !F || Text.IsEmpty() || Color.A == 0)
		{
			return;
		}
		ScaleX = ScaleX > 0.f ? ScaleX : 1.f;
		ScaleY = ScaleY > 0.f ? ScaleY : 1.f;
		const ESimpleElementBlendMode Blend = (Style == STY_Translucent || Style == STY_Additive) ? SE_BLEND_Additive : SE_BLEND_Translucent;
		float RunX = FMath::RoundToFloat(X);
		FColor RunColor = Color;
		FString Run;
		auto Flush = [&]()
		{
			if (Run.IsEmpty())
			{
				return;
			}
			FCanvasTextItem Item(FVector2D(RunX, FMath::RoundToFloat(Y)), FText::FromString(Run), F, FLinearColor(RunColor));
			Item.Scale = FVector2D(ScaleX, ScaleY);
			Item.BlendMode = Blend;
			Canvas->DrawItem(Item);
			RunX += float(F->GetStringSize(*Run)) * ScaleX;
			Run.Reset();
		};
		for (int32 i = 0; i < Text.Len(); ++i)
		{
			if (Text[i] == 27 && i + 3 < Text.Len())
			{
				Flush();
				// UE2 colour codes: ESC R G B (a 0 byte is sent as 1)
				RunColor = FColor(uint8(Text[i + 1]), uint8(Text[i + 2]), uint8(Text[i + 3]), Color.A);
				i += 3;
				continue;
			}
			Run.AppendChar(Text[i]);
		}
		Flush();
	}

	virtual void TextSize(FUSObject* Font, const FString& Text, float ScaleX, float ScaleY, float& OutXL, float& OutYL) override
	{
		OutXL = OutYL = 0.f;
		UFont* F = FontFor(Font);
		if (!F)
		{
			return;
		}
		ScaleX = ScaleX > 0.f ? ScaleX : 1.f;
		ScaleY = ScaleY > 0.f ? ScaleY : 1.f;
		const FString Plain = StripColourCodes(Text);
		OutXL = Plain.IsEmpty() ? 0.f : float(F->GetStringSize(*Plain)) * ScaleX;
		OutYL = float(FontHeight(Font, F)) * ScaleY;
	}

	virtual bool MaterialSize(FUSObject* Material, int32& OutU, int32& OutV) override
	{
		const FMatInfo& M = Resolve(Material);
		OutU = int32(M.W);
		OutV = int32(M.H);
		return M.W > 0.f && M.H > 0.f;
	}

	virtual FUSVector WorldToScreen(const FUSVector& World) override
	{
		FVector2D Screen(0.0, 0.0);
		if (!PC)
		{
			return FUSVector();
		}
		const FVector Loc = USUnits::FromUE2(World);
		FVector CamLoc;
		FRotator CamRot;
		PC->GetPlayerViewPoint(CamLoc, CamRot);
		const bool bFront = FVector::DotProduct(Loc - CamLoc, CamRot.Vector()) > 0.0;
		PC->ProjectWorldLocationToScreen(Loc, Screen, true);
		return FUSVector(float(Screen.X), float(Screen.Y), bFront ? 1.f : 0.f);
	}

	virtual void GetCamera(FUSVector& OutLocation, FUSRotator& OutRotation) override
	{
		if (!PC)
		{
			return;
		}
		FVector CamLoc;
		FRotator CamRot;
		PC->GetPlayerViewPoint(CamLoc, CamRot);
		OutLocation = USUnits::ToUE2(CamLoc);
		OutRotation = USUnits::ToUE2(CamRot);
	}

	virtual void DrawLine(float X1, float Y1, float X2, float Y2, const FColor& Color) override
	{
		if (Canvas)
		{
			FCanvasLineItem Line(FVector2D(X1, Y1), FVector2D(X2, Y2));
			Line.SetColor(FLinearColor(Color));
			Line.BlendMode = SE_BLEND_Translucent;
			Canvas->DrawItem(Line);
		}
	}

	virtual void DrawRect(float X, float Y, float W, float H, const FColor& Color) override
	{
		if (Canvas && W > 0.f && H > 0.f && Color.A > 0)
		{
			FCanvasTileItem Item(FVector2D(X, Y), FVector2D(W, H), FLinearColor(Color));
			Item.BlendMode = SE_BLEND_Translucent;
			Canvas->DrawItem(Item);
		}
	}

	/** UE2 size of a texture or material placeholder (fills Texture.USize / VSize when script reads them). */
	void InitPlaceholder(FUSObject* Obj)
	{
		if (!Obj->IsA(FName(TEXT("Material"))))
		{
			return;
		}
		// Converted textures can be resized. Prefer each original UE2 dimension
		// and clamp, and consult the renderer only for unavailable values.
		auto FillMissing = [&](const TCHAR* Key, bool bWidth)
		{
			if (FUSProperty* P = Obj->FindProperty(FName(Key)); P && P->Type == EUSType::Int)
			{
				int32& Value = *reinterpret_cast<int32*>(Obj->Data + P->Offset);
				if (Value <= 0)
				{
					const FMatInfo& M = Resolve(Obj);
					Value = int32(bWidth ? M.W : M.H);
				}
			}
		};
		FillMissing(TEXT("USize"), true);
		FillMissing(TEXT("UClamp"), true);
		FillMissing(TEXT("VSize"), false);
		FillMissing(TEXT("VClamp"), false);
	}

	FString Describe() const
	{
		int32 Ok = 0;
		for (const TPair<FUSObject*, FMatInfo>& KV : Materials)
		{
			Ok += KV.Value.Texture.IsValid() ? 1 : 0;
		}
		return FString::Printf(TEXT("%d of %d materials, %d of %d fonts"), Ok, Materials.Num(), Fonts.Num() - MissingFonts, Fonts.Num());
	}

private:
	TMap<FUSObject*, FMatInfo> Materials;
	/** Weak: the fonts belong to the content cache (a freed one is looked up again). */
	TMap<FUSObject*, TPair<TWeakObjectPtr<UFont>, int32>> Fonts;
	int32 MissingFonts = 0;

	static void SetBlend(FCanvasTileItem& Item, const FMatInfo& M, const FColor& Color, uint8 Style)
	{
		// a FinalBlend's own frame buffer blending (FB_Overwrite 0, Modulate 1, AlphaBlend 2, AlphaModulate_MightNotFogCorrectly 3,
		// Translucent 4, Darken 5, Brighten 6, Invisible 7) decides; plain textures follow the canvas style
		using namespace ArenaCanvasBlend;
		if (M.FrameBlend == 1 || (M.FrameBlend < 0 && Style == STY_Modulated))
		{
			Set(Item, EBlend::Modulate, M.Texture.Get(), Color);
		}
		else if (M.FrameBlend == 5 || M.FrameBlend == 6)
		{
			Set(Item, M.FrameBlend == 5 ? EBlend::Darken : EBlend::Brighten, M.Texture.Get(), Color);
		}
		else
		{
			const bool bAdds = M.FrameBlend == 4 || (M.FrameBlend < 0 && (Style == STY_Translucent || Style == STY_Additive));
			Item.BlendMode = bAdds ? SE_BLEND_Additive : SE_BLEND_Translucent;
		}
	}

	/** The content cache's json of a texture or material (converted from its package first when only a mod has it). */
	static TSharedPtr<FJsonObject> FindJson(const FString& Path, const FString& ClassName, bool& bOutTexture, bool bConvert)
	{
		FString File = ArenaRuntimeContent::FindCacheFileByObjectPath(TEXT("textures"), Path, TEXT(".json"));
		bOutTexture = !File.IsEmpty();
		if (File.IsEmpty())
		{
			File = ArenaRuntimeContent::FindCacheFileByObjectPath(TEXT("materials"), Path, TEXT(".json"));
		}
		if (File.IsEmpty() && bConvert && UE2NetModContent::EnsureConverted(Path, ClassName))
		{
			return FindJson(Path, ClassName, bOutTexture, false);
		}
		return ReadJson(File);
	}

	const FMatInfo& Resolve(FUSObject* Mat)
	{
		static FMatInfo None;
		if (!Mat)
		{
			return None;
		}
		FMatInfo& M = Materials.FindOrAdd(Mat);
		if (M.bResolved && (M.Texture.IsValid() || (M.Texture.IsExplicitlyNull() && FPlatformTime::Seconds() < M.RetryAt)))
		{
			return M;
		}
		M = FMatInfo();
		M.bResolved = true;
		M.RetryAt = FPlatformTime::Seconds() + 10.0;
		const FString Path = Mat->GetPathName();
		const FString ClassName = Mat->Class ? Mat->Class->GetName() : FString(TEXT("Texture"));
		bool bTexture = false;
		TSharedPtr<FJsonObject> J = FindJson(Path, ClassName, bTexture, true);
		if (!J.IsValid())
		{
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: material %s (%s) is not in the content cache"), *Path, *ClassName);
			return M;
		}
		FString TexPath = Path;
		if (bTexture)
		{
			M.W = float(J->GetNumberField(TEXT("width")));
			M.H = float(J->GetNumberField(TEXT("height")));
		}
		else
		{
			if (!J->TryGetStringField(TEXT("base_texture"), TexPath) || TexPath.IsEmpty())
			{
				UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: material %s (%s) has no texture"), *Path, *ClassName);
				return M;
			}
			const TArray<TSharedPtr<FJsonValue>>* Size = nullptr;
			if (J->TryGetArrayField(TEXT("base_texture_size"), Size) && Size->Num() == 2)
			{
				M.W = float((*Size)[0]->AsNumber());
				M.H = float((*Size)[1]->AsNumber());
			}
			const TSharedPtr<FJsonObject>* Props = nullptr;
			J->TryGetObjectField(TEXT("properties"), Props);
			FString Cls;
			J->TryGetStringField(TEXT("class"), Cls);
			// the chain from the material down to its texture: FinalBlend blending, TexRotator / TexScaler, Combiner pulses
			const TArray<TSharedPtr<FJsonValue>>* Chain = nullptr;
			if (J->TryGetArrayField(TEXT("resolve_chain"), Chain))
			{
				for (const TSharedPtr<FJsonValue>& Link : *Chain)
				{
					const TSharedPtr<FJsonObject> L = Link->AsObject();
					FString LinkClass, LinkPath;
					if (!L.IsValid() || !L->TryGetStringField(TEXT("class"), LinkClass) || !L->TryGetStringField(TEXT("path"), LinkPath))
					{
						continue;
					}
					bool bLinkTex = false;
					const TSharedPtr<FJsonObject> LJ = LinkPath == Path ? J : FindJson(LinkPath, LinkClass, bLinkTex, false);
					const TSharedPtr<FJsonObject>* LP = nullptr;
					if (!LJ.IsValid() || !LJ->TryGetObjectField(TEXT("properties"), LP))
					{
						continue;
					}
					if (LinkClass == TEXT("FinalBlend") && M.FrameBlend < 0)
					{
						double FB = 2.0;
						(*LP)->TryGetNumberField(TEXT("FrameBufferBlending"), FB);
						M.FrameBlend = int32(FB);
					}
					else if (LinkClass == TEXT("TexRotator") && M.RotType < 0)
					{
						double Type = 0.0;
						(*LP)->TryGetNumberField(TEXT("TexRotationType"), Type);
						M.RotType = int32(Type);
						const TSharedPtr<FJsonObject>* Rot = nullptr;
						if ((*LP)->TryGetObjectField(TEXT("Rotation"), Rot))
						{
							M.RotYaw = float((*Rot)->GetNumberField(TEXT("Yaw")));
						}
					}
					else if (LinkClass == TEXT("TexScaler"))
					{
						double US = 1.0, VS = 1.0;
						(*LP)->TryGetNumberField(TEXT("UScale"), US);
						(*LP)->TryGetNumberField(TEXT("VScale"), VS);
						M.UScale = US != 0.0 ? float(US) : 1.f;
						M.VScale = VS != 0.0 ? float(VS) : 1.f;
					}
					else if (LinkClass == TEXT("Combiner") && M.FadePeriod <= 0.f)
					{
						// Material2 a FadeColor: the pulse
						FString M2;
						if ((*LP)->TryGetStringField(TEXT("Material2"), M2))
						{
							bool bT = false;
							const TSharedPtr<FJsonObject> FJ = FindJson(M2, TEXT("FadeColor"), bT, false);
							FString FC;
							const TSharedPtr<FJsonObject>* FP = nullptr;
							if (FJ.IsValid() && FJ->TryGetStringField(TEXT("class"), FC) && FC == TEXT("FadeColor") && FJ->TryGetObjectField(TEXT("properties"), FP))
							{
								double Period = 0.0;
								(*FP)->TryGetNumberField(TEXT("FadePeriod"), Period);
								M.FadePeriod = float(Period);
							}
						}
					}
				}
			}
		}
		M.Texture = ArenaRuntimeContent::LoadTextureByObjectPath(TexPath);
		if (M.Texture.IsValid() && M.W > 0.f)
		{
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: material %s (%s): %s %.0f x %.0f%s"), *Path, *ClassName, *TexPath, M.W, M.H,
				M.FrameBlend >= 0 ? *FString::Printf(TEXT(", blending %d"), M.FrameBlend) : TEXT(""));
		}
		else
		{
			++MissingTextures;
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: texture %s of %s could not be loaded"), *TexPath, *Path);
		}
		return M;
	}

	UFont* FontFor(FUSObject* Font)
	{
		if (!Font)
		{
			// UE2 logs "DrawText: No font" and draws nothing; the HUD always sets one
			return ArenaHudFonts::Get(7);
		}
		if (const TPair<TWeakObjectPtr<UFont>, int32>* Hit = Fonts.Find(Font))
		{
			if (UFont* Cached = Hit->Key.Get())
			{
				return Cached;
			}
			Fonts.Remove(Font);
		}
		const FString Path = Font->GetPathName();
		UFont* F = ArenaRuntimeContent::LoadFontByObjectPath(Path);
		if (!F && UE2NetModContent::EnsureConverted(Path, TEXT("Font")))
		{
			F = ArenaRuntimeContent::LoadFontByObjectPath(Path);
		}
		int32 Height = ArenaRuntimeContent::GetFontCellHeight(Path);
		if (!F)
		{
			++MissingFonts;
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: font %s is not in the content cache (a HUD font is used)"), *Path);
			F = ArenaHudFonts::Get(6);
			Height = ArenaHudFonts::NominalHeight(6);
		}
		Fonts.Add(Font, TPair<TWeakObjectPtr<UFont>, int32>(F, Height));
		return F;
	}

	int32 FontHeight(FUSObject* Font, UFont* F)
	{
		const TPair<TWeakObjectPtr<UFont>, int32>* Hit = Font ? Fonts.Find(Font) : nullptr;
		if (Hit && Hit->Value > 0)
		{
			return Hit->Value;
		}
		return F ? FMath::RoundToInt(F->GetMaxCharHeight()) : 0;
	}
};

// =================================================================================================
// FImpl
// =================================================================================================

struct FUE2NetScriptHUD::FImpl
{
	FUE2NetConnection& Connection;
	TWeakObjectPtr<UWorld> World;
	TUniquePtr<FUE2NetMirrorWorld> Script;
	FUE2NetCanvasBackend Backend;
	bool bReady = false;
	bool bResumeFixedStep = false;
	/** -UE2ScriptHUD: 1 mod classes (default), 2 stock classes too, 0 off */
	int32 Mode = 1;

	TMap<int32, FUSObject*> Mirrors;
	/** Channel -> (owner channel, property key) of references to a channel not open yet. */
	TMultiMap<int32, TPair<int32, FString>> PendingRefs;
	TMap<uint64, FUSObject*> StaticRefs;
	FUSObject* Level = nullptr;
	FUSObject* CanvasObj = nullptr;
	FUSObject* PlayerObj = nullptr;
	FUSObject* InteractionMaster = nullptr;
	FUSObject* GRI = nullptr;
	int32 PCChannel = 0;
	bool bPCInitialised = false;
	bool bOpeningPC = false;
	bool bPRIsDirty = true;
	/** ClientSetHUD(HUD class, scoreboard class) waiting for the controller's mirror. */
	FUSFunction* PendingHUDDeclaration = nullptr;
	int32 PendingHUDChannel = 0;
	TArray<TPair<FName, FUE2NetValue>> PendingSetHUD;
	bool bHaveSetHUD = false;
	FString HudClassName, ScoreboardClassName;
	bool bModHud = false, bModScoreboard = false;
	/** Disabled after failures (script errors, nothing drawn, too slow): our HUD draws that element. */
	bool bHudFailed = false, bScoreboardFailed = false;
	int32 HudEmptyFrames = 0, HudErrors = 0, ScoreErrors = 0, ScoreEmptyFrames = 0;
	bool bWeaponOverlayFailed = false;
	int32 WeaponOverlayErrors = 0;
	int32 Mirrored = 0, Skipped = 0, Denied = 0, MapCopies = 0;
	int32 HudFrames = 0, ScoreFrames = 0;
	double HudSeconds = 0.0, ScoreSeconds = 0.0, TickSeconds = 0.0;
	uint64 HudTokens = 0;
	double NextLog = 0.0;
	bool bLogFrames = false;
	float TimeSeconds = 0.f;

	// ---- mods' client-side code (Docs/UE2Net.md "Mod client-side code": phase 2) ----
	/** -UE2ScriptClient=0: the mirror stays data only (mods' simulated code is not run). */
	bool bClientCode = true;
	TSet<FName> VerifiedPackages;
	int32 NextMetadata = 0;
	/** A mod actor running its client code: a mirrored (replicated) one, or one its code spawned on our side. */
	struct FClientRun
	{
		int32 Errors = 0;
		bool bOff = false;
		bool bMirrored = false;
		bool bReported = false;
		/** Torn off from a channel our native world shows (a dying player's pawn: our ragdoll or gibs): its code runs on
		 *  (effects, sounds) but its body is ours, not drawn again from its own mesh. */
		bool bNativeBody = false;
		/** A weapon of ours that one of our own stands for: that shows the flashes and the smoke of its fire modes. */
		bool bStandIn = false;
		/** An ONSWeapon: the gun of a vehicle. */
		bool bGun = false;
		/** One of the server's that is drawn as its script has it, like what is spawned here (a turret of Assault, a lasting effect). */
		bool bShows = false;
	};
	TMap<FUSObject*, FClientRun> ClientRuns;
	// The controller receives mod calls and PlayerTick. UE2NetPlay owns movement prediction.
	FClientRun ControllerCalls;
	// Object inventories can be spread across many received events. A single
	// connection-wide reserve limits bursts and refills at a fixed real-time rate.
	static constexpr uint32 MaxRpcReserve = 128000000;
	static constexpr uint32 RpcRefillPerSecond = 8000000;
	uint32 ExtraRpcTokens = MaxRpcReserve;
	double LastRpcRefill = FPlatformTime::Seconds();
	/** Mirror -> its channel (every mirrored actor). */
	TMap<FUSObject*, int32> ChannelOf;
	/** Projectiles without a channel (bNetTemporary), and the native ones that show and fly them. */
	TMap<FUSObject*, TWeakObjectPtr<AActor>> Flown;
	/** Native ones whose script actor is gone. */
	TArray<TWeakObjectPtr<AActor>> FlownLeft;
	/** The sparks above the map's pickup bases (xPickUpBase.myEmitter), which our level has made. */
	TMap<FUSObject*, TWeakObjectPtr<AActor>> Sparks;
	bool bSparksKnown = false;
	/** What AddModInteractions has made. */
	TArray<FUSObject*> OwnInteractions;
	TUniquePtr<FUE2NetScriptVisuals> Visuals;
	int32 ClientStarted = 0, ClientSpawned = 0, ClientStopped = 0;
	double NextSummary = FPlatformTime::Seconds() + 30.0;
	double ClientSeconds = 0.0;

	// ---- mods' menus (UScript/UScriptGUI.h; Docs/UE2Net.md "Mod menus") ----
	/** -UE2ScriptMenus=0: Player.GUIController stays None (mods' menus do not open). */
	bool bMenus = true;
	TUniquePtr<FUSGUI> Gui;
	/** Keys a mod's code bound for itself (UTComp: "set input F5 MyMenu"): key name (lower case) -> console command. */
	TMap<FString, FString> ModBinds;
	static constexpr const TCHAR* ModBindsSection = TEXT("OpenUT2k4.ModBinds");

	FImpl(FUE2NetConnection& InConnection, UWorld* InWorld) : Connection(InConnection), World(InWorld)
	{
		FString M;
		if (FParse::Value(FCommandLine::Get(), TEXT("UE2ScriptHUD="), M))
		{
			Mode = M.Equals(TEXT("all"), ESearchCase::IgnoreCase) ? 2 : (M == TEXT("0") || M.Equals(TEXT("off"), ESearchCase::IgnoreCase) ? 0 : 1);
		}
		bLogFrames = FParse::Param(FCommandLine::Get(), TEXT("UE2ScriptHUDLog"));
		{
			FString Menus;
			if (FParse::Value(FCommandLine::Get(), TEXT("UE2ScriptMenus="), Menus))
			{
				bMenus = !(Menus == TEXT("0") || Menus.Equals(TEXT("off"), ESearchCase::IgnoreCase));
			}
		}
		if (Mode == 0 || !ArenaUScript::EnsureRuntime())
		{
			return;
		}
		FUSRuntime& RT = FUSRuntime::Get();
		FUSClass* LevelClass = RT.FindClass(TEXT("Engine.LevelInfo"));
		FUSClass* CanvasClass = RT.FindClass(TEXT("Engine.Canvas"));
		// a Viewport, as the local player's is (Pawn.IsLocallyControlled: Viewport(PlayerController(Controller).Player) != None)
		FUSClass* PlayerClass = RT.FindClass(TEXT("Engine.Viewport"));
		PlayerClass = PlayerClass ? PlayerClass : RT.FindClass(TEXT("Engine.Player"));
		if (!LevelClass || !CanvasClass || !RT.ActorClass)
		{
			UE_LOG(LogUE2Net, Warning, TEXT("UE2NetScriptHUD: the stock Engine classes are missing: server HUDs are not run"));
			return;
		}
		USProps().Resolve();
		FUE2PackageMap& Map = Connection.GetPackageMap();
		const TArray<FUE2PackageInfo>& Packages = Map.GetList();
		// UE2 opens all negotiated package tables before loading the level.
		// Renderer-only content also has a real package and linker in the VM.
		// Loading the tables does not run any map or mod code.
		TArray<FUSLinker*> Tables;
		Tables.SetNumZeroed(Packages.Num());
		FUSObject* MapPackage = nullptr;
		int32 MapIndex = INDEX_NONE;
		int32 Opened = 0;
		for (int32 Index = 0; Index < Packages.Num(); ++Index)
		{
			const FUE2PackageInfo& Info = Packages[Index];
			if (!Info.bGuidMatch || !FUSRuntime::IsGamePackage(Info.LocalPath) || IsDeniedPackage(Info.Name)) continue;
			FUSLinker* L = Map.GetVerifiedLinker(Index);
			if (!L) continue;
			Tables[Index] = L;
			VerifiedPackages.Add(L->PackageName);
			++Opened;
			if (Info.Name.Equals(Connection.GetMapName(), ESearchCase::IgnoreCase) && Info.LocalPath.EndsWith(TEXT(".ut2")))
			{
				MapPackage = L->PackageObject;
				MapIndex = Index;
			}
		}
		// UE2 verifies each package's import roots before bringing up MyLevel.
		// Keep the source linker relationships even for assets rendered by UE5.
		for (FUSLinker* L : Tables)
		{
			if (!L) continue;
			const TArray<FConvImport>& Imports = L->Pkg->Imports;
			for (int32 I = 0; I < Imports.Num(); ++I)
			{
				const FConvImport& Item = Imports[I];
				if (Item.PackageIndex == 0)
				{
					if (Item.ClassName == TEXT("Package") && VerifiedPackages.Contains(FName(*Item.Name))) L->GetImport(I);
					continue;
				}
				if (Item.PackageIndex > 0) continue;
				const int32 Owner = -(Item.PackageIndex + 1);
				if (!Imports.IsValidIndex(Owner) || Imports[Owner].PackageIndex != 0
					|| !VerifiedPackages.Contains(FName(*Imports[Owner].Name))) continue;
				if (Item.ClassName == TEXT("Class") && IsStockPackage(Imports[Owner].Name))
				{
					L->IndexToObject(-I - 1, true);
				}
				else if (L->PackageObject == MapPackage && Item.ClassName == TEXT("Package"))
				{
					L->GetImport(I);
				}
			}
		}
		// Native class registrations are visible before instances appear. Ordinary
		// script classes load through imports, the map and channel references. Eagerly
		// instantiating every unused class also constructs all its default subobjects.
		int32 Loaded = 0;
		for (int32 Index = 0; Index < Packages.Num(); ++Index)
		{
			const FUE2PackageInfo& Info = Packages[Index];
			FUSLinker* Linker = Tables[Index];
			if (!Linker || !IsStockPackage(Info.Name)) continue;
			const int32 Count = FMath::Min(Info.ObjectCount, Linker->NumExports());
			for (int32 I = 0; I < Count; ++I)
			{
				if (!Linker->IsTopLevelClass(I) || !(Linker->Pkg->Exports[I].Flags & USFlags::RF_Native)) continue;
				FUE2ObjectRef Ref;
				Ref.PackageIndex = Index;
				Ref.ExportIndex = I;
				if (Map.GetClass(Ref)) ++Loaded;
			}
		}
		UE_LOG(LogUE2Net, Verbose, TEXT("UE2NetScriptHUD: opened %d of %d package tables, loaded %d native class declarations"),
			Opened, Packages.Num(), Loaded);
		Script = MakeUnique<FUE2NetMirrorWorld>();
		if (!MapPackage)
		{
			MapPackage = Connection.GetMapName().IsEmpty() ? RT.GetTransientPackage() : RT.GetPackageObject(FName(*Connection.GetMapName()));
		}
		Script->XLevel = Script->ConstructObject(RT.FindClass(TEXT("Engine.Level")), MapPackage, TEXT("MyLevel"));
		Level = Script->ConstructObject(LevelClass, MapPackage, FName(TEXT("LevelInfo0")));
		Level->Flags |= USF_Actor;
		Script->Level = Level;
		USProps().Level.Set<FUSObject*>(Level, Level);
		USProps().XLevel.Set<FUSObject*>(Level, Script->XLevel);
		USProps().NetMode.Set<uint8>(Level, UE2_NM_Client);
		FUSWorld::FClientLevel& Travel = Script->Travel;
		Travel.Map = Connection.GetMapName();
		Travel.Host = Connection.GetSettings().Host;
		Travel.Port = Connection.GetSettings().Port;
		Travel.RemoteAddress = Connection.GetRemoteAddress();
		FUSObject* EntryPackage = RT.GetContentPackage(TEXT("Entry"));
		FUSObject* EntryLevel = Script->ConstructObject(RT.FindClass(TEXT("Engine.Level")), EntryPackage, TEXT("MyLevel"));
		Travel.Entry = Script->ConstructObject(LevelClass, EntryPackage, TEXT("LevelInfo0"));
		if (Travel.Entry)
		{
			USProps().Level.Set<FUSObject*>(Travel.Entry, Travel.Entry);
			USProps().XLevel.Set<FUSObject*>(Travel.Entry, EntryLevel);
			USProps().NetMode.Set<uint8>(Travel.Entry, 0); // NM_Standalone
		}
		// Each UE2 level has its own fallback volume. A newly spawned actor
		// starts there until the engine assigns a more specific volume.
		if (FUSClass* VolumeClass = RT.FindClass(TEXT("Engine.DefaultPhysicsVolume")))
		{
			for (FUSObject* Info : { Level, Travel.Entry })
			{
				if (!Info) continue;
				FUSObject* Volume = Script->ConstructObject(VolumeClass, Info->Outer, TEXT("DefaultPhysicsVolume0"));
				if (!Volume) continue;
				USProps().Level.Set<FUSObject*>(Volume, Info);
				USProps().XLevel.Set<FUSObject*>(Volume, USProps().XLevel.Get<FUSObject*>(Info));
				USProps().PhysicsVolume.Set<FUSObject*>(Volume, Volume);
				USProps().PhysicsVolume.Set<FUSObject*>(Info, Volume);
			}
		}
		if (Tables.IsValidIndex(MapIndex)) LoadMapActors(*Tables[MapIndex], MapIndex);
		// LevelInfo and HELLO use the same UE2 version constants. Include the actual
		// runtime in the display string, as well as our normal OpenUT2k4 LOGIN option.
		for (FUSObject* Info : { Level, Travel.Entry })
		{
			if (!Info) continue;
			if (FUSProperty* Version = Info->FindProperty(TEXT("EngineVersion")); Version && Version->Type == EUSType::Str)
			{
				*reinterpret_cast<FString*>(Info->Data + Version->Offset) = FString::Printf(
					TEXT("%d (OpenUT2k4 UE2 compatibility on UE %d.%d)"), Connection.GetClientVersion(), ENGINE_MAJOR_VERSION, ENGINE_MINOR_VERSION);
			}
			if (FUSProperty* Minimum = Info->FindProperty(TEXT("MinNetVersion")); Minimum && Minimum->Type == EUSType::Str)
			{
				*reinterpret_cast<FString*>(Info->Data + Minimum->Offset) = FString::FromInt(FUE2NetConnection::ClientMinVersion);
			}
		}
		// the map's LevelInfo.DefaultGameType (a real client has the map loaded; LevelInfo.GetGameClass falls back on it
		// until the GRI arrives: AnnouncerVoice.PrecacheAnnouncements in the controller's PostBeginPlay): the server's game
		if (FUSProperty* P = Level->FindProperty(TEXT("DefaultGameType")); P && P->Type == EUSType::Str && !Connection.GetGameClass().IsEmpty())
		{
			*reinterpret_cast<FString*>(Level->Data + P->Offset) = Connection.GetGameClass();
		}
		if (FUSProperty* P = Level->FindProperty(TEXT("TimeDilation")))
		{
			*reinterpret_cast<float*>(Level->Data + P->Offset) = 1.1f;
		}
		CanvasObj = Script->ConstructObject(CanvasClass, nullptr, FName(TEXT("Canvas0")));
		// The viewport belongs to the client that also owns the interaction master.
		FUSObject* Client = Script->ConstructObject(RT.FindClass(TEXT("Engine.Client")), nullptr, TEXT("Client0"));
		if (FUSObject* Engine = Script->ConstructObject(RT.FindClass(TEXT("Engine.GameEngine")), nullptr, TEXT("GameEngine0")))
		{
			SetObj(Engine, TEXT("Client"), Client);
			SetObj(Engine, TEXT("GLevel"), Script->XLevel);
			SetObj(Engine, TEXT("GEntry"), EntryLevel);
			if (FUSProperty* URL = Engine->FindProperty(TEXT("LastURL")); URL && URL->Type == EUSType::Struct && URL->Struct)
			{
				uint8* Data = Engine->Data + URL->Offset;
				auto SetField = [URL, Data](FName Name, EUSType Type, const auto& Value)
				{
					if (FUSProperty* Field = URL->Struct->FindPropertyByName(Name); Field && Field->Type == Type && Field->ArrayDim == 1 && Field->ElementSize == sizeof(Value))
					{
						Field->CopyComplete(Data + Field->Offset, reinterpret_cast<const uint8*>(&Value));
					}
				};
				SetField(TEXT("Protocol"), EUSType::Str, FString(TEXT("unreal")));
				SetField(TEXT("Host"), EUSType::Str, Travel.Host);
				SetField(TEXT("Port"), EUSType::Int, Travel.Port);
				SetField(TEXT("Map"), EUSType::Str, Travel.Map);
				SetField(TEXT("Valid"), EUSType::Int, int32(!Travel.Map.IsEmpty()));
			}
			if (FUSProperty* Sound = Engine->FindProperty(TEXT("UseSound")); Sound && Sound->Type == EUSType::Bool)
			{
				*reinterpret_cast<uint32*>(Engine->Data + Sound->Offset) = GEngine && GEngine->UseSound();
			}
		}
		PlayerObj = PlayerClass ? Script->ConstructObject(PlayerClass, Client, FName(TEXT("Viewport0"))) : nullptr;
		Script->BindLocalViewport(PlayerObj, CanvasObj);
		Script->BindNetwork(Connection);
		if (FUSClass* IMClass = RT.FindClass(TEXT("Engine.InteractionMaster")); IMClass && PlayerObj)
		{
			InteractionMaster = Script->ConstructObject(IMClass, nullptr, FName(TEXT("InteractionMaster0")));
			SetObj(InteractionMaster, TEXT("Client"), Client);
			SetObj(PlayerObj, TEXT("InteractionMaster"), InteractionMaster);
		}
		InitCanvasFonts();
		Script->bMakeNames = FParse::Param(FCommandLine::Get(), TEXT("MakeNames"));
		{
			FString C;
			if (FParse::Value(FCommandLine::Get(), TEXT("UE2ScriptClient="), C))
			{
				bClientCode = !(C == TEXT("0") || C.Equals(TEXT("off"), ESearchCase::IgnoreCase));
			}
		}
		Visuals = MakeUnique<FUE2NetScriptVisuals>(InWorld);
		Visuals->StandsFor = [this](FUSObject* O) -> AActor*
		{
			// (a shot that meets a turret or a part of it meets our vehicle that stands for it)
			FUSObject* Whole = USProps().Owner.Get<FUSObject*>(O);
			Whole = Whole && !Whole->IsPendingKill() && ChainHas(Whole->Class, TEXT("ASVehicle")) ? Whole : O;
			const USceneComponent* Native = ComponentOf(Whole);
			return Native ? Native->GetOwner() : nullptr;
		};
		Visuals->MovedBy = [this](FUSObject* O) -> USceneComponent*
		{
			const FClientRun* Run = ClientRuns.Find(O);
			return Run && Run->bShows && ChainHas(O->Class, TEXT("Projectile")) ? ComponentOf(O) : nullptr;
		};
		Script->PresentationWorld = InWorld;
		Script->OnClientSpawn = [this](FUSObject* A)
		{
			ClientRuns.Add(A);
			++ClientSpawned;
			OwnEmitters(A);
		};
		Script->PresentationLocation = [this](FUSObject* A, FVector& Out)
		{
			if (USceneComponent* C = ComponentOf(A))
			{
				Out = C->GetComponentLocation();
				return true;
			}
			if (AActor* V = Visuals ? Visuals->Find(A) : nullptr)
			{
				Out = V->GetActorLocation();
				return true;
			}
			return false;
		};
		Script->PresentationBone = [this](FUSObject* A, FName Bone, FTransform& Out)
		{
			USceneComponent* C = NativePartOf(A);
			C = C ? C : DrawnPartOf(A);
			if (!C)
			{
				return false;
			}
			Out = ArenaRuntimeSkeletal::GetBoneFrame(*C, C->DoesSocketExist(Bone) ? Bone : NAME_None);
			return true;
		};
		Script->PresentationBoneScale = [this](FUSObject* A, FName Bone, float Scale)
		{
			USceneComponent* C = NativePartOf(A);
			if (USkinnedMeshComponent* Mesh = Cast<USkinnedMeshComponent>(C ? C : DrawnPartOf(A)); Mesh && Mesh->GetBoneIndex(Bone) != INDEX_NONE)
			{
				// (only whether it is there at all: no stock code asks for a size in between, except for heads)
				Scale > 0.f ? Mesh->UnHideBoneByName(Bone) : Mesh->HideBoneByName(Bone, PBO_None);
			}
		};
		Script->InWay = [this](FUSObject* A, const FVector& From, const FVector& To, const FVector& Extent, TArray<AActor*>& Known, double& Time, FVector& Normal) -> AActor*
		{
			// (a trace never meets who does it; a gunner's seat is not the vehicle: that one pulls its camera in)
			const USceneComponent* C = GetObj(A, TEXT("VehicleBase")) ? nullptr : NativePartOf(A);
			const AActor* Self = C ? C->GetOwner() : nullptr;
			AActor* Met = nullptr;
			for (TActorIterator<AUE2NetVehicle> It(World.Get()); It; ++It)
			{
				TArray<AActor*> Riders;
				It->GetAttachedActors(Riders, true, true);
				Known.Add(*It);
				Known.Append(Riders);
				double At = 0.0;
				FVector N;
				if (*It != Self && It->FindShot(From, To, Extent, At, N) && (!Met || At < Time))
				{
					Met = *It;
					Time = At;
					Normal = N;
				}
			}
			const FUE2NetPlay* Play = FUE2NetPlay::Get();
			if (AActor* Me = Play && ChainHas(A->Class, TEXT("Vehicle")) ? Play->GetLocalPawn() : nullptr)
			{
				Known.Add(Me);
			}
			return Met;
		};
		Script->MirrorOf = [this](const AActor& Native) -> FUSObject*
		{
			const FUE2NetWorld* NW = FUE2NetWorld::Get();
			FUSObject* const* Mirror = NW ? Mirrors.Find(NW->FindChannelOf(&Native)) : nullptr;
			return Mirror && *Mirror && !(*Mirror)->IsPendingKill() ? *Mirror : nullptr;
		};
		Script->OnDestroyed = [this](FUSObject* A) { Forget(A); };
		Script->RemoteFilter = [this](FUSObject* A, FUSFunction* F) { return IsServerCall(A, F); };
		Script->RemoteSend = [this](FUSObject* A, FUSFunction* F, uint8* Parms) { SendServerCall(A, F, Parms); };
		RT.PlaceholderInit = [this](FUSObject* Obj) { Backend.InitPlaceholder(Obj); };
		RT.ConsoleCommandHook = [this](FUSObject* Self, const FString& Cmd, FString& Out) { return ScriptConsoleCommand(Self, Cmd, Out); };
		ModBinds = RT.GetUserConfigSection(ModBindsSection);
		RT.ContentObjectExists = [](const FString& Path, const FString& ClassName)
		{
			const TCHAR* Kind = ClassName == TEXT("Font") ? TEXT("fonts") : (ClassName == TEXT("Sound") ? TEXT("sounds") : nullptr);
			if (Kind)
			{
				return !ArenaRuntimeContent::FindCacheFileByObjectPath(Kind, Path, TEXT(".json")).IsEmpty();
			}
			if (ClassName != TEXT("Texture") && ClassName != TEXT("Material")) return false;
			return !ArenaRuntimeContent::FindCacheFileByObjectPath(TEXT("textures"), Path, TEXT(".json")).IsEmpty()
				|| (ClassName == TEXT("Material") && !ArenaRuntimeContent::FindCacheFileByObjectPath(TEXT("materials"), Path, TEXT(".json")).IsEmpty());
		};
		// LevelInfo.Title (not replicated; the scoreboards show it): the converted map's title, else its name
		{
			FString Title = Connection.GetMapName();
			if (const TSharedPtr<FJsonObject> MapJson = ReadJson(ArenaRuntimeMap::GetMapDir(Connection.GetMapName()) / TEXT("map.json")))
			{
				FString T;
				const TSharedPtr<FJsonObject>* LI = nullptr;
				if (MapJson->TryGetObjectField(TEXT("level_info"), LI) && (*LI)->TryGetStringField(TEXT("title"), T) && !T.IsEmpty())
				{
					Title = T;
				}
			}
			if (FUSProperty* P = Level->FindProperty(TEXT("Title")))
			{
				*reinterpret_cast<FString*>(Level->Data + P->Offset) = Title;
			}
		}
		// The map loader can build assets before any script touches them.
		// Resolve their package exports for FindObject and the object iterators.
		int32 BoundAssets = 0;
		for (const FString& Path : ArenaRuntimeContent::LoadedPackageAssets())
		{
			FString Package, Relative;
			if (!Path.Split(TEXT("."), &Package, &Relative)) continue;
			const FName Key(*Package, FNAME_Find);
			if (!VerifiedPackages.Contains(Key)) continue;
			FUSLinker* L = RT.Linkers.FindRef(Key);
			if (!L) continue;
			const int32 Ei = L->FindExport(Relative, FString());
			if (Ei == INDEX_NONE) continue;
			const uint32 Flags = L->Pkg->Exports[Ei].Flags;
			if ((Flags & (USFlags::RF_LoadForClient | USFlags::RF_NotForClient)) != USFlags::RF_LoadForClient) continue;
			FUSClass* C = L->GetExportClass(Ei);
			if (!C || IsDeniedPackage(C->GetPackageName().ToString()) || !C->EnsureLoaded()) continue;
			if ((ChainHas(C, TEXT("Material")) || ChainHas(C, TEXT("StaticMesh")) || ChainHas(C, TEXT("Sound"))
				|| ChainHas(C, TEXT("Mesh")) || ChainHas(C, TEXT("MeshAnimation")) || ChainHas(C, TEXT("Font")))
				&& L->GetExport(Ei)) ++BoundAssets;
		}
		UE_LOG(LogUE2Net, Verbose, TEXT("UE2NetScriptHUD: resolved %d live map assets in verified packages"), BoundAssets);
		// As in UE2 LoadMap, finish the object graph and collect before
		// replicated actors enter the world and their scripts can query it.
		RT.FinishLoadingFields(VerifiedPackages, NextMetadata);
		Script->RequestGarbageCollection();
		Script->CleanupDestroyed();
		bReady = true;
	}

	~FImpl()
	{
		if (bResumeFixedStep) FApp::SetUseFixedTimeStep(true);
		USCanvas::SetBackend(nullptr);
		if (bReady)
		{
			FUSRuntime::Get().PlaceholderInit = nullptr;
			FUSRuntime::Get().ContentObjectExists = nullptr;
			FUSRuntime::Get().ConsoleCommandHook = nullptr;
			Gui.Reset();
			ClearDefaultsRefs();
		}
		Script.Reset();
	}

	/**
	 * Script code may keep this world's objects in class defaults (default.X = ...; HUD fonts are placeholders, but a mod
	 * can store its settings object or an actor): those references are cleared before the world goes, like UE2 garbage
	 * collection would.
	 */
	void ClearDefaultsRefs()
	{
		for (FUSObject* O : Script->GetObjects())
		{
			O->Flags |= USF_PendingKill;
		}
		for (const TPair<FName, FUSLinker*>& KV : FUSRuntime::Get().Linkers)
		{
			FUSLinker* L = KV.Value;
			for (int32 Ei = 0; L && Ei < L->NumExports(); ++Ei)
			{
				FUSClass* C = L->IsTopLevelClass(Ei) ? static_cast<FUSClass*>(L->GetExport(Ei)) : nullptr;
				if (!C || !C->IsLoaded() || C->Defaults.Num() < C->PropertiesSize)
				{
					continue;
				}
				for (FUSProperty* P : C->RefProps)
				{
					for (int32 i = 0; i < P->ArrayDim; ++i)
					{
						P->CleanupRefs(C->Defaults.GetData() + P->Offset + i * P->ElementSize);
					}
				}
			}
		}
	}

	// ---- properties --------------------------------------------------------------------------------

	static void SetObj(FUSObject* O, const TCHAR* Name, FUSObject* V)
	{
		if (FUSProperty* P = O ? O->FindProperty(FName(Name)) : nullptr)
		{
			if ((P->Type == EUSType::Object || P->Type == EUSType::Class) && O->Data)
			{
				*reinterpret_cast<FUSObject**>(O->Data + P->Offset) = V;
			}
		}
	}

	static FUSObject* GetObj(FUSObject* O, const TCHAR* Name)
	{
		FUSProperty* P = O ? O->FindProperty(FName(Name)) : nullptr;
		return (P && (P->Type == EUSType::Object || P->Type == EUSType::Class) && O->Data) ? *reinterpret_cast<FUSObject**>(O->Data + P->Offset) : nullptr;
	}

	void InitCanvasFonts()
	{
		// UCanvas::Init: TinyFont / SmallFont / MedFont from the localized names; Font starts as the small font
		for (const TCHAR* Key : { TEXT("TinyFont"), TEXT("SmallFont"), TEXT("MedFont") })
		{
			FString Name;
			const FString NameKey = FString(Key) + TEXT("Name");
			if (FUSProperty* NP = CanvasObj->FindProperty(FName(*NameKey)))
			{
				Name = *reinterpret_cast<FString*>(CanvasObj->Data + NP->Offset);
			}
			if (!Name.IsEmpty())
			{
				SetObj(CanvasObj, Key, FUSRuntime::Get().FindObject(Name));
			}
		}
		if (!GetObj(CanvasObj, TEXT("SmallFont")))
		{
			SetObj(CanvasObj, TEXT("SmallFont"), FUSRuntime::Get().FindObject(TEXT("UT2003Fonts.FontEurostile9")));
		}
	}

	FUSObject* ResolveRef(const FUE2ObjectRef& R, int32 OwnerChannel, const FString& Key)
	{
		if (R.IsDynamic())
		{
			if (FUSObject* const* Hit = Mirrors.Find(R.Channel))
			{
				return *Hit;
			}
			if (Connection.GetActors().Contains(R.Channel) || OwnerChannel)
			{
				PendingRefs.Add(R.Channel, TPair<int32, FString>(OwnerChannel, Key));
			}
			return nullptr;
		}
		if (!R.IsStatic())
		{
			return nullptr;
		}
		const uint64 CacheKey = (uint64(uint32(R.PackageIndex)) << 32) | uint32(R.ExportIndex);
		if (FUSObject* const* Hit = StaticRefs.Find(CacheKey))
		{
			return *Hit;
		}
		FUE2PackageMap& PM = Connection.GetPackageMap();
		const FString Path = PM.GetObjectPath(R);
		const FString ClassName = PM.GetObjectClassName(R);
		FUSObject* Result = nullptr;
		if (ClassName == TEXT("Class"))
		{
			Result = PM.GetClass(R);
		}
		else
		{
			// a map actor that has a channel (bNoDelete actors placed in the map)
			for (const TPair<int32, FUSObject*>& KV : Mirrors)
			{
				const FUE2NetActor* A = Connection.GetActors().Find(KV.Key);
				if (A && A->bStatic && A->Archetype == R)
				{
					Result = KV.Value;
					break;
				}
			}
			FString Package;
			Path.Split(TEXT("."), &Package, nullptr);
			if (!Result && !Path.IsEmpty() && Package.Equals(Connection.GetMapName(), ESearchCase::IgnoreCase))
			{
				// a map actor without a channel (PRI.PlayerZone / PlayerLocation ...): a data copy of it, with its saved
				// properties from the map package (LocationName ...)
				Result = MapActorCopy(R);
			}
			else if (!Result && !Path.IsEmpty())
			{
				// textures, fonts, sounds, meshes ...: a placeholder of the right class (the same object script constants name)
				FUSRuntime& RT = FUSRuntime::Get();
				FUSClass* C = RT.FindLoadedClass(FName(*ClassName));
				Result = RT.GetPlaceholder(Path, C ? C : RT.GetIntrinsicClass(FName(*ClassName)));
			}
		}
		StaticRefs.Add(CacheKey, Result);
		return Result;
	}

	// Load the client side of MyLevel's actor table. No map events run here.
	// The level can refer forward to any actor, so establish the identities
	// first and then load their saved fields using this world's bindings.
	void LoadMapActors(FUSLinker& L, int32 PackageIndex)
	{
		FConvPackage& Map = *L.Pkg;
		const TArray<int32> Levels = Map.ExportsOfClass({ TEXT("Level") });
		if (Levels.IsEmpty() || !Script->XLevel) return;
		FConvObject* LevelObject = Map.GetObject(Levels[0]);
		if (!LevelObject) return;
		FConvReader Reader = LevelObject->NativeReader();
		const int32 Count = Reader.I32();
		Reader.I32(); // capacity
		if (Reader.bError || Count < 0 || Count > Reader.Remaining()) return;
		TArray<int32> Indices;
		TBitArray<> Seen(false, Map.Exports.Num());
		for (int32 I = 0; I < Count && !Reader.bError; ++I)
		{
			const int32 Ref = Reader.Index();
			if (Ref > 0 && Map.Exports.IsValidIndex(Ref - 1) && !Seen[Ref - 1])
			{
				Seen[Ref - 1] = true;
				Indices.Add(Ref - 1);
			}
		}
		if (Reader.bError) return;
		FUSEngineProps& P = USProps();
		FUSObject* Volume = P.PhysicsVolume.Get<FUSObject*>(Level);
		TMap<int32, FUSObject*> Bindings;
		Bindings.Add(Levels[0], Script->XLevel);
		int64 RemainingBytes = 128 * 1024 * 1024;
		for (int32 Ei : Indices)
		{
			if (Bindings.Contains(Ei)) continue;
			FUSObject*& Obj = Bindings.Add(Ei, nullptr);
			const FConvExport& Export = Map.Exports[Ei];
			if ((Export.Flags & (USFlags::RF_LoadForClient | USFlags::RF_NotForClient)) != USFlags::RF_LoadForClient) continue;
			FUSClass* C = L.GetExportClass(Ei);
			if (!C || IsDeniedPackage(C->GetPackageName().ToString()) || !C->EnsureLoaded() || !C->IsChildOf(RTActor())) continue;
			if (C == Level->Class) Obj = Level;
			else if (Volume && C == Volume->Class) Obj = Volume;
			else
			{
				const int64 Size = sizeof(FUSObject) + int64(C->PropertiesSize);
				if (Size > RemainingBytes) continue;
				RemainingBytes -= Size;
				Obj = Script->ConstructObject(C, Level->Outer, FName(*Export.Name));
			}
		}
		FUSPropRef ClientAuthority;
		ClientAuthority.Resolve(RTActor(), TEXT("bClientAuthoritative"));
		for (const auto& Item : Bindings)
		{
			FUSObject* O = Item.Value;
			if (!O) continue;
			O->Linker = &L;
			O->ExportIndex = Item.Key;
			if (O == Level || O == Script->XLevel || O == Volume) continue;
			if (!L.LoadInstanceProperties(Item.Key, O, &Bindings)
				|| (!P.bStatic.Get<uint32>(O) && !P.bNoDelete.Get<uint32>(O) && !ChainHas(O->Class, TEXT("xEmitter"))))
			{
				Script->MarkPendingKill(O);
				continue;
			}
			O->ObjectFlags = (Map.Exports[Item.Key].Flags & USFlags::RF_LoadMask) | USFlags::RF_HasStack;
			O->InitIdentityFields();
			P.Level.Set<FUSObject*>(O, Level);
			P.XLevel.Set<FUSObject*>(O, Script->XLevel);
			P.SetInitialVolume(O, Volume);
			if (!ClientAuthority.Get<uint32>(O))
			{
				const uint8 Role = P.Role.Get<uint8>(O);
				P.Role.Set<uint8>(O, P.RemoteRole.Get<uint8>(O));
				P.RemoteRole.Set<uint8>(O, Role);
			}
			FUE2NetMirrorWorld::NoScriptShadows(O);
			++MapCopies;
		}
		for (const auto& Item : Bindings)
		{
			const uint64 Key = (uint64(uint32(PackageIndex)) << 32) | uint32(Item.Key);
			StaticRefs.Add(Key, Item.Value && !Item.Value->IsPendingKill() ? Item.Value : nullptr);
		}
		Script->CleanupDestroyed();
	}

	FUSObject* MapActorCopy(const FUE2ObjectRef& R)
	{
		FUSLinker* L = Connection.GetPackageMap().GetVerifiedLinker(R.PackageIndex);
		FUSClass* C = L ? L->GetExportClass(R.ExportIndex) : nullptr;
		if (!C || !C->EnsureLoaded() || !RTActor() || !C->IsChildOf(RTActor()) || IsDeniedPackage(C->GetPackageName().ToString()))
		{
			return nullptr;
		}
		FUSObject* O = Script->ConstructObject(C, Level->Outer, FName(*L->GetExportName(R.ExportIndex)));
		if (O)
		{
			L->LoadInstanceProperties(R.ExportIndex, O);
			USProps().Level.Set<FUSObject*>(O, Level);
			USProps().XLevel.Set<FUSObject*>(O, Script->XLevel);
			++MapCopies;
		}
		return O;
	}

	bool WriteValue(FUSProperty* P, uint8* Addr, const FUE2NetValue& V, int32 OwnerChannel, const FString& Key)
	{
		using EK = FUE2NetValue::EKind;
		switch (P->Type)
		{
		case EUSType::Byte: *Addr = uint8(V.Kind == EK::Float ? int32(V.F) : V.I); return true;
		case EUSType::Int: *reinterpret_cast<int32*>(Addr) = V.Kind == EK::Float ? int32(V.F) : V.I; return true;
		case EUSType::Bool: *reinterpret_cast<uint32*>(Addr) = V.I != 0 ? 1u : 0u; return true;
		case EUSType::Float: *reinterpret_cast<float*>(Addr) = V.Kind == EK::Float ? V.F : float(V.I); return true;
		case EUSType::Name: *reinterpret_cast<FName*>(Addr) = V.Kind == EK::Name ? V.N : FName(*V.S); return true;
		case EUSType::Str: *reinterpret_cast<FString*>(Addr) = V.GetScriptText(); return true;
		case EUSType::Array: return true; // UE2 does not send the contents of a dynamic array.
		case EUSType::Object:
		case EUSType::Class:
			*reinterpret_cast<FUSObject**>(Addr) = ResolveRef(V.Obj, OwnerChannel, Key);
			return true;
		case EUSType::Struct:
		{
			if (V.Kind == EK::Vector && P->ElementSize >= int32(sizeof(FUSVector)))
			{
				*reinterpret_cast<FUSVector*>(Addr) = FUSVector(V.V.X, V.V.Y, V.V.Z);
				return true;
			}
			if (V.Kind == EK::Rotator && P->ElementSize >= int32(sizeof(FUSRotator)))
			{
				*reinterpret_cast<FUSRotator*>(Addr) = FUSRotator(V.R.X, V.R.Y, V.R.Z);
				return true;
			}
			if (V.Kind == EK::Plane && P->ElementSize >= int32(sizeof(FUSPlane)))
			{
				FUSPlane& Pl = *reinterpret_cast<FUSPlane*>(Addr);
				Pl.X = V.P.X;
				Pl.Y = V.P.Y;
				Pl.Z = V.P.Z;
				Pl.W = V.P.W;
				return true;
			}
			if (V.Kind == EK::Struct && P->Struct)
			{
				for (const TPair<FName, FUE2NetValue>& M : V.Members)
				{
					FString Name;
					int32 Index = 0;
					SplitKey(M.Key.ToString(), Name, Index);
					FUSProperty* MP = P->Struct->FindPropertyByName(FName(*Name));
					if (MP && Index >= 0 && Index < MP->ArrayDim)
					{
						WriteValue(MP, Addr + MP->Offset + Index * MP->ElementSize, M.Value, 0, FString());
					}
				}
				return true;
			}
			return false;
		}
		default:
			return false;
		}
	}

	void WriteKey(FUSObject* O, const FUE2NetActor& A, const FString& Key)
	{
		const FUE2NetValue* V = A.Properties.Find(Key);
		if (!V || !O->Data)
		{
			return;
		}
		FString Name;
		int32 Index = 0;
		SplitKey(Key, Name, Index);
		// UE2's server swaps Role and RemoteRole before replicating an actor (UActorChannel::ReplicateActor), so the wire
		// already holds the client's roles: our pawn and controller ROLE_AutonomousProxy, the rest ROLE_SimulatedProxy
		if (Name == TEXT("Role") || Name == TEXT("RemoteRole"))
		{
			(Name == TEXT("Role") ? USProps().Role : USProps().RemoteRole).Set<uint8>(O, uint8(V->I));
			return;
		}
		FUSProperty* P = O->FindProperty(FName(*Name));
		if (!P || Index < 0 || Index >= P->ArrayDim)
		{
			return;
		}
		WriteValue(P, O->Data + P->Offset + Index * P->ElementSize, *V, A.Channel, Key);
	}

	// ---- mirror ------------------------------------------------------------------------------------

	void Open(const FUE2NetActor& A)
	{
		if (!bReady || A.bBroken || !A.Class || Mirrors.Contains(A.Channel))
		{
			return;
		}
		if (IsDeniedPackage(A.Class->GetPackageName().ToString()))
		{
			++Denied;
			return;
		}
		if (!A.Class->EnsureLoaded() || !RTActor() || !A.Class->IsChildOf(RTActor()))
		{
			++Skipped;
			return;
		}
		// Record the actor before construction and startup callbacks can fail.
		const bool bAntiTCCSecurity = IsAntiTCCSecurity(A.Class);
		if (bAntiTCCSecurity) Connection.AntiTCCSession.bSeen = true;
		FUSRuntime::Get().FinishLoadingFields(VerifiedPackages, NextMetadata);
		FUSObject* O = nullptr;
		if (A.bStatic && A.Archetype.IsStatic())
		{
			const uint64 Key = (uint64(uint32(A.Archetype.PackageIndex)) << 32) | uint32(A.Archetype.ExportIndex);
			FUSObject* Existing = StaticRefs.FindRef(Key);
			if (Existing && Existing->Class == A.Class && !Existing->IsPendingKill() && !ChannelOf.Contains(Existing)) O = Existing;
		}
		const bool bFromMap = O != nullptr;
		if (ChainHas(A.Class, TEXT("LevelInfo")))
		{
			O = Level; // the level's replicated values go into our Level
		}
		else if (!O)
		{
			O = Script->ConstructObject(A.Class, Level->Outer, NAME_None);
			FUE2NetMirrorWorld::NoScriptShadows(O);
		}
		if (!O)
		{
			++Skipped;
			return;
		}
		++Mirrored;
		Mirrors.Add(A.Channel, O);
		if (A.bStatic && A.Archetype.IsStatic())
		{
			// Replace a cached miss if the actor became available with this channel.
			const uint64 Key = (uint64(uint32(A.Archetype.PackageIndex)) << 32) | uint32(A.Archetype.ExportIndex);
			StaticRefs.Add(Key, O);
		}
		if (O != Level && ChainHas(A.Class, TEXT("GameReplicationInfo")) && !GetObj(Level, TEXT("GRI")))
		{
			// GameReplicationInfo.PostBeginPlay: Level.GRI (stock GRIs run no client code here; the announcer's
			// PrecacheAnnouncements reads Level.GetGameClass() through it)
			SetObj(Level, TEXT("GRI"), O);
		}
		FUSEngineProps& P = USProps();
		if (O != Level && !bFromMap)
		{
			P.Level.Set<FUSObject*>(O, Level);
			P.XLevel.Set<FUSObject*>(O, Script->XLevel);
			P.Tag.Set<FName>(O, A.Class->Name);
			P.SetInitialVolume(O, P.PhysicsVolume.Get<FUSObject*>(Level));
			// SpawnActor exchanges the roles on a remotely spawned instance.
			// Replicated fields can replace these defaults after spawn events.
			P.Role.Set<uint8>(O, A.bStatic ? UE2_ROLE_SimulatedProxy : P.RemoteRole.Get<uint8>(O));
			P.RemoteRole.Set<uint8>(O, UE2_ROLE_Authority);
			if (!A.bStatic)
			{
				P.Location.Set<FUSVector>(O, FUSVector(A.SpawnLocation.X, A.SpawnLocation.Y, A.SpawnLocation.Z));
				P.Rotation.Set<FUSRotator>(O, FUSRotator(A.SpawnRotation.X, A.SpawnRotation.Y, A.SpawnRotation.Z));
			}
		}
		ChannelOf.Add(O, A.Channel);
		// As in UActorChannel, the controller is a remotely spawned actor
		// before it becomes the local viewport's player. Keep the same order
		// of spawn callbacks, initial properties and PostNetBeginPlay.
		const bool bController = bClientCode && !PCChannel && ChainHas(A.Class, TEXT("PlayerController"))
			&& Connection.FindPlayerControllerChannel() == A.Channel;
		const bool bFlies = IsFlownByScript(A) || IsDropped(A);
		const bool bRun = bController || (bClientCode && O != Level && (bFlies || ShouldRunClient(A.Class)));
		if (bRun)
		{
			if (bController)
			{
				PCChannel = A.Channel;
				bOpeningPC = true;
				ControllerCalls = {};
			}
			else
			{
				FClientRun& Run = ClientRuns.Add(O);
				Run.bMirrored = true;
				Run.bGun = IsGun(A.Class);
				Run.bShows = bFlies || (!A.bStatic && IsDrawnByScript(A.Class));
				++ClientStarted;
				OwnEmitters(O);
				if (ChainHas(A.Class, TEXT("Info")))
				{
					FindSparks();
				}
			}
			SyncClientLocations();
			// PreBeginPlay through SetInitialState run before the initial property block.
			for (const TCHAR* E : { TEXT("PreBeginPlay"), TEXT("BeginPlay"), TEXT("PostBeginPlay"), TEXT("SetInitialState") })
			{
				CallClientEvent(O, E);
				if (O->IsPendingKill()) return;
			}
		}
		P.UpdateNetOwner(O);
		const uint32* Trigger = bRun ? PropPtr<uint32>(O, TEXT("bClientTrigger")) : nullptr;
		const uint32 OldTrigger = Trigger ? *Trigger : 0;
		for (const TPair<FString, FUE2NetValue>& KV : A.Properties)
		{
			WriteKey(O, A, KV.Key);
		}
		// references to this channel that arrived before it opened
		TArray<TPair<int32, FString>> Waiting;
		PendingRefs.MultiFind(A.Channel, Waiting);
		PendingRefs.Remove(A.Channel);
		for (const TPair<int32, FString>& W : Waiting)
		{
			FUSObject* const* Owner = Mirrors.Find(W.Key);
			const FUE2NetActor* OA = Connection.GetActors().Find(W.Key);
			if (Owner && OA)
			{
				WriteKey(*Owner, *OA, W.Value);
			}
		}
		if (ChainHas(A.Class, TEXT("Weapon")))
		{
			// Weapon.InitWeaponFires (native, run by PostBeginPlay on every client): the fire mode objects, which the HUD
			// asks for the ammo class (Weapon.GetAmmoClass) and the charge bar
			InitWeaponFires(O);
		}
		if (ChainHas(A.Class, TEXT("GameReplicationInfo")))
		{
			// GameReplicationInfo.PostBeginPlay: Level.GRI; PostNetBeginPlay: the local controller's GameReplicationInfo
			GRI = O;
			P.GRI.Set<FUSObject*>(Level, O);
			// GameReplicationInfo.PostBeginPlay: SetTimer(Level.TimeDilation, true); its client Timer counts ElapsedTime and
			// RemainingTime (replicated once), which scoreboards show
			P.TimerRate.Set<float>(O, P.TimeDilation.Get<float>(Level));
			P.bTimerLoop.Set<uint32>(O, 1u);
			P.TimerCounter.Set<float>(O, 0.f);
			Script->TimerOnly.AddUnique(O);
		}
		if (ChainHas(A.Class, TEXT("PlayerReplicationInfo")))
		{
			bPRIsDirty = true;
		}
		bool bCalledPostNetBeginPlay = false;
		if (bRun)
		{
			if (A.bInitialFields || !A.Properties.IsEmpty()) NotifyReceive(O, OldTrigger);
			// In 3374 the initial ClientSetHUD can precede the controller's
			// PostNetBeginPlay. HandleClientPlayer attaches the viewport last.
			if (bController && A.bFirstFieldBlock && Connection.OnInitialBunchComplete) return;
			bCalledPostNetBeginPlay = CallClientEvent(O, TEXT("PostNetBeginPlay"));
		}
		if (ChainHas(A.Class, TEXT("Security")))
		{
			const FClientRun* Run = ClientRuns.Find(O);
			if (bAntiTCCSecurity)
			{
				Connection.AntiTCCSession.bStarted |= bCalledPostNetBeginPlay && Run && !Run->bOff && !Run->Errors;
			}
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: Security actor on channel %d, PostNetBeginPlay %s, client script %s, startup errors %d"),
				A.Channel, bCalledPostNetBeginPlay ? TEXT("called") : TEXT("not called"),
				!Run ? TEXT("inactive") : Run->bOff ? TEXT("stopped") : TEXT("active"), Run ? Run->Errors : 0);
		}
		if (bController) bOpeningPC = false;
		CheckPlayerController();
	}

	/**
	 * xPickUpBase.PostBeginPlay (the map's own events don't run here): each base knows its sparks, so that a mutator's client code
	 * can take them away. (Such a mutator also hides the bases themselves; a level that is running goes on showing them, being static.)
	 */
	void FindSparks()
	{
		FUSClass* Usual = bSparksKnown || !World.IsValid() ? nullptr : FUSRuntime::Get().FindClass(TEXT("Engine.Emitter"));
		if (!Usual)
		{
			return;
		}
		bSparksKnown = true;
		TMap<FName, FUSObject*> Bases;
		for (const TPair<uint64, FUSObject*>& KV : StaticRefs)
		{
			if (KV.Value && !KV.Value->IsPendingKill() && ChainHas(KV.Value->Class, TEXT("xPickUpBase")))
			{
				Bases.Add(KV.Value->Name, KV.Value);
			}
		}
		FUSEngineProps& P = USProps();
		for (TActorIterator<AArenaEmitter> It(World.Get()); It; ++It)
		{
			const int32 Tag = It->Tags.Find(ArenaRuntimeMap::PickupSparksTag);
			FUSObject* Base = Tag != INDEX_NONE && It->Tags.IsValidIndex(Tag + 1) ? Bases.FindRef(It->Tags[Tag + 1]) : nullptr;
			FUSObject* Kind = GetObj(Base, TEXT("SpiralEmitter"));
			FUSClass* Class = Kind ? static_cast<FUSClass*>(Kind) : Usual;
			if (FUSObject* Emitter = Base && Class->EnsureLoaded() ? Script->ConstructObject(Class, Level->Outer, NAME_None) : nullptr)
			{
				FUE2NetMirrorWorld::NoScriptShadows(Emitter);
				P.Level.Set<FUSObject*>(Emitter, Level);
				P.XLevel.Set<FUSObject*>(Emitter, Script->XLevel);
				P.Location.Set<FUSVector>(Emitter, USUnits::ToUE2(It->GetActorLocation()));
				SetObj(Base, TEXT("myEmitter"), Emitter);
				Sparks.Add(Emitter, *It);
			}
		}
	}

	void InitialBunchComplete(const FUE2NetActor& A)
	{
		if (!bOpeningPC || A.Channel != PCChannel) return;
		CallClientEvent(GetPC(), TEXT("PostNetBeginPlay"));
		bOpeningPC = false;
		CheckPlayerController();
	}

	// ---- mods' client-side code -----------------------------------------------------------------------

	/**
	 * Test hook (development builds, -UE2ScriptVoting): xVoting's VotingReplicationInfo runs its client code here too
	 * (its map and game lists fill from the server's ReceiveMapInfo / ReceiveGameConfig), its calls to the server are
	 * dropped (our native map vote answers them), so xVoting's script pages can be opened with real data
	 * (`ModMenuOpen xVoting.MapVotingPage`: the multi-column map list, its headers and sorting).
	 */
	static bool ScriptVotingTest()
	{
#if UE_BUILD_SHIPPING
		return false;
#else
		static const bool bOn = FParse::Param(FCommandLine::Get(), TEXT("UE2ScriptVoting"));
		return bOn;
#endif
	}

	static bool IsScriptVotingInfo(const FUSClass* C)
	{
		return C && ScriptVotingTest() && ChainHas(C, TEXT("VotingReplicationInfoBase"));
	}

	static bool IsAntiTCCSecurity(FUSClass* C)
	{
		return C && C->GetPackageName().ToString().StartsWith(TEXT("AntiTCC"), ESearchCase::IgnoreCase) && ChainHas(C, TEXT("Security"));
	}

	/** The guns of vehicles: their code shows their shots, its flashes, beams, tracers and what is hit. */
	static bool IsGun(const FUSClass* C)
	{
		return ChainHas(C, TEXT("ONSWeapon"));
	}

	/** Package UT2k4Assault or UT2k4AssaultFull. */
	static bool IsOfAssault(const FUSClass* C)
	{
		return C && C->GetPackageName().ToString().StartsWith(TEXT("UT2k4Assault"), ESearchCase::IgnoreCase);
	}

	/** UE2 gives each Emitter its own ParticleEmitters (script changes them while it plays: UpdateChargeBeam). */
	static void OwnEmitters(FUSObject* A)
	{
		if (ChainHas(A->Class, TEXT("Emitter")))
		{
			USActors::InstanceSubobjects(A, TEXT("Emitters"));
		}
	}

	/**
	 * Projectiles that fly and look as their own code has it: those of mods, and of UT2004's the ones that it steers. (Those that seek
	 * a target; three rockets shot close together, which fly around each other; a Cicada's and a fighter's drop out first, and the
	 * former then spiral; mines run.) An actor of ours goes where it says and finds out what they meet. The others fly as ours know it,
	 * and look so (ArenaProjectileLook.h).
	 */
	static bool IsFlownByScript(const FUE2NetActor& A)
	{
		FUSClass* C = A.Class;
		if (A.bStatic || !ChainHas(C, TEXT("Projectile")))
		{
			return false;
		}
		const FString Pkg = C->GetPackageName().ToString();
		if (!IsStockPackage(Pkg) || (ChainHas(C, TEXT("RocketProj")) && A.Properties.Contains(TEXT("FlockIndex"))))
		{
			return ShouldRunClient(C) || IsStockPackage(Pkg);
		}
		const TCHAR* const Steered[] = { TEXT("SeekingRocketProj"), TEXT("ONSAVRiLRocket"), TEXT("ONSAttackCraftMissle"), TEXT("ONSBomberRocketProjectile"),
			TEXT("ONSDualACRocket"), TEXT("PROJ_SpaceFighter_Rocket"), TEXT("ONSMineProjectile") };
		return Algo::AnyOf(Steered, [C](const TCHAR* Name) { return ChainHas(C, Name); });
	}

	/**
	 * A pickup that somebody has just let drop (a dead player's weapon; those of the map and of its bases never fall). The server
	 * says once from where and how fast: the client lets it fall, lie, and go in a cloud of sparks (UTWeaponPickup.ClientTrigger).
	 */
	static bool IsDropped(const FUE2NetActor& A)
	{
		constexpr int32 PHYS_Falling = 2;
		const FUE2NetValue* Physics = A.bStatic || !ChainHas(A.Class, TEXT("Pickup")) ? nullptr : A.Properties.Find(TEXT("Physics"));
		return Physics && Physics->I == PHYS_Falling;
	}

	/**
	 * What else of the server's is drawn as its script has it: turrets, sentinels and fighters of Assault (the script builds them of
	 * base, swivel and gun, lets them move, shoot and blow up), and the effects that last, of which we have nothing of our own.
	 */
	static bool IsDrawnByScript(FUSClass* C)
	{
		return ChainHas(C, TEXT("ASVehicle")) || FUE2NetWorld::IsLastingEffect(C);
	}

	/**
	 * Actors that run their client code: what a UE2 client runs of a replicated actor (simulated functions, its Tick / Timer /
	 * simulated state code) for the guns of vehicles, the turrets of Assault with their weapons (what who sits in one sees of it, and
	 * his shots) and these weapons' attachments (WA_...: what everybody sees of the shots), effects that last, and the classes of a mod's package (UT2004's own others are shown by our native code),
	 * except controllers and HUDs (run by the script HUD). Among them are the mutators and other Info actors that a server
	 * sends: many add the mod's interactions in their Tick (a vote menu, a talking icon, a zoom with the mouse wheel) or take
	 * away what the level has made (Instagib, IK_STORM_V4b: the sparks above the pickup bases); so do UT2004's own mutators.
	 */
	static bool ShouldRunClient(FUSClass* C)
	{
		if (IsScriptVotingInfo(C) || IsGun(C) || IsDrawnByScript(C) || (IsOfAssault(C) && (ChainHas(C, TEXT("xWeaponAttachment")) || ChainHas(C, TEXT("Weapon")))))
		{
			return true;
		}
		const FString Pkg = C ? C->GetPackageName().ToString() : FString();
		return C && !IsDeniedPackage(Pkg) && (!IsStockPackage(Pkg) || ChainHas(C, TEXT("Mutator")))
			&& !ChainHas(C, TEXT("Controller")) && !ChainHas(C, TEXT("HUD"));
	}

	/** The native component that shows a mirrored actor (its channel's), else null. */
	USceneComponent* ComponentOf(FUSObject* O) const
	{
		if (const TWeakObjectPtr<AActor>* Native = O ? Flown.Find(O) : nullptr)
		{
			return Native->IsValid() ? (*Native)->GetRootComponent() : nullptr;
		}
		const int32* Ch = O ? ChannelOf.Find(O) : nullptr;
		FUE2NetWorld* NW = Ch ? FUE2NetWorld::Get() : nullptr;
		return NW ? NW->GetChannelComponent(*Ch) : nullptr;
	}

	/** The same of what is not drawn from its script object. */
	USceneComponent* NativePartOf(FUSObject* O) const
	{
		const FClientRun* R = O ? ClientRuns.Find(O) : nullptr;
		return R && R->bShows ? nullptr : ComponentOf(O);
	}

	/** Of a script object that is drawn: its mesh, else its place. */
	USceneComponent* DrawnPartOf(FUSObject* O) const { return Visuals ? Visuals->FindBody(O) : nullptr; }

	FClientRun* CallBudget(FUSObject* O)
	{
		return bClientCode && O && O == GetPC() ? &ControllerCalls : ClientRuns.Find(O);
	}

	/** Stop an actor after three script errors or one call exceeding the remaining token budget. */
	bool RunGuarded(FUSObject* O, TFunctionRef<void()> Fn)
	{
		FClientRun* R = CallBudget(O);
		if (!R || R->bOff || !O || O->IsPendingKill())
		{
			return false;
		}
		const uint64 Tokens = USVM::GStatTokens, Aborts = USVM::GStatAborts;
		const uint64 VisitsBefore = USVM::GStatObjectVisits;
		const double T0 = FPlatformTime::Seconds();
		const bool bWasClient = Script->bClientScope;
		Script->bClientScope = true;
		Fn();
		Script->bClientScope = bWasClient;
		ClientSeconds += FPlatformTime::Seconds() - T0;
		R = CallBudget(O);
		if (!R)
		{
			return true;
		}
		R->Errors += USVM::GStatAborts != Aborts ? 1 : 0;
		const uint64 Used = USVM::GStatTokens - Tokens;
		constexpr uint64 CallLimit = 1000000;
		const uint64 Extra = Used > CallLimit ? Used - CallLimit : 0;
		const uint64 Visits = USVM::GStatObjectVisits - VisitsBefore;
		uint64 Available = 0;
		if (Extra && Visits && DeliveringActor == O)
		{
			// Refill at the start time of this event. Neither the number of actors
			// nor the frame rate changes the rate. Tick and ordinary RPCs retain
			// their original limit, as do the VM's recursion and runaway guards.
			const double Elapsed = FMath::Clamp(T0 - LastRpcRefill, 0.0, double(MaxRpcReserve) / RpcRefillPerSecond);
			LastRpcRefill = FMath::Max(LastRpcRefill, T0);
			ExtraRpcTokens = FMath::Min(MaxRpcReserve, ExtraRpcTokens + uint32(Elapsed * RpcRefillPerSecond));
			Available = FMath::Min<uint64>(ExtraRpcTokens, Visits * 1024);
		}
		if (Extra && Extra <= Available)
		{
			ExtraRpcTokens -= uint32(Extra);
			UE_LOG(LogUE2Net, Verbose, TEXT("UE2NetScriptHUD: %s received event used %llu tokens, %llu object visits, %u extra tokens remain"),
				*O->GetName(), Used, Visits, ExtraRpcTokens);
		}
		if ((R->Errors >= 3 || Extra > Available) && !R->bOff)
		{
			R->bOff = true;
			++ClientStopped;
			UE_LOG(LogUE2Net, Warning, TEXT("UE2NetScriptHUD: stopped %s (%s), %d script errors, last call %llu tokens (limit %llu), %llu object visits"),
				*O->GetName(), *O->Class->GetPathName(), R->Errors, Used, CallLimit + Available, Visits);
		}
		if ((R->Errors || R->bOff) && IsAntiTCCSecurity(O->Class))
		{
			Connection.AntiTCCSession.bScriptError |= R->Errors > 0;
			Connection.AntiTCCSession.bStopped |= R->bOff;
		}
		return true;
	}

	bool CallClientEvent(FUSObject* O, const TCHAR* Name)
	{
		bool bCalled = false;
		RunGuarded(O, [&]() { bCalled = USActors::CallEvent(O, Name); });
		return bCalled;
	}

	/** Forgets client-code actors that are gone (before the world frees them). */
	/**
	 * A mirrored actor goes (script destroyed it, its channel closed): every map that keeps it by pointer lets go before
	 * CleanupDestroyed frees it. A destroyed replicated actor is detached from its channel, as UE2 detaches torn off and
	 * temporary actors; the channel's close later finds nothing.
	 */
	void Forget(FUSObject* O)
	{
		if (!O)
		{
			return;
		}
		if (Level && O != Level && GetObj(Level, TEXT("GRI")) == O)
		{
			SetObj(Level, TEXT("GRI"), nullptr);
		}
		if (const int32* Ch = ChannelOf.Find(O))
		{
			FUSObject* const* M = Mirrors.Find(*Ch);
			if (M && *M == O)
			{
				Mirrors.Remove(*Ch);
				if (*Ch == PCChannel)
				{
					PCChannel = 0;
					bOpeningPC = false;
					bPCInitialised = false;
					Script->LocalPC = nullptr;
				}
			}
			ChannelOf.Remove(O);
		}
		if (O == GRI)
		{
			GRI = nullptr;
			USProps().GRI.Set<FUSObject*>(Level, nullptr);
		}
		for (auto It = StaticRefs.CreateIterator(); It; ++It)
		{
			if (It.Value() == O)
			{
				It.RemoveCurrent();
			}
		}
		ForgetSeat(O);
		Script->TimerOnly.Remove(O);
		Script->LocalActors.Remove(O);
		ClientRuns.Remove(O);
		if (TWeakObjectPtr<AActor> Native; Flown.RemoveAndCopyValue(O, Native))
		{
			FlownLeft.Add(Native);
		}
		if (TWeakObjectPtr<AActor> Native; Sparks.RemoveAndCopyValue(O, Native) && Native.IsValid())
		{
			Native->Destroy();
		}
		if (Visuals)
		{
			Visuals->Forget(O);
		}
		bPRIsDirty = true;
	}

	/** That was the vehicle we sit in (a server can close it before it tells us that we are out), or what is shown around the eye there. */
	void ForgetSeat(const FUSObject* O)
	{
		SeatObj = O == SeatObj ? nullptr : SeatObj;
		SeatEntered = O == SeatEntered ? nullptr : SeatEntered;
		if (Visuals && Visuals->SeenFrom == O)
		{
			Visuals->SeenFrom = nullptr;
		}
		if (Visuals && Visuals->OnView.Obj == O)
		{
			Visuals->OnView = {};
		}
	}

	/** Before the world frees its pending kill objects: nothing of ours may point at them. */
	void ForgetDestroyed()
	{
		TArray<FUSObject*> Dead;
		for (const TPair<int32, FUSObject*>& KV : Mirrors)
		{
			if (KV.Value && KV.Value->IsPendingKill())
			{
				Dead.Add(KV.Value);
			}
		}
		for (const TPair<FUSObject*, int32>& KV : ChannelOf)
		{
			if (KV.Key && KV.Key->IsPendingKill())
			{
				Dead.AddUnique(KV.Key);
			}
		}
		for (FUSObject* O : Dead)
		{
			Forget(O);
		}
		PurgeClientRuns();
	}

	void PurgeClientRuns()
	{
		for (auto It = ClientRuns.CreateIterator(); It; ++It)
		{
			if (!It.Key() || It.Key()->IsPendingKill())
			{
				if (Visuals)
				{
					Visuals->Forget(It.Key());
				}
				It.RemoveCurrent();
			}
		}
	}

	/** Actor.LastRenderTime, which the renderer sets: effects are left out for what nobody sees. */
	void SyncRenderTime(FUSObject* O, const USceneComponent* C)
	{
		const UPrimitiveComponent* Drawn = Cast<UPrimitiveComponent>(C);
		float* Last = Drawn ? PropPtr<float>(O, TEXT("LastRenderTime")) : nullptr;
		if (Last)
		{
			*Last = TimeSeconds - float(Drawn->GetWorld()->GetTimeSeconds() - Drawn->GetLastRenderTimeOnScreen());
		}
	}

	/** A mirror gets the place of what shows it: a pawn's or vehicle's own (not its mesh's), or that part's. */
	static void PlaceAsShown(FUSObject* O, const USceneComponent& C)
	{
		const AActor* Owner = C.GetOwner();
		const bool bActorPlace = Owner && (&C == Owner->GetRootComponent() || (C.IsA<USkeletalMeshComponent>() && Cast<ACharacter>(Owner)));
		USProps().Location.Set<FUSVector>(O, USUnits::ToUE2(bActorPlace ? Owner->GetActorLocation() : C.GetComponentLocation()));
		USProps().Rotation.Set<FUSRotator>(O, USUnits::ToUE2(bActorPlace ? Owner->GetActorRotation() : C.GetComponentRotation()));
	}

	/** UE2 moves the replicated actors itself: their mirrors get where ours show them. */
	void SyncClientLocations()
	{
		for (const TPair<FUSObject*, FClientRun>& KV : ClientRuns)
		{
			if ((KV.Value.bMirrored || Flown.Contains(KV.Key)) && !KV.Value.bOff)
			{
				SyncClientLocation(KV.Key, KV.Value);
			}
		}
		// the pawns whose own code does not run here: that of others looks for them (Pawn.PawnPosition is where they are)
		for (const TPair<FUSObject*, int32>& KV : ChannelOf)
		{
			bool* bPawn = PawnClasses.Find(KV.Key->Class);
			bPawn = bPawn ? bPawn : &PawnClasses.Add(KV.Key->Class, ChainHas(KV.Key->Class, TEXT("Pawn")));
			const USceneComponent* C = *bPawn && !KV.Key->IsPendingKill() && !ClientRuns.Contains(KV.Key) ? ComponentOf(KV.Key) : nullptr;
			if (C)
			{
				PlaceAsShown(KV.Key, *C);
				USProps().Velocity.Set<FUSVector>(KV.Key, USUnits::ToUE2(C->GetOwner() ? C->GetOwner()->GetVelocity() : FVector::ZeroVector));
			}
		}
	}

	/** Which classes are pawns. */
	TMap<FUSClass*, bool> PawnClasses;

	void SyncClientLocation(FUSObject* O, const FClientRun& Run)
	{
		USceneComponent* C = ComponentOf(O);
		AActor* Owner = C ? C->GetOwner() : nullptr;
		if (!C)
		{
			SyncRenderTime(O, Run.bShows ? DrawnPartOf(O) : nullptr);
			return;
		}
		if (const AUE2NetVehicle* Vehicle = Run.bGun ? Cast<AUE2NetVehicle>(Owner) : nullptr)
		{
			UArenaScriptEffects::FGun Now;
			Now.Body = C;
			Vehicle->GetWeaponAim(ChannelOf.FindRef(O), Now.Direction, Now.Target);
			Now.bOnTarget = Vehicle->IsOnTarget(ChannelOf.FindRef(O));
			UArenaScriptEffects::Aim(*O, Now);
		}
		else if (O == SeatObj && TurnsItself(O))
		{
			Owner->SetActorRotation(USUnits::FromUE2(USProps().Rotation.Get<FUSRotator>(O))); // (nobody else knows it: TurnSeat)
		}
		else
		{
			PlaceAsShown(O, *C);
		}
		SyncRenderTime(O, Run.bShows ? DrawnPartOf(O) : C);
		if (FUSObject* Instigator = USProps().Instigator.Get<FUSObject*>(O); Instigator && Instigator != O && !Instigator->IsPendingKill())
		{
			SyncRenderTime(Instigator, NativePartOf(Instigator));
		}
	}

	/** What the guns of vehicles hum (Actor.AmbientSound: a tank's machine gun while it fires). */
	TMap<FUSObject*, TWeakObjectPtr<AArenaAmbientSound>> GunHums;

	void SyncGunHums()
	{
		TMap<FUSObject*, TWeakObjectPtr<AArenaAmbientSound>> Before = MoveTemp(GunHums);
		GunHums.Reset();
		for (const TPair<FUSObject*, FClientRun>& KV : ClientRuns)
		{
			if (KV.Value.bGun && KV.Value.bMirrored && !KV.Key->IsPendingKill())
			{
				TWeakObjectPtr<AArenaAmbientSound> Hum;
				Before.RemoveAndCopyValue(KV.Key, Hum);
				FUE2NetScriptVisuals::Play(KV.Key, Hum, ComponentOf(KV.Key));
				if (Hum.IsValid())
				{
					GunHums.Add(KV.Key, Hum);
				}
			}
		}
		for (const TPair<FUSObject*, TWeakObjectPtr<AArenaAmbientSound>>& Left : Before)
		{
			if (Left.Value.IsValid())
			{
				Left.Value->Destroy();
			}
		}
	}

	/**
	 * PlayerController.ShakeView, by which the code of guns shakes our view: it leaves the shake in the controller, whose
	 * ViewShake is ours (AArenaPlayerCameraManager).
	 */
	void SyncShake()
	{
		FUSObject* PC = GetPC();
		APlayerController* Native = World.IsValid() ? World->GetFirstPlayerController() : nullptr;
		if (!PC || !Native)
		{
			return;
		}
		const auto Take = [PC](const TCHAR* Name)
		{
			FUSVector* V = PropPtr<FUSVector>(PC, Name);
			const FVector Was = V ? FVector(V->X, V->Y, V->Z) : FVector::ZeroVector;
			if (V)
			{
				*V = FUSVector(0.f, 0.f, 0.f);
			}
			return Was;
		};
		FArenaViewShake Shake;
		Shake.RotMag = Take(TEXT("ShakeRotMax"));
		Shake.RotRate = Take(TEXT("ShakeRotRate"));
		Shake.RotTime = float(Take(TEXT("ShakeRotTime")).X);
		Shake.OffsetMag = Take(TEXT("ShakeOffsetMax"));
		Shake.OffsetRate = Take(TEXT("ShakeOffsetRate"));
		Shake.OffsetTime = float(Take(TEXT("ShakeOffsetTime")).X);
		if (!Shake.RotMag.IsZero() || !Shake.OffsetMag.IsZero())
		{
			ArenaViewShake::ShakeView(Native, Shake);
		}
		// (PlayerController.WeaponShakeView asks for it)
		if (uint32* Wanted = PropPtr<uint32>(PC, TEXT("bWeaponViewShake")))
		{
			*Wanted = UArenaUserSettings::Get()->bWeaponViewShake;
		}
	}

	// ---- calls to the server (UE2's replicated functions) ----
	TMap<FName, int32> ServerCallsSent;
	bool bSentStartupReady = false;

	/** UE2 AActor::ProcessRemoteFunction checks the top player to select a connection on the authority.
	 *  A client proxy already has its server connection. Evaluate the declaration's condition with the
	 *  replicated flags as received. The server checks ownership on receipt (UActorChannel::ReceivedBunch).
	 *  Owner is not always replicated, even for an actor owned by this connection. */
	bool IsServerCall(FUSObject* A, FUSFunction* F) const
	{
		if (!bClientCode || !A || A->IsPendingKill() || !F || (F->FunctionFlags & USFlags::FUNC_Static)
			|| !ChannelOf.Contains(A) || USProps().Role.Get<uint8>(A) == UE2_ROLE_Authority)
		{
			return false;
		}
		if (A == DeliveringActor && DeliveringFunction && F->Name == DeliveringFunction->Name)
		{
			return false;
		}
		if (IsScriptVotingInfo(A->Class))
		{
			return true; // dropped in SendServerCall: the native map vote talks to the server
		}
		return USVM::EvalNetCondition(A, F);
	}

	/** The server's call being run here (RunClientFunction / RunMenuFunction): never sent back. */
	FUSObject* DeliveringActor = nullptr;
	FUSFunction* DeliveringFunction = nullptr;

	/** A script value as the connection sends it: UE2 serializes a struct parameter member by member (Plane, a mod's
	 *  own structs), vectors and rotators compressed. */
	FUE2NetValue NetValueOf(FUSProperty* P, const uint8* Addr, int32 Depth = 0) const
	{
		FUE2NetValue V;
		switch (P->Type)
		{
		case EUSType::Byte: V.Kind = FUE2NetValue::EKind::Byte; V.I = *Addr; break;
		case EUSType::Int: V.Kind = FUE2NetValue::EKind::Int; V.I = *reinterpret_cast<const int32*>(Addr); break;
		case EUSType::Bool: V.Kind = FUE2NetValue::EKind::Bool; V.I = *reinterpret_cast<const uint32*>(Addr) ? 1 : 0; break;
		case EUSType::Float: V.Kind = FUE2NetValue::EKind::Float; V.F = *reinterpret_cast<const float*>(Addr); break;
		case EUSType::Name: V.Kind = FUE2NetValue::EKind::Name; V.N = *reinterpret_cast<const FName*>(Addr); break;
		case EUSType::Str: V.Kind = FUE2NetValue::EKind::Str; V.S = *reinterpret_cast<const FString*>(Addr); break;
		case EUSType::Array: V.Kind = FUE2NetValue::EKind::Array; V.I = reinterpret_cast<const FUSScriptArray*>(Addr)->Num; break;
		case EUSType::Object:
		case EUSType::Class:
		{
			FUSObject* O = *reinterpret_cast<FUSObject* const*>(Addr);
			V.Kind = FUE2NetValue::EKind::Object;
			if (!O || O->IsPendingKill())
			{
				break;
			}
			// UE2 uses a channel for a dynamic actor and a negotiated package export for a
			// class, resource or map object. An unshared object has no wire identity.
			FUE2PackageMap& Map = Connection.GetPackageMap();
			if (const int32* Ch = ChannelOf.Find(O))
			{
				const FUE2NetActor* Actor = Connection.GetActors().Find(*Ch);
				if (Actor && Actor->bStatic)
				{
					V.Obj = Actor->Archetype;
				}
				else if (Actor)
				{
					V.Obj.Channel = *Ch;
				}
			}
			else if (O->Flags & USF_Field)
			{
				Map.IndexToObject(Map.ObjectToIndex(static_cast<FUSField*>(O)), V.Obj);
			}
			else if (O->Flags & USF_Placeholder)
			{
				Map.FindObjectByPath(O->GetPathName(), V.Obj);
			}
			else if (const uint64* Key = StaticRefs.FindKey(O))
			{
				V.Obj.PackageIndex = int32(*Key >> 32);
				V.Obj.ExportIndex = int32(uint32(*Key));
			}
			break;
		}
		case EUSType::Struct:
		{
			const FString SN = P->Struct ? P->Struct->Name.ToString() : FString();
			if (SN == TEXT("Vector"))
			{
				const FUSVector& Vec = *reinterpret_cast<const FUSVector*>(Addr);
				V.Kind = FUE2NetValue::EKind::Vector;
				V.V = FVector3f(Vec.X, Vec.Y, Vec.Z);
			}
			else if (SN == TEXT("Rotator"))
			{
				const FUSRotator& Rot = *reinterpret_cast<const FUSRotator*>(Addr);
				V.Kind = FUE2NetValue::EKind::Rotator;
				V.R = FIntVector(Rot.Pitch, Rot.Yaw, Rot.Roll);
			}
			else if (P->Struct && Depth < 8)
			{
				V.Kind = FUE2NetValue::EKind::Struct;
				for (FUSStruct* St = P->Struct; St; St = St->GetSuperStruct())
				{
					for (FUSField* Fl = St->Children; Fl; Fl = Fl->Next)
					{
						FUSProperty* M = Fl->Class && Fl->Class->Name.ToString().EndsWith(TEXT("Property")) ? static_cast<FUSProperty*>(Fl) : nullptr;
						for (int32 i = 0; M && i < M->ArrayDim; ++i)
						{
							const FString Key = M->ArrayDim > 1 ? FString::Printf(TEXT("%s[%d]"), *M->Name.ToString(), i) : M->Name.ToString();
							V.Members.Emplace(FName(*Key), NetValueOf(M, Addr + M->Offset + i * M->ElementSize, Depth + 1));
						}
					}
				}
			}
			break;
		}
		default:
			break;
		}
		return V;
	}

	void SendServerCall(FUSObject* A, FUSFunction* F, uint8* Parms)
	{
		if (IsScriptVotingInfo(A->Class))
		{
			return;
		}
		const int32* Ch = ChannelOf.Find(A);
		if (!Ch)
		{
			return;
		}
		if (A == GetPC() && F->Name == TEXT("ServerShortTimeout"))
		{
			if (FUE2NetPlay* Play = FUE2NetPlay::Get())
			{
				Play->RequestShortTimeout();
				return;
			}
		}
		TArray<FUE2NetValue> Values;
		for (FUSProperty* P : F->Parms)
		{
			if (!P || P == F->ReturnProperty)
			{
				continue;
			}
			Values.Add(NetValueOf(P, Parms + P->Offset));
		}
		if (!Connection.SendFunction(*Ch, F->Name, Values))
		{
			return;
		}
		if (A == GetPC() && F->Name == TEXT("ServerSetReadyToStart"))
		{
			bSentStartupReady = true;
		}
		int32& N = ServerCallsSent.FindOrAdd(F->Name);
		if (N++ == 0)
		{
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: client script calls %s on the server (%s, %d parameters)"), *F->Name.ToString(), *A->GetName(), Values.Num());
		}
	}

	/** One frame of the mirrored client-code actors (the ones spawned on our side tick with the local actors). */
	void TickMirroredClients(float DeltaSeconds)
	{
		FUSEngineProps& P = USProps();
		TArray<FUSObject*> Run;
		for (const TPair<FUSObject*, FClientRun>& KV : ClientRuns)
		{
			if (KV.Value.bMirrored && !KV.Value.bOff)
			{
				Run.Add(KV.Key);
			}
		}
		for (FUSObject* A : Run)
		{
			RunGuarded(A, [&]()
			{
				TickActor(A, DeltaSeconds, P);
			});
		}
	}

	/** An actor's timer, Tick and state code (UE2 client). */
	void TickActor(FUSObject* A, float DeltaSeconds, FUSEngineProps& P)
	{
		// Actor.LifeSpan of our own client-side actors (a replicated actor's is the server's)
		if (const FClientRun* R = ClientRuns.Find(A); R && !R->bMirrored)
		{
			if (float* Life = P.LifeSpan.Ptr<float>(A); Life && *Life > 0.f)
			{
				*Life -= DeltaSeconds;
				if (*Life <= 0.f)
				{
					*Life = 0.f;
					if (USVM::FindFunction(A, TEXT("Expired")))
					{
						USActors::CallEvent(A, TEXT("Expired"));
					}
					if (!A->IsPendingKill())
					{
						Script->DestroyActor(A);
					}
					return;
				}
			}
		}
		USActors::Tick(A, DeltaSeconds);
		if (const FClientRun* R = ClientRuns.Find(A); R && !R->bNativeBody && !A->IsPendingKill() && !Flown.Contains(A) && (!R->bMirrored || (R->bShows && !ComponentOf(A))))
		{
			UE2NetScriptMovement::Move(A, DeltaSeconds, Script->GetPresentationWorld(), Level);
		}
	}

	/** Feed the controller the last input sampled by the local UE player. */
	void RunPlayerTick(FUSObject* PC, float DeltaSeconds, FUSEngineProps& P, FUE2NetPlay& Play)
	{
		APlayerController* Native = World.IsValid() ? World->GetFirstPlayerController() : nullptr;
		UpdateViewTarget(PC, Native);
		FUSObject* Pawn = GetObj(PC, TEXT("Pawn"));
		const int32 Acknowledged = Play.GetAcknowledgedPawnChannel();
		if (Pawn && Acknowledged && ChannelOf.FindRef(Pawn) == Acknowledged)
		{
			SetObj(PC, TEXT("AcknowledgedPawn"), Pawn);
			if (const AUE2NetLocalPawn* Local = Play.GetLocalPawn(); Play.IsOwnPawnChannel(Acknowledged) && Local && Pawn->IsA(TEXT("Pawn")))
			{
				P.PhysicsVolume.Set<FUSObject*>(Pawn, P.PhysicsVolumeAt(Level, Local->GetActorLocation()));
				P.HeadVolume.Set<FUSObject*>(Pawn, P.PhysicsVolumeAt(Level, Local->GetPawnViewLocation()));
			}
		}
		FVector Input = FVector::ZeroVector;
		float MouseX = 0.f, MouseY = 0.f;
		if (Native)
		{
			const FRotator View = Native->GetControlRotation();
			P.Rotation.Set<FUSRotator>(PC, USUnits::ToUE2(View));
			Native->GetInputMouseDelta(MouseX, MouseY);
			if (APawn* Controlled = Native->GetPawnOrSpectator())
			{
				Input = FRotator(0, View.Yaw, 0).UnrotateVector(Controlled->GetLastMovementInputVector());
				P.Location.Set<FUSVector>(PC, USUnits::ToUE2(Controlled->GetActorLocation()));
				P.Velocity.Set<FUSVector>(PC, USUnits::ToUE2(Controlled->GetVelocity()));
			}
		}
		auto SetByte = [PC](FName Name, uint8 Value)
		{
			if (FUSProperty* Prop = PC->FindProperty(Name); Prop && Prop->Type == EUSType::Byte)
			{
				PC->Data[Prop->Offset] = Value;
			}
		};
		SetByte(TEXT("bFire"), Play.IsFireHeld(false));
		SetByte(TEXT("bAltFire"), Play.IsFireHeld(true));
		// DefUser's movement speed is 300, mouse speed 2. UInput scales a
		// held axis by 20 and mouse counts by 0.01 * 20 / DeltaSeconds.
		const TPair<FName, float> Axes[] = {
			{ TEXT("aBaseY"), float(Input.X * 6000.) }, { TEXT("aStrafe"), float(Input.Y * 6000.) },
			{ TEXT("aUp"), float(Input.Z * 6000.) }, { TEXT("aMouseX"), MouseX * 0.4f / DeltaSeconds },
			{ TEXT("aMouseY"), MouseY * 0.4f / DeltaSeconds }, { TEXT("aBaseX"), 0.f }, { TEXT("aBaseZ"), 0.f },
			{ TEXT("aTurn"), 0.f }, { TEXT("aLookUp"), 0.f }, { TEXT("aForward"), 0.f }
		};
		TArray<float*, TInlineAllocator<10>> ActiveAxes;
		for (const auto& Axis : Axes)
		{
			if (FUSProperty* Prop = PC->FindProperty(Axis.Key); Prop && Prop->Type == EUSType::Float)
			{
				float* Value = reinterpret_cast<float*>(PC->Data + Prop->Offset);
				*Value = Axis.Value;
				ActiveAxes.Add(Value);
			}
		}
		FUSParms(USVM::FindFunction(PC, TEXT("PlayerTick"))).Float(DeltaSeconds).Call(PC);
		for (float* Value : ActiveAxes) *Value = 0.f;
	}

	/** APlayerController.Tick runs input, state code and timers in that order. */
	void TickController(float DeltaSeconds, FUSEngineProps& P)
	{
		FUSObject* PC = GetPC();
		FUE2NetPlay* Play = FUE2NetPlay::Get();
		if (!bClientCode || !PC || !PC->Data || !bPCInitialised || bOpeningPC || !Play || DeltaSeconds <= 0.f) return;
		RunGuarded(PC, [&]()
		{
			if (PlayerObj && GetObj(PC, TEXT("Player")) == PlayerObj && ChainHas(PlayerObj->Class, TEXT("Viewport")))
			{
				if (!GetObj(PC, TEXT("PlayerInput"))) USActors::CallEvent(PC, TEXT("InitInputSystem"));
				if (GetObj(PC, TEXT("PlayerInput"))) RunPlayerTick(PC, DeltaSeconds, P, *Play);
			}
			if (!PC->IsPendingKill()) USVM::ProcessState(PC, DeltaSeconds);
			if (!PC->IsPendingKill()) USActors::TickTimer(PC, DeltaSeconds);
		});
	}

	/** Skins of mirrored mod pawns their client code set, by object (the skin keys last applied). */
	TMap<FUSObject*, TArray<FString>> PawnSkins;
	/** Tinted instances made for run-time skins, by skin key (kept for the session: a key's look never changes). */
	TMap<FString, TStrongObjectPtr<UMaterialInterface>> TintedSkins;

	/**
	 * A pawn skin as we show it: a content material ("Pkg.Group.Name") times a colour. UE2 materials that a mod's code
	 * makes at run time (new class'Combiner' ...) are followed to the content material under them:
	 *  - Combiner CO_Add of a material and itself (UTComp's bright skins): the material twice as bright
	 *  - Combiner CO_Add / CO_Multiply of a material and a ConstantColor (UTComp's coloured skins): plus / times the colour
	 *  - Combiner CO_Add of a material and another texture (Freon's frozen body: the ice): the material (the ice is our
	 *    pawn's frozen overlay)
	 *  - ColorModifier: its material times its Color; Shader / FinalBlend / Modifier: their Diffuse / Material
	 *  - ConstantColor alone: a plain material of that colour
	 */
	struct FPawnSkin
	{
		FString Path;
		FLinearColor Tint = FLinearColor::White;
		FLinearColor Add = FLinearColor::Black;

		bool IsPlain() const { return Tint.Equals(FLinearColor::White, 1e-3f) && Add.Equals(FLinearColor::Black, 1e-3f); }
		FString Key() const
		{
			return IsPlain() ? Path : FString::Printf(TEXT("%s|%.3f,%.3f,%.3f|%.3f,%.3f,%.3f"), *Path, Tint.R, Tint.G, Tint.B, Add.R, Add.G, Add.B);
		}
	};

	static FUSObject* ObjectProp(const FUSObject* O, const TCHAR* Name)
	{
		FUSProperty* P = O && O->Data ? O->FindProperty(Name) : nullptr;
		return P && P->Type == EUSType::Object ? *reinterpret_cast<FUSObject* const*>(O->Data + P->Offset) : nullptr;
	}

	static FLinearColor ColorProp(const FUSObject* O, const TCHAR* Name)
	{
		FUSProperty* P = O && O->Data ? O->FindProperty(Name) : nullptr;
		if (!P || P->Type != EUSType::Struct || P->ElementSize < 4)
		{
			return FLinearColor::White;
		}
		// UE2 Color: B, G, R, A bytes
		const uint8* C = O->Data + P->Offset;
		return FLinearColor(C[2] / 255.f, C[1] / 255.f, C[0] / 255.f, 1.f);
	}

	/** True for a material object the mod's code made (new class'Combiner' ...), as opposed to a package's. */
	static bool IsRunTimeMaterial(const FUSObject* O)
	{
		return O && O->World && !(O->Flags & USF_Placeholder) && O->Data;
	}

	static bool ResolvePawnSkin(const FUSObject* M, FPawnSkin& Out, int32 Depth = 0)
	{
		if (!M || Depth > 8)
		{
			return false;
		}
		if (!IsRunTimeMaterial(M))
		{
			Out.Path = M->GetPathName();
			return true;
		}
		const FUSClass* C = M->Class;
		if (ChainHas(C, TEXT("Combiner")))
		{
			const FUSObject* M1 = ObjectProp(M, TEXT("Material1"));
			const FUSObject* M2 = ObjectProp(M, TEXT("Material2"));
			FUSProperty* OpProp = M->FindProperty(TEXT("CombineOperation"));
			const uint8 Op = OpProp ? M->Data[OpProp->Offset] : 0;
			enum { CO_Use_Color_From_Material1, CO_Use_Color_From_Material2, CO_Multiply, CO_Add };
			if (Op == CO_Use_Color_From_Material2)
			{
				Swap(M1, M2);
			}
			if (!M1 || (ChainHas(M1->Class, TEXT("ConstantColor")) && M2 && !ChainHas(M2->Class, TEXT("ConstantColor"))))
			{
				Swap(M1, M2);
			}
			if (!ResolvePawnSkin(M1, Out, Depth + 1))
			{
				return false;
			}
			if (M2 && M2 != M1 && IsRunTimeMaterial(M2) && ChainHas(M2->Class, TEXT("ConstantColor")) && (Op == CO_Add || Op == CO_Multiply))
			{
				const FLinearColor K = ColorProp(M2, TEXT("Color"));
				if (Op == CO_Add)
				{
					Out.Add += K * Out.Tint;
				}
				else
				{
					Out.Tint *= K;
					Out.Add *= K;
				}
			}
			else if (Op == CO_Add && M2)
			{
				FPawnSkin Other;
				if (M2 == M1 || (ResolvePawnSkin(M2, Other, Depth + 1) && Other.Path.Equals(Out.Path, ESearchCase::IgnoreCase)))
				{
					// the material added to itself
					Out.Tint *= 2.f;
					Out.Add *= 2.f;
				}
			}
			return true;
		}
		if (ChainHas(C, TEXT("ConstantColor")))
		{
			Out.Path.Reset();
			Out.Tint = ColorProp(M, TEXT("Color"));
			return true;
		}
		if (ChainHas(C, TEXT("ColorModifier")))
		{
			if (!ResolvePawnSkin(ObjectProp(M, TEXT("Material")), Out, Depth + 1))
			{
				return false;
			}
			const FLinearColor K = ColorProp(M, TEXT("Color"));
			Out.Tint *= K;
			Out.Add *= K;
			return true;
		}
		if (ChainHas(C, TEXT("Shader")))
		{
			return ResolvePawnSkin(ObjectProp(M, TEXT("Diffuse")), Out, Depth + 1);
		}
		return ResolvePawnSkin(ObjectProp(M, TEXT("Material")), Out, Depth + 1);
	}

	/** Our material for a pawn skin; null (the pawn keeps its own skin) when the content does not have it. */
	UMaterialInterface* PawnSkinMaterial(const FPawnSkin& Skin)
	{
		if (Skin.IsPlain())
		{
			return Skin.Path.IsEmpty() ? nullptr : UE2NetModWeapons::LoadSkins({ Skin.Path })[0];
		}
		const FString Key = Skin.Key();
		if (TStrongObjectPtr<UMaterialInterface>* Hit = TintedSkins.Find(Key))
		{
			return Hit->Get();
		}
		UMaterialInterface* Base = Skin.Path.IsEmpty() ? ArenaRuntimeContent::LoadMaterialByObjectPath(FString()) : UE2NetModWeapons::LoadSkins({ Skin.Path })[0];
		UMaterialInstanceDynamic* MID = Base ? ArenaRuntimeContent::CreateMaterialInstance(Base, GetTransientPackage()) : nullptr;
		if (MID)
		{
			// UE2 adds the colour (Combiner CO_Add): shown as the material brightened towards it, plus a little glow
			FLinearColor Was = FLinearColor::White;
			MID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("Tint")), Was);
			const FLinearColor Tint = Skin.Tint + Skin.Add * 2.f;
			MID->SetVectorParameterValue(TEXT("Tint"), FLinearColor(Was.R * Tint.R, Was.G * Tint.G, Was.B * Tint.B, 1.f));
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: pawn skin %s"), *Key);
		}
		TintedSkins.Add(Key, TStrongObjectPtr<UMaterialInterface>(MID));
		return MID;
	}

	/**
	 * A mod pawn's client code setting its Skins (a bright skin, a mod's team skins, Freon's frozen body, the character the
	 * mod picks): shown on our pawn. The materials its code makes at run time are shown as the content material under
	 * them (ResolvePawnSkin); a skin the content does not have leaves our pawn's own.
	 */
	void SyncPawnSkins()
	{
		FUE2NetWorld* NW = FUE2NetWorld::Get();
		for (const TPair<FUSObject*, FClientRun>& KV : ClientRuns)
		{
			FUSObject* O = KV.Key;
			if (!NW || !KV.Value.bMirrored || !O || O->IsPendingKill() || !RTPawn() || !O->Class->IsChildOf(RTPawn()))
			{
				continue;
			}
			TArray<FPawnSkin> Skins;
			if (FUSProperty* P = O->FindProperty(TEXT("Skins")); P && P->Type == EUSType::Array && P->Inner && P->Inner->Type == EUSType::Object)
			{
				const FUSScriptArray& Arr = *reinterpret_cast<const FUSScriptArray*>(O->Data + P->Offset);
				for (int32 i = 0; i < Arr.Num && Arr.Data; ++i)
				{
					const FUSObject* M = *reinterpret_cast<FUSObject* const*>(Arr.Data + i * P->Inner->ElementSize);
					FPawnSkin S;
					FString Pkg;
					if (!ResolvePawnSkin(M, S) || (!S.Path.IsEmpty() && (!S.Path.Split(TEXT("."), &Pkg, nullptr) || IsStockPackage(Pkg) || UE2NetModWeapons::IsStockClass(S.Path))))
					{
						S = FPawnSkin();
					}
					Skins.Add(S);
				}
			}
			TArray<FString> Keys;
			for (const FPawnSkin& S : Skins)
			{
				Keys.Add(S.Path.IsEmpty() && S.IsPlain() ? FString() : S.Key());
			}
			TArray<FString>& Last = PawnSkins.FindOrAdd(O);
			if (Keys == Last)
			{
				continue;
			}
			Last = Keys;
			const int32* Ch = ChannelOf.Find(O);
			AUE2NetPawn* Pawn = Ch ? Cast<AUE2NetPawn>(NW->GetNativeActor(*Ch)) : nullptr;
			if (Pawn)
			{
				TArray<UMaterialInterface*> Materials;
				for (int32 i = 0; i < Skins.Num(); ++i)
				{
					Materials.Add(Keys[i].IsEmpty() ? nullptr : PawnSkinMaterial(Skins[i]));
				}
				Pawn->SetScriptSkins(Materials);
			}
		}
		for (auto It = PawnSkins.CreateIterator(); It; ++It)
		{
			if (!ClientRuns.Contains(It.Key()))
			{
				It.RemoveCurrent();
			}
		}
	}

	/** The client-side actors of mod code that show something: drawn natively. */
	void SyncClientVisuals()
	{
		SyncPawnSkins();
		if (!Visuals)
		{
			return;
		}
		TArray<FUSObject*, TInlineAllocator<8>> OfStandIns;
		for (const TPair<FUSObject*, FClientRun>& KV : ClientRuns)
		{
			for (int32 Fm = 0; Fm < 2 && KV.Value.bStandIn && !KV.Key->IsPendingKill(); ++Fm)
			{
				if (FUSObject* F = FireModeOf(KV.Key, Fm))
				{
					OfStandIns.Append({ GetObj(F, TEXT("FlashEmitter")), GetObj(F, TEXT("SmokeEmitter")) });
				}
			}
		}
		TArray<FUSObject*> Spawned;
		for (const TPair<FUSObject*, FClientRun>& KV : ClientRuns)
		{
			if ((!KV.Value.bMirrored || KV.Value.bShows || KV.Key == Visuals->OnView.Obj) && !KV.Value.bNativeBody && KV.Key && !KV.Key->IsPendingKill() && !OfStandIns.Contains(KV.Key))
			{
				Spawned.Add(KV.Key);
			}
		}
		Visuals->Sync(Spawned, [this](FUSObject* O) { return NativePartOf(O); });
		for (const FUE2NetScriptVisuals::FAnimStep& Step : Visuals->TakeAnimSteps())
		{
			RunGuarded(Step.Actor, [&Step]() { Step.Tell(); });
		}
		for (FUSObject* Done : Visuals->TakeFinished())
		{
			Script->DestroyActor(Done);
		}
		// what client code attaches to a replicated vehicle weapon replaces our class-defaults stand-in for it
		FUE2NetWorld* NW = FUE2NetWorld::Get();
		for (TPair<FUSObject*, FClientRun>& KV : ClientRuns)
		{
			FUSObject* Base = KV.Value.bMirrored || KV.Value.bReported ? nullptr : USProps().Base.Get<FUSObject*>(KV.Key);
			const int32* Ch = Base ? ChannelOf.Find(Base) : nullptr;
			if (Ch && NW && Visuals->Find(KV.Key) && NW->RetireClientAttachmentStandIn(*Ch, KV.Key->Class->GetPathName()))
			{
				KV.Value.bReported = true;
			}
		}
	}

	int32 MessagesFed = 0, MessagesFailed = 0;

	bool FeedMessage(int32 Channel, const FString& Function, const TArray<TPair<FName, FUE2NetValue>>& Params)
	{
		CheckPlayerController();
		FUSObject* PC = GetPC();
		FUSObject* Hud = GetHud();
		if (!bReady || !bModHud || bHudFailed || Channel != PCChannel || !PC || !Hud)
		{
			return false;
		}
		auto Param = [&](const TCHAR* Key) -> const FUE2NetValue*
		{
			for (const TPair<FName, FUE2NetValue>& P : Params)
			{
				if (P.Key == Key)
				{
					return &P.Value;
				}
			}
			return nullptr;
		};
		auto Obj = [&](const TCHAR* Key) -> FUSObject*
		{
			const FUE2NetValue* V = Param(Key);
			return V ? ResolveRef(V->Obj, 0, FString()) : nullptr;
		};
		const uint64 Aborts = USVM::GStatAborts;
		if (Function == TEXT("ReceiveLocalizedMessage"))
		{
			// PlayerController.ReceiveLocalizedMessage: Message.static.ClientReceive(Self, Switch, RelatedPRI_1, RelatedPRI_2,
			// OptionalObject); LocalMessage.ClientReceive puts it in the HUD's LocalizedMessage list (a mod's message
			// class may do more: sounds, its own HUD calls)
			FUSObject* C = Obj(TEXT("Message"));
			FUSClass* MC = C && (C->Flags & USF_Field) ? static_cast<FUSClass*>(C) : nullptr;
			FUSObject* DO = MC ? MC->GetDefaultObject() : nullptr;
			FUSFunction* F = DO ? USVM::FindFunction(DO, TEXT("ClientReceive")) : nullptr;
			if (!F)
			{
				return false;
			}
			const FUE2NetValue* Switch = Param(TEXT("Switch"));
			FUSParms P(F);
			P.Object(PC).Int(Switch ? Switch->I : 0).Object(Obj(TEXT("RelatedPRI_1"))).Object(Obj(TEXT("RelatedPRI_2"))).Object(Obj(TEXT("OptionalObject")));
			P.Call(DO);
		}
		else if (Function == TEXT("ClientMessage") || Function == TEXT("TeamMessage"))
		{
			// PlayerController.ClientMessage -> TeamMessage(PlayerReplicationInfo, S, Type) -> myHUD.Message(PRI, S, Type)
			FUSFunction* F = USVM::FindFunction(Hud, TEXT("Message"));
			const FUE2NetValue* S = Param(TEXT("S"));
			const FUE2NetValue* Type = Param(TEXT("Type"));
			if (!F || !S)
			{
				return false;
			}
			FUSObject* PRI = Function == TEXT("TeamMessage") ? Obj(TEXT("PRI")) : GetObj(PC, TEXT("PlayerReplicationInfo"));
			FUSParms P(F);
			P.Object(PRI).Str(S->S).Name(Type ? (Type->Kind == FUE2NetValue::EKind::Name ? Type->N : FName(*Type->S)) : NAME_None);
			P.Call(Hud);
		}
		else
		{
			return false;
		}
		if (USVM::GStatAborts != Aborts)
		{
			// a script error: this one is ours (the HUD may still draw others)
			++MessagesFailed;
			return false;
		}
		++MessagesFed;
		return true;
	}

	// ---- the local player's script weapons ----------------------------------------------------------

	int32 HeldScriptWeapon = 0;
	TSet<FUSObject*> FireModesStarted;

	FUSObject* MirrorOfChannel(int32 Channel) const
	{
		FUSObject* const* Hit = Channel ? Mirrors.Find(Channel) : nullptr;
		return Hit && *Hit && !(*Hit)->IsPendingKill() ? *Hit : nullptr;
	}

	/** Engine.Weapon EWeaponClientState. */
	enum : uint8 { WS_None = 0, WS_Hidden = 1, WS_BringUp = 2, WS_PutDown = 3, WS_ReadyToFire = 4 };

	/** The weapon of Channel runs its own client code here (a mod weapon, played by script or by our stand-in). */
	bool RunsWeaponCodeImpl(int32 Channel) const
	{
		FUSObject* W = MirrorOfChannel(Channel);
		const FClientRun* R = W ? ClientRuns.Find(W) : nullptr;
		return R && !R->bOff && ChainHas(W->Class, TEXT("Weapon")) && !ChainHas(W->Class, TEXT("WeaponAttachment"));
	}

	// Our pawn's weapons change as in UE2: the one in the hands (Pawn.Weapon) does it. Pawn.PendingWeapon, Weapon.PutDown; its Timer
	// calls Pawn.ChangedWeapon once it is down, and that sends ServerChangedWeapon and brings the new one up. A weapon that runs its
	// own code does all this here; for one of ours the play layer counts the time (FUE2NetPlay::SwitchToWeapon).

	/** Pawn.Weapon and Pawn.PendingWeapon (their channels) as our play layer has them, as they were set last. What differs is a weapon's doing. */
	int32 SyncedPawn = 0, SyncedWeapon = 0, SyncedPending = 0;
	struct FChoice
	{
		int32 Channel = 0;
		bool bWanted = false;
	};
	FChoice Choice;

	int32 ChannelOfObj(FUSObject* O, const TCHAR* Property) const
	{
		FUSObject* Its = O ? GetObj(O, Property) : nullptr;
		const int32* Channel = Its ? ChannelOf.Find(Its) : nullptr;
		return Channel && MirrorOfChannel(*Channel) ? *Channel : 0;
	}

	bool IsScriptPuttingDownImpl(int32 PawnChannel, float* OutSeconds = nullptr) const
	{
		FUSObject* Pawn = MirrorOfChannel(PawnChannel);
		const int32 Held = ChannelOfObj(Pawn, TEXT("Weapon"));
		FUSObject* W = MirrorOfChannel(Held);
		const uint8* State = PropPtr<uint8>(W, TEXT("ClientState"));
		if (!State || *State != WS_PutDown || !RunsWeaponCodeImpl(Held) || !ChannelOfObj(Pawn, TEXT("PendingWeapon")))
		{
			return false;
		}
		if (OutSeconds)
		{
			auto Get = [W](const TCHAR* Name) { const float* V = PropPtr<float>(W, Name); return V ? *V : 0.f; };
			*OutSeconds = FMath::Max(0.f, USProps().TimerRate.Get<float>(W) - USProps().TimerCounter.Get<float>(W)) + (Get(TEXT("DownDelay")) > 0.f ? Get(TEXT("PutDownTime")) : 0.f);
		}
		return true;
	}

	FUE2NetScriptHUD::EPutDown ScriptPutDownImpl(int32 PawnChannel, int32 WeaponChannel, float& OutSeconds)
	{
		using EPutDown = FUE2NetScriptHUD::EPutDown;
		SyncPawnWeapon(MirrorOfChannel(PawnChannel));
		FUSObject* Pawn = MirrorOfChannel(PawnChannel);
		FUSObject* W = MirrorOfChannel(WeaponChannel);
		const int32 Held = ChannelOfObj(Pawn, TEXT("Weapon"));
		if (!W || !Held || !RunsWeaponCodeImpl(Held))
		{
			return EPutDown::Ours;
		}
		FUSObject* Cur = MirrorOfChannel(Held);
		bool bLetsGo = false;
		RunGuarded(Cur, [&]()
		{
			PrepareWeapon(Cur);
			if (!GetObj(W, TEXT("Instigator")))
			{
				SetObj(W, TEXT("Instigator"), Pawn); // (Pawn.ChangedWeapon calls the BringUp of one of ours, too)
			}
			SetObj(Pawn, TEXT("PendingWeapon"), W);
			if (FUSFunction* F = USVM::FindFunction(Cur, TEXT("PutDown")))
			{
				FUSParms P(F);
				P.Call(Cur);
				bLetsGo = P.ReturnBool();
			}
		});
		const bool bGoes = bLetsGo && IsScriptPuttingDownImpl(PawnChannel, &OutSeconds);
		if (!bGoes)
		{
			SetObj(Pawn, TEXT("PendingWeapon"), nullptr);
		}
		SyncedWeapon = Held;
		SyncedPending = bGoes ? WeaponChannel : 0;
		return bGoes ? EPutDown::Its : (bLetsGo ? EPutDown::Ours : EPutDown::Refused);
	}

	bool CanScriptPutDownImpl(int32 Channel) const
	{
		FUSObject* W = MirrorOfChannel(Channel);
		const float* MinReload = PropPtr<float>(W, TEXT("MinReloadPct"));
		const float* Now = PropPtr<float>(Level, TEXT("TimeSeconds"));
		const uint32* bFast = PropPtr<uint32>(GetObj(Level, TEXT("GRI")), TEXT("bFastWeaponSwitching"));
		for (int32 Fm = 0; Fm < 2; ++Fm)
		{
			FUSObject* F = FireModeOf(W, Fm);
			const uint32* bOnRelease = PropPtr<uint32>(F, TEXT("bFireOnRelease"));
			const uint32* bIsFiring = PropPtr<uint32>(F, TEXT("bIsFiring"));
			const float* Next = PropPtr<float>(F, TEXT("NextFireTime"));
			const float* Rate = PropPtr<float>(F, TEXT("FireRate"));
			if (bOnRelease && bIsFiring && *bOnRelease && *bIsFiring)
			{
				return false;
			}
			if (!(bFast && *bFast) && MinReload && Now && Next && Rate && *Next > *Now + *Rate * (1.f - *MinReload))
			{
				return false;
			}
		}
		return true;
	}

	bool ScriptChangedWeaponImpl(int32 PawnChannel, int32 OldChannel, int32 NewChannel)
	{
		FUSObject* Pawn = MirrorOfChannel(PawnChannel);
		FUSObject* W = MirrorOfChannel(NewChannel);
		if (!Pawn || !W || !RunsWeaponCodeImpl(NewChannel))
		{
			return false;
		}
		RunGuarded(W, [&]()
		{
			PrepareWeapon(W);
			SetObj(Pawn, TEXT("Weapon"), MirrorOfChannel(OldChannel));
			SetObj(Pawn, TEXT("PendingWeapon"), W);
			if (uint8* State = PropPtr<uint8>(W, TEXT("ClientState")))
			{
				*State = WS_Hidden; // (ClientWeaponSet; BringUp asks for it)
			}
			CallWith(Pawn, TEXT("ChangedWeapon"), [](FUSParms&) {});
		});
		SetObj(Pawn, TEXT("PendingWeapon"), nullptr);
		SyncedPawn = PawnChannel;
		SyncedWeapon = NewChannel;
		SyncedPending = 0;
		return GetObj(Pawn, TEXT("Weapon")) == W;
	}

	bool GetScriptWeaponTimesImpl(int32 Channel, float& BringUp, float& PutDown) const
	{
		FUSObject* W = RunsWeaponCodeImpl(Channel) ? MirrorOfChannel(Channel) : nullptr;
		const float* Up = PropPtr<float>(W, TEXT("BringUpTime"));
		const float* Down = PropPtr<float>(W, TEXT("PutDownTime"));
		if (!Up || !Down)
		{
			return false;
		}
		BringUp = FMath::Max(0.f, *Up);
		PutDown = FMath::Max(0.f, *Down);
		return true;
	}

	/** What the code of a weapon has done to Pawn.Weapon and PendingWeapon since they were set last. */
	void NoteChoice(FUSObject* Pawn)
	{
		const int32 PawnChannel = ChannelOf.FindRef(Pawn);
		if (PawnChannel != SyncedPawn)
		{
			SyncedPawn = PawnChannel;
			SyncedWeapon = SyncedPending = 0;
			Choice = {};
		}
		if (Choice.Channel && !MirrorOfChannel(Choice.Channel))
		{
			Choice = {};
		}
		const int32 Held = ChannelOfObj(Pawn, TEXT("Weapon"));
		int32 Coming = ChannelOfObj(Pawn, TEXT("PendingWeapon"));
		if (Held && Held != SyncedWeapon)
		{
			Choice = { Held, false }; // (Pawn.ChangedWeapon has run: the server knows)
			if (!RunsWeaponCodeImpl(Held))
			{
				Coming = 0; // (BallLauncher.BringUp: what comes after the ball)
			}
		}
		if (Coming && Coming != SyncedPending)
		{
			Choice = { Coming, !IsScriptPuttingDownImpl(PawnChannel) };
		}
		SyncedWeapon = Held;
		SyncedPending = Coming;
	}

	int32 GetScriptsChoiceImpl(int32 PawnChannel, bool& bWanted)
	{
		if (FUSObject* Pawn = MirrorOfChannel(PawnChannel))
		{
			NoteChoice(Pawn);
		}
		bWanted = Choice.bWanted;
		return PawnChannel == SyncedPawn ? Choice.Channel : 0;
	}

	/** What our player holds down in the vehicle (or the gunner's seat) on this channel: fire, alternate fire. */
	struct FHeldFire
	{
		int32 Vehicle = 0;
		bool bHeld[2] = { false, false };
	};
	FHeldFire HeldFire;

	/** The gun fired from this seat: Gun of an ONSWeaponPawn, Weapons[ActiveWeapon] of an ONSVehicle. */
	FUSObject* GunOfSeat(int32 VehicleChannel) const
	{
		FUSObject* Vehicle = MirrorOfChannel(VehicleChannel);
		FUSObject* Gun = GetObj(Vehicle, TEXT("Gun"));
		const FUSProperty* List = Vehicle ? Vehicle->FindProperty(TEXT("Weapons")) : nullptr;
		if (!Gun && List && List->Type == EUSType::Array)
		{
			const FUSScriptArray& Weapons = *reinterpret_cast<const FUSScriptArray*>(Vehicle->Data + List->Offset);
			const uint8* Active = PropPtr<uint8>(Vehicle, TEXT("ActiveWeapon"));
			const int32 Index = Active ? *Active : 0;
			Gun = Index < Weapons.Num ? reinterpret_cast<FUSObject* const*>(Weapons.Data)[Index] : nullptr;
		}
		return Gun && !Gun->IsPendingKill() ? Gun : nullptr;
	}

	/** ONSVehicle.ClientRegisterVehicleWeapon: the server tells the driver of a vehicle which guns it has. */
	bool RegisterGun(const FUE2NetActor& A, const FUSFunction* Function, const TArray<TPair<FName, FUE2NetValue>>& Params)
	{
		FUSObject* Vehicle = Function->Name == TEXT("ClientRegisterVehicleWeapon") ? MirrorOfChannel(A.Channel) : nullptr;
		FUSFunction* F = Vehicle && !ClientRuns.Contains(Vehicle) ? USVM::FindFunction(Vehicle, Function->Name) : nullptr;
		if (!F)
		{
			return false; // (that of a mod runs its own code)
		}
		FUSParms Args(F);
		UnpackArguments(A.Channel, Function, F, Params, Args);
		TGuardValue<FUSObject*> GA(DeliveringActor, Vehicle);
		TGuardValue<FUSFunction*> GF(DeliveringFunction, F);
		TGuardValue<bool> Scope(Script->bClientScope, true);
		Args.Call(Vehicle);
		return true;
	}

	/** The weapon that somebody in this seat has in his hands (the turrets of Assault: ASVehicle.DefaultWeaponClassName), if it runs its own code. */
	int32 WeaponOfSeat(FUSObject* Seat) const
	{
		FUSObject* W = Seat && Seat->Data ? GetObj(Seat, TEXT("Weapon")) : nullptr;
		const int32* Channel = W ? ChannelOf.Find(W) : nullptr;
		return Channel && IsScriptWeaponImpl(*Channel) ? *Channel : 0;
	}

	void CallTrigger(FUSObject* Gun, bool bStart, bool bAlt)
	{
		FUSObject* PC = GetPC();
		RunGuarded(Gun, [&]()
		{
			CallWith(Gun, bStart ? TEXT("ClientStartFire") : TEXT("ClientStopFire"), [PC, bAlt](FUSParms& P) { P.Object(PC).Bool(bAlt); });
		});
	}

	/**
	 * ONSVehicle.Fire / AltFire / ClientVehicleCeaseFire (and those of ONSWeaponPawn) on the client that drives: the gun shows
	 * its shots at once (OwnerEffects). The server gets VehicleFire / VehicleCeaseFire from FUE2NetPlay.
	 */
	void VehicleFireImpl(int32 VehicleChannel, bool bStart, bool bAlt)
	{
		if (const int32 Weapon = WeaponOfSeat(MirrorOfChannel(VehicleChannel)))
		{
			using ECommand = FUE2NetScriptHUD::EWeaponCommand;
			ScriptWeaponCommandImpl(Weapon, bStart ? ECommand::StartFire : ECommand::StopFire, bAlt); // (that tells the server itself)
			return;
		}
		if (HeldFire.Vehicle != VehicleChannel)
		{
			HeldFire = { VehicleChannel };
		}
		const bool bBoth = bAlt && HeldFire.bHeld[0]; // (the first one goes on)
		HeldFire.bHeld[bAlt] = bStart;
		FUSObject* Gun = GunOfSeat(VehicleChannel);
		if (!Gun || (bStart && bBoth))
		{
			return;
		}
		SyncClientLocations();
		CallTrigger(Gun, bStart, bAlt);
		if (!bStart && !bAlt && HeldFire.bHeld[1])
		{
			CallTrigger(Gun, true, true);
		}
	}

	/** An ONSWeapon counts FireCountdown down itself; at 0 its shots are shown again while the trigger is held. */
	void TickTrigger(float DeltaSeconds)
	{
		for (TPair<FUSObject*, FClientRun>& KV : ClientRuns)
		{
			if (float* Countdown = KV.Value.bGun ? PropPtr<float>(KV.Key, TEXT("FireCountdown")) : nullptr; Countdown && *Countdown > 0.f)
			{
				*Countdown -= DeltaSeconds;
			}
		}
		const FUE2NetPlay* Play = FUE2NetPlay::Get();
		if (!HeldFire.Vehicle || !Play || Play->GetAcknowledgedPawnChannel() != HeldFire.Vehicle)
		{
			HeldFire = {};
			return;
		}
		FUSObject* Gun = HeldFire.bHeld[0] || HeldFire.bHeld[1] ? GunOfSeat(HeldFire.Vehicle) : nullptr;
		const float* Countdown = Gun ? PropPtr<float>(Gun, TEXT("FireCountdown")) : nullptr;
		if (Countdown && *Countdown <= 0.f)
		{
			CallClientEvent(Gun, TEXT("OwnerEffects"));
		}
	}

	bool IsScriptWeaponImpl(int32 Channel) const
	{
		FUSObject* W = MirrorOfChannel(Channel);
		const FClientRun* R = W ? ClientRuns.Find(W) : nullptr;
		return R && !R->bOff && ChainHas(W->Class, TEXT("Weapon")) && !ChainHas(W->Class, TEXT("WeaponAttachment"));
	}

	static FUSObject* FireModeOf(FUSObject* W, int32 Fm)
	{
		FUSProperty* P = W ? W->FindProperty(TEXT("FireMode")) : nullptr;
		if (!P || P->Type != EUSType::Object || Fm >= P->ArrayDim)
		{
			return nullptr;
		}
		FUSObject* F = *reinterpret_cast<FUSObject**>(W->Data + P->Offset + Fm * P->ElementSize);
		return F && F->Data ? F : nullptr;
	}

	template <typename T>
	static T* PropPtr(FUSObject* O, const TCHAR* Name)
	{
		FUSProperty* P = O && O->Data ? O->FindProperty(FName(Name)) : nullptr;
		return P && P->ElementSize >= int32(sizeof(T)) ? reinterpret_cast<T*>(O->Data + P->Offset) : nullptr;
	}

	/** Calls a script function of Obj with up to one int / float / object parameter (events and plain functions). */
	static bool CallWith(FUSObject* Obj, const TCHAR* Name, TFunctionRef<void(FUSParms&)> Fill)
	{
		FUSFunction* F = Obj ? USVM::FindFunction(Obj, FName(Name)) : nullptr;
		if (!F)
		{
			return false;
		}
		FUSParms P(F);
		Fill(P);
		P.Call(Obj);
		return true;
	}

	/** What UE2's client sets up for a weapon of ours (ClientWeaponSet, the fire modes' PostBeginPlay). */
	void PrepareWeapon(FUSObject* W)
	{
		FUSObject* Pawn = GetObj(W, TEXT("Instigator"));
		Pawn = Pawn ? Pawn : GetObj(W, TEXT("Owner"));
		if (!GetObj(W, TEXT("Instigator")) && Pawn)
		{
			SetObj(W, TEXT("Instigator"), Pawn);
		}
		for (int32 Fm = 0; Fm < 2; ++Fm)
		{
			FUSObject* F = FireModeOf(W, Fm);
			if (!F)
			{
				continue;
			}
			SetObj(F, TEXT("Instigator"), Pawn);
			SetObj(F, TEXT("Owner"), W);
			SetObj(F, TEXT("Level"), Level);
			if (!FireModesStarted.Contains(F))
			{
				FireModesStarted.Add(F);
				CallWith(F, TEXT("PostBeginPlay"), [](FUSParms&) {});
			}
		}
	}

	void ScriptWeaponCommandImpl(int32 Channel, FUE2NetScriptHUD::EWeaponCommand Command, uint8 Fm)
	{
		FUSObject* W = MirrorOfChannel(Channel);
		if (!W || !IsScriptWeaponImpl(Channel))
		{
			return;
		}
		RunGuarded(W, [&]()
		{
			PrepareWeapon(W);
			switch (Command)
			{
			case FUE2NetScriptHUD::EWeaponCommand::BringUp:
			{
				HeldScriptWeapon = Channel;
				FUSObject* Pawn = GetObj(W, TEXT("Instigator"));
				if (const FUE2NetPlay* Play = FUE2NetPlay::Get(); Play && Play->GetCurrentWeaponChannel() == Channel && Play->GetWeaponInHands() != Channel)
				{
					break; // (the one before it is not down yet: Pawn.ChangedWeapon will bring it up)
				}
				// Pawn.ChangedWeapon already brought it up (ClientWeaponSet, our switch through PendingWeapon)
				const uint8* StP = PropPtr<uint8>(W, TEXT("ClientState"));
				const uint8 St = StP ? *StP : 0;
				if (Pawn && GetObj(Pawn, TEXT("Weapon")) == W && (St == WS_BringUp || St == WS_ReadyToFire))
				{
					break;
				}
				if (Pawn)
				{
					SetObj(Pawn, TEXT("Weapon"), W);
				}
				CallWith(W, TEXT("BringUp"), [](FUSParms& P) { P.Object(nullptr); });
				break;
			}
			case FUE2NetScriptHUD::EWeaponCommand::PutDown:
			{
				if (HeldScriptWeapon == Channel)
				{
					HeldScriptWeapon = 0;
				}
				const uint8* StP = PropPtr<uint8>(W, TEXT("ClientState"));
				const uint8 St = StP ? *StP : 0;
				if (St != WS_PutDown && St != WS_Hidden)
				{
					CallWith(W, TEXT("PutDown"), [](FUSParms&) {});
				}
				break;
			}
			case FUE2NetScriptHUD::EWeaponCommand::StartFire:
				CallWith(W, TEXT("ClientStartFire"), [Fm](FUSParms& P) { P.Int(Fm); });
				break;
			case FUE2NetScriptHUD::EWeaponCommand::StopFire:
				CallWith(W, TEXT("ClientStopFire"), [Fm](FUSParms& P) { P.Int(Fm); });
				break;
			}
		});
	}

	bool GetScriptWeaponStateImpl(int32 Channel, FUE2NetScriptHUD::FScriptWeaponState& Out) const
	{
		FUSObject* W = MirrorOfChannel(Channel);
		if (!W)
		{
			return false;
		}
		// (AmmoAmount / MaxAmmo are simulated script functions: cheap, no side effects)
		auto IntCall = [W](const TCHAR* Name)
		{
			FUSFunction* F = USVM::FindFunction(W, FName(Name));
			if (!F)
			{
				return 0;
			}
			FUSParms P(F);
			P.Int(0);
			P.Call(W);
			return P.ReturnInt();
		};
		Out.Ammo = IntCall(TEXT("AmmoAmount"));
		Out.MaxAmmo = IntCall(TEXT("MaxAmmo"));
		if (const USPresentation::FAnim* A = USPresentation::FindAnim(W))
		{
			Out.Anim = A->Sequence;
			Out.AnimRate = A->Rate;
			Out.bAnimLoop = A->bLoop;
			Out.bAnimStopped = A->bStopped;
			Out.AnimSerial = A->Serial;
		}
		return true;
	}

	/**
	 * What a mod weapon's own HUD code shows as its ammo (HudCDeathmatch: Weapon.GetAmmoCount; BW: the magazine, and
	 * GetHUDAmmoText for magazine and reserve): only for weapon classes of a mod that override them.
	 */
	bool GetModWeaponAmmoImpl(int32 Channel, int32& OutCur, int32& OutMax, FString& OutText) const
	{
		FUSObject* W = MirrorOfChannel(Channel);
		if (!W || W->IsPendingKill() || !ClientRuns.Contains(W))
		{
			return false;
		}
		auto ModOverride = [W](const TCHAR* Name) -> FUSFunction*
		{
			FUSFunction* F = USVM::FindFunction(W, FName(Name));
			FUSClass* C = F ? F->GetOwnerClass() : nullptr;
			return C && !IsStockPackage(C->GetPackageName().ToString()) ? F : nullptr;
		};
		FUSFunction* Count = ModOverride(TEXT("GetAmmoCount"));
		FUSFunction* Text = ModOverride(TEXT("GetHUDAmmoText"));
		if (!Count && !Text)
		{
			return false;
		}
		if (Count && Count->Parms.Num() >= 2)
		{
			FUSParms P(Count);
			P.Float(0.f).Float(0.f);
			P.Call(W);
			OutMax = FMath::RoundToInt(P.GetFloat(0));
			OutCur = FMath::RoundToInt(P.GetFloat(1));
		}
		if (Text && Text->Parms.Num() >= 1)
		{
			FUSParms P(Text);
			P.Int(0);
			P.Call(W);
			OutText = P.ReturnStr();
		}
		return true;
	}

	void ScriptWeaponAnimEndImpl(int32 Channel)
	{
		FUSObject* W = MirrorOfChannel(Channel);
		if (W && IsScriptWeaponImpl(Channel))
		{
			RunGuarded(W, [&]() { CallWith(W, TEXT("AnimEnd"), [](FUSParms& P) { P.Int(0); }); });
		}
	}

	/**
	 * One frame of a fire mode as UE2's native weapon code runs it on the owning client: ModeTick, the fire mode's own timer
	 * (WeaponFire.SetTimer: TimerInterval / NextTimerPop), and while the weapon is ready (WS_ReadyToFire) the shots:
	 * held modes fire each time NextFireTime passes (bWaitForRelease: once per press); charged modes (bFireOnRelease) start
	 * holding (ModeHoldFire) and fire when released, or when they have been held for MaxHoldTime.
	 */
	void TickFireMode(FUSObject* W, FUSObject* F, float DeltaSeconds, bool bShots)
	{
		CallWith(F, TEXT("ModeTick"), [DeltaSeconds](FUSParms& P) { P.Float(DeltaSeconds); });
		const float Now = TimeSeconds;
		if (float* Interval = PropPtr<float>(F, TEXT("TimerInterval")); Interval && *Interval > 0.f)
		{
			float* Pop = PropPtr<float>(F, TEXT("NextTimerPop"));
			if (Pop && Now >= *Pop)
			{
				const uint32* Loop = PropPtr<uint32>(F, TEXT("bTimerLoop"));
				if (Loop && *Loop)
				{
					*Pop += *Interval;
				}
				else
				{
					*Interval = 0.f;
				}
				CallWith(F, TEXT("Timer"), [](FUSParms&) {});
			}
		}
		const uint8* ClientState = PropPtr<uint8>(W, TEXT("ClientState"));
		if (!bShots || !ClientState || *ClientState != 4) // EWeaponClientState WS_ReadyToFire
		{
			return;
		}
		uint32* bIsFiring = PropPtr<uint32>(F, TEXT("bIsFiring"));
		uint32* bFireOnRelease = PropPtr<uint32>(F, TEXT("bFireOnRelease"));
		uint32* bWaitForRelease = PropPtr<uint32>(F, TEXT("bWaitForRelease"));
		uint32* bNowWaiting = PropPtr<uint32>(F, TEXT("bNowWaiting"));
		uint32* bInstantStop = PropPtr<uint32>(F, TEXT("bInstantStop"));
		float* NextFireTime = PropPtr<float>(F, TEXT("NextFireTime"));
		float* HoldTime = PropPtr<float>(F, TEXT("HoldTime"));
		if (!bIsFiring || !NextFireTime || !HoldTime)
		{
			return;
		}
		if (bFireOnRelease && *bFireOnRelease)
		{
			if (*bIsFiring)
			{
				if (Now >= *NextFireTime)
				{
					if (*HoldTime <= 0.f)
					{
						CallWith(F, TEXT("ModeHoldFire"), [](FUSParms&) {});
					}
					*HoldTime += DeltaSeconds;
					if (const float* Longest = PropPtr<float>(F, TEXT("MaxHoldTime")); Longest && *Longest > 0.f && *HoldTime >= *Longest)
					{
						CallWith(F, TEXT("ModeDoFire"), [](FUSParms&) {});
					}
				}
			}
			else if ((*HoldTime > 0.f || (bInstantStop && *bInstantStop)) && Now >= *NextFireTime)
			{
				CallWith(F, TEXT("ModeDoFire"), [](FUSParms&) {});
				if (bInstantStop)
				{
					*bInstantStop = 0;
				}
			}
			return;
		}
		if (*bIsFiring)
		{
			const bool bWaiting = bWaitForRelease && *bWaitForRelease && bNowWaiting && *bNowWaiting;
			if (!bWaiting && Now >= *NextFireTime)
			{
				UE_LOG(LogUE2Net, Verbose, TEXT("UE2NetScriptHUD: %s.ModeDoFire at %.2f"), *F->GetName(), Now);
				CallWith(F, TEXT("ModeDoFire"), [](FUSParms&) {});
				if (bWaitForRelease && *bWaitForRelease && bNowWaiting)
				{
					*bNowWaiting = 1;
				}
			}
		}
		else if (bNowWaiting && bWaitForRelease && *bWaitForRelease)
		{
			*bNowWaiting = 0;
		}
	}

	/** The held script weapon's frame: Weapon.WeaponTick, then its fire modes. */
	void TickHeldScriptWeapon(float DeltaSeconds)
	{
		// the weapon in our hands (the server's ClientWeaponSet brings a script weapon up through its own code, not only
		// through our BringUp)
		if (const int32 OfSeat = WeaponOfSeat(SeatObj))
		{
			if (OfSeat != HeldScriptWeapon)
			{
				ScriptWeaponCommandImpl(OfSeat, FUE2NetScriptHUD::EWeaponCommand::BringUp, 0); // (it can come after its turret)
			}
		}
		else if (const FUE2NetPlay* Play = FUE2NetPlay::Get())
		{
			const int32 Cur = Play->GetCurrentWeaponChannel();
			if (Cur && Cur != HeldScriptWeapon && IsScriptWeaponImpl(Cur))
			{
				HeldScriptWeapon = Cur;
			}
		}
		FUSObject* W = MirrorOfChannel(HeldScriptWeapon);
		if (!W || !IsScriptWeaponImpl(HeldScriptWeapon))
		{
			return;
		}
		RunGuarded(W, [&]()
		{
			CallWith(W, TEXT("WeaponTick"), [DeltaSeconds](FUSParms& P) { P.Float(DeltaSeconds); });
			for (int32 Fm = 0; Fm < 2; ++Fm)
			{
				if (FUSObject* F = FireModeOf(W, Fm))
				{
					TickFireMode(W, F, DeltaSeconds, true);
				}
			}
		});
	}

	void TickStandInWeaponImpl(int32 Channel, bool bHeld0, bool bHeld1, float DeltaSeconds)
	{
		FUSObject* W = MirrorOfChannel(Channel);
		FClientRun* R = W ? ClientRuns.Find(W) : nullptr;
		if (!R || R->bOff)
		{
			return;
		}
		R->bStandIn = true;
		RunGuarded(W, [&]()
		{
			PrepareWeapon(W);
			for (int32 Fm = 0; Fm < 2; ++Fm)
			{
				if (FUSObject* F = FireModeOf(W, Fm))
				{
					if (uint32* bIsFiring = PropPtr<uint32>(F, TEXT("bIsFiring")))
					{
						*bIsFiring = (Fm == 0 ? bHeld0 : bHeld1) ? 1u : 0u;
					}
					TickFireMode(W, F, DeltaSeconds, false); // (our stand-in plays the shots)
				}
			}
		});
	}

	void StandInFiredImpl(int32 Channel, uint8 Fm)
	{
		FUSObject* W = MirrorOfChannel(Channel);
		FUSObject* F = W ? FireModeOf(W, Fm) : nullptr;
		if (F && ClientRuns.Contains(W))
		{
			RunGuarded(W, [&]() { CallWith(F, TEXT("ModeDoFire"), [](FUSParms&) {}); });
		}
	}

	float GetScriptFireRateImpl(int32 Channel, uint8 Fm) const
	{
		FUSObject* W = MirrorOfChannel(Channel);
		FUSObject* F = W ? FireModeOf(W, Fm) : nullptr;
		const float* Rate = F ? PropPtr<float>(F, TEXT("FireRate")) : nullptr;
		return Rate ? *Rate : -1.f;
	}

	/** UE2's console: an exec function of the viewport's interactions' owners: our controller, then its pawn and weapon. */
	bool ConsoleExecImpl(const FString& Command, bool bModOnly = false)
	{
		FString Name, Args;
		if (!Command.TrimStartAndEnd().Split(TEXT(" "), &Name, &Args))
		{
			Name = Command.TrimStartAndEnd();
		}
		FUSObject* PC = GetPC();
		FUSObject* Pawn = GetObj(PC, TEXT("Pawn"));
		FUSObject* Weapon = GetObj(Pawn, TEXT("Weapon"));
		for (FUSObject* Target : { PC, Pawn, Weapon })
		{
			FUSFunction* F = Target ? USVM::FindFunction(Target, FName(*Name)) : nullptr;
			if (!F || !(F->FunctionFlags & USFlags::FUNC_Exec))
			{
				continue;
			}
			if (bModOnly && (!F->GetOwnerClass() || IsStockPackage(F->GetOwnerClass()->GetPackageName().ToString())))
			{
				continue;
			}
			TArray<FString> Words;
			Args.ParseIntoArrayWS(Words);
			FUSParms P(F);
			int32 i = 0;
			for (FUSProperty* Parm : F->Parms)
			{
				if (Parm == F->ReturnProperty)
				{
					continue;
				}
				// the last string parameter takes the rest of the line, as UE2's exec parser does
				const FString W = Words.IsValidIndex(i) ? Words[i] : FString();
				switch (Parm->Type)
				{
				case EUSType::Str:
				{
					FString Rest;
					for (int32 j = i; j < Words.Num(); ++j)
					{
						Rest += (j > i ? TEXT(" ") : TEXT("")) + Words[j];
					}
					P.Str(Parm == F->Parms.Last() ? Rest : W);
					break;
				}
				case EUSType::Int: P.Int(FCString::Atoi(*W)); break;
				case EUSType::Float: P.Float(FCString::Atof(*W)); break;
				case EUSType::Byte: P.Byte(uint8(FCString::Atoi(*W))); break;
				case EUSType::Bool: P.Bool(W == TEXT("1") || W.Equals(TEXT("true"), ESearchCase::IgnoreCase)); break;
				case EUSType::Name: P.Name(FName(*W)); break;
				default: P.Skip(); break;
				}
				++i;
			}
			if (ClientRuns.Contains(Target))
			{
				RunGuarded(Target, [&]() { P.Call(Target); });
			}
			else
			{
				P.Call(Target);
			}
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: console %s ran %s.%s"), *Command, *Target->Class->GetName(), *Name);
			return true;
		}
		return false;
	}

	// The field cache identifies parameters by their names on the declaring
	// function. UE2 resolves a virtual override by position, even if its
	// parameters have different names. Unmapped arguments remain zero.
	void UnpackArguments(int32 Channel, const FUSFunction* Decl, const FUSFunction* Implementation,
		const TArray<TPair<FName, FUE2NetValue>>& Params, FUSParms& Args, FString* Menu = nullptr)
	{
		for (int32 Index = 0; Index < Implementation->Parms.Num(); ++Index)
		{
			FUSProperty* P = Implementation->Parms[Index];
			const FUSProperty* Source = Decl->Parms.IsValidIndex(Index) ? Decl->Parms[Index] : P;
			if (P == Implementation->ReturnProperty || Source->Type != P->Type) continue;
			for (const TPair<FName, FUE2NetValue>& V : Params)
			{
				if (V.Key != Source->Name) continue;
				WriteValue(P, Args.ParmAddr(Index), V.Value, Channel, P->Name.ToString());
				if (Menu && P->Type == EUSType::Str && Menu->IsEmpty())
				{
					*Menu = Args.GetStr(Index);
				}
				break;
			}
		}
	}

	/**
	 * A function the server calls on a mod actor that runs client code (ClientWeaponSet, ClientForceAmmoUpdate, a mod's own
	 * client calls): it runs in the mirror, as on UE2's client.
	 */
	bool RunClientFunction(const FUE2NetActor& A, FUSFunction* Function, const TArray<TPair<FName, FUE2NetValue>>& Params)
	{
		FUSObject* O = MirrorOfChannel(A.Channel);
		// The net cache contains the original declaration. Leave stock controller RPCs (including
		// overrides of movement, HUD and messages) to the native handlers that already receive them.
		if (O && A.Channel == PCChannel)
		{
			const FUSClass* Decl = Function->GetOwnerClass();
			const FName Name = Function->Name;
			if (Name == TEXT("ClientSetBehindView"))
			{
				// the answer to BehindView, which the seat's NextWeapon and PrevWeapon ask for: in through the windows, or out again
				const FUE2NetPlay* Play = FUE2NetPlay::Get();
				return Play && RunInSeat(Play->GetVehicleChannel(), [&](FUSObject*, FUSObject* PC)
				{
					TGuardValue<FUSObject*> GA(DeliveringActor, PC);
					TGuardValue<FUSFunction*> GF(DeliveringFunction, USVM::FindFunction(PC, Name));
					CallWith(PC, TEXT("ClientSetBehindView"), [&](FUSParms& Args)
					{
						Args.Bool(Params.ContainsByPredicate([](const TPair<FName, FUE2NetValue>& P) { return P.Key == TEXT("B") && P.Value.I != 0; }));
					});
				});
			}
			// (the zoom is the script controller's own: RunZoom)
			const bool bZoom = Name == TEXT("ToggleZoom") || Name == TEXT("StopZoom") || Name == TEXT("EndZoom") || Name == TEXT("SetFOVAngle");
			if (!bClientCode || !Decl || (IsStockPackage(Decl->GetPackageName().ToString()) && !bZoom)
				|| IsDeniedPackage(Decl->GetPackageName().ToString()) || !USVM::IsNetFunction(Function))
			{
				return false;
			}
		}
		if (O && O == SeatObj && Function->Name == TEXT("FixPCRotation"))
		{
			// he gets out of the vehicle from which he looked out, relative to that: he goes on looking the same way
			return RunInSeat(A.Channel, [this](FUSObject* Seat, FUSObject* PC)
			{
				CallWith(Seat, TEXT("FixPCRotation"), [PC](FUSParms& Args) { Args.Object(PC); });
			});
		}
		const FClientRun* R = O ? CallBudget(O) : nullptr;
		FUSFunction* F = R && !R->bOff ? USVM::FindFunction(O, Function->Name) : nullptr;
		UE_LOG(LogUE2Net, Verbose, TEXT("UE2NetScriptHUD: server call %s on %s: %s"), *Function->GetName(), O ? *O->GetName() : TEXT("(no mirror)"),
			F ? TEXT("run") : (R ? TEXT("no such function") : TEXT("not running client code")));
		if (!F)
		{
			return false;
		}
		FUSParms Args(F);
		UnpackArguments(A.Channel, Function, F, Params, Args);
		{
			TGuardValue<FUSObject*> GA(DeliveringActor, O);
			TGuardValue<FUSFunction*> GF(DeliveringFunction, F);
			RunGuarded(O, [&]() { Args.Call(O); });
		}
		if (F->Name == TEXT("ClientKDriverEnter"))
		{
			SeatEntered = O;
		}
		else if (F->Name == TEXT("ClientKDriverLeave") && O == SeatObj)
		{
			SeatObj = nullptr;
		}
		return true;
	}

	/** True when a mirrored actor's own client code shows an attachment of that class (Net/UE2NetModWeapons stand-in). */
	bool HasClientAttachment(int32 Channel, const FString& ClassPath) const
	{
		for (const TPair<FUSObject*, FClientRun>& KV : ClientRuns)
		{
			FUSObject* Base = KV.Value.bMirrored ? nullptr : USProps().Base.Get<FUSObject*>(KV.Key);
			const int32* Ch = Base ? ChannelOf.Find(Base) : nullptr;
			if (Ch && *Ch == Channel && KV.Key->Class->GetPathName().Equals(ClassPath, ESearchCase::IgnoreCase) && Visuals && Visuals->Find(KV.Key))
			{
				return true;
			}
		}
		return false;
	}

	static FUSClass* RTActor() { return FUSRuntime::Get().ActorClass; }
	static FUSClass* RTPawn() { return FUSRuntime::Get().PawnClass; }

	void InitWeaponFires(FUSObject* Weapon)
	{
		FUSProperty* Classes = Weapon->FindProperty(TEXT("FireModeClass"));
		FUSProperty* ModeProp = Weapon->FindProperty(TEXT("FireMode"));
		if (!Classes || !ModeProp || Classes->Type != EUSType::Class || ModeProp->Type != EUSType::Object)
		{
			return;
		}
		for (int32 i = 0; i < FMath::Min(Classes->ArrayDim, ModeProp->ArrayDim); ++i)
		{
			FUSObject* C = *reinterpret_cast<FUSObject**>(Weapon->Data + Classes->Offset + i * Classes->ElementSize);
			FUSObject*& FireObj = *reinterpret_cast<FUSObject**>(Weapon->Data + ModeProp->Offset + i * ModeProp->ElementSize);
			if (FireObj || !C || !(C->Flags & USF_Field))
			{
				continue;
			}
			FireObj = Script->ConstructObject(static_cast<FUSClass*>(C), Weapon, NAME_None);
			if (FireObj) FireObj->InitExecution();
			SetObj(FireObj, TEXT("Weapon"), Weapon);
			SetObj(FireObj, TEXT("Level"), Level);
			if (FUSProperty* TM = FireObj ? FireObj->FindProperty(TEXT("ThisModeNum")) : nullptr)
			{
				FireObj->Data[TM->Offset] = uint8(i);
			}
			// InitWeaponFires also gives the weapon its ammo classes (Weapon.AmmoClass[i] = FireMode[i].AmmoClass)
			FUSProperty* WAmmo = Weapon->FindProperty(TEXT("AmmoClass"));
			FUSObject* FireAmmo = GetObj(FireObj, TEXT("AmmoClass"));
			if (WAmmo && WAmmo->Type == EUSType::Class && i < WAmmo->ArrayDim && FireAmmo)
			{
				FUSObject*& Slot = *reinterpret_cast<FUSObject**>(Weapon->Data + WAmmo->Offset + i * WAmmo->ElementSize);
				Slot = Slot ? Slot : FireAmmo;
			}
		}
	}

	void NotifyReceive(FUSObject* O, uint32 OldTrigger)
	{
		if (const uint32* Notify = PropPtr<uint32>(O, TEXT("bNetNotify")); Notify && *Notify)
		{
			CallClientEvent(O, TEXT("PostNetReceive"));
		}
		if (uint8* OldTeam = ChainHas(O->Class, TEXT("Vehicle")) ? PropPtr<uint8>(O, TEXT("OldTeam")) : nullptr)
		{
			// (a fighter gets the trail of its engines then, in its team's colour)
			if (const uint8* Team = PropPtr<uint8>(O, TEXT("Team")); Team && *Team != *OldTeam)
			{
				*OldTeam = *Team;
				CallClientEvent(O, TEXT("TeamChanged"));
			}
		}
		// UE2 compares with the value saved before this property block, after
		// PostNetReceive has run. Repeating an unchanged value does not trigger.
		if (const uint32* Trigger = PropPtr<uint32>(O, TEXT("bClientTrigger")); Trigger && *Trigger != OldTrigger)
		{
			CallClientEvent(O, TEXT("ClientTrigger"));
		}
	}

	/** A gun that others fire: the server counts its shots, and what they hit; 0 when it ceases fire. */
	void ShowGun(FUSObject* Gun, const TArray<FString>& Changed)
	{
		const auto Count = [&](const TCHAR* Name)
		{
			const uint8* Now = Changed.Contains(Name) ? PropPtr<uint8>(Gun, Name) : nullptr;
			return Now ? int32(*Now) : INDEX_NONE;
		};
		if (const int32 Shots = Count(TEXT("FlashCount")); Shots != INDEX_NONE)
		{
			if (Shots)
			{
				CallClientEvent(Gun, TEXT("FlashMuzzleFlash"));
			}
			if (FUSObject* Flames = GetObj(Gun, TEXT("AmbientEffectEmitter")); Flames && !Flames->IsPendingKill())
			{
				RunGuarded(Gun, [&]() { CallWith(Flames, TEXT("SetEmitterStatus"), [Shots](FUSParms& P) { P.Bool(Shots != 0); }); });
			}
		}
		if (Count(TEXT("HitCount")) > 0)
		{
			CallClientEvent(Gun, TEXT("ClientSpawnHitEffects"));
		}
	}

	/** Its ThirdPersonEffects is the mod's or a turret's: those of UT2004's hand weapons are shown natively (ArenaWeaponEffects.h). */
	static bool HasOwnEffects(FUSObject* O)
	{
		const FUSFunction* F = USVM::FindFunction(O, TEXT("ThirdPersonEffects"));
		const FUSClass* Owner = F ? F->GetOwnerClass() : nullptr;
		return Owner && (IsOfAssault(Owner) || !IsStockPackage(Owner->GetPackageName().ToString()));
	}

	bool ShowsShotsImpl(int32 Channel)
	{
		FUSObject* const* Hit = Mirrors.Find(Channel);
		const FClientRun* Run = Hit && *Hit && !(*Hit)->IsPendingKill() ? CallBudget(*Hit) : nullptr;
		return Run && !Run->bOff && HasOwnEffects(*Hit);
	}

	void Update(const FUE2NetActor& A, const TArray<FString>& Changed)
	{
		FUSObject* const* Hit = Mirrors.Find(A.Channel);
		if (!Hit)
		{
			Open(A);
			return;
		}
		// SetNetMode runs once per bunch. A replicated bNetOwner overrides the
		// computed value and remains in effect through subsequent calls in it.
		if (A.bFirstFieldBlock) USProps().UpdateNetOwner(*Hit);
		// The owning controller gets one receive notification for the
		// opening properties. Consecutive calls before SetPlayer don't
		// constitute further property updates.
		if (bOpeningPC && A.Channel == PCChannel && Changed.IsEmpty()) return;
		const bool bRun = CallBudget(*Hit) != nullptr;
		const uint32* Trigger = bRun ? PropPtr<uint32>(*Hit, TEXT("bClientTrigger")) : nullptr;
		const uint32 OldTrigger = Trigger ? *Trigger : 0;
		for (const FString& Key : Changed)
		{
			WriteKey(*Hit, A, Key);
		}
		if (bRun)
		{
			// UE2's replication callbacks: PostNetReceive with bNetNotify, ClientTrigger when bClientTrigger flips, the effects
			// of shots when FlashCount changes (WeaponAttachment.ThirdPersonEffects)
			FUSObject* O = *Hit;
			const FClientRun* Run = ClientRuns.Find(O);
			const bool bGun = Run && Run->bGun;
			if (bGun)
			{
				SyncClientLocation(O, *Run);
			}
			NotifyReceive(O, OldTrigger);
			if (bGun)
			{
				ShowGun(O, Changed);
			}
			else if (Changed.Contains(TEXT("FlashCount")) && HasOwnEffects(O))
			{
				CallClientEvent(O, TEXT("ThirdPersonEffects"));
			}
		}
		if (Changed.IsEmpty()) return;
		if (A.Channel == PCChannel && GRI)
		{
			SetObj(*Hit, TEXT("GameReplicationInfo"), GRI);
		}
		if (Changed.Contains(TEXT("bTearOff")))
		{
			FUSObject* O = *Hit;
			FUSProperty* T = O->FindProperty(TEXT("bTearOff"));
			if (T && T->Type == EUSType::Bool && *reinterpret_cast<const uint32*>(O->Data + T->Offset))
			{
				TearOff(A.Channel, O);
			}
		}
	}

	/**
	 * UE2 bTearOff: the client's copy leaves the channel and becomes its own (ROLE_Authority), then gets TornOff (a
	 * dying pawn, BW's M46 sticky mine). One running client code keeps running as a client-side actor; the channel's close
	 * no longer touches it. UE2 also lets a pawn die then (PlayDying); here, those whose end isn't shown by our native code: a
	 * turret of Assault blows up.
	 */
	void TearOff(int32 Channel, FUSObject* O)
	{
		FClientRun* R = ClientRuns.Find(O);
		if (!R || O == GetPC())
		{
			return;
		}
		USProps().Role.Set<uint8>(O, UE2_ROLE_Authority);
		USProps().RemoteRole.Set<uint8>(O, 0);
		// what our world shows for the channel (a player's body: ragdoll, gibs) stays ours; the script's actor is not
		// drawn a second time from its mesh (a mod pawn's corpse stood in its reference pose next to our ragdoll)
		FUE2NetWorld* NW = FUE2NetWorld::Get();
		R->bNativeBody = !R->bShows && ((NW && NW->GetNativeActor(Channel) != nullptr) || (RTPawn() && O->Class->IsChildOf(RTPawn()))); // (our own pawn: our corpse)
		Mirrors.Remove(Channel);
		ChannelOf.Remove(O);
		R->bMirrored = false;
		const bool bShows = R->bShows;
		Script->LocalActors.AddUnique(O);
		CallClientEvent(O, TEXT("TornOff"));
		const uint32* Died = bShows ? PropPtr<uint32>(O, TEXT("bPlayedDeath")) : nullptr;
		if (Died && !*Died && !O->IsPendingKill())
		{
			RunGuarded(O, [&]()
			{
				CallWith(O, TEXT("PlayDying"), [O](FUSParms& Parms)
				{
					const FUSVector* Where = PropPtr<FUSVector>(O, TEXT("TakeHitLocation"));
					Parms.Object(GetObj(O, TEXT("HitDamageType"))).Vector(Where ? *Where : FUSVector());
				});
			});
		}
	}

	/** UE2 bNetTemporary: the server sends it once, and its client keeps it. True if that is what it is, and it runs here from now on. */
	bool KeepTemporary(int32 Channel, FUSObject* O, AActor* Native)
	{
		FClientRun* R = ClientRuns.Find(O);
		const uint32* Temporary = R && !R->bOff ? PropPtr<uint32>(O, TEXT("bNetTemporary")) : nullptr;
		if (!Temporary || !*Temporary || O->IsPendingKill())
		{
			return false;
		}
		Mirrors.Remove(Channel);
		ChannelOf.Remove(O);
		R->bMirrored = false;
		R->bNativeBody = Native != nullptr && !R->bShows;
		if (Native)
		{
			Flown.Add(O, Native);
		}
		Script->LocalActors.AddUnique(O);
		return true;
	}

	void LetFly(int32 Channel, AActor& Native)
	{
		FUSObject* const* O = Mirrors.Find(Channel);
		if (O && *O && ChainHas((*O)->Class, TEXT("Projectile")))
		{
			KeepTemporary(Channel, *O, &Native);
		}
	}

	/** Neither of the two stays without the other. */
	void DropFlown()
	{
		for (const TWeakObjectPtr<AActor>& Left : TArray<TWeakObjectPtr<AActor>>(MoveTemp(FlownLeft)))
		{
			if (AActor* Native = Left.Get())
			{
				Native->Destroy();
			}
		}
		FlownLeft.Reset();
		TArray<FUSObject*> Gone;
		for (const TPair<FUSObject*, TWeakObjectPtr<AActor>>& KV : Flown)
		{
			if (!KV.Value.IsValid())
			{
				Gone.Add(KV.Key);
			}
		}
		for (FUSObject* O : Gone)
		{
			RunGuarded(O, [&]() { Script->DestroyActor(O); });
			Flown.Remove(O);
		}
	}

	/** The projectile whose code runs here and for which Native stands, or null. */
	FUSObject* FindProjectile(const AActor& Native) const
	{
		FUSObject* O = nullptr;
		for (const TPair<FUSObject*, TWeakObjectPtr<AActor>>& KV : Flown)
		{
			O = KV.Value.Get() == &Native ? KV.Key : O;
		}
		O = O ? O : Script->MirrorOf ? Script->MirrorOf(Native) : nullptr;
		const FClientRun* R = O && !O->IsPendingKill() ? ClientRuns.Find(O) : nullptr;
		return R && !R->bOff && ChainHas(O->Class, TEXT("Projectile")) ? O : nullptr;
	}

	bool Fly(const AActor& Native, float DeltaSeconds, FUE2NetScriptHUD::FFlight& Out)
	{
		FUSObject* O = FindProjectile(Native);
		if (!O || !ClientRuns.FindChecked(O).bShows)
		{
			return false;
		}
		const FUSEngineProps& P = USProps();
		UE2NetScriptMovement::Move(O, DeltaSeconds, Native.GetWorld(), Level, true);
		const FUSVector Speed = P.Velocity.Get<FUSVector>(O);
		const float Radius = P.CollisionRadius.Get<float>(O);
		Out.Location = USUnits::FromUE2(P.Location.Get<FUSVector>(O));
		Out.Rotation = USUnits::FromUE2(P.Rotation.Get<FUSRotator>(O));
		Out.Velocity = FVector(Speed.X, Speed.Y, Speed.Z) * ArenaUE2World::Scale;
		Out.Physics = P.Physics.Get<uint8>(O);
		Out.bBounces = USValues::Read<uint32>(O, TEXT("bBounce")) != 0;
		Out.bMeetsLevel = Out.Physics != 1 && USValues::Read<uint32>(O, TEXT("bCollideWorld")) != 0; // (what walks is on the floor)
		Out.bMeetsActors = USValues::Read<uint32>(O, TEXT("bCollideActors")) != 0;
		Out.Extent = FVector(Radius, Radius, P.CollisionHeight.Get<float>(O)) * ArenaUE2World::Scale;
		return true;
	}

	bool RunProjectile(const AActor& Native, const UArenaScriptEffects::FActor& Now, UArenaScriptEffects::EHappens What, const FVector& Normal, const AActor* Other,
		UArenaScriptEffects::FAfter& After)
	{
		FUSObject* O = FindProjectile(Native);
		if (!O)
		{
			return false;
		}
		using EHappens = UArenaScriptEffects::EHappens;
		const AActor* Shown = ClientRuns.FindChecked(O).bShows && Visuals ? Visuals->Find(O) : nullptr;
		if (What == EHappens::Gone)
		{
			// (one with a channel: Close)
			After.bEnds = After.bGone = true;
			if (Flown.Contains(O))
			{
				RunGuarded(O, [&]() { Script->DestroyActor(O); });
			}
		}
		else
		{
			// (this world has a clock of its own, and lets the actor's timer go off itself)
			UArenaScriptEffects::FActor Here = Now;
			Here.LastSeen = FMath::Max(Shown ? UArenaScriptEffects::GetLastSeen(*Shown) : -1000.0, Here.LastSeen) + TimeSeconds - Native.GetWorld()->GetTimeSeconds();
			FUSObject* Hit = Other ? Script->GetHitActor(Other) : nullptr;
			RunGuarded(O, [&]() { After = UArenaScriptEffects::Happen(*O, Here, What, Normal, Hit, *Level); });
			After.Timer = 0.f;
			if ((What == EHappens::Wall || What == EHappens::Land) && !After.bEnds && !After.bBounces && !O->IsPendingKill())
			{
				// (along the wall from here)
				const FUSVector Speed = USProps().Velocity.Get<FUSVector>(O);
				const FVector Way(Speed.X, Speed.Y, Speed.Z);
				USProps().Velocity.Set<FUSVector>(O, FUSVector(Way - FMath::Min(Way | Normal, 0.0) * Normal));
			}
		}
		ForgetDestroyed();
		Script->CleanupDestroyed();
		return true;
	}

	void Close(const FUE2NetActor& A)
	{
		FUSObject* O = nullptr;
		if (!Mirrors.RemoveAndCopyValue(A.Channel, O) || !O || O == Level)
		{
			return;
		}
		// (what our own code shows, a beam or a translocator's flash, goes as it always did)
		if (!A.bStatic && FUE2NetWorld::ShowsNothingOf(A.Class) && KeepTemporary(A.Channel, O, nullptr))
		{
			return;
		}
		if (A.bStatic && O->Linker && (USProps().bStatic.Get<uint32>(O) || USProps().bNoDelete.Get<uint32>(O)))
		{
			// These belong to the map even while their channel is irrelevant.
			ChannelOf.Remove(O);
			ClientRuns.Remove(O);
			return;
		}
		if (ClientRuns.Contains(O))
		{
			USProps().bPendingDelete.Set<uint32>(O, 1u);
			CallClientEvent(O, TEXT("EndState"));
			CallClientEvent(O, TEXT("Destroyed"));
			USProps().NotifyOwner(O, TEXT("LostChild"));
			USProps().bDeleteMe.Set<uint32>(O, 1u);
			ClientRuns.Remove(O);
		}
		ChannelOf.Remove(O);
		ForgetSeat(O);
		if (O == GRI)
		{
			GRI = nullptr;
			USProps().GRI.Set<FUSObject*>(Level, nullptr);
		}
		if (A.Channel == PCChannel)
		{
			PCChannel = 0;
			bOpeningPC = false;
			bPCInitialised = false;
			Script->LocalPC = nullptr;
		}
		bPRIsDirty = bPRIsDirty || ChainHas(O->Class, TEXT("PlayerReplicationInfo"));
		// a static map actor's channel closing leaves cached references to it
		for (auto It = StaticRefs.CreateIterator(); It; ++It)
		{
			if (It.Value() == O)
			{
				It.RemoveCurrent();
			}
		}
		Script->TimerOnly.Remove(O);
		Script->LocalActors.Remove(O);
		Script->MarkPendingKill(O);
		ForgetDestroyed();
		Script->CleanupDestroyed();
	}

	FUSObject* GetPC() const
	{
		FUSObject* const* Hit = PCChannel ? Mirrors.Find(PCChannel) : nullptr;
		return Hit ? *Hit : nullptr;
	}

	void CheckPlayerController()
	{
		if (bOpeningPC || (PCChannel && bPCInitialised))
		{
			return;
		}
		const int32 Ch = Connection.FindPlayerControllerChannel();
		FUSObject* const* Hit = Ch ? Mirrors.Find(Ch) : nullptr;
		if (!Hit)
		{
			return;
		}
		if (PCChannel != Ch)
		{
			PCChannel = Ch;
			ControllerCalls = {};
		}
		FUSObject* PC = *Hit;
		Script->LocalPC = PC;
		USProps().Role.Set<uint8>(PC, UE2_ROLE_AutonomousProxy);
		SetObj(PC, TEXT("Player"), PlayerObj);
		// Report OpenUT2k4's genuine render state on the UE2-compatibility PlayerController fields
		// Engine.PlayerController.RendMap / .ShowFlags. These exist only as a UE2 representation -- OpenUT2k4
		// draws through its own renderer, not these fields -- so the replicated default of 0 misstates the
		// client as "rendering nothing" (RendMap 0 = REN_None, ShowFlags 0 = no categories drawn). OpenUT2k4 in
		// fact renders the full in-game scene with dynamic lighting: world geometry (BSP), static meshes,
		// terrain, actors, the backdrop, particles, distance fog, coronas, fluid surfaces and projectors are all
		// drawn, nothing hidden or made see-through, and no wireframe / unlit / editor modes. Set the fields to
		// the UE2 values that describe exactly that -- render mode REN_DynLight and the SHOW_* bits for the
		// categories actually drawn -- derived from the UE2 flag meanings, not fitted to any reader. OpenUT2k4
		// exposes no per-category render toggles through these fields, so for the stock renderer this is its
		// true, fixed render profile (it is the normal in-game profile a retail UT2004 client also reports).
		{
			const int32 REN_DynLight = 5; // UE2 ERenderType: dynamic-lit view, the normal in-game render mode
			const int32 InGameShowFlags =
				0x00000004 /* SHOW_Backdrop     */ | 0x00000008 /* SHOW_Actors        */ |
				0x00000800 /* SHOW_PlayerCtrl   */ | 0x00004000 /* SHOW_RealTime      */ |
				0x00008000 /* SHOW_StaticMeshes */ | 0x00040000 /* SHOW_Terrain       */ |
				0x00080000 /* SHOW_DistanceFog  */ | 0x00400000 /* SHOW_Coronas       */ |
				0x01000000 /* SHOW_Particles    */ | 0x02000000 /* SHOW_BSP           */ |
				0x10000000 /* SHOW_FluidSurfaces*/ | 0x20000000 /* SHOW_Projectors    */;
			if (FUSProperty* RendMap = PC->FindProperty(TEXT("RendMap")); RendMap && RendMap->Type == EUSType::Int)
			{
				*reinterpret_cast<int32*>(PC->Data + RendMap->Offset) = REN_DynLight;
			}
			if (FUSProperty* ShowFlags = PC->FindProperty(TEXT("ShowFlags")); ShowFlags && ShowFlags->Type == EUSType::Int)
			{
				*reinterpret_cast<int32*>(PC->Data + ShowFlags->Offset) = InGameShowFlags;
			}
		}
		if (!GetObj(PC, TEXT("ViewTarget"))) SetObj(PC, TEXT("ViewTarget"), PC);
		if (GRI)
		{
			SetObj(PC, TEXT("GameReplicationInfo"), GRI);
		}
		if (PlayerObj)
		{
			SetObj(PlayerObj, TEXT("Actor"), PC);
			SetObj(PlayerObj, TEXT("OldActor"), PC);
			if (FUSProperty* Speed = PlayerObj->FindProperty(TEXT("CurrentNetSpeed")); Speed && Speed->Type == EUSType::Int)
			{
				*reinterpret_cast<int32*>(PlayerObj->Data + Speed->Offset) = Connection.GetSettings().NetSpeed;
			}
		}
		SetObj(CanvasObj, TEXT("Viewport"), PlayerObj);
		// Player.GUIController before the controller's own code runs (mods open their menus through it)
		{
			// The viewport services have stable names across travel. We construct them
			// lazily when the local controller arrives, after entering the map.
			TGuardValue<bool> StartupNames(Script->bMakeNames, true);
			EnsureGui();
			EnsureConsole();
		}
		if (!bPCInitialised)
		{
			bPCInitialised = true;
			const double T0 = FPlatformTime::Seconds();
			const uint64 Aborts = USVM::GStatAborts;
			// In HUD-only mode there was no client event sequence in Open.
			if (!bClientCode) USActors::CallEvent(PC, TEXT("PostBeginPlay"));
			// APlayerController::SetPlayer initializes the local controller's PlayerInput once.
			if (PlayerObj && ChainHas(PlayerObj->Class, TEXT("Viewport")))
			{
				USActors::CallEvent(PC, TEXT("InitInputSystem"));
			}
			FUSObject* Input = GetObj(PC, TEXT("PlayerInput"));
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: %s initialized with %s and %s (%.1f ms%s)"), *PC->Class->GetPathName(),
				PlayerObj ? *PlayerObj->Class->GetPathName() : TEXT("no player"), Input ? *Input->Class->GetPathName() : TEXT("no player input"),
				(FPlatformTime::Seconds() - T0) * 1000.0, USVM::GStatAborts != Aborts ? TEXT(", script error") : TEXT(""));
			// PostBeginPlay spawned a default HUD (SpawnDefaultHUD): the server's ClientSetHUD replaces it
			AddModInteractions(PC);
		}
		if (PendingHUDDeclaration)
		{
			FUSFunction* Decl = PendingHUDDeclaration;
			PendingHUDDeclaration = nullptr;
			TArray<TPair<FName, FUE2NetValue>> Params = MoveTemp(PendingSetHUD);
			if (PendingHUDChannel == PCChannel) RunSetHUD(Decl, Params);
		}
	}

	/**
	 * Interactions a mod's client code adds for the local player and keeps in a controller property (UTComp's mutator Tick:
	 * BS_xPlayer.Overlay = InteractionMaster.AddInteraction("UTComp_Overlay", Player), the team / powerup overlay): a
	 * controller property typed as an Interaction subclass that is still None gets that interaction, through the stock
	 * InteractionMaster.AddInteraction. If the mutator's own Tick adds one afterwards, ours goes (DropDoubledInteractions).
	 */
	void AddModInteractions(FUSObject* PC)
	{
		FUSRuntime& RT = FUSRuntime::Get();
		FUSClass* InteractionClass = RT.FindClass(TEXT("Engine.Interaction"));
		FUSFunction* Add = InteractionMaster ? USVM::FindFunction(InteractionMaster, TEXT("AddInteraction")) : nullptr;
		if (!InteractionClass || !Add)
		{
			return;
		}
		for (FUSProperty* P : PC->Class->AllProps)
		{
			if (P->Type != EUSType::Object || !P->PropertyClass || P->PropertyClass == InteractionClass || !P->PropertyClass->IsChildOf(InteractionClass)
				|| IsStockPackage(P->PropertyClass->GetPackageName().ToString()) || IsDeniedPackage(P->PropertyClass->GetPackageName().ToString())
				|| *reinterpret_cast<FUSObject**>(PC->Data + P->Offset))
			{
				continue;
			}
			FUSParms Parms(Add);
			Parms.Str(P->PropertyClass->GetPathName()).Object(PlayerObj);
			Parms.Call(InteractionMaster);
			FUSObject* I = Parms.ReturnObject();
			*reinterpret_cast<FUSObject**>(PC->Data + P->Offset) = I;
			if (I)
			{
				OwnInteractions.Add(I);
			}
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: interaction %s added for %s.%s%s"), *P->PropertyClass->GetPathName(), *PC->Class->GetName(),
				*P->GetName(), I ? TEXT("") : TEXT(" (failed)"));
		}
	}

	void DropDoubledInteractions()
	{
		FUSProperty* Local = OwnInteractions.Num() && PlayerObj && PlayerObj->Data ? PlayerObj->FindProperty(TEXT("LocalInteractions")) : nullptr;
		FUSFunction* Remove = Local && Local->Type == EUSType::Array ? USVM::FindFunction(InteractionMaster, TEXT("RemoveInteraction")) : nullptr;
		for (int32 i = Remove ? OwnInteractions.Num() - 1 : -1; i >= 0; --i)
		{
			FUSObject* const Ours = OwnInteractions[i];
			const FUSScriptArray& List = *reinterpret_cast<const FUSScriptArray*>(PlayerObj->Data + Local->Offset);
			FUSObject* const* All = reinterpret_cast<FUSObject* const*>(List.Data);
			FUSObject* const* Theirs = Algo::FindByPredicate(MakeArrayView(All, List.Num), [Ours](const FUSObject* I) { return I && I != Ours && I->Class == Ours->Class; });
			if (!Theirs)
			{
				continue;
			}
			FUSObject* const Stays = *Theirs;
			FUSParms Parms(Remove);
			Parms.Object(Ours);
			Parms.Call(InteractionMaster);
			if (FUSObject* PC = GetPC())
			{
				for (FUSProperty* P : PC->Class->AllProps)
				{
					if (P->Type == EUSType::Object && P->ArrayDim == 1 && *reinterpret_cast<FUSObject**>(PC->Data + P->Offset) == Ours)
					{
						*reinterpret_cast<FUSObject**>(PC->Data + P->Offset) = Stays;
					}
				}
			}
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: the mod has added its interaction %s itself"), *Ours->Class->GetPathName());
			OwnInteractions.RemoveAt(i);
		}
	}

	/**
	 * A mod's info actor its client code finds for itself in its PlayerTick (UTComp: BS_xPlayer.UTCompPRI, the
	 * UTComp_PRI of our player, which its menu and HUD read): a controller
	 * property typed as a mod's ReplicationInfo subclass that is still None gets the mirrored actor of that class owned by
	 * our controller or our PlayerReplicationInfo (or the only one there is).
	 */
	double NextInfoFill = 0.0;
	void FillModInfoRefs(FUSObject* PC)
	{
		const double Now = FPlatformTime::Seconds();
		if (!PC || Now < NextInfoFill)
		{
			return;
		}
		NextInfoFill = Now + 0.5;
		FUSClass* RIClass = FUSRuntime::Get().FindClass(TEXT("Engine.ReplicationInfo"));
		FUSObject* MyPRI = GetObj(PC, TEXT("PlayerReplicationInfo"));
		for (FUSProperty* P : PC->Class->AllProps)
		{
			if (!RIClass || P->Type != EUSType::Object || P->ArrayDim != 1 || !P->PropertyClass || !P->PropertyClass->IsChildOf(RIClass)
				|| IsStockPackage(P->PropertyClass->GetPackageName().ToString()) || *reinterpret_cast<FUSObject**>(PC->Data + P->Offset))
			{
				continue;
			}
			FUSObject* Found = nullptr;
			int32 Count = 0;
			for (const TPair<int32, FUSObject*>& KV : Mirrors)
			{
				FUSObject* O = KV.Value;
				if (!O || O->IsPendingKill() || !O->Class->IsChildOf(P->PropertyClass))
				{
					continue;
				}
				++Count;
				FUSObject* Owner = USProps().Owner.Get<FUSObject*>(O);
				// a LinkedReplicationInfo of our PRI (PlayerReplicationInfo.CustomReplicationInfo -> NextReplicationInfo ...)
				bool bLinked = false;
				int32 Guard = 0;
				for (FUSObject* L = GetObj(MyPRI, TEXT("CustomReplicationInfo")); L && Guard < 16 && !bLinked; L = GetObj(L, TEXT("NextReplicationInfo")), ++Guard)
				{
					bLinked = L == O;
				}
				if (bLinked)
				{
					Found = O;
					Count = 1;
					break;
				}
				if ((Owner && (Owner == PC || Owner == MyPRI)) || (MyPRI && GetObj(O, TEXT("PRI")) == MyPRI))
				{
					Found = O;
				}
				else if (!Found && Count == 1)
				{
					Found = O;
				}
			}
			if (Found && (Count == 1 || USProps().Owner.Get<FUSObject*>(Found) == PC || USProps().Owner.Get<FUSObject*>(Found) == MyPRI || GetObj(Found, TEXT("PRI")) == MyPRI))
			{
				*reinterpret_cast<FUSObject**>(PC->Data + P->Offset) = Found;
				UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: %s.%s is %s"), *PC->Class->GetName(), *P->GetName(), *Found->GetName());
			}
		}
	}

	/**
	 * Player.Console, as UE2's engine makes it for the viewport: the class UT2004.ini names ([Engine.Engine] Console,
	 * XInterface.ExtendedConsole), added to the InteractionMaster's global interactions, with its ViewportOwner and
	 * InteractionMaster.Console set. Mods' menus use it: UT2Vote's map vote sends its vote and runs its commands through
	 * PlayerOwner().Player.Console.DelayedConsoleCommand (Console.Tick runs them through the controller's ConsoleCommand)
	 * and closes the typing line with TypingClose / ConsoleClose. Only ticked (keys, messages and drawing stay ours).
	 */
	void EnsureConsole()
	{
		// Mods can replace the console. The viewport, master and interaction arrays
		// own their live references, so a detached console can be collected.
		if (!PlayerObj || !InteractionMaster || GetObj(PlayerObj, TEXT("Console")))
		{
			return;
		}
		FUSRuntime& RT = FUSRuntime::Get();
		FUSClass* Base = RT.FindClass(TEXT("Engine.Console"));
		FUSFunction* Add = USVM::FindFunction(InteractionMaster, TEXT("AddInteraction"));
		if (!Base || !Add)
		{
			return;
		}
		TArray<FString> Values;
		FString ClassName = RT.GetConfigValue(TEXT("Engine.Engine"), TEXT("Console"), Values) && Values.Num() ? Values[0] : FString();
		FUSClass* C = ClassName.IsEmpty() ? nullptr : RT.FindClass(ClassName);
		if (!C || !C->IsChildOf(Base))
		{
			C = RT.FindClass(TEXT("XInterface.ExtendedConsole"));
			C = C && C->IsChildOf(Base) ? C : Base;
		}
		FUSParms Parms(Add);
		Parms.Str(C->GetPathName()).Object(nullptr);
		Parms.Call(InteractionMaster);
		FUSObject* ConsoleObj = Parms.ReturnObject();
		if (!ConsoleObj)
		{
			UE_LOG(LogUE2Net, Warning, TEXT("UE2NetScriptHUD: no console (%s)"), *C->GetPathName());
			return;
		}
		SetObj(ConsoleObj, TEXT("ViewportOwner"), PlayerObj);
		SetObj(PlayerObj, TEXT("Console"), ConsoleObj);
		SetObj(InteractionMaster, TEXT("Console"), ConsoleObj);
		USActors::CallEvent(ConsoleObj, TEXT("ViewportInitialized"));
		UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: console %s"), *C->GetPathName());
	}

	/**
	 * InteractionMaster.Process_PostRender / Process_Tick over the viewport's interactions; with bGlobal over the
	 * InteractionMaster's global ones (the console) instead.
	 */
	void ProcessInteractions(const TCHAR* Event, FUSObject* CanvasArg, float DeltaSeconds, bool bGlobal = false)
	{
		FUSObject* Owner = bGlobal ? InteractionMaster : PlayerObj;
		FUSProperty* Local = Owner ? Owner->FindProperty(bGlobal ? TEXT("GlobalInteractions") : TEXT("LocalInteractions")) : nullptr;
		FUSFunction* F = InteractionMaster ? USVM::FindFunction(InteractionMaster, FName(Event)) : nullptr;
		if (!Local || Local->Type != EUSType::Array || !F || reinterpret_cast<FUSScriptArray*>(Owner->Data + Local->Offset)->Num == 0 || F->Parms.Num() < 2)
		{
			return;
		}
		FUSParms Parms(F);
		Local->CopyComplete(Parms.ParmAddr(0), Owner->Data + Local->Offset);
		if (CanvasArg)
		{
			*reinterpret_cast<FUSObject**>(Parms.ParmAddr(1)) = CanvasArg;
		}
		else
		{
			*reinterpret_cast<float*>(Parms.ParmAddr(1)) = DeltaSeconds;
		}
		Parms.Call(InteractionMaster);
	}

	/**
	 * Deliver the player's genuine bound Fire/AltFire key as a UE2 key event into the viewport's local
	 * interaction chain, exactly as Engine.InteractionMaster.Process_KeyEvent does for a native client.
	 * This lets key-watching interactions (a server's input monitor, mod overlays) observe the real
	 * press/release. The key is resolved from the SAME binding source the monitor consults
	 * (GetInputBindings - the player's Fire/AltFire action mapping), so a rebind is honoured and the two
	 * agree. PlayerInput is not a local interaction, so this never re-executes Fire (no second shot): the
	 * native fire was already sent by FUE2NetPlay::HandleInput. We report a key only when one is really
	 * bound to the command, and HandleInput calls this only on a genuine fire press/release - so a fire
	 * state reached without a real fire command still produces no key event and is still caught.
	 */
	void DispatchFireKeyImpl(bool bAlt, bool bPressed)
	{
		if (!bReady || !bPCInitialised || !PlayerObj || !PlayerObj->Data || !InteractionMaster)
		{
			return;
		}
		TArray<FString> Binds;
		UE2NetModMenus::GetInputBindings(World.Get(), Binds);
		const TCHAR* Action = bAlt ? TEXT("AltFire") : TEXT("Fire");
		int32 KeyCode = INDEX_NONE;
		for (int32 i = 0; i < Binds.Num(); ++i)
		{
			TArray<FString> Commands;
			Binds[i].ParseIntoArray(Commands, TEXT(" | "));
			if (Commands.ContainsByPredicate([Action](const FString& C) { return C.Equals(Action, ESearchCase::IgnoreCase); }))
			{
				KeyCode = i;
				break;
			}
		}
		if (KeyCode == INDEX_NONE)
		{
			return; // Nothing is bound to this command: we cannot name a genuine key, so report none.
		}
		SendKey(KeyCode, bPressed);
	}

	bool TurnWheelImpl(bool bUp)
	{
		const int32 Key = bUp ? FUSGUI::IK_MouseWheelUp : FUSGUI::IK_MouseWheelDown;
		const bool bTaken = SendKey(Key, true);
		SendKey(Key, false);
		return bTaken;
	}

	/** True: an interaction has taken the event. */
	bool SendKey(int32 KeyCode, bool bPressed)
	{
		FUSFunction* F = bReady && bPCInitialised && PlayerObj && PlayerObj->Data && InteractionMaster ? USVM::FindFunction(InteractionMaster, TEXT("Process_KeyEvent")) : nullptr;
		if (!F || F->Parms.Num() < 3)
		{
			return false;
		}
		// Deliver the key event through the InteractionMaster exactly as retail UT2004's native input path does:
		// once for the global interaction list and once for the focused viewport's local list. A key-watching
		// mod interaction (e.g. AntiTCC's input monitor) registers itself as a GLOBAL interaction
		// (ViewportOwner == None) and ignores key events delivered to any viewport-owned instance, so
		// dispatching only to the local list never reaches it.
		auto Dispatch = [&](FUSObject* Owner, const TCHAR* ArrayName)
		{
			if (!Owner || !Owner->Data)
			{
				return false;
			}
			FUSProperty* Arr = Owner->FindProperty(ArrayName);
			if (!Arr || Arr->Type != EUSType::Array
				|| reinterpret_cast<FUSScriptArray*>(Owner->Data + Arr->Offset)->Num == 0)
			{
				return false;
			}
			FUSParms Parms(F);
			Arr->CopyComplete(Parms.ParmAddr(0), Owner->Data + Arr->Offset);
			*reinterpret_cast<int32*>(Parms.ParmAddr(1)) = KeyCode;           // EInputKey
			*reinterpret_cast<uint8*>(Parms.ParmAddr(2)) = bPressed ? 1 : 3;  // EInputAction: IST_Press / IST_Release
			if (F->Parms.Num() >= 4)
			{
				*reinterpret_cast<float*>(Parms.ParmAddr(3)) = 0.f;          // Delta
			}
			Parms.Call(InteractionMaster);
			return Parms.ReturnBool();
		};
		const bool bGlobal = Dispatch(InteractionMaster, TEXT("GlobalInteractions"));
		return Dispatch(PlayerObj, TEXT("LocalInteractions")) || bGlobal;
	}

	void RebuildPRIArray()
	{
		if (!bPRIsDirty || !GRI)
		{
			return;
		}
		bPRIsDirty = false;
		FUSProperty* Arr = GRI->FindProperty(TEXT("PRIArray"));
		if (!Arr || Arr->Type != EUSType::Array || !Arr->Inner)
		{
			return;
		}
		TArray<TPair<int32, FUSObject*>> PRIs;
		for (const TPair<int32, FUSObject*>& KV : Mirrors)
		{
			if (KV.Value && !KV.Value->IsPendingKill() && ChainHas(KV.Value->Class, TEXT("PlayerReplicationInfo")))
			{
				PRIs.Add(KV);
			}
		}
		PRIs.Sort([](const TPair<int32, FUSObject*>& A, const TPair<int32, FUSObject*>& B) { return A.Key < B.Key; });
		FUSScriptArray* A = reinterpret_cast<FUSScriptArray*>(GRI->Data + Arr->Offset);
		const int32 ES = Arr->Inner->ElementSize;
		if (PRIs.Num() > A->Max)
		{
			A->Data = static_cast<uint8*>(FMemory::Realloc(A->Data, int64(PRIs.Num()) * ES, 16));
			A->Max = PRIs.Num();
		}
		A->Num = PRIs.Num();
		for (int32 i = 0; i < PRIs.Num(); ++i)
		{
			*reinterpret_cast<FUSObject**>(A->Data + int64(i) * ES) = PRIs[i].Value;
		}
	}

	// ---- the HUD -----------------------------------------------------------------------------------

	void RunSetHUD(const FUSFunction* Decl, const TArray<TPair<FName, FUE2NetValue>>& Params)
	{
		FUSObject* PC = GetPC();
		FUSFunction* F = PC ? USVM::FindFunction(PC, TEXT("ClientSetHUD")) : nullptr;
		if (!F || F->Parms.Num() < 2 || F->Parms[0]->Type != EUSType::Class || F->Parms[1]->Type != EUSType::Class)
		{
			return;
		}
		FUSParms Parms(F);
		// The net cache uses the declaration's parameter names. An override
		// may rename either parameter while keeping the same signature.
		UnpackArguments(PCChannel, Decl, F, Params, Parms);
		bHaveSetHUD = true;
		FUSClass* HudClass = static_cast<FUSClass*>(Parms.GetObject(0));
		FUSClass* ScoreClass = static_cast<FUSClass*>(Parms.GetObject(1));
		HudClassName = HudClass ? HudClass->GetPathName() : FString(TEXT("None"));
		ScoreboardClassName = ScoreClass ? ScoreClass->GetPathName() : FString(TEXT("None"));
		bModHud = HudClass && (Mode == 2 || !IsStockPackage(HudClass->GetPackageName().ToString()));
		bModScoreboard = ScoreClass && (Mode == 2 || !IsStockPackage(ScoreClass->GetPackageName().ToString()));
		bHudFailed = bScoreboardFailed = false;
		HudEmptyFrames = ScoreEmptyFrames = HudErrors = ScoreErrors = 0;
		// Even when the native renderer draws both, scripts still need the
		// server-selected HUD and scoreboard on the local controller.
		const double T0 = FPlatformTime::Seconds();
		const uint64 Aborts = USVM::GStatAborts;
		Parms.Call(PC);
		FUSObject* Hud = GetObj(PC, TEXT("myHUD"));
		FUSObject* Score = Hud ? GetObj(Hud, TEXT("ScoreBoard")) : nullptr;
		UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: ClientSetHUD(%s, %s) ran (%.1f ms%s): HUD %s, scoreboard %s, script drawing: %s"), *HudClassName,
			*ScoreboardClassName, (FPlatformTime::Seconds() - T0) * 1000.0, USVM::GStatAborts != Aborts ? TEXT(", script error") : TEXT(""),
			Hud ? *Hud->Class->GetPathName() : TEXT("none"), Score ? *Score->Class->GetPathName() : TEXT("none"),
			bModHud && bModScoreboard ? TEXT("HUD and scoreboard") : (bModHud ? TEXT("HUD") : (bModScoreboard ? TEXT("scoreboard") : TEXT("none"))));
	}

	FUSObject* GetHud() const
	{
		FUSObject* Hud = GetObj(GetPC(), TEXT("myHUD"));
		return Hud && !Hud->IsPendingKill() && Hud->Data ? Hud : nullptr;
	}

	void Tick(float RealSeconds)
	{
		if (!bReady)
		{
			return;
		}
		const double T0 = FPlatformTime::Seconds();
		// a level's actors live in its game time (Level.TimeDilation), menus and interactions don't
		const AWorldSettings* Settings = World.IsValid() ? World->GetWorldSettings() : nullptr;
		const float DeltaSeconds = RealSeconds * (Settings ? Settings->TimeDilation : 1.1f);
		CheckPlayerController();
		RebuildPRIArray();
		TimeSeconds += DeltaSeconds;
		USProps().TimeSeconds.Set<float>(Level, TimeSeconds);
		if (Script->Travel.Entry)
		{
			USProps().TimeSeconds.Set<float>(Script->Travel.Entry, TimeSeconds);
		}
		{
			// LevelInfo's clock (UE2 sets it from the system time every tick; scoreboards show the date)
			const FDateTime Now = FDateTime::Now();
			const TPair<const TCHAR*, int32> Clock[] = { { TEXT("Year"), Now.GetYear() }, { TEXT("Month"), Now.GetMonth() }, { TEXT("Day"), Now.GetDay() },
				{ TEXT("DayOfWeek"), int32(Now.GetDayOfWeek() == EDayOfWeek::Sunday ? 0 : int32(Now.GetDayOfWeek()) + 1) }, { TEXT("Hour"), Now.GetHour() },
				{ TEXT("Minute"), Now.GetMinute() }, { TEXT("Second"), Now.GetSecond() }, { TEXT("Millisecond"), Now.GetMillisecond() } };
			for (const TPair<const TCHAR*, int32>& KV : Clock)
			{
				if (FUSProperty* P = Level->FindProperty(FName(KV.Key)); P && P->Type == EUSType::Int)
				{
					*reinterpret_cast<int32*>(Level->Data + P->Offset) = KV.Value;
				}
			}
		}
		Script->TimeSeconds = TimeSeconds;
		Backend.Time = TimeSeconds;
		FUSEngineProps& P = USProps();
		if (const APlayerController* Native = World.IsValid() ? World->GetFirstPlayerController() : nullptr; Native && Native->PlayerCameraManager)
		{
			P.SetFogAt(Level, Native->PlayerCameraManager->GetCameraLocation());
		}
		DropFlown();
		SyncClientLocations();
		TickController(DeltaSeconds, P);
		TArray<FUSObject*> Actors = Script->LocalActors;
		const int32 NumLocal = Actors.Num();
		for (FUSObject* T : Script->TimerOnly)
		{
			// a mod's GRI running its client code has its timer ticked with it (TickMirroredClients)
			if (!ClientRuns.Contains(T))
			{
				Actors.Add(T);
			}
		}
		for (int32 Ai = 0; Ai < Actors.Num(); ++Ai)
		{
			FUSObject* A = Actors[Ai];
			if (A->IsPendingKill())
			{
				continue;
			}
			if (Ai < NumLocal && ClientRuns.Contains(A))
			{
				// spawned by a mod's client code: within its budget
				RunGuarded(A, [&]() { TickActor(A, DeltaSeconds, P); });
				continue;
			}
			USActors::TickTimer(A, DeltaSeconds);
			if (A->IsPendingKill() || Ai >= NumLocal)
			{
				continue;
			}
			if (A->Class->bHasTick)
			{
				if (FUSFunction* F = USVM::FindFunction(A, TEXT("Tick")))
				{
					FUSParms Parms(F);
					Parms.Float(DeltaSeconds);
					Parms.Call(A);
				}
			}
			USVM::ProcessState(A, DeltaSeconds);
		}
		TickMirroredClients(DeltaSeconds);
		DropDoubledInteractions();
		TickTrigger(DeltaSeconds);
		TickHeldScriptWeapon(DeltaSeconds);
		FillModInfoRefs(GetPC());
		SyncPawnWeapon(GetObj(GetPC(), TEXT("Pawn")));
		if (Gui)
		{
			Gui->Tick(RealSeconds);
		}
		if (FPlatformTime::Seconds() >= NextSummary)
		{
			NextSummary = FPlatformTime::Seconds() + 30.0;
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD summary: %s"), *Describe());
		}
		// as UE2's InteractionMaster: the global interactions (the console: its delayed commands) tick first
		ProcessInteractions(TEXT("Process_Tick"), nullptr, RealSeconds, true);
		ProcessInteractions(TEXT("Process_Tick"), nullptr, RealSeconds);
		SyncShake();
		SyncClientVisuals();
		SyncGunHums();
		ForgetDestroyed();
		Script->CleanupDestroyed();
		TickSeconds += FPlatformTime::Seconds() - T0;
	}

	/** The pawn we look at (followed player or our own), as the HUD's PlayerOwner.ViewTarget. */
	void UpdateViewTarget(FUSObject* PC, APlayerController* UPC)
	{
		const FUE2NetPlay* Play = FUE2NetPlay::Get();
		FUSObject* Target = Play ? MirrorOfChannel(Play->GetVehicleChannel()) : nullptr;
		FUE2NetWorld* NW = FUE2NetWorld::Get();
		if (UPC && NW && !Target)
		{
			if (const int32 Ch = NW->FindChannelOf(UPC->GetViewTarget()))
			{
				FUSObject* const* Hit = Mirrors.Find(Ch);
				Target = Hit ? *Hit : nullptr;
			}
		}
		if (!Target)
		{
			FUSObject* Pawn = GetObj(PC, TEXT("Pawn"));
			Target = Pawn && !Pawn->IsPendingKill() ? Pawn : PC;
		}
		SetObj(PC, TEXT("ViewTarget"), Target);
		SyncPawnWeapon(GetObj(PC, TEXT("Pawn")));
	}

	/**
	 * Pawn.Weapon is not replicated: UE2's client sets it when the weapon comes up (Pawn.ChangedWeapon), which our play layer does
	 * (FUE2NetPlay). A vehicle has none, or its own (the turrets of Assault: ClientWeaponSet).
	 */
	void SyncPawnWeapon(FUSObject* Pawn)
	{
		const FUE2NetPlay* Play = FUE2NetPlay::Get();
		if (!Play || !Pawn || Pawn->IsPendingKill() || ChainHas(Pawn->Class, TEXT("Vehicle")))
		{
			return;
		}
		NoteChoice(Pawn);
		if (Choice.Channel || IsScriptPuttingDownImpl(SyncedPawn))
		{
			return; // (our play layer takes that over first; the code of the one in the hands goes on by itself)
		}
		const int32 Held = Play->GetWeaponInHands(), Coming = Play->GetCurrentWeaponChannel();
		SetObj(Pawn, TEXT("Weapon"), MirrorOfChannel(Held));
		SetObj(Pawn, TEXT("PendingWeapon"), Coming != Held ? MirrorOfChannel(Coming) : nullptr);
		SyncedWeapon = ChannelOfObj(Pawn, TEXT("Weapon"));
		SyncedPending = ChannelOfObj(Pawn, TEXT("PendingWeapon"));
	}

	void PrepareCanvas(UCanvas* Canvas)
	{
		FUSObject* C = CanvasObj;
		const float W = float(Canvas->SizeX), H = float(Canvas->SizeY);
		auto SetF = [C](const TCHAR* N, float V) { if (FUSProperty* P = C->FindProperty(FName(N))) { *reinterpret_cast<float*>(C->Data + P->Offset) = V; } };
		auto SetI = [C](const TCHAR* N, int32 V) { if (FUSProperty* P = C->FindProperty(FName(N))) { *reinterpret_cast<int32*>(C->Data + P->Offset) = V; } };
		USActors::CallEvent(C, TEXT("Reset"));
		SetI(TEXT("SizeX"), int32(W));
		SetI(TEXT("SizeY"), int32(H));
		SetF(TEXT("ClipX"), W);
		SetF(TEXT("ClipY"), H);
		SetF(TEXT("OrgX"), 0.f);
		SetF(TEXT("OrgY"), 0.f);
		SetF(TEXT("CurX"), 0.f);
		SetF(TEXT("CurY"), 0.f);
		SetF(TEXT("FontScaleX"), 1.f);
		SetF(TEXT("FontScaleY"), 1.f);
		if (FUSProperty* P = C->FindProperty(TEXT("ColorModulate")))
		{
			FUSPlane& M = *reinterpret_cast<FUSPlane*>(C->Data + P->Offset);
			M.X = M.Y = M.Z = M.W = 1.f;
		}
		if (FUSProperty* P = C->FindProperty(TEXT("Style")))
		{
			C->Data[P->Offset] = STY_Normal;
		}
		if (FUSProperty* P = C->FindProperty(TEXT("DrawColor")))
		{
			*reinterpret_cast<FUSColor*>(C->Data + P->Offset) = FUSColor{ 255, 255, 255, 255 };
		}
		if (!GetObj(C, TEXT("Font")))
		{
			SetObj(C, TEXT("Font"), GetObj(C, TEXT("SmallFont")));
		}
	}

	/**
	 * UE2's renderer, for each pawn on screen with bScriptPostRender: Pawn.PostRender2D(Canvas, ScreenLocX, ScreenLocY)
	 * in place of the native team beacon (Pawn's: the HUD's DrawCustomBeacon). A Freeze Tag pawn sets bScriptPostRender in
	 * its client Tick once its replicated bFrozen is set (Freon_Pawn: the snowflake beacon with the thaw bar), which
	 * the mirror does not run: that line is done here.
	 */
	void PawnPostRender2D()
	{
		FUE2NetWorld* NW = FUE2NetWorld::Get();
		if (!NW || !RTPawn())
		{
			return;
		}
		// a copy: PostRender2D is script, which may destroy actors (Forget changes Mirrors)
		const TArray<TPair<int32, FUSObject*>> Pawns = Mirrors.Array();
		for (const TPair<int32, FUSObject*>& KV : Pawns)
		{
			FUSObject* O = KV.Value;
			if (!O || O == Level || O->IsPendingKill() || !O->Data || !O->Class || !O->Class->IsChildOf(RTPawn()))
			{
				continue;
			}
			FUSProperty* Post = O->FindProperty(FName(TEXT("bScriptPostRender")));
			if (!Post || Post->Type != EUSType::Bool)
			{
				continue;
			}
			uint32& bPost = *reinterpret_cast<uint32*>(O->Data + Post->Offset);
			if (FUSProperty* Frozen = O->FindProperty(FName(TEXT("bFrozen"))); Frozen && Frozen->Type == EUSType::Bool)
			{
				bPost = *reinterpret_cast<const uint32*>(O->Data + Frozen->Offset) != 0 ? 1u : bPost;
			}
			AActor* Native = bPost ? NW->GetNativeActor(KV.Key) : nullptr;
			if (!Native || Native->IsHidden())
			{
				continue;
			}
			const FUSVector Loc = USUnits::ToUE2(Native->GetActorLocation());
			USProps().Location.Set<FUSVector>(O, Loc);
			const FUSVector Screen = Backend.WorldToScreen(Loc);
			if (Screen.Z <= 0.f)
			{
				continue;
			}
			if (FUSFunction* F = USVM::FindFunction(O, TEXT("PostRender2D")))
			{
				FUSParms Parms(F);
				Parms.Object(CanvasObj);
				Parms.Float(Screen.X);
				Parms.Float(Screen.Y);
				Parms.Call(O);
			}
		}
	}

	FDrawResult Draw(AHUD* Hud, UCanvas* Canvas, bool bShowScores)
	{
		FDrawResult R;
		const bool bWantHud = bModHud && !bHudFailed;
		const bool bWantScores = bShowScores && bModScoreboard && !bScoreboardFailed;
		FUSObject* PC = GetPC();
		FUSObject* ScriptHud = GetHud();
		if (!bReady || !Canvas || !PC || !ScriptHud || (!bWantHud && !bWantScores))
		{
			return R;
		}
		APlayerController* UPC = Hud ? Hud->PlayerOwner.Get() : nullptr;
		RebuildPRIArray();
		UpdateViewTarget(PC, UPC);
		PrepareCanvas(Canvas);
		Backend.Canvas = Canvas;
		Backend.PC = UPC;
		USCanvas::SetBackend(&Backend);
		USCanvas::ResetDrawCount();
		const uint64 Aborts = USVM::GStatAborts;
		const uint64 Tokens = USVM::GStatTokens;
		const double T0 = FPlatformTime::Seconds();
		if (bWantHud)
		{
			// HUD.PostRender: the scoreboard (bShowScoreBoard) or the HUD, the HUD's overlays and the controller's overlays
			if (FUSProperty* P = ScriptHud->FindProperty(TEXT("bShowScoreBoard")))
			{
				*reinterpret_cast<uint32*>(ScriptHud->Data + P->Offset) = bWantScores ? 1u : 0u;
			}
			PawnPostRender2D();
			if (FUSFunction* F = USVM::FindFunction(ScriptHud, TEXT("PostRender")))
			{
				FUSParms Parms(F);
				Parms.Object(CanvasObj);
				Parms.Call(ScriptHud);
			}
			// the viewport's interactions draw after the HUD (UTComp's team overlay)
			ProcessInteractions(TEXT("Process_PostRender"), CanvasObj, 0.f);
			const int32 Draws = USCanvas::GetDrawCount();
			const bool bError = USVM::GStatAborts != Aborts;
			HudErrors += bError ? 1 : 0;
			HudEmptyFrames = Draws == 0 ? HudEmptyFrames + 1 : 0;
			++HudFrames;
			HudSeconds += FPlatformTime::Seconds() - T0;
			HudTokens += USVM::GStatTokens - Tokens;
			R.bHud = Draws > 0 && !bError;
			R.bMessages = R.bHud && MessagesFed > 0;
			R.bScoreboard = bWantScores && R.bHud;
			if (HudErrors >= 5 || HudEmptyFrames >= 120 || USVM::GStatTokens - Tokens > 5000000)
			{
				bHudFailed = true;
				UE_LOG(LogUE2Net, Warning, TEXT("UE2NetScriptHUD: the server's HUD %s is left to our HUD (%d script errors, %d frames without drawing, %llu tokens)"),
					*HudClassName, HudErrors, HudEmptyFrames, USVM::GStatTokens - Tokens);
			}
		}
		else if (bWantScores)
		{
			// a stock HUD with a mod scoreboard: HUD.LinkActors, then ScoreBoard.DrawScoreboard as HUD.PostRender calls it
			FUSObject* Score = GetObj(ScriptHud, TEXT("ScoreBoard"));
			USActors::CallEvent(ScriptHud, TEXT("LinkActors"));
			if (FUSFunction* F = Score ? USVM::FindFunction(Score, TEXT("DrawScoreboard")) : nullptr)
			{
				FUSParms Parms(F);
				Parms.Object(CanvasObj);
				Parms.Call(Score);
			}
			const int32 Draws = USCanvas::GetDrawCount();
			const bool bError = USVM::GStatAborts != Aborts;
			ScoreErrors += bError ? 1 : 0;
			ScoreEmptyFrames = Draws == 0 ? ScoreEmptyFrames + 1 : 0;
			++ScoreFrames;
			ScoreSeconds += FPlatformTime::Seconds() - T0;
			R.bScoreboard = Draws > 0 && !bError;
			if (ScoreErrors >= 5 || ScoreEmptyFrames >= 60)
			{
				bScoreboardFailed = true;
				UE_LOG(LogUE2Net, Warning, TEXT("UE2NetScriptHUD: the server's scoreboard %s is left to our scoreboard (%d script errors, %d frames without drawing)"),
					*ScoreboardClassName, ScoreErrors, ScoreEmptyFrames);
			}
		}
		USCanvas::SetBackend(nullptr);
		Backend.Canvas = nullptr;
		ForgetDestroyed();
		Script->CleanupDestroyed();
		const double Now = FPlatformTime::Seconds();
		if (bLogFrames && Now >= NextLog)
		{
			NextLog = Now + 5.0;
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: %s"), *Describe());
			FUSObject* Pawn = GetObj(PC, TEXT("Pawn"));
			FUSObject* VT = GetObj(PC, TEXT("ViewTarget"));
			FUSObject* Wep = GetObj(Pawn, TEXT("Weapon"));
			FUSObject* Inv = GetObj(Pawn, TEXT("Inventory"));
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: view %s, pawn %s (weapon %s, inventory %s), HUD PawnOwner %s"), VT ? *VT->GetName() : TEXT("None"),
				Pawn ? *Pawn->GetName() : TEXT("None"), Wep ? *Wep->GetName() : TEXT("None"), Inv ? *Inv->GetName() : TEXT("None"),
				GetObj(ScriptHud, TEXT("PawnOwner")) ? *GetObj(ScriptHud, TEXT("PawnOwner"))->GetName() : TEXT("None"));
		}
		return R;
	}

	// ---- mods' menus ---------------------------------------------------------------------------------

	/** The viewport's GUIController (UT2004.ini: GUI2K4.UT2K4GUIController), its styles and fonts. */
	void EnsureGui()
	{
		if (Gui || !bMenus || !PlayerObj || !Script)
		{
			return;
		}
		const double T0 = FPlatformTime::Seconds();
		Gui = MakeUnique<FUSGUI>(Script.Get());
		FString Error;
		if (!Gui->Init(PlayerObj, InteractionMaster, Error))
		{
			UE_LOG(LogUE2Net, Warning, TEXT("UE2NetScriptHUD: mods' menus are off (%s)"), *Error);
			Gui.Reset();
			bMenus = false;
			return;
		}
		SetObj(InteractionMaster, TEXT("BaseMenu"), Gui->GetController());
		// GUIController.PlayInterfaceSound: the controller's click / edit / hover sounds, heard by us alone
		Gui->PlaySound = [this](FUSObject* Sound)
		{
			const FString Path = Sound ? Sound->GetPathName() : FString();
			int32& N = InterfaceSounds.FindOrAdd(Path);
			UE_CLOG(N++ == 0, LogUE2Net, Log, TEXT("UE2NetScriptHUD: menu sound %s"), *Path);
			USoundBase* S = Path.IsEmpty() ? nullptr : ArenaRuntimeContent::LoadSoundByObjectPath(Path);
			if (S && World.IsValid())
			{
				UGameplayStatics::PlaySound2D(World.Get(), S);
			}
		};
		UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: mods' menus ready (%.1f ms)"), (FPlatformTime::Seconds() - T0) * 1000.0);
	}
	/** Menu sounds played (by sound path). */
	TMap<FString, int32> InterfaceSounds;

	/** xVoting's pages stay ours (Net/UE2NetMapVote: the mid-game menu's Map Voting tab). */
	static bool IsNativeMenu(const FString& MenuClass)
	{
		return MenuClass.StartsWith(TEXT("xVoting."), ESearchCase::IgnoreCase);
	}

	/**
	 * PlayerController.ClientOpenMenu / ClientReplaceMenu / ClientCloseMenu from the server: run on our controller's mirror,
	 * which opens the page through Player.GUIController as UE2's client does.
	 */
	bool RunMenuFunction(const FUE2NetActor& A, FUSFunction* Function, const TArray<TPair<FName, FUE2NetValue>>& Params)
	{
		const FName N = Function ? Function->Name : NAME_None;
		if (N != TEXT("ClientOpenMenu") && N != TEXT("ClientReplaceMenu") && N != TEXT("ClientCloseMenu"))
		{
			return false;
		}
		CheckPlayerController();
		FUSObject* PC = GetPC();
		if (!PC || A.Channel != PCChannel || !Gui)
		{
			return false;
		}
		FUSFunction* F = USVM::FindFunction(PC, N);
		if (!F)
		{
			return false;
		}
		FUSParms Args(F);
		FString Menu;
		UnpackArguments(A.Channel, Function, F, Params, Args, &Menu);
		const bool bRun = !IsNativeMenu(Menu);
		if (bRun)
		{
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: the server's %s %s"), *N.ToString(), *Menu);
			TGuardValue<FUSObject*> GA(DeliveringActor, PC);
			TGuardValue<FUSFunction*> GF(DeliveringFunction, F);
			Args.Call(PC);
		}
		return bRun;
	}

	/** Script's ConsoleCommand: what a mod's code (or a menu) asks of the console. True when handled. */
	bool ScriptConsoleCommand(FUSObject* Self, const FString& InCmd, FString& Out)
	{
		FString Verb, Rest;
		const FString Cmd = InCmd.TrimStartAndEnd();
		if (Cmd.Equals(TEXT("disconnect"), ESearchCase::IgnoreCase))
		{
			Connection.RequestScriptDisconnect();
			return true;
		}
		if (!Cmd.Split(TEXT(" "), &Verb, &Rest))
		{
			Verb = Cmd;
		}
		Rest.TrimStartAndEndInline();
		// UE2's bare viewport FIXEDFPS command returns to real elapsed time.
		// A remote script may release a fixed simulation step for this match,
		// never impose a new clock rate or change the player's rendering cap.
		if (Verb.Equals(TEXT("fixedfps"), ESearchCase::IgnoreCase) && (Rest.IsEmpty() || Rest == TEXT("0")))
		{
			if (FApp::UseFixedTimeStep())
			{
				if (GIsEditor) return false;
				bResumeFixedStep = true;
				FApp::SetUseFixedTimeStep(false);
			}
			return true;
		}
		auto FindClassNamed = [](const FString& Name) -> FUSClass*
		{
			FUSRuntime& RT = FUSRuntime::Get();
			FUSClass* C = Name.Contains(TEXT(".")) ? RT.FindClass(Name) : RT.FindLoadedClass(FName(*Name));
			return C && C->EnsureLoaded() && C->Defaults.Num() >= C->PropertiesSize ? C : nullptr;
		};
		if (Verb.Equals(TEXT("set"), ESearchCase::IgnoreCase) || Verb.Equals(TEXT("setnopersist"), ESearchCase::IgnoreCase))
		{
			FString Target, Tail, PropName, Value;
			Rest.Split(TEXT(" "), &Target, &Tail);
			Tail.TrimStartAndEndInline();
			if (!Tail.Split(TEXT(" "), &PropName, &Value))
			{
				PropName = Tail;
			}
			Value.TrimStartAndEndInline();
			if (Target.Equals(TEXT("input"), ESearchCase::IgnoreCase))
			{
				// a key bind (UE2's User.ini [Engine.Input]): kept in our per-user ini, run while playing on a UT2004 server
				if (!PropName.IsEmpty())
				{
					SetModBind(PropName, Value);
					UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD: the server's mod binds %s to \"%s\""), *PropName, *Value);
				}
				return true;
			}
			if (FUSClass* C = FindClassNamed(Target))
			{
				if (FUSProperty* P = C->FindPropertyByName(FName(*PropName)); P && P->Type != EUSType::Array)
				{
					const TCHAR* In = *Value;
					P->ImportText(In, C->Defaults.GetData() + P->Offset);
				}
			}
			return true;
		}
		if (Verb.Equals(TEXT("isfullscreen"), ESearchCase::IgnoreCase))
		{
			const UWorld* GameWorld = World.Get();
			const UGameViewportClient* Viewport = GameWorld ? GameWorld->GetGameViewport() : nullptr;
			Out = Viewport && Viewport->IsFullScreenViewport() ? TEXT("true") : TEXT("false");
			return true;
		}
		if (Verb.Equals(TEXT("shot"), ESearchCase::IgnoreCase))
		{
			FScreenshotRequest::RequestScreenshot(FString(), true, true);
			return true;
		}
#if !UE_BUILD_SHIPPING
		if (Verb.StartsWith(TEXT("arena.")) && GEngine && World.IsValid() && FCString::Stristr(FCommandLine::Get(), TEXT("-UE2NetPlayScript=")))
		{
			return GEngine->Exec(World.Get(), *(Verb + TEXT(" ") + Rest)); // (a test run: its server's test actor gives us orders)
		}
#endif
		if (Verb.Equals(TEXT("getcurrentres"), ESearchCase::IgnoreCase))
		{
			Out = Gui ? FString::Printf(TEXT("%dx%d"), int32(Gui->ResX), int32(Gui->ResY)) : FString(TEXT("1024x768"));
			return true;
		}
		if (Verb.Equals(TEXT("mutate"), ESearchCase::IgnoreCase))
		{
			if (FUE2NetPlay* P = FUE2NetPlay::Get())
			{
				P->Mutate(Rest);
			}
			return true;
		}
		if (Verb.Equals(TEXT("say"), ESearchCase::IgnoreCase) || Verb.Equals(TEXT("teamsay"), ESearchCase::IgnoreCase))
		{
			if (FUE2NetPlay* P = FUE2NetPlay::Get(); P && !Rest.IsEmpty())
			{
				P->Say(Rest, Verb.Equals(TEXT("teamsay"), ESearchCase::IgnoreCase));
			}
			return true;
		}
		if (Verb.Equals(TEXT("toggleime"), ESearchCase::IgnoreCase) || Verb.Equals(TEXT("setmouse"), ESearchCase::IgnoreCase))
		{
			return true;
		}
		// an exec function of the mod's own code (a menu button that runs "Ready", "mymenu" ...)
		static int32 Depth = 0;
		if (!Self || Depth > 2)
		{
			return false;
		}
		TGuardValue<int32> Guard(Depth, Depth + 1);
		return ConsoleExecImpl(Cmd);
	}

	bool IsMenuOpenImpl() const
	{
		return Gui && Gui->IsOpen();
	}

	bool DrawMenusImpl(AHUD* Hud, UCanvas* Canvas)
	{
		if (!Gui || !Gui->IsOpen() || !Canvas)
		{
			return false;
		}
		PrepareCanvas(Canvas);
		Backend.Canvas = Canvas;
		Backend.PC = Hud ? Hud->PlayerOwner.Get() : nullptr;
		USCanvas::SetBackend(&Backend);
		Gui->Draw(CanvasObj, float(Canvas->SizeX), float(Canvas->SizeY));
		USCanvas::SetBackend(nullptr);
		Backend.Canvas = nullptr;
		ForgetDestroyed();
		Script->CleanupDestroyed();
		return true;
	}

	EArenaOptics DrawWeaponOverlayImpl(AHUD* Hud, UCanvas* Canvas)
	{
		const FUE2NetPlay* Play = FUE2NetPlay::Get();
		FUSObject* W = MirrorOfChannel(Play ? Play->GetCurrentWeaponChannel() : 0);
		FUSFunction* F = W && W->Data ? USVM::FindFunction(W, TEXT("RenderOverlays")) : nullptr;
		if (!Canvas || !F || bWeaponOverlayFailed)
		{
			return EArenaOptics::Own;
		}
		const FUSClass* From = F->GetOwnerClass();
		if (From && IsStockPackage(From->GetPackageName().ToString()))
		{
			// one of UT2004's own: ours shows it, or it shows the gun alone
			return From->Name == TEXT("Weapon") ? EArenaOptics::None : EArenaOptics::Own;
		}
		PrepareCanvas(Canvas);
		Backend.Canvas = Canvas;
		Backend.PC = Hud ? Hud->PlayerOwner.Get() : nullptr;
		USCanvas::SetBackend(&Backend);
		USCanvas::ResetDrawCount();
		const uint64 Aborts = USVM::GStatAborts;
		{
			FUSParms Parms(F);
			Parms.Object(CanvasObj);
			Parms.Call(W);
		}
		const bool bGun = USCanvas::HasDrawnActor(W);
		const bool bError = USVM::GStatAborts != Aborts;
		USCanvas::SetBackend(nullptr);
		Backend.Canvas = nullptr;
		ForgetDestroyed();
		Script->CleanupDestroyed();
		if (bError && ++WeaponOverlayErrors >= 10)
		{
			bWeaponOverlayFailed = true;
			UE_LOG(LogUE2Net, Warning, TEXT("UE2NetScriptHUD: the mod weapon's optics are left out (%d script errors)"), WeaponOverlayErrors);
		}
		return bGun ? EArenaOptics::ScriptWithGun : EArenaOptics::Script;
	}

	// ---- the seat our player sits in: its own code places the camera, limits where he looks and draws over the view ----

	/** The one whose code knows that he sits in it; and one that the server has had told so itself (a mod's, which runs its calls). */
	FUSObject* SeatObj = nullptr;
	const FUSObject* SeatEntered = nullptr;
	/** After ten we do without that code. (They do not count for our player's controller.) */
	int32 SeatErrors = 0;
	static constexpr int32 MaxSeatErrors = 10;

	/**
	 * Runs some of it, with everything as it expects that: whose seat it is, that he looks from there, where it and its vehicle are, and
	 * where he looks. View comes back as the code leaves it. False: there is no such code.
	 */
	bool RunSeat(int32 Channel, FRotator& View, TFunctionRef<void(FUSObject* Seat, FUSObject* PC)> Fn)
	{
		FUSObject* PC = GetPC();
		FUSObject* Seat = bClientCode && SeatErrors < MaxSeatErrors ? MirrorOfChannel(Channel) : nullptr;
		if (!Seat || !Seat->Data || !PC || !PC->Data || !bPCInitialised || bOpeningPC || !ChainHas(Seat->Class, TEXT("Vehicle")))
		{
			return false;
		}
		const FUSEngineProps& P = USProps();
		for (FUSObject* O : { GetObj(Seat, TEXT("VehicleBase")), Seat })
		{
			if (const USceneComponent* C = O ? NativePartOf(O) : nullptr)
			{
				PlaceAsShown(O, *C);
			}
		}
		const FUSRotator Look = USUnits::ToUE2(View);
		P.Rotation.Set<FUSRotator>(PC, Look);
		if (ChainHas(Seat->Class, TEXT("ONSWeaponPawn")))
		{
			P.Rotation.Set<FUSRotator>(Seat, Look); // (it is turned like the view, the vehicle does not turn it)
		}
		SetObj(Seat, TEXT("Controller"), PC);
		SetObj(PC, TEXT("Pawn"), Seat);
		SetObj(PC, TEXT("ViewTarget"), Seat);
		const uint64 Aborts = USVM::GStatAborts;
		{
			TGuardValue<bool> Scope(Script->bClientScope, true);
			Fn(Seat, PC);
		}
		if (USVM::GStatAborts != Aborts && ++SeatErrors == MaxSeatErrors)
		{
			UE_LOG(LogUE2Net, Warning, TEXT("UE2NetScriptHUD: %s does without its own view (%d script errors)"), *Seat->Class->GetPathName(), SeatErrors);
		}
		if (const FUSRotator Now = P.Rotation.Get<FUSRotator>(PC); !(Now == Look))
		{
			View = USUnits::FromUE2(Now).GetNormalized();
		}
		return true;
	}

	/** One that turns as fast and with the inertia its class has when he looks round, and he sees from it: the turrets of Assault. */
	static bool TurnsItself(const FUSObject* Seat) { return Seat && ChainHas(Seat->Class, TEXT("ASTurret")); }
	/** The view as such a seat has left it, and the frame it did so. */
	FRotator SeatTurned = FRotator::ZeroRotator;
	uint64 SeatTurnedIn = 0;

	/** PlayerInput and state PlayerTurreting's PlayerMove: how far his view has moved since then is how far he wants to turn it. */
	void TurnSeat(FUSObject* Seat, FUSObject* PC, const FRotator& View, bool bNew)
	{
		const UWorld* W = World.Get();
		const float Dt = W ? W->GetDeltaSeconds() : 0.f;
		if (!bNew && SeatTurnedIn != GFrameCounter && Dt > 0.f)
		{
			const APlayerController* Native = W->GetFirstPlayerController();
			const APawn* Pawn = Native ? Native->GetPawn() : nullptr;
			const FVector Move = Pawn ? Pawn->GetLastMovementInputVector() : FVector::ZeroVector;
			const FRotationMatrix Axes(FRotator(0.f, View.Yaw, 0.f));
			// (aTurn and aLookUp turn a view on foot by 32 times as many units a second)
			const FRotator By = (View - SeatTurned).GetNormalized();
			const float PerDegree = 65536.f / 360.f / (32.f * Dt), Turn = float(By.Yaw) * PerDegree, LookUp = float(By.Pitch) * PerDegree;
			const float Forward = float(Move | Axes.GetUnitAxis(EAxis::X)) * 6000.f, Strafe = float(Move | Axes.GetUnitAxis(EAxis::Y)) * 6000.f;
			CallWith(Seat, TEXT("RawInput"), [&](FUSParms& Args)
			{
				Args.Float(Dt).Float(0.f).Float(0.f).Float(0.f).Float(0.f).Float(0.f).Float(Forward).Float(Turn).Float(Strafe).Float(0.f).Float(LookUp);
			});
			CallWith(Seat, TEXT("UpdateRocketAcceleration"), [&](FUSParms& Args) { Args.Float(Dt).Float(Turn).Float(LookUp); });
		}
		SeatTurnedIn = GFrameCounter;
		USProps().Rotation.Set<FUSRotator>(PC, USProps().Rotation.Get<FUSRotator>(Seat));
	}

	/** HudBase.CanvasDrawActors: what he has in his hands there is drawn as on foot. Its own code says whether and where. */
	bool ShowHeld(FUSObject* Held, USceneComponent* Mount, FUE2NetScriptHUD::FSeatView& Out)
	{
		if (!Held || !Held->Data || Held->IsPendingKill() || !Mount || !Visuals || !CanvasObj || !ClientRuns.Contains(Held))
		{
			return false;
		}
		USCanvas::SetBackend(&Backend); // (there is no canvas now: nothing else of it gets into the picture)
		USCanvas::ResetDrawCount();
		RunGuarded(Held, [&]() { CallWith(Held, TEXT("RenderOverlays"), [this](FUSParms& Args) { Args.Object(CanvasObj); }); });
		const bool bDrawn = USCanvas::HasDrawnActor(Held);
		USCanvas::SetBackend(nullptr);
		if (!bDrawn)
		{
			return false;
		}
		const FTransform Eye(Out.Rotation, Out.Location);
		const FTransform At = FTransform(USUnits::FromUE2(USProps().Rotation.Get<FUSRotator>(Held)), USUnits::FromUE2(USProps().Location.Get<FUSVector>(Held))).GetRelativeTransform(Eye);
		Visuals->OnView = { Held, Mount, At.GetLocation(), At.Rotator() };
		Out.CabinFOV = FMath::Clamp(USValues::Read<float>(Held, TEXT("DisplayFOV"), 90.f), 1.f, 170.f);
		return true;
	}

	static bool AskBool(FUSObject* O, const TCHAR* Function, bool bDefault)
	{
		FUSFunction* F = USVM::FindFunction(O, FName(Function));
		if (!F)
		{
			return bDefault;
		}
		FUSParms P(F);
		P.Call(O);
		return P.ReturnBool();
	}

	bool GetSeatViewImpl(int32 Channel, FRotator& View, USceneComponent* Mount, FUE2NetScriptHUD::FSeatView& Out)
	{
		bool bPlaced = false;
		RunSeat(Channel, View, [&](FUSObject* Seat, FUSObject* PC)
		{
			const FUSEngineProps& P = USProps();
			uint32* Behind = PropPtr<uint32>(PC, TEXT("bBehindView"));
			const bool bNew = Seat != SeatObj;
			if (bNew)
			{
				// the server's ClientKDriverEnter, then PlayerController.ClientRestart with SetViewTarget (Vehicle.PossessedBy comes before Restart)
				LeaveSeatImpl();
				SeatObj = Seat;
				// The server's calls are here before the seat's Controller is (that is replicated after them). So ActivateOverlay does nothing, and
				// what one sees around the eye in a stationary turret is the gun's own cockpit, tilted like the gun, and not the HUDOverlay
				// (measured; the same when one gets in again).
				SetObj(Seat, TEXT("Controller"), nullptr);
				if (SeatEntered != Seat)
				{
					CallWith(Seat, TEXT("ClientKDriverEnter"), [PC](FUSParms& Args) { Args.Object(PC); });
				}
				if (Behind)
				{
					*Behind = AskBool(Seat, TEXT("PointOfView"), true);
					const bool bSeen = *Behind != 0;
					CallWith(PC, TEXT("BehindView"), [bSeen](FUSParms& Args) { Args.Bool(bSeen); }); // (tells the server)
				}
				CallWith(Seat, TEXT("POVChanged"), [PC](FUSParms& Args) { Args.Object(PC).Bool(false); });
				SetObj(Seat, TEXT("Controller"), PC);
			}
			// PlayerController.UpdateRotation; state PlayerTurreting, where the seat turns with the view
			if (TurnsItself(Seat))
			{
				TurnSeat(Seat, PC, View, bNew);
			}
			FUSRotator Look = P.Rotation.Get<FUSRotator>(PC);
			if (FUSFunction* Limit = TurnsItself(Seat) ? nullptr : USVM::FindFunction(Seat, TEXT("LimitPitch")))
			{
				FUSParms Args(Limit);
				Args.Int(Look.Pitch & 65535).Call(Seat);
				if ((Args.ReturnInt() & 65535) != (Look.Pitch & 65535))
				{
					Look.Pitch = Args.ReturnInt();
					P.Rotation.Set<FUSRotator>(PC, Look);
				}
			}
			if (ChainHas(Seat->Class, TEXT("ONSWeaponPawn")))
			{
				P.Rotation.Set<FUSRotator>(Seat, Look);
			}
			// (the view is shaken by ours: ArenaViewShake)
			if (FUSRotator* Shake = PropPtr<FUSRotator>(PC, TEXT("ShakeRot")))
			{
				*Shake = FUSRotator();
			}
			if (FUSVector* Shake = PropPtr<FUSVector>(PC, TEXT("ShakeOffset")))
			{
				*Shake = FUSVector();
			}
			FUSFunction* F = USVM::FindFunction(Seat, TEXT("SpecialCalcView"));
			if (!F)
			{
				return;
			}
			FUSParms Args(F);
			FUSVector* Location = reinterpret_cast<FUSVector*>(Args.ParmAddr(1));
			FUSRotator* Rotation = reinterpret_cast<FUSRotator*>(Args.ParmAddr(2));
			if (!Location || !Rotation)
			{
				return;
			}
			*Location = P.Location.Get<FUSVector>(Seat);
			*Rotation = Look;
			Args.Call(Seat);
			if (!Args.ReturnBool())
			{
				return;
			}
			bPlaced = true;
			if (FUSVector* Seen = PropPtr<FUSVector>(PC, TEXT("CalcViewLocation")))
			{
				*Seen = *Location; // (the engine puts down what PlayerCalcView says)
			}
			if (FUSRotator* Seen = PropPtr<FUSRotator>(PC, TEXT("CalcViewRotation")))
			{
				*Seen = *Rotation;
			}
			Out.Location = USUnits::FromUE2(*Location);
			Out.Rotation = USUnits::FromUE2(*Rotation).GetNormalized();
			Out.bBehind = !Behind || *Behind != 0;
			const auto Unseen = [](FUSObject* O) { return O && USValues::Read<uint32>(O, TEXT("bOwnerNoSee"), 0u) != 0; };
			Out.bHidesBody = !Out.bBehind && Unseen(Seat);
			Out.bHidesDriver = !Out.bBehind && Unseen(GetObj(Seat, TEXT("Driver")));
			// what DrawHUD puts around the eye: HUDOverlay, at HUDOverlayOffset from the camera
			FUSObject* Cabin = Out.bBehind ? nullptr : GetObj(Seat, TEXT("HUDOverlay"));
			if (Cabin && !Cabin->IsPendingKill() && Mount && Visuals)
			{
				Visuals->OnView = { Cabin, Mount, USValues::Read<FUSVector>(Seat, TEXT("HUDOverlayOffset"), FUSVector()).ToFVector() * ArenaUE2World::Scale };
				const float Zoomed = USValues::Read<float>(PC, TEXT("DesiredFOV"), 90.f) / FMath::Max(1.f, USValues::Read<float>(PC, TEXT("DefaultFOV"), 90.f));
				Out.CabinFOV = FMath::Clamp(USValues::Read<float>(Seat, TEXT("HUDOverlayFOV"), 90.f) * Zoomed, 1.f, 170.f);
			}
			else if (!ShowHeld(Out.bBehind ? nullptr : GetObj(Seat, TEXT("Weapon")), Mount, Out) && Visuals)
			{
				Visuals->OnView = {};
			}
			if (Visuals)
			{
				Visuals->SeenFrom = Out.bBehind ? nullptr : Seat;
			}
		});
		SeatTurned = View;
		return bPlaced;
	}

	bool GetPlaceOfImpl(const FUE2ObjectRef& Ref, FVector& Location, FRotator& Rotation, float& Radius)
	{
		FUSObject* O = ResolveRef(Ref, 0, FString());
		const float* Wide = O && O->Data && ChainHas(O->Class, TEXT("Actor")) ? PropPtr<float>(O->Class->GetDefaultObject(), TEXT("CollisionRadius")) : nullptr;
		if (!Wide)
		{
			return false;
		}
		Location = USUnits::FromUE2(USProps().Location.Get<FUSVector>(O));
		Rotation = USUnits::FromUE2(USProps().Rotation.Get<FUSRotator>(O));
		Radius = *Wide * float(ArenaUE2World::Scale);
		return true;
	}

	bool GetWatchedViewImpl(int32 Channel, const FRotator& View, FVector& Out)
	{
		FUSObject* PC = GetPC();
		FUSObject* Seen = bClientCode && SeatErrors < MaxSeatErrors ? MirrorOfChannel(Channel) : nullptr;
		if (!Seen || !Seen->Data || Seen->IsPendingKill() || !PC || !PC->Data || !bPCInitialised || bOpeningPC || !ChainHas(Seen->Class, TEXT("Vehicle")))
		{
			return false;
		}
		FUSFunction* F = USVM::FindFunction(Seen, TEXT("SpectatorSpecialCalcView"));
		if (!F)
		{
			return false;
		}
		for (FUSObject* O : { GetObj(Seen, TEXT("VehicleBase")), Seen })
		{
			if (const USceneComponent* C = O ? NativePartOf(O) : nullptr)
			{
				PlaceAsShown(O, *C);
			}
		}
		const FUSRotator Look = USUnits::ToUE2(View);
		USProps().Rotation.Set<FUSRotator>(PC, Look);
		SetObj(PC, TEXT("Pawn"), nullptr);
		SetObj(PC, TEXT("ViewTarget"), Seen);
		if (uint32* Behind = PropPtr<uint32>(PC, TEXT("bBehindView")))
		{
			*Behind = 1;
		}
		FUSParms Args(F);
		Args.Object(PC);
		FUSVector* Location = reinterpret_cast<FUSVector*>(Args.ParmAddr(2));
		FUSRotator* Rotation = reinterpret_cast<FUSRotator*>(Args.ParmAddr(3));
		if (!Location || !Rotation)
		{
			return false;
		}
		*Location = USProps().Location.Get<FUSVector>(Seen);
		*Rotation = Look;
		const uint64 Aborts = USVM::GStatAborts;
		{
			TGuardValue<bool> Scope(Script->bClientScope, true);
			Args.Call(Seen);
		}
		SeatErrors += USVM::GStatAborts != Aborts ? 1 : 0;
		Out = USUnits::FromUE2(*Location);
		return Args.ReturnBool();
	}

	void LeaveSeatImpl()
	{
		FUSObject* Seat = SeatObj;
		FUSObject* PC = GetPC();
		if (const int32 Weapon = WeaponOfSeat(Seat); Weapon && Weapon == HeldScriptWeapon)
		{
			HeldScriptWeapon = 0;
		}
		SeatObj = nullptr;
		if (Visuals)
		{
			Visuals->OnView = {};
			Visuals->SeenFrom = nullptr;
		}
		if (uint32* Behind = PC ? PropPtr<uint32>(PC, TEXT("bBehindView")) : nullptr)
		{
			*Behind = 0;
		}
		if (Seat && Seat->Data && !Seat->IsPendingKill() && PC && SeatErrors < MaxSeatErrors)
		{
			TGuardValue<bool> Scope(Script->bClientScope, true);
			CallWith(Seat, TEXT("ClientKDriverLeave"), [PC](FUSParms& Args) { Args.Object(PC); });
			if (!Seat->IsPendingKill() && GetObj(Seat, TEXT("Controller")) == PC)
			{
				SetObj(Seat, TEXT("Controller"), nullptr);
			}
		}
	}

	/** Something that he does there, or that is done to him. It can turn him: from inside, some look relative to the vehicle. */
	bool RunInSeat(int32 Channel, TFunctionRef<void(FUSObject* Seat, FUSObject* PC)> Fn)
	{
		APlayerController* Native = World.IsValid() ? World->GetFirstPlayerController() : nullptr;
		if (!Native || !SeatObj || MirrorOfChannel(Channel) != SeatObj)
		{
			return false;
		}
		FRotator View = Native->GetControlRotation();
		const FRotator Before = View;
		const bool bRan = RunSeat(Channel, View, Fn);
		if (!View.Equals(Before, 0.0))
		{
			Native->SetControlRotation(View);
		}
		return bRan;
	}

	bool PressSeatKeyImpl(int32 Channel, FUE2NetScriptHUD::ESeatKey Key, int32 Slot)
	{
		using ESeatKey = FUE2NetScriptHUD::ESeatKey;
		return RunInSeat(Channel, [&](FUSObject* Seat, FUSObject*)
		{
			CallWith(Seat, Key == ESeatKey::Slot ? TEXT("SwitchWeapon") : (Key == ESeatKey::Next ? TEXT("NextWeapon") : TEXT("PrevWeapon")), [&](FUSParms& Args)
			{
				if (Key == ESeatKey::Slot)
				{
					Args.Byte(uint8(Slot));
				}
			});
		});
	}

	bool GetSeatStatusImpl(int32 Channel, FUE2NetScriptHUD::FSeatStatus& Out) const
	{
		FUSObject* Seat = MirrorOfChannel(Channel);
		if (!Seat || !ChainHas(Seat->Class, TEXT("Vehicle")))
		{
			return false;
		}
		FUSObject* Vehicle = USValues::Read<uint32>(Seat, TEXT("bHasOwnHealth"), 0u) ? nullptr : GetObj(Seat, TEXT("VehicleBase"));
		Vehicle = Vehicle && !Vehicle->IsPendingKill() ? Vehicle : Seat;
		Out.Health = USValues::Read<int32>(Vehicle, TEXT("Health"), 0);
		Out.HealthMax = USValues::Read<float>(Vehicle, TEXT("HealthMax"), 0.f);
		Out.Name = USValues::Read<FString>(Seat, TEXT("VehicleNameString"), FString());
		// (ONSWeapon.PostBeginPlay tells the one it is on)
		const FUSObject* Gun = GunOfSeat(Channel);
		const bool bShows = USValues::Read<uint32>(Seat, TEXT("bShowChargingBar"), 0u) != 0 || (Gun && USValues::Read<uint32>(Gun, TEXT("bShowChargingBar"), 0u) != 0);
		FUSFunction* F = bClientCode && bShows ? USVM::FindFunction(Seat, TEXT("ChargeBar")) : nullptr;
		if (F)
		{
			FUSParms Args(F);
			Args.Call(Seat);
			Out.Charge = FMath::Clamp(Args.ReturnFloat(), 0.f, 1.f);
		}
		return true;
	}

	/** One of the seat's functions that draw over the picture, if the seat says that it has it. */
	bool DrawSeatImpl(int32 Channel, AHUD* Hud, UCanvas* Canvas, const TCHAR* Says, const TCHAR* Function)
	{
		APlayerController* Native = Hud ? Hud->PlayerOwner.Get() : nullptr;
		if (!Canvas || !CanvasObj || !Native || !SeatObj || MirrorOfChannel(Channel) != SeatObj || !USValues::Read<uint32>(SeatObj, Says, 0u))
		{
			return false;
		}
		SyncClientLocations(); // (whether its gun points there now)
		PrepareCanvas(Canvas);
		Backend.Canvas = Canvas;
		Backend.PC = Native;
		USCanvas::SetBackend(&Backend);
		FRotator View = Native->GetControlRotation();
		RunSeat(Channel, View, [this, Function](FUSObject* Seat, FUSObject*)
		{
			CallWith(Seat, Function, [this](FUSParms& Args) { Args.Object(CanvasObj); });
		});
		USCanvas::SetBackend(nullptr);
		Backend.Canvas = nullptr;
		ForgetDestroyed();
		Script->CleanupDestroyed();
		return true;
	}

	/** The functions AltFire that zoom. */
	mutable TMap<const FUSFunction*, bool> ZoomingSeats;

	bool HasZoomImpl(int32 VehicleChannel) const
	{
		FUSObject* Vehicle = MirrorOfChannel(VehicleChannel);
		FUSFunction* F = Vehicle && bClientCode ? USVM::FindFunction(Vehicle, TEXT("AltFire")) : nullptr;
		if (!F)
		{
			return false;
		}
		if (const bool* Known = ZoomingSeats.Find(F))
		{
			return *Known;
		}
		bool bZooms = false;
		USVM::ForEachCall(F, Vehicle->Class, [&bZooms](const USVM::FCallSite& Site)
		{
			const FName Name = Site.Function ? Site.Function->Name : Site.Name;
			bZooms |= Name == TEXT("ToggleZoom") || Name == TEXT("ToggleZoomWithMax");
		}, [](FUSObject*) {});
		return ZoomingSeats.Add(F, bZooms);
	}

	/** The controller that knows our player's zoom. */
	const FUSObject* ZoomsFor = nullptr;

	bool RunZoomImpl(FUE2NetScriptHUD::EZoom What, float Value, FArenaZoom& Zoom)
	{
		using EZoom = FUE2NetScriptHUD::EZoom;
		FUSObject* PC = GetPC();
		const FUE2NetPlay* Play = FUE2NetPlay::Get();
		if (!bClientCode || !PC || !PC->Data || !bPCInitialised || bOpeningPC || !Play || ControllerCalls.bOff)
		{
			return false;
		}
		const TPair<const TCHAR*, float&> Values[] = { { TEXT("DefaultFOV"), Zoom.DefaultFOV }, { TEXT("DesiredFOV"), Zoom.DesiredFOV }, { TEXT("FOVAngle"), Zoom.FOVAngle },
			{ TEXT("ZoomLevel"), Zoom.Level }, { TEXT("DesiredZoomLevel"), Zoom.MostLevel } };
		uint32* Grows = PropPtr<uint32>(PC, TEXT("bZooming"));
		if (What == EZoom::Set || ZoomsFor != PC)
		{
			for (const TPair<const TCHAR*, float&>& V : Values)
			{
				if (float* Its = PropPtr<float>(PC, V.Key))
				{
					*Its = V.Value;
				}
			}
			if (Grows)
			{
				*Grows = Zoom.bGrows;
			}
			ZoomsFor = PC;
		}
		const int32 Seat = Play->GetAcknowledgedPawnChannel(), Held = Play->GetCurrentWeaponChannel();
		auto None = [](FUSParms&) {};
		if ((What == EZoom::Press || What == EZoom::Release) && HasZoomImpl(Seat))
		{
			FUSObject* Vehicle = MirrorOfChannel(Seat);
			if (!GetObj(Vehicle, TEXT("Controller")))
			{
				SetObj(Vehicle, TEXT("Controller"), PC);
			}
			RunGuarded(PC, [&]()
			{
				What == EZoom::Press ? CallWith(Vehicle, TEXT("AltFire"), None) : CallWith(Vehicle, TEXT("ClientVehicleCeaseFire"), [](FUSParms& P) { P.Bool(true); });
			});
		}
		else if ((What == EZoom::Press || What == EZoom::Release) && IsScriptWeaponImpl(Held))
		{
			FUSObject* W = MirrorOfChannel(Held);
			RunGuarded(W, [&]()
			{
				PrepareWeapon(W);
				CallWith(W, What == EZoom::Press ? TEXT("ClientStartFire") : TEXT("ClientStopFire"), [](FUSParms& P) { P.Int(1); });
			});
		}
		else if (What != EZoom::Set)
		{
			RunGuarded(PC, [&]()
			{
				switch (What)
				{
				case EZoom::Press: CallWith(PC, TEXT("ToggleZoom"), None); break;
				case EZoom::Release: CallWith(PC, TEXT("StopZoom"), None); break;
				case EZoom::End: CallWith(PC, TEXT("EndZoom"), None); break;
				default: CallWith(PC, TEXT("AdjustView"), [Value](FUSParms& P) { P.Float(Value); }); break;
				}
			});
		}
		if (What != EZoom::Set)
		{
			for (const TPair<const TCHAR*, float&>& V : Values)
			{
				const float* Its = PropPtr<float>(PC, V.Key);
				V.Value = Its ? *Its : V.Value;
			}
			Zoom.bGrows = Grows && *Grows;
		}
		return true;
	}

	FString ModBindFor(const FString& KeyName) const
	{
		const FString* Hit = ModBinds.Find(KeyName.ToLower());
		return Hit ? *Hit : FString();
	}

	void SetModBind(const FString& KeyName, const FString& Command)
	{
		if (Command.IsEmpty()) ModBinds.Remove(KeyName.ToLower());
		else ModBinds.Add(KeyName.ToLower(), Command);
		if (Script) Script->InvalidateInputBindings();
		FUSRuntime::Get().SetUserConfigValue(ModBindsSection, KeyName, Command);
	}

	FString Describe() const
	{
		return FString::Printf(TEXT("script HUD %s%s, scoreboard %s%s; %d actors mirrored (%d skipped, %d anti-cheat left out, %d map actors copied); HUD %d frames %.2f ms avg (%llu tokens avg), scoreboard alone %d frames %.2f ms avg; tick %.1f ms total; %s"),
			*HudClassName, bModHud ? (bHudFailed ? TEXT(" (failed: ours)") : TEXT(" (script)")) : TEXT(" (ours)"), *ScoreboardClassName,
			bModScoreboard ? (bScoreboardFailed ? TEXT(" (failed: ours)") : TEXT(" (script)")) : TEXT(" (ours)"), Mirrored, Skipped, Denied, MapCopies, HudFrames,
			HudFrames ? HudSeconds * 1000.0 / HudFrames : 0.0, HudFrames ? HudTokens / uint64(HudFrames) : 0ull, ScoreFrames,
			ScoreFrames ? ScoreSeconds * 1000.0 / ScoreFrames : 0.0, TickSeconds * 1000.0, *Backend.Describe())
			+ FString::Printf(TEXT("; messages fed to the script HUD %d (%d script errors: ours)"), MessagesFed, MessagesFailed)
			+ FString::Printf(TEXT("; mods' client code: %s, %d replicated actors started, %d client-side actors spawned, %d stopped, %.1f ms total; visuals %s"),
				bClientCode ? TEXT("run") : TEXT("off"), ClientStarted, ClientSpawned, ClientStopped, ClientSeconds * 1000.0, Visuals ? *Visuals->Describe() : TEXT("none"))
			+ FString::Printf(TEXT("; %s"), Gui ? *Gui->Describe() : TEXT("menus off"));
	}
};

// =================================================================================================
// FUE2NetScriptHUD
// =================================================================================================

FUE2NetScriptHUD::FUE2NetScriptHUD(FUE2NetConnection& InConnection, UWorld* InWorld)
	: Impl(MakeUnique<FImpl>(InConnection, InWorld))
{
	GInstance = this;
}

FUE2NetScriptHUD::~FUE2NetScriptHUD()
{
	if (Impl->bReady || Impl->HudFrames || Impl->ScoreFrames)
	{
		UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptHUD summary: %s"), *Impl->Describe());
#if !UE_BUILD_SHIPPING
		// Read only the tables already present at disconnect. A lookup that loads
		// a package here would change the inventory we are trying to measure.
		if (FParse::Param(FCommandLine::Get(), TEXT("UE2NetPackageReport")))
		{
			const FUSRuntime& RT = FUSRuntime::Get();
			int32 Roots = 0, WithFile = 0, Verified = 0;
			for (const FUSObject* Root : RT.GetMetadata())
			{
				if (!Root || Root->Outer || !Root->Class || Root->Class->Name != TEXT("Package")
					|| (Root->Flags & (USF_ClassDefault | USF_PendingKill | USF_LoadFailed))) continue;
				const FUSLinker* L = RT.Linkers.FindRef(Root->Name);
				const bool bFile = L && L->Pkg && L->PackageObject == Root;
				const bool bVerified = bFile && Impl->VerifiedPackages.Contains(Root->Name);
				++Roots;
				WithFile += bFile;
				Verified += bVerified;
				UE_LOG(LogUE2Net, Log, TEXT("UE2NetPackageReport: file=%d negotiated=%d name=%s"),
					bFile, bVerified, *Root->GetName().ReplaceCharWithEscapedChar());
			}
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetPackageReport: roots=%d fileBacked=%d negotiated=%d"),
				Roots, WithFile, Verified);
		}
#endif
	}
	if (GInstance == this)
	{
		GInstance = nullptr;
	}
}

FUE2NetScriptHUD* FUE2NetScriptHUD::Get()
{
	return GInstance;
}

void FUE2NetScriptHUD::ActorOpened(const FUE2NetActor& Actor)
{
	Impl->Open(Actor);
}

void FUE2NetScriptHUD::InitialBunchComplete(const FUE2NetActor& Actor)
{
	Impl->InitialBunchComplete(Actor);
}

void FUE2NetScriptHUD::ActorUpdated(const FUE2NetActor& Actor, const TArray<FString>& Changed)
{
	if (Impl->bReady)
	{
		Impl->Update(Actor, Changed);
	}
}

void FUE2NetScriptHUD::ActorClosed(const FUE2NetActor& Actor)
{
	if (Impl->bReady)
	{
		Impl->Close(Actor);
	}
}

void FUE2NetScriptHUD::FunctionCall(const FUE2NetActor& Actor, FUSFunction* Function, const TArray<TPair<FName, FUE2NetValue>>& Params)
{
	if (!Impl->bReady || !Function)
	{
		return;
	}
	// the HUD setup, the menu calls on our controller (PlayerController.ClientOpenMenu ...: mods' menus), and what the
	// server calls on a mod actor running client code (its client functions); everything else the server calls is ours
	// (UE2NetWorld / UE2NetPlay)
	if (Impl->RegisterGun(Actor, Function, Params) || Impl->RunMenuFunction(Actor, Function, Params))
	{
		return;
	}
	if (Function->Name != TEXT("ClientSetHUD") || !ChainHas(Actor.Class, TEXT("PlayerController")))
	{
		Impl->RunClientFunction(Actor, Function, Params);
		return;
	}
	Impl->CheckPlayerController();
	if (Impl->GetPC())
	{
		if (Actor.Channel == Impl->PCChannel) Impl->RunSetHUD(Function, Params);
	}
	else
	{
		Impl->PendingHUDChannel = Actor.Channel;
		Impl->PendingHUDDeclaration = Function;
		Impl->PendingSetHUD = Params;
	}
}

void FUE2NetScriptHUD::Tick(float DeltaSeconds)
{
	Impl->Tick(DeltaSeconds);
}

FUE2NetScriptHUD::FDrawResult FUE2NetScriptHUD::Draw(AHUD* Hud, UCanvas* Canvas, bool bShowScores)
{
	return Impl->Draw(Hud, Canvas, bShowScores);
}

bool FUE2NetScriptHUD::HasSentStartupReady() const
{
	return Impl->bSentStartupReady;
}

bool FUE2NetScriptHUD::HasStoppedAntiTCCSecurity() const
{
	if (Impl->ClientStopped)
	{
		for (const auto& Entry : Impl->ClientRuns)
		{
			if (Entry.Value.bOff && !Entry.Key->IsPendingKill() && FImpl::IsAntiTCCSecurity(Entry.Key->Class))
			{
				return true;
			}
		}
	}
	return false;
}

FString FUE2NetScriptHUD::Describe() const
{
	return Impl->Describe();
}

bool FUE2NetScriptHUD::HasClientAttachment(int32 Channel, const FString& ClassPath) const
{
	return Impl->HasClientAttachment(Channel, ClassPath);
}

bool FUE2NetScriptHUD::ShowsShots(int32 Channel) const { return Impl->bReady && Impl->ShowsShotsImpl(Channel); }
bool FUE2NetScriptHUD::RunsClass(const FUSClass* Class) const { return Impl->bReady && Impl->bClientCode && FImpl::ShouldRunClient(const_cast<FUSClass*>(Class)); }
bool FUE2NetScriptHUD::DrawsClass(const FUSClass* Class) const { return Impl->bReady && Impl->bClientCode && FImpl::IsDrawnByScript(const_cast<FUSClass*>(Class)); }
bool FUE2NetScriptHUD::IsFlown(const FUE2NetActor& Projectile) const { return Impl->bReady && Impl->bClientCode && FImpl::IsFlownByScript(Projectile); }
bool FUE2NetScriptHUD::DrawsPickup(const FUE2NetActor& Pickup) const { return Impl->bReady && Impl->bClientCode && FImpl::IsDropped(Pickup); }
bool FUE2NetScriptHUD::RunProjectile(const AActor& Native, const UArenaScriptEffects::FActor& Now, UArenaScriptEffects::EHappens What, const FVector& Normal,
	const AActor* Other, UArenaScriptEffects::FAfter& After)
{
	return Impl->bReady && Impl->RunProjectile(Native, Now, What, Normal, Other, After);
}
bool FUE2NetScriptHUD::Fly(const AActor& Native, float DeltaSeconds, FFlight& Out) { return Impl->bReady && Impl->Fly(Native, DeltaSeconds, Out); }
void FUE2NetScriptHUD::LetFly(int32 Channel, AActor& Native) { if (Impl->bReady) Impl->LetFly(Channel, Native); }

bool FUE2NetScriptHUD::FeedMessage(int32 Channel, const FString& Function, const TArray<TPair<FName, FUE2NetValue>>& Params)
{
	return Impl->FeedMessage(Channel, Function, Params);
}

bool FUE2NetScriptHUD::IsScriptWeapon(int32 Channel) const { return Impl->bReady && Impl->IsScriptWeaponImpl(Channel); }
uint64 FUE2NetScriptHUD::GetVoice(int32 Channel) const
{
	const FUSObject* O = Impl->bReady ? Impl->MirrorOfChannel(Channel) : nullptr;
	return O ? USActors::GetVoice(*O) : 0;
}
bool FUE2NetScriptHUD::IsScriptVotingTest() { return FImpl::ScriptVotingTest(); }
void FUE2NetScriptHUD::SetOwnPing(uint8 Ping)
{
	FUSObject* PC = Impl->bReady ? Impl->GetPC() : nullptr;
	FUSObject* PRI = PC ? FImpl::GetObj(PC, TEXT("PlayerReplicationInfo")) : nullptr;
	FUSProperty* P = PRI ? PRI->FindProperty(TEXT("Ping")) : nullptr;
	if (P && P->Type == EUSType::Byte && PRI->Data)
	{
		*(PRI->Data + P->Offset) = Ping;
	}
	if (FUSProperty* B = PRI ? PRI->FindProperty(TEXT("bReceivedPing")) : nullptr; B && B->Type == EUSType::Bool && PRI->Data)
	{
		*reinterpret_cast<uint32*>(PRI->Data + B->Offset) = 1;
	}
}
void FUE2NetScriptHUD::VehicleFire(int32 VehicleChannel, bool bStart, bool bAlt) { if (Impl->bReady) Impl->VehicleFireImpl(VehicleChannel, bStart, bAlt); }
int32 FUE2NetScriptHUD::GetVehicleGun(int32 VehicleChannel) const
{
	FUSObject* Gun = Impl->bReady ? Impl->GunOfSeat(VehicleChannel) : nullptr;
	return Gun ? Impl->ChannelOf.FindRef(Gun) : 0;
}
bool FUE2NetScriptHUD::GetSeatView(int32 VehicleChannel, FRotator& View, USceneComponent* Mount, FSeatView& Out) { return Impl->bReady && Impl->GetSeatViewImpl(VehicleChannel, View, Mount, Out); }
bool FUE2NetScriptHUD::GetPlaceOf(const FUE2ObjectRef& Ref, FVector& Location, FRotator& Rotation, float& Radius) { return Impl->bReady && Impl->GetPlaceOfImpl(Ref, Location, Rotation, Radius); }
bool FUE2NetScriptHUD::GetWatchedView(int32 VehicleChannel, const FRotator& View, FVector& Location) { return Impl->bReady && Impl->GetWatchedViewImpl(VehicleChannel, View, Location); }
void FUE2NetScriptHUD::LeaveSeat() { if (Impl->bReady) Impl->LeaveSeatImpl(); }
bool FUE2NetScriptHUD::PressSeatKey(int32 VehicleChannel, ESeatKey Key, int32 Slot) { return Impl->bReady && Impl->PressSeatKeyImpl(VehicleChannel, Key, Slot); }
bool FUE2NetScriptHUD::GetSeatStatus(int32 VehicleChannel, FSeatStatus& Out) const { return Impl->bReady && Impl->GetSeatStatusImpl(VehicleChannel, Out); }
void FUE2NetScriptHUD::DrawSeat(int32 VehicleChannel, AHUD* Hud, UCanvas* Canvas) { if (Impl->bReady) Impl->DrawSeatImpl(VehicleChannel, Hud, Canvas, TEXT("bSpecialHUD"), TEXT("DrawHUD")); }
bool FUE2NetScriptHUD::DrawSeatCrosshair(int32 VehicleChannel, AHUD* Hud, UCanvas* Canvas)
{
	return Impl->bReady && Impl->DrawSeatImpl(VehicleChannel, Hud, Canvas, TEXT("bSpecialCrosshair"), TEXT("SpecialDrawCrosshair"));
}
bool FUE2NetScriptHUD::DoesSeatTurnItself(int32 VehicleChannel) const
{
	return Impl->bReady && Impl->SeatObj && Impl->MirrorOfChannel(VehicleChannel) == Impl->SeatObj && FImpl::TurnsItself(Impl->SeatObj);
}
bool FUE2NetScriptHUD::GetFireStart(int32 VehicleChannel, FVector& Out) const
{
	FUSObject* const* O = Impl->bReady ? Impl->Mirrors.Find(VehicleChannel) : nullptr;
	if (!O || !*O || (*O)->IsPendingKill() || !ChainHas((*O)->Class, TEXT("ASVehicle")))
	{
		return false;
	}
	FVector Offset = USValues::Read<FUSVector>(*O, TEXT("VehicleProjSpawnOffset"), FUSVector()).ToFVector();
	Offset.Y = USValues::Read<uint32>(*O, TEXT("bCHZeroYOffset"), 0u) ? 0.0 : Offset.Y;
	Out = USUnits::FromUE2(USProps().Location.Get<FUSVector>(*O)) + USUnits::FromUE2(USProps().Rotation.Get<FUSRotator>(*O)).RotateVector(Offset * ArenaUE2World::Scale);
	return true;
}
bool FUE2NetScriptHUD::GetOwnBeam(int32 BeamChannel, FVector& Start, FVector& End, bool& bInside) const
{
	FUSObject* Beam = Impl->bReady ? Impl->MirrorOfChannel(BeamChannel) : nullptr;
	FUSObject* Seat = Impl->SeatObj;
	if (!Beam || !Beam->Data || Beam->IsPendingKill() || !Seat || FImpl::GetObj(Beam, TEXT("Instigator")) != Seat)
	{
		return false;
	}
	// FX_LinkTurret_BeamEffect.SetBeamLocation: nearer to the eye than for others as long as he looks from inside
	if (FUSFunction* F = USVM::FindFunction(Seat, TEXT("FPVAdjustBeamStart")))
	{
		FUSParms Args(F);
		Args.Call(Seat);
		if (const FUSVector* From = reinterpret_cast<const FUSVector*>(Args.ReturnAddr()))
		{
			Start = USUnits::FromUE2(*From);
		}
	}
	const FVector To = USUnits::FromUE2(USValues::Read<FUSVector>(Beam, TEXT("EndEffect"), FUSVector()));
	End = To.IsZero() ? Start + USUnits::FromUE2(USProps().Rotation.Get<FUSRotator>(Seat)).Vector() * 5000.0 * ArenaUE2World::Scale : To; // (TraceRange)
	bInside = Impl->Visuals && Impl->Visuals->SeenFrom == Seat;
	return true;
}
FUE2NetScriptHUD::EPutDown FUE2NetScriptHUD::ScriptPutDown(int32 PawnChannel, int32 WeaponChannel, float& OutSeconds) { return Impl->bReady ? Impl->ScriptPutDownImpl(PawnChannel, WeaponChannel, OutSeconds) : EPutDown::Ours; }
bool FUE2NetScriptHUD::IsScriptPuttingDown(int32 PawnChannel, float* OutSeconds) const { return Impl->bReady && Impl->IsScriptPuttingDownImpl(PawnChannel, OutSeconds); }
bool FUE2NetScriptHUD::CanScriptPutDown(int32 Channel) const { return !Impl->bReady || Impl->CanScriptPutDownImpl(Channel); }
bool FUE2NetScriptHUD::ScriptChangedWeapon(int32 PawnChannel, int32 OldChannel, int32 NewChannel) { return Impl->bReady && Impl->ScriptChangedWeaponImpl(PawnChannel, OldChannel, NewChannel); }
bool FUE2NetScriptHUD::GetScriptWeaponTimes(int32 Channel, float& BringUp, float& PutDown) const { return Impl->bReady && Impl->GetScriptWeaponTimesImpl(Channel, BringUp, PutDown); }
int32 FUE2NetScriptHUD::GetScriptsChoice(int32 PawnChannel, bool& bWanted) { return Impl->bReady ? Impl->GetScriptsChoiceImpl(PawnChannel, bWanted) : 0; }
void FUE2NetScriptHUD::ForgetScriptsChoice() { Impl->Choice = {}; }
void FUE2NetScriptHUD::ScriptWeaponCommand(int32 Channel, EWeaponCommand Command, uint8 Mode) { if (Impl->bReady) Impl->ScriptWeaponCommandImpl(Channel, Command, Mode); }
bool FUE2NetScriptHUD::GetScriptWeaponState(int32 Channel, FScriptWeaponState& Out) const { return Impl->bReady && Impl->GetScriptWeaponStateImpl(Channel, Out); }
void FUE2NetScriptHUD::ScriptWeaponAnimEnd(int32 Channel) { if (Impl->bReady) Impl->ScriptWeaponAnimEndImpl(Channel); }
void FUE2NetScriptHUD::TickStandInWeapon(int32 Channel, bool bHeld0, bool bHeld1, float DeltaSeconds) { if (Impl->bReady) Impl->TickStandInWeaponImpl(Channel, bHeld0, bHeld1, DeltaSeconds); }
void FUE2NetScriptHUD::StandInFired(int32 Channel, uint8 Mode) { if (Impl->bReady) Impl->StandInFiredImpl(Channel, Mode); }
float FUE2NetScriptHUD::GetScriptFireRate(int32 Channel, uint8 Mode) const { return Impl->bReady ? Impl->GetScriptFireRateImpl(Channel, Mode) : -1.f; }
bool FUE2NetScriptHUD::ConsoleExec(const FString& Command, bool bModOnly) { return Impl->bReady && Impl->ConsoleExecImpl(Command, bModOnly); }
bool FUE2NetScriptHUD::IsMenuOpen() const { return Impl->bReady && Impl->IsMenuOpenImpl(); }
FString FUE2NetScriptHUD::GetMenuName() const { return Impl->bReady && Impl->Gui ? Impl->Gui->TopMenuName() : FString(); }
bool FUE2NetScriptHUD::DrawMenus(AHUD* Hud, UCanvas* Canvas) { return Impl->bReady && Impl->DrawMenusImpl(Hud, Canvas); }
EArenaOptics FUE2NetScriptHUD::DrawWeaponOverlay(AHUD* Hud, UCanvas* Canvas) { return Impl->bReady ? Impl->DrawWeaponOverlayImpl(Hud, Canvas) : EArenaOptics::Own; }
bool FUE2NetScriptHUD::RunZoom(EZoom What, float Value, FArenaZoom& Zoom) { return Impl->bReady && Impl->RunZoomImpl(What, Value, Zoom); }
bool FUE2NetScriptHUD::HasZoom(int32 VehicleChannel) const { return Impl->bReady && Impl->HasZoomImpl(VehicleChannel); }
bool FUE2NetScriptHUD::TurnWheel(bool bUp) { return Impl->TurnWheelImpl(bUp); }
bool FUE2NetScriptHUD::MenuKey(uint8 Key, uint8 Action, float Delta) { return Impl->bReady && Impl->Gui && Impl->Gui->KeyEvent(Key, Action, Delta); }
bool FUE2NetScriptHUD::MenuType(uint8 Key, const FString& Unicode) { return Impl->bReady && Impl->Gui && Impl->Gui->KeyType(Key, Unicode); }
void FUE2NetScriptHUD::DispatchFireKey(bool bAlt, bool bPressed) { if (Impl->bReady) { Impl->DispatchFireKeyImpl(bAlt, bPressed); } }
void FUE2NetScriptHUD::MenuMouse(float X, float Y) { if (Impl->bReady && Impl->Gui) { Impl->Gui->MouseMove(X, Y); } }
void FUE2NetScriptHUD::CloseMenus() { if (Impl->bReady && Impl->Gui) { Impl->Gui->CloseAll(); } }
bool FUE2NetScriptHUD::OpenMenu(const FString& MenuClass)
{
	FUSObject* C = Impl->bReady && Impl->Gui ? Impl->Gui->GetController() : nullptr;
	FUSFunction* F = C ? USVM::FindFunction(C, TEXT("OpenMenu")) : nullptr;
	if (!F)
	{
		return false;
	}
	FUSParms P(F);
	P.Str(MenuClass);
	P.Call(C);
	return P.ReturnBool();
}
FString FUE2NetScriptHUD::GetModBind(const FString& KeyName) const { return Impl->bReady ? Impl->ModBindFor(KeyName) : FString(); }
void FUE2NetScriptHUD::SetModBind(const FString& KeyName, const FString& Command)
{
	if (Impl->bReady && !KeyName.IsEmpty())
	{
		Impl->SetModBind(KeyName, Command);
	}
}
FString FUE2NetScriptHUD::DumpMenus() const { return Impl->bReady && Impl->Gui ? Impl->Gui->DumpTop() : FString(); }
bool FUE2NetScriptHUD::GetModWeaponAmmo(int32 Channel, int32& OutCur, int32& OutMax, FString& OutText) const
{
	return Impl->bReady && Channel && Impl->GetModWeaponAmmoImpl(Channel, OutCur, OutMax, OutText);
}
FString FUE2NetScriptHUD::DescribePCProperty(const FString& Path) const
{
	FUSObject* O = Impl->bReady ? Impl->GetPC() : nullptr;
	TArray<FString> Parts;
	Path.ParseIntoArray(Parts, TEXT("."));
	FString Out = TEXT("None");
	for (int32 i = 0; O && i < Parts.Num(); ++i)
	{
		if (Parts[i] == TEXT("@state"))
		{
			return O->StateFrame && O->StateFrame->StateNode ? O->StateFrame->StateNode->GetName() : FString(TEXT("(none)"));
		}
		FUSProperty* P = O->Data ? O->FindProperty(FName(*Parts[i])) : nullptr;
		if (!P)
		{
			return FString::Printf(TEXT("(no %s in %s)"), *Parts[i], *O->Class->GetName());
		}
		if (i + 1 < Parts.Num())
		{
			O = P->Type == EUSType::Object ? *reinterpret_cast<FUSObject**>(O->Data + P->Offset) : nullptr;
			continue;
		}
		Out.Reset();
		P->ExportText(Out, O->Data + P->Offset, true);
	}
	return Out;
}
bool FUE2NetScriptHUD::ClickMenu(const FString& Name) { return Impl->bReady && Impl->Gui && Impl->Gui->ClickNamed(Name); }

#else // OPENUT2K4_USCRIPT_ENABLED

struct FUE2NetScriptHUD::FImpl {};
FUE2NetScriptHUD::FUE2NetScriptHUD(FUE2NetConnection&, UWorld*) {}
FUE2NetScriptHUD::~FUE2NetScriptHUD() {}
FUE2NetScriptHUD* FUE2NetScriptHUD::Get() { return nullptr; }
void FUE2NetScriptHUD::ActorOpened(const FUE2NetActor&) {}
void FUE2NetScriptHUD::InitialBunchComplete(const FUE2NetActor&) {}
void FUE2NetScriptHUD::ActorUpdated(const FUE2NetActor&, const TArray<FString>&) {}
void FUE2NetScriptHUD::ActorClosed(const FUE2NetActor&) {}
void FUE2NetScriptHUD::FunctionCall(const FUE2NetActor&, FUSFunction*, const TArray<TPair<FName, FUE2NetValue>>&) {}
void FUE2NetScriptHUD::Tick(float) {}
FUE2NetScriptHUD::FDrawResult FUE2NetScriptHUD::Draw(AHUD*, UCanvas*, bool) { return FDrawResult(); }
bool FUE2NetScriptHUD::HasStoppedAntiTCCSecurity() const { return false; }
bool FUE2NetScriptHUD::HasSentStartupReady() const { return false; }
FString FUE2NetScriptHUD::Describe() const { return FString(); }
bool FUE2NetScriptHUD::HasClientAttachment(int32, const FString&) const { return false; }
bool FUE2NetScriptHUD::ShowsShots(int32) const { return false; }
bool FUE2NetScriptHUD::RunsClass(const FUSClass*) const { return false; }
bool FUE2NetScriptHUD::DrawsClass(const FUSClass*) const { return false; }
bool FUE2NetScriptHUD::IsFlown(const FUE2NetActor&) const { return false; }
bool FUE2NetScriptHUD::DrawsPickup(const FUE2NetActor&) const { return false; }
bool FUE2NetScriptHUD::RunProjectile(const AActor&, const UArenaScriptEffects::FActor&, UArenaScriptEffects::EHappens, const FVector&, const AActor*, UArenaScriptEffects::FAfter&) { return false; }
bool FUE2NetScriptHUD::Fly(const AActor&, float, FFlight&) { return false; }
void FUE2NetScriptHUD::LetFly(int32, AActor&) {}
bool FUE2NetScriptHUD::FeedMessage(int32, const FString&, const TArray<TPair<FName, FUE2NetValue>>&) { return false; }
bool FUE2NetScriptHUD::IsScriptWeapon(int32) const { return false; }
uint64 FUE2NetScriptHUD::GetVoice(int32) const { return 0; }
bool FUE2NetScriptHUD::IsScriptVotingTest() { return false; }
void FUE2NetScriptHUD::SetOwnPing(uint8) {}
void FUE2NetScriptHUD::VehicleFire(int32, bool, bool) {}
int32 FUE2NetScriptHUD::GetVehicleGun(int32) const { return 0; }
bool FUE2NetScriptHUD::GetFireStart(int32, FVector&) const { return false; }
bool FUE2NetScriptHUD::GetOwnBeam(int32, FVector&, FVector&, bool&) const { return false; }
bool FUE2NetScriptHUD::GetSeatView(int32, FRotator&, USceneComponent*, FSeatView&) { return false; }
bool FUE2NetScriptHUD::GetWatchedView(int32, const FRotator&, FVector&) { return false; }
bool FUE2NetScriptHUD::GetPlaceOf(const FUE2ObjectRef&, FVector&, FRotator&, float&) { return false; }
void FUE2NetScriptHUD::LeaveSeat() {}
bool FUE2NetScriptHUD::PressSeatKey(int32, ESeatKey, int32) { return false; }
bool FUE2NetScriptHUD::GetSeatStatus(int32, FSeatStatus&) const { return false; }
void FUE2NetScriptHUD::DrawSeat(int32, AHUD*, UCanvas*) {}
bool FUE2NetScriptHUD::DrawSeatCrosshair(int32, AHUD*, UCanvas*) { return false; }
bool FUE2NetScriptHUD::DoesSeatTurnItself(int32) const { return false; }
FUE2NetScriptHUD::EPutDown FUE2NetScriptHUD::ScriptPutDown(int32, int32, float&) { return EPutDown::Ours; }
bool FUE2NetScriptHUD::IsScriptPuttingDown(int32, float*) const { return false; }
bool FUE2NetScriptHUD::CanScriptPutDown(int32) const { return true; }
bool FUE2NetScriptHUD::ScriptChangedWeapon(int32, int32, int32) { return false; }
bool FUE2NetScriptHUD::GetScriptWeaponTimes(int32, float&, float&) const { return false; }
int32 FUE2NetScriptHUD::GetScriptsChoice(int32, bool&) { return 0; }
void FUE2NetScriptHUD::ForgetScriptsChoice() {}
void FUE2NetScriptHUD::ScriptWeaponCommand(int32, EWeaponCommand, uint8) {}
bool FUE2NetScriptHUD::GetScriptWeaponState(int32, FScriptWeaponState&) const { return false; }
void FUE2NetScriptHUD::ScriptWeaponAnimEnd(int32) {}
void FUE2NetScriptHUD::TickStandInWeapon(int32, bool, bool, float) {}
void FUE2NetScriptHUD::StandInFired(int32, uint8) {}
float FUE2NetScriptHUD::GetScriptFireRate(int32, uint8) const { return -1.f; }
bool FUE2NetScriptHUD::ConsoleExec(const FString&, bool) { return false; }
bool FUE2NetScriptHUD::IsMenuOpen() const { return false; }
FString FUE2NetScriptHUD::GetMenuName() const { return FString(); }
bool FUE2NetScriptHUD::DrawMenus(AHUD*, UCanvas*) { return false; }
EArenaOptics FUE2NetScriptHUD::DrawWeaponOverlay(AHUD*, UCanvas*) { return EArenaOptics::Own; }
bool FUE2NetScriptHUD::RunZoom(EZoom, float, FArenaZoom&) { return false; }
bool FUE2NetScriptHUD::HasZoom(int32) const { return false; }
bool FUE2NetScriptHUD::TurnWheel(bool) { return false; }
bool FUE2NetScriptHUD::MenuKey(uint8, uint8, float) { return false; }
bool FUE2NetScriptHUD::MenuType(uint8, const FString&) { return false; }
void FUE2NetScriptHUD::MenuMouse(float, float) {}
void FUE2NetScriptHUD::CloseMenus() {}
bool FUE2NetScriptHUD::OpenMenu(const FString&) { return false; }
FString FUE2NetScriptHUD::GetModBind(const FString&) const { return FString(); }
void FUE2NetScriptHUD::SetModBind(const FString&, const FString&) {}
FString FUE2NetScriptHUD::DumpMenus() const { return FString(); }
bool FUE2NetScriptHUD::GetModWeaponAmmo(int32, int32&, int32&, FString&) const { return false; }
FString FUE2NetScriptHUD::DescribePCProperty(const FString&) const { return FString(); }
bool FUE2NetScriptHUD::ClickMenu(const FString&) { return false; }

#endif // OPENUT2K4_USCRIPT_ENABLED
