// UScript natives of UE2's Canvas (Engine.Canvas), the HUD widget natives (XInterface.HudBase), HUD lines and material
// sizes, drawn through the game's canvas backend (UScriptCanvas.h). The layout rules (cursor, wrapping, clipping, the
// widget placement) are UE2's; the backend only draws rectangles and lines of text in pixels.

#include "UScriptCanvas.h"
#if OPENUT2K4_USCRIPT_ENABLED
#include "UScriptRuntime.h"
#include "../ArenaCacheRecords.h"

namespace
{
	IUSCanvasBackend* GBackend = nullptr;
	int32 GDrawCount = 0;
	/** (only compared, never followed) */
	TArray<const FUSObject*> GDrawnActors;

	/** ERenderStyle */
	constexpr uint8 STY_None = 0;

	/** Canvas properties (resolved once from Engine.Canvas). */
	struct FCanvasProps
	{
		bool bResolved = false;
		FUSPropRef Font, FontScaleX, FontScaleY, SpaceX, SpaceY, OrgX, OrgY, ClipX, ClipY, CurX, CurY, Z, Style, CurYL, DrawColor,
			bCenter, bNoSmooth, SizeX, SizeY, ColorModulate, bForceAlpha, ForcedAlpha;

		void Resolve(FUSClass* C)
		{
			if (bResolved || !C)
			{
				return;
			}
			bResolved = true;
			Font.Resolve(C, TEXT("Font"));
			FontScaleX.Resolve(C, TEXT("FontScaleX"));
			FontScaleY.Resolve(C, TEXT("FontScaleY"));
			SpaceX.Resolve(C, TEXT("SpaceX"));
			SpaceY.Resolve(C, TEXT("SpaceY"));
			OrgX.Resolve(C, TEXT("OrgX"));
			OrgY.Resolve(C, TEXT("OrgY"));
			ClipX.Resolve(C, TEXT("ClipX"));
			ClipY.Resolve(C, TEXT("ClipY"));
			CurX.Resolve(C, TEXT("CurX"));
			CurY.Resolve(C, TEXT("CurY"));
			Z.Resolve(C, TEXT("Z"));
			Style.Resolve(C, TEXT("Style"));
			CurYL.Resolve(C, TEXT("CurYL"));
			DrawColor.Resolve(C, TEXT("DrawColor"));
			bCenter.Resolve(C, TEXT("bCenter"));
			bNoSmooth.Resolve(C, TEXT("bNoSmooth"));
			SizeX.Resolve(C, TEXT("SizeX"));
			SizeY.Resolve(C, TEXT("SizeY"));
			ColorModulate.Resolve(C, TEXT("ColorModulate"));
			bForceAlpha.Resolve(C, TEXT("bForceAlpha"));
			ForcedAlpha.Resolve(C, TEXT("ForcedAlpha"));
		}
	};

	FCanvasProps& CP(FUSObject* Canvas)
	{
		static FCanvasProps P;
		if (!P.bResolved && Canvas && Canvas->Class)
		{
			// the Canvas class of Engine (a subclass passed as Self resolves the same offsets)
			FUSClass* C = Canvas->Class;
			for (int32 Guard = 0; C && C->Name != TEXT("Canvas") && Guard < 16; ++Guard)
			{
				C = C->GetSuperClass();
			}
			P.Resolve(C ? C : Canvas->Class);
		}
		return P;
	}

	bool IsCanvas(FUSObject* O)
	{
		return O && O->Data && O->IsA(FName(TEXT("Canvas")));
	}

	/** DrawColor with ColorModulate and the forced alpha, as UE2's canvas applies them. */
	FColor FinalColor(FUSObject* C)
	{
		FCanvasProps& P = CP(C);
		const FUSColor D = P.DrawColor.Get<FUSColor>(C);
		FUSPlane M = P.ColorModulate.Get<FUSPlane>(C);
		auto Mod = [](uint8 V, float S) { return uint8(FMath::Clamp(FMath::RoundToInt(float(V) * S), 0, 255)); };
		FColor Out(Mod(D.R, M.X), Mod(D.G, M.Y), Mod(D.B, M.Z), Mod(D.A, M.W));
		if (P.bForceAlpha.Get<uint32>(C) & 1)
		{
			Out.A = uint8(FMath::Clamp(FMath::RoundToInt(P.ForcedAlpha.Get<float>(C)), 0, 255));
		}
		return Out;
	}

	bool MaterialSize(FUSObject* Mat, float& U, float& V)
	{
		int32 IU = 0, IV = 0;
		if (Mat && GBackend && GBackend->MaterialSize(Mat, IU, IV))
		{
			U = float(IU);
			V = float(IV);
			return true;
		}
		U = V = 0.f;
		return false;
	}

	void Tile(FUSObject* C, FUSObject* Mat, float X, float Y, float XL, float YL, float U, float V, float UL, float VL)
	{
		FCanvasProps& P = CP(C);
		const uint8 Style = P.Style.Get<uint8>(C);
		if (!GBackend || !Mat || Style == STY_None)
		{
			return;
		}
		++GDrawCount;
		GBackend->DrawTile(Mat, X, Y, XL, YL, U, V, UL, VL, FinalColor(C), Style);
	}

	void Measure(FUSObject* C, const FString& Text, float& XL, float& YL)
	{
		FCanvasProps& P = CP(C);
		XL = YL = 0.f;
		if (GBackend)
		{
			GBackend->TextSize(P.Font.Get<FUSObject*>(C), Text, P.FontScaleX.Get<float>(C), P.FontScaleY.Get<float>(C), XL, YL);
		}
	}

	/** The same with the space after the last letter: what Canvas.StrLen says and DrawText moves the cursor by. */
	void MeasureLine(FUSObject* C, const FString& Text, float& XL, float& YL)
	{
		Measure(C, Text, XL, YL);
		if (GBackend && XL > 0.f)
		{
			FCanvasProps& P = CP(C);
			const float ScaleX = P.FontScaleX.Get<float>(C);
			XL += GBackend->LetterSpacing(P.Font.Get<FUSObject*>(C)) * (ScaleX > 0.f ? ScaleX : 1.f);
		}
	}

	/** UE2 colour codes: ESC and three colour bytes. */
	int32 VisibleLen(const FString& S)
	{
		int32 N = 0;
		for (int32 i = 0; i < S.Len(); ++i)
		{
			if (S[i] == 27)
			{
				i += 3;
				continue;
			}
			++N;
		}
		return N;
	}

	/** Splits Text into lines no wider than Width (UE2 WrappedPrint: at spaces, a word wider than a line stays whole; '\n' breaks). */
	void WrapLines(FUSObject* C, const FString& Text, float Width, TArray<FString>& OutLines)
	{
		TArray<FString> Paragraphs;
		Text.ParseIntoArray(Paragraphs, TEXT("\n"), false);
		if (Paragraphs.Num() == 0)
		{
			Paragraphs.Add(FString());
		}
		for (const FString& Para : Paragraphs)
		{
			FString Line;
			int32 i = 0;
			while (i <= Para.Len())
			{
				// next word (with its leading spaces)
				int32 j = i;
				while (j < Para.Len() && Para[j] == TEXT(' '))
				{
					++j;
				}
				while (j < Para.Len() && Para[j] != TEXT(' '))
				{
					++j;
				}
				const FString Word = Para.Mid(i, j - i);
				if (Word.IsEmpty())
				{
					break;
				}
				const FString Test = Line + Word;
				float XL = 0.f, YL = 0.f;
				MeasureLine(C, Test, XL, YL);
				// half a pixel of slack: text placed at ClipX - its own StrLen width must not wrap from float rounding
				if (XL > Width + 0.5f && !Line.IsEmpty())
				{
					OutLines.Add(Line);
					Line = Word.TrimStart();
				}
				else
				{
					Line = Test;
				}
				i = j;
			}
			OutLines.Add(Line);
		}
	}

	/** UE2 UCanvas::WrappedPrint: draws (when bDraw) and measures the wrapped text at the cursor. */
	void WrappedPrint(FUSObject* C, const FString& Text, bool bDraw, float& OutXL, float& OutYL)
	{
		FCanvasProps& P = CP(C);
		const float CurX = P.CurX.Get<float>(C), CurY = P.CurY.Get<float>(C);
		const float OrgX = P.OrgX.Get<float>(C), OrgY = P.OrgY.Get<float>(C);
		const float ClipX = P.ClipX.Get<float>(C);
		const bool bCenter = (P.bCenter.Get<uint32>(C) & 1) != 0;
		TArray<FString> Lines;
		WrapLines(C, Text, FMath::Max(1.f, ClipX - CurX), Lines);
		OutXL = OutYL = 0.f;
		const FColor Color = FinalColor(C);
		const uint8 Style = P.Style.Get<uint8>(C);
		for (const FString& Line : Lines)
		{
			float XL = 0.f, YL = 0.f;
			MeasureLine(C, Line.IsEmpty() ? FString(TEXT(" ")) : Line, XL, YL);
			if (Line.IsEmpty())
			{
				XL = 0.f;
			}
			if (bDraw && GBackend && !Line.IsEmpty() && Style != STY_None)
			{
				const float X = bCenter ? OrgX + CurX + (ClipX - CurX - XL) * 0.5f : OrgX + CurX;
				++GDrawCount;
				GBackend->DrawText(P.Font.Get<FUSObject*>(C), Line, X, OrgY + CurY + OutYL, P.FontScaleX.Get<float>(C), P.FontScaleY.Get<float>(C), Color, Style);
			}
			OutXL = FMath::Max(OutXL, XL);
			OutYL += YL;
		}
	}

	/** The longest prefix of Text that fits in Width (UE2 ClippedPrint draws the characters that fit). */
	FString ClipToWidth(FUSObject* C, const FString& Text, float Width)
	{
		float XL = 0.f, YL = 0.f;
		Measure(C, Text, XL, YL);
		if (XL <= Width)
		{
			return Text;
		}
		int32 Lo = 0, Hi = Text.Len();
		while (Lo < Hi)
		{
			const int32 Mid = (Lo + Hi + 1) / 2;
			Measure(C, Text.Left(Mid), XL, YL);
			if (XL <= Width)
			{
				Lo = Mid;
			}
			else
			{
				Hi = Mid - 1;
			}
		}
		return Text.Left(Lo);
	}

	void ArraySetStrings(FUSScriptArray* A, FUSProperty* Prop, const TArray<FString>& Strings)
	{
		if (!A || !Prop || Prop->Type != EUSType::Array || !Prop->Inner || Prop->Inner->Type != EUSType::Str)
		{
			return;
		}
		const int32 ES = Prop->Inner->ElementSize;
		for (int32 i = 0; i < A->Num; ++i)
		{
			Prop->Inner->DestroySingle(A->Data + int64(i) * ES);
		}
		A->Num = 0;
		if (Strings.Num() > A->Max)
		{
			A->Data = static_cast<uint8*>(FMemory::Realloc(A->Data, int64(Strings.Num()) * ES, 16));
			A->Max = Strings.Num();
		}
		FMemory::Memzero(A->Data, int64(Strings.Num()) * ES);
		A->Num = Strings.Num();
		for (int32 i = 0; i < Strings.Num(); ++i)
		{
			*reinterpret_cast<FString*>(A->Data + int64(i) * ES) = Strings[i];
		}
	}

	/** A struct parameter by reference: the variable's memory (or a temporary copy). */
	struct FStructRef
	{
		alignas(16) uint8 Temp[1024];
		uint8* Addr = nullptr;
	};

	/** Member of a script struct by name. */
	template <typename T>
	T Member(FUSStruct* S, const uint8* Base, const TCHAR* Name, int32 Index = 0, T Default = T())
	{
		FUSProperty* P = S ? S->FindPropertyByName(FName(Name)) : nullptr;
		if (!P || !Base || Index < 0 || Index >= P->ArrayDim)
		{
			return Default;
		}
		T V;
		FMemory::Memcpy(&V, Base + P->Offset + Index * P->ElementSize, sizeof(T));
		return V;
	}

	const uint8* MemberAddr(FUSStruct* S, const uint8* Base, const TCHAR* Name, int32 Index = 0)
	{
		FUSProperty* P = S ? S->FindPropertyByName(FName(Name)) : nullptr;
		return (P && Base && Index >= 0 && Index < P->ArrayDim) ? Base + P->Offset + Index * P->ElementSize : nullptr;
	}

	/** The struct type of a parameter of a native (from its declaration). */
	FUSStruct* ParmStruct(const TCHAR* ClassPath, const TCHAR* Function, int32 Parm)
	{
		FUSClass* C = FUSRuntime::Get().FindClass(ClassPath);
		FUSFunction* F = C ? C->FindFunction(FName(Function)) : nullptr;
		return (F && F->Parms.IsValidIndex(Parm)) ? F->Parms[Parm]->Struct : nullptr;
	}

	/** How many texels a widget shows from its first coordinate on: X1 to X2 with both of them, backwards if it is mirrored. */
	float Span(int32 From, int32 To)
	{
		return float(To >= From ? To - From + 1 : To - From - 1);
	}

	/** EDrawPivot as fractions of the size to move left / up. */
	void PivotShift(uint8 Pivot, float& SX, float& SY)
	{
		static const float XS[9] = { 0.f, 0.5f, 1.f, 1.f, 1.f, 0.5f, 0.f, 0.f, 0.5f };
		static const float YS[9] = { 0.f, 0.f, 0.f, 0.5f, 1.f, 1.f, 1.f, 0.5f, 0.5f };
		SX = Pivot < 9 ? XS[Pivot] : 0.f;
		SY = Pivot < 9 ? YS[Pivot] : 0.f;
	}

	/** HUD values the widget natives use (HUD.HudScale, HudCanvasScale, ResScaleX / Y, HudBase.TeamIndex). */
	struct FWidgetFrame
	{
		float HudScale = 1.f, HudCanvasScale = 1.f, ResScaleX = 1.f, ResScaleY = 1.f;
		int32 TeamIndex = 1;
		float ClipX = 640.f, ClipY = 480.f;
	};

	FWidgetFrame WidgetFrame(FUSObject* Hud, FUSObject* C)
	{
		static FUSPropRef HudScale, HudCanvasScale, ResScaleX, ResScaleY, TeamIndex;
		static bool bResolved = false;
		if (!bResolved)
		{
			bResolved = true;
			FUSClass* HudClass = FUSRuntime::Get().FindClass(TEXT("Engine.HUD"));
			FUSClass* HudBase = FUSRuntime::Get().FindClass(TEXT("XInterface.HudBase"));
			HudScale.Resolve(HudClass, TEXT("HudScale"));
			HudCanvasScale.Resolve(HudClass, TEXT("HudCanvasScale"));
			ResScaleX.Resolve(HudClass, TEXT("ResScaleX"));
			ResScaleY.Resolve(HudClass, TEXT("ResScaleY"));
			TeamIndex.Resolve(HudBase, TEXT("TeamIndex"));
		}
		FWidgetFrame F;
		const bool bHud = Hud && Hud->Data && Hud->IsA(FName(TEXT("HUD")));
		if (bHud)
		{
			F.HudScale = HudScale.Get<float>(Hud, 1.f);
			F.HudCanvasScale = HudCanvasScale.Get<float>(Hud, 1.f);
			F.ResScaleX = ResScaleX.Get<float>(Hud, 1.f);
			F.ResScaleY = ResScaleY.Get<float>(Hud, 1.f);
		}
		if (Hud && Hud->Data && Hud->IsA(FName(TEXT("HudBase"))))
		{
			F.TeamIndex = FMath::Clamp(TeamIndex.Get<int32>(Hud, 1), 0, 1);
		}
		FCanvasProps& P = CP(C);
		F.ClipX = P.ClipX.Get<float>(C);
		F.ClipY = P.ClipY.Get<float>(C);
		if (!bHud && F.ClipY > 0.f)
		{
			F.ResScaleX = F.ClipX / 640.f;
			F.ResScaleY = F.ClipY / 480.f;
		}
		// widgets keep their aspect ratio like OldUnreal's 3374 HUD (HUD.PostRender: ResScaleX = ResScaleY =
		// Min(SizeX / 640, SizeY / 480)); retail 3369 scripts stretch them across a wide screen
		F.ResScaleX = F.ResScaleY = FMath::Min(F.ResScaleX, F.ResScaleY);
		return F;
	}

	/** Draws with a temporary canvas colour / style (the widget natives leave the canvas as it was). */
	void TileWith(FUSObject* C, FUSObject* Mat, uint8 Style, const FUSColor& Color, float X, float Y, float XL, float YL, float U, float V, float UL, float VL)
	{
		FCanvasProps& P = CP(C);
		const FUSColor OldColor = P.DrawColor.Get<FUSColor>(C);
		const uint8 OldStyle = P.Style.Get<uint8>(C);
		P.DrawColor.Set<FUSColor>(C, Color);
		P.Style.Set<uint8>(C, Style);
		Tile(C, Mat, X, Y, XL, YL, U, V, UL, VL);
		P.DrawColor.Set<FUSColor>(C, OldColor);
		P.Style.Set<uint8>(C, OldStyle);
	}
}

void USCanvas::SetBackend(IUSCanvasBackend* Backend)
{
	GBackend = Backend;
}

IUSCanvasBackend* USCanvas::GetBackend()
{
	return GBackend;
}

int32 USCanvas::GetDrawCount()
{
	return GDrawCount;
}

bool USCanvas::HasDrawnActor(const FUSObject* Actor)
{
	return GDrawnActors.Contains(Actor);
}

void USCanvas::ResetDrawCount()
{
	GDrawCount = 0;
	GDrawnActors.Reset();
}

namespace USCanvasNatives
{
	// ---- text ----
	US_NATIVE(StrLen)
	{
		USP_GET_STR(Text);
		USP_GET_FLOAT_REF(XL);
		USP_GET_FLOAT_REF(YL);
		USP_FINISH;
		*XL = *YL = 0.f;
		if (IsCanvas(Self))
		{
			// UE2 measures from CurX 0 (the whole ClipX wide) and puts the cursor back
			FCanvasProps& P = CP(Self);
			const float OldX = P.CurX.Get<float>(Self), OldY = P.CurY.Get<float>(Self);
			P.CurX.Set<float>(Self, 0.f);
			P.CurY.Set<float>(Self, 0.f);
			WrappedPrint(Self, Text, false, *XL, *YL);
			P.CurX.Set<float>(Self, OldX);
			P.CurY.Set<float>(Self, OldY);
		}
	}

	US_NATIVE(DrawText)
	{
		USP_GET_STR(Text);
		USP_GET_UBOOL_OPTX(bCR, false);
		USP_FINISH;
		if (!IsCanvas(Self))
		{
			return;
		}
		FCanvasProps& P = CP(Self);
		float XL = 0.f, YL = 0.f;
		WrappedPrint(Self, Text, true, XL, YL);
		P.CurX.Set<float>(Self, P.CurX.Get<float>(Self) + XL);
		P.CurYL.Set<float>(Self, FMath::Max(P.CurYL.Get<float>(Self), YL));
		if (bCR & 1)
		{
			P.CurX.Set<float>(Self, 0.f);
			P.CurY.Set<float>(Self, P.CurY.Get<float>(Self) + P.CurYL.Get<float>(Self));
			P.CurYL.Set<float>(Self, 0.f);
		}
	}

	US_NATIVE(DrawTextClipped)
	{
		USP_GET_STR(Text);
		USP_GET_UBOOL_OPTX(bCheckHotKey, false);
		USP_FINISH;
		if (!IsCanvas(Self) || !GBackend)
		{
			return;
		}
		FCanvasProps& P = CP(Self);
		// (measured: with bCheckHotKey the letter after a chr(4) is underlined, by the font's own "_"; that is the cursor in a line one writes)
		int32 Marked = INDEX_NONE;
		if (bCheckHotKey & 1)
		{
			Text.FindChar(TCHAR(4), Marked);
			Text.ReplaceInline(TEXT("\x04"), TEXT(""), ESearchCase::CaseSensitive);
		}
		const float Width = P.ClipX.Get<float>(Self) - P.CurX.Get<float>(Self);
		const FString Shown = ClipToWidth(Self, Text, Width);
		if (!Shown.IsEmpty() && P.Style.Get<uint8>(Self) != STY_None)
		{
			const auto Print = [&P, Self](const FString& Letters, float Right)
			{
				++GDrawCount;
				GBackend->DrawText(P.Font.Get<FUSObject*>(Self), Letters, P.OrgX.Get<float>(Self) + P.CurX.Get<float>(Self) + Right, P.OrgY.Get<float>(Self) + P.CurY.Get<float>(Self),
					P.FontScaleX.Get<float>(Self), P.FontScaleY.Get<float>(Self), FinalColor(Self), P.Style.Get<uint8>(Self));
			};
			Print(Shown, 0.f);
			if (Marked != INDEX_NONE && Marked < Shown.Len())
			{
				float Before = 0.f, Height = 0.f;
				MeasureLine(Self, Shown.Left(Marked), Before, Height);
				Print(TEXT("_"), Before);
			}
		}
	}

	US_NATIVE(TextSize)
	{
		USP_GET_STR(Text);
		USP_GET_FLOAT_REF(XL);
		USP_GET_FLOAT_REF(YL);
		USP_FINISH;
		*XL = *YL = 0.f;
		if (IsCanvas(Self))
		{
			Measure(Self, Text, *XL, *YL);
		}
	}

	US_NATIVE(DrawTextJustified)
	{
		USP_GET_STR(Text);
		USP_GET_BYTE(Justification);
		USP_GET_FLOAT(X1);
		USP_GET_FLOAT(Y1);
		USP_GET_FLOAT(X2);
		USP_GET_FLOAT(Y2);
		USP_FINISH;
		if (!IsCanvas(Self) || !GBackend)
		{
			return;
		}
		FCanvasProps& P = CP(Self);
		const FString Shown = ClipToWidth(Self, Text, X2 - X1);
		float XL = 0.f, YL = 0.f;
		Measure(Self, Shown, XL, YL);
		float X = X1;
		if (Justification == 1)
		{
			X = X1 + (X2 - X1 - XL) * 0.5f;
		}
		else if (Justification == 2)
		{
			X = X2 - XL;
		}
		const float Y = Y1 + (Y2 - Y1 - YL) * 0.5f;
		if (!Shown.IsEmpty() && P.Style.Get<uint8>(Self) != STY_None)
		{
			++GDrawCount;
			GBackend->DrawText(P.Font.Get<FUSObject*>(Self), Shown, P.OrgX.Get<float>(Self) + X, P.OrgY.Get<float>(Self) + Y, P.FontScaleX.Get<float>(Self),
				P.FontScaleY.Get<float>(Self), FinalColor(Self), P.Style.Get<uint8>(Self));
		}
	}

	US_NATIVE(WrapStringToArray)
	{
		USP_GET_STR(Text);
		USP_GET_ARRAY_REF(Out, OutProp);
		USP_GET_FLOAT(DX);
		USP_GET_STR_OPTX(EOL, FString());
		USP_FINISH;
		TArray<FString> Lines;
		if (IsCanvas(Self))
		{
			FString Src = Text;
			if (!EOL.IsEmpty())
			{
				Src.ReplaceInline(*EOL, TEXT("\n"), ESearchCase::CaseSensitive);
			}
			WrapLines(Self, Src, FMath::Max(1.f, DX), Lines);
		}
		ArraySetStrings(Out, OutProp, Lines);
	}

	US_NATIVE(WrapText)
	{
		USP_GET_STR_REF(Text);
		USP_GET_STR_REF(Line);
		USP_GET_FLOAT(DX);
		USP_GET_OBJECT(Font);
		USP_GET_FLOAT_OPTX(FontScaleX, 1.f);
		USP_FINISH;
		// static: the first line of Text that fits DX goes to Line and is removed from Text
		*Line = FString();
		if (Text->IsEmpty())
		{
			return;
		}
		int32 Cut = Text->Len();
		if (GBackend)
		{
			int32 LastSpace = INDEX_NONE;
			for (int32 i = 1; i <= Text->Len(); ++i)
			{
				float XL = 0.f, YL = 0.f;
				GBackend->TextSize(Font, Text->Left(i), FontScaleX, 1.f, XL, YL);
				if (XL > DX)
				{
					Cut = LastSpace > 0 ? LastSpace : FMath::Max(1, i - 1);
					break;
				}
				if ((*Text)[i - 1] == TEXT(' '))
				{
					LastSpace = i;
				}
			}
		}
		*Line = Text->Left(Cut);
		*Text = Text->Mid(Cut);
	}

	// ---- tiles ----
	US_NATIVE(DrawTile)
	{
		USP_GET_OBJECT(Mat);
		USP_GET_FLOAT(XL);
		USP_GET_FLOAT(YL);
		USP_GET_FLOAT(U);
		USP_GET_FLOAT(V);
		USP_GET_FLOAT(UL);
		USP_GET_FLOAT(VL);
		USP_FINISH;
		if (!IsCanvas(Self))
		{
			return;
		}
		FCanvasProps& P = CP(Self);
		Tile(Self, Mat, P.OrgX.Get<float>(Self) + P.CurX.Get<float>(Self), P.OrgY.Get<float>(Self) + P.CurY.Get<float>(Self), XL, YL, U, V, UL, VL);
		P.CurX.Set<float>(Self, P.CurX.Get<float>(Self) + XL + P.SpaceX.Get<float>(Self));
		P.CurYL.Set<float>(Self, FMath::Max(P.CurYL.Get<float>(Self), YL));
	}

	US_NATIVE(DrawTileClipped)
	{
		USP_GET_OBJECT(Mat);
		USP_GET_FLOAT(XL);
		USP_GET_FLOAT(YL);
		USP_GET_FLOAT(U);
		USP_GET_FLOAT(V);
		USP_GET_FLOAT(UL);
		USP_GET_FLOAT(VL);
		USP_FINISH;
		if (!IsCanvas(Self))
		{
			return;
		}
		FCanvasProps& P = CP(Self);
		float CurX = P.CurX.Get<float>(Self), CurY = P.CurY.Get<float>(Self);
		const float ClipX = P.ClipX.Get<float>(Self), ClipY = P.ClipY.Get<float>(Self);
		// UE2 UCanvas::execDrawTileClipped
		if (CurX < 0.f && XL != 0.f)
		{
			const float Cut = CurX * UL / XL;
			U -= Cut;
			UL += Cut;
			XL += CurX;
			CurX = 0.f;
		}
		if (CurY < 0.f && YL != 0.f)
		{
			const float Cut = CurY * VL / YL;
			V -= Cut;
			VL += Cut;
			YL += CurY;
			CurY = 0.f;
		}
		if (XL > ClipX - CurX && XL != 0.f)
		{
			UL += (ClipX - CurX - XL) * UL / XL;
			XL = ClipX - CurX;
		}
		if (YL > ClipY - CurY && YL != 0.f)
		{
			VL += (ClipY - CurY - YL) * VL / YL;
			YL = ClipY - CurY;
		}
		if (XL > 0.f && YL > 0.f)
		{
			Tile(Self, Mat, P.OrgX.Get<float>(Self) + CurX, P.OrgY.Get<float>(Self) + CurY, XL, YL, U, V, UL, VL);
		}
		P.CurX.Set<float>(Self, CurX + XL + P.SpaceX.Get<float>(Self));
		P.CurY.Set<float>(Self, CurY);
		P.CurYL.Set<float>(Self, FMath::Max(P.CurYL.Get<float>(Self), YL));
	}

	/** UE2 UCanvas::DrawTileStretched: the corners 1:1 in texels, the middle rows and columns stretched. */
	void Stretched(FUSObject* C, FUSObject* Mat, float XL, float YL)
	{
		FCanvasProps& P = CP(C);
		float MW = 0.f, MH = 0.f;
		if (!MaterialSize(Mat, MW, MH) || MW <= 0.f || MH <= 0.f)
		{
			return;
		}
		const float X = P.OrgX.Get<float>(C) + P.CurX.Get<float>(C);
		const float Y = P.OrgY.Get<float>(C) + P.CurY.Get<float>(C);
		const float AW = FMath::Abs(XL), AH = FMath::Abs(YL);
		const float MidX = FMath::FloorToFloat(MW * 0.5f), MidY = FMath::FloorToFloat(MH * 0.5f);
		const float CW = FMath::Min(MidX, AW * 0.5f), CH = FMath::Min(MidY, AH * 0.5f);
		const float SW = AW - CW * 2.f, SH = AH - CH * 2.f;
		// corners
		Tile(C, Mat, X, Y, CW, CH, 0.f, 0.f, CW, CH);
		Tile(C, Mat, X + AW - CW, Y, CW, CH, MW - CW, 0.f, CW, CH);
		Tile(C, Mat, X, Y + AH - CH, CW, CH, 0.f, MH - CH, CW, CH);
		Tile(C, Mat, X + AW - CW, Y + AH - CH, CW, CH, MW - CW, MH - CH, CW, CH);
		if (SW > 0.f)
		{
			Tile(C, Mat, X + CW, Y, SW, CH, MidX, 0.f, 1.f, CH);
			Tile(C, Mat, X + CW, Y + AH - CH, SW, CH, MidX, MH - CH, 1.f, CH);
		}
		if (SH > 0.f)
		{
			Tile(C, Mat, X, Y + CH, CW, SH, 0.f, MidY, CW, 1.f);
			Tile(C, Mat, X + AW - CW, Y + CH, CW, SH, MW - CW, MidY, CW, 1.f);
		}
		if (SW > 0.f && SH > 0.f)
		{
			Tile(C, Mat, X + CW, Y + CH, SW, SH, MidX, MidY, 1.f, 1.f);
		}
	}

	US_NATIVE(DrawTileStretched)
	{
		USP_GET_OBJECT(Mat);
		USP_GET_FLOAT(XL);
		USP_GET_FLOAT(YL);
		USP_FINISH;
		if (IsCanvas(Self))
		{
			Stretched(Self, Mat, XL, YL);
		}
	}

	US_NATIVE(DrawTileScaled)
	{
		USP_GET_OBJECT(Mat);
		USP_GET_FLOAT(XScale);
		USP_GET_FLOAT(YScale);
		USP_FINISH;
		float MW = 0.f, MH = 0.f;
		if (!IsCanvas(Self) || !MaterialSize(Mat, MW, MH))
		{
			return;
		}
		FCanvasProps& P = CP(Self);
		const float XL = MW * XScale, YL = MH * YScale;
		Tile(Self, Mat, P.OrgX.Get<float>(Self) + P.CurX.Get<float>(Self), P.OrgY.Get<float>(Self) + P.CurY.Get<float>(Self), XL, YL, 0.f, 0.f, MW, MH);
		P.CurX.Set<float>(Self, P.CurX.Get<float>(Self) + XL + P.SpaceX.Get<float>(Self));
		P.CurYL.Set<float>(Self, FMath::Max(P.CurYL.Get<float>(Self), YL));
	}

	US_NATIVE(DrawTileJustified)
	{
		USP_GET_OBJECT(Mat);
		USP_GET_BYTE(Justification);
		USP_GET_FLOAT(XL);
		USP_GET_FLOAT(YL);
		USP_FINISH;
		float MW = 0.f, MH = 0.f;
		if (!IsCanvas(Self) || !MaterialSize(Mat, MW, MH) || MW <= 0.f || MH <= 0.f || XL <= 0.f || YL <= 0.f)
		{
			return;
		}
		FCanvasProps& P = CP(Self);
		float X = P.OrgX.Get<float>(Self) + P.CurX.Get<float>(Self);
		float Y = P.OrgY.Get<float>(Self) + P.CurY.Get<float>(Self);
		float W = XL, H = YL;
		// keep the material's aspect ratio inside the box, placed by the justification (0 left / top, 1 centre, 2 right / bottom)
		const float J = Justification == 1 ? 0.5f : (Justification == 2 ? 1.f : 0.f);
		if (MW / MH > XL / YL)
		{
			H = XL * MH / MW;
			Y += (YL - H) * J;
		}
		else
		{
			W = YL * MW / MH;
			X += (XL - W) * J;
		}
		Tile(Self, Mat, X, Y, W, H, 0.f, 0.f, MW, MH);
	}

	US_NATIVE(DrawTilePartialStretched)
	{
		USP_GET_OBJECT(Mat);
		USP_GET_FLOAT(XL);
		USP_GET_FLOAT(YL);
		USP_FINISH;
		if (IsCanvas(Self))
		{
			Stretched(Self, Mat, XL, YL);
		}
	}

	// ---- 3D ----
	US_NATIVE(WorldToScreen)
	{
		USP_GET_VECTOR(World);
		USP_FINISH;
		US_RESULT(FUSVector) = GBackend ? GBackend->WorldToScreen(World) : FUSVector();
	}

	US_NATIVE(GetCameraLocation)
	{
		USP_GET_VECTOR_REF(Loc);
		USP_GET_ROTATOR_REF(Rot);
		USP_FINISH;
		if (GBackend)
		{
			GBackend->GetCamera(*Loc, *Rot);
		}
	}

	/** DrawPortal, DrawScreenActor, SetScreenLight ...: our renderer draws the world and the first person weapon. */
	US_NATIVE(Ignore)
	{
		USSkipNativeParms(Stack);
	}

	/** (the renderer's too, but whether script draws its gun is up to script) */
	US_NATIVE(DrawActor)
	{
		USP_GET_OBJECT(Actor);
		USSkipNativeParms(Stack);
		if (Actor && GBackend)
		{
			GDrawnActors.AddUnique(Actor);
		}
	}

	/** Interaction.Initialize: UE2 sets up the interaction's state and calls its Initialized event. */
	US_NATIVE(InteractionInitialize)
	{
		USP_FINISH;
		if (Self) Self->InitExecution();
		if (FUSFunction* F = Self ? USVM::FindFunction(Self, TEXT("Initialized")) : nullptr)
		{
			FUSParms Parms(F);
			Parms.Call(Self);
		}
	}

	// ---- HUD lines (Engine.HUD) ----
	US_NATIVE(DrawCanvasLine)
	{
		USP_GET_FLOAT(X1);
		USP_GET_FLOAT(Y1);
		USP_GET_FLOAT(X2);
		USP_GET_FLOAT(Y2);
		USP_GET_STRUCT(FUSColor, Color);
		USP_FINISH;
		if (GBackend)
		{
			++GDrawCount;
			GBackend->DrawLine(X1, Y1, X2, Y2, FColor(Color.R, Color.G, Color.B, Color.A));
		}
	}

	US_NATIVE(StaticDrawCanvasLine)
	{
		USP_GET_OBJECT(C);
		USP_GET_FLOAT(X1);
		USP_GET_FLOAT(Y1);
		USP_GET_FLOAT(X2);
		USP_GET_FLOAT(Y2);
		USP_GET_STRUCT(FUSColor, Color);
		USP_FINISH;
		if (GBackend)
		{
			++GDrawCount;
			GBackend->DrawLine(X1, Y1, X2, Y2, FColor(Color.R, Color.G, Color.B, Color.A));
		}
	}

	US_NATIVE(Draw3DLine)
	{
		USP_GET_VECTOR(Start);
		USP_GET_VECTOR(End);
		USP_GET_STRUCT(FUSColor, Color);
		USP_FINISH;
		if (GBackend)
		{
			const FUSVector A = GBackend->WorldToScreen(Start), B = GBackend->WorldToScreen(End);
			if (A.Z > 0.f && B.Z > 0.f)
			{
				GBackend->DrawLine(A.X, A.Y, B.X, B.Y, FColor(Color.R, Color.G, Color.B, Color.A));
			}
		}
	}

	// ---- materials ----
	US_NATIVE(MaterialUSize)
	{
		USP_FINISH;
		float U = 0.f, V = 0.f;
		MaterialSize(Self, U, V);
		US_RESULT(int32) = int32(U);
	}

	US_NATIVE(MaterialVSize)
	{
		USP_FINISH;
		float U = 0.f, V = 0.f;
		MaterialSize(Self, U, V);
		US_RESULT(int32) = int32(V);
	}

	// ---- HUD widgets (XInterface.HudBase) ----
	/** HudBase.DrawSpriteWidget: TextureCoords scaled by TextureScale, HudCanvasScale, ResScaleX / Y and HudScale, placed at
	 * Pos in the HudCanvasScale part of the canvas plus Offset, moved by the DrawPivot, cropped by ScaleMode / Scale. */
	US_NATIVE(DrawSpriteWidget)
	{
		USP_GET_OBJECT(C);
		FStructRef W;
		USVM::GPropAddr = nullptr;
		FMemory::Memzero(W.Temp, sizeof(W.Temp));
		US_STEP_PARM(W.Temp);
		W.Addr = USVM::GPropAddr ? USVM::GPropAddr : W.Temp;
		USP_FINISH;
		static FUSStruct* S = ParmStruct(TEXT("XInterface.HudBase"), TEXT("DrawSpriteWidget"), 1);
		FUSStruct* Box = nullptr;
		if (S)
		{
			FUSProperty* TC = S->FindPropertyByName(TEXT("TextureCoords"));
			Box = TC ? TC->Struct : nullptr;
		}
		if (!S || !Box || !IsCanvas(C))
		{
			return;
		}
		const FWidgetFrame F = WidgetFrame(Self, C);
		const uint8* B = MemberAddr(S, W.Addr, TEXT("TextureCoords"));
		const int32 X1 = Member<int32>(Box, B, TEXT("X1")), Y1 = Member<int32>(Box, B, TEXT("Y1"));
		const int32 X2 = Member<int32>(Box, B, TEXT("X2")), Y2 = Member<int32>(Box, B, TEXT("Y2"));
		const float TS = Member<float>(S, W.Addr, TEXT("TextureScale"));
		const float SX = TS * F.HudCanvasScale * F.ResScaleX * F.HudScale;
		const float SY = TS * F.HudCanvasScale * F.ResScaleY * F.HudScale;
		float XL = float(FMath::Abs(X2 - X1) + 1) * SX;
		float YL = float(FMath::Abs(Y2 - Y1) + 1) * SY;
		float X = Member<float>(S, W.Addr, TEXT("PosX")) * F.HudCanvasScale * F.ClipX + (1.f - F.HudCanvasScale) * 0.5f * F.ClipX + float(Member<int32>(S, W.Addr, TEXT("OffsetX"))) * SX;
		float Y = Member<float>(S, W.Addr, TEXT("PosY")) * F.HudCanvasScale * F.ClipY + (1.f - F.HudCanvasScale) * 0.5f * F.ClipY + float(Member<int32>(S, W.Addr, TEXT("OffsetY"))) * SY;
		float PX = 0.f, PY = 0.f;
		PivotShift(Member<uint8>(S, W.Addr, TEXT("DrawPivot")), PX, PY);
		X -= XL * PX;
		Y -= YL * PY;
		float U = float(X1), V = float(Y1), UL = Span(X1, X2), VL = Span(Y1, Y2);
		const float Sc = FMath::Clamp(Member<float>(S, W.Addr, TEXT("Scale")), 0.f, 1.f);
		switch (Member<uint8>(S, W.Addr, TEXT("ScaleMode")))
		{
		case 4: // SM_Right: keeps the left part
			XL *= Sc;
			UL *= Sc;
			break;
		case 3: // SM_Left: keeps the right part
			X += XL * (1.f - Sc);
			U += UL * (1.f - Sc);
			XL *= Sc;
			UL *= Sc;
			break;
		case 1: // SM_Up: keeps the bottom part
			Y += YL * (1.f - Sc);
			V += VL * (1.f - Sc);
			YL *= Sc;
			VL *= Sc;
			break;
		case 2: // SM_Down: keeps the top part
			YL *= Sc;
			VL *= Sc;
			break;
		default:
			break;
		}
		if (XL <= 0.f || YL <= 0.f)
		{
			return;
		}
		const FUSColor Tint = Member<FUSColor>(S, W.Addr, TEXT("Tints"), F.TeamIndex);
		TileWith(C, Member<FUSObject*>(S, W.Addr, TEXT("WidgetTexture")), Member<uint8>(S, W.Addr, TEXT("RenderStyle")), Tint, X, Y, XL, YL, U, V, UL, VL);
	}

	/** HudBase.DrawNumericWidget: Value in the DigitSet's cells (MinDigitCount padding: zeroes or blank cells), placed like a sprite. */
	US_NATIVE(DrawNumericWidget)
	{
		USP_GET_OBJECT(C);
		FStructRef W, D;
		USVM::GPropAddr = nullptr;
		FMemory::Memzero(W.Temp, sizeof(W.Temp));
		US_STEP_PARM(W.Temp);
		W.Addr = USVM::GPropAddr ? USVM::GPropAddr : W.Temp;
		USVM::GPropAddr = nullptr;
		FMemory::Memzero(D.Temp, sizeof(D.Temp));
		US_STEP_PARM(D.Temp);
		D.Addr = USVM::GPropAddr ? USVM::GPropAddr : D.Temp;
		USP_FINISH;
		static FUSStruct* SN = ParmStruct(TEXT("XInterface.HudBase"), TEXT("DrawNumericWidget"), 1);
		static FUSStruct* SD = ParmStruct(TEXT("XInterface.HudBase"), TEXT("DrawNumericWidget"), 2);
		FUSStruct* Box = nullptr;
		if (SD)
		{
			FUSProperty* TC = SD->FindPropertyByName(TEXT("TextureCoords"));
			Box = TC ? TC->Struct : nullptr;
		}
		if (!SN || !SD || !Box || !IsCanvas(C))
		{
			return;
		}
		const FWidgetFrame F = WidgetFrame(Self, C);
		const int32 Value = Member<int32>(SN, W.Addr, TEXT("Value"));
		const FString Str = FString::FromInt(Value);
		const int32 MinDigits = Member<int32>(SN, W.Addr, TEXT("MinDigitCount"));
		const bool bZeroes = Member<int32>(SN, W.Addr, TEXT("bPadWithZeroes")) != 0;
		TArray<int32, TInlineAllocator<16>> Cells; // digit index, -1 blank
		for (int32 Pad = MinDigits - Str.Len(); Pad > 0; --Pad)
		{
			Cells.Add(bZeroes ? 0 : -1);
		}
		for (TCHAR Ch : Str)
		{
			Cells.Add(Ch == TEXT('-') ? 10 : int32(Ch - TEXT('0')));
		}
		const float TS = Member<float>(SN, W.Addr, TEXT("TextureScale"));
		const float SX = TS * F.HudCanvasScale * F.ResScaleX * F.HudScale;
		const float SY = TS * F.HudCanvasScale * F.ResScaleY * F.HudScale;
		auto CellBox = [&](int32 Index, int32& X1, int32& Y1, int32& X2, int32& Y2)
		{
			const uint8* B = MemberAddr(SD, D.Addr, TEXT("TextureCoords"), FMath::Clamp(Index, 0, 10));
			X1 = Member<int32>(Box, B, TEXT("X1"));
			Y1 = Member<int32>(Box, B, TEXT("Y1"));
			X2 = Member<int32>(Box, B, TEXT("X2"));
			Y2 = Member<int32>(Box, B, TEXT("Y2"));
		};
		float TotalW = 0.f, MaxH = 0.f;
		for (int32 Cell : Cells)
		{
			int32 X1, Y1, X2, Y2;
			CellBox(Cell < 0 ? 0 : Cell, X1, Y1, X2, Y2);
			TotalW += float(FMath::Abs(X2 - X1) + 1) * SX;
			MaxH = FMath::Max(MaxH, float(FMath::Abs(Y2 - Y1) + 1) * SY);
		}
		float X = Member<float>(SN, W.Addr, TEXT("PosX")) * F.HudCanvasScale * F.ClipX + (1.f - F.HudCanvasScale) * 0.5f * F.ClipX + float(Member<int32>(SN, W.Addr, TEXT("OffsetX"))) * SX;
		float Y = Member<float>(SN, W.Addr, TEXT("PosY")) * F.HudCanvasScale * F.ClipY + (1.f - F.HudCanvasScale) * 0.5f * F.ClipY + float(Member<int32>(SN, W.Addr, TEXT("OffsetY"))) * SY;
		float PX = 0.f, PY = 0.f;
		PivotShift(Member<uint8>(SN, W.Addr, TEXT("DrawPivot")), PX, PY);
		X -= TotalW * PX;
		Y -= MaxH * PY;
		FUSObject* Mat = Member<FUSObject*>(SD, D.Addr, TEXT("DigitTexture"));
		const FUSColor Tint = Member<FUSColor>(SN, W.Addr, TEXT("Tints"), F.TeamIndex);
		const uint8 Style = Member<uint8>(SN, W.Addr, TEXT("RenderStyle"));
		for (int32 Cell : Cells)
		{
			int32 X1, Y1, X2, Y2;
			CellBox(Cell < 0 ? 0 : Cell, X1, Y1, X2, Y2);
			const float CW = float(FMath::Abs(X2 - X1) + 1) * SX;
			if (Cell >= 0)
			{
				TileWith(C, Mat, Style, Tint, X, Y, CW, float(FMath::Abs(Y2 - Y1) + 1) * SY, float(X1), float(Y1), Span(X1, X2), Span(Y1, Y2));
			}
			X += CW;
		}
	}

	// ---- client-side helpers HUD and menu code reaches ----
	US_NATIVE(EmptyString)
	{
		USSkipNativeParms(Stack);
		if (Result)
		{
			US_RESULT(FString) = FString();
		}
	}

	/** One record of UT2004's cache (the .ucl files), in the fields that the structure for it has. */
	void PutRecord(FUSStruct& S, uint8* E, const ArenaCacheRecords::FRecord& Record, int32 Number)
	{
		// a field, what the files call it, and what they have for it if the text it refers to is not there
		static const TCHAR* Fields[][3] = {
			{ TEXT("ClassName"), TEXT("ClassName"), nullptr }, { TEXT("FriendlyName"), TEXT("FriendlyName"), TEXT("FallbackName") },
			{ TEXT("Description"), TEXT("Description"), TEXT("FallbackDesc") }, { TEXT("IconMaterialName"), TEXT("IconMaterialName"), nullptr },
			{ TEXT("ConfigMenuClassName"), TEXT("ConfigMenuClassName"), nullptr }, { TEXT("GroupName"), TEXT("GroupName"), nullptr },
			{ TEXT("PickupClassName"), TEXT("PickupClassName"), nullptr }, { TEXT("AttachmentClassName"), TEXT("AttachmentClassName"), nullptr },
			{ TEXT("PackageName"), TEXT("PackageName"), nullptr }, { TEXT("FallbackPackage"), TEXT("FallbackPackage"), nullptr },
			{ TEXT("bEnglishOnly"), TEXT("EnglishOnly"), nullptr }, { TEXT("CrosshairTexture"), TEXT("CrosshairTexture"), nullptr },
			{ TEXT("GameName"), TEXT("GameName"), TEXT("FallbackName") }, { TEXT("GameAcronym"), TEXT("GameAcronym"), nullptr }, { TEXT("TextName"), TEXT("TextName"), nullptr },
			{ TEXT("MapListClassName"), TEXT("MapListClassName"), nullptr }, { TEXT("MapPrefix"), TEXT("MapPrefix"), nullptr }, { TEXT("ScreenshotRef"), TEXT("Screenshot"), nullptr },
			{ TEXT("HUDMenu"), TEXT("HUDMenu"), nullptr }, { TEXT("RulesMenu"), TEXT("RulesMenu"), nullptr }, { TEXT("bTeamGame"), TEXT("TeamGame"), nullptr },
			{ TEXT("Acronym"), TEXT("Acronym"), nullptr }, { TEXT("MapName"), TEXT("MapName"), nullptr }, { TEXT("Author"), TEXT("Author"), nullptr },
			{ TEXT("PlayerCountMin"), TEXT("PlayerCountMin"), nullptr }, { TEXT("PlayerCountMax"), TEXT("PlayerCountMax"), nullptr }, { TEXT("ExtraInfo"), TEXT("ExtraInfo"), nullptr } };
		const auto Text = [&Record](const TCHAR* Key) { const FString* V = Key ? Record.Find(Key) : nullptr; return V ? ArenaCacheRecords::Unquote(*V) : FString(); };
		for (const TCHAR* const (&F)[3] : Fields)
		{
			const FUSProperty* const P = S.FindPropertyByName(F[0]);
			if (!P)
			{
				continue;
			}
			const FString Value = F[2] ? ArenaCacheRecords::LocRef(Text(F[1]), Text(F[2])) : Text(F[1]);
			if (P->Type == EUSType::Str)
			{
				*reinterpret_cast<FString*>(E + P->Offset) = Value;
			}
			else if (P->Type == EUSType::Bool)
			{
				*reinterpret_cast<uint32*>(E + P->Offset) = Value == TEXT("1") || Value.Equals(TEXT("True"), ESearchCase::IgnoreCase) ? 1u : 0u;
			}
			else if (P->Type == EUSType::Int)
			{
				*reinterpret_cast<int32*>(E + P->Offset) = FCString::Atoi(*Value);
			}
			else if (P->Type == EUSType::Object && !Value.IsEmpty())
			{
				*reinterpret_cast<FUSObject**>(E + P->Offset) = FUSRuntime::Get().GetPlaceholder(Value, FUSRuntime::Get().FindClass(TEXT("Engine.Texture")));
			}
		}
		if (const FUSProperty* const Group = S.FindPropertyByName(TEXT("GameTypeGroup")))
		{
			// (0: of UT2003, 1: of its Bonus Pack, 2: of UT2004, 3: of a mod)
			FString Class = Text(TEXT("ClassName")), Package;
			Class.Split(TEXT("."), &Package, nullptr);
			const bool bBonus = Package.Equals(TEXT("BonusPack"), ESearchCase::IgnoreCase) || Package.Equals(TEXT("SkaarjPack"), ESearchCase::IgnoreCase);
			const bool bNew = Package.Equals(TEXT("Onslaught"), ESearchCase::IgnoreCase) || Package.Equals(TEXT("UT2k4Assault"), ESearchCase::IgnoreCase)
				|| Class.Equals(TEXT("XGame.xVehicleCTFGame"), ESearchCase::IgnoreCase) || Class.Equals(TEXT("XGame.InstagibCTF"), ESearchCase::IgnoreCase);
			E[Group->Offset] = bBonus ? 1 : bNew ? 2 : Package.Equals(TEXT("XGame"), ESearchCase::IgnoreCase) ? 0 : 3;
		}
		if (const FUSProperty* const Index = S.FindPropertyByName(TEXT("RecordIndex")))
		{
			*reinterpret_cast<int32*>(E + Index->Offset) = Number;
		}
	}

	/** Makes room for so many. False: that is no array of structures. */
	bool SizeArray(FUSScriptArray* Out, const FUSProperty* OutProp, int32 Num)
	{
		FUSProperty* const Inner = OutProp && OutProp->Type == EUSType::Array ? OutProp->Inner : nullptr;
		if (!Out || !Inner)
		{
			return false;
		}
		const int32 ES = Inner->ElementSize;
		for (int32 i = 0; i < Out->Num; ++i)
		{
			Inner->DestroySingle(Out->Data + int64(i) * ES);
		}
		Out->Max = FMath::Max(1, Num);
		Out->Data = static_cast<uint8*>(FMemory::Realloc(Out->Data, int64(Out->Max) * ES, 16));
		Out->Num = Num;
		FMemory::Memzero(Out->Data, int64(Out->Max) * ES);
		return true;
	}

	/** The records of a kind; with Key those alone that have Wanted there. */
	void ListRecords(FUSScriptArray* Out, const FUSProperty* OutProp, const TCHAR* Kind, const TCHAR* Key = nullptr, const FString& Wanted = FString())
	{
		const TArray<ArenaCacheRecords::FRecord> Records = ArenaCacheRecords::Read(Kind);
		TArray<int32> Chosen;
		for (int32 i = 0; i < Records.Num(); ++i)
		{
			const FString* const Its = Key && !Wanted.IsEmpty() ? Records[i].Find(Key) : nullptr;
			if (!Key || Wanted.IsEmpty() || (Its && ArenaCacheRecords::Unquote(*Its).Equals(Wanted, ESearchCase::IgnoreCase)))
			{
				Chosen.Add(i);
			}
		}
		FUSStruct* const S = OutProp && OutProp->Type == EUSType::Array && OutProp->Inner ? OutProp->Inner->Struct : nullptr;
		if (!S || !SizeArray(Out, OutProp, Chosen.Num()))
		{
			return;
		}
		for (int32 i = 0; i < Chosen.Num(); ++i)
		{
			PutRecord(*S, Out->Data + int64(i) * OutProp->Inner->ElementSize, Records[Chosen[i]], Chosen[i]);
		}
	}

	template <int32 Kind>
	US_NATIVE(GetRecordList)
	{
		USP_GET_ARRAY_REF(Out, OutProp);
		USSkipNativeParms(Stack);
		static const TCHAR* Kinds[] = { TEXT("Crosshair"), TEXT("Weapon"), TEXT("Vehicle"), TEXT("Mutator"), TEXT("Announcer"), TEXT("Game") };
		ListRecords(Out, OutProp, Kinds[Kind]);
	}
	US_NATIVE(GetMapList)
	{
		USP_GET_ARRAY_REF(Out, OutProp);
		USP_GET_STR_OPTX(Acronym, FString());
		USP_FINISH;
		ListRecords(Out, OutProp, TEXT("Map"), TEXT("Acronym"), Acronym);
	}
	/** The one record of that name. */
	template <int32 Kind>
	US_NATIVE(GetRecord)
	{
		USP_GET_STR(Name);
		USP_FINISH;
		static const TCHAR* Kinds[][3] = { { TEXT("Weapon"), TEXT("ClassName"), TEXT("WeaponRecord") }, { TEXT("Vehicle"), TEXT("ClassName"), TEXT("VehicleRecord") },
			{ TEXT("Mutator"), TEXT("ClassName"), TEXT("MutatorRecord") }, { TEXT("Announcer"), TEXT("ClassName"), TEXT("AnnouncerRecord") },
			{ TEXT("Game"), TEXT("ClassName"), TEXT("GameRecord") }, { TEXT("Map"), TEXT("MapName"), TEXT("MapRecord") } };
		FUSClass* const Manager = FUSRuntime::Get().FindClass(TEXT("Engine.CacheManager"));
		const FUSFunction* const Mine = Manager ? Manager->FindFunction(FName(*(FString(TEXT("Get")) + Kinds[Kind][2]))) : nullptr;
		FUSStruct* const S = Mine && Mine->ReturnProperty ? Mine->ReturnProperty->Struct : nullptr;
		if (!Result || !S)
		{
			return;
		}
		const TArray<ArenaCacheRecords::FRecord> Records = ArenaCacheRecords::Read(Kinds[Kind][0]);
		for (int32 i = 0; i < Records.Num(); ++i)
		{
			const FString* const Its = Records[i].Find(Kinds[Kind][1]);
			if (Its && ArenaCacheRecords::Unquote(*Its).Equals(Name, ESearchCase::IgnoreCase))
			{
				PutRecord(*S, static_cast<uint8*>(Result), Records[i], i);
				return;
			}
		}
	}

	/** Names, as an array of strings. */
	void PutNames(FUSScriptArray* Out, const FUSProperty* OutProp, const TArray<FString>& Names)
	{
		if (OutProp && OutProp->Inner && OutProp->Inner->Type == EUSType::Str && SizeArray(Out, OutProp, Names.Num()))
		{
			for (int32 i = 0; i < Names.Num(); ++i)
			{
				*reinterpret_cast<FString*>(Out->Data + int64(i) * OutProp->Inner->ElementSize) = Names[i];
			}
		}
	}
	US_NATIVE(GetTeamSymbolList)
	{
		USP_GET_ARRAY_REF(Out, OutProp);
		USP_GET_UBOOL_OPTX(bNoSinglePlayer, false);
		USP_FINISH;
		TArray<FString> Names;
		for (const ArenaCacheRecords::FPublic* const Its : ArenaCacheRecords::FindPublic(TEXT("Texture")))
		{
			// (those of the ladder's teams are described as "SP")
			if (Its->Name.StartsWith(TEXT("TeamSymbols"), ESearchCase::IgnoreCase) && !(bNoSinglePlayer && Its->Description.Equals(TEXT("SP"), ESearchCase::IgnoreCase)))
			{
				Names.Add(Its->Name);
			}
		}
		PutNames(Out, OutProp, Names);
	}
	US_NATIVE(GetNextInt)
	{
		USP_GET_STR(Class);
		USP_GET_INT(Number);
		USP_FINISH;
		const TArray<const ArenaCacheRecords::FPublic*> Its = ArenaCacheRecords::FindPublic(Class);
		US_RESULT(FString) = Its.IsValidIndex(Number) ? Its[Number]->Name : FString();
	}
	US_NATIVE(GetNextIntDesc)
	{
		USP_GET_STR(Class);
		USP_GET_INT(Number);
		USP_GET_STR_REF(Entry);
		USP_GET_STR_REF(Description);
		USP_FINISH;
		const TArray<const ArenaCacheRecords::FPublic*> Its = ArenaCacheRecords::FindPublic(Class);
		*Entry = Its.IsValidIndex(Number) ? Its[Number]->Name : FString();
		*Description = Its.IsValidIndex(Number) ? Its[Number]->Description : FString();
	}
	US_NATIVE(GetAllIntDesc)
	{
		USP_GET_STR(Class);
		USP_GET_ARRAY_REF(Entries, EntriesProp);
		USP_GET_ARRAY_REF(Descriptions, DescriptionsProp);
		USP_FINISH;
		TArray<FString> Names, Texts;
		for (const ArenaCacheRecords::FPublic* const Its : ArenaCacheRecords::FindPublic(Class))
		{
			Names.Add(Its->Name);
			Texts.Add(Its->Description);
		}
		PutNames(Entries, EntriesProp, Names);
		PutNames(Descriptions, DescriptionsProp, Texts);
	}

	/** GUIFont.GetFont(XRes): (GUIFont.LoadFont / FontArrayFonts are not kept). */
	US_NATIVE(GUIFontGetFont)
	{
		USP_GET_INT(XRes);
		USP_FINISH;
		US_RESULT(FUSObject*) = USNatives::PickMenuFont(Self, XRes);
	}

	/** GUIFont.GetFontB(XRes, YRes): the same, for a height that the font keeps (parm_YRes). */
	US_NATIVE(GUIFontGetFontB)
	{
		USP_GET_INT(XRes);
		USP_GET_INT(YRes);
		USP_FINISH;
		US_RESULT(FUSObject*) = USNatives::FitMenuFont(Self, XRes, YRes);
	}
}

/**
 * One font for each size of screen. Measured with GetFontB for 192 sizes: the height alone decides (600, 768, 960 and 1200 lines are the
 * steps), and only without one the width does.
 */
FUSObject* USNatives::PickMenuFont(FUSObject* GUIFont, int32 XRes)
{
	FUSProperty* const Names = GUIFont && GUIFont->Data ? GUIFont->FindProperty(TEXT("FontArrayNames")) : nullptr;
	if (!Names || Names->Type != EUSType::Array || !Names->Inner || Names->Inner->Type != EUSType::Str)
	{
		return nullptr;
	}
	const FUSScriptArray* const A = reinterpret_cast<const FUSScriptArray*>(GUIFont->Data + Names->Offset);
	if (A->Num <= 0)
	{
		return nullptr;
	}
	const FUSProperty* const Fixed = GUIFont->FindProperty(TEXT("bFixedSize"));
	const FUSProperty* const Lines = GUIFont->FindProperty(TEXT("parm_YRes"));
	const int32 YRes = Lines && Lines->Type == EUSType::Int ? *reinterpret_cast<const int32*>(GUIFont->Data + Lines->Offset) : 0;
	int32 Index = 0;
	if (!Fixed || !(*reinterpret_cast<const uint32*>(GUIFont->Data + Fixed->Offset) & 1))
	{
		Index = YRes > 0 ? (YRes < 600 ? 0 : YRes < 768 ? 1 : YRes < 960 ? 2 : YRes < 1200 ? 3 : 4)
			: (XRes < 800 ? 0 : XRes < 1024 ? 1 : XRes < 1280 ? 2 : XRes < 1600 ? 3 : 4);
	}
	const FString& Path = *reinterpret_cast<const FString*>(A->Data + int64(FMath::Min(Index, A->Num - 1)) * Names->Inner->ElementSize);
	return FUSRuntime::Get().FindObject(Path);
}

FUSObject* USNatives::FitMenuFont(FUSObject* GUIFont, int32 XRes, int32 YRes)
{
	if (!GUIFont || !GUIFont->Data)
	{
		return nullptr;
	}
	if (const FUSProperty* const Lines = GUIFont->FindProperty(TEXT("parm_YRes")); Lines && Lines->Type == EUSType::Int)
	{
		*reinterpret_cast<int32*>(GUIFont->Data + Lines->Offset) = YRes;
	}
	// (the fonts of the game menu choose for themselves, in script)
	FUSFunction* const Own = USVM::FindFunction(GUIFont, FName(TEXT("GetFont")));
	if (Own && !(Own->FunctionFlags & FUNC_Native))
	{
		FUSParms Parms(Own);
		Parms.Int(XRes);
		Parms.Call(GUIFont);
		return Parms.ReturnObject();
	}
	return PickMenuFont(GUIFont, XRes);
}

namespace USNatives
{
	void RegisterCanvas()
	{
		using namespace USCanvasNatives;
		static const FUSNativeEntry Entries[] = {
			{ TEXT("Canvas"), TEXT("StrLen"), &StrLen }, { TEXT("Canvas"), TEXT("DrawText"), &DrawText },
			{ TEXT("Canvas"), TEXT("DrawTextClipped"), &DrawTextClipped }, { TEXT("Canvas"), TEXT("TextSize"), &TextSize },
			{ TEXT("Canvas"), TEXT("DrawTextJustified"), &DrawTextJustified }, { TEXT("Canvas"), TEXT("WrapStringToArray"), &WrapStringToArray },
			{ TEXT("Canvas"), TEXT("WrapText"), &WrapText },
			{ TEXT("Canvas"), TEXT("DrawTile"), &DrawTile }, { TEXT("Canvas"), TEXT("DrawTileClipped"), &DrawTileClipped },
			{ TEXT("Canvas"), TEXT("DrawTileStretched"), &DrawTileStretched }, { TEXT("Canvas"), TEXT("DrawTileScaled"), &DrawTileScaled },
			{ TEXT("Canvas"), TEXT("DrawTileJustified"), &DrawTileJustified }, { TEXT("Canvas"), TEXT("DrawTilePartialStretched"), &DrawTilePartialStretched },
			{ TEXT("Canvas"), TEXT("WorldToScreen"), &WorldToScreen }, { TEXT("Canvas"), TEXT("GetCameraLocation"), &GetCameraLocation },
			{ TEXT("Canvas"), TEXT("DrawActor"), &DrawActor }, { TEXT("Canvas"), TEXT("DrawActorClipped"), &Ignore },
			{ TEXT("Canvas"), TEXT("DrawPortal"), &Ignore }, { TEXT("Canvas"), TEXT("DrawScreenActor"), &Ignore },
			{ TEXT("Canvas"), TEXT("SetScreenLight"), &Ignore }, { TEXT("Canvas"), TEXT("SetScreenProjector"), &Ignore },
			{ TEXT("Canvas"), TEXT("Clear"), &Ignore },
			// (PostRender has the weapon in the hand draw itself with it: AArenaHUD does that whatever the HUD, FUE2NetScriptHUD::DrawWeaponOverlay)
			{ TEXT("HUD"), TEXT("CanvasDrawActors"), &Ignore },
			{ TEXT("HUD"), TEXT("DrawCanvasLine"), &DrawCanvasLine }, { TEXT("HUD"), TEXT("StaticDrawCanvasLine"), &StaticDrawCanvasLine },
			{ TEXT("HUD"), TEXT("Draw3DLine"), &Draw3DLine },
			{ TEXT("Material"), TEXT("MaterialUSize"), &MaterialUSize }, { TEXT("Material"), TEXT("MaterialVSize"), &MaterialVSize },
			{ TEXT("HudBase"), TEXT("DrawSpriteWidget"), &DrawSpriteWidget }, { TEXT("HudBase"), TEXT("DrawNumericWidget"), &DrawNumericWidget },
			// client code around HUDs and scoreboards: no effect on what they draw
			{ TEXT("Interaction"), TEXT("Initialize"), &InteractionInitialize }, { TEXT("FileLog"), TEXT("Logf"), &Ignore },
			{ TEXT("FileLog"), TEXT("OpenLog"), &Ignore }, { TEXT("FileLog"), TEXT("CloseLog"), &Ignore },
			{ TEXT("Actor"), TEXT("GetAnimParams"), &Ignore }, { TEXT("PlayerController"), TEXT("GetDefaultURL"), &EmptyString },
			{ TEXT("GUIFont"), TEXT("GetFont"), &GUIFontGetFont }, { TEXT("GUIFont"), TEXT("GetFontB"), &GUIFontGetFontB }, { TEXT("CacheManager"), TEXT("GetCrosshairList"), &GetRecordList<0> },
			{ TEXT("CacheManager"), TEXT("GetWeaponList"), &GetRecordList<1> }, { TEXT("CacheManager"), TEXT("GetVehicleList"), &GetRecordList<2> },
			{ TEXT("CacheManager"), TEXT("GetMutatorList"), &GetRecordList<3> }, { TEXT("CacheManager"), TEXT("GetAnnouncerList"), &GetRecordList<4> },
			{ TEXT("CacheManager"), TEXT("GetGameTypeList"), &GetRecordList<5> }, { TEXT("CacheManager"), TEXT("GetMapList"), &GetMapList },
			{ TEXT("CacheManager"), TEXT("GetTeamSymbolList"), &GetTeamSymbolList }, { TEXT("CacheManager"), TEXT("GetWeaponRecord"), &GetRecord<0> },
			{ TEXT("CacheManager"), TEXT("GetVehicleRecord"), &GetRecord<1> }, { TEXT("CacheManager"), TEXT("GetMutatorRecord"), &GetRecord<2> },
			{ TEXT("CacheManager"), TEXT("GetAnnouncerRecord"), &GetRecord<3> }, { TEXT("CacheManager"), TEXT("GetGameRecord"), &GetRecord<4> },
			{ TEXT("CacheManager"), TEXT("GetMapRecord"), &GetRecord<5> }, { TEXT("Actor"), TEXT("GetNextInt"), &GetNextInt },
			{ TEXT("Actor"), TEXT("GetNextIntDesc"), &GetNextIntDesc }, { TEXT("Actor"), TEXT("GetAllIntDesc"), &GetAllIntDesc },
		};
		Register(Entries, UE_ARRAY_COUNT(Entries));
	}
}

#endif // OPENUT2K4_USCRIPT_ENABLED
