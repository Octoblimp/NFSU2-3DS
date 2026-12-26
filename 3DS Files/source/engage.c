#include "engage.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "texpack.h"
#include "sms.h"

// The Engage widget's art and event queue. See engage.h.

// Texture name hashes (upper-cased bStringHash, as the packs key them).
#define EG_HASH_BACKING   0x99F665F4u // ENGAGE_BACKING,        128x128 DXT3
#define EG_HASH_ROSETTE   0xB996A84Cu // ENGAGE_DPAD_BACKING,     64x64 DXT3
#define EG_HASH_CINGULAR  0xEA570722u // ENGAGE_CINGULAR_ICON,    32x32 DXT3
#define EG_HASH_HIGHLIGHT 0xC3F846B5u // ENGAGE_DPAD_HIGHLIGHT,    16x8 DXT3
#define EG_HASH_MAIL      0x4B9B8F5Au // ENGAGE_SMS_MAIL,         64x32 DXT3
#define EG_HASH_PHONE     0x6FFF0767u // ENGAGE_PHONE_ICON,       32x32 DXT3

// The widget's own textures; also the index into kRect.
typedef enum {
	EG_BACKING, EG_ROSETTE, EG_CINGULAR, EG_HIGHLIGHT, EG_MAIL, EG_PHONE,
	EG_COUNT
} EngageTex;

// The tab's texture for each EventIndicatorType (GetEventTypeTexHash, Speed.elf
// 0x801115F0). Two pairs share their art, as in retail. All but type 19 are in
// GLOBALB.BUN's Global\GlobalTextures.tpk, 128x64.
#define EG_EVENT_TYPE_COUNT 20

static const u32 kEventTexHash[EG_EVENT_TYPE_COUNT] = {
	0x00000000u, // 0  not a type
	0xE9638D3Eu, // 1  MODE_ICON_CIRCUIT       (also the default arm's value)
	0xAAAB31E9u, // 2  MODE_ICON_DRAG
	0x00119144u, // 3  MODE_ICON_DRIFT
	0x2521E5EBu, // 4  MODE_ICON_SPRINT
	0x91703AEFu, // 5  MODE_ICON_SHORT_TRACK
	0x91703AEFu, // 6  MODE_ICON_SHORT_TRACK   -- shares 5's art, as the switch does
	0x3F6495C5u, // 7  MODE_ICON_U_RACING_LEAGUE
	0xBF5AC5A9u, // 8  MODE_ICON_SUV
	0x33B5791Au, // 9  ICON_RANDOM_ENCOUNTER
	0x33B5791Au, // 10 ICON_RANDOM_ENCOUNTER   -- shares 9's art
	0x8244F164u, // 11 SHOP_ICON_CAR_LOT
	0xB8038AC0u, // 12 SHOP_ICON_CRIB
	0xB802F10Eu, // 13 SHOP_ICON_BODY
	0xC56D3032u, // 14 SHOP_ICON_PERFORMANCE
	0xDC99AAFEu, // 15 SHOP_ICON_GRAPHIC
	0x3F40E75Fu, // 16 SHOP_ICON_INTERIORS
	0xD1D9D8A4u, // 17 ICON_SHOWCASE
	0xB0C0DCB5u, // 18 MODE_ICON_WORLD_CHALLENGE
	0xF95DD41Eu, // 19 not in GLOBALB.BUN
};

// EventIndicatorType by shop kind (_get_shop_indicator_type, Speed.elf 0x80111CA4):
//
//   kind 0 -> 12  SHOP_ICON_CRIB          the safe house
//   kind 1 -> 15  SHOP_ICON_GRAPHIC       CC_GRAPHICS
//   kind 2 -> 13  SHOP_ICON_BODY          UC_BODYSHOP, SH_BODYSHOP
//   kind 3 -> 14  SHOP_ICON_PERFORMANCE   UC_PERF_SHOP
//   kind 4 -> 11  SHOP_ICON_CAR_LOT       UC_CAR_LOT
//   kind 5 -> 16  SHOP_ICON_INTERIORS     UC_CAR_SPECIALTY, CC_CAR_SPECIALTY
#define EG_SHOP_KIND_COUNT 6
static const u8 kShopIndicatorType[EG_SHOP_KIND_COUNT] = { 12, 15, 13, 14, 11, 16 };

// The arriving envelope's art by message category; 0 is the default envelope
// (SMSGetEnvelopeImageHashAndColour, Speed.elf 0x800DC308).
#define EG_SMS_ART_COUNT 8
static const u32 kSmsArtHash[EG_SMS_ART_COUNT] = {
	0x4B9B8F5Au, // default  ENGAGE_SMS_MAIL
	0x88C9990Au, // 1 ENGAGE_SMS_RACHEL_MESSAGE
	0x8B2F36EEu, // 2 ENGAGE_SMS_OPPONENT_MESSAGE
	0x470222FDu, // 3 ENGAGE_SMS_SPECIAL_EVENT_MESSAGE
	0xA9DFE648u, // 4 ENGAGE_SMS_OUTRUN_MESSAGE
	0x5D9B6555u, // 5 ENGAGE_SMS_SHOP_MESSAGE
	0x756B5C1Bu, // 6 ENGAGE_SMS_TIPS_MESSAGE
	0x55476A96u, // 7 ENGAGE_SMS_RACE_MESSAGE
};

// The envelope's "animation" script (HUD_SingleRace.fng guid 919770), an 800 ms loop:
// shown for 220 ms, gone until 520, then shown again, with 20 ms fades.
static const float kSmsBlinkMs[6] = { 0.0f, 220.0f, 240.0f, 520.0f, 540.0f, 800.0f };
static const float kSmsBlinkAlpha[6] = { 255.0f, 255.0f, 0.0f, 0.0f, 255.0f, 255.0f };

// hud.c's HUD_SCALE: the 640x480 canvas at half size on a 400x240 screen.
#define EG_SCALE 0.5f

// One draw depth for everything, so call order in engage_draw() is the order on screen.
// It follows the .fng's posDepth: panel, rosette, envelope, arrows, centre.
#define EG_DEPTH 0.5f

// The widgets as {centre x, centre y, w, h} on the canvas (origin at its centre, y down).
static const float kRect[EG_COUNT][4] = {
	{ -230.125f, -138.625f, 128.0f, 128.0f }, // Engage_Backing,        guid 903853
	{ -253.125f, -111.625f,  64.0f,  64.0f }, // Engage_DPAD_Backing,   guid 903864
	{ -253.125f, -110.625f,  32.0f,  32.0f }, // the rosette centre,    guid 904700
	{ -228.000f, -112.000f,  16.0f,   8.0f }, // Engage_DPAD_Highlight, guid 902460
	{ -195.000f, -112.000f,  64.0f,  32.0f }, // Engage_SMS_mail,       guid 919770
	{ -253.125f, -110.625f,  32.0f,  32.0f }, // the centre again, with the phone's art
};

// The four arrows' centres, indexed by direction (0 up, 1 right, 2 down, 3 left). All use
// the one Engage_DPAD_Highlight texture, turned. PORT: only up and right are retail's;
// down and left are those mirrored through the rosette's centre.
static const float kArrowAt[4][2] = {
	{ -253.0f,   -137.0f   }, // up, guid 902463
	{ -228.0f,   -112.0f   }, // right, guid 902460
	{ -253.25f,  -86.25f   }, // down
	{ -278.25f,  -111.25f  }, // left
};
// The directions Enter Shop and the SMS are on, see engage_set_dirs().
static int s_shopDir = 0, s_smsDir = 1;

void engage_set_dirs(int shopDir, int smsDir) {
	s_shopDir = shopDir;
	s_smsDir = smsDir;
}

// The tab, guid 900478, directly above the up arrow.
static const float kRectTab[4] = { -230.125f, -169.625f, 114.0f, 57.0f };

// The SA blobs' colour tracks, read B,G,R,A the way fng.h documents.
#define EG_TINT_PANEL   C2D_Color32(255, 255, 255, 100) // guid 903853
#define EG_TINT_ROSETTE C2D_Color32(255, 255, 255, 200) // guid 903864
// Cingular's orange, for the rosette centre (904700) and the envelope (919770).
#define EG_TINT_ORANGE  C2D_Color32(207, 128,  48, 255)
// PORT: the settled SMS arrow is plain white. Retail runs it on the "static" script, whose
// red is over 255, and how FEng narrows that is not known. Unlit arrows aren't drawn.
#define EG_TINT_ARROW   C2D_Color32(255, 255, 255, 255)

// The scripts that run while an event is live, from HUD_SingleRace.fng: "pulse" on the
// centre and on the arrow, "Blink" on the tab. All are 800 ms loops that start together
// when the event does (attached at SPEED2.EXE 0x4C8BF2..0x4C8C5B).
#define EG_LOOP_MS 800.0f
// The centre, guid 904700: 32x32 at alpha 255 for 380 ms, a 20 ms drop, then
// 28x28 at alpha 150 until the loop comes round. Its colour stays orange.
static const float kPulseMs[4] = { 0.0f, 380.0f, 400.0f, 800.0f };
static const float kPulseAlpha[4] = { 255.0f, 255.0f, 150.0f, 150.0f };
static const float kPulseSize[4] = { 32.0f, 32.0f, 28.0f, 28.0f };
// The up arrow, guid 902463: orange at alpha 255, 16x8 -> 26x14 -> 16x8.
// The tab, guid 900478: white, alpha 255 -> 180 -> 255, 114x57 -> 90x45 ->
// 114x57. Both on keys at 0, 400 and 800 ms.
static const float kKeyMs[3] = { 0.0f, 400.0f, 800.0f };
static const float kArrowW[3] = { 16.0f, 26.0f, 16.0f };
static const float kArrowH[3] = { 8.0f, 14.0f, 8.0f };
static const float kBlinkAlpha[3] = { 255.0f, 180.0f, 255.0f };
static const float kBlinkW[3] = { 114.0f, 90.0f, 114.0f };
static const float kBlinkH[3] = { 57.0f, 45.0f, 57.0f };

struct Engage {
	C3D_Tex tex[EG_COUNT];
	Tex3DS_SubTexture sub[EG_COUNT];
	C2D_Image img[EG_COUNT];
	bool texValid[EG_COUNT];
	// The tab's icons, by EventIndicatorType. Types with no texture stay invalid.
	C3D_Tex evTex[EG_EVENT_TYPE_COUNT];
	Tex3DS_SubTexture evSub[EG_EVENT_TYPE_COUNT];
	C2D_Image evImg[EG_EVENT_TYPE_COUNT];
	bool evValid[EG_EVENT_TYPE_COUNT];
	// Whether an event is live, and since when; its scripts are timed from there.
	bool engaged;
	u64 startMs;
	// The prologue's phone: its slot's state, 0 with none, and when it last entered 2.
	int phoneState;
	u64 phoneMs;
	// The arriving message: its slot's state, its category, and when it last entered 2.
	int smsState;
	int smsEnvelope;
	u64 smsMs;
	C3D_Tex smsTex[EG_SMS_ART_COUNT];
	Tex3DS_SubTexture smsSub[EG_SMS_ART_COUNT];
	C2D_Image smsImg[EG_SMS_ART_COUNT];
	bool smsValid[EG_SMS_ART_COUNT];
};

void engage_set_sms_arrival(Engage* e, int slotState, int envelope) {
	if (!e)
		return;
	if (slotState == 2 && e->smsState != 2)
		e->smsMs = osGetTime();
	e->smsState = slotState;
	e->smsEnvelope = envelope;
}

void engage_set_stage0_phone(Engage* e, int slotState) {
	if (!e)
		return;
	if (slotState == 2 && e->phoneState != 2)
		e->phoneMs = osGetTime();
	e->phoneState = slotState;
}

int engage_shop_indicator_type(int shopKind) {
	if (shopKind >= 0 && shopKind < EG_SHOP_KIND_COUNT)
		return (int)kShopIndicatorType[shopKind];
	return 1; // 0x80111CA4's default arm
}

// Canvas (origin at its centre, y down) to top-screen pixels, anchored left and top.
static float egScreenX(float cx) { return (cx + 320.0f) * EG_SCALE; }
static float egScreenY(float cy) { return (cy + 240.0f) * EG_SCALE; }

void engage_key_anchor(int dir, float* x, float* y) {
	if (dir < 0 || dir > 3)
		dir = 0;
	*x = egScreenX(kArrowAt[dir][0]);
	*y = egScreenY(kArrowAt[dir][1]);
}

// Loads the tab's icons from GLOBAL/GLOBALB.BUN.
static void egLoadEventIcons(Engage* e, const char* globalBunPath,
	void (*log)(const char*))
{
	char b[700];
	TexPack pack;
	if (!texpack_load_shared(globalBunPath, &pack)) {
		if (log) {
			snprintf(b, sizeof(b), "engage: %s would not load (texpack stage %d) "
				"-- no tab icons", globalBunPath, g_texpackFail.stage);
			log(b);
		}
		return;
	}
	int got = 0;
	for (int t = 1; t < EG_EVENT_TYPE_COUNT; t++) {
		const TexPackEntry* ent = texpack_find(&pack, kEventTexHash[t]);
		// maxDim 0: they are 128x64 and the tab draws them at 114x57.
		if (ent && texpack_decode_entry(ent, 0, false, &e->evTex[t], &e->evSub[t])) {
			e->evValid[t] = true;
			e->evImg[t].tex = &e->evTex[t];
			e->evImg[t].subtex = &e->evSub[t];
			got++;
		}
	}
	texpack_release(&pack);
	if (log) {
		snprintf(b, sizeof(b), "engage: %d/%d tab icons from %s",
			got, EG_EVENT_TYPE_COUNT - 1, globalBunPath);
		log(b);
	}
}

Engage* engage_open(const char* freeRoamBunPath, const char* globalBunPath,
	void (*log)(const char*))
{
	Engage* e = (Engage*)calloc(1, sizeof(Engage));
	if (!e)
		return NULL;

	if (globalBunPath)
		egLoadEventIcons(e, globalBunPath, log);
	if (!freeRoamBunPath)
		return e;

	static const u32 kHash[EG_COUNT] = {
		EG_HASH_BACKING, EG_HASH_ROSETTE, EG_HASH_CINGULAR,
		EG_HASH_HIGHLIGHT, EG_HASH_MAIL, EG_HASH_PHONE,
	};

	char b[700];
	TexPack pack;
	if (!texpack_load_shared(freeRoamBunPath, &pack)) {
		if (log) {
			snprintf(b, sizeof(b), "engage: %s would not load (texpack stage %d)",
				freeRoamBunPath, g_texpackFail.stage);
			log(b);
		}
		return e;
	}
	int got = 0;
	for (int i = 0; i < EG_COUNT; i++) {
		const TexPackEntry* ent = texpack_find(&pack, kHash[i]);
		// maxDim 0, full size: they are small already.
		if (ent && texpack_decode_entry(ent, 0, false, &e->tex[i], &e->sub[i])) {
			e->texValid[i] = true;
			e->img[i].tex = &e->tex[i];
			e->img[i].subtex = &e->sub[i];
			got++;
		} else if (log) {
			snprintf(b, sizeof(b), "engage: texture 0x%08lx not in %s",
				(unsigned long)kHash[i], freeRoamBunPath);
			log(b);
		}
	}
	// The arriving envelopes, 1..7. Category 0 reuses the plain envelope above.
	int smsGot = 0;
	for (int i = 1; i < EG_SMS_ART_COUNT; i++) {
		const TexPackEntry* ent = texpack_find(&pack, kSmsArtHash[i]);
		if (ent && texpack_decode_entry(ent, 0, false, &e->smsTex[i], &e->smsSub[i])) {
			e->smsValid[i] = true;
			e->smsImg[i].tex = &e->smsTex[i];
			e->smsImg[i].subtex = &e->smsSub[i];
			smsGot++;
		}
	}
	texpack_release(&pack);

	if (log) {
		snprintf(b, sizeof(b), "engage: %d/%d SMS arrival envelopes", smsGot,
			EG_SMS_ART_COUNT - 1);
		log(b);
		snprintf(b, sizeof(b), "engage: %d/%d textures (panel %s, rosette %s, "
			"cingular %s, arrow %s, envelope %s, phone %s)",
			got, EG_COUNT,
			e->texValid[EG_BACKING]   ? "ok" : "MISSING",
			e->texValid[EG_ROSETTE]   ? "ok" : "MISSING",
			e->texValid[EG_CINGULAR]  ? "ok" : "MISSING",
			e->texValid[EG_HIGHLIGHT] ? "ok" : "MISSING",
			e->texValid[EG_MAIL]      ? "ok" : "MISSING",
			e->texValid[EG_PHONE]     ? "ok" : "MISSING");
		log(b);
	}
	return e;
}

void engage_close(Engage* e) {
	if (!e)
		return;
	for (int i = 0; i < EG_COUNT; i++) {
		if (e->texValid[i])
			C3D_TexDelete(&e->tex[i]);
	}
	for (int t = 0; t < EG_EVENT_TYPE_COUNT; t++) {
		if (e->evValid[t])
			C3D_TexDelete(&e->evTex[t]);
	}
	for (int i = 0; i < EG_SMS_ART_COUNT; i++) {
		if (e->smsValid[i])
			C3D_TexDelete(&e->smsTex[i]);
	}
	free(e);
}

// Draws texture `i` at `rect` (canvas units), tinted. `rot` is in radians, clockwise.
static void egDraw(Engage* e, int i, const float* rect, u32 tint, float rot) {
	if (!e->texValid[i])
		return;
	const float w = rect[2] * EG_SCALE;
	const float h = rect[3] * EG_SCALE;
	const float sx = w / (float)e->sub[i].width;
	const float sy = h / (float)e->sub[i].height;
	C2D_ImageTint t;
	C2D_PlainImageTint(&t, tint, 1.0f);
	if (rot != 0.0f) {
		C2D_DrawImageAtRotated(e->img[i], egScreenX(rect[0]), egScreenY(rect[1]),
			EG_DEPTH, rot, &t, sx, sy);
	} else {
		C2D_DrawImageAt(e->img[i], egScreenX(rect[0]) - w * 0.5f,
			egScreenY(rect[1]) - h * 0.5f, EG_DEPTH, &t, sx, sy);
	}
}

// The value of a script track at `ms`: linear between keys, held outside them.
static float egTrack(const float* keyMs, const float* val, int n, float ms) {
	if (ms <= keyMs[0])
		return val[0];
	for (int i = 1; i < n; i++) {
		if (ms <= keyMs[i]) {
			const float f = (ms - keyMs[i - 1]) / (keyMs[i] - keyMs[i - 1]);
			return val[i - 1] + (val[i] - val[i - 1]) * f;
		}
	}
	return val[n - 1];
}

// Draws the tab with the type's icon, `ms` into its Blink loop.
static void egDrawTab(Engage* e, int indicatorType, float ms) {
	if (indicatorType <= 0 || indicatorType >= EG_EVENT_TYPE_COUNT)
		return;
	if (!e->evValid[indicatorType])
		return;
	const float w = egTrack(kKeyMs, kBlinkW, 3, ms) * EG_SCALE;
	const float h = egTrack(kKeyMs, kBlinkH, 3, ms) * EG_SCALE;
	C2D_ImageTint t;
	C2D_PlainImageTint(&t,
		C2D_Color32(255, 255, 255, (u8)egTrack(kKeyMs, kBlinkAlpha, 3, ms)), 1.0f);
	C2D_DrawImageAt(e->evImg[indicatorType], egScreenX(kRectTab[0]) - w * 0.5f,
		egScreenY(kRectTab[1]) - h * 0.5f, EG_DEPTH, &t,
		w / (float)e->evSub[indicatorType].width,
		h / (float)e->evSub[indicatorType].height);
}

void engage_draw(Engage* e, bool smsWaiting, bool canEngage, int indicatorType) {
	if (!e)
		return;

	// Note when an event goes live; it ends the frame the car leaves the trigger.
	const u64 nowMs = osGetTime();
	if (canEngage && !e->engaged) {
		e->engaged = true;
		e->startMs = nowMs;
	} else if (!canEngage) {
		e->engaged = false;
	}
	const float ms = e->engaged ? fmodf((float)(nowMs - e->startMs), EG_LOOP_MS) : 0.0f;
	// The arrival animation gives way to anything that can be engaged.
	const bool smsArriving = smsWaiting && !canEngage &&
		(e->smsState == 2 || e->smsState == 3);
	const float smsMsIn = smsArriving ? fmodf((float)(nowMs - e->smsMs), EG_LOOP_MS) : 0.0f;

	// Multiply the texture by the tint, as the engine does. citro2d's default replaces
	// the texture's colour instead, which would turn the black panel white.
	C2D_SetTintMode(C2D_TintMult);

	egDraw(e, EG_BACKING, kRect[EG_BACKING], EG_TINT_PANEL, 0.0f);
	egDraw(e, EG_ROSETTE, kRect[EG_ROSETTE], EG_TINT_ROSETTE, 0.0f);
	if (canEngage) {
		// Something to engage: the phone, pulsing. This wins over waiting mail.
		const float s = egTrack(kPulseMs, kPulseSize, 4, ms);
		const float rect[4] = { kRect[EG_PHONE][0], kRect[EG_PHONE][1], s, s };
		egDraw(e, EG_PHONE, rect,
			C2D_Color32(207, 128, 48, (u8)egTrack(kPulseMs, kPulseAlpha, 4, ms)), 0.0f);
	} else if (e->phoneState >= 2 && e->phoneState <= 4 && !smsWaiting) {
		// The prologue's phone, pulsing in state 2 and steady after. It has no arrow
		// and no tab.
		if (e->phoneState == 2) {
			const float pm = fmodf((float)(nowMs - e->phoneMs), EG_LOOP_MS);
			const float s = egTrack(kPulseMs, kPulseSize, 4, pm);
			const float rect[4] = { kRect[EG_PHONE][0], kRect[EG_PHONE][1], s, s };
			egDraw(e, EG_PHONE, rect,
				C2D_Color32(207, 128, 48, (u8)egTrack(kPulseMs, kPulseAlpha, 4, pm)), 0.0f);
		} else {
			egDraw(e, EG_PHONE, kRect[EG_PHONE], C2D_Color32(207, 128, 48, 255), 0.0f);
		}
	} else if (smsArriving) {
		// Mail arriving: a pulsing phone in state 2, then a pulsing Cingular icon.
		const float s = egTrack(kPulseMs, kPulseSize, 4, smsMsIn);
		const float rect[4] = { kRect[EG_CINGULAR][0], kRect[EG_CINGULAR][1], s, s };
		egDraw(e, e->smsState == 2 ? EG_PHONE : EG_CINGULAR, rect,
			C2D_Color32(207, 128, 48, (u8)egTrack(kPulseMs, kPulseAlpha, 4, smsMsIn)), 0.0f);
	} else {
		// The steady state, with or without mail waiting.
		egDraw(e, EG_CINGULAR, kRect[EG_CINGULAR], EG_TINT_ORANGE, 0.0f);
	}

	if (smsWaiting) {
		if (smsArriving) {
			// The category's art in its colour, blinking. Falls back to the plain
			// envelope if that texture is missing.
			const int env = e->smsEnvelope >= 1 && e->smsEnvelope < EG_SMS_ART_COUNT &&
				e->smsValid[e->smsEnvelope] ? e->smsEnvelope : 0;
			const u32 rgba = sms_envelope_color_of(env);
			const u8 a = (u8)egTrack(kSmsBlinkMs, kSmsBlinkAlpha, 6, smsMsIn);
			const u32 tint = C2D_Color32((u8)(rgba >> 24), (u8)(rgba >> 16), (u8)(rgba >> 8), a);
			if (env && a) {
				const C2D_Image keep = e->img[EG_MAIL];
				e->img[EG_MAIL] = e->smsImg[env];
				egDraw(e, EG_MAIL, kRect[EG_MAIL], tint, 0.0f);
				e->img[EG_MAIL] = keep;
			} else if (a) {
				egDraw(e, EG_MAIL, kRect[EG_MAIL], tint, 0.0f);
			}
		} else {
			// Settled: the plain envelope.
			egDraw(e, EG_MAIL, kRect[EG_MAIL], EG_TINT_ORANGE, 0.0f);
		}
		// The SMS arrow: orange and pulsing during the arrival, then steady white. The
		// art points up, so each direction is another quarter turn.
		if (s_smsDir >= 0 && s_smsDir <= 3) {
			const float rect[4] = { kArrowAt[s_smsDir][0], kArrowAt[s_smsDir][1],
				smsArriving ? egTrack(kKeyMs, kArrowW, 3, smsMsIn) : kRect[EG_HIGHLIGHT][2],
				smsArriving ? egTrack(kKeyMs, kArrowH, 3, smsMsIn) : kRect[EG_HIGHLIGHT][3] };
			egDraw(e, EG_HIGHLIGHT, rect, smsArriving ? EG_TINT_ORANGE : EG_TINT_ARROW,
				(float)M_PI * 0.5f * (float)s_smsDir);
		}
	}

	if (canEngage) {
		// The Enter Shop arrow, pulsing.
		if (s_shopDir >= 0 && s_shopDir <= 3) {
			const float rect[4] = { kArrowAt[s_shopDir][0], kArrowAt[s_shopDir][1],
				egTrack(kKeyMs, kArrowW, 3, ms), egTrack(kKeyMs, kArrowH, 3, ms) };
			egDraw(e, EG_HIGHLIGHT, rect, EG_TINT_ORANGE, (float)M_PI * 0.5f * (float)s_shopDir);
		}
	}
	// The event's icon. A type without one leaves the arrow on its own.
	egDrawTab(e, indicatorType, ms);

	C2D_SetTintMode(C2D_TintSolid);
}

// ---------------------------------------------------------------- the events

// Priority of an event type, highest first: races and shops 4, random encounters 3, an
// SMS 2, the prologue's phone 1 (GetEventPriority 0x80111768).
static int egPriority(int type) {
	if (type >= 1 && type <= 8) return 4;
	if (type == 9 || type == 10) return 3;
	if (type >= 0xB && type <= 0x12) return 4;
	if (type == ENGAGE_EVENT_SMS) return 2;
	if (type == ENGAGE_EVENT_STAGE0) return 1;
	return 0;
}

// Priority of a slot, 0 when empty (EngageEvent::GetPriority 0x80110AB4).
static int egSlotPriority(const EngageEvent* ev) {
	return ev->state ? egPriority(ev->type) : 0;
}

// The sound for entering `state`. The prologue's phone is silent (EngageEvent::playSound
// 0x80110C88).
static void egPlaySound(const EngageEvents* q, const EngageEvent* ev, int state) {
	if (!q->sound || ev->type == ENGAGE_EVENT_STAGE0) return;
	if (state == 2)
		q->sound(ev->type == ENGAGE_EVENT_SMS ? ENGAGE_SND_ARRIVE_SMS : ENGAGE_SND_ARRIVE);
	else if (state == 3)
		q->sound(ENGAGE_SND_ARRIVE_LATE);
}

// Begins an event's arrival (EngageEvent::Start 0x801109C0).
static void egStart(EngageEvents* q, EngageEvent* ev) {
	ev->state = 2;
	ev->start = q->now;
	egPlaySound(q, ev, 2);
}

// Moves an arriving event on: 2 -> 3 after 1 s (or the prologue phone's count), 3 -> 4 at
// 4 s from the start (EngageEvent::updateState 0x80110AF0).
static void egUpdateState(EngageEvents* q, EngageEvent* ev, bool stage0Control) {
	const float t = q->now - ev->start;
	if (ev->state == 2) {
		const float wait = ev->type == ENGAGE_EVENT_STAGE0 ? (float)ev->count : 1.0f;
		if (ev->type == ENGAGE_EVENT_SMS && stage0Control)
			return;
		if (!(t > wait))
			return;
		egPlaySound(q, ev, 3);
		ev->state = 3;
	} else if (ev->state == 3) {
		if (!(t > 4.0f))
			return;
		ev->state = 4;
	}
}

// One slot's frame; only the state half of EngageEvent::Update (0x80111538), as
// engage_draw() does the art.
static void egUpdate(EngageEvents* q, EngageEvent* ev, bool stage0Control) {
	if (ev->type == 0)
		ev->state = 0;
	if ((unsigned char)ev->state > 1)
		egUpdateState(q, ev, stage0Control);
}

// Empties a slot (EngageEvent::Finish 0x80110A28).
static void egFinish(EngageEvent* ev) {
	ev->type = 0;
	ev->state = 0;
}

void engage_events_reset(EngageEvents* q, void (*sound)(int trigger)) {
	memset(q, 0, sizeof(*q));
	q->sound = sound;
}

// A type that is already up arrives again, sound included, only if it was fully shown;
// one still arriving is left alone. With no free slot the event is dropped
// (EventIndicator::AddEvent 0x80111B34).
void engage_events_add(EngageEvents* q, int type, int count) {
	for (int i = 0; i < ENGAGE_EVENT_SLOTS; i++) {
		EngageEvent* ev = &q->ev[i];
		if (ev->type == (signed char)type && ev->state != 0) {
			if (ev->state == 4) {
				egStart(q, ev);
				ev->count = count;
			}
			return;
		}
	}
	for (int i = 0; i < ENGAGE_EVENT_SLOTS; i++) {
		EngageEvent* ev = &q->ev[i];
		if (ev->state == 0) {
			ev->type = (signed char)type;   // Fill (0x80110990)
			ev->state = 1;
			ev->count = count;
			return;
		}
	}
}

// Removes the first slot of that type, whatever its state (EventIndicator::RemoveEvent
// 0x80111BD0).
void engage_events_remove(EngageEvents* q, int type) {
	for (int i = 0; i < ENGAGE_EVENT_SLOTS; i++) {
		if (q->ev[i].type == (signed char)type) {
			egFinish(&q->ev[i]);
			return;
		}
	}
}

// A count that falls without reaching zero is not remembered, so mail is announced again
// only when it rises past the highest seen (SMSMessageManager::Update 0x80113978).
void engage_events_sms(EngageEvents* q, int unread) {
	if (unread == 0) {
		engage_events_remove(q, ENGAGE_EVENT_SMS);
		q->smsSeen = 0;
	} else if (q->smsSeen < unread) {
		engage_events_add(q, ENGAGE_EVENT_SMS, unread);
		q->smsSeen = unread;
	}
}

int engage_events_state(const EngageEvents* q, int type) {
	for (int i = 0; i < ENGAGE_EVENT_SLOTS; i++)
		if (q->ev[i].type == (signed char)type && q->ev[i].state)
			return q->ev[i].state;
	return 0;
}

// Retail's EventIndicator::Update (0x801119E8).
void engage_events_update(EngageEvents* q, float dt, bool stage0Control) {
	q->now += dt;
	for (int i = 0; i < ENGAGE_EVENT_SLOTS; i++)
		egUpdate(q, &q->ev[i], stage0Control);
	// `live` is the event now arriving, if any; `best` the first of the highest priority.
	EngageEvent* live = NULL;
	EngageEvent* best = NULL;
	int bestPri = 0;
	for (int i = 0; i < ENGAGE_EVENT_SLOTS; i++) {
		EngageEvent* ev = &q->ev[i];
		if (!live && (ev->state == 2 || ev->state == 3))
			live = ev;
		const int p = egSlotPriority(ev);
		if (p > bestPri) {
			bestPri = p;
			best = ev;
		}
	}
	if (!live) {
		if (!best)
			return;
		if (best->state != 4)
			egStart(q, best);
		egUpdate(q, best, stage0Control);
	} else if (!best || egSlotPriority(live) >= egSlotPriority(best)) {
		egUpdate(q, live, stage0Control);
	} else {
		// A higher event cuts in (Overide 0x80110A6C): an SMS steps back to shown,
		// anything else is dropped.
		if (live->type == ENGAGE_EVENT_SMS) {
			live->state = 4;
			egUpdate(q, live, stage0Control);
		} else {
			egFinish(live);
		}
		egStart(q, best);
	}
}
