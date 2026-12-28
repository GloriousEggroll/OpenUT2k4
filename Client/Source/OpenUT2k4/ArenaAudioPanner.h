#pragma once

#include "CoreMinimal.h"

/**
 * How loud a sound of the world is in each of two speakers, by the direction it comes from. The engine's own panning only
 * knows the direction on the plane and is up to 2 dB off UT2004's. Measured in the original (a sound 300 units away, in steps
 * of 15 degrees, recorded behind OpenAL Soft's stereo output); 1 is what a sound straight to the side has in its speaker:
 *
 * - On the plane: from 45 to 100 degrees to the side only the near speaker, in the middle 0.593 in each, straight
 *   behind 0.403 in each (the table in the .cpp).
 * - Above or below the plane by the angle e: cos(e) of that, and (1 - cos(e)) x 0.4875 in each speaker.
 *
 * Used when the game is heard in stereo (ArenaAudioOutput::IsStereo); with more speakers the engine distributes the sounds.
 * The engine finds the panner by its name: SpatializationPlugin in Config/DefaultEngine.ini.
 */
namespace ArenaAudioPanner
{
	/** Before the engine creates its audio device. */
	void OnModuleStartup();
	void OnModuleShutdown();

	/** Left and right. Direction: ahead, right, up (length 1; 0 at the listener's own place, which counts as ahead). */
	FVector2f GetGains(const FVector& Direction);
}
