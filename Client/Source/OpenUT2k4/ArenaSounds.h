#pragma once

#include "CoreMinimal.h"

class USoundAttenuation;
class USoundBase;
struct FSoundAttenuationSettings;

/**
 * How loud UT2004 plays a sound, and what of it is heard farther away (Actor.PlaySound, Actor.AmbientSound). Measured from
 * recordings of what the game sends to the sound card, with the settings it comes with (SoundVolume 0.3, AmbientVolume 0.5,
 * Rolloff 0.5):
 *
 *   volume      a sound gets louder in step with its volume up to 2, and no further: volume 1 is half of what it can have. A loop
 *               (AmbientSound) has SoundVolume / 255 of half of what volume 1 gives, also that of an AmbientSound actor.
 *   distance    within its radius R a sound is as loud as it can be; farther away it is R / (R + 0.5 (distance - R)) of that, and
 *               never ends. A loop does, at 25 (SoundRadius + 1) units.
 *   walls       with the level's own geometry or its terrain in the way R counts 0.35 of what it is. Static meshes and movers
 *               hide nothing, and nothing is muffled. What stands in the level's solid space is not heard at all (some map
 *               makers have left sounds there).
 *   direction   see ArenaAudioPanner. What is at the listener's own place sounds like something straight ahead.
 *   one's own   what the one we look through plays, or what belongs to it (its gun: Actor.Owner), is as loud as right beside it and
 *               sounds like something straight ahead, in any view, if it is sent without bAttenuate. That is what PlayOwnedSound
 *               does unless it is told otherwise, and PlaySound does not: a shot is heard so, one's own steps from one's feet. And
 *               so is what these two hum.
 *   animations  a sound that an animation brings along (AnimNotify_Sound) counts twice its volume, and the actor's own values
 *               play no part.
 *   slots       an actor sends a sound through one of its slots (ESoundSlot). The next one through the same slot ends it, or is not
 *               heard itself if the one before was sent with bNoOverride. Now and then it doesn't find the one before, and both go
 *               on: with a chance of 1 in 3 for the first of a series, 1 in 4 for the second, 1 in 5 for the third and so on, so
 *               that a gun soon plays one shot at a time. That is what comes out if every sound that finds its slot empty, or not
 *               at all, stands at a random place of a list, the others take over the place of the one they end, and each looks for
 *               its slot only as far as its own place. (Within the first 0.1 s it is rarer.) Any number of sounds goes through
 *               SLOT_None, and a sound outlives its actor.
 *
 * Here volume 1 is a volume of 1 too. The overall level is the business of ArenaAudioOutput and the player's settings.
 */
namespace ArenaSounds
{
	/** Actor.TransientSoundVolume and TransientSoundRadius. */
	constexpr float DefaultVolume = 0.3f, DefaultRadius = 300.f;
	constexpr float MaxVolume = 2.f;
	/** What the engine is to be told for a volume of 1: it gives each speaker half of what is in the middle, UT2004 0.593. */
	constexpr float Level = 0.593f / 0.5f;
	/** The same for a loop with SoundVolume 255. */
	constexpr float LoopVolume = 0.5f * Level;

	/** Radius in units of UE2. */
	OPENUT2K4_API USoundAttenuation* GetFalloff(float Radius);
	/** The same for a loop, which ends. */
	OPENUT2K4_API FSoundAttenuationSettings MakeLoopFalloff(float SoundRadius, bool bHidden);
	inline float GetLoopEnd(float SoundRadius) { return 25.f * (SoundRadius + 1.f); }
	/** Whether the level itself is between that place and the one who listens. False farther away than Within (units of UE2). */
	OPENUT2K4_API bool IsHidden(const UWorld* World, const FVector& From, float Within = TNumericLimits<float>::Max());

	/** Whether that place is in the solid space of the level, and not just at a surface. */
	OPENUT2K4_API bool IsInGround(const UWorld* World, const FVector& At);

	/** What an actor hums: Actor.AmbientSound, SoundRadius, SoundVolume and SoundPitch. */
	struct FHum
	{
		FString Sound;
		float Radius = 64.f;
		uint8 Volume = 128;
		uint8 Pitch = 64;
		/** How much louder than an ordinary actor's (FUE2NetScriptVisuals::GetHum: the guns of vehicles). */
		float Gain = 1.f;
		/** It is that of the one we look through, or of its gun; unset: if that is the actor it is fastened to. */
		TOptional<bool> bOurs;

		bool operator==(const FHum& Other) const
		{
			return Sound == Other.Sound && Radius == Other.Radius && Volume == Other.Volume && Pitch == Other.Pitch && Gain == Other.Gain && bOurs == Other.bOurs;
		}
	};

	/**
	 * A loop begins with its sample, and runs on where nobody hears it (measured). The engine gives up one that is out of earshot and begins it anew
	 * when it comes back: these keep where in its sample it is. Component: UAudioComponent::GetAudioComponentID.
	 */
	OPENUT2K4_API void StartLoop(uint64 Component, double Rate);
	/** So many seconds have passed since it was told last; it goes on with that pitch. */
	OPENUT2K4_API void RunLoop(uint64 Component, double Seconds, double Rate);
	OPENUT2K4_API void EndLoop(uint64 Component);
	/** The engine begins to play it (audio thread): so many seconds into its sample. 0 for all other sounds. */
	OPENUT2K4_API double TakeLoop(uint64 Component);

	/** Actor.ESoundSlot. */
	enum class ESlot : uint8 { None, Misc, Pain, Interact, Ambient, Talk, Interface };

	/** Who sends a sound, and through which slot. */
	struct FVoice
	{
		FVoice() = default;
		OPENUT2K4_API FVoice(const UObject* InActor, ESlot InSlot, bool bInNoOverride = false);
		/** Of an actor that is none of ours: a number that no other one has. */
		FVoice(uint64 InActor, ESlot InSlot, bool bInNoOverride) : Actor(InActor), Slot(InSlot), bNoOverride(bInNoOverride) {}

		uint64 Actor = 0;
		ESlot Slot = ESlot::None;
		bool bNoOverride = false;
	};
	/** What the numbers of such actors begin with: the objects of the scripts, the actors of a server. */
	constexpr uint64 ScriptActor = 1ull << 63, ServerActor = 1ull << 62;

	/** Actor.PlaySound (its default volume is DefaultVolume). bCentred: it is the sound of the one we look through. */
	OPENUT2K4_API void Play(const UWorld* World, USoundBase* Sound, const FVector& Location, float Volume, float Radius = DefaultRadius, float Pitch = 1.f, bool bCentred = false,
		const FVoice& Voice = FVoice());
	/** AnimNotify_Sound with its values (Volume 1, Radius 0: it has none). */
	OPENUT2K4_API void PlayOfAnimation(const UWorld* World, USoundBase* Sound, const FVector& Location, float Volume, float Radius, bool bCentred = false);
}
