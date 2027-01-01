#include "ArenaRoads.h"
#include "OpenUT2k4.h"
#include "ArenaContent.h"
#include "ArenaDamage.h"
#include "ArenaTriggers.h"
#include "ArenaUE2World.h"
#include "Algo/Reverse.h"
#include "CollisionQueryParams.h"
#include "Convert/ArenaConvPackage.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"

namespace ArenaRoadsLocal
{
	constexpr double Scale = ArenaUE2World::Scale;
	/** What cannot be driven. Jumps can: UT2004's vehicles take them as well (measured, like all of this, by the routes the original finds). */
	constexpr int32 NotForWheels = FArenaRoads::Fly | FArenaRoads::Swim | FArenaRoads::Ladder | FArenaRoads::Proscribed | FArenaRoads::PlayerOnly;
	constexpr int32 NotOnFoot = FArenaRoads::Fly | FArenaRoads::Proscribed;
	/** How far from the last point a goal may lie that no way leads into. */
	constexpr double Last = 1200.0;

	TMap<TWeakObjectPtr<const UWorld>, TUniquePtr<FArenaRoads>>& All()
	{
		static TMap<TWeakObjectPtr<const UWorld>, TUniquePtr<FArenaRoads>> Them;
		return Them;
	}
}
using namespace ArenaRoadsLocal;

bool FArenaRoads::FPoint::IsBlocked() const
{
	const AArenaBlockedPath* const It = Gate.Get();
	return It ? It->IsBlocked() : bBlocked;
}

const FArenaRoads* FArenaRoads::Get(const UWorld* World)
{
	const TUniquePtr<FArenaRoads>* const Its = All().Find(World);
	return Its ? Its->Get() : nullptr;
}

FString FArenaRoads::FindMapFile(const FString& Map)
{
	const FString Install = ArenaContent::FindUT2004Install(), Custom = ArenaContent::GetUserContentDir();
	const auto FileIn = [&Map](const FString& Folder)
	{
		// (whichever way its name is written)
		TArray<FString> Files;
		if (!Folder.IsEmpty())
		{
			IFileManager::Get().FindFilesRecursive(Files, *Folder, TEXT("*.ut2"), true, false);
		}
		const FString* const It = Files.FindByPredicate([&Map](const FString& File) { return FPaths::GetBaseFilename(File).Equals(Map, ESearchCase::IgnoreCase); });
		return It ? *It : FString();
	};
	const FString File = Install.IsEmpty() ? FString() : FileIn(Install / TEXT("Maps"));
	return File.IsEmpty() ? FileIn(Custom) : File;
}

void FArenaRoads::Load(const UWorld* World, const FString& Map, TArray<FPoint>&& Points)
{
	for (auto It = All().CreateIterator(); It; ++It)
	{
		if (!It.Key().IsValid() || It.Key() == World)
		{
			It.RemoveCurrent();
		}
	}
	const FString Install = ArenaContent::FindUT2004Install(), File = Points.Num() ? FindMapFile(Map) : FString();
	if (File.IsEmpty())
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("Roads: no file of %s: vehicles go by the ways of those on foot"), *Map);
		return;
	}
	const double Began = FPlatformTime::Seconds();
	TUniquePtr<FArenaRoads> New = MakeUnique<FArenaRoads>();
	New->Points = MoveTemp(Points);
	for (int32 i = 0; i < New->Points.Num(); ++i)
	{
		New->Names.Add(New->Points[i].Name.ToLower(), i);
	}
	FConvPackageManager Packages(Install.IsEmpty() ? FPaths::GetPath(File) : Install);
	FConvPackage* const Its = Packages.OpenFile(File);
	int32 Count = 0;
	for (int32 i = 0; Its && i < Its->Exports.Num(); ++i)
	{
		FConvObject* const Spec = Its->ExportClassName(i) == TEXT("ReachSpec") ? Its->GetObject(i) : nullptr;
		const FConvProp* const Start = Spec ? Spec->Prop(TEXT("Start")) : nullptr;
		const FConvProp* const End = Spec ? Spec->Prop(TEXT("End")) : nullptr;
		const int32 From = Start && Start->IsRef() ? New->Find(Start->Ref.Name()) : INDEX_NONE, To = End && End->IsRef() ? New->Find(End->Ref.Name()) : INDEX_NONE;
		if (From == INDEX_NONE || To == INDEX_NONE)
		{
			continue;
		}
		const auto Number = [Spec](const TCHAR* Name)
		{
			const FConvProp* const It = Spec->Prop(Name);
			return It ? It->Int() : 0;
		};
		FWay& Way = New->Points[From].Ways.AddDefaulted_GetRef();
		Way.To = To;
		Way.Distance = Number(TEXT("Distance"));
		Way.Radius = float(Number(TEXT("CollisionRadius")));
		Way.Height = float(Number(TEXT("CollisionHeight")));
		Way.How = Number(TEXT("reachFlags"));
		++Count;
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Roads: %d ways between %d points of %s, read in %.0f ms"), Count, New->Points.Num(), *Map, (FPlatformTime::Seconds() - Began) * 1000.0);
	if (Count > 0)
	{
		All().Add(World, MoveTemp(New));
	}
}

int32 FArenaRoads::Find(const FString& Name) const
{
	const int32* const It = Names.Find(Name.ToLower());
	return It ? *It : INDEX_NONE;
}

int32 FArenaRoads::FindAt(const FVector& Place, double Within) const
{
	int32 Best = INDEX_NONE;
	double Nearest = FMath::Square(Within);
	for (int32 i = 0; i < Points.Num(); ++i)
	{
		if (const double Far = FVector::DistSquared(Points[i].Location, Place); Far < Nearest)
		{
			Nearest = Far;
			Best = i;
		}
	}
	return Best;
}

bool FArenaRoads::HasReached(const FVector& Where, const FBody& Body, int32 Goal) const
{
	const FPoint* const It = GetPoint(Goal);
	return It && FVector::Dist2D(Where, It->Location) < (Body.Radius + It->Radius) * Scale && FMath::Abs(Where.Z - It->Location.Z) < (Body.Height + It->Height) * Scale;
}

bool FArenaRoads::FindWay(const AActor& Who, const FBody& Body, int32 Goal, const FVector& Place, const AActor* At, TArray<FVector>& Out) const
{
	Out.Reset();
	const UWorld* const World = Who.GetWorld();
	const FVector Here = Who.GetActorLocation(), There = GetPoint(Goal) ? Points[Goal].Location : Place;
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaRoads), false, &Who);
	if (At)
	{
		Query.AddIgnoredActor(At);
	}
	const FVector Up(0.0, 0.0, Body.Height * Scale);
	const auto Fits = [&Body](const FWay& Way) { return Way.Radius >= Body.Radius && Way.Height >= Body.Height && !(Way.How & (Body.bWalks ? NotOnFoot : NotForWheels)); };
	// (nothing in between, at the height of its middle and of its roof)
	const auto IsOpen = [&](const FVector& From, const FVector& To)
	{
		return ArenaDamage::IsFree(World, From, To, Query) && ArenaDamage::IsFree(World, From + Up, To + Up, Query);
	};
	// (a jump pad throws whoever comes to it: nobody goes on from there on foot)
	const auto Throws = [this](int32 Point) { return Points[Point].Class.Contains(TEXT("JumpPad")); };
	const auto IsNear = [](const FVector& A, const FVector& B, double Within) { return FVector::DistSquared(A, B) < FMath::Square(Within * Scale) && FMath::Abs(A.Z - B.Z) < 0.5 * FVector::Dist2D(A, B) + 200.0 * Scale; };
	if (IsNear(Here, There, Last) && IsOpen(Here, There))
	{
		Out.Add(There);
		return true;
	}

	TArray<double> Cost;
	TArray<int32> From;
	Cost.Init(TNumericLimits<double>::Max(), Points.Num());
	From.Init(INDEX_NONE, Points.Num());
	struct FOpen
	{
		double Cost;
		int32 Point;
		bool operator<(const FOpen& Other) const { return Cost < Other.Cost; }
	};
	TArray<FOpen> Open;
	{
		TArray<FOpen> Near;
		for (int32 i = 0; i < Points.Num(); ++i)
		{
			if (!Points[i].IsBlocked() && !Throws(i) && Points[i].Ways.ContainsByPredicate(Fits))
			{
				Near.Add({ FVector::Dist(Here, Points[i].Location) / Scale, i });
			}
		}
		Near.Sort();
		// (however far that is: one who has left the roads goes back to the nearest of them)
		for (int32 i = 0; i < FMath::Min(Near.Num(), 24) && Open.Num() < 6; ++i)
		{
			if (IsOpen(Here, Points[Near[i].Point].Location))
			{
				Cost[Near[i].Point] = Near[i].Cost;
				Open.HeapPush(Near[i]);
			}
		}
		if (Open.IsEmpty() && Near.Num())
		{
			Cost[Near[0].Point] = Near[0].Cost;
			Open.HeapPush(Near[0]);
		}
	}
	const int32 Starts = Open.Num();
	int32 End = INDEX_NONE, Seen = 0;
	while (Open.Num())
	{
		FOpen Now;
		Open.HeapPop(Now, EAllowShrinking::No);
		const FPoint& It = Points[Now.Point];
		++Seen;
		if (Now.Cost > Cost[Now.Point])
		{
			continue;
		}
		// it is over where the goal itself is in reach, though no way of that width leads into it
		if (Now.Point == Goal || (!Throws(Now.Point) && IsNear(It.Location, There, Last) && IsOpen(It.Location + Up, There + Up)))
		{
			End = Now.Point;
			break;
		}
		for (const FWay& Way : It.Ways)
		{
			const FPoint& Next = Points[Way.To];
			if (const double Sum = Now.Cost + Way.Distance + Next.ExtraCost; Fits(Way) && Sum < Cost[Way.To] && !Next.IsBlocked())
			{
				Cost[Way.To] = Sum;
				From[Way.To] = Now.Point;
				Open.HeapPush({ Sum, Way.To });
			}
		}
	}
	if (End == INDEX_NONE)
	{
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("Roads: none for %s (%.0f wide, %.0f high) from %s to %s %s: %d points to start from, %d seen"), *Who.GetName(), Body.Radius, Body.Height, *(Here / Scale).ToCompactString(),
			GetPoint(Goal) ? *Points[Goal].Name : TEXT("a place"), *(There / Scale).ToCompactString(), Starts, Seen);
		if (UE_LOG_ACTIVE(LogOpenUT2k4, VeryVerbose))
		{
			// what keeps it in
			for (int32 i = 0; i < Points.Num(); ++i)
			{
				for (const FWay& Way : Points[i].Ways)
				{
					if (Cost[i] < TNumericLimits<double>::Max() && Cost[Way.To] == TNumericLimits<double>::Max())
					{
						UE_LOG(LogOpenUT2k4, VeryVerbose, TEXT("Roads: %s to %s: %.0f wide, %.0f high, flags %d%s"), *Points[i].Name, *Points[Way.To].Name, Way.Radius, Way.Height, Way.How, Points[Way.To].IsBlocked() ? TEXT(", blocked") : TEXT(""));
					}
				}
			}
		}
		return false;
	}
	if (End != Goal)
	{
		Out.Add(There);
	}
	for (int32 i = End; i != INDEX_NONE; i = From[i])
	{
		Out.Add(Points[i].Location);
	}
	Algo::Reverse(Out);
	return true;
}
