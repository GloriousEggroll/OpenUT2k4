#include "ArenaConvConfig.h"
#if ARENA_CONV_BUILD
// Map (.ut2) export: map.json with actors and gameplay markers, plus bsp.gltf
// (port of Tools/ut2k4/level.py and bsp.py).

#include "ArenaConvExporter.h"
#include "ArenaConverter.h"
#include "ArenaConvGltf.h"
#include "ArenaConvImage.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace ArenaConvLevelLocal
{
	// 4: bsp.tree (bsptree.bin: BSP planes + zones for point -> zone queries), "sky_zone" BSP primitives,
	//    volume "brush" (world-space faces / planes), actor "subobjects" (emitters, scripted actions), "class_defaults"
	// 6: "collision_only" BSP primitives (invisible solid surfaces: invisible walls and floors)
	// 7: static meshes re-exported with their "collision_model" primitive
	// 8: sky (FakeBackdrop) surfaces as "collision_only" + "fake_backdrop" primitives
	// 11: sectors of inverted terrains that no light reaches
	// 12: UT2004's baked light: "lighting" (lighting.bin), "lightmap" + TEXCOORD_1 of BSP primitives, "baked_light" /
	//     "ambient" / "unlit" of actors and terrains; class defaults of lights and projectors
	// 13: "pre_pivot" and "skins" of actors also from their class, pickup bases at the scale they have in the game;
	//     "index" and "matrix" of terrain layers; meshes with a second UV set and render_radius
	// 17: sky surfaces of levels without a sky zone are drawn
	// 21: "nodes" of BSP primitives that may be see-through
	// 22: "decorations" of terrains
	constexpr int32 SchemaVersion = ArenaConverterVersions::MapSchemaVersion;
	constexpr int32 DT_Mesh = 2, DT_StaticMesh = 8;

	/** A square of quads of a terrain (TerrainSector). */
	struct FTerrainSector
	{
		int32 X = 0, Y = 0, Width = 0, Height = 0;
		/** The lights UnrealEd found to reach a vertex of it, or to have a chance to. */
		TArray<FConvRef> Lights;
		bool bLit = false;
	};

	enum : uint32
	{
		PF_Invisible = 0x00000001, PF_Masked = 0x00000002, PF_Translucent = 0x00000004, PF_NotSolid = 0x00000008,
		PF_Environment = 0x00000010, PF_Semisolid = 0x00000020, PF_Modulated = 0x00000040, PF_FakeBackdrop = 0x00000080,
		PF_TwoSided = 0x00000100, PF_NoSmooth = 0x00000800, PF_AlphaTexture = 0x00001000, PF_Flat = 0x00004000,
		PF_NoMerge = 0x00010000, PF_NoZTest = 0x00020000, PF_Additive = 0x00040000, PF_SpecialLit = 0x00100000,
		PF_Wireframe = 0x00200000, PF_Unlit = 0x00400000, PF_Portal = 0x04000000, PF_Mirrored = 0x08000000, PF_Flag29 = 0x20000000,
	};
	/**
	 * A zone portal is drawn like any other surface unless it is also Invisible: water, lava and grate sheets are
	 * often the portal between the water zone and the air above it.
	 */
	constexpr uint32 SkipFlags = PF_Invisible | PF_FakeBackdrop;
	/**
	 * Invisible and sky (FakeBackdrop) surfaces still bound solid space in UE2 (invisible walls / floors, the sky
	 * players and projectiles run into): exported as collision only.
	 */
	constexpr uint32 NoCollisionFlags = PF_Portal | PF_NotSolid;
	constexpr uint32 RenderFlags = PF_Masked | PF_Translucent | PF_Modulated | PF_TwoSided | PF_AlphaTexture | PF_Additive | PF_Unlit
		| PF_Environment | PF_Mirrored | PF_NotSolid;

	FConvJson FlagNames(uint32 Flags)
	{
		static const TPair<uint32, const TCHAR*> Names[] = {
			{ PF_Invisible, TEXT("Invisible") }, { PF_Masked, TEXT("Masked") }, { PF_Translucent, TEXT("Translucent") }, { PF_NotSolid, TEXT("NotSolid") },
			{ PF_Environment, TEXT("Environment") }, { PF_Semisolid, TEXT("Semisolid") }, { PF_Modulated, TEXT("Modulated") },
			{ PF_FakeBackdrop, TEXT("FakeBackdrop") }, { PF_TwoSided, TEXT("TwoSided") }, { PF_NoSmooth, TEXT("NoSmooth") },
			{ PF_AlphaTexture, TEXT("AlphaTexture") }, { PF_Flat, TEXT("Flat") }, { PF_NoMerge, TEXT("NoMerge") }, { PF_NoZTest, TEXT("NoZTest") },
			{ PF_Additive, TEXT("Additive") }, { PF_SpecialLit, TEXT("SpecialLit") }, { PF_Wireframe, TEXT("Wireframe") }, { PF_Unlit, TEXT("Unlit") },
			{ PF_Portal, TEXT("Portal") }, { PF_Mirrored, TEXT("Mirrored") }, { PF_Flag29, TEXT("Flag29") } };
		FConvJson A = FConvJson::Array();
		for (const auto& N : Names)
		{
			if (Flags & N.Key) A.Add(N.Value);
		}
		return A;
	}

	const TSet<FString>& SkipProps()
	{
		static const TSet<FString> S = { TEXT("Level"), TEXT("Region"), TEXT("PhysicsVolume"), TEXT("PathList"), TEXT("StaticMeshInstance"),
			TEXT("nextNavigationPoint"), TEXT("Touching"), TEXT("UpstreamPaths"), TEXT("NeededJump"), TEXT("myMarker"), TEXT("XLevel"),
			TEXT("ColLocation"), TEXT("Brush"), TEXT("Layers"), TEXT("DecoLayers"), TEXT("TerrainMap"), TEXT("Sectors"), TEXT("Vertices"),
			TEXT("ManualExcludes") };
		return S;
	}

	FString BaseKey(const FString& K)
	{
		int32 B;
		return K.FindChar(TEXT('['), B) ? K.Left(B) : K;
	}

	const TSet<FString>& NoWalk()
	{
		static const TSet<FString> S = { TEXT("model"), TEXT("polys"), TEXT("reachspec"), TEXT("level"), TEXT("staticmeshinstance"),
			TEXT("levelsummary"), TEXT("class"), TEXT("package"), TEXT("textbuffer"), TEXT("palette") };
		return S;
	}

	FConvJson RotToDeg(const int32 R[3])
	{
		FConvJson O = FConvJson::Object();
		const TCHAR* K[3] = { TEXT("pitch"), TEXT("yaw"), TEXT("roll") };
		for (int32 i = 0; i < 3; ++i)
		{
			double D = double(((int64(R[i]) % 65536) + 65536) % 65536) * 360.0 / 65536.0;
			if (D > 180.0) D -= 360.0;
			O.Set(K[i], FConvJson::RoundTo(D, 5));
		}
		return O;
	}

	FConvJson HsvColor(int32 H, int32 Sat)
	{
		double C[3];
		if (H < 86) { C[0] = (85 - H) / 85.0; C[1] = H / 85.0; C[2] = 0.0; }
		else if (H < 171) { C[0] = 0.0; C[1] = (170 - H) / 85.0; C[2] = (H - 85) / 85.0; }
		else { C[0] = (H - 170) / 85.0; C[1] = 0.0; C[2] = (255 - H) / 84.0; }
		const double S = Sat / 255.0;
		double Rgb[3];
		for (int32 i = 0; i < 3; ++i) Rgb[i] = C[i] + S * (1.0 - C[i]);
		double M = FMath::Max3(Rgb[0], Rgb[1], Rgb[2]);
		if (M == 0) M = 1.0;
		FConvJson A = FConvJson::Array();
		for (int32 i = 0; i < 3; ++i) A.Add(FConvJson::RoundTo(Rgb[i] / M, 4));
		return A;
	}

	/**
	 * Colour of a UE2 hue / saturation / brightness triple. The brightness curve was fitted to the texels of lightmaps no
	 * light reaches (they hold half the zone's ambient light): 16 brightness / hue / saturation combinations of 15 maps.
	 */
	void LightHsv(int32 H, int32 Sat, double Brightness, double Out[3])
	{
		double C[3];
		if (H < 86) { C[0] = (85 - H) / 85.0; C[1] = H / 85.0; C[2] = 0.0; }
		else if (H < 171) { C[0] = 0.0; C[1] = (170 - H) / 85.0; C[2] = (H - 85) / 85.0; }
		else { C[0] = (H - 170) / 85.0; C[1] = 0.0; C[2] = (255 - H) / 84.0; }
		double B = Brightness * 1.4 / 255.0;
		B = FMath::Clamp(B * 0.7 / (0.01 + FMath::Sqrt(B)), 0.0, 1.0);
		for (int32 i = 0; i < 3; ++i) Out[i] = (C[i] + Sat / 255.0 * (1.0 - C[i])) * B;
	}

	/** Python str() of a scalar value for _s(). */
	FString PyStr(const FConvProp& V)
	{
		switch (V.Kind)
		{
		case FConvProp::EKind::Str: return V.S;
		case FConvProp::EKind::Int: return FString::Printf(TEXT("%d"), V.I);
		case FConvProp::EKind::Bool: return V.B ? TEXT("True") : TEXT("False");
		case FConvProp::EKind::Float:
		{
			TArray<ANSICHAR> Buf;
			FConvJson::AppendDouble(Buf, V.F);
			Buf.Add(0);
			return FString(ANSI_TO_TCHAR(Buf.GetData()));
		}
		default: return TEXT("?");
		}
	}

	/** level.py _s: name/str -> str, null for empty / 'None'. */
	FConvJson S_(const FConvProp* V)
	{
		if (!V || V->IsNone()) return FConvJson();
		if (V->IsRef()) return V->Ref.IsSet() ? FConvJson(V->Ref.Name()) : FConvJson();
		const FString S = PyStr(*V);
		return (S.IsEmpty() || S == TEXT("None")) ? FConvJson() : FConvJson(S);
	}

	FConvJson Names_(const FConvProp* V)
	{
		FConvJson Out = FConvJson::Array();
		if (!V || V->IsNone()) return Out;
		if (V->IsArray())
		{
			for (const FConvProp& X : V->A)
			{
				FConvJson N = S_(&X);
				if (N.Truthy()) Out.Add(N);
			}
		}
		else
		{
			FConvJson N = S_(V);
			if (N.Truthy()) Out.Add(N);
		}
		return Out;
	}

	FString ObjectiveType(const TArray<FString>& Chain)
	{
		static const TPair<const TCHAR*, const TCHAR*> Keys[] = {
			{ TEXT("onspowernode"), TEXT("power_node") }, { TEXT("onspowercore"), TEXT("power_core") },
			{ TEXT("destroyvehicleobjective"), TEXT("destroy_vehicle") }, { TEXT("holdobjective"), TEXT("hold") },
			{ TEXT("proximityobjective"), TEXT("proximity") }, { TEXT("useobjective"), TEXT("use") },
			{ TEXT("triggeredobjective"), TEXT("triggered") }, { TEXT("destroyableobjective"), TEXT("destroyable") },
			{ TEXT("lockedobjective"), TEXT("locked") } };
		for (const auto& K : Keys)
		{
			for (const FString& C : Chain) if (C.ToLower() == K.Key) return K.Value;
		}
		return TEXT("other");
	}

	FString PickupKind(const TArray<FString>& Chain)
	{
		TSet<FString> C;
		for (const FString& X : Chain) C.Add(X.ToLower());
		if (C.Contains(TEXT("tournamenthealth")) || C.Contains(TEXT("healthpack"))) return TEXT("health");
		if (C.Contains(TEXT("shieldpickup")) || C.Contains(TEXT("shieldpack")) || C.Contains(TEXT("supershieldpack"))) return TEXT("shield");
		if (C.Contains(TEXT("adrenalinepickup"))) return TEXT("adrenaline");
		if (C.Contains(TEXT("udamagepack"))) return TEXT("udamage");
		if (C.Contains(TEXT("ammo"))) return TEXT("ammo");
		if (C.Contains(TEXT("weaponpickup"))) return TEXT("weapon");
		return TEXT("other");
	}

	FConvJson TeamName(int32 Team)
	{
		if (Team == 0) return FConvJson(TEXT("red"));
		if (Team == 1) return FConvJson(TEXT("blue"));
		if (Team == 255) return FConvJson(TEXT("neutral"));
		return FConvJson(FString::Printf(TEXT("%d"), Team));
	}

	/** Rows are the X, Y, Z axes of an Unreal rotator (level.py _rot_matrix). */
	void RotRows(const int32 R[3], double M[3][3])
	{
		const double p = R[0] * 2.0 * PI / 65536.0, y = R[1] * 2.0 * PI / 65536.0, r = R[2] * 2.0 * PI / 65536.0;
		const double sp = FMath::Sin(p), cp = FMath::Cos(p), sy = FMath::Sin(y), cy = FMath::Cos(y), sr = FMath::Sin(r), cr = FMath::Cos(r);
		M[0][0] = cp * cy; M[0][1] = cp * sy; M[0][2] = sp;
		M[1][0] = sr * sp * cy - cr * sy; M[1][1] = sr * sp * sy + cr * cy; M[1][2] = -sr * cp;
		M[2][0] = -(cr * sp * cy + sr * sy); M[2][1] = cy * sr - cr * sp * sy; M[2][2] = cr * cp;
	}

	/** Sorted (ordinal) property keys whose base name is Base. */
	TArray<const TPair<FString, FConvProp>*> SortedIndexed(const FConvProps& P, const TCHAR* Base)
	{
		TArray<const TPair<FString, FConvProp>*> Out;
		for (const TPair<FString, FConvProp>& KV : P)
		{
			if (BaseKey(KV.Key) == Base) Out.Add(&KV);
		}
		Out.Sort([](const TPair<FString, FConvProp>& A, const TPair<FString, FConvProp>& B) { return FCString::Strcmp(*A.Key, *B.Key) < 0; });
		return Out;
	}

	int32 CmpStr(const FString& A, const FString& B) { return FCString::Strcmp(*A, *B); }
}

using namespace ArenaConvLevelLocal;

/** level.py MapExporter */
class FConvMapExporter
{
public:
	FConvMapExporter(FConvExporter& InEx, const FString& InName) : Ex(InEx), Mgr(InEx.Mgr), Name(InName), S(InEx.Opt.Scale) {}

	bool Run();

private:
	FConvExporter& Ex;
	FConvPackageManager& Mgr;
	FString Name;
	double S;
	TMap<FString, FIntPoint> SizeCache, SurfaceSizeCache;
	TMap<FString, bool> MayBlendCache;
	/** event graph: string outputs of ScriptedSequence actions per trigger marker (raw property strings) */
	TMap<FString, TArray<FString>> ActionOuts;

	// ---- helpers ----
	FConvJson Sv(const float V[3]) const
	{
		FConvJson A = FConvJson::Array();
		for (int32 i = 0; i < 3; ++i) A.Add(FConvJson::RoundTo(double(V[i]) * S, 4));
		return A;
	}
	FConvJson SvD(double X, double Y, double Z) const
	{
		FConvJson A = FConvJson::Array();
		A.Add(FConvJson::RoundTo(X * S, 4)); A.Add(FConvJson::RoundTo(Y * S, 4)); A.Add(FConvJson::RoundTo(Z * S, 4));
		return A;
	}
	FConvJson SvProp(const FConvProp* V) const
	{
		if (!V) return FConvJson();
		if (V->Kind == FConvProp::EKind::Vector) return Sv(V->V);
		if (V->IsStruct())
		{
			// a struct-shaped vector: X Y Z members
			const FConvProp* X = V->Find(TEXT("X")); const FConvProp* Y = V->Find(TEXT("Y")); const FConvProp* Z = V->Find(TEXT("Z"));
			if (X && Y && Z) return SvD(X->Num(), Y->Num(), Z->Num());
		}
		return FConvJson();
	}
	const FConvProp* G(FConvObject* O, const TCHAR* K) { return O->GetProp(K); }
	FConvJson GJ(FConvObject* O, const TCHAR* K, FConvJson Default = FConvJson())
	{
		const FConvProp* V = O->GetProp(K);
		return V ? Ex.Jsonify(*V) : Default;
	}
	bool GB(FConvObject* O, const TCHAR* K, bool bDefault)
	{
		const FConvProp* V = O->GetProp(K);
		return V ? V->Truthy() : bDefault;
	}
	double GN(FConvObject* O, const TCHAR* K, double Default)
	{
		const FConvProp* V = O->GetProp(K);
		return V ? V->Num(Default) : Default;
	}
	FConvJson RefJ(const FConvProp* V) { return V && V->IsRef() && V->Ref.IsSet() ? FConvJson(Ex.Canon(V->Ref)) : FConvJson(); }
	FConvJson PropsJ(FConvObject* O)
	{
		FConvJson Out = FConvJson::Object();
		for (const TPair<FString, FConvProp>& KV : O->Props())
		{
			if (!SkipProps().Contains(BaseKey(KV.Key))) Out.O.Emplace(KV.Key, Ex.Jsonify(KV.Value));
		}
		return Out;
	}
	FConvJson ClassRefInfo(const FConvProp* V)
	{
		if (!V || !V->IsRef() || !V->Ref.IsSet()) return FConvJson();
		FConvJson O = FConvJson::Object();
		O.Set(TEXT("class"), V->Ref.Name());
		O.Set(TEXT("path"), Ex.Canon(V->Ref));
		FConvJson C = FConvJson::Array();
		for (const FString& X : Mgr.ClassChain(V->Ref.Pkg, V->Ref.Index)) C.Add(X);
		O.Set(TEXT("class_chain"), C);
		return O;
	}
	/**
	 * What a pickup shows: mesh and look by its properties (Get), "spin" in degrees per second (PHYS_Rotating; nothing else
	 * moves an item in UT2004), "collision": radius and half the height of its cylinder in cm. "stand_up" (turns) and
	 * "locker_offset" (cm) place a weapon in a WeaponLocker.
	 */
	FConvJson Item(TFunctionRef<const FConvProp*(const TCHAR*)> Get)
	{
		const auto Number = [&Get](const TCHAR* K, double Default) { const FConvProp* V = Get(K); return V ? V->Num() : Default; };
		const auto Bool = [&Get](const TCHAR* K) { const FConvProp* V = Get(K); return V && V->Truthy(); };
		const auto Vector = [&Get](const TCHAR* K, double Default, double Scale)
		{
			const FConvProp* V = Get(K);
			FConvJson Out = FConvJson::Array();
			for (int32 i = 0; i < 3; ++i) Out.Add(FConvJson::RoundTo((V && V->Kind == FConvProp::EKind::Vector ? double(V->V[i]) : Default) * Scale, 6));
			return Out;
		};
		FConvJson I = FConvJson::Object();
		const FConvProp* Mesh = Get(TEXT("StaticMesh"));
		const bool bMesh = Mesh && Mesh->IsRef() && Mesh->Ref.IsSet();
		I.Set(TEXT("static_mesh"), bMesh ? FConvJson(Ex.Canon(Mesh->Ref)) : FConvJson());
		if (bMesh) Dep(Mesh->Ref);
		I.Set(TEXT("draw_scale"), FConvJson::RoundTo(Number(TEXT("DrawScale"), 1.0), 6));
		I.Set(TEXT("draw_scale3d"), Vector(TEXT("DrawScale3D"), 1.0, 1.0));
		I.Set(TEXT("pre_pivot"), Vector(TEXT("PrePivot"), 0.0, S));
		FConvJson Skins = FConvJson::Array();
		if (const FConvProp* Sk = Get(TEXT("Skins")); Sk && Sk->IsArray())
		{
			for (const FConvProp& X : Sk->A)
			{
				const bool bSkin = X.IsRef() && X.Ref.IsSet();
				Skins.Add(bSkin ? FConvJson(Ex.Canon(X.Ref)) : FConvJson());
				if (bSkin) Dep(X.Ref);
			}
		}
		I.Set(TEXT("skins"), Skins);
		I.Set(TEXT("ambient_glow"), (int32)Number(TEXT("AmbientGlow"), 0.0));
		I.Set(TEXT("unlit"), Bool(TEXT("bUnlit")));
		I.Set(TEXT("cull_distance"), FConvJson::RoundTo(Number(TEXT("CullDistance"), 0.0) * S, 4));
		const FConvProp* Rate = Get(TEXT("RotationRate"));
		const bool bSpins = (int32)Number(TEXT("Physics"), 0.0) == 5 && Rate && Rate->Kind == FConvProp::EKind::Rotator; // PHYS_Rotating
		I.Set(TEXT("spin"), FConvJson::RoundTo(bSpins ? Rate->R[1] * 360.0 / 65536.0 : 0.0, 4));
		FConvJson Cylinder = FConvJson::Array();
		Cylinder.Add(FConvJson::RoundTo(Number(TEXT("CollisionRadius"), 0.0) * S, 4));
		Cylinder.Add(FConvJson::RoundTo(Number(TEXT("CollisionHeight"), 0.0) * S, 4));
		I.Set(TEXT("collision"), Cylinder);
		if (Get(TEXT("LockerOffset")))
		{
			I.Set(TEXT("stand_up"), Vector(TEXT("StandUp"), 0.0, 1.0));
			I.Set(TEXT("locker_offset"), FConvJson::RoundTo(Number(TEXT("LockerOffset"), 0.0) * S, 4));
		}
		return I;
	}
	/** The item of a class<Pickup>, or of the pickup class of a class<Weapon>. */
	FConvJson ItemOf(const FConvProp* Class, bool bWeapon = false)
	{
		if (!Class || !Class->IsRef() || !Class->Ref.IsSet()) return FConvJson();
		const FConvProps Defaults = Mgr.ClassDefaults(Class->Ref.Pkg, Class->Ref.Index);
		if (bWeapon) return ItemOf(ConvFindProp(Defaults, TEXT("PickupClass")));
		FConvJson I = Item([&Defaults](const TCHAR* K) { return ConvFindProp(Defaults, K); });
		I.Set(TEXT("class"), Class->Ref.Name());
		return I;
	}
	/** The effect around the item of a pickup base (an Emitter class; none when the base is hidden). */
	FConvJson Spiral(FConvObject* O)
	{
		const FConvProp* E = GB(O, TEXT("bHidden"), false) ? nullptr : G(O, TEXT("SpiralEmitter"));
		return E && E->IsRef() && E->Ref.IsSet() ? FConvJson(Ex.Canon(E->Ref)) : FConvJson();
	}
	/** The item of a pickup base only appears some time after the match has started (xPickUpBase / xWeaponBase.PostBeginPlay). */
	bool IsDelayed(FConvObject* O, const FConvProp* Weapon = nullptr)
	{
		if (Weapon && Weapon->IsRef() && Weapon->Ref.IsSet())
		{
			const FConvProps Defaults = Mgr.ClassDefaults(Weapon->Ref.Pkg, Weapon->Ref.Index);
			const FConvProp* Group = ConvFindProp(Defaults, TEXT("InventoryGroup"));
			if (!Group || (int32)Group->Num() == 0) return true; // (Redeemer, ion painter)
		}
		return GB(O, TEXT("bDelayedSpawn"), false);
	}
	FConvJson ActorLocation(const FConvProp* V)
	{
		if (!V || !V->IsRef() || !V->Ref.IsSet()) return FConvJson();
		FConvObject* O = V->Ref.Load();
		if (!O) return FConvJson();
		const FConvProp* L = O->Prop(TEXT("Location"));
		return L ? SvProp(L) : SvD(0, 0, 0);
	}
	void Dep(const FConvRef& R) { Ex.ExportRef(R); }
	void WalkRefs(FConvObject* Obj, int32 Depth, TSet<FString>& Seen);
	FIntPoint TexSize(const FString& MatPath);
	/** Size of the texture a material shows with the coordinates of the surface; 0 if there is more than one (Combiner). */
	FIntPoint SurfaceTexSize(const FString& MatPath);
	/** Whether a surface may show what is behind it: all but textures without blending (the game decides by its materials). */
	bool MayBlend(const FString& MatPath);
	bool ReadLevel(FConvPackage* Pkg, TArray<int32>& OutActors, int32& OutModel);
	FConvJson ActorRecord(FConvObject* O, int32 Idx);
	/** Adds O's class to ClassDefaultsJson (merged UE2 class default properties) for world behaviour classes. */
	void NoteDefaults(FConvObject* O);
	FConvJson ClassDefaultsJson = FConvJson::Object();
	FConvJson Base(const FConvJson& Rec);
	void Marker(FConvObject* O, const FConvJson& Rec, FConvJson& M);
	void ExtraMarker(FConvObject* O, const FConvJson& Rec, FConvJson& M);
	void PostMarkers(FConvJson& M);
	FConvJson ObjectiveFields(FConvObject* O, const FConvJson& Rec);
	FConvJson CoreFields(FConvObject* O, const FConvJson& Rec);
	FConvJson Volume(FConvObject* O, const FConvJson& Rec);
	FConvJson Terrain(FConvObject* O, const FConvJson& Rec);
	FConvJson LevelInfo(FConvPackage* Pkg, const TArray<FConvObject*>& Objs, FConvJson& OutLevel, FConvJson& OutKillZ);
	/** bHasSky: the level has a SkyZoneInfo, its sky surfaces show the sky zone. */
	FConvJson ExportBsp(FConvPackage* Pkg, int32 ModelIdx, const FString& OutDir, bool bHasSky);

	// ---- baked light (what UnrealEd's lighting build stored in the map) ----
	/** The BSP render sections with their lightmap coordinates, read from the end of the level's Model. */
	struct FBspLight
	{
		struct FSection
		{
			/** 40 bytes per vertex: position, texture UV (in repeats), lightmap UV (0..1 in the atlas), normal. */
			const uint8* Vertices = nullptr;
			int32 NumVerts = 0;
			/** Index into "lighting".atlases, -1 = drawn without light (full bright). */
			int32 Atlas = -1;
		};
		TArray<FSection> Sections;
		/** The first entry of each leaf of the tree in LeafLights, -1 without any. */
		TArray<int32> Leaves;
		/** References to the lights UnrealEd found to reach into a leaf, 0 after the last one of each. */
		TArray<int32> LeafLights;
		int32 NumAtlases = 0;
		bool bValid = false;

		/** Position, lightmap UV and texture UV of one vertex. */
		bool Vertex(int32 Section, int32 Index, float OutPos[3], float OutUV[2], float* OutTextureUV = nullptr) const
		{
			if (!Sections.IsValidIndex(Section) || Index < 0 || Index >= Sections[Section].NumVerts)
			{
				return false;
			}
			const uint8* V = Sections[Section].Vertices + int64(Index) * 40;
			FMemory::Memcpy(OutPos, V, 12);
			FMemory::Memcpy(OutUV, V + 20, 8);
			if (OutTextureUV)
			{
				FMemory::Memcpy(OutTextureUV, V + 12, 8);
			}
			return true;
		}
	};
	/** R stands after the Model's zones. Stores the lightmap atlases (LightMapTextures) in lighting.bin. */
	bool ReadBspLight(FConvReader R, FBspLight& Out, FString& OutError);
	/** Baked vertex colours of an actor's static mesh (StaticMeshInstance) in the vertex order of the exported mesh. */
	FConvJson BakedMeshLight(FConvObject* O);
	/** A light of a StaticMeshInstance's list that is not part of its colours: one bit per vertex it reaches. */
	struct FPendingLight { FConvObject* Light = nullptr; const uint8* Reached = nullptr; int32 NumBytes = 0; };
	/** Adds such lights to the colours (4 bytes per vertex of the mesh) as UnrealEd would have. */
	void AddPendingLights(FConvObject* O, const FConvStaticMeshData& Mesh, const TArray<FPendingLight>& Lights, TArray<uint8>& Colors);
	/** Baked vertex colours of a terrain (TerrainInfo), row by row like its height map. */
	FConvJson BakedTerrainLight(FConvObject* O);
	/**
	 * What grows and lies on a terrain (TerrainInfo.DecoLayers: grass, bushes, stones), null without any. UT2004 strews it by
	 * chance, but the same way every time; ArenaDecorations.cpp does it after it. The maps of the layers are stored in lighting.bin
	 * as UT2004 reads them: a byte for each vertex of the height map, for colours three. Size: that of the height map.
	 */
	FConvJson Decorations(FConvObject* O, const FIntPoint& Size, const TArray<ArenaConvLevelLocal::FTerrainSector>& Sectors);
	enum class EDecorationMap : uint8 { Density, Scale, Color };
	FConvJson DecorationMap(const FConvProp* Texture, EDecorationMap Kind, const FIntPoint& Size);
	/** Appends to lighting.bin (4 byte aligned) and returns the offset. */
	int64 AddLight(const void* Data, int64 Size);
	/**
	 * The ambient light of an actor's zone (1 = the texture at full brightness), null when black. Lightmaps contain it,
	 * the baked mesh colours do not.
	 */
	FConvJson ZoneAmbient(FConvObject* O);
	TArray<uint8> LightBin;
	/** LevelInfo.Brightness */
	double LevelBrightness = 1.0;
	FConvJson LightAtlases = FConvJson::Array();
	int32 LitMeshes = 0, LitTerrains = 0;
	/** Reference of an actor of the level -> its place in "actors". */
	TMap<int32, int32> ActorPlaces;
	bool bBspLight = false;
	/** Mesh path -> vertex indices in the order of the exported primitives, and the mesh's vertex count. */
	TMap<FString, TPair<TArray<uint32>, int32>> MeshVertexOrder;
};

int64 FConvMapExporter::AddLight(const void* Data, int64 Size)
{
	if (LightBin.Num() == 0)
	{
		LightBin.Append((const uint8*)"ALT1", 4);
	}
	LightBin.AddZeroed((4 - LightBin.Num() % 4) % 4);
	const int64 At = LightBin.Num();
	LightBin.Append((const uint8*)Data, IntCastChecked<int32>(Size));
	return At;
}

bool FConvMapExporter::ReadBspLight(FConvReader R, FBspLight& Out, FString& OutError)
{
	auto Count = [&R](int64 MinBytes) { const int32 N = R.Index(); if (N < 0 || int64(N) * MinBytes > R.Remaining()) R.Fail(FString::Printf(TEXT("bad count %d at %lld"), N, R.Pos)); return R.bError ? 0 : N; };
	R.Index();                                                   // Polys
	{ const int32 N = Count(25); R.Skip(int64(N) * 25); }        // Bounds
	{ const int32 N = Count(4); R.Skip(int64(N) * 4); }          // LeafHulls
	for (int32 i = 0, N = Count(11); i < N && !R.bError; ++i)    // Leaves
	{
		R.Index();                                               // iZone
		Out.Leaves.Add(R.Index());                               // iPermeating
		R.Index(); R.U64();                                      // iVolumetric, VisibleZones
	}
	for (int32 i = 0, N = Count(1); i < N && !R.bError; ++i) Out.LeafLights.Add(R.Index()); // Lights
	R.I32();                                                     // RootOutside
	R.I32();                                                     // Linked
	const int32 NumSections = Count(18);
	for (int32 i = 0; i < NumSections && !R.bError; ++i)
	{
		FBspLight::FSection& Sec = Out.Sections.AddDefaulted_GetRef();
		Sec.NumVerts = Count(40);
		Sec.Vertices = R.Bytes(int64(Sec.NumVerts) * 40);
		R.I32();                                                 // Revision
		R.Index();                                               // Material
		R.I32();                                                 // NumNodes
		R.U32();                                                 // PolyFlags
		Sec.Atlas = R.I32();
	}
	// LightMaps: where every surface's lightmap sits in its atlas and which lights reach its texels; only needed to
	// light the map again, the section vertices already carry the atlas coordinates
	const int32 NumLightMaps = Count(64);
	for (int32 i = 0; i < NumLightMaps && !R.bError; ++i)
	{
		for (int32 k = 0; k < 7; ++k) R.Index();                 // iLightMapTexture, iSurf, iZone, OffsetX, OffsetY, SizeX, SizeY
		R.Skip(64 + 36);                                         // WorldToLightMap, Base, X, Y
		for (int32 k = 0, N = Count(29); k < N && !R.bError; ++k)
		{
			R.Index();                                           // LightActor
			const int32 Bytes = Count(1);
			R.Skip(int64(Bytes) + 28);
		}
		R.Index();                                               // Level
		R.I32();                                                 // Revision
	}
	// LightMapTextures: DXT compressed atlases, brightness 0..1 = half of the light UE2 multiplies the texture with
	const int32 NumAtlases = Count(20);
	for (int32 i = 0; i < NumAtlases && !R.bError; ++i)
	{
		R.Index();                                               // Level
		{ const int32 N = Count(4); R.Skip(int64(N) * 4); }      // LightMaps
		R.U64();                                                 // CacheId
		R.I32();                                                 // Revision
		const uint8* Mips[2] = { nullptr, nullptr };
		int32 Sizes[2] = { 0, 0 };
		for (int32 k = 0; k < 2; ++k)
		{
			R.I32();                                             // lazy array: file offset after the data
			Sizes[k] = Count(1);
			Mips[k] = R.Bytes(Sizes[k]);
		}
		const uint8 Format = R.U8();                             // ETextureFormat
		const int32 W = R.I32(), H = R.I32();
		R.I32();                                                 // Revision
		if (R.bError) break;
		const TCHAR* FormatName = Format == 3 ? TEXT("DXT1") : Format == 7 ? TEXT("DXT3") : Format == 8 ? TEXT("DXT5") : nullptr;
		const int32 BlockBytes = Format == 3 ? 8 : 16;
		FConvJson A = FConvJson::Object();
		A.Set(TEXT("format"), FormatName ? FConvJson(FormatName) : FConvJson());
		A.Set(TEXT("width"), W);
		A.Set(TEXT("height"), H);
		FConvJson Ms = FConvJson::Array();
		for (int32 k = 0; k < 2 && FormatName && W > 0 && H > 0 && W <= 4096 && H <= 4096; ++k)
		{
			const int32 Mw = FMath::Max(1, W >> k), Mh = FMath::Max(1, H >> k);
			if (Sizes[k] != ((Mw + 3) / 4) * ((Mh + 3) / 4) * BlockBytes) break;
			FConvJson Mp = FConvJson::Array();
			Mp.Add(AddLight(Mips[k], Sizes[k]));
			Mp.Add(Sizes[k]);
			Ms.Add(Mp);
		}
		A.Set(TEXT("mips"), Ms);
		LightAtlases.Add(A);
	}
	if (R.bError)
	{
		OutError = R.Error;
		LightAtlases = FConvJson::Array();
		return false;
	}
	Out.NumAtlases = NumAtlases;
	return true;
}

FConvJson FConvMapExporter::BakedMeshLight(FConvObject* O)
{
	const FConvProp* Si = O->Prop(TEXT("StaticMeshInstance"));
	const FConvProp* Sm = G(O, TEXT("StaticMesh"));
	if (!Si || !Si->IsRef() || !Si->Truthy() || !Sm || !Sm->IsRef() || !Sm->Truthy()) return FConvJson();
	FConvObject* Inst = Si->Ref.Load();
	FConvObject* Mesh = Sm->Ref.Load();
	if (!Inst || !Mesh || Inst->ClassName() != TEXT("StaticMeshInstance") || Mesh->ClassName() != TEXT("StaticMesh")) return FConvJson();
	FConvReader R = Inst->NativeReader();
	const int32 N = R.Index();
	const uint8* Colors = !R.bError && N > 0 ? R.Bytes(int64(N) * 4) : nullptr;
	if (!Colors) return FConvJson();
	const FString Path = Mesh->Path();
	TPair<TArray<uint32>, int32>* Order = MeshVertexOrder.Find(Path);
	if (!Order)
	{
		Order = &MeshVertexOrder.Add(Path);
		FConvStaticMeshData Data;
		FString ReadError;
		if (Data.Read(Mesh, ReadError))
		{
			Order->Value = Data.NumVerts;
			for (int32 i = 0; i < Data.Sections.Num(); ++i)
			{
				TArray<uint32> Used;
				if (!Data.SectionVertices(i, Used))
				{
					Order->Value = 0;
					break;
				}
				Order->Key.Append(Used);
			}
		}
	}
	// the mesh changed after the map was lit: UE2 lights such an actor anew, we treat it like one without baked light
	if (Order->Value != N || Order->Key.Num() == 0) return FConvJson();
	// The lights that were found to reach the mesh. Those UnrealEd has not added to the colours when the map was saved (a
	// mesh or lamp that was changed after "build lighting": 608 meshes in 19 of 135 maps) UT2004 adds itself.
	TArray<uint8> Lit;
	TArray<FPendingLight> Pending;
	R.I32();                                                     // Revision
	const int32 NumLights = R.Index();
	for (int32 i = 0; i < NumLights && !R.bError; ++i)
	{
		FConvRef Ref;
		Ref.Pkg = Inst->Pkg;
		Ref.Index = R.Index();
		FPendingLight Light;
		Light.NumBytes = R.Index();
		Light.Reached = Light.NumBytes >= 0 ? R.Bytes(Light.NumBytes) : nullptr;
		const bool bAdded = R.I32() != 0;
		if (!R.bError && !bAdded && Light.Reached && Ref.IsSet() && (Light.Light = Ref.Load()) != nullptr) Pending.Add(Light);
	}
	if (Pending.Num())
	{
		FConvStaticMeshData Data;
		FString ReadError;
		if (Data.Read(Mesh, ReadError) && Data.NumVerts == N)
		{
			Lit.Append(Colors, N * 4);
			AddPendingLights(O, Data, Pending, Lit);
			Colors = Lit.GetData();
		}
	}
	TArray<uint8> Out;
	Out.SetNumUninitialized(Order->Key.Num() * 4);
	for (int32 i = 0; i < Order->Key.Num(); ++i)
	{
		FMemory::Memcpy(&Out[i * 4], Colors + int64(Order->Key[i]) * 4, 4);
	}
	FConvJson D = FConvJson::Object();
	D.Set(TEXT("offset"), AddLight(Out.GetData(), Out.Num()));
	D.Set(TEXT("count"), Order->Key.Num());
	++LitMeshes;
	return D;
}

void FConvMapExporter::AddPendingLights(FConvObject* O, const FConvStaticMeshData& Mesh, const TArray<FPendingLight>& Lights, TArray<uint8>& Colors)
{
	const auto VectorOf = [this](FConvObject* Of, const TCHAR* Key, double Default)
	{
		const FConvProp* V = G(Of, Key);
		return V && V->Kind == FConvProp::EKind::Vector ? FVector(V->V[0], V->V[1], V->V[2]) : FVector(Default);
	};
	const auto AxesOf = [this](FConvObject* Of, double Rows[3][3])
	{
		static const int32 None[3] = { 0, 0, 0 };
		const FConvProp* V = G(Of, TEXT("Rotation"));
		RotRows(V && V->Kind == FConvProp::EKind::Rotator ? V->R : None, Rows);
	};
	double Axes[3][3];
	AxesOf(O, Axes);
	const auto Turn = [&Axes](const FVector& V)
	{
		return FVector(V.X * Axes[0][0] + V.Y * Axes[1][0] + V.Z * Axes[2][0], V.X * Axes[0][1] + V.Y * Axes[1][1] + V.Z * Axes[2][1],
			V.X * Axes[0][2] + V.Y * Axes[1][2] + V.Z * Axes[2][2]);
	};
	const FVector Location = VectorOf(O, TEXT("Location"), 0.0), Pivot = VectorOf(O, TEXT("PrePivot"), 0.0), Scale3D = VectorOf(O, TEXT("DrawScale3D"), 1.0);
	const double Scale = GN(O, TEXT("DrawScale"), 1.0);
	const FVector Shrink(Scale3D.X ? 1.0 / Scale3D.X : 0.0, Scale3D.Y ? 1.0 / Scale3D.Y : 0.0, Scale3D.Z ? 1.0 / Scale3D.Z : 0.0);
	TArray<FVector> Points, Normals;
	for (int32 i = 0; i < Mesh.NumVerts; ++i)
	{
		const float* V = Mesh.Vertices + int64(i) * 6;
		Points.Add(Location + Turn((FVector(V[0], V[1], V[2]) - Pivot) * Scale3D * Scale));
		Normals.Add(Turn(FVector(V[3], V[4], V[5]) * Shrink).GetSafeNormal());
	}
	for (const FPendingLight& L : Lights)
	{
		enum { LT_None = 0, LT_Pulse = 2, LT_SubtlePulse = 7, LE_StaticSpot = 8, LE_Spotlight = 12, LE_NonIncidence = 13, LE_Negative = 19, LE_Sunlight = 20, LE_QuadraticNonIncidence = 21 };
		const int32 Type = (int32)GN(L.Light, TEXT("LightType"), 0), Effect = (int32)GN(L.Light, TEXT("LightEffect"), 0);
		// (a light that pulses: its mean. UT2004 keeps what it was in the moment it was added)
		const double Strength = GN(L.Light, TEXT("LightBrightness"), 0.0) * LevelBrightness * (Type == LT_Pulse ? 0.6 : Type == LT_SubtlePulse ? 0.9 : 1.0)
			* (Effect == LE_Negative ? -2.0 : 2.0);
		if (Type == LT_None || Strength == 0.0) continue;
		double Color[3], Rows[3][3];
		LightHsv((int32)GN(L.Light, TEXT("LightHue"), 0), (int32)GN(L.Light, TEXT("LightSaturation"), 0), 255.0, Color);
		AxesOf(L.Light, Rows);
		const FVector Place = VectorOf(L.Light, TEXT("Location"), 0.0), Forward(Rows[0][0], Rows[0][1], Rows[0][2]);
		const double Reach = 25.0 * (GN(L.Light, TEXT("LightRadius"), 0.0) + 1.0), ConeSine = 1.0 - GN(L.Light, TEXT("LightCone"), 0.0) / 256.0;
		for (int32 i = 0; i < Mesh.NumVerts; ++i)
		{
			if (i / 8 >= L.NumBytes || !(L.Reached[i / 8] >> (i & 7) & 1)) continue;
			double Share;
			if (Effect == LE_Sunlight)
			{
				Share = FMath::Max(0.0, -(Normals[i] | Forward));
			}
			else
			{
				FVector To = Place - Points[i];
				const double Distance = To.Size(), X = Distance / Reach;
				if (X >= 1.0) continue;
				To /= FMath::Max(Distance, 1e-6);
				Share = Effect == LE_QuadraticNonIncidence ? 1.0 - X * X : Effect == LE_NonIncidence ? FMath::Sqrt(1.02 - X)
					: ((2.0 * X - 3.0) * X * X + 1.0) * FMath::Max(0.0, To | Normals[i]);
				if (Effect == LE_StaticSpot || Effect == LE_Spotlight)
				{
					Share *= ConeSine < 1.0 ? FMath::Square(FMath::Max(0.0, (-(To | Forward) - ConeSine) / (1.0 - ConeSine))) : 0.0;
				}
			}
			for (int32 k = 0; k < 3; ++k)
			{
				uint8& Byte = Colors[i * 4 + k];
				Byte = uint8(FMath::Clamp(int32(Byte) + int32(Strength * Color[k] * Share), 0, 255)); // (each light by itself loses its fraction)
			}
		}
	}
}

FConvJson FConvMapExporter::BakedTerrainLight(FConvObject* O)
{
	FConvReader R = O->NativeReader();
	{ const int32 N = R.Index(); for (int32 i = 0; i < N && !R.bError; ++i) R.Index(); } // Sectors
	const int32 Nv = R.Index();                                  // Vertices
	if (R.bError || Nv <= 0 || int64(Nv) * 12 > R.Remaining()) return FConvJson();
	R.Skip(int64(Nv) * 12 + 8);                                  // SectorsX, SectorsY
	const int32 Nf = R.Index();                                  // FaceNormals (two per quad)
	if (R.bError || Nf < 0) return FConvJson();
	R.Skip(int64(Nf) * 24 + 96);                                 // ToWorld, ToHeightmap
	const int32 Width = R.I32(), Height = R.I32();               // of the height map
	const int64 Count = int64(Width) * Height;                   // (these lists do not shrink when a map gets a smaller one)
	const int32 Nc = R.Index();
	const uint8* Colors = !R.bError && Width > 0 && Height > 0 && Nc >= Count ? R.Bytes(Count * 4) : nullptr;
	if (!Colors) return FConvJson();
	FConvJson D = FConvJson::Object();
	D.Set(TEXT("offset"), AddLight(Colors, Count * 4));
	D.Set(TEXT("count"), Count);
	++LitTerrains;
	return D;
}

FConvJson FConvMapExporter::ZoneAmbient(FConvObject* O)
{
	const FConvProp* Region = O->Prop(TEXT("Region"));
	const FConvProp* Zone = Region && Region->IsStruct() ? Region->Find(TEXT("Zone")) : nullptr;
	FConvObject* Z = Zone && Zone->IsRef() && Zone->Ref.IsSet() ? Zone->Ref.Load() : nullptr;
	const double Brightness = Z ? GN(Z, TEXT("AmbientBrightness"), 0.0) : 0.0;
	if (Brightness <= 0.0) return FConvJson();
	double Rgb[3];
	LightHsv((int32)GN(Z, TEXT("AmbientHue"), 0), (int32)GN(Z, TEXT("AmbientSaturation"), 255), Brightness, Rgb);
	FConvJson A = FConvJson::Array();
	for (int32 i = 0; i < 3; ++i) A.Add(FConvJson::RoundTo(Rgb[i], 5));
	return A;
}

void FConvMapExporter::WalkRefs(FConvObject* Obj, int32 Depth, TSet<FString>& Seen)
{
	TArray<FConvRef> Refs;
	Ex.CollectRefs(Obj->Props(), Refs);
	for (const FConvRef& R : Refs)
	{
		if (R.Index < 0)
		{
			const FString Cn = R.ClassName();
			if (Cn == TEXT("Class") || Cn == TEXT("Package")) continue;
			Dep(R);
			continue;
		}
		if (R.Pkg != Obj->Pkg && R.Index > 0)
		{
			Dep(R);
			continue;
		}
		const FString Key = FString::Printf(TEXT("%s|%d"), *R.Pkg->PathOnDisk, R.Index);
		if (Seen.Contains(Key)) continue;
		Seen.Add(Key);
		if (NoWalk().Contains(R.ClassName().ToLower())) continue;
		FConvObject* O = R.Load();
		if (!O) continue;
		if (!Ex.KindOf(O).IsEmpty())
		{
			Ex.ExportObject(O);
		}
		else if (Depth < 3 && !O->IsA(TEXT("Actor")))
		{
			WalkRefs(O, Depth + 1, Seen);
		}
	}
}

FIntPoint FConvMapExporter::TexSize(const FString& MatPath)
{
	if (const FIntPoint* Hit = SizeCache.Find(MatPath)) return *Hit;
	FIntPoint Out(256, 256);
	if (!MatPath.IsEmpty() && MatPath != TEXT("None"))
	{
		if (FConvObject* O = Mgr.ResolvePath(MatPath))
		{
			const FConvExporter::FMatResolve R = Ex.ResolveMaterial(O);
			if (R.BaseTexture) Out = Ex.TextureSize(R.BaseTexture);
		}
	}
	SizeCache.Add(MatPath, Out);
	return Out;
}

FIntPoint FConvMapExporter::SurfaceTexSize(const FString& MatPath)
{
	if (const FIntPoint* Hit = SurfaceSizeCache.Find(MatPath)) return *Hit;
	FIntPoint Out(0, 0);
	FConvObject* O = MatPath.IsEmpty() || MatPath == TEXT("None") ? nullptr : Mgr.ResolvePath(MatPath);
	for (int32 Depth = 0; O && Depth < 8; ++Depth)
	{
		if (O->IsA(TEXT("BitmapMaterial")))
		{
			Out = Ex.TextureSize(O);
			break;
		}
		const TCHAR* const Below = O->IsA(TEXT("Shader")) ? TEXT("Diffuse") : O->IsA(TEXT("Modifier")) ? TEXT("Material") : nullptr;
		const FConvProp* P = Below ? O->GetProp(Below) : nullptr;
		O = P && P->IsRef() && P->Ref.IsSet() ? P->Ref.Load() : nullptr;
	}
	SurfaceSizeCache.Add(MatPath, Out);
	return Out;
}

bool FConvMapExporter::MayBlend(const FString& MatPath)
{
	if (const bool* Hit = MayBlendCache.Find(MatPath)) return *Hit;
	FConvObject* O = MatPath.IsEmpty() || MatPath == TEXT("None") ? nullptr : Mgr.ResolvePath(MatPath);
	const FConvProp* Alpha = O && O->IsA(TEXT("BitmapMaterial")) ? O->GetProp(TEXT("bAlphaTexture")) : nullptr;
	return MayBlendCache.Add(MatPath, O && (!O->IsA(TEXT("BitmapMaterial")) || (Alpha && Alpha->Truthy())));
}

bool FConvMapExporter::ReadLevel(FConvPackage* Pkg, TArray<int32>& OutActors, int32& OutModel)
{
	OutModel = 0;
	bool bHaveActors = false;
	if (Pkg->ExportsOfClass({ TEXT("Level") }).Num())
	{
		FConvReader R;
		TArray<int32> A;
		if (Pkg->ReadActors(A, R))
		{
			for (int32 i = 0; i < 4; ++i) R.FString_();
			const int32 No = R.Index();
			for (int32 i = 0; i < No && !R.bError; ++i) R.FString_();
			R.I32();
			R.I32();
			int32 Model = R.Index();
			if (!R.bError)
			{
				if (Model <= 0 || Model - 1 >= Pkg->Exports.Num() || Pkg->ExportClassName(Model - 1) != TEXT("Model")) Model = 0;
				OutActors = A;
				OutModel = Model;
				bHaveActors = true;
			}
		}
		if (!bHaveActors)
		{
			Ex.Error(FString::Printf(TEXT("%s level header"), *Pkg->Name), R.bError ? R.Error : FString(TEXT("bad actor count")));
		}
	}
	if (!bHaveActors)
	{
		OutActors.Reset();
		for (int32 i = 0; i < Pkg->Exports.Num(); ++i)
		{
			if (Pkg->GetObject(i)->IsA(TEXT("Actor"))) OutActors.Add(i + 1);
		}
	}
	if (!OutModel)
	{
		int32 Best = -1;
		for (int32 I : Pkg->ExportsOfClass({ TEXT("Model") }))
		{
			if (Best < 0 || Pkg->Exports[I].Size > Pkg->Exports[Best].Size) Best = I;
		}
		OutModel = Best >= 0 ? Best + 1 : 0;
	}
	OutActors.RemoveAll([](int32 A) { return A <= 0; });
	return true;
}

FConvJson FConvMapExporter::ActorRecord(FConvObject* O, int32 Idx)
{
	const FConvProps& P = O->Props();
	FConvJson Rec = FConvJson::Object();
	Rec.Set(TEXT("index"), Idx);
	Rec.Set(TEXT("name"), O->Name());
	Rec.Set(TEXT("path"), O->Path());
	Rec.Set(TEXT("class"), O->ClassName());
	FConvJson Chain = FConvJson::Array();
	for (const FString& C : O->ClassChain()) Chain.Add(C);
	Rec.Set(TEXT("class_chain"), Chain);
	const FConvProp* Loc = O->Prop(TEXT("Location"));
	Rec.Set(TEXT("location"), Loc ? SvProp(Loc) : SvD(0, 0, 0));
	const FConvProp* Rot = O->Prop(TEXT("Rotation"));
	int32 R[3] = { 0, 0, 0 };
	if (Rot && Rot->Kind == FConvProp::EKind::Rotator) { R[0] = Rot->R[0]; R[1] = Rot->R[1]; R[2] = Rot->R[2]; }
	Rec.Set(TEXT("rotation"), RotToDeg(R));
	FConvJson Raw = FConvJson::Array();
	Raw.Add(R[0]); Raw.Add(R[1]); Raw.Add(R[2]);
	Rec.Set(TEXT("rotation_raw"), Raw);
	const bool bHidden = GB(O, TEXT("bHidden"), false);
	FConvJson Scale = GJ(O, TEXT("DrawScale"), FConvJson(1.0));
	if (!bHidden && O->IsA(TEXT("xPickUpBase")))
	{
		// (xPickUpBase.PostBeginPlay sets it back to that of the class)
		const FConvProp* Default = ConvFindProp(Mgr.ClassDefaults(O->Pkg, O->Export().ClassIndex), TEXT("DrawScale"));
		Scale = Default ? Ex.Jsonify(*Default) : FConvJson(1.0);
	}
	Rec.Set(TEXT("draw_scale"), Scale);
	const FConvProp* Ds3 = G(O, TEXT("DrawScale3D"));
	FConvJson Ds = FConvJson::Array();
	if (Ds3 && Ds3->Kind == FConvProp::EKind::Vector)
	{
		for (int32 i = 0; i < 3; ++i) Ds.Add(FConvJson::RoundTo(Ds3->V[i], 6));
	}
	else
	{
		Ds.Add(1.0); Ds.Add(1.0); Ds.Add(1.0);
	}
	Rec.Set(TEXT("draw_scale3d"), Ds);
	const FConvProp* Pp = G(O, TEXT("PrePivot"));
	Rec.Set(TEXT("pre_pivot"), Pp ? SvProp(Pp) : SvD(0, 0, 0));
	const FConvProp* DtP = G(O, TEXT("DrawType"));
	const int32 DrawType = DtP ? DtP->Int() : 1;
	Rec.Set(TEXT("draw_type"), DtP ? Ex.Jsonify(*DtP) : FConvJson(1));
	Rec.Set(TEXT("static_mesh"), FConvJson());
	Rec.Set(TEXT("tag"), GJ(O, TEXT("Tag"), FConvJson(O->ClassName())));
	Rec.Set(TEXT("event"), GJ(O, TEXT("Event"), FConvJson(TEXT("None"))));
	Rec.Set(TEXT("hidden"), bHidden);
	Rec.Set(TEXT("collision_radius"), FConvJson::RoundTo(GN(O, TEXT("CollisionRadius"), 0.0) * S, 4));
	Rec.Set(TEXT("collision_height"), FConvJson::RoundTo(GN(O, TEXT("CollisionHeight"), 0.0) * S, 4));
	const FConvProp* B = O->Prop(TEXT("Base"));
	Rec.Set(TEXT("base"), B && B->Truthy() ? RefJ(B) : FConvJson());
	if (DrawType == DT_StaticMesh || O->IsA(TEXT("StaticMeshActor"), TEXT("Mover")))
	{
		const FConvProp* Sm = G(O, TEXT("StaticMesh"));
		if (Sm && Sm->Truthy() && Sm->IsRef()) Rec.Set(TEXT("static_mesh"), Ex.Canon(Sm->Ref));
	}
	if (DrawType == DT_Mesh)
	{
		const FConvProp* Mesh = G(O, TEXT("Mesh"));
		if (Mesh && Mesh->Truthy() && Mesh->IsRef()) Rec.Set(TEXT("mesh"), Ex.Canon(Mesh->Ref));
	}
	const FConvProp* Skins = G(O, TEXT("Skins")); // (an empty array of its own: none, whatever the class has)
	if (Skins && Skins->IsArray() && Skins->A.Num())
	{
		FConvJson Sk = FConvJson::Array();
		for (const FConvProp& X : Skins->A) Sk.Add(X.IsRef() && X.Ref.IsSet() ? FConvJson(Ex.Canon(X.Ref)) : FConvJson());
		Rec.Set(TEXT("skins"), Sk);
	}
	// the light of a drawn mesh: baked vertex colours, zone ambient, glow, or none at all (bUnlit)
	if (Rec.Get(TEXT("static_mesh")).Truthy())
	{
		const FConvJson Baked = BakedMeshLight(O);
		if (!Baked.IsNull()) Rec.Set(TEXT("baked_light"), Baked);
		const FConvJson Ambient = ZoneAmbient(O);
		if (!Ambient.IsNull()) Rec.Set(TEXT("ambient"), Ambient);
		const int32 Glow = (int32)GN(O, TEXT("AmbientGlow"), 0);
		if (Glow > 0) Rec.Set(TEXT("ambient_glow"), Glow);
		if (GB(O, TEXT("bUnlit"), false)) Rec.Set(TEXT("unlit"), true);
		const double CullDistance = GN(O, TEXT("CullDistance"), 0.0);
		if (CullDistance > 0.0) Rec.Set(TEXT("cull_distance"), FConvJson::RoundTo(CullDistance * S, 4));
	}
	FConvJson Props = FConvJson::Object();
	for (const TPair<FString, FConvProp>& KV : P)
	{
		if (!SkipProps().Contains(BaseKey(KV.Key))) Props.O.Emplace(KV.Key, Ex.Jsonify(KV.Value));
	}
	Rec.Set(TEXT("properties"), Props);
	// inline subobjects the runtime needs (Emitter.Emitters: SpriteEmitter / MeshEmitter / BeamEmitter / SparkEmitter;
	// ScriptedSequence.Actions: ACTION_*), keyed by the reference string used in "properties"
	FConvJson Subs = FConvJson::Object();
	for (const TPair<FString, FConvProp>& KV : P)
	{
		const FString Key = BaseKey(KV.Key);
		if (Key != TEXT("Emitters") && Key != TEXT("Actions")) continue;
		TArray<const FConvProp*> Refs;
		if (KV.Value.IsArray()) { for (const FConvProp& X : KV.Value.A) Refs.Add(&X); }
		else Refs.Add(&KV.Value);
		for (const FConvProp* X : Refs)
		{
			if (!X->IsRef() || !X->Ref.IsSet()) continue;
			FConvObject* So = X->Ref.Load();
			if (!So || So->IsA(TEXT("Actor"))) continue;
			const FConvJson RefKey = Ex.Jsonify(*X);
			if (RefKey.Type != FConvJson::EType::String) continue;
			FConvJson Sub = FConvJson::Object();
			Sub.Set(TEXT("name"), So->Name());
			Sub.Set(TEXT("class"), So->ClassName());
			FConvJson SChain = FConvJson::Array();
			for (const FString& C : So->ClassChain()) SChain.Add(C);
			Sub.Set(TEXT("class_chain"), SChain);
			Sub.Set(TEXT("properties"), PropsJ(So));
			Subs.Set(RefKey.S, Sub);
			NoteDefaults(So);
		}
	}
	if (Subs.O.Num() > 0) Rec.Set(TEXT("subobjects"), Subs);
	NoteDefaults(O);
	return Rec;
}

void FConvMapExporter::NoteDefaults(FConvObject* O)
{
	// world behaviour classes only (static meshes, brushes and path nodes need no defaults)
	const bool bLighting = O->IsA(TEXT("Light"), TEXT("Projector"));
	if (!bLighting && !O->IsA(TEXT("Volume"), TEXT("ZoneInfo"), TEXT("Mover"), TEXT("Triggers"))
		&& !O->IsA(TEXT("Teleporter"), TEXT("Emitter"), TEXT("xEmitter"), TEXT("Keypoint"))
		&& !O->IsA(TEXT("ParticleEmitter"), TEXT("ScriptedAction"), TEXT("ScriptedSequence"), TEXT("Info")))
	{
		return;
	}
	const FString Cn = O->ClassName();
	if (ClassDefaultsJson.Has(Cn)) return;
	FConvJson Out = FConvJson::Object();
	if (bLighting)
	{
		// a corona skin or projector texture set by the class: no actor refers to it
		TArray<FConvRef> Refs;
		Ex.CollectRefs(Mgr.ClassDefaults(O->Pkg, O->Export().ClassIndex), Refs);
		for (const FConvRef& R : Refs) Dep(R);
	}
	for (const TPair<FString, FConvProp>& KV : Mgr.ClassDefaults(O->Pkg, O->Export().ClassIndex))
	{
		if (!SkipProps().Contains(BaseKey(KV.Key))) Out.O.Emplace(KV.Key, Ex.Jsonify(KV.Value));
	}
	ClassDefaultsJson.Set(Cn, Out);
}

FConvJson FConvMapExporter::Base(const FConvJson& Rec)
{
	FConvJson D = FConvJson::Object();
	D.Set(TEXT("actor"), Rec.Get(TEXT("name")));
	D.Set(TEXT("actor_index"), Rec.Get(TEXT("index")));
	D.Set(TEXT("class"), Rec.Get(TEXT("class")));
	D.Set(TEXT("location"), Rec.Get(TEXT("location")));
	D.Set(TEXT("rotation"), Rec.Get(TEXT("rotation")));
	return D;
}

static FConvJson RecS(const FConvJson& V)
{
	// _s() of a json value that came from a name / str
	if (V.Type != FConvJson::EType::String) return V.IsNull() ? FConvJson() : V;
	return (V.S.IsEmpty() || V.S == TEXT("None")) ? FConvJson() : V;
}

void FConvMapExporter::Marker(FConvObject* O, const FConvJson& Rec, FConvJson& M)
{
	const FConvProps& P = O->Props();
	auto Add = [&M](const TCHAR* Kind, FConvJson D) { M.Find(Kind)->Add(MoveTemp(D)); };
	if (O->IsA(TEXT("PlayerStart")))
	{
		FConvJson D = Base(Rec);
		D.Set(TEXT("team"), GJ(O, TEXT("TeamNumber"), FConvJson(0)));
		D.Set(TEXT("enabled"), GB(O, TEXT("bEnabled"), true));
		D.Set(TEXT("primary"), GB(O, TEXT("bPrimaryStart"), true));
		D.Set(TEXT("tag"), RecS(Rec.Get(TEXT("tag"))));
		D.Set(TEXT("event"), S_(G(O, TEXT("Event"))));
		Add(TEXT("player_starts"), D);
	}
	else if (O->IsA(TEXT("xWeaponBase")))
	{
		const FConvProp* Wt = ConvFindProp(P, TEXT("WeaponType"));
		FConvJson D = Base(Rec);
		D.Set(TEXT("weapon_class"), Wt && Wt->Truthy() ? ClassRefInfo(Wt) : FConvJson());
		D.Set(TEXT("weapon_class_property"), TEXT("WeaponType"));
		D.Set(TEXT("item"), ItemOf(Wt, true));
		D.Set(TEXT("spawn_height"), FConvJson::RoundTo(GN(O, TEXT("SpawnHeight"), 50.0) * S, 4));
		D.Set(TEXT("spiral"), Spiral(O));
		D.Set(TEXT("delayed"), IsDelayed(O, Wt));
		Add(TEXT("weapon_bases"), D);
	}
	else if (O->IsA(TEXT("WeaponLocker")))
	{
		FConvJson Ws = FConvJson::Array();
		const FConvProp* W = ConvFindProp(P, TEXT("Weapons"));
		if (W && W->IsArray())
		{
			for (const FConvProp& X : W->A)
			{
				if (!X.IsStruct()) continue;
				FConvJson E = FConvJson::Object();
				E.Set(TEXT("weapon_class"), ClassRefInfo(X.Find(TEXT("WeaponClass"))));
				const FConvProp* Ea = X.Find(TEXT("ExtraAmmo"));
				E.Set(TEXT("extra_ammo"), Ea ? Ex.Jsonify(*Ea) : FConvJson(0));
				E.Set(TEXT("item"), ItemOf(X.Find(TEXT("WeaponClass")), true));
				Ws.Add(E);
			}
		}
		FConvJson D = Base(Rec);
		D.Set(TEXT("weapons"), Ws);
		D.Set(TEXT("weapon_class_property"), TEXT("Weapons[].WeaponClass"));
		Add(TEXT("weapon_lockers"), D);
	}
	else if (O->IsA(TEXT("WildCardBase")))
	{
		FConvJson Cls = FConvJson::Array(), Items = FConvJson::Array();
		for (const auto* KV : SortedIndexed(P, TEXT("PickupClasses")))
		{
			if (!KV->Value.IsRef() || !KV->Value.Ref.IsSet()) continue;
			Cls.Add(ClassRefInfo(&KV->Value));
			Items.Add(ItemOf(&KV->Value));
		}
		FConvJson D = Base(Rec);
		D.Set(TEXT("powerup"), FConvJson());
		D.Set(TEXT("kind"), TEXT("wildcard"));
		D.Set(TEXT("pickup_classes"), Cls);
		D.Set(TEXT("powerup_property"), TEXT("PickupClasses[]"));
		D.Set(TEXT("items"), Items);
		D.Set(TEXT("spawn_height"), FConvJson::RoundTo(GN(O, TEXT("SpawnHeight"), 50.0) * S, 4));
		D.Set(TEXT("spiral"), Spiral(O));
		D.Set(TEXT("delayed"), IsDelayed(O));
		Add(TEXT("pickup_bases"), D);
	}
	else if (O->IsA(TEXT("xPickUpBase")))
	{
		const FConvProp* Pu = G(O, TEXT("PowerUp"));
		FConvJson Info = Pu && Pu->Truthy() ? ClassRefInfo(Pu) : FConvJson();
		FString Kind = TEXT("none");
		if (Info.Truthy())
		{
			TArray<FString> Chain;
			for (const FConvJson& C : Info.Get(TEXT("class_chain")).A) Chain.Add(C.S);
			Kind = PickupKind(Chain);
		}
		FConvJson D = Base(Rec);
		D.Set(TEXT("powerup"), Info);
		D.Set(TEXT("kind"), Kind);
		D.Set(TEXT("powerup_property"), TEXT("PowerUp"));
		D.Set(TEXT("item"), ItemOf(Pu));
		D.Set(TEXT("spawn_height"), FConvJson::RoundTo(GN(O, TEXT("SpawnHeight"), 50.0) * S, 4));
		D.Set(TEXT("spiral"), Spiral(O));
		D.Set(TEXT("delayed"), IsDelayed(O));
		Add(TEXT("pickup_bases"), D);
	}
	else if (O->IsA(TEXT("Pickup")))
	{
		const FConvProp* It = G(O, TEXT("InventoryType"));
		FConvJson D = Base(Rec);
		D.Set(TEXT("kind"), PickupKind(O->ClassChain()));
		D.Set(TEXT("inventory_type"), It && It->Truthy() ? RefJ(It) : FConvJson());
		D.Set(TEXT("item"), Item([this, O](const TCHAR* K) { return G(O, K); }));
		Add(TEXT("pickups"), D);
	}
	else if (O->IsA(TEXT("JumpPad")))
	{
		const FConvProp* Tgt = ConvFindProp(P, TEXT("JumpTarget"));
		const FConvProp* Jv = G(O, TEXT("JumpVelocity"));
		float V[3] = { 0, 0, 0 };
		if (Jv && Jv->Kind == FConvProp::EKind::Vector) { V[0] = Jv->V[0]; V[1] = Jv->V[1]; V[2] = Jv->V[2]; }
		FConvJson D = Base(Rec);
		const bool bTgt = Tgt && Tgt->Truthy();
		D.Set(TEXT("jump_target"), bTgt && Tgt->IsRef() ? FConvJson(Tgt->Ref.Name()) : FConvJson());
		D.Set(TEXT("jump_target_location"), bTgt ? ActorLocation(Tgt) : FConvJson());
		D.Set(TEXT("jump_velocity"), Sv(V));
		FConvJson Raw = FConvJson::Array();
		for (int32 i = 0; i < 3; ++i) Raw.Add(FConvJson::RoundTo(V[i], 6));
		D.Set(TEXT("jump_velocity_raw"), Raw);
		D.Set(TEXT("jump_z_modifier"), GJ(O, TEXT("JumpZModifier"), FConvJson(1.0)));
		Add(TEXT("jump_pads"), D);
	}
	else if (O->IsA(TEXT("Teleporter")))
	{
		FConvJson D = Base(Rec);
		D.Set(TEXT("url"), GJ(O, TEXT("URL"), FConvJson(TEXT(""))));
		D.Set(TEXT("tag"), Rec.Get(TEXT("tag")));
		D.Set(TEXT("enabled"), GB(O, TEXT("bEnabled"), true));
		Add(TEXT("teleporters"), D);
	}
	else if (O->IsA(TEXT("CTFBase")))
	{
		const FString Cn = O->ClassName().ToLower();
		FConvJson D = Base(Rec);
		D.Set(TEXT("team"), Cn.Contains(TEXT("red")) ? FConvJson(0) : Cn.Contains(TEXT("blue")) ? FConvJson(1) : GJ(O, TEXT("DefenderTeamIndex"), FConvJson(0)));
		D.Set(TEXT("draw_scale"), GJ(O, TEXT("DrawScale"), FConvJson(1.2)));
		D.Set(TEXT("ambient_glow"), GJ(O, TEXT("AmbientGlow"), FConvJson(0)));
		D.Set(TEXT("unlit"), GB(O, TEXT("bUnlit"), false));
		Add(TEXT("flag_bases"), D);
	}
	else if (O->IsA(TEXT("xBombSpawn")))
	{
		Add(TEXT("bomb_spawns"), Base(Rec));
	}
	else if (O->IsA(TEXT("xBombDelivery")))
	{
		FConvJson D = Base(Rec);
		D.Set(TEXT("team"), G(O, TEXT("Team")) ? GJ(O, TEXT("Team")) : GJ(O, TEXT("DefenderTeamIndex"), FConvJson(0)));
		D.Set(TEXT("touchdown_difficulty"), GJ(O, TEXT("TouchDownDifficulty")));
		D.Set(TEXT("tag"), S_(G(O, TEXT("Tag"))));
		D.Set(TEXT("event"), S_(G(O, TEXT("Event"))));
		Add(TEXT("bomb_deliveries"), D);
	}
	else if (O->IsA(TEXT("xDomPoint"), TEXT("DominationPoint")))
	{
		const FString Cn = O->ClassName().ToLower();
		FConvJson Letter;
		if (Cn.EndsWith(TEXT("a")) && Cn.Contains(TEXT("dompoint"))) Letter = TEXT("A");
		else if (Cn.EndsWith(TEXT("b")) && Cn.Contains(TEXT("dompoint"))) Letter = TEXT("B");
		FConvJson D = Base(Rec);
		D.Set(TEXT("point_name"), GJ(O, TEXT("PointName"), FConvJson(TEXT(""))));
		D.Set(TEXT("letter"), Letter);
		D.Set(TEXT("primary_team"), GJ(O, TEXT("PrimaryTeam")));
		D.Set(TEXT("defender_team"), GJ(O, TEXT("DefenderTeamIndex"), FConvJson(255)));
		D.Set(TEXT("controllable"), GB(O, TEXT("bControllable"), true));
		D.Set(TEXT("control_event"), S_(G(O, TEXT("ControlEvent"))));
		D.Set(TEXT("tag"), S_(G(O, TEXT("Tag"))));
		D.Set(TEXT("event"), S_(G(O, TEXT("Event"))));
		Add(TEXT("domination_points"), D);
	}
	else if (O->IsA(TEXT("GameObjective")))
	{
		FConvJson D = Base(Rec);
		D.Set(TEXT("defender_team"), GJ(O, TEXT("DefenderTeamIndex"), FConvJson(0)));
		D.Set(TEXT("objective_name"), GJ(O, TEXT("ObjectiveName"), FConvJson(TEXT(""))));
		for (TPair<FString, FConvJson>& KV : ObjectiveFields(O, Rec).O) D.Set(KV.Key, KV.Value);
		Add(TEXT("game_objectives"), D);
	}
	else if (O->IsA(TEXT("LiftCenter"), TEXT("LiftExit")))
	{
		FConvJson D = Base(Rec);
		D.Set(TEXT("lift_tag"), GJ(O, TEXT("LiftTag"), FConvJson(TEXT("None"))));
		Add(TEXT("lifts"), D);
	}
	else if (O->IsA(TEXT("InventorySpot"))) Add(TEXT("inventory_spots"), Base(Rec));
	else if (O->IsA(TEXT("JumpSpot"), TEXT("JumpDest"))) Add(TEXT("jump_spots"), Base(Rec));
	else if (O->IsA(TEXT("PathNode"))) Add(TEXT("path_nodes"), Base(Rec));
	else if (O->IsA(TEXT("NavigationPoint"))) Add(TEXT("other_nav_points"), Base(Rec));
	else if (O->IsA(TEXT("Light")))
	{
		const int32 Hue = (int32)GN(O, TEXT("LightHue"), 0), Sat = (int32)GN(O, TEXT("LightSaturation"), 255);
		const double Rad = GN(O, TEXT("LightRadius"), 64.0);
		const FConvProp* Lt = G(O, TEXT("LightType"));
		const FConvProp* Le = G(O, TEXT("LightEffect"));
		static const TCHAR* Types[] = { TEXT("None"), TEXT("Steady"), TEXT("Pulse"), TEXT("Blink"), TEXT("Flicker"), TEXT("Strobe"), TEXT("BackdropLight"),
			TEXT("SubtlePulse"), TEXT("TexturePaletteOnce"), TEXT("TexturePaletteLoop"), TEXT("FadeOut") };
		static const TCHAR* Effects[] = { TEXT("None"), TEXT("TorchWaver"), TEXT("FireWaver"), TEXT("WateryShimmer"), TEXT("Searchlight"), TEXT("SlowWave"),
			TEXT("FastWave"), TEXT("CloudCast"), TEXT("StaticSpot"), TEXT("Shock"), TEXT("Disco"), TEXT("Warp"), TEXT("Spotlight"), TEXT("NonIncidence"),
			TEXT("Shell"), TEXT("OmniBumpMap"), TEXT("Interference"), TEXT("Cylinder"), TEXT("Rotor"), TEXT("Negative"), TEXT("Sunlight"), TEXT("QuadraticNonIncidence") };
		const int32 LtV = Lt ? Lt->Int() : 1, LeV = Le ? Le->Int() : 0;
		FConvJson D = Base(Rec);
		D.Set(TEXT("light_type"), LtV >= 0 && LtV <= 10 ? FConvJson(Types[LtV]) : FConvJson(LtV));
		D.Set(TEXT("light_effect"), LeV >= 0 && LeV <= 21 ? FConvJson(Effects[LeV]) : FConvJson(LeV));
		D.Set(TEXT("brightness"), GJ(O, TEXT("LightBrightness"), FConvJson(64.0)));
		D.Set(TEXT("hue"), GJ(O, TEXT("LightHue"), FConvJson(0)));
		D.Set(TEXT("saturation"), GJ(O, TEXT("LightSaturation"), FConvJson(255)));
		D.Set(TEXT("color_rgb"), HsvColor(Hue, Sat));
		D.Set(TEXT("radius"), GJ(O, TEXT("LightRadius"), FConvJson(64.0)));
		D.Set(TEXT("radius_world"), FConvJson::RoundTo(FConvJson::RoundTo(25.0 * (Rad + 1.0) * S, 3), 6));
		D.Set(TEXT("cone"), GJ(O, TEXT("LightCone"), FConvJson(128)));
		D.Set(TEXT("dynamic"), GB(O, TEXT("bDynamicLight"), false));
		D.Set(TEXT("directional"), GB(O, TEXT("bDirectional"), false) || O->IsA(TEXT("Spotlight"), TEXT("Sunlight")));
		D.Set(TEXT("sunlight"), O->IsA(TEXT("Sunlight")));
		Add(TEXT("lights"), D);
	}
	else if (O->IsA(TEXT("ZoneInfo")))
	{
		if (O->IsA(TEXT("LevelInfo"))) return;
		const FConvProp* Kz = ConvFindProp(P, TEXT("KillZ"));
		FConvJson D = Base(Rec);
		D.Set(TEXT("sky_zone"), O->IsA(TEXT("SkyZoneInfo")));
		D.Set(TEXT("zone_tag"), GJ(O, TEXT("ZoneTag"), FConvJson(TEXT("None"))));
		D.Set(TEXT("kill_z"), Kz ? FConvJson(FConvJson::RoundTo(Kz->Num() * S, 4)) : FConvJson());
		D.Set(TEXT("soft_kill_z"), GB(O, TEXT("bSoftKillZ"), false));
		D.Set(TEXT("distance_fog"), GB(O, TEXT("bDistanceFog"), false));
		D.Set(TEXT("fog_color"), GJ(O, TEXT("DistanceFogColor")));
		D.Set(TEXT("fog_start"), GJ(O, TEXT("DistanceFogStart")));
		D.Set(TEXT("fog_end"), GJ(O, TEXT("DistanceFogEnd")));
		D.Set(TEXT("ambient_brightness"), GJ(O, TEXT("AmbientBrightness"), FConvJson(0)));
		D.Set(TEXT("ambient_hue"), GJ(O, TEXT("AmbientHue"), FConvJson(0)));
		D.Set(TEXT("ambient_saturation"), GJ(O, TEXT("AmbientSaturation"), FConvJson(255)));
		D.Set(TEXT("terrain_zone"), GB(O, TEXT("bTerrainZone"), false));
		Add(TEXT("zones"), D);
	}
	else if (O->IsA(TEXT("Volume"))) Add(TEXT("volumes"), Volume(O, Rec));
	else if (O->IsA(TEXT("TerrainInfo"))) Add(TEXT("terrains"), Terrain(O, Rec));
	else if (O->IsA(TEXT("AmbientSound")))
	{
		const FConvProp* Snd = G(O, TEXT("AmbientSound"));
		FConvJson D = Base(Rec);
		D.Set(TEXT("sound"), Snd && Snd->Truthy() ? RefJ(Snd) : FConvJson());
		D.Set(TEXT("radius"), GJ(O, TEXT("SoundRadius")));
		D.Set(TEXT("volume"), GJ(O, TEXT("SoundVolume")));
		Add(TEXT("ambient_sounds"), D);
	}
	if (O->IsA(TEXT("Mover")))
	{
		static const TCHAR* Events[] = { TEXT("OpeningEvent"), TEXT("OpenedEvent"), TEXT("ClosingEvent"), TEXT("ClosedEvent"), TEXT("LoopEvent"),
			TEXT("BumpEvent"), TEXT("PlayerBumpEvent"), TEXT("ReturnGroup") };
		FConvJson Te = FConvJson::Object();
		for (const TCHAR* K : Events)
		{
			FConvJson V = S_(G(O, K));
			if (V.Truthy()) Te.Set(K, V);
		}
		FConvJson Kp = FConvJson::Array(), Kr = FConvJson::Array();
		for (const auto* KV : SortedIndexed(P, TEXT("KeyPos"))) Kp.Add(SvProp(&KV->Value));
		for (const auto* KV : SortedIndexed(P, TEXT("KeyRot")))
		{
			int32 R[3] = { 0, 0, 0 };
			if (KV->Value.Kind == FConvProp::EKind::Rotator) { R[0] = KV->Value.R[0]; R[1] = KV->Value.R[1]; R[2] = KV->Value.R[2]; }
			Kr.Add(RotToDeg(R));
		}
		FConvJson D = Base(Rec);
		D.Set(TEXT("tag"), RecS(Rec.Get(TEXT("tag"))));
		D.Set(TEXT("event"), S_(G(O, TEXT("Event"))));
		D.Set(TEXT("trigger_events"), Te);
		D.Set(TEXT("bump_type"), GJ(O, TEXT("BumpType")));
		D.Set(TEXT("stay_open_time"), GJ(O, TEXT("StayOpenTime")));
		D.Set(TEXT("trigger_once_only"), GB(O, TEXT("bTriggerOnceOnly"), false));
		D.Set(TEXT("damage_triggered"), GB(O, TEXT("bDamageTriggered"), false));
		D.Set(TEXT("static_mesh"), Rec.Get(TEXT("static_mesh")));
		D.Set(TEXT("key_num"), GJ(O, TEXT("NumKeys"), FConvJson(0)));
		D.Set(TEXT("key_pos"), Kp);
		D.Set(TEXT("key_rot"), Kr);
		D.Set(TEXT("move_time"), GJ(O, TEXT("MoveTime"), FConvJson(1.0)));
		D.Set(TEXT("initial_state"), GJ(O, TEXT("InitialState")));
		Add(TEXT("movers"), D);
	}
}

FConvJson FConvMapExporter::ObjectiveFields(FConvObject* O, const FConvJson& Rec)
{
	FConvJson D = FConvJson::Object();
	D.Set(TEXT("objective_type"), ObjectiveType(O->ClassChain()));
	D.Set(TEXT("tag"), RecS(Rec.Get(TEXT("tag"))));
	D.Set(TEXT("event"), S_(G(O, TEXT("Event"))));
	D.Set(TEXT("defense_priority"), GJ(O, TEXT("DefensePriority"), FConvJson(0)));
	D.Set(TEXT("objective_priority"), GJ(O, TEXT("ObjectivePriority"), FConvJson(0)));
	D.Set(TEXT("description"), GJ(O, TEXT("ObjectiveDescription"), FConvJson(TEXT(""))));
	D.Set(TEXT("info_attacker"), GJ(O, TEXT("Objective_Info_Attacker"), FConvJson(TEXT(""))));
	D.Set(TEXT("info_defender"), GJ(O, TEXT("Objective_Info_Defender"), FConvJson(TEXT(""))));
	D.Set(TEXT("destruction_message"), GJ(O, TEXT("DestructionMessage"), FConvJson(TEXT(""))));
	D.Set(TEXT("use_description"), GJ(O, TEXT("UseDescription")));
	D.Set(TEXT("score"), GJ(O, TEXT("Score"), FConvJson(5)));
	D.Set(TEXT("optional"), GB(O, TEXT("bOptionalObjective"), false));
	D.Set(TEXT("initially_active"), GB(O, TEXT("bInitiallyActive"), true));
	D.Set(TEXT("bot_only"), GB(O, TEXT("bBotOnlyObjective"), false));
	D.Set(TEXT("team_controlled"), GB(O, TEXT("bTeamControlled"), false));
	D.Set(TEXT("trigger_once_only"), GB(O, TEXT("bTriggerOnceOnly"), false));
	D.Set(TEXT("must_board_vehicle_first"), GB(O, TEXT("bMustBoardVehicleFirst"), false));
	D.Set(TEXT("defense_script_tags"), S_(G(O, TEXT("DefenseScriptTags"))));
	D.Set(TEXT("area_volume_tag"), S_(G(O, TEXT("AreaVolumeTag"))));
	D.Set(TEXT("critical_volume_tag"), S_(G(O, TEXT("CriticalObjectiveVolumeTag"))));
	D.Set(TEXT("physical_actors_tag"), S_(G(O, TEXT("PhysicalObjectiveActorsTag"))));
	D.Set(TEXT("vehicle_path_name"), S_(G(O, TEXT("VehiclePathName"))));
	D.Set(TEXT("end_camera_tag"), S_(G(O, TEXT("EndCameraTag"))));
	D.Set(TEXT("icon"), RefJ(G(O, TEXT("ObjectiveTypeIcon"))));
	FConvJson Ann = FConvJson::Object();
	for (const TCHAR* K : { TEXT("Announcer_ObjectiveInfo"), TEXT("Announcer_DisabledObjective"), TEXT("Announcer_DefendObjective") })
	{
		FConvJson V = RefJ(G(O, K));
		if (V.Truthy()) Ann.Set(K, V);
	}
	D.Set(TEXT("announcer"), Ann);
	if (O->IsA(TEXT("DestroyableObjective")))
	{
		D.Set(TEXT("damage_capacity"), GJ(O, TEXT("DamageCapacity"), FConvJson(100)));
		D.Set(TEXT("health"), GJ(O, TEXT("Health")));
		D.Set(TEXT("can_defender_damage"), GB(O, TEXT("bCanDefenderDamage"), false));
		D.Set(TEXT("damage_event"), S_(G(O, TEXT("TakeDamageEvent"))));
		D.Set(TEXT("damage_event_threshold"), GJ(O, TEXT("DamageEventThreshold")));
		D.Set(TEXT("link_heal_mult"), GJ(O, TEXT("LinkHealMult")));
		D.Set(TEXT("constraint_pawn_class"), RefJ(G(O, TEXT("ConstraintPawnClass"))));
	}
	if (O->IsA(TEXT("ProximityObjective")))
	{
		D.Set(TEXT("constraint_pawn_class"), RefJ(G(O, TEXT("ConstraintPawnClass"))));
	}
	if (O->IsA(TEXT("DestroyVehicleObjective")))
	{
		FConvJson V = S_(G(O, TEXT("VehicleFactoryName")));
		D.Set(TEXT("vehicle_factory_tag"), V.Truthy() ? V : S_(G(O, TEXT("VehicleFactoryTag"))));
	}
	return D;
}

FConvJson FConvMapExporter::CoreFields(FConvObject* O, const FConvJson& Rec)
{
	const FConvProp* TeamP = G(O, TEXT("DefenderTeamIndex"));
	const int32 Team = TeamP ? TeamP->Int() : 0;
	const bool bNeutral = GB(O, TEXT("bStartNeutral"), false) || O->IsA(TEXT("ONSPowerNodeNeutral"));
	const bool bNode = O->IsA(TEXT("ONSPowerNode"));
	const bool bN = bNeutral && bNode;
	FConvJson D = Base(Rec);
	D.Set(TEXT("is_node"), bNode);
	D.Set(TEXT("final_core"), GB(O, TEXT("bFinalCore"), false));
	D.Set(TEXT("team"), bN ? FConvJson(255) : (TeamP ? Ex.Jsonify(*TeamP) : FConvJson(0)));
	D.Set(TEXT("team_name"), TeamName(bN ? 255 : Team));
	D.Set(TEXT("start_neutral"), bNeutral);
	D.Set(TEXT("node_num"), GJ(O, TEXT("NodeNum")));
	D.Set(TEXT("linked_nodes"), Names_(G(O, TEXT("LinkedNodes"))));
	D.Set(TEXT("construction_time"), GJ(O, TEXT("ConstructionTime")));
	D.Set(TEXT("tag"), RecS(Rec.Get(TEXT("tag"))));
	D.Set(TEXT("event"), S_(G(O, TEXT("Event"))));
	D.Set(TEXT("destroyed_event"), S_(G(O, TEXT("DestroyedEvent"))));
	D.Set(TEXT("constructed_event"), S_(G(O, TEXT("ConstructedEvent"))));
	D.Set(TEXT("red_activation_event"), S_(G(O, TEXT("RedActivationEventName"))));
	D.Set(TEXT("blue_activation_event"), S_(G(O, TEXT("BlueActivationEventName"))));
	D.Set(TEXT("area_volume_tag"), S_(G(O, TEXT("AreaVolumeTag"))));
	D.Set(TEXT("defense_script_tags"), S_(G(O, TEXT("DefenseScriptTags"))));
	D.Set(TEXT("properties"), PropsJ(O));
	return D;
}

void FConvMapExporter::ExtraMarker(FConvObject* O, const FConvJson& Rec, FConvJson& M)
{
	auto Add = [&M](const TCHAR* Kind, FConvJson D) { M.Find(Kind)->Add(MoveTemp(D)); };
	auto ObjectiveTags = [&]()
	{
		FConvJson Out = FConvJson::Array();
		for (const auto* KV : SortedIndexed(O->Props(), TEXT("ObjectiveTag")))
		{
			FConvJson N = S_(&KV->Value);
			if (N.Truthy()) Out.Add(N);
		}
		return Out;
	};
	if (O->IsA(TEXT("SVehicleFactory")))
	{
		const bool bOns = O->IsA(TEXT("ONSVehicleFactory"));
		const bool bAssault = O->IsA(TEXT("ASVehicleFactory"));
		const FConvProp* Vc = G(O, TEXT("VehicleClass"));
		const bool bVc = Vc && Vc->IsRef() && Vc->Ref.IsSet();
		FConvJson Team, Respawn;
		if (bAssault)
		{
			Team = GJ(O, TEXT("VehicleTeam"), FConvJson(1));
			Respawn = GJ(O, TEXT("RespawnDelay"), FConvJson(3.0));
		}
		else
		{
			Team = GJ(O, TEXT("TeamNum"), FConvJson(0));
			Respawn = GJ(O, TEXT("RespawnTime"), FConvJson(15.0));
		}
		FConvJson D = Base(Rec);
		D.Set(TEXT("kind"), bOns ? TEXT("onslaught") : bAssault ? TEXT("assault") : TEXT("other"));
		D.Set(TEXT("vehicle_class"), bVc ? ClassRefInfo(Vc) : FConvJson());
		D.Set(TEXT("vehicle_class_name"), bVc ? FConvJson(Vc->Ref.Name()) : S_(G(O, TEXT("VehicleClassStr"))));
		D.Set(TEXT("vehicle_class_str"), S_(G(O, TEXT("VehicleClassStr"))));
		D.Set(TEXT("team"), Team);
		D.Set(TEXT("team_name"), TeamName(Team.Type == FConvJson::EType::Int ? (int32)Team.I : -999999));
		if (Team.Type != FConvJson::EType::Int)
		{
			TArray<ANSICHAR> Buf;
			Team.Write(Buf, -1);
			Buf.Add(0);
			D.Set(TEXT("team_name"), FString(ANSI_TO_TCHAR(Buf.GetData())));
		}
		D.Set(TEXT("respawn_time"), Respawn);
		D.Set(TEXT("max_vehicle_count"), GJ(O, TEXT("MaxVehicleCount"), FConvJson(1)));
		D.Set(TEXT("tag"), RecS(Rec.Get(TEXT("tag"))));
		D.Set(TEXT("event"), S_(G(O, TEXT("Event"))));
		if (bOns)
		{
			D.Set(TEXT("active"), GB(O, TEXT("bActive"), false));
			D.Set(TEXT("never_activate"), GB(O, TEXT("bNeverActivate"), false));
			D.Set(TEXT("reverse_blue_team_direction"), GB(O, TEXT("bReverseBlueTeamDirection"), false));
			D.Set(TEXT("pre_spawn"), GB(O, TEXT("bPreSpawn"), false));
		}
		if (bAssault)
		{
			D.Set(TEXT("enabled"), GB(O, TEXT("bEnabled"), true));
			D.Set(TEXT("vehicle_health"), GJ(O, TEXT("VehicleHealth")));
			D.Set(TEXT("respawn_when_destroyed"), GB(O, TEXT("bRespawnWhenDestroyed"), false));
			D.Set(TEXT("team_locked"), GB(O, TEXT("bVehicleTeamLock"), false));
			D.Set(TEXT("key_vehicle"), GB(O, TEXT("bKeyVehicle"), false));
			D.Set(TEXT("triggered_function"), GJ(O, TEXT("TriggeredFunction")));
			D.Set(TEXT("vehicle_tag"), S_(G(O, TEXT("VehicleTag"))));
			D.Set(TEXT("vehicle_event"), S_(G(O, TEXT("VehicleEvent"))));
			D.Set(TEXT("vehicle_possessed_event"), S_(G(O, TEXT("VehiclePossessedEvent"))));
			D.Set(TEXT("next_factory_tag"), S_(G(O, TEXT("NextFactoryTag"))));
			D.Set(TEXT("objective_tags"), ObjectiveTags());
		}
		D.Set(TEXT("properties"), PropsJ(O));
		Add(TEXT("vehicle_factories"), D);
	}
	else if (O->IsA(TEXT("Vehicle")) || O->IsA(TEXT("ONSWeaponPawn")))
	{
		FConvJson D = Base(Rec);
		D.Set(TEXT("team"), GJ(O, TEXT("Team")));
		FConvJson Chain = FConvJson::Array();
		for (const FString& C : O->ClassChain()) Chain.Add(C);
		D.Set(TEXT("class_chain"), Chain);
		D.Set(TEXT("tag"), RecS(Rec.Get(TEXT("tag"))));
		D.Set(TEXT("properties"), PropsJ(O));
		Add(TEXT("vehicles"), D);
	}
	if (O->IsA(TEXT("ONSPowerCore")))
	{
		Add(O->IsA(TEXT("ONSPowerNode")) ? TEXT("power_nodes") : TEXT("power_cores"), CoreFields(O, Rec));
	}
	if (O->IsA(TEXT("ONSPowerLinkOfficialSetup"), TEXT("ONSPowerLinkCustomSetup"), TEXT("ONSPowerLinkSetup")))
	{
		FConvJson Links = FConvJson::Array();
		const FConvProp* Ls = G(O, TEXT("LinkSetups"));
		if (Ls && Ls->IsArray())
		{
			for (const FConvProp& St : Ls->A)
			{
				if (!St.IsStruct()) continue;
				FConvJson L = FConvJson::Object();
				L.Set(TEXT("base_node"), S_(St.Find(TEXT("BaseNode"))));
				L.Set(TEXT("linked_nodes"), Names_(St.Find(TEXT("LinkedNodes"))));
				Links.Add(L);
			}
		}
		FConvJson D = Base(Rec);
		D.Set(TEXT("setup_name"), GJ(O, TEXT("SetupName"), O->IsA(TEXT("ONSPowerLinkOfficialSetup")) ? FConvJson(TEXT("Default")) : FConvJson()));
		D.Set(TEXT("custom"), O->IsA(TEXT("ONSPowerLinkCustomSetup")));
		D.Set(TEXT("links"), Links);
		Add(TEXT("power_link_setups"), D);
	}
	if (O->IsA(TEXT("PlayerSpawnManager")))
	{
		FConvJson D = Base(Rec);
		D.Set(TEXT("tag"), RecS(Rec.Get(TEXT("tag"))));
		D.Set(TEXT("enabled"), GB(O, TEXT("bEnabled"), true));
		D.Set(TEXT("player_start_team"), GJ(O, TEXT("PlayerStartTeam"), FConvJson(0)));
		D.Set(TEXT("assault_team"), GJ(O, TEXT("AssaultTeam"), FConvJson(0)));
		D.Set(TEXT("allow_teleporting"), GB(O, TEXT("bAllowTeleporting"), true));
		D.Set(TEXT("disabled_vehicle_factories_tags"), Names_(G(O, TEXT("DisabledVehicleFactoriesTag"))));
		D.Set(TEXT("forced_pawn_class"), RefJ(G(O, TEXT("ForcedPawnClass"))));
		D.Set(TEXT("override_pawn_class"), GJ(O, TEXT("OverridePawnClass")));
		Add(TEXT("spawn_managers"), D);
	}
	if (O->IsA(TEXT("InvasionPoint")) || O->ClassName().ToLower().Contains(TEXT("invasion")))
	{
		FConvJson D = Base(Rec);
		D.Set(TEXT("tag"), RecS(Rec.Get(TEXT("tag"))));
		D.Set(TEXT("properties"), PropsJ(O));
		Add(TEXT("invasion_spawns"), D);
	}
	if (O->IsA(TEXT("Monster")))
	{
		FConvJson D = Base(Rec);
		D.Set(TEXT("tag"), RecS(Rec.Get(TEXT("tag"))));
		FConvJson Chain = FConvJson::Array();
		for (const FString& C : O->ClassChain()) Chain.Add(C);
		D.Set(TEXT("class_chain"), Chain);
		Add(TEXT("monsters"), D);
	}
	const FString Cn = O->ClassName().ToLower();
	if (O->IsA(TEXT("Triggers"), TEXT("ScriptedTrigger"), TEXT("DestroyableTrigger"), TEXT("ASCriticalObjectiveVolume"))
		|| (Cn.Contains(TEXT("trigger")) && !O->IsA(TEXT("NavigationPoint"))))
	{
		FConvJson D = Base(Rec);
		D.Set(TEXT("tag"), RecS(Rec.Get(TEXT("tag"))));
		D.Set(TEXT("event"), S_(G(O, TEXT("Event"))));
		FConvJson Chain = FConvJson::Array();
		for (const FString& C : O->ClassChain()) Chain.Add(C);
		D.Set(TEXT("class_chain"), Chain);
		D.Set(TEXT("initially_active"), GB(O, TEXT("bInitiallyActive"), true));
		D.Set(TEXT("trigger_type"), GJ(O, TEXT("TriggerType")));
		D.Set(TEXT("initial_state"), S_(G(O, TEXT("InitialState"))));
		D.Set(TEXT("message"), GJ(O, TEXT("Message")));
		D.Set(TEXT("objective_tags"), ObjectiveTags());
		D.Set(TEXT("team"), G(O, TEXT("Team")) ? GJ(O, TEXT("Team")) : GJ(O, TEXT("TeamNum")));
		D.Set(TEXT("health"), GJ(O, TEXT("Health")));
		D.Set(TEXT("collision_radius"), Rec.Get(TEXT("collision_radius")));
		D.Set(TEXT("collision_height"), Rec.Get(TEXT("collision_height")));
		D.Set(TEXT("properties"), PropsJ(O));
		if (O->IsA(TEXT("ScriptedSequence")))
		{
			FConvJson Acts = FConvJson::Array();
			TArray<FString> Outs;
			const FConvProp* A = G(O, TEXT("Actions"));
			if (A && A->IsArray())
			{
				for (const FConvProp& R : A->A)
				{
					if (!R.IsRef() || !R.Ref.IsSet()) continue;
					FConvObject* Ao = R.Ref.Load();
					if (!Ao) continue;
					FConvJson Aj = FConvJson::Object();
					Aj.Set(TEXT("class"), Ao->ClassName());
					Aj.Set(TEXT("properties"), Ex.JsonifyProps(Ao->Props()));
					Acts.Add(Aj);
					for (const TPair<FString, FConvProp>& KV : Ao->Props())
					{
						const FString Kl = KV.Key.ToLower();
						if (KV.Value.Kind == FConvProp::EKind::Str && !KV.Value.S.IsEmpty() && KV.Value.S != TEXT("None")
							&& (Kl.Contains(TEXT("event")) || Kl.Contains(TEXT("tag"))))
						{
							Outs.Add(KV.Value.S);
						}
					}
				}
			}
			D.Set(TEXT("actions"), Acts);
			ActionOuts.Add(Rec.GetString(TEXT("name")), Outs);
		}
		Add(TEXT("triggers"), D);
	}
}

void FConvMapExporter::PostMarkers(FConvJson& M)
{
	// --- Onslaught links
	TArray<FConvJson*> Cores;
	for (FConvJson& C : M.Find(TEXT("power_cores"))->A) Cores.Add(&C);
	for (FConvJson& C : M.Find(TEXT("power_nodes"))->A) Cores.Add(&C);
	TSet<FString> Names;
	for (FConvJson* C : Cores) Names.Add(C->GetString(TEXT("actor")));
	TSet<TPair<FString, FString>> Pairs;
	FConvJson Source;
	auto AddPair = [&Pairs](const FString& A, const FString& B)
	{
		Pairs.Add(CmpStr(A, B) <= 0 ? TPair<FString, FString>(A, B) : TPair<FString, FString>(B, A));
	};
	auto AddSetup = [&](const FConvJson& Setup)
	{
		for (const FConvJson& L : Setup.Get(TEXT("links")).A)
		{
			for (const FConvJson& N : L.Get(TEXT("linked_nodes")).A)
			{
				const FConvJson& Bn = L.Get(TEXT("base_node"));
				if (Bn.Truthy() && N.Truthy()) AddPair(Bn.S, N.S);
			}
		}
	};
	FConvJson& Setups = *M.Find(TEXT("power_link_setups"));
	const FConvJson* Default = nullptr;
	for (const FConvJson& Setup : Setups.A)
	{
		const FConvJson& Sn = Setup.Get(TEXT("setup_name"));
		FString Name_ = Sn.Truthy() && Sn.Type == FConvJson::EType::String ? Sn.S : FString(TEXT("Default"));
		if (!Setup.Get(TEXT("custom")).B && Name_.ToLower() == TEXT("default")) { Default = &Setup; break; }
	}
	if (Default)
	{
		Source = FString::Printf(TEXT("ONSPowerLinkOfficialSetup:%s"), *Default->GetString(TEXT("actor")));
		AddSetup(*Default);
	}
	if (!Pairs.Num())
	{
		for (FConvJson* C : Cores)
		{
			for (const FConvJson& N : C->Get(TEXT("linked_nodes")).A) AddPair(C->GetString(TEXT("actor")), N.S);
		}
		if (Pairs.Num()) Source = TEXT("LinkedNodes");
	}
	if (!Pairs.Num() && Setups.A.Num())
	{
		const FConvJson& S0 = Setups.A[0];
		Source = FString::Printf(TEXT("%s:%s"), *S0.GetString(TEXT("class")), *S0.GetString(TEXT("actor")));
		AddSetup(S0);
	}
	TArray<TPair<FString, FString>> Sorted = Pairs.Array();
	Sorted.Sort([](const TPair<FString, FString>& A, const TPair<FString, FString>& B)
	{
		const int32 C = CmpStr(A.Key, B.Key);
		return C != 0 ? C < 0 : CmpStr(A.Value, B.Value) < 0;
	});
	for (const auto& P : Sorted)
	{
		FConvJson L = FConvJson::Object();
		L.Set(TEXT("a"), P.Key);
		L.Set(TEXT("b"), P.Value);
		L.Set(TEXT("source"), Source);
		L.Set(TEXT("valid"), Names.Contains(P.Key) && Names.Contains(P.Value));
		M.Find(TEXT("power_links"))->Add(L);
	}
	for (FConvJson& F : M.Find(TEXT("vehicle_factories"))->A)
	{
		if (F.GetString(TEXT("kind")) != TEXT("onslaught") || !Cores.Num()) continue;
		const FConvJson& Fl = F.Get(TEXT("location"));
		FConvJson* Best = nullptr;
		double BestD = 0;
		for (FConvJson* C : Cores)
		{
			const FConvJson& Cl = C->Get(TEXT("location"));
			double D = 0;
			for (int32 i = 0; i < 3; ++i) D += FMath::Square(Cl.A[i].AsNumber() - Fl.A[i].AsNumber());
			if (!Best || D < BestD) { Best = C; BestD = D; }
		}
		F.Set(TEXT("nearest_power_node"), Best->Get(TEXT("actor")));
		F.Set(TEXT("nearest_power_node_distance"), FConvJson::RoundTo(FMath::Sqrt(BestD), 2));
	}
	// --- Assault stage order
	TArray<const FConvJson*> Objs;
	for (const FConvJson& O : M.Find(TEXT("game_objectives"))->A)
	{
		const FString T = O.GetString(TEXT("objective_type"));
		if (T != TEXT("power_core") && T != TEXT("power_node")) Objs.Add(&O);
	}
	auto Prio = [](const FConvJson& O) { const FConvJson& P = O.Get(TEXT("defense_priority")); return P.Truthy() ? P.AsNumber() : 0.0; };
	TArray<double> Prios;
	for (const FConvJson* O : Objs) if (!O->Get(TEXT("optional")).Truthy()) Prios.AddUnique(Prio(*O));
	Prios.Sort([](double A, double B) { return A > B; });
	FConvJson& Ao = *M.Find(TEXT("assault_objectives"));
	for (const FConvJson* O : Objs)
	{
		FConvJson A = *O;
		const int32 Idx = Prios.IndexOfByKey(Prio(*O));
		A.Set(TEXT("order"), Idx != INDEX_NONE ? FConvJson(Idx + 1) : FConvJson());
		A.Set(TEXT("order_note"), TEXT("stage rank by DefensePriority (highest first); optional objectives have no stage"));
		Ao.Add(A);
	}
	Algo::StableSort(Ao.A, [](const FConvJson& A, const FConvJson& B)
	{
		const bool An = A.Get(TEXT("order")).IsNull(), Bn = B.Get(TEXT("order")).IsNull();
		if (An != Bn) return !An;
		const double Ao_ = An ? 0 : A.Get(TEXT("order")).AsNumber(), Bo = Bn ? 0 : B.Get(TEXT("order")).AsNumber();
		if (Ao_ != Bo) return Ao_ < Bo;
		return CmpStr(A.GetString(TEXT("actor")), B.GetString(TEXT("actor"))) < 0;
	});
	// --- event graph
	struct FNode { FConvJson* T; TSet<FString> Ins, Outs; };
	TArray<FNode> Nodes;
	for (const TCHAR* Kind : { TEXT("triggers"), TEXT("movers"), TEXT("vehicle_factories"), TEXT("spawn_managers") })
	{
		for (FConvJson& T : M.Find(Kind)->A)
		{
			FNode N;
			N.T = &T;
			const FConvJson& Tag = T.Get(TEXT("tag"));
			if (Tag.Truthy() && Tag.Type == FConvJson::EType::String && Tag.S.ToLower() != T.GetString(TEXT("class")).ToLower()) N.Ins.Add(Tag.S.ToLower());
			const FConvJson& Ev = T.Get(TEXT("event"));
			if (Ev.Truthy() && Ev.Type == FConvJson::EType::String) N.Outs.Add(Ev.S.ToLower());
			for (const FConvJson& X : T.Get(TEXT("objective_tags")).A) if (X.Type == FConvJson::EType::String) N.Outs.Add(X.S.ToLower());
			for (const TPair<FString, FConvJson>& KV : T.Get(TEXT("trigger_events")).O) if (KV.Value.Truthy()) N.Outs.Add(KV.Value.S.ToLower());
			if (FCString::Strcmp(Kind, TEXT("triggers")) == 0)
			{
				if (const TArray<FString>* Ao2 = ActionOuts.Find(T.GetString(TEXT("actor"))))
				{
					for (const FString& X : *Ao2) N.Outs.Add(X.ToLower());
				}
			}
			Nodes.Add(MoveTemp(N));
		}
	}
	TSet<FString> Rel;
	TArray<const FConvJson*> RelSrc;
	for (const FConvJson& O : M.Find(TEXT("game_objectives"))->A) RelSrc.Add(&O);
	for (FConvJson* C : Cores) RelSrc.Add(C);
	for (const FConvJson* O : RelSrc)
	{
		for (const TCHAR* K : { TEXT("tag"), TEXT("event"), TEXT("destroyed_event"), TEXT("constructed_event"), TEXT("physical_actors_tag"),
			TEXT("damage_event"), TEXT("critical_volume_tag") })
		{
			const FConvJson& V = O->Get(K);
			if (V.Truthy() && V.Type == FConvJson::EType::String) Rel.Add(V.S.ToLower());
		}
	}
	for (int32 It = 0; It < 8; ++It)
	{
		bool bGrown = false;
		for (FNode& N : Nodes)
		{
			if (N.T->Get(TEXT("objective_relevant")).Truthy()) continue;
			if (N.Ins.Intersect(Rel).Num() || N.Outs.Intersect(Rel).Num())
			{
				N.T->Set(TEXT("objective_relevant"), true);
				Rel.Append(N.Ins);
				Rel.Append(N.Outs);
				bGrown = true;
			}
		}
		if (!bGrown) break;
	}
	TMap<FString, TArray<FString>> ByEvent;
	for (FNode& N : Nodes)
	{
		if (!N.T->Has(TEXT("objective_relevant"))) N.T->Set(TEXT("objective_relevant"), false);
		for (const FString& E : N.Outs) ByEvent.FindOrAdd(E).Add(N.T->GetString(TEXT("actor")));
	}
	for (FNode& N : Nodes)
	{
		TSet<FString> By;
		const FString Me = N.T->GetString(TEXT("actor"));
		for (const FString& I : N.Ins)
		{
			if (const TArray<FString>* A = ByEvent.Find(I))
			{
				for (const FString& X : *A) if (X != Me) By.Add(X);
			}
		}
		TArray<FString> Sorted2 = By.Array();
		Sorted2.Sort([](const FString& A, const FString& B) { return CmpStr(A, B) < 0; });
		FConvJson Tb = FConvJson::Array();
		for (const FString& X : Sorted2) Tb.Add(X);
		N.T->Set(TEXT("triggered_by"), Tb);
	}
}

FConvJson FConvMapExporter::Volume(FConvObject* O, const FConvJson& Rec)
{
	const FConvProps& P = O->Props();
	FConvJson D = Base(Rec);
	D.Set(TEXT("physics"), O->IsA(TEXT("PhysicsVolume")));
	D.Set(TEXT("water"), GB(O, TEXT("bWaterVolume"), false));
	D.Set(TEXT("pain_causing"), GB(O, TEXT("bPainCausing"), false));
	D.Set(TEXT("damage_per_sec"), GJ(O, TEXT("DamagePerSec"), FConvJson(0.0)));
	D.Set(TEXT("kill_volume"), O->IsA(TEXT("xFallingVolume")) || O->ClassName().ToLower().Contains(TEXT("kill")));
	const FConvProp* B = ConvFindProp(P, TEXT("Brush"));
	if (B && B->Truthy())
	{
		FConvObject* Mo = B->IsRef() ? B->Ref.Load() : nullptr;
		if (!Mo)
		{
			D.Set(TEXT("bounds_error"), TEXT("'NoneType' object has no attribute 'native_reader'"));
			return D;
		}
		FConvReader R = Mo->NativeReader();
		R.Skip(25 + 16);
		const int32 Nvec = R.Index();
		R.Skip(int64(Nvec) * 12);
		const int32 Npt = R.Index();
		const float* Pts = (const float*)R.Bytes(int64(FMath::Max(Npt, 0)) * 12);
		if (R.bError || Npt < 0)
		{
			D.Set(TEXT("bounds_error"), R.Error);
			return D;
		}
		if (Npt)
		{
			auto Vec = [&P](const TCHAR* K, double Def, double Out[3])
			{
				Out[0] = Out[1] = Out[2] = Def;
				const FConvProp* V = ConvFindProp(P, K);
				if (V && V->Kind == FConvProp::EKind::Vector) { Out[0] = V->V[0]; Out[1] = V->V[1]; Out[2] = V->V[2]; }
			};
			auto ScaleOf = [&P](const TCHAR* K, double Out[3])
			{
				Out[0] = Out[1] = Out[2] = 1.0;
				const FConvProp* V = ConvFindProp(P, K);
				if (V && V->IsStruct())
				{
					const FConvProp* Sc = V->Find(TEXT("Scale"));
					if (Sc && Sc->Kind == FConvProp::EKind::Vector) { Out[0] = Sc->V[0]; Out[1] = Sc->V[1]; Out[2] = Sc->V[2]; }
				}
			};
			double Pre[3], Ms[3], Ps[3], Loc[3], Rm[3][3];
			Vec(TEXT("PrePivot"), 0.0, Pre);
			Vec(TEXT("Location"), 0.0, Loc);
			ScaleOf(TEXT("MainScale"), Ms);
			ScaleOf(TEXT("PostScale"), Ps);
			int32 Rot[3] = { 0, 0, 0 };
			if (const FConvProp* Rp = ConvFindProp(P, TEXT("Rotation")))
			{
				if (Rp->Kind == FConvProp::EKind::Rotator) { Rot[0] = Rp->R[0]; Rot[1] = Rp->R[1]; Rot[2] = Rp->R[2]; }
			}
			RotRows(Rot, Rm);
			// brush space -> world centimetres
			auto ToWorld = [&](const double In[3], double W[3])
			{
				double V[3];
				for (int32 c = 0; c < 3; ++c) V[c] = (In[c] - Pre[c]) * Ms[c];
				for (int32 c = 0; c < 3; ++c) W[c] = ((V[0] * Rm[0][c] + V[1] * Rm[1][c] + V[2] * Rm[2][c]) * Ps[c] + Loc[c]) * S;
			};
			double Mn[3], Mx[3];
			for (int32 i = 0; i < Npt; ++i)
			{
				const double In[3] = { Pts[i * 3], Pts[i * 3 + 1], Pts[i * 3 + 2] };
				double W[3];
				ToWorld(In, W);
				for (int32 c = 0; c < 3; ++c)
				{
					if (i == 0) Mn[c] = Mx[c] = W[c];
					Mn[c] = FMath::Min(Mn[c], W[c]);
					Mx[c] = FMath::Max(Mx[c], W[c]);
				}
			}
			FConvJson Bw = FConvJson::Object(), A = FConvJson::Array(), C = FConvJson::Array();
			for (int32 c = 0; c < 3; ++c) { A.Add(FConvJson::RoundTo(Mn[c], 3)); C.Add(FConvJson::RoundTo(Mx[c], 3)); }
			Bw.Set(TEXT("min"), A);
			Bw.Set(TEXT("max"), C);
			D.Set(TEXT("bounds_world"), Bw);
			D.Set(TEXT("brush_point_count"), Npt);

			// the brush's own BSP: node polygons (faces) and the tree (UModel::PointCheck: inside = ends behind a leaf plane)
			const int32 Nn = R.Index();
			struct FBNode { double Plane[4]; int32 VPool, Back, Front, NVerts; };
			TArray<FBNode> BNodes;
			if (!R.bError && Nn > 0 && Nn <= 20000)
			{
				BNodes.SetNumUninitialized(Nn);
				const int32 NodeExtra = Mo->Pkg->BspNodeExtraBytes();
				for (int32 i = 0; i < Nn; ++i)
				{
					float Pl[4];
					R.Raw(Pl, 16);
					for (int32 c = 0; c < 4; ++c) BNodes[i].Plane[c] = Pl[c];
					R.U64();
					R.U8();
					BNodes[i].VPool = R.Index();
					R.Index();
					BNodes[i].Back = R.Index();
					BNodes[i].Front = R.Index();
					R.Index(); R.Index(); R.Index();
					R.Skip(16 + NodeExtra); // ExclusiveSphereBound (+ 16 more bytes in pre-126 packages)
					R.U8(); R.U8();
					BNodes[i].NVerts = R.U8();
					R.Skip(20);
				}
				const int32 Ns = R.Index();
				for (int32 i = 0; i < Ns && !R.bError && Ns <= 20000; ++i)
				{
					R.Index(); R.U32(); R.Index(); R.Index(); R.Index(); R.Index(); R.Index(); R.Index(); R.Skip(16); R.F32();
				}
				const int32 Nv = R.Index();
				TArray<int32> Verts;
				if (!R.bError && Ns >= 0 && Ns <= 20000 && Nv >= 0 && Nv <= 200000)
				{
					Verts.SetNumUninitialized(Nv);
					for (int32 i = 0; i < Nv; ++i)
					{
						Verts[i] = R.Index();
						R.Index();
					}
				}
				if (!R.bError && Verts.Num() > 0)
				{
					FConvJson Faces = FConvJson::Array(), Planes = FConvJson::Array(), Backs = FConvJson::Array(), Fronts = FConvJson::Array();
					bool bOk = true;
					for (const FBNode& N : BNodes)
					{
						if (N.NVerts < 3 || N.VPool < 0 || N.VPool + N.NVerts > Verts.Num()) { bOk = false; break; }
						TArray<double, TInlineAllocator<48>> Wp;
						double Cen[3] = { 0, 0, 0 };
						for (int32 k = 0; k < N.NVerts; ++k)
						{
							const int32 Pi = Verts[N.VPool + k];
							if (Pi < 0 || Pi >= Npt) { bOk = false; break; }
							const double In[3] = { Pts[Pi * 3], Pts[Pi * 3 + 1], Pts[Pi * 3 + 2] };
							double W[3];
							ToWorld(In, W);
							for (int32 c = 0; c < 3; ++c) { Wp.Add(W[c]); Cen[c] += In[c] / N.NVerts; }
						}
						if (!bOk) break;
						// world plane: Newell normal of the transformed polygon, oriented like the brush-space plane
						double Nw[3] = { 0, 0, 0 };
						for (int32 k = 0; k < N.NVerts; ++k)
						{
							const double* Pa = &Wp[k * 3];
							const double* Pb = &Wp[((k + 1) % N.NVerts) * 3];
							Nw[0] += (Pa[1] - Pb[1]) * (Pa[2] + Pb[2]);
							Nw[1] += (Pa[2] - Pb[2]) * (Pa[0] + Pb[0]);
							Nw[2] += (Pa[0] - Pb[0]) * (Pa[1] + Pb[1]);
						}
						const double Len = FMath::Sqrt(Nw[0] * Nw[0] + Nw[1] * Nw[1] + Nw[2] * Nw[2]);
						if (Len < 1e-9) { bOk = false; break; }
						for (int32 c = 0; c < 3; ++c) Nw[c] /= Len;
						const double Out[3] = { Cen[0] + N.Plane[0] * 8.0, Cen[1] + N.Plane[1] * 8.0, Cen[2] + N.Plane[2] * 8.0 };
						double OutW[3];
						ToWorld(Out, OutW);
						double Wd = Nw[0] * Wp[0] + Nw[1] * Wp[1] + Nw[2] * Wp[2];
						if (Nw[0] * OutW[0] + Nw[1] * OutW[1] + Nw[2] * OutW[2] - Wd < 0.0)
						{
							for (int32 c = 0; c < 3; ++c) Nw[c] = -Nw[c];
							Wd = -Wd;
						}
						FConvJson F = FConvJson::Array();
						for (const double X : Wp) F.Add(FConvJson::RoundTo(X, 3));
						Faces.Add(F);
						FConvJson Pl = FConvJson::Array();
						for (int32 c = 0; c < 3; ++c) Pl.Add(FConvJson::RoundTo(Nw[c], 6));
						Pl.Add(FConvJson::RoundTo(Wd, 3));
						Planes.Add(Pl);
						Backs.Add(N.Back);
						Fronts.Add(N.Front);
					}
					if (bOk && BNodes.Num() > 0)
					{
						bool bConvex = true;
						for (int32 i = 0; i < BNodes.Num(); ++i)
						{
							bConvex &= BNodes[i].Front < 0 && BNodes[i].Back == (i + 1 < BNodes.Num() ? i + 1 : -1);
						}
						FConvJson Br = FConvJson::Object();
						Br.Set(TEXT("faces"), Faces);
						Br.Set(TEXT("planes"), Planes);
						Br.Set(TEXT("back"), Backs);
						Br.Set(TEXT("front"), Fronts);
						Br.Set(TEXT("convex"), bConvex);
						Br.Set(TEXT("note"), TEXT("world cm; faces are flat [x,y,z,...] polygons; a point is inside when the walk from node 0 (front if dot(n,p)-w >= 0) leaves through a back (-1)"));
						D.Set(TEXT("brush"), Br);
					}
				}
			}
		}
	}
	return D;
}

namespace ArenaConvLevelLocal
{
	/** None when one of them can't be read. */
	TArray<FTerrainSector> ReadTerrainSectors(FConvObject& Terrain)
	{
		TArray<FTerrainSector> Out;
		const TArray<int32>* Children = Terrain.Pkg->Children(Terrain.Ei);
		for (const int32 Index : Children ? *Children : TArray<int32>())
		{
			if (Terrain.Pkg->ExportClassName(Index) != TEXT("TerrainSector"))
			{
				continue;
			}
			FConvReader Reader = Terrain.Pkg->GetObject(Index)->NativeReader();
			FTerrainSector& Sector = Out.AddDefaulted_GetRef();
			const int32 Owner = Reader.Index();
			Sector.Width = Reader.I32();
			Sector.Height = Reader.I32();
			Sector.X = Reader.I32();
			Sector.Y = Reader.I32();
			Reader.Skip(6 * sizeof(float) + sizeof(uint8)); // native FBox
			const int32 NumLights = Reader.Index();
			if (Reader.bError || Owner != Terrain.Ei + 1 || Sector.Width <= 0 || Sector.Height <= 0 || Sector.Width > 256 || Sector.Height > 256
				|| Sector.X < 0 || Sector.Y < 0 || NumLights < 0 || NumLights > Reader.Remaining() / 2)
			{
				return {};
			}
			// (a bit for each vertex)
			const int32 MaskBytes = ((Sector.Width + 1) * (Sector.Height + 1) + 7) / 8;
			for (int32 Light = 0; Light < NumLights; ++Light)
			{
				FConvRef& Ref = Sector.Lights.AddDefaulted_GetRef();
				Ref.Pkg = Terrain.Pkg;
				Ref.Index = Reader.Index();
				const int32 Size = Reader.Index();
				const uint8* Mask = Ref.Index >= 0 && Size == MaskBytes ? Reader.Bytes(Size) : nullptr;
				if (!Mask)
				{
					return {};
				}
				for (int32 Byte = 0; Byte < Size; ++Byte)
				{
					Sector.bLit |= Mask[Byte] != 0;
				}
			}
			if (Reader.Remaining() != 0)
			{
				return {};
			}
		}
		return Out;
	}

	/**
	 * [x, y, width, height] of the sectors no light reaches: an inverted terrain's QuadVisibilityBitmap can keep quads outside
	 * of the level, where it isn't seen in UT2004. None when nothing is lit.
	 */
	FConvJson UnlitTerrainSectors(const TArray<FTerrainSector>& Sectors)
	{
		FConvJson Unlit = FConvJson::Array();
		bool bAnyLit = false;
		for (const FTerrainSector& Sector : Sectors)
		{
			bAnyLit |= Sector.bLit;
			if (!Sector.bLit)
			{
				FConvJson Rect = FConvJson::Array();
				Rect.Add(Sector.X);
				Rect.Add(Sector.Y);
				Rect.Add(Sector.Width);
				Rect.Add(Sector.Height);
				Unlit.Add(Rect);
			}
		}
		return bAnyLit ? MoveTemp(Unlit) : FConvJson::Array();
	}
}

namespace ArenaConvLevelLocal
{
	/** "Layers[12]" -> 12, "Layers" -> 0. */
	int32 ArrayIndex(const FString& Key)
	{
		int32 Open = INDEX_NONE;
		return Key.FindChar(TEXT('['), Open) ? FCString::Atoi(*Key + Open + 1) : 0;
	}

	/** Two rows of x, y, z, 1 factors for u and v, null when it was never calculated. */
	FConvJson TerrainMatrix(const FConvProp* M)
	{
		if (!M || !M->IsStruct())
		{
			return FConvJson();
		}
		FConvJson Out = FConvJson::Array();
		double Size = 0.0;
		for (const TCHAR* Axis : { TEXT("X"), TEXT("Y") })
		{
			for (const TCHAR* Plane : { TEXT("XPlane"), TEXT("YPlane"), TEXT("ZPlane"), TEXT("WPlane") })
			{
				const FConvProp* Pl = M->Find(Plane);
				const FConvProp* C = Pl && Pl->IsStruct() ? Pl->Find(Axis) : nullptr;
				const double Value = C ? C->Num() : 0.0;
				if (!FMath::IsFinite(Value))
				{
					return FConvJson();
				}
				Size += Plane[0] != TEXT('W') ? FMath::Abs(Value) : 0.0;
				Out.Add(FConvJson::RoundTo(Value, 9));
			}
		}
		return Size > 0.0 ? MoveTemp(Out) : FConvJson();
	}
}

FConvJson FConvMapExporter::DecorationMap(const FConvProp* Texture, EDecorationMap Kind, const FIntPoint& Size)
{
	using ArenaConvImage::ETexFormat;
	if (!Texture || !Texture->IsRef() || !Texture->Ref.IsSet()) return FConvJson();
	const int32 Channels = Kind == EDecorationMap::Color ? 3 : 1;
	TArray<uint8> Values;
	Values.SetNumZeroed(Size.X * Size.Y * Channels);
	// (UT2004 reads densities from the alpha of RGBA8 or the red of a palette, sizes and colours from RGBA8 only; anything else is 0)
	FConvImage Image;
	int32 Format = 0;
	const bool bRead = Ex.ReadTexture(Texture->Ref.Load(), Image, Format) && Image.Channels == 4;
	const bool bRgba = Format == int32(ETexFormat::RGBA8);
	if (bRead && (bRgba || (Format == int32(ETexFormat::P8) && Kind == EDecorationMap::Density)))
	{
		const int32 First = Kind == EDecorationMap::Density && bRgba ? 3 : 0;
		for (int32 y = 0; y < Size.Y; ++y)
		{
			for (int32 x = 0; x < Size.X; ++x)
			{
				const int64 Texel = int64(y) * Image.H / Size.Y * Image.W + int64(x) * Image.W / Size.X;
				FMemory::Memcpy(&Values[(y * Size.X + x) * Channels], &Image.Pixels[Texel * 4 + First], Channels);
			}
		}
	}
	return FConvJson(AddLight(Values.GetData(), Values.Num()));
}

FConvJson FConvMapExporter::Decorations(FConvObject* O, const FIntPoint& Size, const TArray<ArenaConvLevelLocal::FTerrainSector>& Sectors)
{
	const FConvProp* All = O->Prop(TEXT("DecoLayers"));
	if (!All || !All->IsArray() || Size.X < 2 || Size.Y < 2 || int64(Size.X) * Size.Y > 1 << 24) return FConvJson();
	const auto Range = [](const FConvProp& Of, double Scale)
	{
		FConvJson Out = FConvJson::Array();
		for (const TCHAR* End : { TEXT("Min"), TEXT("Max") })
		{
			const double Value = Of.IsStruct() ? Of.Get(End).Num() * Scale : 0.0;
			Out.Add(FConvJson::RoundTo(FMath::IsFinite(Value) ? Value : 0.0, 6));
		}
		return Out;
	};
	FConvJson Layers = FConvJson::Array();
	bool bBySun = false;
	for (int32 i = 0; i < All->A.Num(); ++i)
	{
		const FConvProp& V = All->A[i];
		const FConvProp* Mesh = V.IsStruct() ? V.Find(TEXT("StaticMesh")) : nullptr;
		const FConvProp* Density = V.IsStruct() ? V.Find(TEXT("DensityMap")) : nullptr;
		if (!Mesh || RefJ(Mesh).IsNull() || !Density || RefJ(Density).IsNull() || !V.Get(TEXT("ShowOnTerrain")).Truthy()) continue;
		Dep(Mesh->Ref);
		FConvJson L = FConvJson::Object();
		L.Set(TEXT("index"), i);
		L.Set(TEXT("static_mesh"), RefJ(Mesh));
		L.Set(TEXT("density"), DecorationMap(Density, EDecorationMap::Density, Size));
		L.Set(TEXT("scale_map"), DecorationMap(V.Find(TEXT("ScaleMap")), EDecorationMap::Scale, Size));
		L.Set(TEXT("color_map"), DecorationMap(V.Find(TEXT("ColorMap")), EDecorationMap::Color, Size));
		const FConvProp& Scale = V.Get(TEXT("ScaleMultiplier"));
		FConvJson Scales = FConvJson::Array();
		for (const TCHAR* Axis : { TEXT("X"), TEXT("Y"), TEXT("Z") }) Scales.Add(Range(Scale.IsStruct() ? Scale.Get(Axis) : FConvProp::NoneValue(), 1.0));
		L.Set(TEXT("scale"), Scales);
		L.Set(TEXT("fade"), Range(V.Get(TEXT("FadeoutRadius")), S));
		L.Set(TEXT("density_multiplier"), Range(V.Get(TEXT("DensityMultiplier")), 1.0));
		L.Set(TEXT("max_per_quad"), V.Get(TEXT("MaxPerQuad")).Int());
		L.Set(TEXT("seed"), V.Get(TEXT("Seed")).Int());
		L.Set(TEXT("draw_order"), V.Get(TEXT("DrawOrder")).Int());
		L.Set(TEXT("detail"), V.Get(TEXT("DetailMode")).Int());
		const TPair<const TCHAR*, const TCHAR*> Switches[] = { { TEXT("align"), TEXT("AlignToTerrain") }, { TEXT("random_yaw"), TEXT("RandomYaw") },
			{ TEXT("on_invisible"), TEXT("ShowOnInvisibleTerrain") }, { TEXT("lit_by_sun"), TEXT("LitDirectional") }, { TEXT("no_terrain_light"), TEXT("DisregardTerrainLighting") } };
		for (const auto& Switch : Switches) L.Set(Switch.Key, V.Get(Switch.Value).Truthy());
		bBySun |= V.Get(TEXT("LitDirectional")).Truthy();
		Layers.Add(L);
	}
	if (Layers.A.Num() == 0) return FConvJson();
	const int32 SectorSize = FMath::Max(1, (int32)GN(O, TEXT("TerrainSectorSize"), 16));
	FConvJson D = FConvJson::Object();
	D.Set(TEXT("sector_size"), SectorSize);
	D.Set(TEXT("offset"), FConvJson::RoundTo(GN(O, TEXT("DecoLayerOffset"), 0.0) * S, 4));
	// (the first layer tells for all of them, whether it is one of those above or not)
	D.Set(TEXT("near_sectors_first"), All->A[0].IsStruct() && All->A[0].Get(TEXT("DrawOrder")).Int() == 2);
	if (bBySun)
	{
		// the directions to the suns, and which of them light which sector (bits), row by row
		const FIntPoint Num(Size.X / SectorSize, Size.Y / SectorSize);
		TArray<int32> Found, Masks;
		Masks.SetNumZeroed(Num.X * Num.Y);
		FConvJson Suns = FConvJson::Array();
		for (const ArenaConvLevelLocal::FTerrainSector& Sector : Sectors)
		{
			const int32 Place = Sector.Y / SectorSize * Num.X + Sector.X / SectorSize;
			for (const FConvRef& Ref : Sector.Lights)
			{
				int32 Sun = Found.Find(Ref.Index);
				if (Sun == INDEX_NONE)
				{
					constexpr int32 LE_Sunlight = 20;
					FConvObject* Light = Ref.IsSet() ? Ref.Load() : nullptr;
					if (!Light || (int32)GN(Light, TEXT("LightEffect"), 0) != LE_Sunlight || Found.Num() >= 31) continue;
					Sun = Found.Add(Ref.Index);
					static const int32 None[3] = { 0, 0, 0 };
					const FConvProp* Turn = G(Light, TEXT("Rotation"));
					double Rows[3][3];
					RotRows(Turn && Turn->Kind == FConvProp::EKind::Rotator ? Turn->R : None, Rows);
					FConvJson Direction = FConvJson::Array();
					for (int32 i = 0; i < 3; ++i) Direction.Add(FConvJson::RoundTo(-Rows[0][i], 6));
					Suns.Add(Direction);
				}
				if (Sector.X / SectorSize < Num.X && Masks.IsValidIndex(Place)) Masks[Place] |= 1 << Sun;
			}
		}
		FConvJson BySector = FConvJson::Array();
		for (const int32 Mask : Masks) BySector.Add(Mask);
		D.Set(TEXT("suns"), Suns);
		D.Set(TEXT("sector_suns"), BySector);
	}
	D.Set(TEXT("layers"), Layers);
	return D;
}

FConvJson FConvMapExporter::Terrain(FConvObject* O, const FConvJson& Rec)
{
	const FConvProps& P = O->Props();
	FConvJson Layers = FConvJson::Array();
	auto Slots = SortedIndexed(P, TEXT("Layers"));
	Slots.StableSort([](const TPair<FString, FConvProp>& A, const TPair<FString, FConvProp>& B) { return ArenaConvLevelLocal::ArrayIndex(A.Key) < ArenaConvLevelLocal::ArrayIndex(B.Key); });
	for (const auto* KV : Slots)
	{
		const FConvProp& V = KV->Value;
		const FConvProp* T = V.IsStruct() ? V.Find(TEXT("Texture")) : nullptr;
		if (!T || !T->Truthy()) continue;
		FConvJson L = FConvJson::Object();
		L.Set(TEXT("index"), ArenaConvLevelLocal::ArrayIndex(KV->Key));
		L.Set(TEXT("texture"), RefJ(T));
		const FConvProp* Am = V.Find(TEXT("AlphaMap"));
		L.Set(TEXT("alpha_map"), Am && Am->Truthy() ? RefJ(Am) : FConvJson());
		const FConvProp* Us = V.Find(TEXT("UScale"));
		const FConvProp* Vs = V.Find(TEXT("VScale"));
		L.Set(TEXT("u_scale"), Us ? Ex.Jsonify(*Us) : FConvJson(1.0));
		L.Set(TEXT("v_scale"), Vs ? Ex.Jsonify(*Vs) : FConvJson(1.0));
		// world position (UE2 units) -> texture coordinates: scale, pan, rotation and axis of the layer
		const FConvJson M = TerrainMatrix(V.Find(TEXT("TerrainMatrix")));
		if (!M.IsNull()) L.Set(TEXT("matrix"), M);
		Layers.Add(L);
	}
	const FConvProp* Hm = ConvFindProp(P, TEXT("TerrainMap"));
	const bool bHm = Hm && Hm->IsRef() && Hm->Truthy();
	if (bHm) Dep(Hm->Ref);
	const FConvProp* Sc = G(O, TEXT("TerrainScale"));
	float SV[3] = { 64.f, 64.f, 64.f };
	if (Sc && Sc->Kind == FConvProp::EKind::Vector) { SV[0] = Sc->V[0]; SV[1] = Sc->V[1]; SV[2] = Sc->V[2]; }
	FConvJson D = Base(Rec);
	const FString HmPath = bHm ? Ex.Canon(Hm->Ref) : FString();
	D.Set(TEXT("heightmap"), FConvJson::StrOrNull(HmPath));
	D.Set(TEXT("heightmap_file"), bHm ? FConvJson::StrOrNull(Ex.FileFor(HmPath, TEXT("textures"))) : FConvJson());
	D.Set(TEXT("terrain_scale"), Sv(SV));
	FConvJson Raw = FConvJson::Array();
	for (int32 i = 0; i < 3; ++i) Raw.Add(FConvJson::RoundTo(SV[i], 6));
	D.Set(TEXT("terrain_scale_raw"), Raw);
	D.Set(TEXT("layers"), Layers);
	const FConvJson Baked = BakedTerrainLight(O);
	if (!Baked.IsNull()) D.Set(TEXT("baked_light"), Baked);
	const FConvJson Ambient = ZoneAmbient(O);
	if (!Ambient.IsNull()) D.Set(TEXT("ambient"), Ambient);
	const TArray<ArenaConvLevelLocal::FTerrainSector> Sectors = ArenaConvLevelLocal::ReadTerrainSectors(*O);
	if (GB(O, TEXT("Inverted"), false))
	{
		D.Set(TEXT("unlit_sectors"), ArenaConvLevelLocal::UnlitTerrainSectors(Sectors));
	}
	if (FConvObject* Heights = bHm ? Hm->Ref.Load() : nullptr)
	{
		const FConvJson Grown = Decorations(O, Ex.TextureSize(Heights), Sectors);
		if (!Grown.IsNull()) D.Set(TEXT("decorations"), Grown);
	}
	D.Set(TEXT("note"), TEXT("UE2 terrain: vertex(x,y) = location + ((x - W/2) * sx, (y - H/2) * sy, (h - 32767) * sz / 256); quads split along (x,y)-(x+1,y+1), the other diagonal where EdgeTurnBitmap is set; heightmap is a 16-bit PNG"));
	return D;
}

FConvJson FConvMapExporter::LevelInfo(FConvPackage* Pkg, const TArray<FConvObject*>& Objs, FConvJson& OutLevel, FConvJson& OutKillZ)
{
	FConvJson Summary = FConvJson::Object();
	const TArray<int32> Si = Pkg->ExportsOfClass({ TEXT("LevelSummary") });
	if (Si.Num())
	{
		FConvObject* So = Pkg->GetObject(Si[0]);
		auto PJ = [&](const TCHAR* K, FConvJson Def) { const FConvProp* V = So->Prop(K); return V ? Ex.Jsonify(*V) : Def; };
		Summary.Set(TEXT("title"), PJ(TEXT("Title"), FConvJson(TEXT(""))));
		Summary.Set(TEXT("author"), PJ(TEXT("Author"), FConvJson(TEXT(""))));
		Summary.Set(TEXT("description"), PJ(TEXT("Description"), FConvJson(TEXT(""))));
		FConvJson Ideal = FConvJson::Array();
		Ideal.Add(PJ(TEXT("IdealPlayerCountMin"), FConvJson()));
		Ideal.Add(PJ(TEXT("IdealPlayerCountMax"), FConvJson()));
		Summary.Set(TEXT("ideal_player_count"), Ideal);
		const FConvProp* Ss = So->Prop(TEXT("Screenshot"));
		Summary.Set(TEXT("screenshot"), Ss && Ss->Truthy() ? RefJ(Ss) : FConvJson());
	}
	FConvObject* Li = nullptr;
	for (FConvObject* O : Objs)
	{
		if (O->IsA(TEXT("LevelInfo"))) { Li = O; break; }
	}
	OutLevel = FConvJson();
	OutKillZ = FConvJson();
	if (Li)
	{
		auto PJ = [&](const TCHAR* K, FConvJson Def) { const FConvProp* V = Li->Prop(K); return V ? Ex.Jsonify(*V) : Def; };
		FConvJson L = FConvJson::Object();
		L.Set(TEXT("title"), PJ(TEXT("Title"), FConvJson(TEXT(""))));
		L.Set(TEXT("author"), PJ(TEXT("Author"), FConvJson(TEXT(""))));
		L.Set(TEXT("song"), PJ(TEXT("Song"), FConvJson()));
		L.Set(TEXT("default_game_type"), PJ(TEXT("DefaultGameType"), FConvJson()));
		L.Set(TEXT("kill_z_raw"), PJ(TEXT("KillZ"), FConvJson()));
		L.Set(TEXT("soft_kill_z"), GB(Li, TEXT("bSoftKillZ"), false));
		L.Set(TEXT("stall_z_raw"), PJ(TEXT("StallZ"), FConvJson()));
		L.Set(TEXT("default_gravity"), GJ(Li, TEXT("DefaultGravity")));
		L.Set(TEXT("distance_fog"), GB(Li, TEXT("bDistanceFog"), false));
		L.Set(TEXT("fog_color"), GJ(Li, TEXT("DistanceFogColor")));
		L.Set(TEXT("fog_start"), GJ(Li, TEXT("DistanceFogStart")));
		L.Set(TEXT("fog_end"), GJ(Li, TEXT("DistanceFogEnd")));
		if (!Summary.Truthy())
		{
			Summary = FConvJson::Object();
			Summary.Set(TEXT("title"), L.Get(TEXT("title")));
			Summary.Set(TEXT("author"), L.Get(TEXT("author")));
		}
		if (const FConvProp* Kz = Li->Prop(TEXT("KillZ")))
		{
			FConvJson K = FConvJson::Object();
			K.Set(TEXT("z"), FConvJson::RoundTo(Kz->Num() * S, 4));
			K.Set(TEXT("z_raw"), Ex.Jsonify(*Kz));
			K.Set(TEXT("source"), Li->Name());
			OutKillZ = K;
		}
		OutLevel = L;
	}
	if (OutKillZ.IsNull())
	{
		bool bAny = false;
		double BestZ = 0;
		FString BestN;
		const FConvProp* BestP = nullptr;
		for (FConvObject* O : Objs)
		{
			if (!O->IsA(TEXT("ZoneInfo"))) continue;
			const FConvProp* Kz = O->Prop(TEXT("KillZ"));
			if (!Kz) continue;
			const double Z = Kz->Num();
			if (!bAny || Z < BestZ || (Z == BestZ && CmpStr(O->Name(), BestN) < 0))
			{
				bAny = true;
				BestZ = Z;
				BestN = O->Name();
				BestP = Kz;
			}
		}
		if (bAny)
		{
			FConvJson K = FConvJson::Object();
			K.Set(TEXT("z"), FConvJson::RoundTo(BestZ * S, 4));
			K.Set(TEXT("z_raw"), Ex.Jsonify(*BestP));
			K.Set(TEXT("source"), BestN);
			OutKillZ = K;
		}
	}
	return Summary;
}

FConvJson FConvMapExporter::ExportBsp(FConvPackage* Pkg, int32 ModelIdx, const FString& OutDir, bool bHasSky)
{
	FConvObject* Mo = Pkg->GetObject(ModelIdx - 1);
	FConvReader R = Mo->NativeReader();
	auto Fail = [&](const FString& Msg) { Ex.Error(FString::Printf(TEXT("%s BSP"), *Pkg->Name), Msg); return FConvJson(); };
	R.Skip(25 + 16);
	const int32 Nvec = R.Index();
	if (R.bError || Nvec < 0) return Fail(R.Error);
	TArray<double> Vecs;
	Vecs.SetNumUninitialized(int64(Nvec) * 3);
	{
		const float* F = (const float*)R.Bytes(int64(Nvec) * 12);
		if (!F) return Fail(R.Error);
		for (int64 i = 0; i < int64(Nvec) * 3; ++i) Vecs[i] = F[i];
	}
	const int32 Npt = R.Index();
	if (R.bError || Npt < 0) return Fail(R.Error);
	TArray<double> Pts;
	Pts.SetNumUninitialized(int64(Npt) * 3);
	{
		const float* F = (const float*)R.Bytes(int64(Npt) * 12);
		if (!F && Npt) return Fail(R.Error);
		for (int64 i = 0; i < int64(Npt) * 3; ++i) Pts[i] = F[i];
	}
	const int32 Nn = R.Index();
	if (R.bError || Nn < 0 || Nn > 4000000) return Fail(TEXT("bad node count"));
	struct FNodeR { double Plane[4]; int32 VPool, Surf, NVerts, Back, Front, Next, Section, FirstVertex, Leaf[2]; uint8 Zone[2], Flags; };
	TArray<FNodeR> Nodes;
	Nodes.SetNumUninitialized(Nn);
	const int32 NodeExtra = Pkg->BspNodeExtraBytes();
	for (int32 i = 0; i < Nn; ++i)
	{
		float Pl[4];
		R.Raw(Pl, 16);
		for (int32 c = 0; c < 4; ++c) Nodes[i].Plane[c] = Pl[c];
		R.U64();
		Nodes[i].Flags = R.U8();
		Nodes[i].VPool = R.Index();
		Nodes[i].Surf = R.Index();
		Nodes[i].Back = R.Index();
		Nodes[i].Front = R.Index();
		Nodes[i].Next = R.Index();
		R.Index(); R.Index();
		R.Skip(16 + NodeExtra); // ExclusiveSphereBound (+ 16 more bytes in pre-126 packages)
		Nodes[i].Zone[0] = R.U8();
		Nodes[i].Zone[1] = R.U8();
		Nodes[i].NVerts = R.U8();
		Nodes[i].Leaf[0] = R.I32();
		Nodes[i].Leaf[1] = R.I32();
		Nodes[i].Section = R.I32();
		Nodes[i].FirstVertex = R.I32();
		R.I32(); // iLightMap
		if (R.bError) return Fail(R.Error);
	}
	const int32 Ns = R.Index();
	if (R.bError || Ns < 0 || Ns > 4000000) return Fail(TEXT("bad surf count"));
	struct FSurfR { int32 Mat; uint32 Flags; int32 PBase, VNormal, VTu, VTv; };
	TArray<FSurfR> Surfs;
	Surfs.SetNumUninitialized(Ns);
	for (int32 i = 0; i < Ns; ++i)
	{
		FSurfR& Sf = Surfs[i];
		Sf.Mat = R.Index();
		Sf.Flags = R.U32();
		Sf.PBase = R.Index();
		Sf.VNormal = R.Index();
		Sf.VTu = R.Index();
		Sf.VTv = R.Index();
		R.Index();
		R.Index();
		R.Skip(16);
		R.F32();
		if (R.bError) return Fail(R.Error);
	}
	const int32 Nv = R.Index();
	if (R.bError || Nv < 0 || Nv > 20000000) return Fail(TEXT("bad vert count"));
	TArray<int32> Verts;
	Verts.SetNumUninitialized(Nv);
	for (int32 i = 0; i < Nv; ++i)
	{
		Verts[i] = R.Index();
		R.Index();
	}
	if (R.bError) return Fail(R.Error);
	// zones (FZoneProperties: ZoneActor, Connectivity, Visibility, LastRenderTime); optional, the tree is skipped on errors
	TArray<FConvObject*> ZoneActors;
	TArray<bool> SkyZone;
	{
		R.I32(); // NumSharedSides
		const int32 Nz = R.I32();
		if (!R.bError && Nz > 0 && Nz <= 64)
		{
			for (int32 z = 0; z < Nz && !R.bError; ++z)
			{
				const int32 Za = R.Index();
				R.U64(); R.U64(); R.F32();
				FConvObject* ZoneObj = Za != 0 ? Pkg->MakeRef(Za).Load() : nullptr;
				ZoneActors.Add(ZoneObj);
				SkyZone.Add(ZoneObj && ZoneObj->IsA(TEXT("SkyZoneInfo")));
			}
		}
		if (R.bError)
		{
			ZoneActors.Reset();
			SkyZone.Reset();
		}
	}
	FBspLight Light;
	{
		FString LightError;
		Light.bValid = !R.bError && ReadBspLight(R, Light, LightError);
		if (!Light.bValid)
		{
			Ex.Note_(FString::Printf(TEXT("%s BSP: lightmaps not read (%s), the map keeps dynamic lights"), *Pkg->Name, R.bError ? *R.Error : *LightError));
		}
	}
	// validate
	if (Nn)
	{
		for (const FNodeR& N : Nodes)
		{
			if (N.VPool < 0 || N.VPool + N.NVerts > Nv) return Fail(TEXT("node vertex pool out of range"));
			if (N.Surf < 0 || N.Surf >= Ns) return Fail(TEXT("node surface index out of range"));
		}
		const int32 Step = FMath::Max(1, Nn / 500);
		int32 Bad = 0, Total = 0;
		for (int32 i = 0; i < Nn; i += Step)
		{
			const FNodeR& N = Nodes[i];
			for (int32 k = 0; k < N.NVerts; ++k)
			{
				const int32 Pi = Verts[N.VPool + k];
				if (!(Pi >= 0 && Pi < Npt)) return Fail(TEXT("vertex index out of range"));
				const double D = FMath::Abs(Pts[Pi * 3] * N.Plane[0] + Pts[Pi * 3 + 1] * N.Plane[1] + Pts[Pi * 3 + 2] * N.Plane[2] - N.Plane[3]);
				++Total;
				if (D > 2.0) ++Bad;
			}
		}
		// (a few maps have warped polygons: DM-Cruce-Island3 7 % of these; with a wrong layout nearly all are off)
		if (Total && Bad > Total * 0.25)
		{
			return Fail(FString::Printf(TEXT("node vertices are not on their planes (%d/%d): unsupported layout"), Bad, Total));
		}
		// a render section holds the same polygon points as its nodes, in the same order
		for (int32 i = 0; i < Nn && Light.bValid; ++i)
		{
			const FNodeR& N = Nodes[i];
			for (int32 k = 0; k < N.NVerts && N.NVerts >= 3 && N.Section >= 0; ++k)
			{
				const int32 Pi = Verts[N.VPool + k];
				float P[3], Uv[2];
				if (!(Pi >= 0 && Pi < Npt) || !Light.Vertex(N.Section, N.FirstVertex + k, P, Uv)
					|| FMath::Max3(FMath::Abs(P[0] - Pts[Pi * 3]), FMath::Abs(P[1] - Pts[Pi * 3 + 1]), FMath::Abs(P[2] - Pts[Pi * 3 + 2])) > 0.5)
				{
					Ex.Note_(FString::Printf(TEXT("%s BSP: render sections do not match the nodes (node %d), the map keeps dynamic lights"), *Pkg->Name, i));
					Light.bValid = false;
					break;
				}
			}
		}
		bBspLight = Light.bValid;
	}
	// triangulate
	struct FGroup { TArray<double> Pos, Nrm, Uv; TArray<float> LightUv; TArray<uint32> Idx; TArray<int32> Runs; int32 Count = 0; TSet<int32> Surfs; uint32 Flags = 0; FString Mat; bool bSky = false; bool bCollisionOnly = false; int32 Atlas = -1; };
	TMap<FString, int32> GroupIndex;
	TArray<FGroup> Groups;
	TMap<int32, FString> MatCache;
	int32 SkippedInvisible = 0, SkippedDegenerate = 0, CollisionOnly = 0;
	// The polygons of one plane hang together at one node of the tree, UT2004 draws them together
	TArray<int32> Head;
	Head.Init(INDEX_NONE, Nn);
	for (const FNodeR& N : Nodes) if (Head.IsValidIndex(N.Next)) Head[N.Next] = N.Next;
	for (int32 i = 0; i < Nn; ++i)
	{
		if (Head[i] == INDEX_NONE)
		{
			Head[i] = i;
			for (int32 j = Nodes[i].Next, Guard = 0; Nodes.IsValidIndex(j) && Guard < Nn; j = Nodes[j].Next, ++Guard) Head[j] = i;
		}
	}
	// Without a sky zone there is no sky to see through them: UT2004 draws the sky surfaces like any other then (a second
	// round, their collision stays marked as the sky's).
	for (int32 Round = 0; Round < (bHasSky ? 1 : 2) * Nn; ++Round)
	{
		const int32 i = Round % Nn;
		const bool bDrawnSky = Round >= Nn;
		const FNodeR& N = Nodes[i];
		const int32 Cnt = N.NVerts;
		if (Cnt < 3) continue;
		const FSurfR& Sf = Surfs[N.Surf];
		if (bDrawnSky && (Sf.Flags & SkipFlags) != uint32(ArenaConvLevelLocal::PF_FakeBackdrop)) continue;
		// invisible but solid (an invisible wall or floor): collision only, outside the sky zone
		const bool bCollisionOnly = !bDrawnSky && (Sf.Flags & SkipFlags) && !(Sf.Flags & NoCollisionFlags)
			&& !(SkyZone.IsValidIndex(N.Zone[1]) && SkyZone[N.Zone[1]]);
		if ((Sf.Flags & SkipFlags) && !bCollisionOnly && !bDrawnSky) { ++SkippedInvisible; continue; }
		CollisionOnly += bCollisionOnly ? 1 : 0;
		// collision only primitives carry no material (and add no dependency)
		const int32 MatKey = bCollisionOnly ? 0 : Sf.Mat;
		FString* Mp = MatCache.Find(MatKey);
		if (!Mp)
		{
			FString P = TEXT("None");
			if (MatKey != 0)
			{
				const FConvRef Ref = Pkg->MakeRef(MatKey);
				Dep(Ref);
				P = Ex.Canon(Ref);
			}
			Mp = &MatCache.Add(MatKey, P);
		}
		const FString MatPath = *Mp;
		// a portal left with no material or the editor's default texture is a zone boundary nobody textured
		if ((Sf.Flags & ArenaConvLevelLocal::PF_Portal) && (MatPath == TEXT("None") || MatPath == TEXT("Engine.DefaultTexture")))
		{
			++SkippedInvisible;
			continue;
		}
		const uint32 Fl = bCollisionOnly ? Sf.Flags & uint32(ArenaConvLevelLocal::PF_Invisible | ArenaConvLevelLocal::PF_FakeBackdrop)
			: (Sf.Flags & RenderFlags) | (bDrawnSky ? uint32(ArenaConvLevelLocal::PF_NotSolid) : 0u);
		// polygon
		TArray<double, TInlineAllocator<64>> Poly;
		for (int32 k = 0; k < Cnt; ++k)
		{
			const int32 Pi = Verts[N.VPool + k];
			Poly.Add(Pts[Pi * 3]); Poly.Add(Pts[Pi * 3 + 1]); Poly.Add(Pts[Pi * 3 + 2]);
		}
		double Normal[3];
		if (Sf.VNormal >= 0 && Sf.VNormal < Nvec) { for (int32 c = 0; c < 3; ++c) Normal[c] = Vecs[Sf.VNormal * 3 + c]; }
		else { for (int32 c = 0; c < 3; ++c) Normal[c] = N.Plane[c]; }
		double Nw[3] = { 0, 0, 0 };
		for (int32 k = 0; k < Cnt; ++k)
		{
			const double* A = &Poly[k * 3];
			const double* B = &Poly[((k + 1) % Cnt) * 3];
			const double Dx = A[0] - B[0], Dy = A[1] - B[1], Dz = A[2] - B[2];
			const double Sx = A[0] + B[0], Sy = A[1] + B[1], Sz = A[2] + B[2];
			Nw[0] += Dy * Sz;
			Nw[1] += Dz * Sx;
			Nw[2] += Dx * Sy;
		}
		if (FMath::Sqrt(Nw[0] * Nw[0] + Nw[1] * Nw[1] + Nw[2] * Nw[2]) < 1e-6) { ++SkippedDegenerate; continue; }
		// surfaces seen from a SkyZoneInfo's zone belong to the 3D sky box
		const bool bSky = SkyZone.IsValidIndex(N.Zone[1]) && SkyZone[N.Zone[1]];
		// the lightmap atlas of the node's render section; -1 (unlit surfaces) is drawn at full brightness
		const int32 Atlas = Light.bValid && !bCollisionOnly && Light.Sections.IsValidIndex(N.Section) && Light.Sections[N.Section].Atlas < Light.NumAtlases
			? FMath::Max(Light.Sections[N.Section].Atlas, -1) : -1;
		const FString Key = MatPath + FString::Printf(TEXT("|%u|%d"), Fl, Atlas) + (bSky ? TEXT("|sky") : TEXT("")) + (bCollisionOnly ? TEXT("|col") : TEXT(""));
		int32* Gi = GroupIndex.Find(Key);
		if (!Gi)
		{
			FGroup Gr;
			Gr.Flags = Fl;
			Gr.Mat = MatPath;
			Gr.bSky = bSky;
			Gr.bCollisionOnly = bCollisionOnly;
			Gr.Atlas = Atlas;
			Groups.Add(MoveTemp(Gr));
			Gi = &GroupIndex.Add(Key, Groups.Num() - 1);
		}
		FGroup& Gr = Groups[*Gi];
		double BaseP[3];
		if (Sf.PBase >= 0 && Sf.PBase < Npt) { for (int32 c = 0; c < 3; ++c) BaseP[c] = Pts[Sf.PBase * 3 + c]; }
		else { for (int32 c = 0; c < 3; ++c) BaseP[c] = Poly[c]; }
		double Tu[3] = { 0, 0, 0 }, Tv[3] = { 0, 0, 0 };
		if (Sf.VTu >= 0 && Sf.VTu < Nvec) for (int32 c = 0; c < 3; ++c) Tu[c] = Vecs[Sf.VTu * 3 + c];
		if (Sf.VTv >= 0 && Sf.VTv < Nvec) for (int32 c = 0; c < 3; ++c) Tv[c] = Vecs[Sf.VTv * 3 + c];
		const FIntPoint Size = bCollisionOnly ? FIntPoint(256, 256) : TexSize(MatPath);
		const uint32 B0 = Gr.Count;
		// The stored coordinates are for the texture the level was built with. If its package has another size today, UT2004
		// calculates them again (DM-1on1-Mixer: a grating of 256 x 256 texels, now 64 x 64 with a TexScaler, four times as fine).
		bool bOtherSize = false;
		double Shift[2] = { 0.0, 0.0 };
		if (const FIntPoint Now = Light.bValid && !bCollisionOnly ? SurfaceTexSize(MatPath) : FIntPoint(0, 0); Now.X > 0 && Now.Y > 0 && Now == Size)
		{
			double Lo[4] = { DBL_MAX, DBL_MAX, DBL_MAX, DBL_MAX }, Hi[4] = { -DBL_MAX, -DBL_MAX, -DBL_MAX, -DBL_MAX };
			bool bStored = true;
			for (int32 k = 0; k < Cnt && bStored; ++k)
			{
				float Lp[3], Luv[2], Tuv[2];
				bStored = Light.Vertex(N.Section, N.FirstVertex + k, Lp, Luv, Tuv) && FMath::IsFinite(Tuv[0]) && FMath::IsFinite(Tuv[1]);
				const double* P = &Poly[k * 3];
				const double Rx = P[0] - BaseP[0], Ry = P[1] - BaseP[1], Rz = P[2] - BaseP[2];
				const double V[4] = { (Rx * Tu[0] + Ry * Tu[1] + Rz * Tu[2]) / Now.X, (Rx * Tv[0] + Ry * Tv[1] + Rz * Tv[2]) / Now.Y, Tuv[0], Tuv[1] };
				for (int32 c = 0; c < 4 && bStored; ++c) { Lo[c] = FMath::Min(Lo[c], V[c]); Hi[c] = FMath::Max(Hi[c], V[c]); }
			}
			for (int32 c = 0; c < 2 && bStored; ++c)
			{
				const double Calculated = Hi[c] - Lo[c], Stored = Hi[c + 2] - Lo[c + 2];
				bOtherSize |= Stored > 1e-3 && FMath::Abs(Calculated / Stored - 1.0) > 0.05;
				Shift[c] = FMath::FloorToDouble(Lo[c]);
			}
		}
		for (int32 k = 0; k < Cnt; ++k)
		{
			const double* P = &Poly[k * 3];
			const double Rx = P[0] - BaseP[0], Ry = P[1] - BaseP[1], Rz = P[2] - BaseP[2];
			Gr.Pos.Append({ P[0], P[1], P[2] });
			Gr.Nrm.Append({ Normal[0], Normal[1], Normal[2] });
			// The render section has the texture coordinates UT2004 draws with: every polygon is shifted by whole repeats, which
			// decides what a clamped texture (most skies) shows, and the scale is that of the whole material.
			float Lp[3], Luv[2] = { 0.f, 0.f }, Tuv[2];
			if (Light.bValid && !bCollisionOnly && Light.Vertex(N.Section, N.FirstVertex + k, Lp, Luv, Tuv) && FMath::IsFinite(Tuv[0]) && FMath::IsFinite(Tuv[1]) && !bOtherSize)
			{
				Gr.Uv.Append({ double(Tuv[0]), double(Tuv[1]) });
			}
			else
			{
				Gr.Uv.Add((Rx * Tu[0] + Ry * Tu[1] + Rz * Tu[2]) / double(Size.X) - (bOtherSize ? Shift[0] : 0.0));
				Gr.Uv.Add((Rx * Tv[0] + Ry * Tv[1] + Rz * Tv[2]) / double(Size.Y) - (bOtherSize ? Shift[1] : 0.0));
			}
			if (Atlas >= 0)
			{
				Gr.LightUv.Append(Luv, 2);
			}
		}
		const bool bFront = Nw[0] * Normal[0] + Nw[1] * Normal[1] + Nw[2] * Normal[2] > 0;
		if (!bCollisionOnly && (Gr.Runs.Num() == 0 || Gr.Runs[Gr.Runs.Num() - 2] != Head[i])) Gr.Runs.Append({ Head[i], Gr.Idx.Num() });
		for (int32 k = 1; k < Cnt - 1; ++k)
		{
			if (bFront) Gr.Idx.Append({ B0, B0 + k + 1, B0 + k });
			else Gr.Idx.Append({ B0, B0 + k, B0 + k + 1 });
		}
		Gr.Count += Cnt;
		Gr.Surfs.Add(N.Surf);
	}
	Groups.Sort([](const FGroup& A, const FGroup& B)
	{
		const int32 C = CmpStr(A.Mat, B.Mat);
		return C != 0 ? C < 0 : A.Flags != B.Flags ? A.Flags < B.Flags : A.bSky != B.bSky ? int32(A.bSky) < int32(B.bSky)
			: A.bCollisionOnly != B.bCollisionOnly ? int32(A.bCollisionOnly) < int32(B.bCollisionOnly) : A.Atlas < B.Atlas;
	});
	TArray<FConvPrim> Prims;
	int64 Tris = 0, NVerts = 0;
	TArray<FString> MatList;
	for (const FGroup& Gr : Groups)
	{
		FConvPrim P;
		P.Positions.SetNumUninitialized(Gr.Pos.Num());
		for (int32 i = 0; i < Gr.Pos.Num(); ++i) P.Positions[i] = (float)(Gr.Pos[i] * S);
		P.Normals.SetNumUninitialized(Gr.Nrm.Num());
		for (int32 i = 0; i < Gr.Nrm.Num(); ++i) P.Normals[i] = (float)Gr.Nrm[i];
		P.UVs.SetNumUninitialized(Gr.Uv.Num());
		for (int32 i = 0; i < Gr.Uv.Num(); ++i) P.UVs[i] = (float)Gr.Uv[i];
		P.LightUVs = Gr.LightUv;
		P.Indices = Gr.Idx;
		P.Material = Gr.Mat;
		P.Extras = FConvJson::Object();
		P.Extras.Set(TEXT("poly_flags"), (int64)Gr.Flags);
		P.Extras.Set(TEXT("poly_flag_names"), FlagNames(Gr.Flags));
		P.Extras.Set(TEXT("surface_count"), Gr.Surfs.Num());
		if (Gr.bSky) P.Extras.Set(TEXT("sky_zone"), true);
		if (Gr.bCollisionOnly) P.Extras.Set(TEXT("collision_only"), true);
		else if (Light.bValid) P.Extras.Set(TEXT("lightmap"), Gr.Atlas);
		if (!Gr.bCollisionOnly && (MayBlend(Gr.Mat) || (Gr.Flags & uint32(ArenaConvLevelLocal::PF_Translucent | ArenaConvLevelLocal::PF_Modulated | ArenaConvLevelLocal::PF_Additive | ArenaConvLevelLocal::PF_AlphaTexture))))
		{
			// see-through surfaces are drawn node by node: the node of the tree and the first index of its triangles, again and again
			FConvJson Runs = FConvJson::Array();
			for (const int32 V : Gr.Runs) Runs.Add(V);
			P.Extras.Set(TEXT("nodes"), Runs);
		}
		if (Gr.bCollisionOnly && (Gr.Flags & ArenaConvLevelLocal::PF_FakeBackdrop)) P.Extras.Set(TEXT("fake_backdrop"), true);
		Tris += Gr.Idx.Num() / 3;
		NVerts += Gr.Pos.Num() / 3;
		if (!Gr.bCollisionOnly) MatList.AddUnique(Gr.Mat);
		Prims.Add(MoveTemp(P));
	}
	FConvGltf Gb(S);
	Gb.AddPrimitiveList(TEXT("BSP_") + Pkg->Name, Prims);
	FConvJson Extra = FConvJson::Object();
	Extra.Set(TEXT("source"), Mo->Path());
	Extra.Set(TEXT("map"), Pkg->Name);
	Gb.Write(OutDir / TEXT("bsp.gltf"), Extra);
	MatList.Sort([](const FString& A, const FString& B) { return CmpStr(A, B) < 0; });
	FConvJson Info = FConvJson::Object();
	Info.Set(TEXT("file"), TEXT("bsp.gltf"));
	Info.Set(TEXT("model"), Mo->Path());
	Info.Set(TEXT("triangles"), Tris);
	Info.Set(TEXT("vertices"), NVerts);
	Info.Set(TEXT("primitives"), Prims.Num());
	Info.Set(TEXT("nodes"), Nn);
	Info.Set(TEXT("surfaces"), Ns);
	FConvJson Sk = FConvJson::Object();
	Sk.Set(TEXT("invisible_or_portal"), SkippedInvisible);
	Sk.Set(TEXT("degenerate"), SkippedDegenerate);
	Info.Set(TEXT("skipped_nodes"), Sk);
	Info.Set(TEXT("collision_only_nodes"), CollisionOnly);
	FConvJson Ml = FConvJson::Array();
	for (const FString& M : MatList) Ml.Add(M);
	Info.Set(TEXT("materials"), Ml);
	// BSP tree for point -> zone queries (UModel::PointRegion): bsptree.bin = "AZT2", int32 nodes, zones, leaves, entries, then
	// per node float plane[4] (normal, w in cm: dot(n, p) - w >= 0 is the front), int32 back, int32 front (-1 = none), uint8
	// zone[2] (back, front), uint8 flags (1: its surface is PF_FakeBackdrop, 2: it parts solid space behind it from open space in
	// front; solid brushes that were added later have no zone 0 of their own), 1 pad byte, int32 leaf[2] (back, front, -1 = none);
	// then per leaf an int32: the first of its entries (-1 = none), and the entries, int32: the "index" of an actor whose light
	// reaches into the leaf (-1 after the last one of a leaf, -2 = not in the level any more)
	if (ZoneActors.Num() > 0 && Nn > 0)
	{
		TArray<uint8> Tree;
		const int32 NumLeaves = Light.bValid ? Light.Leaves.Num() : 0, NumEntries = Light.bValid ? Light.LeafLights.Num() : 0;
		Tree.Reserve(20 + int64(Nn) * 36 + (int64(NumLeaves) + NumEntries) * 4);
		auto Put = [&Tree](const void* Data, int32 Size) { Tree.Append((const uint8*)Data, Size); };
		Put("AZT2", 4);
		const int32 Counts[4] = { Nn, ZoneActors.Num(), NumLeaves, NumEntries };
		Put(Counts, 16);
		for (const FNodeR& N : Nodes)
		{
			const float Pl[4] = { float(N.Plane[0]), float(N.Plane[1]), float(N.Plane[2]), float(N.Plane[3] * S) };
			Put(Pl, 16);
			const int32 Ch[2] = { N.Back, N.Front };
			Put(Ch, 8);
			const bool bSky = (Surfs[N.Surf].Flags & uint32(ArenaConvLevelLocal::PF_FakeBackdrop)) != 0;
			const bool bParts = N.NVerts > 0 && (N.Flags & 0x21) == 0; // (NF_NotCsg, NF_IsNew)
			const uint8 Z[4] = { N.Zone[0], N.Zone[1], uint8((bSky ? 1 : 0) | (bParts ? 2 : 0)), 0 };
			Put(Z, 4);
			Put(N.Leaf, 8);
		}
		Put(Light.Leaves.GetData(), NumLeaves * 4);
		for (int32 i = 0; i < NumEntries; ++i)
		{
			const int32* Place = ActorPlaces.Find(Light.LeafLights[i]);
			const int32 Entry = Light.LeafLights[i] == 0 ? -1 : Place ? *Place : -2;
			Put(&Entry, 4);
		}
		if (FFileHelper::SaveArrayToFile(Tree, *(OutDir / TEXT("bsptree.bin"))))
		{
			FConvJson T = FConvJson::Object();
			T.Set(TEXT("file"), TEXT("bsptree.bin"));
			T.Set(TEXT("nodes"), Nn);
			FConvJson Zs = FConvJson::Array();
			for (int32 z = 0; z < ZoneActors.Num(); ++z)
			{
				FConvJson Z = FConvJson::Object();
				Z.Set(TEXT("zone"), z);
				Z.Set(TEXT("actor"), ZoneActors[z] ? FConvJson(ZoneActors[z]->Name()) : FConvJson());
				Z.Set(TEXT("sky"), SkyZone[z]);
				Zs.Add(Z);
			}
			T.Set(TEXT("zones"), Zs);
			Info.Set(TEXT("tree"), T);
		}
	}
	Info.Set(TEXT("uv_note"), TEXT("as stored in the render sections; without them u = dot(P - pBase, TextureU) / USize, v = dot(P - pBase, TextureV) / VSize"));
	return Info;
}

bool FConvMapExporter::Run()
{
	const double T0 = FPlatformTime::Seconds();
	FConvPackage* Pkg = Mgr.LoadPackage(Name);
	if (!Pkg)
	{
		if (IFileManager::Get().FileExists(*Name)) Pkg = Mgr.OpenFile(Name);
		if (!Pkg)
		{
			Ex.Error(FString::Printf(TEXT("map %s"), *Name), TEXT("not found"));
			return false;
		}
	}
	const FString MapName = Pkg->Name;
	const FString OutDir = Ex.Opt.OutDir / TEXT("maps") / FConvExporter::Safe(MapName);
	const FString MapJson = OutDir / TEXT("map.json");
	if (Ex.Opt.bSkipExisting)
	{
		IFileManager& FM = IFileManager::Get();
		const FDateTime Mt = FM.GetTimeStamp(*MapJson);
		if (Mt != FDateTime::MinValue() && Mt >= FM.GetTimeStamp(*Pkg->PathOnDisk))
		{
			FConvJson Doc;
			if (FConvJson::LoadFile(MapJson, Doc) && Doc.GetNumber(TEXT("schema_version"), 0) >= SchemaVersion)
			{
				Ex.Counts.FindOrAdd(TEXT("maps_skipped"))++;
				return false;
			}
		}
	}
	Ex.CurrentItem = MapName;
	const int32 NErr0 = Ex.Errors.Num();
	const int32 Depth = Ex.Collect.Num();
	Ex.BeginCollect();
	FConvJson Timings = FConvJson::Object();
	double T = FPlatformTime::Seconds();
	TArray<int32> ActorIdx;
	int32 ModelIdx = 0;
	ReadLevel(Pkg, ActorIdx, ModelIdx);
	FConvJson Actors = FConvJson::Array();
	TArray<FConvObject*> Objs;
	LevelBrightness = 1.0;
	for (int32 Ai : ActorIdx)
	{
		FConvObject* O = Pkg->GetObject(Ai - 1);
		if (O && O->IsA(TEXT("LevelInfo")))
		{
			LevelBrightness = GN(O, TEXT("Brightness"), 1.0);
			break;
		}
	}
	for (int32 Ai : ActorIdx)
	{
		FConvObject* O = Pkg->GetObject(Ai - 1);
		if (!O)
		{
			Ex.Error(FString::Printf(TEXT("%s actor %s"), *MapName, *Pkg->RefName(Ai)), TEXT("bad export index"));
			continue;
		}
		ActorPlaces.Add(Ai, Actors.A.Num());
		Actors.Add(ActorRecord(O, Actors.A.Num()));
		Objs.Add(O);
	}
	Timings.Set(TEXT("actors"), FConvJson::RoundTo(FPlatformTime::Seconds() - T, 3));
	T = FPlatformTime::Seconds();
	for (int32 i = 0; i < Objs.Num(); ++i)
	{
		if (Ex.IsCancelled())
		{
			Ex.Collect.SetNum(Depth);
			return false;
		}
		TSet<FString> Seen;
		WalkRefs(Objs[i], 0, Seen);
		if (Actors.A[i].Get(TEXT("static_mesh")).Truthy())
		{
			const FConvProp* Sm = Objs[i]->GetProp(TEXT("StaticMesh"));
			if (Sm && Sm->IsRef() && Sm->Truthy()) Dep(Sm->Ref);
		}
	}
	// every exportable object of the map package itself (myLevel resources): script actors and class defaults of
	// classes defined in the map can reference them without any placed actor doing so
	for (int32 i = 0; i < Pkg->Exports.Num(); ++i)
	{
		FConvObject* O = Pkg->GetObject(i);
		if (O && !Ex.KindOf(O).IsEmpty())
		{
			Dep(Pkg->MakeRef(i + 1));
		}
	}
	Timings.Set(TEXT("assets"), FConvJson::RoundTo(FPlatformTime::Seconds() - T, 3));
	T = FPlatformTime::Seconds();
	FConvJson BspInfo;
	if (ModelIdx)
	{
		const bool bHasSky = Objs.ContainsByPredicate([](FConvObject* O) { return O->IsA(TEXT("SkyZoneInfo")); });
		BspInfo = ExportBsp(Pkg, ModelIdx, OutDir, bHasSky);
	}
	Timings.Set(TEXT("bsp"), FConvJson::RoundTo(FPlatformTime::Seconds() - T, 3));
	T = FPlatformTime::Seconds();
	FConvJson M = FConvJson::Object();
	for (const TCHAR* K : { TEXT("player_starts"), TEXT("path_nodes"), TEXT("inventory_spots"), TEXT("jump_spots"), TEXT("other_nav_points"),
		TEXT("weapon_bases"), TEXT("weapon_lockers"), TEXT("pickup_bases"), TEXT("pickups"), TEXT("jump_pads"), TEXT("teleporters"),
		TEXT("flag_bases"), TEXT("bomb_spawns"), TEXT("bomb_deliveries"), TEXT("domination_points"), TEXT("game_objectives"), TEXT("lifts"),
		TEXT("lights"), TEXT("zones"), TEXT("volumes"), TEXT("terrains"), TEXT("ambient_sounds"), TEXT("movers"),
		TEXT("vehicle_factories"), TEXT("vehicles"), TEXT("power_cores"), TEXT("power_nodes"), TEXT("power_link_setups"), TEXT("power_links"),
		TEXT("assault_objectives"), TEXT("triggers"), TEXT("spawn_managers"), TEXT("invasion_spawns"), TEXT("monsters") })
	{
		M.Set(K, FConvJson::Array());
	}
	for (int32 i = 0; i < Objs.Num(); ++i)
	{
		Marker(Objs[i], Actors.A[i], M);
		ExtraMarker(Objs[i], Actors.A[i], M);
	}
	PostMarkers(M);
	Timings.Set(TEXT("markers"), FConvJson::RoundTo(FPlatformTime::Seconds() - T, 3));
	FConvJson Level, KillZ;
	FConvJson Summary = LevelInfo(Pkg, Objs, Level, KillZ);
	FConvJson Deps = Ex.EndCollect();
	Ex.Collect.SetNum(Depth);
	FConvJson Doc = FConvJson::Object();
	Doc.Set(TEXT("schema"), TEXT("ut2k4-map"));
	Doc.Set(TEXT("schema_version"), SchemaVersion);
	Doc.Set(TEXT("scale"), S);
	Doc.Set(TEXT("units"), TEXT("project centimetres (UE2 units * scale)"));
	Doc.Set(TEXT("coordinate_system"), TEXT("Unreal (X forward, Y right, Z up, left-handed) - same axes as UE5"));
	Doc.Set(TEXT("rotation_units"), TEXT("degrees (pitch, yaw, roll); rotation_raw is UE2 65536-per-turn"));
	Doc.Set(TEXT("transform_note"), TEXT("world = location + R(rotation) * (draw_scale * draw_scale3d * (vertex - pre_pivot)); mesh vertices are already scaled"));
	Doc.Set(TEXT("properties_note"), TEXT("actor \"properties\" are raw UE2 values (not scaled); object references are full object paths"));
	Doc.Set(TEXT("map"), MapName);
	Doc.Set(TEXT("source_file"), FPaths::GetCleanFilename(Pkg->PathOnDisk));
	Doc.Set(TEXT("package_version"), (int32)Pkg->Version);
	// the package GUID (UE2 FGuid::String): servers name their map by it, so a joining client can tell this conversion
	// from another map of the same name. Header offset 36; UE1 style packages (version < 68) keep it as the last entry
	// of the heritage table (count at 36, offset at 40), as UE2's linker reads it.
	int64 GuidAt = -1;
	if (Pkg->Version >= 68 && Pkg->BufSize() >= 52)
	{
		GuidAt = 36;
	}
	else if (Pkg->Version < 68 && Pkg->BufSize() >= 44)
	{
		int32 HeritageCount = 0, HeritageOffset = 0;
		FMemory::Memcpy(&HeritageCount, Pkg->Buf() + 36, sizeof(int32));
		FMemory::Memcpy(&HeritageOffset, Pkg->Buf() + 40, sizeof(int32));
		const int64 At = int64(HeritageOffset) + (int64(HeritageCount) - 1) * 16;
		if (HeritageCount > 0 && HeritageOffset > 0 && At + 16 <= int64(Pkg->BufSize()))
		{
			GuidAt = At;
		}
	}
	if (GuidAt >= 0)
	{
		uint32 G[4];
		FMemory::Memcpy(G, Pkg->Buf() + GuidAt, sizeof(G));
		Doc.Set(TEXT("package_guid"), FString::Printf(TEXT("%08X%08X%08X%08X"), G[0], G[1], G[2], G[3]));
	}
	Doc.Set(TEXT("licensee_version"), (int32)Pkg->Licensee);
	int32 Dash;
	Doc.Set(TEXT("game_type_prefix"), MapName.FindChar(TEXT('-'), Dash) ? FConvJson(MapName.Left(Dash).ToUpper()) : FConvJson());
	Doc.Set(TEXT("summary"), Summary);
	Doc.Set(TEXT("level_info"), Level);
	Doc.Set(TEXT("kill_z"), KillZ);
	Doc.Set(TEXT("bsp"), BspInfo);
	if (bBspLight || LitMeshes + LitTerrains > 0 || LightBin.Num() > 0)
	{
		// lighting.bin: "ALT1", then the blobs the map refers to by file offset, 4 byte aligned: the mips of "atlases"
		// (DXT blocks), the vertex colours of "baked_light" (R, G, B, A bytes per vertex) and the maps of "decorations"
		FConvJson Lt = FConvJson::Object();
		Lt.Set(TEXT("file"), TEXT("lighting.bin"));
		Lt.Set(TEXT("size"), LightBin.Num());
		Lt.Set(TEXT("bsp"), bBspLight);
		Lt.Set(TEXT("atlases"), LightAtlases);
		Lt.Set(TEXT("lit_meshes"), LitMeshes);
		Lt.Set(TEXT("lit_terrains"), LitTerrains);
		Lt.Set(TEXT("note"), TEXT("pixel = texture * (2 * lightmap or vertex colour) with 8 bit gamma values, clamped; \"ambient\" of meshes adds to 2 * colour"));
		if (LightBin.Num() == 0 || FFileHelper::SaveArrayToFile(LightBin, *(OutDir / TEXT("lighting.bin"))))
		{
			Doc.Set(TEXT("lighting"), Lt);
		}
		else
		{
			Ex.Error(FString::Printf(TEXT("%s lighting"), *MapName), TEXT("cannot write lighting.bin"));
		}
	}
	Doc.Set(TEXT("markers"), M);
	Doc.Set(TEXT("dependencies"), Deps);
	Doc.Set(TEXT("actor_count"), Actors.A.Num());
	Doc.Set(TEXT("actors"), Actors);
	Doc.Set(TEXT("class_defaults"), ClassDefaultsJson);
	Timings.Set(TEXT("total"), FConvJson::RoundTo(FPlatformTime::Seconds() - T0, 3));
	FConvJson Stats = FConvJson::Object();
	Stats.Set(TEXT("timings_s"), Timings);
	Stats.Set(TEXT("errors"), Ex.Errors.Num() - NErr0);
	Doc.Set(TEXT("export_stats"), Stats);
	Ex.WriteJson(MapJson, Doc);
	Ex.Counts[TEXT("maps")]++;
	return true;
}

bool FConvExporter::ExportMap(const FString& MapName)
{
	FConvMapExporter M(*this, MapName);
	return M.Run();
}

#endif // ARENA_CONV_BUILD
