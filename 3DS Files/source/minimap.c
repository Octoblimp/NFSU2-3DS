#include "minimap.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "texpack.h"

// The bottom-screen minimap. minimap.h describes the placement, markers, ring and GPS.

// Texture hashes: bStringHash of the names in Global\HudTexturesGlobal.tpk.
#define MM_HASH_MASK   0x40CDC515u // MINIMAP_MASK,             256x256 DXT3
#define MM_HASH_BORDER 0x92A75587u // MINIMAP_BORDER,           128x128 DXT3
#define MM_HASH_NORTH  0xF2A54430u // MINIMAP_NORTH_INDICATOR,   32x16  DXT3
#define MM_HASH_CAR    MINIMAP_ICON_CAR // 16x16 DXT3, the player and AI art

#define MM_HASH_SHOP   MINIMAP_ICON_SAFE_HOUSE

#define MM_HASH_EVENT  MINIMAP_ICON_CIRCUIT
#define MM_HASH_SPON   MINIMAP_ICON_CROSS
#define MM_HASH_STAR   MINIMAP_ICON_STAR

// The GPS rings' art, and the search group's satellite, the one texture here that
// comes from InGameFreeRoam.bun.
#define MM_HASH_GPS    0xE2848973u // MINIMAP_GPS_SELECTOR
#define MM_HASH_SAT    0xEED72BCEu // ICON_SATELLITE

typedef enum {
	MM_MASK, MM_BORDER, MM_NORTH, MM_CAR, MM_SHOP, MM_EVENT, MM_SPON, MM_GPS, MM_STAR,
	// From InGameFreeRoam.bun; everything before it is InGameCommon.bun's.
	MM_SAT,
	MM_COUNT
} MinimapTex;

static const u32 kTexHash[MM_COUNT] = {
	MM_HASH_MASK, MM_HASH_BORDER, MM_HASH_NORTH, MM_HASH_CAR, MM_HASH_SHOP,
	MM_HASH_EVENT, MM_HASH_SPON, MM_HASH_GPS, MM_HASH_STAR, MM_HASH_SAT,
};

// The compass and car icons' sizes: HUD_SingleRace.fng's canvas units, drawn as pixels.
#define MM_NORTH_W 32.0f
#define MM_NORTH_H 16.0f
#define MM_CAR_W   12.0f
#define MM_CAR_H   16.0f
// C2D_Color32's packing as a constant expression, for the table below.
#define MM_RGBA(r, g, b, a) ((u32)(r) | ((u32)(g) << 8) | ((u32)(b) << 16) | ((u32)(a) << 24))

// Each element type's colour, from its widget in HUD_SingleRace.fng.
static const u32 kElementColor[MINIMAP_ELEM_COUNT] = {
	[MINIMAP_ELEM_NONE]            = 0xFFFFFFFFu,
	[2]                            = 0xFFFFFFFFu,
	[MINIMAP_ELEM_STARTLINE]       = MM_RGBA(192, 192, 192, 255),
	[MINIMAP_ELEM_AIRACER]         = MM_RGBA(207, 128,  48, 255),
	[MINIMAP_ELEM_PLAYERCAR]       = MM_RGBA( 48, 207,  48, 255),
	// From the widget's "Static" script, which every showcase zone plays. Its authored
	// colour is never seen.
	[MINIMAP_ELEM_SHOWCASE]        = MM_RGBA(210, 195,  25, 255),
	[MINIMAP_ELEM_CRIB]            = MM_RGBA( 91,   2, 125, 255),
	[MINIMAP_ELEM_PAINTSHOP]       = MM_RGBA(114,  16,  29, 255),
	[MINIMAP_ELEM_PARTSSHOP]       = MM_RGBA( 16, 112,  16, 255),
	[MINIMAP_ELEM_ICESHOP]         = MM_RGBA(128, 128,   0, 255),
	[MINIMAP_ELEM_PERFORMANCESHOP] = MM_RGBA( 43, 100, 164, 255),
	[MINIMAP_ELEM_CARLOT]          = MM_RGBA( 82, 163, 163, 255),
	[MINIMAP_ELEM_CIRCUITEVENT]    = MM_RGBA(165,  60, 233, 255),
	[MINIMAP_ELEM_DRAGEVENT]       = MM_RGBA( 50, 130, 200, 255),
	[MINIMAP_ELEM_STREETEVENT]     = MM_RGBA(130, 190, 230, 255),
	[MINIMAP_ELEM_DRIFTEVENT]      = MM_RGBA(202, 244, 138, 255),
	[MINIMAP_ELEM_SPRINTEVENT]     = MM_RGBA( 14, 156,  14, 255),
	[MINIMAP_ELEM_URLEVENT]        = MM_RGBA(190, 180,  45, 255),
	[MINIMAP_ELEM_SUVEVENT]        = MM_RGBA(207, 128,  48, 255),
};

// The other markers' authored size, drawn as pixels in the same way.
#define MM_MARKER_W 14.5f
#define MM_MARKER_H 14.5f
// How solid the ring is drawn. PORT: a value picked by eye. The art's own alpha is made for
// the 3D view and reads as a dark haze over this panel's black, so it is rescaled to opaque
// at load and brought back down here.
#define MM_BORDER_ALPHA 112

// The ring's quarter is not centred on its tile. As fractions of the tile's size: how far
// its centre is from the tile's, on both axes, and the radius of its outer edge.
#define MM_BORDER_ARC_C 0.125f  // 16 / 128, tile centre -> arc centre
#define MM_BORDER_ARC_R 0.625f  // 80 / 128, arc centre -> the ring's outer edge

// How far the north indicator sits from the centre, as a fraction of the widget: on the
// ring. It travels round with north as the map turns.
#define MM_NORTH_R 0.5625f // 72 / 128 of the widget, centre -> the indicator

// Its colour. The .fng stores colour bytes in the opposite order to MM_RGBA's.
#define MM_NORTH_COLOR MM_RGBA(207, 128, 48, 200)

// Where an off-map icon is pinned, in windows from the centre: the disc's edge. PORT:
// retail's 0.55 puts it on the ring, which is much fainter there.
#define MM_PIN 0.50f

// How far away an icon may be and still show, in windows, with the GPS idle and engaged.
#define MM_LIMIT_IDLE 1.0f  // 0x80327B0C
#define MM_LIMIT_GPS  10.0f // 0x80327B1C

// The GPS rings' script (0x03826A28): 1600 ms, looping, linear. Ring A and ring B have
// their own alpha and size keys below; the sizes are drawn as pixels, times the group's
// scale.
#define MM_GPS_LOOP_MS 1600u
#define MM_GPS_SCALE   0.8f
#define MM_GPS_RING_DY 1.0f
// The rings' retail colour, with alpha 0 for the script's to be ORed in.
#define MM_GPS_COLOR   MM_RGBA(0, 128, 255, 0)
// PORT: the colour in use, which minimap_set_gps_colour() changes.
static u32 s_gpsColor = MM_GPS_COLOR;

void minimap_set_gps_colour(u32 rgb) {
	s_gpsColor = MM_RGBA((rgb >> 16) & 0xFFu, (rgb >> 8) & 0xFFu, rgb & 0xFFu, 0);
}
// The two rings' key times (ms), alphas and sizes.
static const float kRingAMs[5]    = { 0.0f, 200.0f, 600.0f, 1200.0f, 1600.0f };
static const float kRingAAlpha[5] = { 0.0f, 255.0f, 180.0f, 0.0f, 0.0f };
static const float kRingASize[5]  = { 28.75f, 37.833f, 56.0f, 70.0f, 70.0f };
static const float kRingBMs[4]    = { 0.0f, 400.0f, 1000.0f, 1600.0f };
static const float kRingBAlpha[4] = { 0.0f, 255.0f, 180.0f, 0.0f };
static const float kRingBSize[4]  = { 28.75f, 28.75f, 56.0f, 70.0f };

struct Minimap {
	TrackMap map;
	C3D_Tex tex[MM_COUNT];
	Tex3DS_SubTexture sub[MM_COUNT];
	C2D_Image img[MM_COUNT];
	bool texValid[MM_COUNT];

	// The part of the map art on show, rebuilt every frame from the panel's centre.
	// map.subtex stays the whole picture.
	Tex3DS_SubTexture window;
	C2D_Image windowImg;

	float originX, originY, span, zoom; // the track record's placement
};

// Clips drawing to a rectangle of the bottom screen, given in logical coordinates and
// turned into the GPU's rotated axes. The flush comes first because the scissor applies
// to everything still queued. The same as main.c's scissorLogical().
#define MM_SCREEN_W 320.0f
#define MM_SCREEN_H 240.0f

static void mmScissor(float x, float y, float w, float h) {
	float x0 = x, y0 = y, x1 = x + w, y1 = y + h;
	if (x0 < 0.0f) x0 = 0.0f;
	if (y0 < 0.0f) y0 = 0.0f;
	if (x1 > MM_SCREEN_W) x1 = MM_SCREEN_W;
	if (y1 > MM_SCREEN_H) y1 = MM_SCREEN_H;
	if (x1 <= x0 || y1 <= y0) {
		x1 = x0 + 1.0f;
		y1 = y0 + 1.0f;
	}
	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_NORMAL,
		(u32)(MM_SCREEN_H - y1), (u32)(MM_SCREEN_W - x1),
		(u32)(MM_SCREEN_H - y0), (u32)(MM_SCREEN_W - x0));
}

static void mmScissorReset(void) {
	C2D_Flush();
	C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
}

// A script track's value at `ms`: linear between its keys, held past either end.
static float mmKeys(const float* t, const float* v, int n, float ms) {
	if (ms <= t[0])
		return v[0];
	for (int i = 1; i < n; i++) {
		if (ms <= t[i]) {
			const float f = (ms - t[i - 1]) / (t[i] - t[i - 1]);
			return v[i - 1] + (v[i] - v[i - 1]) * f;
		}
	}
	return v[n - 1];
}

// Places an icon on the round panel. (u, v) is its offset from the centre in pixels,
// already turned with the map, and `windowPx` a window's size in pixels. False when it is
// more than `limit` windows away. Past the rim, `radius` less `pad`, it is pulled in along
// the same line (retail GetScreenPositionForWorldCoordinate).
static bool mmPlace(float u, float v, float windowPx, float limit, float radius,
		float pad, float* du, float* dv) {
	const float r = sqrtf(u * u + v * v);
	if (r >= limit * windowPx)
		return false;
	const float rim = radius - pad > 1.0f ? radius - pad : 1.0f;
	if (r > rim && r > 0.0f) {
		u *= rim / r;
		v *= rim / r;
	}
	*du = u;
	*dv = v;
	return true;
}

// PORT: the same for the rectangular panel, `hw` by `hh` from its centre. An icon outside
// it is dropped, or with `pin` pulled in to `pad` inside the edge. Only the player's car is
// pinned; the GPS target isn't, since the GPS bar's arrow already points to it.
static bool mmPlaceRect(float u, float v, float windowPx, float limit, float hw, float hh,
		float pad, bool pin, float* du, float* dv) {
	if (sqrtf(u * u + v * v) >= limit * windowPx)
		return false;
	if (fabsf(u) > hw || fabsf(v) > hh) {
		if (!pin)
			return false;
		const float bx = hw - pad > 1.0f ? hw - pad : 1.0f;
		const float by = hh - pad > 1.0f ? hh - pad : 1.0f;
		float s = 1.0f;
		if (fabsf(u) > bx)
			s = bx / fabsf(u);
		if (fabsf(v) * s > by)
			s = by / fabsf(v);
		u *= s;
		v *= s;
	}
	*du = u;
	*dv = v;
	return true;
}

Minimap* minimap_open(const char* mapPath, int trackId, const char* hudBunPath,
	const char* freeRoamBunPath, float originX, float originY, float span, float zoom,
	void (*log)(const char*))
{
	Minimap* m = (Minimap*)calloc(1, sizeof(Minimap));
	if (!m)
		return NULL;
	trackmap_init(&m->map);
	m->originX = originX;
	m->originY = originY;
	m->span = span;
	// Guards the division by zoom. No shipped record has a 0.
	m->zoom = (zoom > 0.0f) ? zoom : 1.0f;

	char b[700];
	// Full size: a small part of the art is blown up to fill the panel, so halving it
	// would show.
	if (trackmap_load(&m->map, mapPath, trackId, TRACKMAP_FULL_DIM)) {
		if (log) {
			snprintf(b, sizeof(b), "minimap: TRACKMAP%d loaded (%dx%d), art origin "
				"%.2f,%.2f span %.2f zoom %.1f", trackId,
				m->map.subtex.width, m->map.subtex.height,
				(double)originX, (double)originY, (double)span, (double)m->zoom);
			log(b);
		}
	} else if (log) {
		snprintf(b, sizeof(b), "minimap: %s MISSING -- frame only, no map art", mapPath);
		log(b);
	}

	// The HUD textures. The pack is only held for these decodes.
	TexPack pack;
	if (texpack_load_shared(hudBunPath, &pack)) {
		for (int i = 0; i < MM_SAT; i++) {
			const TexPackEntry* e = texpack_find(&pack, kTexHash[i]);
			// maxDim 0: these are small already, so no downscaling. The mask and ring
			// have their alpha rescaled to opaque, see minimap.h.
			const bool got = e && (i == MM_MASK || i == MM_BORDER
				? texpack_decode_entry_alpha_full(e, &m->tex[i], &m->sub[i])
				: texpack_decode_entry(e, 0, false, &m->tex[i], &m->sub[i]));
			if (got) {
				m->texValid[i] = true;
				m->img[i].tex = &m->tex[i];
				m->img[i].subtex = &m->sub[i];
			} else if (log) {
				snprintf(b, sizeof(b), "minimap: texture 0x%08lx not in %s",
					(unsigned long)kTexHash[i], hudBunPath);
				log(b);
			}
		}
		texpack_release(&pack);
	} else if (log) {
		snprintf(b, sizeof(b), "minimap: %s would not load (texpack stage %d) -- "
			"no frame, no compass", hudBunPath, g_texpackFail.stage);
		log(b);
	}
	// The satellite, from the free-roam pack.
	if (freeRoamBunPath && texpack_load_shared(freeRoamBunPath, &pack)) {
		for (int i = MM_SAT; i < MM_COUNT; i++) {
			const TexPackEntry* e = texpack_find(&pack, kTexHash[i]);
			if (e && texpack_decode_entry(e, 0, false, &m->tex[i], &m->sub[i])) {
				m->texValid[i] = true;
				m->img[i].tex = &m->tex[i];
				m->img[i].subtex = &m->sub[i];
			} else if (log) {
				snprintf(b, sizeof(b), "minimap: texture 0x%08lx not in %s",
					(unsigned long)kTexHash[i], freeRoamBunPath);
				log(b);
			}
		}
		texpack_release(&pack);
	} else if (freeRoamBunPath && log) {
		snprintf(b, sizeof(b), "minimap: %s would not load -- no GPS satellite",
			freeRoamBunPath);
		log(b);
	}

	m->windowImg.tex = &m->map.tex;
	m->windowImg.subtex = &m->window;
	return m;
}

void minimap_close(Minimap* m) {
	if (!m)
		return;
	trackmap_free(&m->map);
	for (int i = 0; i < MM_COUNT; i++) {
		if (m->texValid[i])
			C3D_TexDelete(&m->tex[i]);
	}
	free(m);
}

bool minimap_set_track(Minimap* m, const char* mapPath, int trackId,
		float originX, float originY, float span, float zoom,
		void (*log)(const char*)) {
	char b[700];
	if (!m || !mapPath)
		return false;
	if (m->map.valid && m->map.trackId == trackId)
		return true;
	// trackmap_load() frees the old art first, so a failed read leaves no map. The window
	// image points at &m->map.tex, whose address doesn't change.
	if (!trackmap_load(&m->map, mapPath, trackId, TRACKMAP_FULL_DIM)) {
		if (log) {
			snprintf(b, sizeof(b), "minimap: %s MISSING -- no map art for track %d",
				mapPath, trackId);
			log(b);
		}
		return false;
	}
	m->originX = originX;
	m->originY = originY;
	m->span = span;
	m->zoom = (zoom > 0.0f) ? zoom : 1.0f;
	if (log) {
		snprintf(b, sizeof(b), "minimap: TRACKMAP%d loaded (%dx%d), art origin "
			"%.2f,%.2f span %.2f zoom %.1f", trackId,
			m->map.subtex.width, m->map.subtex.height,
			(double)originX, (double)originY, (double)span, (double)m->zoom);
		log(b);
	}
	return true;
}

bool minimap_have_map(const Minimap* m) {
	return m && m->map.valid;
}

bool minimap_map_art(const Minimap* m, C2D_Image* out, float* originX, float* originY,
		float* span) {
	if (!m)
		return false;
	// The placement holds without the art, so markers can still be placed.
	*originX = m->originX;
	*originY = m->originY;
	*span = m->span;
	if (!m->map.valid) {
		memset(out, 0, sizeof(*out));
		return false;
	}
	*out = m->map.image;
	return true;
}

bool minimap_satellite(const Minimap* m, C2D_Image* out) {
	if (!m || !m->texValid[MM_SAT])
		return false;
	*out = m->img[MM_SAT];
	return true;
}

bool minimap_car_art(const Minimap* m, C2D_Image* out) {
	if (!m || !m->texValid[MM_CAR])
		return false;
	*out = m->img[MM_CAR];
	return true;
}

float minimap_track_zoom(const Minimap* m) {
	return m ? m->zoom : 1.0f;
}

float minimap_world_per_px(const Minimap* m, float shortAxisPx, float zoomMul) {
	if (!m || m->zoom <= 0.0f || zoomMul <= 0.0f || shortAxisPx <= 0.0f)
		return 0.0f;
	return m->span * (0.3f / (m->zoom * zoomMul)) / shortAxisPx;
}

void minimap_draw(Minimap* m, float worldX, float worldY, float headingRad,
	float x, float y, float w, float h, MinimapMode mode,
	const MinimapMarker* markers, int markerCount, const MinimapGps* gps)
{
	minimap_draw_view(m, worldX, worldY, headingRad, x, y, w, h, mode, markers, markerCount,
		gps, NULL);
}

void minimap_draw_view(Minimap* m, float worldX, float worldY, float headingRad,
	float x, float y, float w, float h, MinimapMode mode,
	const MinimapMarker* markers, int markerCount, const MinimapGps* gps,
	const MinimapView* view)
{
	if (!m || mode == MINIMAP_MODE_OFF || w <= 0.0f || h <= 0.0f)
		return;
	// PORT: a view moves the panel's centre off the car and scales the window.
	const bool rect = view && view->rect;
	const float viewX = view ? view->centreX : worldX;
	const float viewY = view ? view->centreY : worldY;
	const float zoomMul = (view && view->zoomMul > 0.0f) ? view->zoomMul : 1.0f;

	// The map only turns in Rotate mode. The art has north up, so on screen the car's
	// forward is (cos yaw, -sin yaw), and citro2d turns clockwise for a positive angle:
	// yaw - pi/2 brings that forward to screen up.
	const float full = headingRad - (float)M_PI * 0.5f;
	const float mapAngle = (mode == MINIMAP_MODE_ROTATE) ? full : 0.0f;
	// The car icon's art points up. In Rotate mode the map has done the turning; in
	// Static mode the icon carries it.
	const float carAngle = mapAngle - full;

	// The round panel is a square centred in the caller's rectangle; the disc is
	// inscribed in it.
	const float panelX = x, panelY = y, panelW = w, panelH = h;
	const float panel = (w < h) ? w : h;
	if (!rect) {
	// The ring reaches MM_BORDER_ARC_R of the square from its centre, past the disc, so
	// the square is sized to keep the ring on the panel. It is snapped to a multiple of
	// 8 pixels: the scissor needs whole ones, and the ring's quarters are offset by an
	// eighth of the square and would show a step where they meet.
	const float d = floorf(panel * 0.5f / MM_BORDER_ARC_R / 8.0f) * 8.0f;
	x = floorf(panelX + (panelW - d) * 0.5f);
	y = floorf(panelY + (panelH - d) * 0.5f);
	w = d;
	h = d;
	}

	const float cx = x + w * 0.5f;
	const float cy = y + h * 0.5f;

	// The turned map quad is bigger than the square and the mask only covers the square,
	// so clip both to it. The ring and icons get the whole panel.
	mmScissor(x, y, w, h);

	// The panel's centre on the map art, 0..1.
	const float artX = (viewX - m->originX) / m->span;
	const float artY = (m->originY - viewY) / m->span;

	// `window` of the art spans the panel's short side. The quad drawn is a square of the
	// panel's diagonal, which covers it at any angle, and `half` is half that square in
	// art units. The markers need these too, map or no map.
	const float window = 0.3f / (m->zoom * zoomMul);
	const float side = sqrtf(w * w + h * h);
	const float shortAxis = (w < h) ? w : h;
	const float half = (side * 0.5f / shortAxis) * window;

	if (m->map.valid) {
		// The picture sits in a padded power-of-two texture, so the window's fractions
		// are scaled to the part it fills.
		const float fx = m->map.subtex.right - m->map.subtex.left;
		const float fy = m->map.subtex.top - m->map.subtex.bottom;

		m->window.width = (u16)(side + 0.5f);
		m->window.height = (u16)(side + 0.5f);
		m->window.left = m->map.subtex.left + (artX - half) * fx;
		m->window.right = m->map.subtex.left + (artX + half) * fx;
		m->window.top = m->map.subtex.top - (artY - half) * fy;
		m->window.bottom = m->map.subtex.top - (artY + half) * fy;

		C2D_DrawImageAtRotated(m->windowImg, cx, cy, 0.1f, mapAngle, NULL, 1.0f, 1.0f);

		// Round it off: multiply the mask's alpha into what is already drawn (retail
		// psMiniMapAlphaMask, 0x801E6640). citro2d only draws on a flush and reads the
		// blend mode then, so flush on both sides.
		if (!rect && m->texValid[MM_MASK]) {
			C2D_Flush();
			C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ZERO, GPU_SRC_ALPHA,
				GPU_ZERO, GPU_SRC_ALPHA);
			C2D_DrawImageAt(m->img[MM_MASK], x, y, 0.15f, NULL,
				w / (float)m->sub[MM_MASK].width, h / (float)m->sub[MM_MASK].height);
			C2D_Flush();
			C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA,
				GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
		}
	}

	mmScissor(panelX, panelY, panelW, panelH);

	// The ring, under every icon. Retail draws it under the map too, but here the mask
	// pass would wipe it, and it starts where the disc ends, so the order doesn't show.
	if (!rect && m->texValid[MM_BORDER]) {
		const float bs = w / (float)m->sub[MM_BORDER].width;
		const float bsy = h / (float)m->sub[MM_BORDER].height;
		C2D_ImageTint rim;
		C2D_PlainImageTint(&rim, MM_RGBA(255, 255, 255, MM_BORDER_ALPHA), 1.0f);
		C2D_SetTintMode(C2D_TintMult);
		// The offset from tile centre to arc centre, less a fraction of a pixel. The
		// quarters meet at the edge of their art, and without the nudge the filtering
		// picks up the clear texels beyond it and leaves a hairline at each join.
		const float ox = MM_BORDER_ARC_C * w - (0.5f * bs - 0.5f);
		const float oy = MM_BORDER_ARC_C * h - (0.5f * bsy - 0.5f);
		for (int k = 0; k < 4; k++) {
			// citro2d turns an image about its own centre, so place the tile such that
			// the arc's centre lands on the circle's.
			const float a = (float)k * (float)M_PI * 0.5f;
			const float c = cosf(a), sn = sinf(a);
			C2D_DrawImageAtRotated(m->img[MM_BORDER],
				cx - (ox * c - oy * sn), cy - (ox * sn + oy * c), 0.05f, a, &rim,
				bs, bsy);
		}
		C2D_SetTintMode(C2D_TintSolid);
	}

	// The markers: each one's world offset from the panel's centre, scaled to pixels and
	// turned with the map. perArt is screen pixels per unit of art.
	const float perArt = (m->span > 0.0f && half > 0.0f) ? side / (2.0f * half) : 0.0f;
	const float ca = cosf(mapAngle);
	const float sa = sinf(mapAngle);
	const float limit = (gps && (gps->engaged || gps->stageZero)) ? MM_LIMIT_GPS : MM_LIMIT_IDLE;
	if (markers && markerCount > 0 && perArt > 0.0f) {
		// The colour multiplies the texels; citro2d's default tint would replace them.
		C2D_SetTintMode(C2D_TintMult);
		for (int i = 0; i < markerCount; i++) {
			int slot = -1;
			for (int k = 0; k < MM_COUNT; k++) {
				if (kTexHash[k] == markers[i].texHash) {
					slot = k;
					break;
				}
			}
			if (slot < 0 || !m->texValid[slot])
				continue;
			// World delta over the span, with Y flipped as the art runs south.
			const float u = ((markers[i].worldX - viewX) / m->span) * perArt;
			const float v = ((viewY - markers[i].worldY) / m->span) * perArt;
			// Turn it as the map quad is turned.
			float du, dv;
			if (rect ? !mmPlaceRect(u * ca - v * sa, u * sa + v * ca, shortAxis, limit,
					w * 0.5f, h * 0.5f, MM_MARKER_W * 0.5f + 2.0f, false,
					&du, &dv)
				: !mmPlace(u * ca - v * sa, u * sa + v * ca, shortAxis, limit,
					MM_PIN * shortAxis, 0.0f, &du, &dv))
				continue;
			const float sx = cx + du;
			const float sy = cy + dv;
			const u8 el = markers[i].element;
			C2D_ImageTint tint;
			u32 col = kElementColor[el < MINIMAP_ELEM_COUNT ? el : MINIMAP_ELEM_NONE];
			if (markers[i].dim)
				col = (col & 0x00FFFFFFu) | 0x80000000u; // half alpha
			C2D_PlainImageTint(&tint, col, 1.0f);
			if (markers[i].turns) {
				// Turned by its own heading, as the player's icon is below.
				C2D_DrawImageAtRotated(m->img[slot], sx, sy, 0.2f,
					mapAngle - (markers[i].heading - (float)M_PI * 0.5f), &tint,
					MM_MARKER_W / (float)m->sub[slot].width,
					MM_MARKER_H / (float)m->sub[slot].height);
			} else {
				C2D_DrawImageAt(m->img[slot], sx - MM_MARKER_W * 0.5f,
					sy - MM_MARKER_H * 0.5f, 0.2f, &tint,
					MM_MARKER_W / (float)m->sub[slot].width,
					MM_MARKER_H / (float)m->sub[slot].height);
			}
		}
		C2D_SetTintMode(C2D_TintSolid);
	}

	// The GPS target's two rings, above the markers.
	if (gps && gps->icon && perArt > 0.0f && m->texValid[MM_GPS]) {
		const float u = ((gps->iconX - viewX) / m->span) * perArt;
		const float v = ((viewY - gps->iconY) / m->span) * perArt;
		float du, dv;
		if (rect ? mmPlaceRect(u * ca - v * sa, u * sa + v * ca, shortAxis, limit,
				w * 0.5f, h * 0.5f, 12.0f, false, &du, &dv)
			: mmPlace(u * ca - v * sa, u * sa + v * ca, shortAxis, limit,
				MM_PIN * shortAxis, 0.0f, &du, &dv)) {
			const float ms = (float)(gps->ms % MM_GPS_LOOP_MS);
			const float alpha[2] = { mmKeys(kRingAMs, kRingAAlpha, 5, ms),
			                         mmKeys(kRingBMs, kRingBAlpha, 4, ms) };
			const float size[2] = { mmKeys(kRingAMs, kRingASize, 5, ms),
			                        mmKeys(kRingBMs, kRingBSize, 4, ms) };
			const float rw = (float)m->sub[MM_GPS].width, rh = (float)m->sub[MM_GPS].height;
			C2D_SetTintMode(C2D_TintMult);
			for (int k = 0; k < 2; k++) {
				const float px = size[k] * MM_GPS_SCALE;
				C2D_ImageTint tint;
				C2D_PlainImageTint(&tint, s_gpsColor | ((u32)(alpha[k] + 0.5f) << 24), 1.0f);
				C2D_DrawImageAt(m->img[MM_GPS], cx + du - px * 0.5f,
					cy + dv + MM_GPS_RING_DY * MM_GPS_SCALE - px * 0.5f, 0.25f, &tint,
					px / rw, px / rh);
			}
			C2D_SetTintMode(C2D_TintSolid);
		}
	}


	// The north indicator, on the ring in the direction of north and turned to point
	// outward. Screen up (0, -1) turned by the map's angle is (sin, -cos).
	if (!rect && m->texValid[MM_NORTH]) {
		const float nr = MM_NORTH_R * w;
		C2D_ImageTint tint;
		C2D_PlainImageTint(&tint, MM_NORTH_COLOR, 1.0f);
		C2D_SetTintMode(C2D_TintMult);
		C2D_DrawImageAtRotated(m->img[MM_NORTH],
			cx + nr * sinf(mapAngle), cy - nr * cosf(mapAngle), 0.4f, mapAngle,
			&tint,
			MM_NORTH_W / (float)m->sub[MM_NORTH].width,
			MM_NORTH_H / (float)m->sub[MM_NORTH].height);
		C2D_SetTintMode(C2D_TintSolid);
	}

	// The player's car, at the centre. PORT: with a view it is wherever it lies from the
	// view's centre, pinned to the edge of a rectangular panel when panned off it.
	float carX = cx, carY = cy;
	if (view && perArt > 0.0f) {
		const float u = ((worldX - viewX) / m->span) * perArt;
		const float v = ((viewY - worldY) / m->span) * perArt;
		float du = 0.0f, dv = 0.0f;
		if (rect)
			mmPlaceRect(u * ca - v * sa, u * sa + v * ca, shortAxis, 1.0e6f, w * 0.5f,
				h * 0.5f, 10.0f, true, &du, &dv);
		else {
			du = u * ca - v * sa;
			dv = u * sa + v * ca;
		}
		carX = cx + du;
		carY = cy + dv;
	}
	if (m->texValid[MM_CAR]) {
		C2D_ImageTint tint;
		C2D_PlainImageTint(&tint, kElementColor[MINIMAP_ELEM_PLAYERCAR], 1.0f);
		C2D_SetTintMode(C2D_TintMult);
		C2D_DrawImageAtRotated(m->img[MM_CAR], carX, carY, 0.5f, carAngle, &tint,
			MM_CAR_W / (float)m->sub[MM_CAR].width,
			MM_CAR_H / (float)m->sub[MM_CAR].height);
		C2D_SetTintMode(C2D_TintSolid);
	}

	mmScissorReset();
}
