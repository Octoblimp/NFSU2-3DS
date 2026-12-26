#pragma once
#include <3ds.h>

// Parser for a decompressed `.fng` (FEPackage) frontend screen, such as
// UI_Main.fng out of FRONTEND/FrontB.lzc. It extracts what drawing the screen
// needs, not the scripts or messages. The on-disk format is written up in
// docs/formats/frontend-menu-re.md; tools/fng_parse.py is the Python twin.
//
// Hierarchy: a widget's position is relative to its parent's, so callers sum
// posX/posY up the parentIndex chain before mapping to the screen. The engine
// multiplies whole matrices down the tree instead (FEngine::RenderGroup, Speed.elf
// 0x80147728); this parser leaves rotation about a parent out.
//
// Position, size, color and rotation come from the SA tag, which the engine copies
// verbatim into the object's track data. Offsets there (GetDataOffset, 0x80138b70):
//   +0x00 color (4 x u32: B,G,R,A)   +0x10 pivot   +0x1c position (Vector3)
//   +0x28 rotation (quaternion)      +0x38 size (Vector3)
//
// Space: a 640x480 canvas centered on the origin, +Y DOWN. Position's third
// component is z-order, not a screen axis: sort by posDepth, largest (furthest
// back) first, rather than relying on file order.

typedef enum {
	FNG_TYPE_IMAGE = 1,
	FNG_TYPE_STRING = 2,
	FNG_TYPE_LISTBOX = 4,
	FNG_TYPE_GROUP = 5,
	FNG_TYPE_CODELISTBOX = 6,
} FngWidgetType;

typedef struct {
	int type; // FngWidgetType, or 0/unset if this ObjD had no Ot tag
	bool hasPos;
	// posX/posY are canvas coordinates relative to the parent; posDepth is
	// z-order (see above).
	float posX, posY, posDepth;
	// The object's color, 0-255 per channel. The file stores B,G,R,A, as the
	// engine's FEColor does (Speed.elf 0x801424d4); reading it as R,G,B,A swaps red
	// and blue on every tinted widget.
	bool hasColor;
	u8 colorR, colorG, colorB, colorA;
	// Rotation. This is how one piece of corner or arrow art serves several slots:
	// a half turn about Z points an arrow the other way, and half turns about X or
	// Y, just as common in the shipped files, are vertical and horizontal mirrors.
	//
	// The FE is drawn face-on, so rotM, the screen-plane 2x2 of the rotation
	// matrix, is all a 2D draw needs (row-major: x' = m00*x + m01*y, y' = m10*x +
	// m11*y). rotAngle is the Z part alone, for callers that only see Z turns.
	bool hasRot;
	float rotAngle; // radians, 2*atan2(z, w)
	float rotM[4];  // m00, m01, m10, m11

	bool hasSize;
	float sizeW, sizeH; // pixels for images; a scale (0.6, 1.0...) for strings
	bool hasResourceRef;
	u32 resourceHash; // texture hash, the key into the texture packs
	bool hasStringHash;
	u32 stringHash; // SH tag: the language-file string to show (langbin.h)
	bool hasGuid;
	u32 guid; // the widget's own id, which a child's parentGuid matches
	// The object's name hash (OP +4, FEObject+0x10), the handle screen code finds a
	// widget by at runtime, usually to set its text. For titles this matters more
	// than SH: UI_StartCareer's authored string is "Options", left over from the
	// screen it was cloned from, and the builder replaces it (SPEED2.EXE 0x4AF110).
	bool hasObjHash;
	u32 objHash;
	bool hasFlags;
	// Object state flags (OP +8, FEObject+0x14). The port skips drawing a widget
	// with 0x80000000. On the screens it shows, the only drawable one that has it is
	// the PS2 "Checking for memory card" string.
	//
	// PORT: retail is narrower. FEngine::RenderGroup (Speed.elf 0x80147728) skips
	// such an object only while the engine's execution flag is clear, which it never
	// is in play. The engine's real invisible bit is 0x1 (FEngSetInvisible,
	// 0x80150168), which no shipped .fng authors. A flagged Group's children still
	// draw.
	u32 flags;
	bool hasParentGuid;
	u32 parentGuid; // PA tag
	int parentIndex; // resolved by fng_parse() into an index into FngScreen.widgets, or -1
	// St tag: text stored in the widget itself, reduced to ASCII. Used where a
	// language file can't supply it, such as LS_LangSelect.fng's "French" option,
	// shown before a language has been chosen.
	bool hasLiteralText;
	char literalText[64];
	// Strings only: the `.ffn` font the widget's resource index names. A font is
	// deliberately NOT reported as a resourceHash, since code that tells images
	// apart by texture would then see all the strings of a screen as one image.
	bool hasFontRef;
	u16 fontPointSize; // parsed from the .ffn record name, 0 if unparseable
	// ffn_name_hash() of the font's name, the key to its real metrics (ffn.h).
	u32 fontNameHash;
	// Sj tag: text justification, two independent pairs of bits.
	//   0x1 centers horizontally, 0x2 right-aligns, neither: x is the left edge
	//   0x4 centers vertically, 0x8 bottom-aligns, neither: y is the TOP of the line
	// (retail CalculateXOffset 0x8014cee4, CalculateYOffset 0x8014cf1c)
	bool hasJustify;
	u32 justify;
	// Sw tag: word-wrap width in the font's own unscaled units, 0 for no wrap. A
	// line ends once its glyph advances add up to this, going back to the last
	// space (retail FEngFont::GetLineWidth 0x8014ca0c, RenderString 0x8014c1f0).
	bool hasMaxWidth;
	u32 maxWidth;
	// Sl tag: extra space between lines in font units, on top of the font's line
	// height.
	bool hasLeading;
	s32 leading;
	// Which members this object's scripts animate, FNG_TRACK_* bits. The port runs
	// no scripts, so a set bit means the SA value is only where an animation
	// starts, not necessarily what the object shows.
	u32 scriptTrackMask;
	// The INIT script's color animation, if it loops (play it with
	// fng_loop_color()). 0 keys when there is none. Values are B,G,R,A.
	u8  loopColorKeys;     // its keys, at FngScreen.colorKeys[loopColorFirst]
	u8  loopColorFirst;
	u8  loopColorAction;   // the track's interp action & 0x7f: 0 clamp, 1 wrap, 2 ping-pong
	u8  loopColorBase[4];  // the Kd base row: the values the keys are deltas from
	u16 loopColorMs;       // the script's length (Sh), which its time wraps at
	u16 loopColorTrackMs;  // the track's length (FI), which a wrapping track spans
	// The object is invisible as soon as its package is up: its INIT script chains
	// to HIDE, which sets alpha 0 (retail ReadScriptTags, Speed.elf 0x8013c680).
	// Only a later script brings it back, from a message response (hasMsgResp) or
	// from the screen's own code.
	bool initHides;
	// The FOb carries a MsgR chunk: message responses, any of which can run
	// one of the object's scripts (a dialog's FADEIN, say).
	bool hasMsgResp;
} FngWidget;

// One key of a looping INIT Color track: its time in ms, and its B,G,R,A as
// deltas from the track's base row.
typedef struct {
	s32 t;
	s16 d[4];
} FngColorKey;

#define FNG_MAX_COLOR_KEYS 128

// Script track bits: 1 << the member's offset in the SA data, in dwords.
#define FNG_TRACK_COLOR (1u << 0x0)
#define FNG_TRACK_PIVOT (1u << 0x4)
#define FNG_TRACK_POS   (1u << 0x7)
#define FNG_TRACK_ROT   (1u << 0xa)
#define FNG_TRACK_SIZE  (1u << 0xe)

#define FNG_MAX_WIDGETS 512

typedef struct { // one parsed screen; widgets are in file order
	FngWidget widgets[FNG_MAX_WIDGETS];
	int widgetCount;
	FngColorKey colorKeys[FNG_MAX_COLOR_KEYS];
	int colorKeyCount;
} FngScreen;

// Parses a fully-decompressed .fng buffer (starting with the "FEn\xE7" outer
// magic) into a flat widget list. Returns false if the magic doesn't match.
bool fng_parse(const u8* buf, size_t len, FngScreen* out);

// `w`'s looping INIT Color track at `ms` since the screen went up, into
// out[] as B,G,R,A 0..255. False when the widget has none.
bool fng_loop_color(const FngScreen* s, const FngWidget* w, u32 ms, u8 out[4]);
