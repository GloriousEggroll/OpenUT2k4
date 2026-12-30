#pragma once

#include "CoreMinimal.h"
#include "ArenaMaterialAnim.h"
#include "ArenaRuntimeContentPrivate.h"
#include "Misc/ScopeLock.h"

/** The converted UE2 material graph, as the material resolver and the program compiler read it (private). */
namespace ArenaRuntimeMaterials
{
	using namespace ArenaRuntimePrivate;

	/** TexCoordSource of a TexModifier that leaves the coordinates alone. */
	constexpr int32 TCS_NoChange = 13;

	struct FUV
	{
		// a, b, c, d, e, f, pan u, pan v: u' = u a + v c + e, v' = u b + v d + f
		double V[8] = { 1, 0, 0, 1, 0, 0, 0, 0 };
		bool IsIdentity() const
		{
			static const double I[8] = { 1, 0, 0, 1, 0, 0, 0, 0 };
			for (int32 i = 0; i < 8; ++i) { if (FMath::Abs(V[i] - I[i]) > 1e-6) return false; }
			return true;
		}
	};

	/** Outer (the modifier's own step, applied first) then Inner (the transform below it); matresolve _compose(). */
	inline FUV Compose(const FUV& Outer, const FUV& Inner)
	{
		const double a = Outer.V[0], b = Outer.V[1], c = Outer.V[2], d = Outer.V[3], e = Outer.V[4], f = Outer.V[5], pu = Outer.V[6], pv = Outer.V[7];
		const double A = Inner.V[0], B = Inner.V[1], C = Inner.V[2], D = Inner.V[3], E = Inner.V[4], F = Inner.V[5], PU = Inner.V[6], PV = Inner.V[7];
		FUV O;
		O.V[0] = a * A + b * C; O.V[1] = a * B + b * D;
		O.V[2] = c * A + d * C; O.V[3] = c * B + d * D;
		O.V[4] = e * A + f * C + E; O.V[5] = e * B + f * D + F;
		O.V[6] = pu * A + pv * C + PU; O.V[7] = pu * B + pv * D + PV;
		return O;
	}

	// ---- graph (matresolve Graph) ---------------------------------------------------------------

	struct FNode
	{
		FString Path;
		bool bMaterial = false;
		FString Class;
		TArray<FString> Chain;
		TSharedPtr<FJsonObject> Props;
		TSharedPtr<FJsonObject> Doc;
		// textures
		FString Png;
		int32 W = 0, H = 0;
		bool bMasked = false, bAlphaTex = false, bTwoSided = false, bHasAlpha = false, bProcedural = false, bBaked = false;
		/** It ends at its edges. */
		bool bClampU = false, bClampV = false;
		/** Texture.Detail and its repeats. */
		FString Detail;
		double DetailScale = 8.0;

		bool IsA(const TCHAR* Name) const { return Chain.Contains(Name); }
		FString LastName() const { int32 Dot; return Path.FindLastChar(TEXT('.'), Dot) ? Path.Mid(Dot + 1) : Path; }
	};
	using FNodePtr = TSharedPtr<const FNode, ESPMode::ThreadSafe>;

	inline bool IsRef(const TSharedPtr<FJsonValue>& V)
	{
		FString S;
		return V.IsValid() && V->Type == EJson::String && V->TryGetString(S) && !S.IsEmpty() && S != TEXT("None");
	}
	inline FString RefOf(const TSharedPtr<FJsonValue>& V) { return IsRef(V) ? V->AsString() : FString(); }
	inline TSharedPtr<FJsonValue> Prop(const FNode& N, const TCHAR* Key) { return N.Props.IsValid() ? N.Props->TryGetField(Key) : nullptr; }
	inline FString PropRef(const FNode& N, const TCHAR* Key) { return RefOf(Prop(N, Key)); }

	/** matresolve _num(): numbers, numeric strings and bools; Default otherwise. */
	inline double Num(const TSharedPtr<FJsonValue>& V, double Default)
	{
		if (!V.IsValid())
		{
			return Default;
		}
		switch (V->Type)
		{
		case EJson::Number: return V->AsNumber();
		case EJson::Boolean: return V->AsBool() ? 1.0 : 0.0;
		case EJson::String:
		{
			const FString S = V->AsString().TrimStartAndEnd();
			return !S.IsEmpty() && S.IsNumeric() ? FCString::Atod(*S) : Default;
		}
		default: return Default;
		}
	}
	inline bool Truthy(const TSharedPtr<FJsonValue>& V)
	{
		if (!V.IsValid()) return false;
		switch (V->Type)
		{
		case EJson::Boolean: return V->AsBool();
		case EJson::Number: return V->AsNumber() != 0.0;
		case EJson::String: return !V->AsString().IsEmpty();
		case EJson::Array: return V->AsArray().Num() > 0;
		case EJson::Object: return V->AsObject().IsValid() && V->AsObject()->Values.Num() > 0;
		default: return false;
		}
	}

	/**
	 * While it lives, this thread finds the material Node with another "Material" below it (UT2004's scripts put team symbols in that
	 * way), or another input of it.
	 */
	struct FNodeInput
	{
		FNodeInput(const FString& InNode, const FString& InMaterial, const TCHAR* InInput = TEXT("Material")) : Node(InNode), Material(InMaterial), Input(InInput), Outer(Active) { Active = this; }
		~FNodeInput() { Active = Outer; }
		FNodeInput(const FNodeInput&) = delete;
		FNodeInput& operator=(const FNodeInput&) = delete;

		const FString Node, Material, Input;
		const FNodeInput* const Outer;
		static thread_local const FNodeInput* Active;
		static bool Replaces(const FString& Node, const TCHAR* Input)
		{
			const FNodeInput* I = Active;
			while (I && !(I->Input == Input && I->Node.Equals(Node, ESearchCase::IgnoreCase)))
			{
				I = I->Outer;
			}
			return I != nullptr;
		}
	};

	class FGraph
	{
	public:
		FNodePtr Node(const FString& Path, bool bTexture = false)
		{
			if (Path.IsEmpty() || Path == TEXT("None"))
			{
				return nullptr;
			}
			for (const FNodeInput* I = bTexture ? nullptr : FNodeInput::Active; I; I = I->Outer)
			{
				if (Path.Equals(I->Node, ESearchCase::IgnoreCase))
				{
					if (const FNodePtr Found = Read(Path, false); Found.IsValid() && Found->bMaterial)
					{
						Found->Props->SetStringField(I->Input, I->Material);
						return Found;
					}
				}
			}
			const FString Key = Path.ToLower() + (bTexture ? TEXT("#tex") : TEXT(""));
			{
				FScopeLock Lock(&Mutex);
				if (const FNodePtr* Found = Nodes.Find(Key))
				{
					return *Found;
				}
			}
			FNodePtr N = Read(Path, bTexture);
			FScopeLock Lock(&Mutex);
			Nodes.Add(Key, N);
			return N;
		}

		/** Statistics of a texture (matresolve tex_stats): the node's own "stats" or texture_stats.json. */
		TSharedPtr<FJsonObject> TexStats(const FString& Path)
		{
			const FNodePtr N = Node(Path);
			if (!N.IsValid())
			{
				return nullptr;
			}
			if (!N->bMaterial)
			{
				const TSharedPtr<FJsonObject>* S = nullptr;
				if (N->Doc->TryGetObjectField(TEXT("stats"), S) && S->IsValid() && (*S)->Values.Num() > 0)
				{
					return *S;
				}
			}
			const TSharedPtr<FJsonObject>* S = FindTextureStats(N->Path);
			return S ? *S : nullptr;
		}

		void Reset()
		{
			FScopeLock Lock(&Mutex);
			Nodes.Reset();
		}

		/** A material that is in no package (ArenaRuntimeContent::AddMaterial). */
		void Add(const FString& Path, const TSharedPtr<FJsonObject>& Doc)
		{
			FScopeLock Lock(&Mutex);
			Added.Add(Path.ToLower(), Doc);
		}
		TSharedPtr<FJsonObject> FindAdded(const FString& Path)
		{
			FScopeLock Lock(&Mutex);
			return Added.FindRef(Path.ToLower());
		}

	private:
		FNodePtr Read(const FString& Path, bool bTexture)
		{
			const FString MatFile = bTexture ? FString() : FindByObjectPath(TEXT("materials"), Path);
			const FString TexFile = FindByObjectPath(TEXT("textures"), Path);
			TSharedPtr<FNode, ESPMode::ThreadSafe> N = MakeShared<FNode, ESPMode::ThreadSafe>();
			const TSharedPtr<FJsonObject> Made = bTexture ? nullptr : FindAdded(Path);
			if (Made.IsValid() || !MatFile.IsEmpty())
			{
				N->Doc = Made.IsValid() ? Made : LoadJson(MatFile + TEXT(".json"));
				if (!N->Doc.IsValid())
				{
					return nullptr;
				}
				N->bMaterial = true;
				if (!N->Doc->TryGetStringField(TEXT("path"), N->Path) || N->Path.IsEmpty()) N->Path = Path;
				N->Doc->TryGetStringField(TEXT("class"), N->Class);
				const TArray<TSharedPtr<FJsonValue>>* Chain = nullptr;
				if (N->Doc->TryGetArrayField(TEXT("class_chain"), Chain) && Chain->Num() > 0)
				{
					for (const TSharedPtr<FJsonValue>& C : *Chain) { N->Chain.Add(C->AsString()); }
				}
				else
				{
					N->Chain.Add(N->Class);
				}
				const TSharedPtr<FJsonObject>* P = nullptr;
				N->Props = N->Doc->TryGetObjectField(TEXT("properties"), P) && P->IsValid() ? *P : MakeShared<FJsonObject>();
				return N;
			}
			if (!TexFile.IsEmpty())
			{
				N->Doc = LoadJson(TexFile + TEXT(".json"));
				if (!N->Doc.IsValid())
				{
					return nullptr;
				}
				if (!N->Doc->TryGetStringField(TEXT("path"), N->Path) || N->Path.IsEmpty()) N->Path = Path;
				if (!N->Doc->TryGetStringField(TEXT("class"), N->Class) || N->Class.IsEmpty()) N->Class = TEXT("Texture");
				N->Chain = { N->Class, TEXT("Texture") };
				N->Props = MakeShared<FJsonObject>();
				FString PngName;
				if (N->Doc->TryGetStringField(TEXT("png"), PngName) && !PngName.IsEmpty())
				{
					N->Png = FPaths::GetPath(TexFile) / PngName;
				}
				N->W = int32(Num(N->Doc->TryGetField(TEXT("width")), 0));
				N->H = int32(Num(N->Doc->TryGetField(TEXT("height")), 0));
				N->bMasked = Truthy(N->Doc->TryGetField(TEXT("bMasked")));
				N->bAlphaTex = Truthy(N->Doc->TryGetField(TEXT("bAlphaTexture")));
				N->bTwoSided = Truthy(N->Doc->TryGetField(TEXT("bTwoSided")));
				N->bHasAlpha = Truthy(N->Doc->TryGetField(TEXT("has_alpha")));
				N->bProcedural = Truthy(N->Doc->TryGetField(TEXT("procedural_fallback")));
				N->bBaked = Truthy(N->Doc->TryGetField(TEXT("baked")));
				const TSharedPtr<FJsonObject>* Hints = nullptr;
				if (N->Doc->TryGetObjectField(TEXT("material_hints"), Hints) && Hints->IsValid())
				{
					N->Detail = RefOf((*Hints)->TryGetField(TEXT("detail_texture")));
					N->DetailScale = Num((*Hints)->TryGetField(TEXT("detail_scale")), 8.0);
					N->bClampU = Num((*Hints)->TryGetField(TEXT("u_clamp_mode")), 0.0) == 1.0;
					N->bClampV = Num((*Hints)->TryGetField(TEXT("v_clamp_mode")), 0.0) == 1.0;
				}
				return N;
			}
			return nullptr;
		}

		FCriticalSection Mutex;
		TMap<FString, FNodePtr> Nodes;
		TMap<FString, TSharedPtr<FJsonObject>> Added;
	};

	FGraph& Graph();

	/**
	 * Transform of one TexModifier; bHasStep false when it has none, Flag names what it does instead. Tex: the texture below it, whose
	 * size UE2 divides the offsets by. (UT2004 always calculates it: the matrix saved with a material can be missing or wrong.)
	 */
	void ModifierUV(const FNode& N, const FNode& Tex, bool& bHasStep, FUV& Step, FString& Flag);
	/** The same modifier over time. */
	FArenaMaterialAnim::FStep AnimStep(const FNode& N, bool bHasStep, const FUV& Step, const FNode& Tex);
}
