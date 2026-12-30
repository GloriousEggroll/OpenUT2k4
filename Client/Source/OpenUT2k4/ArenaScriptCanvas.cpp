#include "ArenaScriptCanvas.h"

#if OPENUT2K4_USCRIPT_ENABLED

#include "ArenaCanvasBlend.h"
#include "ArenaHUDWidgets.h"
#include "ArenaHudFonts.h"
#include "ArenaMaterialAnim.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeContentPrivate.h"
#include "Net/UE2NetLog.h"
#include "Net/UE2NetModContent.h"
#include "UScript/UScriptBridge.h"
#include "UScript/UScriptRuntime.h"
#include "CanvasItem.h"
#include "Dom/JsonObject.h"
#include "Engine/Canvas.h"
#include "Engine/Font.h"
#include "Engine/Texture2D.h"
#include "GameFramework/PlayerController.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "TextureResource.h"

namespace
{
	// ERenderStyle
	constexpr uint8 STY_None = 0;
	constexpr uint8 STY_Normal = 1;
	constexpr uint8 STY_Masked = 2;
	constexpr uint8 STY_Translucent = 3;
	constexpr uint8 STY_Modulated = 4;
	constexpr uint8 STY_Additive = 6;
	constexpr uint8 STY_Subtractive = 7;

	/** Text without the UE2 colour codes (ESC R G B). */
	FString StripColourCodes(const FString& S)
	{
		FString Out;
		Out.Reserve(S.Len());
		for (int32 i = 0; i < S.Len(); ++i)
		{
			if (S[i] == 27)
			{
				i += 3;
				continue;
			}
			Out.AppendChar(S[i]);
		}
		return Out;
	}

	/** The content cache's json of a texture or material (converted from its package first when only a mod has it). */
	TSharedPtr<FJsonObject> FindJson(const FString& Path, const FString& ClassName, bool& bOutTexture, bool bConvert)
	{
		FString File = ArenaRuntimeContent::FindCacheFileByObjectPath(TEXT("textures"), Path, TEXT(".json"));
		bOutTexture = !File.IsEmpty();
		if (File.IsEmpty())
		{
			File = ArenaRuntimeContent::FindCacheFileByObjectPath(TEXT("materials"), Path, TEXT(".json"));
		}
		if (File.IsEmpty() && bConvert && UE2NetModContent::EnsureConverted(Path, ClassName))
		{
			return FindJson(Path, ClassName, bOutTexture, false);
		}
		FString Text;
		TSharedPtr<FJsonObject> Root;
		if (!File.IsEmpty() && FFileHelper::LoadFileToString(Text, *File))
		{
			FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root);
		}
		return Root;
	}

	/** A value from the content cache as a class's defaultproperties has it. */
	FString TextOf(const FJsonValue& Value)
	{
		switch (Value.Type)
		{
		case EJson::Number:
			return FString::SanitizeFloat(Value.AsNumber(), 0);
		case EJson::Boolean:
			return Value.AsBool() ? TEXT("True") : TEXT("False");
		case EJson::String:
			return Value.AsString();
		case EJson::Object:
		{
			TArray<FString> Fields;
			for (const auto& Field : Value.AsObject()->Values)
			{
				if (const FString Key(*Field.Key); Field.Value.IsValid() && !Key.StartsWith(TEXT("_")))
				{
					Fields.Add(Key + TEXT("=") + TextOf(*Field.Value));
				}
			}
			return TEXT("(") + FString::Join(Fields, TEXT(",")) + TEXT(")");
		}
		default:
			return FString();
		}
	}

	/** One of the objects that a material is made of. */
	FUSObject* PartOf(FUSObject* Mat, const TCHAR* Name)
	{
		FUSObject* Part = FUSRuntime::Get().MaterializePlaceholder(Mat) ? USValues::Read<FUSObject*>(Mat, Name) : nullptr;
		return Part && FUSRuntime::Get().MaterializePlaceholder(Part) ? Part : nullptr;
	}

	bool IsColour(const FUSObject* Mat)
	{
		return Mat && Mat->IsA(TEXT("ConstantMaterial"));
	}

	void ReadTurns(const FUSObject* Modifier, const TCHAR* Name, double (&Out)[3])
	{
		const FUSRotator R = USValues::Read<FUSRotator>(Modifier, Name);
		Out[0] = R.Yaw / 65536.0;
		Out[1] = R.Pitch / 65536.0;
		Out[2] = R.Roll / 65536.0;
	}

	/** The part of a material that moves its texture, with the values it has now. Size: of the material. */
	FArenaMaterialAnim::FStep StepOf(FUSObject* Modifier, const FVector2D& Size, double Time)
	{
		using EType = FArenaMaterialAnim::FStep::EType;
		FArenaMaterialAnim::FStep Step;
		Step.Offset[0] = USValues::Read<float>(Modifier, TEXT("UOffset")) / Size.X;
		Step.Offset[1] = USValues::Read<float>(Modifier, TEXT("VOffset")) / Size.Y;
		if (Modifier->IsA(TEXT("TexScaler")))
		{
			const float U = USValues::Read<float>(Modifier, TEXT("UScale"), 1.f), V = USValues::Read<float>(Modifier, TEXT("VScale"), 1.f);
			Step.Matrix[0] = U != 0.f ? 1.0 / U : 1.0;
			Step.Matrix[3] = V != 0.f ? 1.0 / V : 1.0;
			Step.Matrix[4] = Step.Offset[0];
			Step.Matrix[5] = Step.Offset[1];
		}
		else if (Modifier->IsA(TEXT("TexPanner")))
		{
			const FRotator Direction = USUnits::FromUE2(USValues::Read<FUSRotator>(Modifier, TEXT("PanDirection")));
			const FVector Pan = Direction.Vector() * USValues::Read<float>(Modifier, TEXT("PanRate"), 0.1f);
			Step.Type = EType::Pan;
			Step.Rate[0] = Pan.X;
			Step.Rate[1] = Pan.Y;
		}
		else if (Modifier->IsA(TEXT("VariableTexPanner")))
		{
			// (its pace changes: it goes on from where it is)
			const float Last = USValues::Read<float>(Modifier, TEXT("LastTime"));
			const float Way = USValues::Read<float>(Modifier, TEXT("PanOffset")) + FMath::Clamp(float(Time) - Last, 0.f, 1.f) * USValues::Read<float>(Modifier, TEXT("PanRate"), 0.1f);
			USValues::Put<float>(Modifier, TEXT("LastTime"), float(Time));
			USValues::Put<float>(Modifier, TEXT("PanOffset"), FMath::Fmod(Way, 1.f));
			const FVector Direction = USUnits::FromUE2(USValues::Read<FUSRotator>(Modifier, TEXT("PanDirection"))).Vector();
			Step.Matrix[4] = Direction.X * Way;
			Step.Matrix[5] = Direction.Y * Way;
		}
		else if (Modifier->IsA(TEXT("TexRotator")))
		{
			const uint8 Type = USValues::Read<uint8>(Modifier, TEXT("TexRotationType"));
			ReadTurns(Modifier, TEXT("Rotation"), Step.Angle);
			if (Type == 0)
			{
				Step.Turn(Step.Angle, Step.Matrix);
			}
			else if (Type == 1)
			{
				Step.Type = EType::Rotate;
				FMemory::Memcpy(Step.Rate, Step.Angle, sizeof(Step.Rate));
			}
			else
			{
				Step.Type = EType::Swing;
				ReadTurns(Modifier, TEXT("OscillationRate"), Step.Rate);
				ReadTurns(Modifier, TEXT("OscillationAmplitude"), Step.Amplitude);
				ReadTurns(Modifier, TEXT("OscillationPhase"), Step.Phase);
			}
		}
		else if (Modifier->IsA(TEXT("TexOscillator")))
		{
			Step.Type = EType::Oscillate;
			static const TCHAR* const Names[2][4] = { { TEXT("UOscillationType"), TEXT("UOscillationRate"), TEXT("UOscillationAmplitude"), TEXT("UOscillationPhase") },
				{ TEXT("VOscillationType"), TEXT("VOscillationRate"), TEXT("VOscillationAmplitude"), TEXT("VOscillationPhase") } };
			for (int32 Axis = 0; Axis < 2; ++Axis)
			{
				Step.Mode[Axis] = USValues::Read<uint8>(Modifier, Names[Axis][0]);
				Step.Rate[Axis] = USValues::Read<float>(Modifier, Names[Axis][1], 1.f);
				Step.Amplitude[Axis] = USValues::Read<float>(Modifier, Names[Axis][2], 0.1f);
				Step.Phase[Axis] = USValues::Read<float>(Modifier, Names[Axis][3]);
			}
		}
		return Step;
	}

	/** STY_Masked, OB_Masked: at least half. */
	constexpr int32 HalfAlpha = 127;

	void ReadFlags(const FJsonObject& Texture, bool& bOutAlpha, bool& bOutMasked)
	{
		bOutAlpha = bOutMasked = false;
		Texture.TryGetBoolField(TEXT("bAlphaTexture"), bOutAlpha);
		Texture.TryGetBoolField(TEXT("bMasked"), bOutMasked);
	}
}

bool FArenaScriptCanvas::HowToDraw(const FMatInfo& M, uint8 Style, ArenaCanvasBlend::EBlend& OutBlend, int32& OutAlphaRef)
{
	using ArenaCanvasBlend::EBlend;
	OutBlend = M.Blend.Get(EBlend::Alpha);
	OutAlphaRef = M.AlphaRef;
	if (M.bInvisible || (!M.Blend.IsSet() && Style == STY_None))
	{
		return false;
	}
	if (!M.Blend.IsSet())
	{
		const bool bCut = Style == STY_Masked || (Style == STY_Normal && M.bMasked && !M.bAlphaTexture);
		OutAlphaRef = bCut ? HalfAlpha : M.AlphaRef;
		OutBlend = bCut || (Style == STY_Normal && !M.bAlphaTexture) ? EBlend::Opaque : Style == STY_Translucent ? EBlend::Screen : Style == STY_Modulated ? EBlend::Modulate
			: Style == STY_Additive ? EBlend::Brighten : Style == STY_Subtractive ? EBlend::Darken : EBlend::Alpha;
	}
	return true;
}

FArenaScriptCanvas* FArenaScriptCanvas::Drawing = nullptr;

void FArenaScriptCanvas::Begin(FUSObject* O, UCanvas* InCanvas, APlayerController* InPC, bool bNarrow)
{
	Object = O;
	Canvas = InCanvas;
	PC = InPC;
	const float W = float(Canvas->SizeX), H = float(Canvas->SizeY);
	RegionX = RegionW = Left = 0.f;
	Covering = 0;
	if (bNarrow)
	{
		ArenaHudUT::HudRegion(W, H, RegionX, RegionW);
		Left = RegionX;
		RegionW = RegionW < W ? RegionW : 0.f;
	}
	USActors::CallEvent(O, TEXT("Reset"));
	SetWidth(RegionW > 0.f ? RegionW : W);
	USValues::Put(O, TEXT("SizeY"), int32(H));
	USValues::Put(O, TEXT("ClipY"), H);
	for (const TCHAR* Zero : { TEXT("OrgX"), TEXT("OrgY"), TEXT("CurX"), TEXT("CurY") })
	{
		USValues::Put(O, Zero, 0.f);
	}
	USValues::Put(O, TEXT("FontScaleX"), 1.f);
	USValues::Put(O, TEXT("FontScaleY"), 1.f);
	FUSPlane White;
	White.X = White.Y = White.Z = White.W = 1.f;
	USValues::Put(O, TEXT("ColorModulate"), White);
	USValues::Put(O, TEXT("Style"), uint8(1)); // STY_Normal
	USValues::Put(O, TEXT("DrawColor"), FUSColor{ 255, 255, 255, 255 });
	if (!USValues::Read<FUSObject*>(O, TEXT("Font"), nullptr))
	{
		USValues::Put(O, TEXT("Font"), USValues::Read<FUSObject*>(O, TEXT("SmallFont"), nullptr));
	}
	Drawing = this;
	USCanvas::SetBackend(this);
	USCanvas::ResetDrawCount();
}

void FArenaScriptCanvas::End()
{
	USCanvas::SetBackend(nullptr);
	Drawing = nullptr;
	Canvas = nullptr;
	RegionX = RegionW = Left = 0.f;
}

void FArenaScriptCanvas::SetWidth(float Width)
{
	USValues::Put(Object, TEXT("SizeX"), int32(Width));
	USValues::Put(Object, TEXT("ClipX"), Width);
}

void FArenaScriptCanvas::CoverScreen(FUSObject* Self, const TCHAR* Function)
{
	if (FUSFunction* F = Self && Self->Data ? USVM::FindFunction(Self, Function) : nullptr)
	{
		F->Around = &FArenaScriptCanvas::Cover;
	}
}

void FArenaScriptCanvas::Cover(bool bBegins)
{
	if (FArenaScriptCanvas* C = Drawing; C && C->RegionW > 0.f)
	{
		C->Covering += bBegins ? 1 : -1;
		C->Left = C->Covering > 0 ? 0.f : C->RegionX;
		C->SetWidth(C->Covering > 0 ? float(C->Canvas->SizeX) : C->RegionW);
	}
}

void FArenaScriptCanvas::DrawTile(FUSObject* Material, float X, float Y, float XL, float YL, float U, float V, float UL, float VL, const FColor& Color, uint8 Style)
{
	const FMatInfo& M = Resolve(Material);
	ArenaCanvasBlend::EBlend Blend;
	int32 AlphaRef;
	const bool bSeen = Canvas && M.Texture.IsValid() && M.W > 0.f && M.H > 0.f && XL != 0.f && YL != 0.f && FMath::IsFinite(X + Y + XL + YL + U + V + UL + VL)
		&& HowToDraw(M, Style, Blend, AlphaRef) && (Color.A > 0 || Blend != ArenaCanvasBlend::EBlend::Alpha);
	double T[9] = { 1, 0, 0, 1, 0, 0, 0, 0, 1 };
	UTexture2D* const Tex = !bSeen ? nullptr : M.Shape ? Mix(M, T) : M.Texture.Get();
	const FTexture* const Res = Tex ? Tex->GetResource() : nullptr;
	if (!Res)
	{
		return;
	}
	X += Left;
	// mirrored tiles: UE2 flips through a negative size or a negative UL / VL
	if (XL < 0.f)
	{
		X += XL;
		XL = -XL;
		U += UL;
		UL = -UL;
	}
	if (YL < 0.f)
	{
		Y += YL;
		YL = -YL;
		V += VL;
		VL = -VL;
	}
	FColor C = Color;
	if (M.Colours.Num() > 0)
	{
		const FLinearColor By = ColourOf(M);
		C = FColor(uint8(C.R * By.R), uint8(C.G * By.G), uint8(C.B * By.B), uint8(C.A * By.A));
	}
	if (M.Modifiers.Num() > 0 && !M.Shape)
	{
		Lie(M.Modifiers, FVector2D(M.W, M.H), T);
	}
	const auto At = [&T, &M](float TexelU, float TexelV)
	{
		const double TU = TexelU / M.W, TV = TexelV / M.H;
		return FVector2D(TU * T[0] + TV * T[2] + T[4], TU * T[1] + TV * T[3] + T[5]);
	};
	const FVector2D UV00 = At(U, V), UV11 = At(U + UL, V + VL);
	if (FMath::IsNearlyZero(T[1]) && FMath::IsNearlyZero(T[2]))
	{
		FCanvasTileItem Item(FVector2D(X, Y), Res, FVector2D(XL, YL), UV00, UV11, FLinearColor(C));
		ArenaCanvasBlend::Set(Item, Blend, Tex, C, AlphaRef);
		Canvas->DrawItem(Item);
		return;
	}
	// the texture is turned, not the tile
	FCanvasUVTri Upper, Lower;
	Upper.V0_Pos = Lower.V0_Pos = FVector2D(X, Y);
	Upper.V0_UV = Lower.V0_UV = UV00;
	Upper.V1_Pos = FVector2D(X + XL, Y);
	Upper.V1_UV = At(U + UL, V);
	Upper.V2_Pos = Lower.V1_Pos = FVector2D(X + XL, Y + YL);
	Upper.V2_UV = Lower.V1_UV = UV11;
	Lower.V2_Pos = FVector2D(X, Y + YL);
	Lower.V2_UV = At(U, V + VL);
	FCanvasTriangleItem Item(TArray<FCanvasUVTri>{ Upper, Lower }, Res);
	ArenaCanvasBlend::Set(Item, Blend, Tex, C, AlphaRef);
	Canvas->DrawItem(Item);
}

void FArenaScriptCanvas::DrawLetters(const UFont& Font, const FString& Text, float X, float Y, const FVector2D& Scale, const FColor& Color, uint8 Style)
{
	TMap<UTexture2D*, TArray<FCanvasUVTri>> Letters;
	for (int32 I = 0; I < Text.Len(); ++I)
	{
		const TCHAR Letter = Font.RemapChar(Text[I]);
		if (!Font.Characters.IsValidIndex(int32(Letter)))
		{
			continue;
		}
		const FFontCharacter& L = Font.Characters[int32(Letter)];
		UTexture2D* const Page = Font.Textures.IsValidIndex(L.TextureIndex) ? Font.Textures[L.TextureIndex] : nullptr;
		if (Page && L.USize > 0 && L.VSize > 0)
		{
			const FVector2D Size(Page->GetSizeX(), Page->GetSizeY());
			const FVector2D From(X, Y + L.VerticalOffset * Scale.Y), To = From + FVector2D(L.USize, L.VSize) * Scale;
			const FVector2D U0 = FVector2D(L.StartU, L.StartV) / Size, U1 = FVector2D(L.StartU + L.USize, L.StartV + L.VSize) / Size;
			TArray<FCanvasUVTri>& Its = Letters.FindOrAdd(Page);
			for (int32 Half = 0; Half < 2; ++Half)
			{
				FCanvasUVTri& Tri = Its.AddDefaulted_GetRef();
				Tri.V0_Pos = From;
				Tri.V0_UV = U0;
				Tri.V1_Pos = Half == 0 ? FVector2D(To.X, From.Y) : To;
				Tri.V1_UV = Half == 0 ? FVector2D(U1.X, U0.Y) : U1;
				Tri.V2_Pos = Half == 0 ? To : FVector2D(From.X, To.Y);
				Tri.V2_UV = Half == 0 ? U1 : FVector2D(U0.X, U1.Y);
			}
		}
		X += (L.USize + (I + 1 < Text.Len() && !FChar::IsWhitespace(Text[I + 1]) ? Font.Kerning : 0)) * Scale.X;
	}
	for (const TPair<UTexture2D*, TArray<FCanvasUVTri>>& Its : Letters)
	{
		FMatInfo& M = Pages.FindOrAdd(Its.Key);
		if (!M.bResolved)
		{
			bool bTexture = false;
			M.bResolved = true;
			if (const TSharedPtr<FJsonObject> J = FindJson(ArenaRuntimeContent::GetSourcePath(Its.Key), TEXT("Texture"), bTexture, false); J.IsValid() && bTexture)
			{
				ReadFlags(*J, M.bAlphaTexture, M.bMasked);
			}
		}
		ArenaCanvasBlend::EBlend Blend;
		int32 AlphaRef;
		if (const FTexture* const Resource = HowToDraw(M, Style, Blend, AlphaRef) ? Its.Key->GetResource() : nullptr)
		{
			FCanvasTriangleItem Item(Its.Value, Resource);
			ArenaCanvasBlend::Set(Item, Blend, Its.Key, Color, AlphaRef);
			Canvas->DrawItem(Item);
		}
	}
}

void FArenaScriptCanvas::DrawText(FUSObject* Font, const FString& Text, float X, float Y, float ScaleX, float ScaleY, const FColor& Color, uint8 Style)
{
	UFont* F = FontFor(Font);
	if (!Canvas || !F || Text.IsEmpty() || Color.A == 0 || Style == STY_None || !FMath::IsFinite(X + Y))
	{
		return;
	}
	ScaleX = ScaleX > 0.f ? ScaleX : 1.f;
	ScaleY = ScaleY > 0.f ? ScaleY : 1.f;
	// UE2 cuts the place of a text to whole pixels
	const auto Pixel = [](float Place) { return FMath::FloorToFloat(Place + 0.001f); };
	float RunX = Pixel(X + Left);
	FColor RunColor = Color;
	FString Run;
	const auto Flush = [&]()
	{
		if (Run.IsEmpty())
		{
			return;
		}
		if (F->FontCacheType == EFontCacheType::Offline)
		{
			DrawLetters(*F, Run, Pixel(RunX), Pixel(Y), FVector2D(ScaleX, ScaleY), RunColor, Style);
		}
		else
		{
			FCanvasTextItem Item(FVector2D(Pixel(RunX), Pixel(Y)), FText::FromString(Run), F, FLinearColor(RunColor));
			Item.Scale = FVector2D(ScaleX, ScaleY);
			Item.BlendMode = SE_BLEND_Translucent;
			Canvas->DrawItem(Item);
		}
		RunX += (ArenaRuntimeContent::GetTextWidth(*F, Run) + float(F->Kerning)) * ScaleX;
		Run.Reset();
	};
	for (int32 i = 0; i < Text.Len(); ++i)
	{
		if (Text[i] == 27 && i + 3 < Text.Len())
		{
			Flush();
			// UE2 colour codes: ESC R G B (a 0 byte is sent as 1)
			RunColor = FColor(uint8(Text[i + 1]), uint8(Text[i + 2]), uint8(Text[i + 3]), Color.A);
			i += 3;
			continue;
		}
		Run.AppendChar(Text[i]);
	}
	Flush();
}

void FArenaScriptCanvas::TextSize(FUSObject* Font, const FString& Text, float ScaleX, float ScaleY, float& OutXL, float& OutYL)
{
	OutXL = OutYL = 0.f;
	if (UFont* F = FontFor(Font))
	{
		OutXL = ArenaRuntimeContent::GetTextWidth(*F, StripColourCodes(Text)) * (ScaleX > 0.f ? ScaleX : 1.f);
		OutYL = float(FontHeight(Font, F)) * (ScaleY > 0.f ? ScaleY : 1.f);
	}
}

float FArenaScriptCanvas::LetterSpacing(FUSObject* Font)
{
	const UFont* F = FontFor(Font);
	return F ? float(F->Kerning) : 0.f;
}

bool FArenaScriptCanvas::MaterialSize(FUSObject* Material, int32& OutU, int32& OutV)
{
	const FMatInfo& M = Resolve(Material);
	OutU = int32(M.W);
	OutV = int32(M.H);
	return M.W > 0.f && M.H > 0.f;
}

FUSVector FArenaScriptCanvas::WorldToScreen(const FUSVector& World)
{
	if (!PC)
	{
		return FUSVector();
	}
	const FVector Loc = USUnits::FromUE2(World);
	FVector CamLoc;
	FRotator CamRot;
	PC->GetPlayerViewPoint(CamLoc, CamRot);
	const bool bFront = FVector::DotProduct(Loc - CamLoc, CamRot.Vector()) > 0.0;
	FVector2D Screen(0.0, 0.0);
	PC->ProjectWorldLocationToScreen(Loc, Screen, true);
	return FUSVector(float(Screen.X) - Left, float(Screen.Y), bFront ? 1.f : 0.f);
}

void FArenaScriptCanvas::GetCamera(FUSVector& OutLocation, FUSRotator& OutRotation)
{
	if (PC)
	{
		FVector CamLoc;
		FRotator CamRot;
		PC->GetPlayerViewPoint(CamLoc, CamRot);
		OutLocation = USUnits::ToUE2(CamLoc);
		OutRotation = USUnits::ToUE2(CamRot);
	}
}

void FArenaScriptCanvas::DrawLine(float X1, float Y1, float X2, float Y2, const FColor& Color)
{
	if (Canvas && FMath::IsFinite(X1 + Y1 + X2 + Y2))
	{
		FCanvasLineItem Line(FVector2D(X1 + Left, Y1), FVector2D(X2 + Left, Y2));
		Line.SetColor(FLinearColor(Color));
		Line.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(Line);
	}
}

void FArenaScriptCanvas::DrawRect(float X, float Y, float W, float H, const FColor& Color)
{
	if (Canvas && W > 0.f && H > 0.f && Color.A > 0 && FMath::IsFinite(X + Y + W + H))
	{
		FCanvasTileItem Item(FVector2D(X + Left, Y), FVector2D(W, H), FLinearColor(Color));
		Item.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(Item);
	}
}

FArenaScriptCanvas* FArenaScriptCanvas::Serving = nullptr;

void FArenaScriptCanvas::Serve()
{
	Serving = this;
	FUSRuntime::Get().PlaceholderInit = [this](FUSObject* Obj) { InitPlaceholder(Obj); };
	FUSRuntime::Get().ContentObjectExists = &FArenaScriptCanvas::HasContent;
}

void FArenaScriptCanvas::StopServing()
{
	if (Serving == this)
	{
		Serving = nullptr;
		FUSRuntime::Get().PlaceholderInit = nullptr;
		FUSRuntime::Get().ContentObjectExists = nullptr;
	}
}

void FArenaScriptCanvas::InitPlaceholder(FUSObject* Obj)
{
	if (!Obj->IsA(TEXT("Material")))
	{
		return;
	}
	if (!Obj->Linker && !Obj->IsA(TEXT("Texture")))
	{
		bool bTexture = false;
		const TSharedPtr<FJsonObject> J = FindJson(Obj->GetPathName(), Obj->Class->GetName(), bTexture, false);
		const TSharedPtr<FJsonObject>* Values = nullptr;
		if (J.IsValid() && !bTexture && J->TryGetObjectField(TEXT("properties"), Values))
		{
			for (const auto& Value : (*Values)->Values)
			{
				const FName Name(*Value.Key);
				FUSProperty* P = Obj->FindProperty(Name);
				if (!P || !Value.Value.IsValid())
				{
					continue;
				}
				if (P->Type != EUSType::Object)
				{
					USValues::PutText(Obj, Name, TextOf(*Value.Value));
					continue;
				}
				// (the cache has a reference's path, and there the object's class)
				const FString Path = Value.Value->AsString();
				FString Class;
				bool bRefTexture = false;
				const TSharedPtr<FJsonObject> Ref = Path.IsEmpty() ? nullptr : FindJson(Path, TEXT("Texture"), bRefTexture, false);
				if (Ref.IsValid())
				{
					if (bRefTexture || !Ref->TryGetStringField(TEXT("class"), Class))
					{
						Class = TEXT("Texture");
					}
					USValues::Put<FUSObject*>(Obj, *Name.ToString(), FUSRuntime::Get().GetPlaceholder(Path, FUSRuntime::Get().FindClass(TEXT("Engine.") + Class)));
				}
			}
		}
	}
	// Converted textures can be resized. Prefer each original UE2 dimension
	// and clamp, and consult the renderer only for unavailable values.
	const auto FillMissing = [this, Obj](const TCHAR* Key, bool bWidth)
	{
		if (FUSProperty* P = Obj->FindProperty(FName(Key)); P && P->Type == EUSType::Int)
		{
			int32& Value = *reinterpret_cast<int32*>(Obj->Data + P->Offset);
			if (Value <= 0)
			{
				const FMatInfo& M = Resolve(Obj);
				Value = int32(bWidth ? M.W : M.H);
			}
		}
	};
	FillMissing(TEXT("USize"), true);
	FillMissing(TEXT("UClamp"), true);
	FillMissing(TEXT("VSize"), false);
	FillMissing(TEXT("VClamp"), false);
}

bool FArenaScriptCanvas::HasContent(const FString& Path, const FString& ClassName)
{
	const auto Has = [&Path](const TCHAR* Kind) { return !ArenaRuntimeContent::FindCacheFileByObjectPath(Kind, Path, TEXT(".json")).IsEmpty(); };
	if (ClassName == TEXT("Font") || ClassName == TEXT("Sound"))
	{
		return Has(ClassName == TEXT("Font") ? TEXT("fonts") : TEXT("sounds"));
	}
	return (ClassName == TEXT("Texture") || ClassName == TEXT("Material")) && (Has(TEXT("textures")) || (ClassName == TEXT("Material") && Has(TEXT("materials"))));
}

FString FArenaScriptCanvas::Describe() const
{
	int32 Ok = 0;
	for (const TPair<FUSObject*, FMatInfo>& KV : Materials)
	{
		Ok += KV.Value.Texture.IsValid() ? 1 : 0;
	}
	return FString::Printf(TEXT("%d of %d materials, %d of %d fonts"), Ok, Materials.Num(), Fonts.Num() - MissingFonts, Fonts.Num());
}

const FArenaScriptCanvas::FMatInfo& FArenaScriptCanvas::Resolve(FUSObject* Mat)
{
	static const FMatInfo None;
	if (!Mat)
	{
		return None;
	}
	if (const FMatInfo* Known = Materials.Find(Mat); Known && Known->bResolved
		&& (Known->Texture.IsValid() || (Known->Texture.IsExplicitlyNull() && FPlatformTime::Seconds() < Known->RetryAt)))
	{
		return *Known;
	}
	FMatInfo M;
	M.bResolved = true;
	M.RetryAt = FPlatformTime::Seconds() + 10.0;
	const FString Path = Mat->GetPathName();
	const FString ClassName = Mat->Class ? Mat->Class->GetName() : FString(TEXT("Texture"));
	bool bTexture = false;
	const TSharedPtr<FJsonObject> J = FindJson(Path, ClassName, bTexture, true);
	FString TexPath = Path;
	if (!J.IsValid())
	{
		UE_LOG(LogUE2Net, Log, TEXT("ArenaScriptCanvas: material %s (%s) is not in the content cache"), *Path, *ClassName);
		TexPath.Reset();
	}
	else if (bTexture)
	{
		M.W = float(J->GetNumberField(TEXT("width")));
		M.H = float(J->GetNumberField(TEXT("height")));
		ReadFlags(*J, M.bAlphaTexture, M.bMasked);
	}
	else if (!J->TryGetStringField(TEXT("base_texture"), TexPath) || TexPath.IsEmpty())
	{
		UE_LOG(LogUE2Net, Log, TEXT("ArenaScriptCanvas: material %s (%s) has no texture"), *Path, *ClassName);
	}
	else
	{
		const TArray<TSharedPtr<FJsonValue>>* Size = nullptr;
		if (J->TryGetArrayField(TEXT("base_texture_size"), Size) && Size->Num() == 2)
		{
			M.W = float((*Size)[0]->AsNumber());
			M.H = float((*Size)[1]->AsNumber());
		}
		// from the material down to its texture
		using ArenaCanvasBlend::EBlend;
		FUSRuntime& RT = FUSRuntime::Get();
		for (FUSObject* Part = RT.MaterializePlaceholder(Mat) ? Mat : nullptr, *Below = nullptr; Part && M.Modifiers.Num() + M.Colours.Num() < 16; Part = Below)
		{
			if (Part->IsA(TEXT("Combiner")))
			{
				// (one of a texture and a colour: the colour, which may fade, is multiplied into what is drawn)
				FUSObject* const One = PartOf(Part, TEXT("Material1"));
				FUSObject* const Two = PartOf(Part, TEXT("Material2"));
				Below = IsColour(One) ? Two : One;
				FUSObject* const Colour = IsColour(One) ? One : IsColour(Two) ? Two : nullptr;
				if (Colour && USValues::Read<uint8>(Part, TEXT("CombineOperation")) == 2)
				{
					M.Colours.Add(Colour);
				}
				continue;
			}
			if (Part->IsA(TEXT("Shader")))
			{
				if (!M.Blend.IsSet())
				{
					// OB_Normal, Masked, Modulate, Translucent, Invisible, Brighten, Darken
					static constexpr EBlend Blends[] = { EBlend::Opaque, EBlend::Opaque, EBlend::Modulate, EBlend::Add, EBlend::Opaque, EBlend::Screen, EBlend::Darken };
					const uint8 Output = USValues::Read<uint8>(Part, TEXT("OutputBlending"));
					M.Blend = Output == 0 && PartOf(Part, TEXT("Opacity")) ? EBlend::Alpha : Output < UE_ARRAY_COUNT(Blends) ? Blends[Output] : EBlend::Opaque;
					M.AlphaRef = Output == 1 ? HalfAlpha : -1;
					M.bInvisible = Output == 4;
				}
				if (!M.Shape)
				{
					M.Shape = ShapeOf(Part, TexPath);
				}
				Below = PartOf(Part, TEXT("Diffuse"));
				continue;
			}
			if (Part->IsA(TEXT("FinalBlend")) && !M.Blend.IsSet())
			{
				// FB_Overwrite, Modulate, AlphaBlend, AlphaModulate_MightNotFogCorrectly, Translucent, Darken, Brighten, Invisible
				static constexpr EBlend Blends[] = { EBlend::Opaque, EBlend::Modulate, EBlend::Alpha, EBlend::Premultiplied, EBlend::Screen, EBlend::Darken, EBlend::Brighten, EBlend::Opaque };
				const uint8 Frame = USValues::Read<uint8>(Part, TEXT("FrameBufferBlending"));
				M.Blend = Frame < UE_ARRAY_COUNT(Blends) ? Blends[Frame] : EBlend::Opaque;
				M.AlphaRef = USValues::Read<uint32>(Part, TEXT("AlphaTest"), 0u) ? USValues::Read<uint8>(Part, TEXT("AlphaRef")) : -1;
				M.bInvisible = Frame == 7;
			}
			else if (Part->IsA(TEXT("ColorModifier")))
			{
				M.Colours.Add(Part);
				if (!M.Blend.IsSet())
				{
					M.Blend = USValues::Read<uint32>(Part, TEXT("AlphaBlend"), 1u) ? EBlend::Alpha : EBlend::Opaque;
				}
			}
			else if (Part->IsA(TEXT("TexModifier")))
			{
				M.Modifiers.Add(Part);
			}
			Below = Part->IsA(TEXT("Modifier")) ? PartOf(Part, TEXT("Material")) : nullptr;
		}
	}
	if (!TexPath.IsEmpty() && J.IsValid())
	{
		if (!bTexture)
		{
			bool bIs = false;
			if (const TSharedPtr<FJsonObject> Its = FindJson(TexPath, TEXT("Texture"), bIs, false); Its.IsValid() && bIs)
			{
				ReadFlags(*Its, M.bAlphaTexture, M.bMasked);
			}
		}
		M.Texture = ArenaRuntimeContent::LoadTextureByObjectPath(TexPath);
		if (M.Texture.IsValid() && M.W > 0.f)
		{
			UE_LOG(LogUE2Net, Log, TEXT("ArenaScriptCanvas: material %s (%s): %s %.0f x %.0f%s, %d modifiers, %d colours"), *Path, *ClassName, *TexPath, M.W, M.H,
				M.Blend.IsSet() ? *FString::Printf(TEXT(", blending %d"), int32(M.Blend.GetValue())) : TEXT(""), M.Modifiers.Num(), M.Colours.Num());
		}
		else
		{
			++MissingTextures;
			UE_LOG(LogUE2Net, Log, TEXT("ArenaScriptCanvas: texture %s of %s could not be loaded"), *TexPath, *Path);
		}
	}
	return Materials.Emplace(Mat, MoveTemp(M)); // (only now: looking into its parts may have resolved others)
}

void FArenaScriptCanvas::FShape::FTexels::At(double U, double V, float (&Out)[4]) const
{
	const double X = U * W - 0.5, Y = V * H - 0.5;
	const int32 Column = FMath::FloorToInt32(X), Row = FMath::FloorToInt32(Y);
	const float AcrossX = float(X - Column), AcrossY = float(Y - Row);
	const auto Within = [](int32 At, int32 Num, bool bClamp) { return bClamp ? FMath::Clamp(At, 0, Num - 1) : ((At % Num) + Num) % Num; };
	const int64 Xs[2] = { Within(Column, W, bClampU), Within(Column + 1, W, bClampU) }, Ys[2] = { Within(Row, H, bClampV), Within(Row + 1, H, bClampV) };
	for (int32 Channel = 0; Channel < 4; ++Channel)
	{
		const auto Byte = [&](int32 I, int32 J) { return float(Bytes[(Ys[J] * W + Xs[I]) * 4 + Channel]); };
		Out[Channel] = FMath::Lerp(FMath::Lerp(Byte(0, 0), Byte(1, 0), AcrossX), FMath::Lerp(Byte(0, 1), Byte(1, 1), AcrossX), AcrossY);
	}
}

TSharedPtr<FArenaScriptCanvas::FShape> FArenaScriptCanvas::ShapeOf(FUSObject* Shader, const FString& ColoursPath)
{
	const auto ReadTexels = [](const FString& Path, FShape::FTexels& Out, FVector2D& Size)
	{
		bool bTexture = false;
		const TSharedPtr<FJsonObject> J = FindJson(Path, TEXT("Texture"), bTexture, true);
		if (!J.IsValid() || !bTexture || !ArenaRuntimePrivate::ReadPixels(Path, Out.W, Out.H, Out.Bytes) || Out.Bytes.Num() < int64(Out.W) * Out.H * 4)
		{
			return false;
		}
		Size = FVector2D(J->GetNumberField(TEXT("width")), J->GetNumberField(TEXT("height")));
		const TSharedPtr<FJsonObject>* Hints = nullptr;
		double Clamps[2] = { 0, 0 };
		if (J->TryGetObjectField(TEXT("material_hints"), Hints))
		{
			(*Hints)->TryGetNumberField(TEXT("u_clamp_mode"), Clamps[0]);
			(*Hints)->TryGetNumberField(TEXT("v_clamp_mode"), Clamps[1]);
		}
		Out.bClampU = Clamps[0] == 1.0;
		Out.bClampV = Clamps[1] == 1.0;
		return Size.X > 0.0 && Size.Y > 0.0;
	};
	FUSObject* const Colours = PartOf(Shader, TEXT("Diffuse"));
	FUSObject* Part = PartOf(Shader, TEXT("Opacity"));
	if (!Part || !Colours || Part == Colours)
	{
		return nullptr;
	}
	const TSharedPtr<FShape> Shape = MakeShared<FShape>();
	while (Part && !Part->IsA(TEXT("Texture")))
	{
		if (Part->IsA(TEXT("TexModifier")))
		{
			Shape->Modifiers.Add(Part);
		}
		Part = Part->IsA(TEXT("Modifier")) && Shape->Modifiers.Num() < 16 ? PartOf(Part, TEXT("Material")) : nullptr;
	}
	FVector2D ColoursSize;
	const bool bSame = Part && Shape->Modifiers.Num() == 0 && Colours->IsA(TEXT("Texture")) && Part->GetPathName().Equals(ColoursPath, ESearchCase::IgnoreCase);
	return Part && !bSame && ReadTexels(Part->GetPathName(), Shape->Shape, Shape->Size) && ReadTexels(ColoursPath, Shape->Colours, ColoursSize) ? Shape : nullptr;
}

void FArenaScriptCanvas::Lie(const TArray<FUSObject*>& Modifiers, const FVector2D& Size, double (&Out)[9]) const
{
	TArray<FArenaMaterialAnim::FStep> Steps;
	for (FUSObject* const Modifier : Modifiers)
	{
		Steps.Add(StepOf(Modifier, Size, Time));
	}
	ArenaMaterialAnim::Compose(Steps, Time, Out);
}

UTexture2D* FArenaScriptCanvas::Mix(const FMatInfo& M, double (&OutLie)[9]) const
{
	FShape& S = *M.Shape;
	double Now[2][9];
	Lie(M.Modifiers, FVector2D(M.W, M.H), Now[0]);
	Lie(S.Modifiers, S.Size, Now[1]);
	// (where the colours only go along, they stay as they are and the shape goes the other way: it is soft, they have fine lines)
	const double* const Way = Now[0];
	const bool bAlong = Way[0] == 1.0 && Way[1] == 0.0 && Way[2] == 0.0 && Way[3] == 1.0 && Way[6] == 0.0 && Way[7] == 0.0 && Way[8] == 1.0
		&& S.Colours.W >= S.Shape.W && S.Colours.H >= S.Shape.H;
	if (bAlong)
	{
		FMemory::Memcpy(OutLie, Way, sizeof(OutLie));
	}
	if (S.Mixed && FMemory::Memcmp(Now, S.Lie, sizeof(S.Lie)) == 0)
	{
		return S.Mixed.Get();
	}
	FMemory::Memcpy(S.Lie, Now, sizeof(S.Lie));
	const int32 W = FMath::Max(S.Colours.W, S.Shape.W), H = FMath::Max(S.Colours.H, S.Shape.H);
	const TSharedRef<TArray64<uint8>> Pixels = MakeShared<TArray64<uint8>>();
	Pixels->SetNumUninitialized(int64(W) * H * 4);
	uint8* Out = Pixels->GetData();
	for (int32 Y = 0; Y < H; ++Y)
	{
		for (int32 X = 0; X < W; ++X, Out += 4)
		{
			const double U = (X + 0.5) / W, V = (Y + 0.5) / H;
			const double InTile[2] = { bAlong ? FMath::Frac(U - Way[4]) : U, bAlong ? FMath::Frac(V - Way[5]) : V };
			float Of[2][4];
			for (int32 I = 0; I < 2; ++I)
			{
				const double* const T = Now[I];
				(I == 0 ? S.Colours : S.Shape).At(bAlong && I == 0 ? U : InTile[0] * T[0] + InTile[1] * T[2] + T[4],
					bAlong && I == 0 ? V : InTile[0] * T[1] + InTile[1] * T[3] + T[5], Of[I]);
			}
			for (int32 Channel = 0; Channel < 4; ++Channel)
			{
				Out[Channel] = uint8(Of[Channel == 3][Channel] + 0.5f);
			}
		}
	}
	if (!S.Mixed)
	{
		UTexture2D* const Texture = UTexture2D::CreateTransient(W, H, PF_B8G8R8A8);
		if (!Texture)
		{
			return nullptr;
		}
		Texture->SRGB = false; // (ArenaCanvasBlend counts in bytes)
		Texture->AddressX = S.Shape.bClampU && S.Colours.bClampU ? TA_Clamp : TA_Wrap;
		Texture->AddressY = S.Shape.bClampV && S.Colours.bClampV ? TA_Clamp : TA_Wrap;
		Texture->NeverStream = true;
		FTexture2DMipMap& Mip = Texture->GetPlatformData()->Mips[0];
		FMemory::Memcpy(Mip.BulkData.Lock(LOCK_READ_WRITE), Pixels->GetData(), Pixels->Num());
		Mip.BulkData.Unlock();
		Texture->UpdateResource();
		S.Mixed.Reset(Texture);
		return Texture;
	}
	S.Mixed->UpdateTextureRegions(0, 1, new FUpdateTextureRegion2D(0, 0, 0, 0, W, H), W * 4, 4, Pixels->GetData(), [Pixels](uint8*, const FUpdateTextureRegion2D* Regions)
	{
		delete Regions;
	});
	return S.Mixed.Get();
}

FLinearColor FArenaScriptCanvas::ColourOf(const FMatInfo& M) const
{
	FLinearColor Out = FLinearColor::White;
	for (const FUSObject* Part : M.Colours)
	{
		const auto Colour = [Part](const TCHAR* Name)
		{
			const FUSColor C = USValues::Read<FUSColor>(Part, Name);
			return FLinearColor(C.R / 255.f, C.G / 255.f, C.B / 255.f, C.A / 255.f);
		};
		if (Part->IsA(TEXT("FadeColor")))
		{
			// (its alpha isn't used: AO_Use_Alpha_From_Material1)
			FArenaMaterialAnim::FFade Fade;
			Fade.Period = USValues::Read<float>(Part, TEXT("FadePeriod"));
			Fade.Phase = USValues::Read<float>(Part, TEXT("FadePhase"));
			Fade.bSine = USValues::Read<uint8>(Part, TEXT("ColorFadeType")) == 1;
			const FLinearColor Now = FMath::Lerp(Colour(TEXT("Color1")), Colour(TEXT("Color2")), Fade.GetAlpha(Time));
			Out *= FLinearColor(Now.R, Now.G, Now.B, 1.f);
		}
		else
		{
			const FLinearColor Now = Colour(TEXT("Color"));
			Out *= Part->IsA(TEXT("ColorModifier")) ? Now : FLinearColor(Now.R, Now.G, Now.B, 1.f);
		}
	}
	return Out;
}

UFont* FArenaScriptCanvas::FontFor(FUSObject* Font)
{
	if (!Font)
	{
		// UE2 logs "DrawText: No font" and draws nothing; the HUD always sets one
		return ArenaHudFonts::Get(7);
	}
	if (const TPair<TWeakObjectPtr<UFont>, int32>* Hit = Fonts.Find(Font))
	{
		if (UFont* Cached = Hit->Key.Get())
		{
			return Cached;
		}
		Fonts.Remove(Font);
	}
	const FString Path = Font->GetPathName();
	UFont* F = ArenaRuntimeContent::LoadFontByObjectPath(Path);
	if (!F && UE2NetModContent::EnsureConverted(Path, TEXT("Font")))
	{
		F = ArenaRuntimeContent::LoadFontByObjectPath(Path);
	}
	int32 Height = ArenaRuntimeContent::GetFontCellHeight(Path);
	if (!F)
	{
		++MissingFonts;
		UE_LOG(LogUE2Net, Log, TEXT("ArenaScriptCanvas: font %s is not in the content cache (a HUD font is used)"), *Path);
		F = ArenaHudFonts::Get(6);
		Height = ArenaHudFonts::NominalHeight(6);
	}
	Fonts.Add(Font, TPair<TWeakObjectPtr<UFont>, int32>(F, Height));
	return F;
}

int32 FArenaScriptCanvas::FontHeight(FUSObject* Font, UFont* F)
{
	const TPair<TWeakObjectPtr<UFont>, int32>* Hit = Font ? Fonts.Find(Font) : nullptr;
	if (Hit && Hit->Value > 0)
	{
		return Hit->Value;
	}
	return F ? FMath::RoundToInt(F->GetMaxCharHeight()) : 0;
}

#endif // OPENUT2K4_USCRIPT_ENABLED
