#pragma once

#include "CoreMinimal.h"
#include "UObject/WeakObjectPtr.h"

class AArenaAmbientSound;
class AArenaCharacter;

/**
 * How long a dead body is there, and what becomes of it: UT2004's rules (XGame.xPawn and SkaarjPack.Monster, state Dying). It has
 * RagdollLifeSpan seconds, and no more than DeResTime + 3.5 once it has come to rest. Two seconds after its death, and then every
 * second, its timer asks whether anybody sees it: one that nobody sees is gone at once. With DeResTime or less left it dissolves,
 * which the code of its own class does (UArenaScriptEffects::Dissolve). The player it was keeps his as long as he looks at it.
 */
struct FArenaCorpse
{
	/** In every frame of a dead one. False: nothing is left of it. */
	bool Tick(AArenaCharacter& Body, float DeltaSeconds);
	bool IsDissolving() const { return bDissolves; }
	/** A bullet has struck it: it stays a little longer. */
	void Prolong()
	{
		if (!bDissolves && Life > 0.f && Life < DissolveTime + 2.f)
		{
			Life += 0.2f;
		}
	}
	/** What it glows with while it dissolves (Actor.AmbientGlow). */
	uint8 GetGlow() const { return Glow; }
	/** The player at this screen was that. */
	bool bOwn = false;

private:
	bool bBegun = false, bDissolves = false;
	/** Seconds it still has, those that it takes to dissolve, and those until its timer goes off. */
	float Life = 0.f, DissolveTime = 0.f, ToCheck = 0.f;
	uint8 Glow = 0;
	/** What is heard of it meanwhile. */
	TWeakObjectPtr<AArenaAmbientSound> Hum;

	void Dissolve(AArenaCharacter& Body);
};
