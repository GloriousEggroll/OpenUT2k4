#include "ArenaSounds.h"

#include "ArenaAudioOutput.h"
#include "ArenaUE2World.h"
#include "ArenaWorldZones.h"
#include "OpenUT2k4.h"
#include "Components/AudioComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundAttenuation.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectArray.h"

namespace ArenaSoundsLocal
{
	constexpr double Rolloff = 0.5;
	/** Of the radius, for what is behind a wall. */
	constexpr float Behind = 0.35f;
	/** What is quieter than this is not heard any more (-40 dB). */
	constexpr double Quietest = 0.01;
	/** What is nearer to the listener than this (units) has no direction. */
	constexpr double Here = 2.0;
	/** The radius of an animation's sound that has none (what the falloff that was measured near it comes closest to). */
	constexpr float LeastRadius = 30.f;

	/** A sound this young (seconds) hardly ever goes on beside the next one. */
	constexpr double Young = 0.1;

	/** What plays through a slot of an actor. */
	struct FHolder
	{
		TWeakObjectPtr<UAudioComponent> Sound;
		/** When it began (real seconds). */
		double Since = 0.0;
		/** Where it stands in the list that the next sound looks through, 0 to 1. */
		float Place = 0.f;
		bool bNoOverride = false;

		bool Plays() const { return Sound.IsValid() && Sound->IsPlaying(); }
	};

	TMap<TPair<uint64, uint8>, FHolder>& Slots()
	{
		static TMap<TPair<uint64, uint8>, FHolder> All;
		return All;
	}

	/** The next sound through that slot: its place in the list, or nothing if it isn't heard. */
	TOptional<float> TakeSlot(const TPair<uint64, uint8>& Slot, double Now)
	{
		const float Drawn = FMath::FRand();
		const FHolder* Before = Slots().Find(Slot);
		if (!Before || !Before->Plays())
		{
			return FMath::Min(Drawn, FMath::FRand());
		}
		if (Drawn < Before->Place * FMath::Min((Now - Before->Since) / Young, 1.0))
		{
			// (its place comes first: it does not find the one before)
			return Drawn;
		}
		if (Before->bNoOverride)
		{
			return {};
		}
		const float Place = Before->Place;
		Before->Sound->Stop();
		return Place;
	}

	void HoldSlot(const TPair<uint64, uint8>& Slot, const FHolder& Now)
	{
		static int32 Most = 64;
		if (Slots().Num() >= Most)
		{
			for (auto It = Slots().CreateIterator(); It; ++It)
			{
				if (!It->Value.Plays())
				{
					It.RemoveCurrent();
				}
			}
			Most = FMath::Max(64, 2 * Slots().Num());
		}
		Slots().Add(Slot, Now);
	}

	/** Where in its sample a loop was at some moment (seconds), and how fast it goes on. */
	struct FLoop
	{
		double Place = 0.0, Since = 0.0, Rate = 1.0;
		/** The engine has not begun to play it yet. */
		bool bNew = true;
	};
	/** So long the engine may take to begin with a new one, which starts with its sample all the same (seconds). */
	constexpr double LoopStarts = 0.25;
	FCriticalSection LoopsLock;

	TMap<uint64, FLoop>& Loops()
	{
		static TMap<uint64, FLoop> All;
		return All;
	}

	/** Radius and End in units of UE2. */
	FSoundAttenuationSettings MakeFalloff(double Radius, double End)
	{
		constexpr double S = ArenaUE2World::Scale;
		Radius = FMath::Max(Radius, 1.0);
		// (where nothing is left of it)
		const double Fades = FMath::Clamp(End - Radius, 1.0, Radius * (1.0 / Quietest - 1.0) / Rolloff);
		FSoundAttenuationSettings Out;
		Out.bAttenuate = true;
		Out.bSpatialize = true;
		Out.AttenuationShape = EAttenuationShape::Sphere;
		Out.AttenuationShapeExtents = FVector(Radius * S, 0.0, 0.0);
		Out.FalloffDistance = float(Fades * S);
		Out.DistanceAlgorithm = EAttenuationDistanceModel::Custom;
		FRichCurve& Curve = *Out.CustomAttenuationCurve.GetRichCurve();
		const double Last = Radius / (Radius + Rolloff * Fades);
		constexpr int32 Steps = 30;
		for (int32 i = 0; i <= Steps; ++i)
		{
			const double Loudness = FMath::Pow(Last, double(i) / Steps);
			Curve.SetKeyInterpMode(Curve.AddKey(float(FMath::Min(Radius * (1.0 / Loudness - 1.0) / Rolloff / Fades, 0.9999)), float(Loudness)), RCIM_Linear);
		}
		Curve.AddKey(1.f, 0.f);
		if (ArenaAudioOutput::IsStereo())
		{
			// (that is what the engine calls a panner of one's own: ArenaAudioPanner)
			Out.SpatializationAlgorithm = SPATIALIZATION_HRTF;
		}
		else
		{
			// The engine pans by the direction on the plane alone, UT2004 in space: the sound of one's own feet or weapon,
			// almost straight below the eyes, is in the middle there.
			Out.NonSpatializedRadiusStart = 150.f * float(S);
			Out.NonSpatializedRadiusEnd = 60.f * float(S);
			Out.NonSpatializedRadiusMode = ENonSpatializedRadiusSpeakerMapMode::Direct2D;
		}
		return Out;
	}
}

USoundAttenuation* ArenaSounds::GetFalloff(float Radius)
{
	static TMap<int32, TStrongObjectPtr<USoundAttenuation>> Cache;
	// (steps of 2 percent)
	const int32 Key = FMath::RoundToInt32(FMath::Loge(FMath::Clamp(Radius, 1.f, 1.0e6f)) * 50.f);
	TStrongObjectPtr<USoundAttenuation>& Found = Cache.FindOrAdd(Key);
	if (!Found.IsValid())
	{
		Found.Reset(NewObject<USoundAttenuation>(GetTransientPackage()));
		Found->Attenuation = ArenaSoundsLocal::MakeFalloff(FMath::Exp(Key / 50.0), TNumericLimits<float>::Max());
	}
	return Found.Get();
}

FSoundAttenuationSettings ArenaSounds::MakeLoopFalloff(float SoundRadius, bool bHidden)
{
	return ArenaSoundsLocal::MakeFalloff(SoundRadius * (bHidden ? ArenaSoundsLocal::Behind : 1.f), GetLoopEnd(SoundRadius));
}

bool ArenaSounds::IsHidden(const UWorld* World, const FVector& From, float Within)
{
	const APlayerController* Player = World ? World->GetFirstPlayerController() : nullptr;
	const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(World);
	if (!Player || !Zones)
	{
		return false;
	}
	FVector Ear, Front, Right;
	Player->GetAudioListenerPosition(Ear, Front, Right);
	return FVector::Dist(Ear, From) <= double(Within) * ArenaUE2World::Scale && Zones->IsBetween(Ear, From);
}

bool ArenaSounds::IsInGround(const UWorld* World, const FVector& At)
{
	const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(World);
	return Zones && Zones->HasBspTree() && Zones->IsInSolid(FBox::BuildAABB(At, FVector(4.0 * ArenaUE2World::Scale)));
}

void ArenaSounds::StartLoop(uint64 Component, double Rate)
{
	const FScopeLock Lock(&ArenaSoundsLocal::LoopsLock);
	ArenaSoundsLocal::Loops().Add(Component, { 0.0, FPlatformTime::Seconds(), Rate, true });
}

void ArenaSounds::RunLoop(uint64 Component, double Seconds, double Rate)
{
	const FScopeLock Lock(&ArenaSoundsLocal::LoopsLock);
	if (ArenaSoundsLocal::FLoop* const Its = ArenaSoundsLocal::Loops().Find(Component))
	{
		Its->Place += Seconds * Its->Rate;
		Its->Since = FPlatformTime::Seconds();
		Its->Rate = Rate;
	}
}

void ArenaSounds::EndLoop(uint64 Component)
{
	const FScopeLock Lock(&ArenaSoundsLocal::LoopsLock);
	ArenaSoundsLocal::Loops().Remove(Component);
}

double ArenaSounds::TakeLoop(uint64 Component)
{
	const FScopeLock Lock(&ArenaSoundsLocal::LoopsLock);
	ArenaSoundsLocal::FLoop* const Its = ArenaSoundsLocal::Loops().Find(Component);
	if (!Its)
	{
		return 0.0;
	}
	double At = Its->Place + (FPlatformTime::Seconds() - Its->Since) * Its->Rate;
	if (Its->bNew && At < ArenaSoundsLocal::LoopStarts)
	{
		Its->Place -= At;
		At = 0.0;
	}
	Its->bNew = false;
	return FMath::Max(At, 0.0);
}

ArenaSounds::FVoice::FVoice(const UObject* InActor, ESlot InSlot, bool bInNoOverride) : Slot(InSlot), bNoOverride(bInNoOverride)
{
	if (InActor)
	{
		// (the next object at the same place has another serial number)
		const int32 Index = int32(InActor->GetUniqueID());
		Actor = uint64(uint32(Index)) << 32 | uint32(GUObjectArray.AllocateSerialNumber(Index));
	}
}

void ArenaSounds::Play(const UWorld* World, USoundBase* Sound, const FVector& Location, float Volume, float Radius, float Pitch, bool bCentred, const FVoice& Voice)
{
	Volume = FMath::Min(Volume, MaxVolume);
	if (!World || !Sound || Volume <= 0.f || (!bCentred && IsInGround(World, Location)))
	{
		return;
	}
	const TPair<uint64, uint8> Slot(Voice.Actor, uint8(Voice.Slot));
	const bool bSlot = Voice.Actor != 0 && Voice.Slot != ESlot::None;
	const double Now = FPlatformTime::Seconds();
	const TOptional<float> Place = bSlot ? ArenaSoundsLocal::TakeSlot(Slot, Now) : TOptional<float>(0.f);
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("Sound: %s%s, volume %.2f, radius %.0f, pitch %.2f, slot %d of %llu"), *Sound->GetName(), Place ? TEXT("") : TEXT(" (its slot is taken)"), Volume, bCentred ? 0.f : Radius,
		Pitch, int32(Voice.Slot), Voice.Actor);
	if (!Place)
	{
		return;
	}
	Pitch = FMath::Clamp(Pitch, 0.5f, 2.f);
	if (!bCentred)
	{
		// (the engine takes what is exactly at the listener's place for something on the right)
		FVector Ear, Front, Right;
		const APlayerController* Player = World->GetFirstPlayerController();
		if (Player)
		{
			Player->GetAudioListenerPosition(Ear, Front, Right);
		}
		bCentred = Player && FVector::DistSquared(Ear, Location) < FMath::Square(ArenaSoundsLocal::Here * ArenaUE2World::Scale);
	}
	USoundAttenuation* Falloff = bCentred ? nullptr : GetFalloff(Radius * (IsHidden(World, Location) ? ArenaSoundsLocal::Behind : 1.f));
	if (bSlot)
	{
		// (only what can be stopped again needs a component)
		UAudioComponent* Playing = bCentred ? UGameplayStatics::SpawnSound2D(World, Sound, Volume * Level, Pitch)
			: UGameplayStatics::SpawnSoundAtLocation(World, Sound, Location, FRotator::ZeroRotator, Volume * Level, Pitch, 0.f, Falloff);
		ArenaSoundsLocal::HoldSlot(Slot, { Playing, Now, *Place, Voice.bNoOverride });
	}
	else if (bCentred)
	{
		UGameplayStatics::PlaySound2D(World, Sound, Volume * Level, Pitch);
	}
	else
	{
		UGameplayStatics::PlaySoundAtLocation(World, Sound, Location, FRotator::ZeroRotator, Volume * Level, Pitch, 0.f, Falloff);
	}
}

void ArenaSounds::PlayOfAnimation(const UWorld* World, USoundBase* Sound, const FVector& Location, float Volume, float Radius, bool bCentred)
{
	Play(World, Sound, Location, Volume * 2.f, FMath::Max(Radius, ArenaSoundsLocal::LeastRadius), 1.f, bCentred);
}
