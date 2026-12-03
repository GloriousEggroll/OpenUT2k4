#include "ArenaPerformanceOverlay.h"

#include "ArenaHUD.h"
#include "ArenaUserSettings.h"
#include "Engine/World.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"

#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#include <pdh.h>
#include <pdhmsg.h>
#endif

namespace
{
#if PLATFORM_WINDOWS
	// Windows reports a counter per process and GPU engine. Use this process's busiest engine.
	class FWindowsGpuLoad
	{
	public:
		FWindowsGpuLoad()
			: ProcessPrefix(FString::Printf(TEXT("pid_%u_"), FPlatformProcess::GetCurrentProcessId()))
		{
			if (PdhOpenQueryW(nullptr, 0, &Query) != ERROR_SUCCESS ||
				PdhAddEnglishCounterW(Query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &Counter) != ERROR_SUCCESS)
			{
				return;
			}
			SampleReady = CreateEventW(nullptr, false, false, nullptr);
			bCollecting = SampleReady && PdhCollectQueryDataEx(Query, 1, SampleReady) == ERROR_SUCCESS;
		}

		~FWindowsGpuLoad()
		{
			if (Query)
			{
				PdhCloseQuery(Query);
			}
			if (SampleReady)
			{
				CloseHandle(SampleReady);
			}
		}

		TOptional<float> Read()
		{
			if (!bCollecting || WaitForSingleObject(SampleReady, 0) != WAIT_OBJECT_0)
			{
				return LastLoad;
			}

			DWORD Bytes = Buffer.Num() * sizeof(uint64);
			DWORD Count = 0;
			PDH_STATUS Status = PdhGetFormattedCounterArrayW(Counter, PDH_FMT_DOUBLE, &Bytes, &Count,
				reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(Buffer.GetData()));
			if (Status == PDH_MORE_DATA)
			{
				Buffer.SetNumUninitialized(FMath::DivideAndRoundUp(Bytes, DWORD(sizeof(uint64))));
				Bytes = Buffer.Num() * sizeof(uint64);
				Status = PdhGetFormattedCounterArrayW(Counter, PDH_FMT_DOUBLE, &Bytes, &Count,
					reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(Buffer.GetData()));
			}

			LastLoad.Reset();
			if (Status != ERROR_SUCCESS)
			{
				return LastLoad;
			}
			const auto* Items = reinterpret_cast<const PDH_FMT_COUNTERVALUE_ITEM_W*>(Buffer.GetData());
			for (DWORD Index = 0; Index < Count; ++Index)
			{
				const auto& Item = Items[Index];
				if ((Item.FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || Item.FmtValue.CStatus == PDH_CSTATUS_NEW_DATA) &&
					FCString::Strncmp(Item.szName, *ProcessPrefix, ProcessPrefix.Len()) == 0 &&
					FMath::IsFinite(Item.FmtValue.doubleValue))
				{
					const float Load = float(FMath::Clamp(Item.FmtValue.doubleValue, 0.0, 100.0));
					LastLoad = FMath::Max(LastLoad.Get(0.f), Load);
				}
			}
			return LastLoad;
		}

	private:
		FString ProcessPrefix;
		PDH_HQUERY Query = nullptr;
		PDH_HCOUNTER Counter = nullptr;
		HANDLE SampleReady = nullptr;
		bool bCollecting = false;
		TArray<uint64> Buffer;
		TOptional<float> LastLoad;
	};
#endif

	struct FPerformanceOverlay
	{
		static constexpr int32 Capacity = 8192;
		TWeakObjectPtr<const UWorld> MeasuredWorld;
		TArray<float> FrameTimes;
		TArray<float> SlowWindow;
		int32 NextSample = 0;
		int32 SampleCount = 0;
		uint64 LastFrame = 0;
		double LastDraw = 0.0;
		double NextRefresh = 0.0;
		FString Line;
#if PLATFORM_WINDOWS
		TUniquePtr<FWindowsGpuLoad> GpuLoad;
#endif

		void Reset()
		{
			NextSample = 0;
			SampleCount = 0;
			LastDraw = 0.0;
			NextRefresh = 0.0;
			Line.Reset();
		}

		void Refresh(double Now)
		{
			NextRefresh = Now + 0.5;
			double Total = 0.0;
			double Recent = 0.0;
			int32 RecentCount = 0;
			SlowWindow.Reset();
			for (int32 Index = 0; Index < SampleCount && Total < 5.0; ++Index)
			{
				const float Seconds = FrameTimes[(NextSample + Capacity - 1 - Index) % Capacity];
				if (Total < 0.5)
				{
					Recent += Seconds;
					++RecentCount;
				}
				Total += Seconds;
				SlowWindow.Add(Seconds);
			}

			const FString FPS = Recent > 0.0 ? FString::Printf(TEXT("%.1f"), RecentCount / Recent) : TEXT("--");
			FString Low = TEXT("--");
			if (SlowWindow.Num() >= 100)
			{
				SlowWindow.Sort(TGreater<float>());
				const int32 Count = FMath::DivideAndRoundUp(SlowWindow.Num(), 100);
				double SlowSeconds = 0.0;
				for (int32 Index = 0; Index < Count; ++Index)
				{
					SlowSeconds += SlowWindow[Index];
				}
				Low = FString::Printf(TEXT("%.1f"), Count / SlowSeconds);
			}

			FString GPU = TEXT("--");
#if PLATFORM_WINDOWS
			if (!GpuLoad)
			{
				GpuLoad = MakeUnique<FWindowsGpuLoad>();
			}
			if (const TOptional<float> Load = GpuLoad->Read(); Load.IsSet())
			{
				GPU = FString::Printf(TEXT("%.0f%%"), Load.GetValue());
			}
#endif
			const float CPU = FMath::Clamp(FPlatformTime::GetCPUTime().CPUTimePct, 0.f, 100.f);
			const double RAMGiB = FPlatformMemory::GetStats().UsedPhysical / (1024.0 * 1024.0 * 1024.0);
			Line = FString::Printf(TEXT("FPS %s   1%% Low %s   CPU %.0f%%   GPU %s   RAM %.2f GiB"),
				*FPS, *Low, CPU, *GPU, RAMGiB);
		}

		void Tick(const UWorld* World)
		{
			const double Now = FPlatformTime::Seconds();
			if (LastDraw > 0.0 && LastFrame == GFrameCounter && MeasuredWorld.Get() == World)
			{
				return;
			}
			if (LastFrame + 1 != GFrameCounter || MeasuredWorld.Get() != World)
			{
				Reset();
				MeasuredWorld = World;
			}
			if (LastDraw > 0.0 && Now > LastDraw)
			{
				if (FrameTimes.IsEmpty())
				{
					FrameTimes.SetNumUninitialized(Capacity);
				}
				FrameTimes[NextSample] = float(Now - LastDraw);
				NextSample = (NextSample + 1) % Capacity;
				SampleCount = FMath::Min(SampleCount + 1, Capacity);
			}
			LastDraw = Now;
			LastFrame = GFrameCounter;
			if (Now >= NextRefresh)
			{
				Refresh(Now);
			}
		}
	};
}

void ArenaPerformanceOverlay::Draw(const FArenaDraw& D, const UWorld* World)
{
	static FPerformanceOverlay Overlay;
	if (!UArenaUserSettings::Get()->bShowPerformanceOverlay)
	{
		if (Overlay.LastDraw > 0.0)
		{
			Overlay.Reset();
#if PLATFORM_WINDOWS
			Overlay.GpuLoad.Reset();
#endif
		}
		return;
	}

	Overlay.Tick(World);
	const float Margin = D.S(22.f);
	const float Padding = D.S(10.f);
	float FontSize = FMath::Max(11.f, D.S(18.f));
	FVector2D TextSize = D.TextSize(Overlay.Line, FontSize);
	const float Available = FMath::Max(1.f, D.W() - 2.f * (Margin + Padding));
	if (TextSize.X > Available)
	{
		FontSize *= Available / TextSize.X;
		TextSize = D.TextSize(Overlay.Line, FontSize);
	}
	const float X = D.W() - Margin - TextSize.X - Padding * 2.f;
	D.Rect(X, Margin, TextSize.X + Padding * 2.f, TextSize.Y + Padding, FLinearColor(0.01f, 0.025f, 0.05f, 0.86f));
	D.Text(Overlay.Line, X + Padding, Margin + Padding * 0.5f, FLinearColor::White, FontSize);
}
