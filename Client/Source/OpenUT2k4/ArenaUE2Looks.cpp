#include "ArenaUE2Looks.h"
#include "ArenaFluid.h"
#include "ArenaMapBanner.h"
#include "ArenaMapFigure.h"
#include "UScript/ArenaScriptActor.h"
#include "ArenaSoftMesh.h"
#include "ArenaAS_Turret.h"
#include "ArenaBR_Ball.h"
#include "ArenaBR_Goal.h"
#include "ArenaCharacter.h"
#include "ArenaDOM_ControlPoint.h"
#include "ArenaEmitters.h"
#include "ArenaFX.h"
#include "ArenaFlag.h"
#include "ArenaINV_Monster.h"
#include "ArenaMapPart.h"
#include "ArenaMover.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaPickup.h"
#include "ArenaProjectile.h"
#include "ArenaProjectileLook.h"
#include "ArenaScriptEffects.h"
#include "ArenaSPData.h"
#include "ArenaRagdoll.h"
#include "ArenaTranslocator.h"
#include "ArenaUE2Effects.h"
#include "ArenaUE2World.h"
#include "ArenaWeapon.h"
#include "ArenaWeaponActors.h"
#include "ArenaWeaponsExtra.h"
#include "Components/MeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Net/UE2NetActors.h"
#include "Net/UE2NetScriptVisuals.h"

FArenaUE2Light::EType FArenaUE2Light::ParseType(const FString& Name)
{
	static const TMap<FString, EType> Types = { { TEXT("Steady"), EType::Steady }, { TEXT("Pulse"), EType::Pulse }, { TEXT("Blink"), EType::Blink },
		{ TEXT("Flicker"), EType::Flicker }, { TEXT("Strobe"), EType::Strobe }, { TEXT("SubtlePulse"), EType::SubtlePulse }, { TEXT("FadeOut"), EType::FadeOut } };
	return Types.FindRef(Name.StartsWith(TEXT("LT_")) ? Name.Mid(3) : Name);
}

FArenaUE2Light::EEffect FArenaUE2Light::ParseEffect(const FString& Name)
{
	const FString E = Name.StartsWith(TEXT("LE_")) ? Name.Mid(3) : Name;
	return E == TEXT("Spotlight") || E == TEXT("StaticSpot") ? EEffect::Spot : E == TEXT("Sunlight") ? EEffect::Sun
		: E.StartsWith(TEXT("Quadratic")) ? EEffect::Quadratic : EEffect::Point;
}

FArenaUE2Light::EType FArenaUE2Light::ParseType(int32 Value)
{
	switch (Value)
	{
	case 1: return EType::Steady;
	case 2: return EType::Pulse;
	case 3: return EType::Blink;
	case 4: return EType::Flicker;
	case 5: return EType::Strobe;
	case 7: return EType::SubtlePulse;
	case 10: return EType::FadeOut;
	default: return EType::None;
	}
}

FArenaUE2Light::EEffect FArenaUE2Light::ParseEffect(int32 Value)
{
	return Value == 8 || Value == 12 ? EEffect::Spot : Value == 20 ? EEffect::Sun : Value == 21 ? EEffect::Quadratic : EEffect::Point;
}

float FArenaUE2Light::GetShare(double Time, double Age) const
{
	if (Course.Num() > 0)
	{
		for (int32 i = 1; i < Course.Num(); ++i)
		{
			if (Age < Course[i].X)
			{
				return FMath::GetMappedRangeValueClamped(FVector2f(Course[i - 1].X, Course[i].X), FVector2f(Course[i - 1].Y, Course[i].Y), float(Age));
			}
		}
		return Course.Last().Y;
	}
	// (all measured in UT2004)
	const double Wave = FMath::Sin(UE_DOUBLE_TWO_PI * (35.0 * Time / FMath::Max(10.0, double(Period)) + Phase / 256.0));
	switch (Type)
	{
	case EType::None: return 0.f;
	case EType::Pulse: return float(0.6 + 0.4 * Wave);
	case EType::SubtlePulse: return float(0.9 + 0.1 * Wave);
	case EType::Blink:
	case EType::Strobe: return GFrameCounter & 1 ? 1.f : 0.f;
	case EType::Flicker:
	{
		const float Random = FMath::FRand();
		return Random < 0.5f ? 0.f : Random;
	}
	case EType::FadeOut: return FadeSpan > 0.f ? FMath::Clamp(float(1.5 * (Life - Age) / FadeSpan), 0.f, 1.f) : 0.f;
	default: return 1.f;
	}
}

namespace ArenaUE2LooksLocal
{
	using FLight = FArenaUE2Light;

	FLight Make(FLight::EEffect Effect, float Hue, float Saturation, float Brightness, float Radius, FLight::EType Type = FLight::EType::Steady, float Period = 0.f)
	{
		FLight L;
		L.Type = Type;
		L.Effect = Effect;
		L.Hue = Hue;
		L.Saturation = Saturation;
		L.Brightness = Brightness;
		L.Radius = Radius;
		L.Period = Period;
		return L;
	}

	FLight Quadratic(float Hue, float Saturation, float Brightness, float Radius, FLight::EType Type = FLight::EType::Steady)
	{
		return Make(FLight::EEffect::Quadratic, Hue, Saturation, Brightness, Radius, Type);
	}

	/** Projectiles by the ArenaArtFX style they are drawn with. */
	bool LightOfProjectile(FName Style, FLight& Out)
	{
		static const TMap<FName, FLight> Lights = {
			{ TEXT("Rocket"), Quadratic(28.f, 0.f, 255.f, 5.f) },
			{ TEXT("PulseCore"), Quadratic(195.f, 85.f, 255.f, 4.f) },
			{ TEXT("LinkBolt"), Quadratic(100.f, 100.f, 255.f, 3.f) },
			{ TEXT("Goo"), Quadratic(82.f, 10.f, 190.f, 0.6f) },
			{ TEXT("GasbagBelch"), Quadratic(28.f, 0.f, 255.f, 5.f) },
			{ TEXT("KrallBolt"), Quadratic(40.f, 100.f, 255.f, 3.f) },
			{ TEXT("EliteKrallBolt"), Quadratic(160.f, 100.f, 255.f, 3.f) },
			{ TEXT("SkaarjBolt"), Quadratic(100.f, 85.f, 255.f, 4.f) },
			{ TEXT("IceSkaarjBolt"), Quadratic(160.f, 85.f, 255.f, 4.f) },
			{ TEXT("FireSkaarjBolt"), Quadratic(0.f, 85.f, 255.f, 4.f) },
		};
		const FLight* Found = Lights.Find(Style);
		if (Found)
		{
			Out = *Found;
		}
		return Found != nullptr;
	}

	/** Weapons whose AmbientGlow is not the usual 20. */
	uint8 WeaponGlow(const AActor& Weapon)
	{
		return Weapon.IsA<AWeap_SeekerLauncher>() || Weapon.IsA<AWeap_StickyLauncher>() || Weapon.IsA<AWeap_CrawlerLayer>() ? 64 : 20;
	}

	uint8 PickupGlow(EArenaPickupType Type)
	{
		switch (Type)
		{
		case EArenaPickupType::ShieldSmall:
		case EArenaPickupType::ShieldLarge: return 64;
		case EArenaPickupType::DoubleDamage: return 254;
		default: return 128;
		}
	}
}

float FArenaActorLook::GetGlow(double Time) const
{
	// (measured in UT2004)
	return Glow == 255 ? 0.5f + 0.4f * float(FMath::Sin(8.0 * Time)) : Glow * 2.f / 255.f;
}

FArenaActorLook ArenaUE2Looks::LookOfRecord(const TSharedPtr<FJsonObject>& Record)
{
	FArenaActorLook Look;
	if (!Record.IsValid())
	{
		return Look;
	}
	double Glow = 0.0;
	Record->TryGetNumberField(TEXT("ambient_glow"), Glow);
	Look.Glow = uint8(FMath::Clamp(Glow, 0.0, 255.0));
	Record->TryGetBoolField(TEXT("unlit"), Look.bUnlit);
	bool bFigure = false, bDynamicLights = false, bDramatic = false;
	const TArray<TSharedPtr<FJsonValue>>* Chain = nullptr;
	if (Record->TryGetArrayField(TEXT("class_chain"), Chain))
	{
		static const TSet<FString> LitByMoving = { TEXT("Brush"), TEXT("GameObjective"), TEXT("Mover"), TEXT("Pawn"), TEXT("StaticMeshActor"), TEXT("TerrainInfo") };
		for (const TSharedPtr<FJsonValue>& Class : *Chain)
		{
			const FString Name = Class->AsString();
			bFigure |= Name == TEXT("xPawn") || Name == TEXT("xIntroPawn");
			bDramatic |= Name == TEXT("xPawn") || Name == TEXT("SVehicle");
			bDynamicLights |= LitByMoving.Contains(Name);
		}
	}
	const TSharedPtr<FJsonObject>* Properties = nullptr;
	Record->TryGetObjectField(TEXT("properties"), Properties);
	const FArenaUE2Props P = FArenaUE2Props::Merge(nullptr, Properties ? *Properties : nullptr);
	Look.MaxLights = uint8(FMath::Clamp(P.Num(TEXT("MaxLights"), bFigure ? 8.0 : 4.0), 0.0, 8.0));
	Look.bDynamicLights = P.Bool(TEXT("bUseDynamicLights"), bDynamicLights);
	Look.bProjectors = P.Bool(TEXT("bAcceptsProjectors"), true);
	Look.bSpecialLit = P.Bool(TEXT("bSpecialLit"), false);
	Look.bLineChecks = P.Bool(TEXT("bLightingVisibility"), true);
	Look.bDramatic = P.Bool(TEXT("bDramaticLighting"), bDramatic);
	return Look;
}

/** The UE2 class a projectile of ours looks like, null for the art of our own table. */
static const UArenaProjectileLook* ProjectileLookOf(const AActor& Actor)
{
	return Actor.FindComponentByClass<UArenaProjectileLook>();
}

FArenaActorLook ArenaUE2Looks::LookOf(const AActor& Actor, int32 Part)
{
	using namespace ArenaUE2LooksLocal;
	FArenaActorLook Look;
	if (const UArenaProjectileLook* Projectile = ProjectileLookOf(Actor))
	{
		Look = Projectile->GetActorLook();
	}
	else if (const AArenaCharacter* Character = Cast<AArenaCharacter>(&Actor))
	{
		const AUE2NetPawn* Net = Cast<AUE2NetPawn>(Character);
		Look.Glow = Net && Net->IsOfOwnKind() ? Net->GetKindGlow() : Character->IsA<AArenaINV_Monster>() ? 60 : 40;
		Look.MaxLights = 8;
		Look.bDynamicLights = Look.bDramatic = true;
		Look.bUnlit = Net && Net->IsUnlit();
		if (Character->GetCorpse().IsDissolving())
		{
			Look.Glow = Character->GetCorpse().GetGlow();
			Look.MaxLights = 0;
			Look.bDynamicLights = Look.bProjectors = false;
		}
	}
	else if (Actor.IsA<AArenaWeapon>())
	{
		// (in first person it is drawn on its own: no projector touches it)
		Look.Glow = WeaponGlow(Actor);
		Look.MaxLights = 6;
		Look.bProjectors = false;
	}
	else if (const AArenaPickup* Pickup = Cast<AArenaPickup>(&Actor); Pickup && Pickup->GetItem().IsSet())
	{
		Look.Glow = Pickup->GetItem().Glow;
		Look.bUnlit = Pickup->GetItem().bUnlit;
	}
	else if (Pickup)
	{
		Look.Glow = PickupGlow(Pickup->GetPickupType());
		Look.bUnlit = Pickup->GetPickupType() == EArenaPickupType::SuperHealth;
	}
	else if (const AArenaFluid* Fluid = Cast<AArenaFluid>(&Actor))
	{
		Look = Fluid->GetLook();
	}
	else if (const AArenaSoftMesh* Soft = Cast<AArenaSoftMesh>(&Actor))
	{
		Look = Soft->GetLook();
	}
	else if (const AArenaMapBanner* Banner = Cast<AArenaMapBanner>(&Actor))
	{
		Look = Banner->GetLook();
	}
	else if (const AArenaMapFigure* Figure = Cast<AArenaMapFigure>(&Actor))
	{
		Look = Figure->GetLook();
	}
	else if (const AArenaScriptActor* Scripted = Cast<AArenaScriptActor>(&Actor))
	{
		Look = Scripted->Look;
	}
	else if (const AUE2NetScriptVisual* Visual = Cast<AUE2NetScriptVisual>(&Actor))
	{
		Look = Visual->Look;
	}
	else if (const AArenaFlag* Flag = Cast<AArenaFlag>(&Actor); Flag && Flag->IsBaseShown())
	{
		// the flag that stands on its base is the mesh of the base itself, a GameObjective
		Look = Flag->GetBaseLook();
	}
	else if (Flag || Actor.IsA<AArenaCarryable>() || Actor.IsA<AArenaBR_Goal>() || Actor.IsA<AArenaProjectile>() || Actor.IsA<AUE2NetProjectile>()
		|| Actor.IsA<AArenaSeekerRocket>() || Actor.IsA<AArenaStickyGrenade>() || Actor.IsA<AArenaCrawlerMine>() || Actor.IsA<AArenaGib>() || Actor.IsA<AArenaFXActor>()
		|| Actor.IsA<AArenaTransEffect>() || Actor.IsA<AArenaStagedBlast>()
		|| Actor.IsA<AUE2NetBeam>())
	{
		Look.bUnlit = true;
		Look.bProjectors = !(Actor.IsA<AArenaProjectile>() || Actor.IsA<AUE2NetProjectile>() || Actor.IsA<AArenaSeekerRocket>() || Actor.IsA<AArenaStickyGrenade>()
			|| Actor.IsA<AArenaCrawlerMine>());
	}
	else if (const AArenaEmitter* Emitter = Cast<AArenaEmitter>(&Actor))
	{
		// (its mesh particles are lit, bUnlit or not)
		Look.Glow = Emitter->AmbientGlow;
		Look.bProjectors = false;
	}
	else if (Actor.IsA<AArenaWarheadShell>() || Actor.IsA<AArenaGuidedWarhead>())
	{
		Look.Glow = 96;
	}
	else if (const AArenaMapPart* OfMap = Cast<AArenaMapPart>(&Actor))
	{
		Look.bProjectors = OfMap->bProjectors;
		Look.bDynamicLights = OfMap->bMovingLights;
		Look.bUnlit = OfMap->bUnlit;
	}
	else if (const AArenaAS_Turret* Turret = Cast<AArenaAS_Turret>(&Actor))
	{
		Look.Glow = Turret->GetTurretDesc().Glow[FMath::Clamp(Part, 0, 2)];
		Look.bDynamicLights = Part == 0;
	}
	else if (const AUE2NetVehicle* Vehicle = Cast<AUE2NetVehicle>(&Actor))
	{
		Look = Vehicle->GetLight();
	}
	else if (Actor.IsA<AArenaTransBeacon>())
	{
		Look.Glow = 64;
	}
	else
	{
		// pawns, movers and GameObjectives
		Look.bDramatic = Actor.IsA<AArenaONS_Vehicle>();
		Look.bDynamicLights = Actor.IsA<APawn>() || Actor.IsA<AArenaMover>() || Actor.IsA<AArenaDOM_ControlPoint>();
	}
	return Look;
}

int32 ArenaUE2Looks::GetNumParts(const AActor& Actor)
{
	return Actor.IsA<AArenaAS_Turret>() ? 3 : 1;
}

int32 ArenaUE2Looks::GetPartOf(const AActor& Actor, const UPrimitiveComponent& Comp)
{
	const AArenaAS_Turret* Turret = Cast<AArenaAS_Turret>(&Actor);
	return Turret ? Turret->GetPartOf(Comp) : 0;
}

bool ArenaUE2Looks::CanBeLight(const AActor& Actor)
{
	return Actor.IsA<AArenaFlag>() || Actor.IsA<AArenaBR_Ball>() || Actor.IsA<AArenaBR_Goal>() || Actor.IsA<AArenaDOM_ControlPoint>() || Actor.IsA<AArenaProjectile>()
		|| Actor.IsA<AUE2NetProjectile>() || Actor.IsA<AArenaSeekerRocket>() || Actor.IsA<AArenaWarheadShell>() || Actor.IsA<AArenaGuidedWarhead>()
		|| Actor.IsA<AUE2NetScriptVisual>() || Actor.IsA<AArenaCharacter>();
}

FArenaUE2Light ArenaUE2Looks::ReadLight(const FArenaUE2Props& P)
{
	FArenaUE2Light Light;
	if (P.Bool(TEXT("bDynamicLight")))
	{
		Light.Type = FArenaUE2Light::ParseType(int32(P.Num(TEXT("LightType"))));
		Light.Effect = FArenaUE2Light::ParseEffect(int32(P.Num(TEXT("LightEffect"))));
		Light.Hue = float(P.Num(TEXT("LightHue")));
		Light.Saturation = float(P.Num(TEXT("LightSaturation")));
		Light.Brightness = float(P.Num(TEXT("LightBrightness")));
		Light.Radius = float(P.Num(TEXT("LightRadius")));
		Light.Cone = float(P.Num(TEXT("LightCone"), 128.0));
		Light.Period = float(P.Num(TEXT("LightPeriod")));
		Light.Phase = float(P.Num(TEXT("LightPhase")));
	}
	return Light;
}

FArenaUE2Light ArenaUE2Looks::GoalLight(int32 Team)
{
	using namespace ArenaUE2LooksLocal;
	return Quadratic(Team == 1 ? 170.f : 0.f, 55.f, 255.f, 6.f, FLight::EType::SubtlePulse);
}

bool ArenaUE2Looks::LightOf(const AActor& Actor, FArenaUE2Light& Out)
{
	using namespace ArenaUE2LooksLocal;
	if (Actor.IsHidden())
	{
		return false;
	}
	if (const AArenaCharacter* Character = Cast<AArenaCharacter>(&Actor))
	{
		// (xPawn.EnableUDamage: but a server doesn't tell its players of bDynamicLight)
		Out = Make(FLight::EEffect::Point, 204.f, 0.f, 255.f, 3.f);
		return Character->HasDoubleDamage() && !ArenaUE2World::IsUE2NetWorld(Actor.GetWorld());
	}
	if (const UArenaProjectileLook* Look = ProjectileLookOf(Actor))
	{
		Out = Look->GetLight();
		return Out.Type != FLight::EType::None;
	}
	if (const AArenaProjectile* Projectile = Cast<AArenaProjectile>(&Actor))
	{
		return LightOfProjectile(Projectile->GetParams().Style, Out);
	}
	if (const AUE2NetProjectile* Projectile = Cast<AUE2NetProjectile>(&Actor))
	{
		return LightOfProjectile(Projectile->GetStyle(), Out);
	}
	if (const AUE2NetScriptVisual* Visual = Cast<AUE2NetScriptVisual>(&Actor))
	{
		Out = Visual->Light;
		return Out.Type != FLight::EType::None;
	}
	if (const AArenaFlag* Flag = Cast<AArenaFlag>(&Actor))
	{
		Out = Quadratic(Flag->GetTeam() == 1 ? 130.f : 0.f, 128.f, 220.f, 6.f);
		return true;
	}
	if (const AArenaBR_Ball* Ball = Cast<AArenaBR_Ball>(&Actor))
	{
		Out = Quadratic(40.f, 0.f, 255.f, 6.f);
		return !Ball->IsCarried();
	}
	if (const AArenaBR_Goal* Goal = Cast<AArenaBR_Goal>(&Actor))
	{
		Out = GoalLight(Goal->GetTeam());
		return !Goal->IsMapGoal(); // (a goal of the map brings its light along)
	}
	if (const AArenaDOM_ControlPoint* Point = Cast<AArenaDOM_ControlPoint>(&Actor))
	{
		const bool bOwned = Point->OwnerTeam == 0 || Point->OwnerTeam == 1;
		Out = Quadratic(!bOwned ? 255.f : Point->OwnerTeam == 1 ? 170.f : 0.f, bOwned ? 128.f : 255.f, bOwned ? 255.f : 128.f, 6.f, FLight::EType::SubtlePulse);
		return Point->bEnabled;
	}
	if (Actor.IsA<AArenaWarheadShell>() || Actor.IsA<AArenaGuidedWarhead>())
	{
		Out = Quadratic(28.f, 0.f, 255.f, 6.f);
		return true;
	}
	return false;
}

FVector ArenaUE2Looks::LightPlaceOf(const AActor& Actor)
{
	const AArenaFlag* Flag = Cast<AArenaFlag>(&Actor);
	const AArenaDOM_ControlPoint* Point = Cast<AArenaDOM_ControlPoint>(&Actor);
	const AArenaBR_Ball* Ball = Cast<AArenaBR_Ball>(&Actor);
	return Flag ? Flag->GetLightLocation() : Point ? Point->GetLightLocation() : Ball ? Ball->GetObjectLocation() : Actor.GetActorLocation();
}

bool ArenaUE2Looks::LightsOfEffect(const FString& Effect, TArray<FArenaUE2Light, TInlineAllocator<2>>& Out)
{
	using namespace ArenaUE2LooksLocal;
	const auto Lasting = [](FLight Light, float Life)
	{
		Light.Life = Life;
		return Light;
	};
	if (Effect.StartsWith(TEXT("Muzzle.")))
	{
		// xWeaponAttachment.WeaponLight: the weapon itself shines for 0.15 s after every shot
		constexpr FLight::EEffect Point = FLight::EEffect::Point;
		constexpr FLight::EType Pulse = FLight::EType::Pulse;
		if (Effect == TEXT("Muzzle.Carbine")) { Out.Add(Lasting(Make(Point, 30.f, 150.f, 255.f, 4.f, Pulse, 3.f), 0.15f)); }
		else if (Effect == TEXT("Muzzle.Minigun")) { Out.Add(Lasting(Make(Point, 30.f, 150.f, 255.f, 5.f, Pulse, 3.f), 0.15f)); }
		else if (Effect == TEXT("Muzzle.Flak")) { Out.Add(Lasting(Make(Point, 30.f, 150.f, 255.f, 4.f), 0.15f)); }
		else if (Effect == TEXT("Muzzle.Shock") || Effect == TEXT("Muzzle.Insta")) { Out.Add(Lasting(Make(Point, 200.f, 70.f, 255.f, 4.f), 0.15f)); }
		else if (Effect == TEXT("Muzzle.Lightning")) { Out.Add(Lasting(Make(Point, 165.f, 170.f, 255.f, 5.f), 0.15f)); }
	}
	else if (Effect == TEXT("Explosion.FlakShell"))
	{
		// FlakExplosion: LifeSpan 2, but it is gone when its last particle is
		FLight L = Quadratic(28.f, 100.f, 255.f, 8.f, FLight::EType::FadeOut);
		L.FadeSpan = L.Life = 2.f;
		static const FVector2f Course[] = { { 0.f, 1.f }, { 0.667f, 1.f }, { 1.75f, 0.19f }, { 1.76f, 0.f } };
		L.Course = Course;
		L.Life = 1.76f;
		Out.Add(L);
	}
	else if (Effect == TEXT("Explosion.ShockCombo"))
	{
		Out.Add(Lasting(Quadratic(195.f, 100.f, 255.f, 10.f), 0.9f)); // ShockCombo
		Out.Add(Lasting(Quadratic(195.f, 180.f, 255.f, 10.f), 0.3f)); // ShockComboFlash
	}
	else if (Effect == TEXT("Impact.ShockBall"))
	{
		// ShockExplosion: its fading particle dims it
		FLight L = Quadratic(195.f, 85.f, 255.f, 5.f);
		static const FVector2f Course[] = { { 0.f, 1.f }, { 0.03f, 0.95f }, { 0.05f, 0.82f }, { 0.1f, 0.5f }, { 0.14f, 0.26f }, { 0.18f, 0.11f }, { 0.24f, 0.f } };
		L.Course = Course;
		L.Life = 0.24f;
		Out.Add(L);
	}
	return Out.Num() > 0;
}

namespace
{
	/** What its class says of its shadow and its lights. */
	const FArenaVehicleLook* ReadVehicleLook(const FString& Class)
	{
		static TMap<FString, TUniquePtr<FArenaVehicleLook>> Known;
		if (const TUniquePtr<FArenaVehicleLook>* const Found = Known.Find(Class))
		{
			return Found->Get();
		}
		const auto Value = [&Class](const TCHAR* Name, int32 Index = 0) { const FString Text = ArenaSP::GetStockValue(Class, Name, Index); return Text == TEXT("None") ? FString() : Text; };
		const auto Place = [](const FString& Text)
		{
			return FVector(FCString::Atod(*ArenaSP::StructField(Text, TEXT("X"))), FCString::Atod(*ArenaSP::StructField(Text, TEXT("Y"))), FCString::Atod(*ArenaSP::StructField(Text, TEXT("Z"))));
		};
		TUniquePtr<FArenaVehicleLook> New = MakeUnique<FArenaVehicleLook>();
		const auto Number = [&Value](const TCHAR* Name, double& Out) { const FString Text = Value(Name); Out = Text.IsEmpty() ? Out : FCString::Atod(*Text); };
		New->bShadow = !Value(TEXT("bDrawVehicleShadow")).Equals(TEXT("False"), ESearchCase::IgnoreCase);
		Number(TEXT("ShadowMaxTraceDist"), New->ShadowRange);
		Number(TEXT("ShadowCullDistance"), New->ShadowCullDistance);
		New->HeadlightTexture = Value(TEXT("HeadlightCoronaMaterial"));
		Number(TEXT("HeadlightCoronaMaxSize"), New->HeadlightSize);
		for (const FString& Lamp : ArenaSP::GetStockArray(Class, TEXT("HeadlightCoronaOffset")))
		{
			New->Headlights.Add(Place(Lamp));
		}
		if (Value(TEXT("bMakeBrakeLights")).ToBool())
		{
			New->BrakeTexture = Value(TEXT("BrakeLightMaterial"));
			New->BrakeLights = { Place(Value(TEXT("BrakeLightOffset"), 0)), Place(Value(TEXT("BrakeLightOffset"), 1)) };
		}
		New->BeamTexture = Value(TEXT("HeadlightProjectorMaterial"));
		New->BeamOffset = Place(Value(TEXT("HeadlightProjectorOffset")));
		const FString Turn = Value(TEXT("HeadlightProjectorRotation"));
		const auto Angle = [&Turn](const TCHAR* Axis) { return FCString::Atod(*ArenaSP::StructField(Turn, Axis)) * 360.0 / 65536.0; };
		New->BeamRotation = FRotator(Angle(TEXT("Pitch")), Angle(TEXT("Yaw")), Angle(TEXT("Roll")));
		Number(TEXT("HeadlightProjectorScale"), New->BeamScale);
		return Known.Add(Class, MoveTemp(New)).Get();
	}
}

const FArenaVehicleLook* ArenaUE2Looks::VehicleLookOf(const AActor& Actor, FArenaVehicleState& OutState)
{
	if (const AUE2NetVehicle* Net = Cast<AUE2NetVehicle>(&Actor))
	{
		OutState = Net->GetState();
		return Net->IsDestroyedAppearance() ? nullptr : &Net->VehicleLook;
	}
	const AArenaONS_Vehicle* Vehicle = Cast<AArenaONS_Vehicle>(&Actor);
	if (!Vehicle || Vehicle->IsDestroyedVehicle())
	{
		return nullptr;
	}
	OutState = Vehicle->GetState();
	static const TArray<FArenaVehicleLook> Looks = []
	{
		const TCHAR* const Flare = TEXT("EpicParticles.Flares.FlashFlare1");
		TArray<FArenaVehicleLook> Out;
		Out.SetNum(int32(EArenaONS_VehicleType::Num));
		const auto Lights = [&](EArenaONS_VehicleType Type, const FVector& Place, double Size) -> FArenaVehicleLook&
		{
			FArenaVehicleLook& L = Out[int32(Type)];
			L.Headlights = { Place, FVector(Place.X, -Place.Y, Place.Z) };
			L.HeadlightTexture = Flare;
			L.HeadlightSize = Size;
			return L;
		};
		Lights(EArenaONS_VehicleType::Wisp, FVector(73.0, 10.0, 14.0), 60.0);    // ONSHoverBike
		Lights(EArenaONS_VehicleType::Kestrel, FVector(76.0, 14.0, -24.0), 60.0); // ONSAttackCraft
		FArenaVehicleLook& Buggy = Lights(EArenaONS_VehicleType::Dustrunner, FVector(86.0, 30.0, 7.0), 65.0); // ONSRV
		Buggy.BeamTexture = TEXT("VMVehicles-TX.RVGroup.RVprojector");
		Buggy.BeamOffset = FVector(90.0, 0.0, 7.0);
		Buggy.BeamScale = 0.3;
		FArenaVehicleLook& Transport = Lights(EArenaONS_VehicleType::Caravan, FVector(140.0, 45.0, 11.0), 100.0); // ONSPRV
		Transport.BeamTexture = TEXT("VMVehicles-TX.NEWprvGroup.PRVprojector");
		Transport.BeamOffset = FVector(145.0, 0.0, 11.0);
		Transport.BeamScale = 0.65;
		Buggy.BrakeLights = { FVector(-100.0, 23.0, 7.0), FVector(-100.0, -23.0, 7.0) };
		Transport.BrakeLights = { FVector(-173.0, 73.0, 30.0), FVector(-173.0, -73.0, 30.0) };
		Buggy.BrakeTexture = Transport.BrakeTexture = Flare;
		Buggy.BeamRotation = Transport.BeamRotation = FRotator(-1000.0 * 360.0 / 65536.0, 0.0, 0.0);
		return Out;
	}();
	return Looks.IsValidIndex(int32(Vehicle->GetVehicleType())) ? &Looks[int32(Vehicle->GetVehicleType())] : ReadVehicleLook(UArenaScriptEffects::GetClassOf(*Vehicle));
}

const UMeshComponent* ArenaUE2Looks::VehicleBodyOf(const AActor& Actor)
{
	if (const AUE2NetVehicle* Net = Cast<AUE2NetVehicle>(&Actor))
	{
		return Cast<UMeshComponent>(Net->GetBodyComponent());
	}
	const AArenaONS_Vehicle* Vehicle = Cast<AArenaONS_Vehicle>(&Actor);
	return Vehicle ? Vehicle->GetBodyMesh() : nullptr;
}

FTransform ArenaUE2Looks::VehicleFrameOf(const AActor& Actor)
{
	const UMeshComponent* Body = VehicleBodyOf(Actor);
	return Body ? FTransform(Body->GetComponentQuat(), Body->GetComponentLocation()) : FTransform(Actor.GetActorQuat(), Actor.GetActorLocation());
}

void ArenaUE2Looks::ForEachVehicle(UWorld* World, TFunctionRef<void(const AActor&)> Visit)
{
	for (TActorIterator<AArenaONS_Vehicle> It(World); It; ++It)
	{
		Visit(**It);
	}
	for (TActorIterator<AUE2NetVehicle> It(World); It; ++It)
	{
		Visit(**It);
	}
}

/** The properties that a map has saved of its LevelInfo, or null. */
static TSharedPtr<FJsonObject> FindLevelInfo(const TSharedPtr<FJsonObject>& Map)
{
	const TArray<TSharedPtr<FJsonValue>>* Actors = nullptr;
	if (Map.IsValid() && Map->TryGetArrayField(TEXT("actors"), Actors))
	{
		for (const TSharedPtr<FJsonValue>& V : *Actors)
		{
			const TSharedPtr<FJsonObject> Record = V.IsValid() ? V->AsObject() : nullptr;
			const TSharedPtr<FJsonObject>* Own = nullptr;
			if (Record.IsValid() && Record->GetStringField(TEXT("class")) == TEXT("LevelInfo") && Record->TryGetObjectField(TEXT("properties"), Own))
			{
				return *Own;
			}
		}
	}
	return nullptr;
}

bool ArenaUE2Looks::HasHeadlights(const TSharedPtr<FJsonObject>& Map)
{
	bool bUse = true;
	if (const TSharedPtr<FJsonObject> Level = FindLevelInfo(Map))
	{
		Level->TryGetBoolField(TEXT("bUseHeadlights"), bUse);
	}
	return bUse;
}

void ArenaUE2Looks::ReadDustColors(const TSharedPtr<FJsonObject>& Map, FColor& OutDust, FColor& OutWater)
{
	const TSharedPtr<FJsonObject> Level = FindLevelInfo(Map);
	const auto Read = [&Level](const TCHAR* Name, FColor& Out)
	{
		const TSharedPtr<FJsonObject>* Color = nullptr;
		if (Level && Level->TryGetObjectField(Name, Color))
		{
			Out = FColor(uint8((*Color)->GetIntegerField(TEXT("R"))), uint8((*Color)->GetIntegerField(TEXT("G"))), uint8((*Color)->GetIntegerField(TEXT("B"))));
		}
	};
	Read(TEXT("DustColor"), OutDust);
	Read(TEXT("WaterDustColor"), OutWater);
}
