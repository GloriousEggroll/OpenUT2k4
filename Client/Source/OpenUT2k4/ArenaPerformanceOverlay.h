#pragma once

struct FArenaDraw;
class UWorld;

namespace ArenaPerformanceOverlay
{
	void Draw(const FArenaDraw& Canvas, const UWorld* World);
}
