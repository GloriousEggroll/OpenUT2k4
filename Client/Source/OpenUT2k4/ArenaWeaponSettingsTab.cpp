#include "ArenaWeaponSettingsTab.h"
#include "ArenaActorView.h"
#include "ArenaPickup.h"
#include "ArenaSPData.h"
#include "ArenaUE2World.h"
#include "ArenaWeaponPrefs.h"
#include "OpenUT2k4.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMeshActor.h"
#include "GameFramework/PlayerController.h"
#include "Net/UE2NetModWeapons.h"

using namespace ArenaGUI2K4;

namespace ArenaWeaponSettingsTabLocal
{
	FString L(const TCHAR* Key, const TCHAR* Fallback)
	{
		return Loc(TEXT("GUI2K4"), TEXT("UT2K4Tab_WeaponPref"), Key, Fallback);
	}

	/** Where a test holds the turning weapon. */
	TOptional<double> HeldYaw;

	/** XInterface.SpinnyWeap */
	struct FTurningWeapon
	{
		TWeakObjectPtr<AStaticMeshActor> Actor;
		FArenaActorView View;
		FString Shown;
		bool bThere = false;

		/** UT2K4Tab_WeaponPref.UpdateCurrentWeapon: what lies there to be picked up, or its classic model in the same size. */
		void Set(UWorld* World, const FString& Weapon, bool bClassic)
		{
			const FString Wanted = Weapon + (bClassic ? TEXT(" classic") : TEXT(""));
			if (Actor.IsValid() && Actor->GetWorld() == World && Shown == Wanted)
			{
				return;
			}
			if (!Actor.IsValid() || Actor->GetWorld() != World)
			{
				Actor = Cast<AStaticMeshActor>(FArenaActorView::Spawn(World, AStaticMeshActor::StaticClass()));
				if (!Actor.IsValid())
				{
					return;
				}
				Actor->GetStaticMeshComponent()->SetMobility(EComponentMobility::Movable);
				View.Light(*Actor->GetStaticMeshComponent());
			}
			Shown = Wanted;
			FArenaPickupItem Item;
			bThere = UE2NetModWeapons::ReadPickupItem(ArenaSP::GetStockValue(Weapon, TEXT("PickupClass")), Item, true);
			if (const FString Old = bThere && bClassic ? ArenaSP::GetStockValue(Weapon, TEXT("OldPickup")) : FString(); !Old.IsEmpty())
			{
				Item.Mesh = Old;
				Item.Skins.Reset();
			}
			bThere = bThere && Item.Dress(*Actor->GetStaticMeshComponent());
			Actor->SetActorScale3D(Item.Scale);
		}

		/** Yaw: as seen from the camera, 0: it points away. */
		void Draw(const FGUI& G, const FRect& R, double Yaw)
		{
			if (bThere && Actor.IsValid())
			{
				// SpinnyWeapOffset: 100 ahead, 1.5 to the right, 10 down; the camera looks along -X here
				Actor->SetActorRotation(FRotator(0.0, 180.0 + Yaw, 0.0));
				View.Draw(G, R, *Actor, FArenaActorView::Stage() + FVector(100.0, 1.5, 10.0) * ArenaUE2World::Scale, FRotator(0.f, 180.f, 0.f), 90.f);
			}
		}
	};

	struct FState
	{
		struct FEntry
		{
			ArenaWeaponPrefs::FWeapon Weapon;
			ArenaWeaponPrefs::FPrefs Prefs;
		};
		/** The best first. */
		TArray<FEntry> Weapons;
		ArenaWeaponPrefs::FCommon Common;
		int32 Selected = 0;
		uint32 Revision = 0;
		double Drawn = -1.0;
		double ShownSince = 0.0;
		FTurningWeapon Model;

		/** Reads it all, unless it is still as it was left here. */
		void Load()
		{
			if (Revision == ArenaWeaponPrefs::GetRevision() && Weapons.Num() > 0)
			{
				return;
			}
			const FString Before = Weapons.IsValidIndex(Selected) ? Weapons[Selected].Weapon.Class : FString();
			Weapons.Reset();
			for (const ArenaWeaponPrefs::FWeapon& W : ArenaWeaponPrefs::GetWeapons())
			{
				Weapons.Add({ W, ArenaWeaponPrefs::Get(W.Class) });
			}
			Common = ArenaWeaponPrefs::GetCommon();
			Selected = FMath::Max(0, Weapons.IndexOfByPredicate([&Before](const FEntry& E) { return E.Weapon.Class == Before; }));
			Revision = ArenaWeaponPrefs::GetRevision();
		}

		void Changed(const FEntry& E, bool bSave)
		{
			ArenaWeaponPrefs::Set(E.Weapon.Class, E.Prefs, bSave);
			Revision = ArenaWeaponPrefs::GetRevision();
		}

		void CommonChanged(bool bSave)
		{
			ArenaWeaponPrefs::SetCommon(Common, bSave);
			Revision = ArenaWeaponPrefs::GetRevision();
		}

		/** The selected weapon gets another place in the list; the priorities follow from the places (InternalOnSaveINI). */
		void Move(int32 To)
		{
			if (!Weapons.IsValidIndex(To) || !Weapons.IsValidIndex(Selected) || To == Selected)
			{
				return;
			}
			FEntry E = Weapons[Selected];
			Weapons.RemoveAt(Selected);
			Weapons.Insert(MoveTemp(E), To);
			Selected = To;
			for (int32 i = 0; i < Weapons.Num(); ++i)
			{
				const uint8 Priority = uint8(FMath::Clamp(Weapons.Num() - i - 1, 0, 255));
				if (Weapons[i].Prefs.Priority != Priority)
				{
					Weapons[i].Prefs.Priority = Priority;
					Changed(Weapons[i], true);
				}
			}
		}
	};

	FState& State()
	{
		static FState S;
		return S;
	}

	/** Its crosshair, or the one for all: what is chosen in the right half of the page. True when it has been changed; bOutSave: for good. */
	bool DrawCrosshairs(FGUI& G, const FRect& Section, ArenaWeaponPrefs::FCommon& Common, ArenaWeaponPrefs::FLook* Own, bool& bOutSave)
	{
		bool bChanged = false;
		bOutSave = false;
		// GUISectionBackground arranges its seven rows: LeftPadding and RightPadding 0.05, BottomPadding 0.3
		const FRect Area = Section.Inset(G.L(16.f) + 0.05f * Section.W, G.L(44.f), G.L(16.f) + 0.05f * Section.W, G.L(18.f) + 0.3f * Section.H);
		int32 Rows = 0;
		auto Row = [&]() { return FRect(Area.X, Area.Y + Area.H / 7.f * Rows++, Area.W, G.ScreenH() * 0.03f); };
		if (G.CheckBox(FGUI::Id(TEXT("WeaponOwnCrosshair")), Row(), L(TEXT("CustomWeaponCrosshair.Caption"), TEXT("Custom Weapon Crosshairs")), Common.bEachOwn,
			L(TEXT("CustomWeaponCrosshair.Hint"), TEXT("Enable this option to use weapon-specific crosshairs.")), 0.9f))
		{
			bChanged = bOutSave = true;
		}
		ArenaWeaponPrefs::FLook& Look = Common.bEachOwn && Own ? *Own : Common.Crosshair;
		TArray<FString> Names;
		for (const ArenaWeaponPrefs::FCrosshair& C : ArenaWeaponPrefs::GetCrosshairs())
		{
			Names.Add(C.Name);
		}
		Names.Add(L(TEXT("HiddenText"), TEXT("Hidden")));
		if (G.Combo(FGUI::Id(TEXT("WeaponCrosshair")), Row(), L(TEXT("GameCrossHair.Caption"), TEXT("Crosshair")), Look.Index, Names,
			L(TEXT("GameCrossHair.Hint"), TEXT("Please select your crosshair!")), 0.3f))
		{
			bChanged = bOutSave = true;
			if (Look.Color.DWColor() == 0)
			{
				Look.Color = FColor::White; // (a hidden crosshair is stored without a colour: it would stay invisible)
			}
		}
		const FString ColorHint = L(TEXT("GameHudCrossHairR.Hint"), TEXT("Changes the color of your crosshair."));
		const struct { const TCHAR* Id; FString Caption; FString Hint; uint8* Value; } Channels[] = {
			{ TEXT("WeaponCrosshairR"), L(TEXT("GameHudCrossHairR.Caption"), TEXT("Red:")), ColorHint, &Look.Color.R },
			{ TEXT("WeaponCrosshairG"), L(TEXT("GameHudCrossHairG.Caption"), TEXT("Green:")), ColorHint, &Look.Color.G },
			{ TEXT("WeaponCrosshairB"), L(TEXT("GameHudCrossHairB.Caption"), TEXT("Blue:")), ColorHint, &Look.Color.B },
			{ TEXT("WeaponCrosshairA"), L(TEXT("GameHudCrossHairA.Caption"), TEXT("Opacity:")),
				L(TEXT("GameHudCrossHairA.Hint"), TEXT("Changes the opacity of your crosshair.")), &Look.Color.A } };
		for (const auto& C : Channels)
		{
			float Value = *C.Value;
			bool bReleased = false;
			if (G.Slider(FGUI::Id(C.Id), Row(), C.Caption, Value, 0.f, 255.f, 1.f, FString(), C.Hint, bReleased, 0.3f))
			{
				*C.Value = uint8(FMath::RoundToInt(Value));
				bChanged = true;
				bOutSave |= bReleased;
			}
		}
		bool bReleased = false;
		if (G.Slider(FGUI::Id(TEXT("WeaponCrosshairScale")), Row(), L(TEXT("GameHudCrosshairScale.Caption"), TEXT("Scale:")), Look.Scale, 0.f, 2.f, 0.01f, FString(),
			L(TEXT("GameHudCrosshairScale.Hint"), TEXT("Changes the crosshair scale.")), bReleased, 0.3f))
		{
			bChanged = true;
			bOutSave |= bReleased;
		}
		return bChanged;
	}

	/** The crosshair in the box at the bottom: 64 x 64 texels of it, at MaxCrosshairWidth x MaxCrosshairHeight for a scale of 1. */
	void DrawPreview(FGUI& G, const FRect& Panel, const ArenaWeaponPrefs::FLook& Look)
	{
		const FRect Box = Panel.Sub(0.814333f, 0.703192f, 0.139453f, 0.231445f);
		const float Shadow = G.L(4.f);
		G.Image(TEXT("2K4Menus.Controls.Shadow"), FRect(Box.X + Shadow, Box.Y + Shadow, Box.W, Box.H), EImgStyle::Stretched, FLinearColor::White);
		if (!G.Image(TEXT("2K4Menus.Controls.buttonSquare_b"), Box, EImgStyle::Stretched, FLinearColor::White))
		{
			G.FallbackBox(Box, EMenuState::Blurry, true);
		}
		if (ArenaWeaponPrefs::GetCrosshairs().IsValidIndex(Look.Index))
		{
			const float W = Panel.W * 0.071922f * Look.Scale, H = Panel.H * 0.121081f * Look.Scale;
			const FBox2f Texels(FVector2f(0.f, 0.f), FVector2f(64.f, 64.f));
			G.Image(ArenaWeaponPrefs::GetCrosshairs()[Look.Index].Texture, FRect(Box.X + (Box.W - W) * 0.5f, Box.Y + (Box.H - H) * 0.5f, W, H), EImgStyle::Scaled,
				FArenaDraw::UTColor(Look.Color), &Texels);
		}
	}
}

void ArenaWeaponSettingsTab::Open()
{
	ArenaWeaponSettingsTabLocal::State().Selected = 0;
}

void ArenaWeaponSettingsTab::ResetDefaults()
{
	ArenaWeaponPrefs::Reset();
}

#if !UE_BUILD_SHIPPING
void ArenaWeaponSettingsTab::HoldAt(float Yaw)
{
	ArenaWeaponSettingsTabLocal::HeldYaw = double(Yaw);
}

void ArenaWeaponSettingsTab::Select(int32 Index)
{
	ArenaWeaponSettingsTabLocal::State().Selected = Index;
}
#endif

void ArenaWeaponSettingsTab::Draw(FGUI& G, const FRect& Panel)
{
	using namespace ArenaWeaponSettingsTabLocal;
	FState& S = State();
	S.Load();
	if (G.Time() - S.Drawn > 0.5)
	{
		S.ShownSince = G.Time();
	}
	S.Drawn = G.Time();
	FState::FEntry* E = S.Weapons.IsValidIndex(S.Selected) ? &S.Weapons[S.Selected] : nullptr;
	bool bChanged = false;

	// the weapon: its model turns in the upper half, its description is typed into the lower one
	const FRect Weapon = Panel.Sub(0.031641f, 0.033334f, 0.424999f, 0.611250f);
	G.Section(Weapon, E ? E->Weapon.Name : L(TEXT("WeaponBK.Caption"), TEXT("Weapon")));
	G.Section(Panel.Sub(0.046344f, 0.300814f, 0.394118f, 0.324981f), FString(), true);
	const FRect Text = Panel.Sub(0.063125f, 0.378073f, 0.362170f, 0.188969f);
	if (E)
	{
		// ShowPanel turns it to 31000, SpinnyWeap.SpinRate is 20000 (65536: once around)
		S.Model.Set(G.GetPC() ? G.GetPC()->GetWorld() : nullptr, E->Weapon.Class, E->Prefs.bClassic && E->Prefs.bHasClassic);
		const double Yaw = HeldYaw.Get(31000.0 + 20000.0 * (G.Time() - S.ShownSince));
		S.Model.Draw(G, FRect(Weapon.X, Weapon.Y, Weapon.W, Weapon.H * 0.5f), FMath::Fmod(Yaw * 360.0 / 65536.0, 360.0));
		G.ScrollText(FGUI::Id(TEXT("WeaponDescription")), Text, E->Weapon.Description.Replace(TEXT("|"), TEXT("\n")), TEXT("UT2SmallFont"), FLinearColor::Transparent, true);
	}
	else
	{
		G.ScrollText(FGUI::Id(TEXT("WeaponDescription")), Text, TEXT("These settings belong to the weapons of UT2004: they are there when its content is."), TEXT("UT2SmallFont"));
	}

	// the order of the weapons
	const FRect Order = G.Section(Panel.Sub(0.046588f, 0.666667f, 0.380157f, 0.311250f), L(TEXT("WeaponPriorityBK.Caption"), TEXT("Weapon Priorities")));
	TArray<FListItem> Items;
	for (const FState::FEntry& W : S.Weapons)
	{
		FListItem& Item = Items.AddDefaulted_GetRef();
		Item.Cells.Add(W.Weapon.Name);
	}
	const TArray<FListColumn> Centered = { FListColumn{ 1.f, EAlign::Center } };
	bool bActivated = false;
	int32 Drop = INDEX_NONE;
	G.List(FGUI::Id(TEXT("WeaponOrder")), Order, Items, S.Selected, bActivated,
		L(TEXT("WeaponPrefWeapList.Hint"), TEXT("Select order for weapons")), TEXT("UT2SmallFont"), false, &Centered, &Drop);
	const int32 Shown = S.Selected;
	if (Drop != INDEX_NONE)
	{
		S.Move(Drop);
	}
	if (G.ArrowButton(FGUI::Id(TEXT("WeaponUp")), Panel.Sub(0.419847f, 0.773389f, 0.028946f, 0.038594f), TEXT("ComboButton"), true,
		L(TEXT("WeaponPrefWeapUp.Hint"), TEXT("Increase the priority this weapon will have when picking your best weapon."))))
	{
		S.Move(S.Selected - 1);
	}
	if (G.ArrowButton(FGUI::Id(TEXT("WeaponDown")), Panel.Sub(0.419847f, 0.817619f, 0.028946f, 0.038594f), TEXT("ComboButton"), false,
		L(TEXT("WeaponPrefWeapDown.Hint"), TEXT("Decrease the priority this weapon will have when picking your best weapon."))))
	{
		S.Move(S.Selected + 1);
	}
	if (S.Selected != Shown || !E || E != &S.Weapons[S.Selected])
	{
		E = S.Weapons.IsValidIndex(S.Selected) ? &S.Weapons[S.Selected] : nullptr;
	}

	// crosshairs, and what else there is to choose for the weapon
	const FRect Crosshairs = Panel.Sub(0.481641f, 0.033334f, 0.493749f, 0.942501f);
	G.Section(Crosshairs, L(TEXT("WeaponOptionBK.Caption"), TEXT("Crosshairs")));
	const float RowH = G.ScreenH() * 0.03f;
	const FRect SwapRow = Panel.Sub(0.540953f, 0.753946f, 0.225f, 0.f), ClassicRow = Panel.Sub(0.542070f, 0.837279f, 0.224062f, 0.f);
	const bool bWasEachOwn = S.Common.bEachOwn;
	bool bSave = false;
	if (DrawCrosshairs(G, Crosshairs, S.Common, E ? &E->Prefs.Crosshair : nullptr, bSave))
	{
		if (S.Common.bEachOwn != bWasEachOwn || !S.Common.bEachOwn || !E)
		{
			S.CommonChanged(bSave);
		}
		else
		{
			S.Changed(*E, bSave);
		}
	}
	bool bSwap = E && E->Prefs.bSwap, bClassic = E && E->Prefs.bHasClassic && E->Prefs.bClassic;
	if (G.CheckBox(FGUI::Id(TEXT("WeaponSwap")), FRect(SwapRow.X, SwapRow.Y, SwapRow.W, RowH), L(TEXT("WeaponSwap.Caption"), TEXT("Swap Fire Mode")), bSwap,
		L(TEXT("WeaponSwap.Hint"), TEXT("Check this box to swap the firing mode on the selected weapon.")), 0.9f, E != nullptr) && E)
	{
		E->Prefs.bSwap = bSwap;
		bChanged = true;
	}
	if (G.CheckBox(FGUI::Id(TEXT("WeaponClassic")), FRect(ClassicRow.X, ClassicRow.Y, ClassicRow.W, RowH), L(TEXT("WeaponMesh.Caption"), TEXT("Classic Model")), bClassic,
		L(TEXT("WeaponMesh.Hint"), TEXT("Enable to use the classic model for this weapon")), 0.9f, E && E->Prefs.bHasClassic) && E)
	{
		E->Prefs.bClassic = bClassic;
		bChanged = true;
	}
	if (bChanged && E)
	{
		S.Changed(*E, true);
	}
	DrawPreview(G, Panel, S.Common.bEachOwn && E ? E->Prefs.Crosshair : S.Common.Crosshair);
}
