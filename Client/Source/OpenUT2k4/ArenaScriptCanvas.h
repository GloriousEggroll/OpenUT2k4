#pragma once

#include "CoreMinimal.h"
#include "ArenaCanvasBlend.h"
#include "UObject/ObjectKey.h"
#include "UScript/UScriptCore.h"

#if OPENUT2K4_USCRIPT_ENABLED

#include "UScript/UScriptCanvas.h"

class APlayerController;
class FCanvasTileItem;
class FCanvasTriangleItem;
class FJsonObject;
class UCanvas;
class UFont;
class UTexture2D;

/**
 * UT2004's Canvas on UE5's: what its HUD, scoreboard and menu scripts draw, on servers (Net/UE2NetScriptHUD) and in own games
 * (ArenaScriptHUD), with UT2004's fonts and textures from the content cache.
 */
class FArenaScriptCanvas final : public IUSCanvasBackend
{
public:
	virtual ~FArenaScriptCanvas() override { StopServing(); }
	/**
	 * Script starts to draw: its own Canvas (O) as UE2's viewport hands it over. bNarrow: it draws a HUD, which keeps to the
	 * part of the screen that the player gives it (Settings, "HUD Width").
	 */
	void Begin(FUSObject* O, UCanvas* InCanvas, APlayerController* InPC, bool bNarrow = false);
	void End();
	/** What this function draws covers the whole screen all the same: scopes, the panes before a gunner. */
	static void CoverScreen(FUSObject* Self, const TCHAR* Function);

	/** Set only while script draws. */
	UCanvas* Canvas = nullptr;
	APlayerController* PC = nullptr;
	/** The seconds of the scripts' world, by which textures turn, move and fade. */
	float Time = 0.f;
	int32 MissingTextures = 0;

	virtual void DrawTile(FUSObject* Material, float X, float Y, float XL, float YL, float U, float V, float UL, float VL, const FColor& Color, uint8 Style) override;
	virtual void DrawText(FUSObject* Font, const FString& Text, float X, float Y, float ScaleX, float ScaleY, const FColor& Color, uint8 Style) override;
	virtual void TextSize(FUSObject* Font, const FString& Text, float ScaleX, float ScaleY, float& OutXL, float& OutYL) override;
	virtual float LetterSpacing(FUSObject* Font) override;
	virtual bool MaterialSize(FUSObject* Material, int32& OutU, int32& OutV) override;
	virtual FUSVector WorldToScreen(const FUSVector& World) override;
	virtual void GetCamera(FUSVector& OutLocation, FUSRotator& OutRotation) override;
	virtual void DrawLine(float X1, float Y1, float X2, float Y2, const FColor& Color) override;
	virtual void DrawRect(float X, float Y, float W, float H, const FColor& Color) override;

	/** From now on this one tells the scripts what the player's content has (FUSRuntime::PlaceholderInit, ContentObjectExists), until it stops or another one does. */
	void Serve();
	void StopServing();
	FString Describe() const;

private:
	/** What the content cache knows of a texture or material that script looks into: its size, and all its values if its package isn't open. */
	void InitPlaceholder(FUSObject* Obj);
	/** Whether the player's content has a texture, material, sound or font. */
	static bool HasContent(const FString& Path, const FString& ClassName);
	static FArenaScriptCanvas* Serving;

	/** A Shader's Opacity, where another picture than that of its colours says it: these may run while the shape stands still (the scales in the view of the Redeemer's missile). */
	struct FShape
	{
		/** The four bytes per texel of a texture. */
		struct FTexels
		{
			TArray64<uint8> Bytes;
			int32 W = 0, H = 0;
			bool bClampU = false, bClampV = false;
			void At(double U, double V, float (&Out)[4]) const;
		};
		FTexels Colours, Shape;
		/** What moves the shape, and its UE2 size. */
		TArray<FUSObject*> Modifiers;
		FVector2D Size = FVector2D::UnitVector;
		/** Both together, as they were when the two lay like this. */
		TStrongObjectPtr<UTexture2D> Mixed;
		double Lie[18] = {};
	};

	/** A material as the canvas draws it: its texture, how that is blended, and what lies between the two. */
	struct FMatInfo
	{
		/** Weak: the content cache owns it (a freed texture is resolved again rather than drawn from freed memory) */
		TWeakObjectPtr<UTexture2D> Texture;
		/** UE2 size (texels of TextureCoords / U V) */
		float W = 0.f, H = 0.f;
		/** How a FinalBlend, a Shader or a ColorModifier in it is blended. None: as the canvas' Style and the flags of the texture say. */
		TOptional<ArenaCanvasBlend::EBlend> Blend;
		/** Only where there is more alpha than this (0 to 255; -1: everywhere). */
		int32 AlphaRef = -1;
		/** FB_Invisible, OB_Invisible. */
		bool bInvisible = false;
		bool bAlphaTexture = false, bMasked = false;
		/** What moves, turns or scales the texture, outermost first. They are read each time: script turns some of them (the arrow on Onslaught's radar). */
		TArray<FUSObject*> Modifiers;
		/** Colours that it is multiplied with: a ColorModifier, or the other half of a Combiner. */
		TArray<FUSObject*> Colours;
		TSharedPtr<FShape> Shape;
		bool bResolved = false;
		double RetryAt = 0.0;
	};

	/** The script's Canvas; where the HUD's part of the screen begins and how wide it is (0: all of it), and where X = 0 is now. */
	FUSObject* Object = nullptr;
	float RegionX = 0.f, RegionW = 0.f, Left = 0.f;
	int32 Covering = 0;
	static FArenaScriptCanvas* Drawing;
	static void Cover(bool bBegins);
	void SetWidth(float Width);

	TMap<FUSObject*, FMatInfo> Materials;
	/** Weak: the fonts belong to the content cache (a freed one is looked up again). */
	TMap<FUSObject*, TPair<TWeakObjectPtr<UFont>, int32>> Fonts;
	int32 MissingFonts = 0;

	const FMatInfo& Resolve(FUSObject* Mat);
	/** False: nothing is to be drawn. */
	static bool HowToDraw(const FMatInfo& M, uint8 Style, ArenaCanvasBlend::EBlend& OutBlend, int32& OutAlphaRef);
	/** Text of a bitmap font. */
	void DrawLetters(const UFont& Font, const FString& Text, float X, float Y, const FVector2D& Scale, const FColor& Color, uint8 Style);
	/** The flags of the pages of a font. */
	TMap<TObjectKey<UTexture2D>, FMatInfo> Pages;
	/** The Opacity of a Shader. Null: the texture's own alpha. */
	TSharedPtr<FShape> ShapeOf(FUSObject* Shader, const FString& ColoursPath);
	/** Both together. OutLie: how that lies in the tile. */
	UTexture2D* Mix(const FMatInfo& M, double (&OutLie)[9]) const;
	/** How a texture lies in the material that these move. */
	void Lie(const TArray<FUSObject*>& Modifiers, const FVector2D& Size, double (&Out)[9]) const;
	FLinearColor ColourOf(const FMatInfo& M) const;
	UFont* FontFor(FUSObject* Font);
	int32 FontHeight(FUSObject* Font, UFont* F);
};

#endif // OPENUT2K4_USCRIPT_ENABLED
