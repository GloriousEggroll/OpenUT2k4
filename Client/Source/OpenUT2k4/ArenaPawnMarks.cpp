#include "ArenaPawnMarks.h"

#if OPENUT2K4_USCRIPT_ENABLED

#include "ArenaDamage.h"
#include "ArenaScriptCanvas.h"
#include "ArenaUE2World.h"
#include "UScript/UScriptBridge.h"
#include "UScript/UScriptRuntime.h"
#include "CollisionQueryParams.h"
#include "Engine/Canvas.h"
#include "GameFramework/PlayerController.h"

namespace ArenaPawnMarks
{
	constexpr double Unit = ArenaUE2World::Scale;
	constexpr uint8 STY_Alpha = 5;
	constexpr double LineHeight = 14.0;

	const FColor White(255, 255, 255), LinkGreen(0, 255, 0);
	const FColor TeamColors[] = { FColor(255, 63, 63), FColor(63, 89, 255) };

	/** Where the player looks from, and how large things are on the screen. */
	class FView
	{
	public:
		explicit FView(FArenaScriptCanvas& InCanvas)
			: Canvas(InCanvas), Width(InCanvas.Canvas->SizeX), Height(InCanvas.Canvas->SizeY)
		{
			FUSVector At;
			FUSRotator Turn;
			Canvas.GetCamera(At, Turn);
			const FRotator Look = USUnits::FromUE2(Turn);
			Eye = USUnits::FromUE2(At);
			Ahead = Look.Vector();
			// (UT2004 counts the width of a 4:3 screen of that height)
			const FVector Middle = Eye + Ahead * 1000.0;
			const double Focal = 2.0 * (Find(Middle).Y - Find(Middle + FRotationMatrix(Look).GetScaledAxis(EAxis::Z) * 500.0).Y);
			Tangent = Focal > 0.0 ? Height * (2.0 / 3.0) / Focal : 1.0;
		}

		FVector2D Find(const FVector& Place) const
		{
			const FUSVector At = Canvas.WorldToScreen(USUnits::ToUE2(Place));
			return FVector2D(At.X, At.Y);
		}
		/** How far beyond the plane at which the picture begins, in units. */
		double GetDepth(const FVector& Place) const { return FVector::DotProduct(Place - Eye, Ahead) / Unit - 10.0; }
		/** What UT2004 takes for the distance: it shrinks as one zooms in, and grows no further beyond a FOV of 85 degrees. */
		double GetDistance(double Depth) const { return FMath::Min(Tangent, FMath::Tan(FMath::DegreesToRadians(42.5))) * Depth; }
		/** Whether something of a mark at that place may be on the screen. */
		bool IsNear(const FVector2D& At) const
		{
			constexpr double Margin = 100.0;
			return At.X > -Margin && At.Y > -Margin && At.X < Width + Margin && At.Y < Height + Margin;
		}

		FArenaScriptCanvas& Canvas;
		FVector Eye;

	private:
		double Width, Height, Tangent = 1.0;
		FVector Ahead;
	};

	/** PlayerReplicationInfo.Team.TeamIndex; -1: none. */
	int32 TeamOf(FUSObject* Info)
	{
		const FUSEngineProps& P = USProps();
		FUSObject* const Team = Info ? P.PRITeam.Get<FUSObject*>(Info) : nullptr;
		return Team ? P.TeamIndex.Get<int32>(Team, -1) : -1;
	}

	/** "Name [ALPHA]" (PlayerReplicationInfo.GetNameCallSign). */
	FString NameOf(FUSObject* Info)
	{
		FUSFunction* const Function = USVM::FindFunction(Info, TEXT("GetNameCallSign"));
		if (!Function)
		{
			return USProps().PlayerName.Get<FString>(Info);
		}
		FUSParms Parms(Function);
		Parms.Call(Info);
		return Parms.ReturnStr();
	}

	/** Pawn.EyePosition: how far its eyes are from its place (cm). */
	FVector EyesOf(FUSObject* Pawn)
	{
		FUSFunction* const Function = USVM::FindFunction(Pawn, TEXT("EyePosition"));
		if (!Function)
		{
			return FVector::ZeroVector;
		}
		FUSParms Parms(Function);
		Parms.Call(Pawn);
		const uint8* const Value = Parms.ReturnAddr();
		return Value ? USUnits::FromUE2(*reinterpret_cast<const FUSVector*>(Value)) : FVector::ZeroVector;
	}

	bool IsGone(const FUSObject* O) { return !O || !O->Data || O->IsPendingKill(); }
}

void ArenaPawnMarks::Draw(FArenaScriptCanvas& Canvas, FUSObject& PC, TConstArrayView<FPawn> Pawns, TFunctionRef<void(const FPawn&)> MarkItself)
{
	if (!Canvas.Canvas || !Canvas.PC || Pawns.IsEmpty())
	{
		return;
	}
	const FUSEngineProps& P = USProps();
	FUSRuntime& RT = FUSRuntime::Get();
	const FUSClass* const Vehicle = RT.FindClass(TEXT("Engine.Vehicle"));
	const FView View(Canvas);

	// ---- who looks, and from where (Controller.LineOfSightTo) ----
	const auto PlaceOf = [&](FUSObject* O)
	{
		const FPawn* const Shown = Pawns.FindByPredicate([O](const FPawn& It) { return It.Object == O; });
		return Shown ? Shown->Place : USUnits::FromUE2(P.Location.Get<FUSVector>(O));
	};
	FUSObject* Own = P.ControllerPawn.Get<FUSObject*>(&PC);
	Own = IsGone(Own) ? nullptr : Own;
	FUSObject* const Watched = USValues::Read<FUSObject*>(&PC, TEXT("ViewTarget"));
	const FVector From = Own ? PlaceOf(Own) : IsGone(Watched) || Watched == &PC ? View.Eye : PlaceOf(Watched);
	const FVector Eye = Own ? From + EyesOf(Own) : From;
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaPawnMarks), true);
	const auto HeightOf = [&P](FUSObject* O)
	{
		const double Height = P.CollisionHeight.Get<float>(O);
		return P.bIsCrouched.Get<uint32>(O, 0u) ? FMath::Min<double>(Height, P.CrouchHeight.Get<float>(O)) : Height;
	};
	const auto Sees = [&](const FPawn& It)
	{
		return ArenaDamage::SeesPawn(Eye, From, It.Place, P.CollisionRadius.Get<float>(It.Object) * Unit, HeightOf(It.Object) * Unit,
			[&](const FVector& A, const FVector& B) { return ArenaDamage::IsFree(Canvas.PC->GetWorld(), A, B, Query); });
	};

	// ---- whom he sees marked: his own team, or both if he only watches ----
	FUSObject* const Info = P.ControllerPRI.Get<FUSObject*>(&PC);
	const int32 OwnTeam = TeamOf(Info);
	const bool bWatches = Info && P.bOnlySpectator.Get<uint32>(Info, 0u) != 0;
	const double Far = bWatches && USValues::Read<uint32>(&PC, TEXT("bHideSpectatorBeacons"), 0u) ? 0.0 : USValues::Read<float>(&PC, TEXT("TeamBeaconMaxDist"), 0.f);
	const double Near = FMath::Max(1.0, double(USValues::Read<float>(&PC, TEXT("TeamBeaconPlayerInfoMaxDist"), 0.f)));
	// (it hides more than its name says from a player: everything that vehicles and seats carry themselves. From who only watches, nothing)
	const bool bVehicles = bWatches || !USValues::Read<uint32>(&PC, TEXT("bHideVehicleNoEntryIndicator"), 0u);
	const bool bSigns = !bWatches && OwnTeam >= 0;
	FUSObject* const Triangle = USValues::Read<FUSObject*>(&PC, TEXT("TeamBeaconTexture"));
	FUSObject* const LinkTriangle = USValues::Read<FUSObject*>(&PC, TEXT("LinkBeaconTexture"));

	const auto DrawAll = [&Canvas](FUSObject* Texture, double X, double Y, double Width, double Height, const FColor& Color)
	{
		int32 U = 0, V = 0;
		if (Texture && Canvas.MaterialSize(Texture, U, V))
		{
			Canvas.DrawTile(Texture, float(X), float(Y), float(Width), float(Height), 0.f, 0.f, float(U), float(V), Color, STY_Alpha);
		}
	};
	struct FText
	{
		FString Text;
		FVector2D Place;
		FColor Color;
	};
	TArray<FText> Names;

	// who is to be seen in a vehicle marks himself: it does so for the others
	TSet<const FUSObject*> Manned;
	for (const FPawn& It : Pawns)
	{
		if (const FUSObject* const In = IsGone(It.Object) ? nullptr : P.DrivenVehicle.Get<FUSObject*>(It.Object))
		{
			Manned.Add(In);
		}
	}

	for (const FPawn& It : Pawns)
	{
		FUSObject* const O = It.Object;
		if (IsGone(O)) // (a script that marks one may destroy others)
		{
			continue;
		}
		const double Depth = View.GetDepth(It.Place), Distance = View.GetDistance(Depth), Height = HeightOf(O);
		if (Depth <= -10.0)
		{
			continue;
		}
		if (P.bScriptPostRender.Get<uint32>(O, 0u))
		{
			if (Sees(It))
			{
				MarkItself(It);
			}
			continue;
		}
		FUSObject* const In = P.DrivenVehicle.Get<FUSObject*>(O);
		if (!It.bAlive || P.bNoTeamBeacon.Get<uint32>(O, 0u) || O == Own || (In && In == Own))
		{
			continue;
		}
		FUSObject* const Its = P.PawnPRI.Get<FUSObject*>(IsGone(In) ? O : In);
		const int32 Team = TeamOf(Its);
		const bool bMarksPlayer = Far > 0.0 && Team >= 0 && (bWatches || Team == OwnTeam);
		const FColor& TeamColor = TeamColors[Team == 1 ? 1 : 0];
		const bool bVehicle = Vehicle && O->Class->IsChildOf(Vehicle);
		if (bVehicle && !bVehicles)
		{
			continue;
		}

		if (FUSObject* const Fill = bVehicle ? P.VehicleBeacon.Get<FUSObject*>(O) : nullptr)
		{
			const int32 VehicleTeam = P.VehicleTeam.Get<uint8>(O, 255);
			if (bWatches || (OwnTeam >= 0 && VehicleTeam == OwnTeam))
			{
				const double Radius = FMath::Max(1.0, double(P.CollisionRadius.Get<float>(O)));
				const double Closeness = Far > 0.0 ? FMath::Clamp(1.0 - Distance / Far, 0.7, 1.0) : 0.0;
				const double Size = 96.0 * FMath::Square(Closeness) * FMath::Max(1.0 / 3.0, 1.0 - Distance / (10.0 * Radius)) * FMath::Min(1.0, 2.0 * (1.0 - Distance / 18000.0));
				const FVector2D At = View.Find(It.Place + FVector(0.0, 0.0, 1.75 * Height * Unit));
				if (Size <= 0.0 || !View.IsNear(At) || !Sees(It))
				{
					continue;
				}
				// a driver whom one can't see
				if (bMarksPlayer && !Manned.Contains(O))
				{
					const FVector2D Corner(At.X - 1.5 * Size, At.Y - Size);
					DrawAll(Triangle, Corner.X, Corner.Y, Size, Size, TeamColor);
					if (Distance < 2.0 * Near)
					{
						Names.Add({ NameOf(Its), Corner - FVector2D(0.0, LineHeight), TeamColor });
					}
				}
				// (with more health than its class has at most the bar goes on beyond its frame, as in UT2004)
				const double Share = FMath::Max(0.0, double(P.Health.Get<int32>(O)) / FMath::Max(1.0, double(P.HealthMax.Get<float>(O))));
				const FColor Color(uint8(255.0 * FMath::Clamp(2.0 - 2.0 * Share, 0.0, 1.0)), uint8(255.0 * FMath::Min(1.0, 2.0 * Share)), 0);
				DrawAll(P.VehicleBeaconBorder.Get<FUSObject*>(O), At.X - Size / 2.0, At.Y - Size / 2.0, Size, Size / 4.0, White);
				DrawAll(Fill, At.X - Size / 2.0, At.Y - Size / 2.0, Size * Share, Size / 4.0, Color);
			}
			else if (bSigns && P.bTeamLocked.Get<uint32>(O, 0u) && !P.bDriving.Get<uint32>(O, 0u) && Depth <= 2.0 * Near)
			{
				const FVector2D At = View.Find(It.Place);
				FUSObject* const Sign = P.VehicleNoEntry.Get<FUSObject*>(O);
				int32 U = 0, V = 0;
				if (Sign && Canvas.MaterialSize(Sign, U, V) && View.IsNear(At) && Sees(It))
				{
					const double Scale = FMath::Square(FMath::Max(0.55, 1.0 - Depth / (2.0 * Near)));
					DrawAll(Sign, At.X - U * Scale / 2.0, At.Y - V * Scale / 2.0, U * Scale, V * Scale, White);
				}
			}
			continue;
		}

		// ---- a player on foot, one who is to be seen in his vehicle, or the seat of a gunner who isn't ----
		if (!bMarksPlayer || Distance > Far || (bVehicle && Manned.Contains(O)))
		{
			continue;
		}
		const FVector2D At = View.Find(It.Place + FVector(0.0, 0.0, Height * FMath::Clamp(0.85 * (1.0 + Distance / Near), 1.1, 1.75) * Unit));
		FUSObject* const Texture = It.bLinkGun && LinkTriangle ? LinkTriangle : Triangle;
		int32 U = 0, V = 0;
		if (!Texture || !Canvas.MaterialSize(Texture, U, V) || !View.IsNear(At) || !Sees(It))
		{
			continue;
		}
		const double Scale = FMath::Clamp(0.28 * (1.0 - Distance / Far), 0.1, 0.25);
		const FVector2D Corner = At - FVector2D(U, V) * (Scale / 2.0);
		const FColor& Color = It.bLinkGun ? LinkGreen : TeamColor;
		DrawAll(Texture, Corner.X, Corner.Y, U * Scale, V * Scale, Color);
		if (Distance < Near)
		{
			Names.Add({ FString::Printf(TEXT("%s (%d)"), *NameOf(Its), P.Health.Get<int32>(O)), Corner - FVector2D(0.0, LineHeight), Color });
		}
	}

	if (FUSObject* const Font = Names.IsEmpty() ? nullptr : RT.FindObject(TEXT("UT2003Fonts.FontMono")))
	{
		for (const FText& It : Names)
		{
			Canvas.DrawText(Font, It.Text, float(It.Place.X), float(It.Place.Y), 1.f, 1.f, It.Color, STY_Alpha);
		}
	}
}

#endif // OPENUT2K4_USCRIPT_ENABLED
