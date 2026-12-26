// Draws the soft shadow and neon glow under a car, the hull shadow, and two unrelated
// textured quads that share its state: tire masks and people's shadows. See carshadow.h.
// The constants are Speed.elf's, each with the address it was read from.
#include "carshadow.h"
#include "shaders.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// CARS/<CAR>.nfss: a header with one entry per texture (tools/carshadow_pack.py).
#define NFSS_MAGIC     0x5353464Eu  // 'NFSS' little-endian
#define NFSS_VERSION   1
#define NFSS_ENTRY     28
#define NFSS_HDR       (0x10 + NFSS_ENTRY * CARSHADOW_TEX_COUNT)

// The world's shadow grid (the frontend's own values follow below). Lengths in metres.
#define SH_HEIGHT      3.0f     // 0x8033c150: this far off the road the shadow is gone
#define SH_SCALE_X     1.05f    // 0x8033c1a0: the grid's size over the car's render box
#define SH_SCALE_Y     1.05f    // 0x8033c1a0
#define SH_GROW        0.75f    // 0x8033c1ac: it spreads by this much as the car rises
#define SH_INNER_LIFT  0.08f    // 0x8033c1a8: extra height of the four inner vertices
#define SH_ROAD_LIFT   0.04f    // 0x8033c1bc: every vertex, off the road
#define SH_MAX_STEP    4.0f     // 0x8033c16c: a vertex this far from the car's ground
#define SH_MAX_PLANE   1.5f     // 0x8033c1b8: point, or this far off its plane, is a miss
#define SH_ALPHA       114.0f   // 0x8033c1c8
#define SH_CHAN_MAX    0xFE     // 0x8023acd8: alpha is clamped to 0..0xFE
// PORT: the alpha is doubled before that clamp, as SPEED2.EXE does (0x622746). Speed.elf
// relies on its shader doubling alpha, which the port's does not.
#define SH_ALPHA_MUL   2
#define SH_STRIP_DROP  3        // 0x8023b494: a strip with more misses is skipped
// PORT: the neon glow's alpha multiplier, the PC's 4 (0x622a59) rather than Speed.elf's 2
// (0x8023b0dc).
#define SH_GLOW_MUL    4

// The frontend's: a slightly bigger box, no lift for the inner vertices, constant alpha.
#define SH_FE_SCALE_X  1.2f     // 0x8033c1a4
#define SH_FE_SCALE_Y  1.14f    // 0x8033c19c
#define SH_FE_ALPHA    128       // 0x8033c1c4
// PORT: the shadow's height over the floor. Retail uses a fixed z of 0.152 (0x8033c1c0),
// its showroom platform plus this clearance; the port's platform is at another height,
// so the plane follows the car instead.
#define SH_FE_LIFT     0.002f

// Tire mask disc (RenderTireMask, 0x80236918): its half-size is the rim's radius in metres
// (from inches) times TM_GROW, to reach over the tyre's sidewall. It sits TM_INSET metres
// in from the rim's face, behind the spokes and brake, turned TM_TURN (16-bit angle)
// about the axle.
#define TM_INCH        (2.54f * 0.5f / 100.0f)
#define TM_GROW        1.25f
#define TM_INSET       0.122f
#define TM_TURN        0x1999
// PORT: alpha test threshold. TIREMASK has one-bit alpha, so only filtered edges fall in
// between.
#define TM_ALPHA_REF   0x40

// PORT: our ground probe takes a ceiling, which retail's GetElevation does not. Ground
// more than this above the car's origin is a bridge or an awning and is ignored.
#define PORT_PROBE_CEILING 1.0f
// Most points per probe call (MODEL3D_MAX_PROBES).
#define PORT_PROBE_BATCH   8

// The hull shadow (carshadow_draw_hull). Speed.elf's address first, SPEED2.EXE's twin in
// brackets.
#define HS_LIGHT_Z     2300.0f  // 0x8033bf84 (0x7a83e8): the light, this high over the world's origin
#define HS_LIGHT_MIN   0x1a90   // sh_Setup: and never lower than this (bAngle, 37.4 degrees)
#define HS_POINT_LIFT  0.275f   // 0x8033c184 (0x7a665c): each hull point, before it is cast
#define HS_ROAD_LIFT   0.06f    // 0x8033c188 (0x7a66b8): each corner, off the road
#define HS_MAX_STEP    4.0f     // 0x8033bf70 (0x7a664c): further from the car's ground point
#define HS_MAX_PLANE   1.5f     // 0x8033bf78: or from its plane, and the corner is dropped
#define HS_CORNER      0.333f   // 0x8033bf7c (0x7a6720, 0x7a6724): how far each corner is rounded
#define HS_ALPHA       55.0f    // 0x8033c18c (0x7a65ac, 0x7a88b8 -55)
#define HS_EDGE        1.4f     // 0x8033c194 (0x7a6658): the rim's reach out from the centre
#define HS_EDGE_RISE   -0.3f    // 0x8033c190 (0x7a6654 1.1, less 1.4): at 3 m up
#define HS_U_HULL      0.155f   // 0x8033c198 (0x7a6650): the ramp's u at the hull's edge
// Smoothing turns each corner into three.
#define HS_SMOOTH_MAX  (CARSIM_HULL_MAX * 3)
// Ring buffer for hull shadows' vertices and indices. Each takes what it needs (3-5 KB,
// 13 at most); a full frame of cars in both eyes fits well inside it.
#define HS_RING_BYTES  (384 * 1024)

// The shadow grid: 4x4 vertices.
#define GRID          4
#define GRID_VERTS    (GRID * GRID)
// Three strips of three quads, two triangles a quad, two passes.
#define PASS_VERTS    ((GRID - 1) * (GRID - 1) * 6)
#define DRAW_VERTS    (PASS_VERTS * 2)
// Vertex buffer slots, one a draw, reused in turn: enough for the player and a race field
// twice over in both eyes, so the GPU never still reads a slot being rewritten.
#define RING          32

typedef struct {
	float pos[3];
	u8    rgba[4];
	float uv[2];
} ShadowVert;

// Which wheel (FL FR RR RL = 0..3) each grid vertex takes its road plane from when it has
// no road of its own (0x8033c0d4). Rows run from the car's right side to its left,
// columns rear to front.
static const u8 kWheelOf[GRID_VERTS] = {
	2, 2, 1, 1,
	2, 2, 1, 1,
	3, 3, 0, 0,
	3, 3, 0, 0,
};

static void (*s_log)(const char*);
static ShadowVert* s_vbuf;    // RING slots of DRAW_VERTS
static int s_slot;            // next slot
// The hull shadows' ring (HS_RING_BYTES) and its write offset, allocated on first use.
static u8*    s_hbuf;
static size_t s_hoff;
static bool   s_hullLogged;   // the first one drawn is logged, once

static DVLE_s*         s_dvle;   // owned by the shared shader blob (shaders.h)
static shaderProgram_s s_prog;
static int             s_uMvp = -1;
static bool            s_shader;

void carshadow_set_log(void (*sink)(const char*)) { s_log = sink; }

static void slog(const char* m) {
	if (s_log)
		s_log(m);
}

static u32 rd32(const u8* p) {
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

// Sets up the shared particle shader and the vertex ring. Safe to call again.
static bool initShader(void) {
	if (s_shader)
		return true;
	s_dvle = shaders_get(SHADER_PARTICLE);
	if (!s_dvle)
		return false;
	shaderProgramInit(&s_prog);
	shaderProgramSetVsh(&s_prog, s_dvle);
	s_uMvp = shaderInstanceGetUniformLocation(s_prog.vertexShader, "mvp");
	if (s_uMvp < 0) {
		shaderProgramFree(&s_prog);
		s_dvle = NULL;
		return false;
	}
	s_vbuf = (ShadowVert*)linearAlloc(RING * DRAW_VERTS * sizeof(ShadowVert));
	if (!s_vbuf) {
		shaderProgramFree(&s_prog);
		s_dvle = NULL;
		return false;
	}
	s_shader = true;
	return true;
}

static bool isPow2(u32 v) { return v && !(v & (v - 1)); }

// Bytes per texel of the formats the packer writes, 0 for any other.
static u32 texBpp(u32 fmt) {
	switch (fmt) {
	case GPU_A8: case GPU_L8:          return 1;
	case GPU_RGB565: case GPU_RGBA4:   return 2;
	default:                           return 0;
	}
}

// Loads one texture and its mips, which the packer has already tiled. `e` is its header
// entry.
static bool loadTex(C3D_Tex* t, FILE* f, const u8* e, long size) {
	const u32 w = rd32(e), h = rd32(e + 4), fmt = rd32(e + 8), mlvl = rd32(e + 12);
	const u32 off = rd32(e + 16), bytes = rd32(e + 20);
	const u32 bpp = texBpp(fmt);
	if (!bpp || !isPow2(w) || !isPow2(h) || w < 8 || h < 8 || w > 1024 || h > 1024)
		return false;
	if (mlvl > 8 || (w >> mlvl) < 8 || (h >> mlvl) < 8)
		return false;
	const u32 lvl0 = w * h * bpp;
	u32 need = lvl0;
	for (u32 lv = 0, sz = lvl0; lv < mlvl; lv++) {
		sz >>= 2;
		need += sz;
	}
	if (need > bytes || (u64)off + bytes > (u64)size)
		return false;
	u8* buf = (u8*)malloc(need);
	if (!buf)
		return false;
	bool ok = fseek(f, (long)off, SEEK_SET) == 0 && fread(buf, 1, need, f) == need;
	C3D_TexInitParams tp = { (u16)w, (u16)h, (u8)mlvl, (GPU_TEXCOLOR)fmt, GPU_TEX_2D, false };
	if (ok)
		ok = C3D_TexInitWithParams(t, NULL, tp);
	if (ok) {
		const u8* src = buf;
		u32 sz = lvl0;
		for (u32 lv = 0; lv <= mlvl; lv++) {
			C3D_TexLoadImage(t, src, GPU_TEXFACE_2D, (int)lv);
			src += sz;
			sz >>= 2;
		}
		C3D_TexFlush(t);
		C3D_TexSetFilter(t, GPU_LINEAR, GPU_LINEAR);
		if (mlvl)
			C3D_TexSetFilterMipmap(t, GPU_LINEAR);
		C3D_TexSetWrap(t, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
	}
	free(buf);
	return ok;
}

bool carshadow_load(CarShadow* s, const char* path) {
	carshadow_free(s);
	char b[200];
	FILE* f = path ? fopen(path, "rb") : NULL;
	if (!f) {
		snprintf(b, sizeof(b), "shadow: no %s -- the car keeps the blob shadow "
			"(run tools/carshadow_pack.py)", path ? path : "<CAR>.nfss");
		slog(b);
		return false;
	}
	u8 h[NFSS_HDR];
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	bool ok = size >= NFSS_HDR && fread(h, 1, NFSS_HDR, f) == NFSS_HDR &&
	          rd32(h) == NFSS_MAGIC && rd32(h + 4) == NFSS_VERSION &&
	          rd32(h + 8) == CARSHADOW_TEX_COUNT && initShader();
	for (int i = 0; ok && i < CARSHADOW_TEX_COUNT; i++) {
		const u8* e = h + 0x10 + i * NFSS_ENTRY;
		if (!rd32(e + 20))
			continue;   // this car has no such texture
		s->have[i] = loadTex(&s->tex[i], f, e, size);
		s->additive[i] = (rd32(e + 24) & 3) == 2;
		ok = s->have[i];
	}
	fclose(f);
	if (!ok || !s->have[CARSHADOW_TEX_IG]) {
		snprintf(b, sizeof(b), "shadow: %s is not a v%d .nfss with SHADOWIG -- "
			"the car keeps the blob shadow", path, NFSS_VERSION);
		slog(b);
		carshadow_free(s);
		return false;
	}
	// Log whether SHADOWFE is there: without it the frontend draws no shadow at all, as
	// it has no blob shadow to fall back on.
	snprintf(b, sizeof(b), "shadow: %s, SHADOWIG %ux%u%s%s", path,
		(unsigned)s->tex[CARSHADOW_TEX_IG].width, (unsigned)s->tex[CARSHADOW_TEX_IG].height,
		s->have[CARSHADOW_TEX_FE] ? ", SHADOWFE" : ", no SHADOWFE",
		s->have[CARSHADOW_TEX_NEON] ? ", NEON" : ", no NEON");
	slog(b);
	return true;
}

void carshadow_free(CarShadow* s) {
	if (!s)
		return;
	for (int i = 0; i < CARSHADOW_TEX_COUNT; i++)
		if (s->have[i])
			C3D_TexDelete(&s->tex[i]);
	memset(s, 0, sizeof(*s));
}

void carshadow_set_box(CarShadow* s, const float boxMin[3], const float boxMax[3]) {
	memcpy(s->boxMin, boxMin, sizeof(s->boxMin));
	memcpy(s->boxMax, boxMax, sizeof(s->boxMax));
	s->ready = s->have[CARSHADOW_TEX_IG];
}

// Car space to world: p * rot + origin.
static void toWorld(float out[3], const float p[3], const float rot[3][3],
		const float origin[3]) {
	for (int i = 0; i < 3; i++)
		out[i] = p[0] * rot[0][i] + p[1] * rot[1][i] + p[2] * rot[2][i] + origin[i];
}

// Ground height and normal at n points, probed in batches. A miss leaves hit false.
static void elevations(const CarSimWorld* w, const float* xy, int n, float zMax,
		float* z, bool* hit, float* nrm) {
	for (int i = 0; i < n; i += PORT_PROBE_BATCH) {
		const int k = n - i < PORT_PROBE_BATCH ? n - i : PORT_PROBE_BATCH;
		for (int j = 0; j < k; j++)
			hit[i + j] = false;
		w->groundProbe(w->ctx, xy + i * 2, k, zMax, z + i, hit + i, nrm + i * 3, NULL);
	}
}

static int clampChan(int v, int hi) {
	return v <= 0 ? 0 : v > hi ? hi : v;
}

// Writes one vertex; returns the next free one.
static ShadowVert* put(ShadowVert* q, const float p[3], u32 rgba, float u, float v) {
	memcpy(q->pos, p, sizeof(q->pos));
	q->rgba[0] = (u8)rgba;
	q->rgba[1] = (u8)(rgba >> 8);
	q->rgba[2] = (u8)(rgba >> 16);
	q->rgba[3] = (u8)(rgba >> 24);
	q->uv[0] = u;
	q->uv[1] = 1.0f - v;   // the PICA's V runs up the texture
	return q + 1;
}

// Writes the grid's three strips as triangles, skipping one whose two rows missed the
// road at more than SH_STRIP_DROP vertices between them (0x8023b42c).
static ShadowVert* strips(ShadowVert* q, const float v[GRID_VERTS][3],
		const int miss[GRID], u32 rgba) {
	for (int k = 0; k < GRID - 1; k++) {
		if (miss[k] + miss[k + 1] > SH_STRIP_DROP)
			continue;
		for (int c = 0; c < GRID - 1; c++) {
			static const int quad[6][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 },
			                                { 1, 0 }, { 1, 1 }, { 0, 1 } };
			for (int t = 0; t < 6; t++) {
				const int row = k + quad[t][0], col = c + quad[t][1];
				q = put(q, v[row * GRID + col], rgba, (float)col / 3.0f,
					(float)row / 3.0f);
			}
		}
	}
	return q;
}

// Draws `nv` vertices with one texture, blended or additive.
static void drawPass(const C3D_Tex* t, bool additive, ShadowVert* vb, int nv) {
	BufInfo_Init(C3D_GetBufInfo());
	BufInfo_Add(C3D_GetBufInfo(), vb, sizeof(ShadowVert), 3, 0x210);
	if (additive)
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE,
			GPU_SRC_ALPHA, GPU_ONE);
	else
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA,
			GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
	C3D_TexBind(0, (C3D_Tex*)t);
	C3D_DrawArrays(GPU_TRIANGLES, 0, nv);
}

// Sets the state all passes here draw under; endPasses() restores what model3d.c expects.
static void beginPasses(const C3D_Mtx* vp) {
	C3D_BindProgram(&s_prog);
	C3D_AttrInfo* ai = C3D_GetAttrInfo();
	AttrInfo_Init(ai);
	AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 3);           // v0 position
	AttrInfo_AddLoader(ai, 1, GPU_UNSIGNED_BYTE, 4);   // v1 colour
	AttrInfo_AddLoader(ai, 2, GPU_FLOAT, 2);           // v2 texcoord
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_uMvp, vp);

	C3D_CullFace(GPU_CULL_NONE);
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
	// No depth written: the car drawn next covers the middle.
	C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_COLOR);
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
	// Double the colour but not the alpha, as the PC's world pixel shader does; these are
	// the PC's textures.
	C3D_TexEnvScale(env, C3D_RGB, GPU_TEVSCALE_2);
	for (int i = 1; i < 6; i++)
		C3D_TexEnvInit(C3D_GetTexEnv(i));
}

static void endPasses(void) {
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA,
		GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
	C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
	C3D_TexEnvScale(C3D_GetTexEnv(0), C3D_RGB, GPU_TEVSCALE_1);
}

void carshadow_draw(const CarShadow* s, const C3D_Mtx* vp, const CarSimWorld* w,
		const CarSim* sim, u32 neon) {
	if (!s || !s->ready || !s_shader || !w || !w->groundProbe || !sim)
		return;
	const float (*rot)[3] = (const float (*)[3])sim->rot;
	const float* origin = sim->origin;

	// Ground queries: the point under the car's origin, the four wheels, then the grid.
	enum { P_GROUND = 0, P_WHEEL = 1, P_GRID = 5, P_COUNT = P_GRID + GRID_VERTS };
	float xy[P_COUNT * 2], z[P_COUNT], nrm[P_COUNT * 3];
	bool hit[P_COUNT];
	float wpos[4][3];
	xy[0] = origin[0];
	xy[1] = origin[1];
	for (int i = 0; i < 4; i++) {
		toWorld(wpos[i], sim->wheel[i].pos, rot, origin);
		xy[(P_WHEEL + i) * 2] = wpos[i][0];
		xy[(P_WHEEL + i) * 2 + 1] = wpos[i][1];
	}

	// How far the car is off the road, 0 on it to 1 at SH_HEIGHT. The grid spreads with
	// it, so this ground point is asked first.
	elevations(w, xy, 1, origin[2] + PORT_PROBE_CEILING, z, hit, nrm);
	// PORT: the probe can miss off the edge of the loaded world (retail's never does).
	// Treat the car as being on the road then.
	const float gz = hit[0] ? z[0] : origin[2];
	const float gn[3] = { hit[0] ? nrm[0] : 0.0f, hit[0] ? nrm[1] : 0.0f,
	                      hit[0] ? nrm[2] : 1.0f };
	float h = (origin[2] - gz) / SH_HEIGHT;
	h = h < 0.0f ? 0.0f : h > 1.0f ? 1.0f : h;

	// The grid over the car's box, pushed out as the car rises. Rows are y, columns x.
	const float grow = 1.0f + SH_GROW * h;
	const float x0 = s->boxMin[0] * SH_SCALE_X * grow, x1 = s->boxMax[0] * SH_SCALE_X * grow;
	const float y0 = s->boxMin[1] * SH_SCALE_Y * grow, y1 = s->boxMax[1] * SH_SCALE_Y * grow;
	const float dx = (x1 - x0) / 3.0f, dy = (y1 - y0) / 3.0f;
	float v[GRID_VERTS][3];
	for (int i = 0; i < GRID; i++)
		for (int j = 0; j < GRID; j++) {
			const float p[3] = { x0 + (float)j * dx, y0 + (float)i * dy, 0.0f };
			float* o = v[i * GRID + j];
			toWorld(o, p, rot, origin);
			o[2] = origin[2];
			xy[(P_GRID + i * GRID + j) * 2] = o[0];
			xy[(P_GRID + i * GRID + j) * 2 + 1] = o[1];
		}
	elevations(w, xy + P_WHEEL * 2, P_COUNT - P_WHEEL, origin[2] + PORT_PROBE_CEILING,
		z + P_WHEEL, hit + P_WHEEL, nrm + P_WHEEL * 3);

	// Each wheel's ground height and the road's slope there, dz/dx and dz/dy.
	float wz[4], gx[4], gy[4];
	bool wok[4];
	for (int i = 0; i < 4; i++) {
		const float* n = nrm + (P_WHEEL + i) * 3;
		// PORT: skip a wall-steep normal, whose slope would be huge.
		wok[i] = hit[P_WHEEL + i] && n[2] > 0.001f;
		wz[i] = z[P_WHEEL + i];
		gx[i] = wok[i] ? -n[0] / n[2] : 0.0f;
		gy[i] = wok[i] ? -n[1] / n[2] : 0.0f;
	}

	// Drop each vertex onto the road. One with no road uses its wheel's plane. If it still
	// has none, or is too far from the car's ground point or plane, it takes the last good
	// height and counts as a miss for its row (0x8023aa78).
	int miss[GRID] = { 0, 0, 0, 0 };
	float last = origin[2];
	for (int i = 0; i < GRID_VERTS; i++) {
		float* o = v[i];
		bool ok = hit[P_GRID + i];
		o[2] = z[P_GRID + i];
		const int k = kWheelOf[i];
		if (!ok && wok[k]) {
			o[2] = wz[k] + (o[0] - wpos[k][0]) * gx[k] + (o[1] - wpos[k][1]) * gy[k];
			ok = true;
		}
		if (((i ^ (i >> 1)) & 5) == 5)   // 5, 6, 9, 10: the inner four
			o[2] += SH_INNER_LIFT;
		if (ok) {
			const float d = o[2] - gz;
			const float plane = (o[0] - origin[0]) * gn[0] + (o[1] - origin[1]) * gn[1] +
			                    d * gn[2];
			ok = fabsf(d) <= SH_MAX_STEP && fabsf(plane) < SH_MAX_PLANE;
		}
		if (ok) {
			last = o[2];
			o[2] += SH_ROAD_LIFT;
		} else {
			o[2] = last + SH_ROAD_LIFT;
			miss[i / GRID]++;
		}
	}

	// Fade with the car's tilt and height. The glow only shows while the car is the right
	// way up.
	const float up = rot[2][2];
	const float fade = 1.0f - h;
	const float shade = fabsf(up) * fade;
	const float glow = (up < 0.0f ? 0.0f : up > 1.0f ? 1.0f : up) * fade;
	const u32 shadow = ((u32)clampChan((int)(SH_ALPHA * shade * SH_ALPHA_MUL), SH_CHAN_MAX)
	                    << 24) | 0x808080u;
	// The underglow's colour, its alpha faded and multiplied up.
	int ga = (int)((float)(neon >> 24) * glow) * SH_GLOW_MUL;
	ga = ga > 0xFF ? 0xFF : ga;
	const u32 light = (neon & 0xFFFFFFu) | ((u32)ga << 24);

	ShadowVert* const vb = s_vbuf + s_slot * DRAW_VERTS;
	ShadowVert* q = vb;
	int n0 = 0, n1 = 0;
	if (shadow >> 24) {
		q = strips(q, (const float (*)[3])v, miss, shadow);
		n0 = (int)(q - vb);
	}
	if (ga && s->have[CARSHADOW_TEX_NEON]) {
		q = strips(q, (const float (*)[3])v, miss, light);
		n1 = (int)(q - vb) - n0;
	}
	if (!n0 && !n1)
		return;
	GSPGPU_FlushDataCache(vb, (u32)(n0 + n1) * sizeof(ShadowVert));
	s_slot = (s_slot + 1) % RING;

	beginPasses(vp);
	if (n0)
		drawPass(&s->tex[CARSHADOW_TEX_IG], s->additive[CARSHADOW_TEX_IG], vb, n0);
	if (n1)
		drawPass(&s->tex[CARSHADOW_TEX_NEON], s->additive[CARSHADOW_TEX_NEON], vb + n0, n1);
	endPasses();
}

void carshadow_draw_fe(const CarShadow* s, const C3D_Mtx* vp, const float pos[3],
		float yaw, u32 neon)
{
	if (!s || !s->ready || !s_shader || !s->have[CARSHADOW_TEX_FE] || !pos)
		return;

	// The same grid with the frontend's scales. The car stands on the floor, so there is
	// no height to grow or fade it by.
	const float x0 = s->boxMin[0] * SH_FE_SCALE_X, x1 = s->boxMax[0] * SH_FE_SCALE_X;
	const float y0 = s->boxMin[1] * SH_FE_SCALE_Y, y1 = s->boxMax[1] * SH_FE_SCALE_Y;
	const float dx = (x1 - x0) / 3.0f, dy = (y1 - y0) / 3.0f;
	// Rows are the car's y, columns its x, turned by the yaw.
	const float cy = cosf(yaw), sy = sinf(yaw);
	const float z = pos[2] + SH_FE_LIFT;

	// Every vertex lies on one plane; the inner four have no lift here.
	float v[GRID_VERTS][3];
	for (int i = 0; i < GRID; i++)
		for (int j = 0; j < GRID; j++) {
			const float px = x0 + (float)j * dx, py = y0 + (float)i * dy;
			float* o = v[i * GRID + j];
			o[0] = pos[0] + px * cy - py * sy;
			o[1] = pos[1] + px * sy + py * cy;
			o[2] = z;
		}

	// No road was probed, so no strip is skipped.
	static const int kNoMiss[GRID] = { 0, 0, 0, 0 };
	const u32 rgba = ((u32)clampChan(SH_FE_ALPHA * SH_ALPHA_MUL, SH_CHAN_MAX) << 24) |
	                 0x808080u;
	// The glow over it, as in the world but unfaded.
	int ga = (int)(neon >> 24) * SH_GLOW_MUL;
	ga = ga > 0xFF ? 0xFF : ga;
	const u32 light = (neon & 0xFFFFFFu) | ((u32)ga << 24);

	ShadowVert* const vb = s_vbuf + s_slot * DRAW_VERTS;
	ShadowVert* q = strips(vb, (const float (*)[3])v, kNoMiss, rgba);
	const int n0 = (int)(q - vb);
	int n1 = 0;
	if (ga && s->have[CARSHADOW_TEX_NEON]) {
		q = strips(q, (const float (*)[3])v, kNoMiss, light);
		n1 = (int)(q - vb) - n0;
	}
	if (!n0 && !n1)
		return;
	GSPGPU_FlushDataCache(vb, (u32)(n0 + n1) * sizeof(ShadowVert));
	s_slot = (s_slot + 1) % RING;

	beginPasses(vp);
	if (n0)
		drawPass(&s->tex[CARSHADOW_TEX_FE], s->additive[CARSHADOW_TEX_FE], vb, n0);
	if (n1)
		drawPass(&s->tex[CARSHADOW_TEX_NEON], s->additive[CARSHADOW_TEX_NEON], vb + n0, n1);
	endPasses();
}

void carshadow_draw_tiremask(const C3D_Tex* tex, const Tex3DS_SubTexture* sub,
		const C3D_Mtx* vp, const float (*rim)[16], int rims, float inches,
		const float rot[3][3], const float origin[3], const float fwd[3])
{
	if (!tex || !sub || !rim || rims <= 0 || !initShader())
		return;
	const float h = inches * TM_INCH * TM_GROW;
	const float a = (float)TM_TURN * (2.0f * (float)M_PI / 65536.0f);
	const float ca = cosf(a), sa = sinf(a);
	// The disc's four corners.
	static const float kCorner[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
	static const u8 kTri[6] = { 0, 1, 2, 0, 2, 3 };
	// 0x80 is full colour, as the TEV doubles it; alpha is not doubled.
	const u32 rgba = 0xFF808080u;

	ShadowVert* const vb = s_vbuf + s_slot * DRAW_VERTS;
	ShadowVert* q = vb;
	for (int k = 0; k < rims && k < 4; k++) {
		const float* m = rim[k];
		// Only draw the disc on a wheel whose inner side faces the camera, i.e. a far-side
		// wheel seen under the car: the rim's local +y runs inboard and must point against
		// the view direction (TireFace, 0x802376c0).
		float ax[3];
		for (int c = 0; c < 3; c++)
			ax[c] = m[4] * rot[0][c] + m[5] * rot[1][c] + m[6] * rot[2][c];
		if (fwd && ax[0] * fwd[0] + ax[1] * fwd[1] + ax[2] * fwd[2] >= 0.0f)
			continue;
		float p[4][3];
		for (int i = 0; i < 4; i++) {
			const float x = kCorner[i][0] * h, z = kCorner[i][1] * h;
			const float l[3] = { x * ca + z * sa, TM_INSET, z * ca - x * sa };
			float cp[3];
			for (int c = 0; c < 3; c++)
				cp[c] = l[0] * m[c] + l[1] * m[4 + c] + l[2] * m[8 + c] + m[12 + c];
			toWorld(p[i], cp, rot, origin);
		}
		for (int t = 0; t < 6; t++) {
			const int i = kTri[t];
			// UV (0,0) (1,0) (1,1) (0,1) onto the decoded image; put()
			// turns the V back.
			const float u = sub->left + (kCorner[i][0] > 0.0f ? sub->right - sub->left : 0.0f);
			const float v = sub->top + (kCorner[i][1] > 0.0f ? sub->bottom - sub->top : 0.0f);
			q = put(q, p[i], rgba, u, 1.0f - v);
		}
	}
	const int n = (int)(q - vb);
	if (!n)
		return;
	GSPGPU_FlushDataCache(vb, (u32)n * sizeof(ShadowVert));
	s_slot = (s_slot + 1) % RING;

	beginPasses(vp);
	// TIREMASK is alpha tested, not blended, and writes depth.
	C3D_AlphaTest(true, GPU_GREATER, TM_ALPHA_REF);
	C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
	BufInfo_Init(C3D_GetBufInfo());
	BufInfo_Add(C3D_GetBufInfo(), vb, sizeof(ShadowVert), 3, 0x210);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	C3D_TexBind(0, (C3D_Tex*)tex);
	C3D_DrawArrays(GPU_TRIANGLES, 0, n);
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
	endPasses();
}

void carshadow_draw_quads(const C3D_Tex* tex, const Tex3DS_SubTexture* sub,
		const C3D_Mtx* vp, const float (*quad)[4][3], int n)
{
	if (!tex || !sub || !quad || n <= 0 || !initShader())
		return;
	static const u8 kTri[6] = { 0, 1, 2, 0, 2, 3 };
	static const float kUV[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
	// 0x80 is full colour, as the TEV doubles it.
	const u32 rgba = 0xFF808080u;
	beginPasses(vp);
	// A slot holds DRAW_VERTS: so many quads a draw.
	const int per = DRAW_VERTS / 6;
	for (int at = 0; at < n; at += per) {
		const int cnt = n - at < per ? n - at : per;
		ShadowVert* const vb = s_vbuf + s_slot * DRAW_VERTS;
		ShadowVert* q = vb;
		for (int i = 0; i < cnt; i++)
			for (int t = 0; t < 6; t++) {
				const int k = kTri[t];
				const float u = sub->left + kUV[k][0] * (sub->right - sub->left);
				const float v = sub->top + kUV[k][1] * (sub->bottom - sub->top);
				q = put(q, quad[at + i][k], rgba, u, 1.0f - v);
			}
		const int nv = (int)(q - vb);
		GSPGPU_FlushDataCache(vb, (u32)nv * sizeof(ShadowVert));
		s_slot = (s_slot + 1) % RING;
		drawPass(tex, false, vb, nv);
	}
	endPasses();
}

// ---------------------------------------------------------------------------
// The hull shadow (CarRenderInfo::Render 0x80239de4..0x8023a710, SPEED2.EXE 0x62193B..
// 0x622103).

// Direction from the light to a car at `o`, into L. The light is a point HS_LIGHT_Z over
// the world's origin; one lower than HS_LIGHT_MIN is raised to it, sharing the level part
// out by |x| + |y| as retail does. Returns 1/L.z, 0 for a level light (sh_Setup,
// 0x80236730).
static float hullLight(const float o[3], float L[3]) {
	L[0] = o[0];
	L[1] = o[1];
	L[2] = o[2] - HS_LIGHT_Z;
	const float r = sqrtf(L[0] * L[0] + L[1] * L[1]);
	const float eMin = (float)HS_LIGHT_MIN * (2.0f * (float)M_PI / 65536.0f);
	// bATan(r, -z) is an unsigned bAngle: a car over the light reads as far
	// past the limit, not under it.
	if (r > 0.0f && L[2] <= 0.0f && atan2f(-L[2], r) < eMin) {
		const float len = sqrtf(r * r + L[2] * L[2]);
		const float k = len * cosf(eMin) / (fabsf(L[0]) + fabsf(L[1]));
		L[2] = -len * sinf(eMin);
		L[0] *= k;
		L[1] *= k;
	}
	return L[2] != 0.0f ? 1.0f / L[2] : 0.0f;
}

// 2D convex hull by monotone chain (Ken Clarkson's ch2d, which retail carries, 0x80236180).
// The two comparators sort by x, then by y the other way round, forward and reversed.
static int hullCmpl(const void* a, const void* b) {
	const float* p = *(const float* const*)a;
	const float* q = *(const float* const*)b;
	float v = p[0] - q[0];
	if (v > 0.0f) return 1;
	if (v < 0.0f) return -1;
	v = q[1] - p[1];
	if (v > 0.0f) return 1;
	if (v < 0.0f) return -1;
	return 0;
}

static int hullCmph(const void* a, const void* b) { return hullCmpl(b, a); }

// Sorts V and moves one half of the hull to its front; returns the last corner's index.
static int makeChain(const float** V, int n, int (*cmp)(const void*, const void*)) {
	qsort(V, (size_t)n, sizeof(*V), cmp);
	int s = 1;
	for (int i = 2; i < n; i++) {
		int j = s;
		for (; j >= 1; j--) {
			const float* a = V[i];
			const float* b = V[j];
			const float* c = V[j - 1];
			if ((a[0] - b[0]) * (c[1] - b[1]) - (a[1] - b[1]) * (c[0] - b[0]) > 0.0f)
				break;
		}
		s = j + 1;
		const float* t = V[s];
		V[s] = V[i];
		V[i] = t;
	}
	return s;
}

// Leaves the hull's corners in order at the front of P and returns how many. P needs room
// for n + 1 pointers.
static int ch2d(const float** P, int n) {
	const int u = makeChain(P, n, hullCmpl);
	P[n] = P[0];
	return u + makeChain(P + u, n - u + 1, hullCmph);
}

void carshadow_draw_hull(const C3D_Tex* ramp, const Tex3DS_SubTexture* sub,
		const C3D_Mtx* vp, const CarSimWorld* w, const CarSim* sim, int lod, float lodFade)
{
	if (!ramp || !sub || !vp || !sim || !w || !w->groundProbe || lod < 0 || lod > 2 ||
	    !initShader())
		return;
	if (!s_hbuf) {
		s_hbuf = (u8*)linearAlloc(HS_RING_BYTES);
		if (!s_hbuf)
			return;
	}
	const float (*rot)[3] = (const float (*)[3])sim->rot;
	const float* origin = sim->origin;

	// The ground under the car, and h, how far the car is off it (as carshadow_draw()).
	float z0, n0[3];
	bool hit0;
	elevations(w, origin, 1, origin[2] + PORT_PROBE_CEILING, &z0, &hit0, n0);
	// PORT: a miss off the edge of the loaded world reads as on the road.
	const float gz = hit0 ? z0 : origin[2];
	const float gn[3] = { hit0 ? n0[0] : 0.0f, hit0 ? n0[1] : 0.0f, hit0 ? n0[2] : 1.0f };
	float h = (origin[2] - gz) / SH_HEIGHT;
	h = h < 0.0f ? 0.0f : h > 1.0f ? 1.0f : h;

	// Cast every point of the car's collision body along the light down to the origin's
	// height, then take the convex hull. The points are relative to the centre of gravity
	// but go through the body's matrix unadjusted, as in retail.
	float L[3];
	const float oneOverZ = hullLight(origin, L);
	int np = carsim_body_point_count(sim);
	np = np > CARSIM_HULL_MAX ? CARSIM_HULL_MAX : np;
	if (np < 3)
		return;
	float pt[CARSIM_HULL_MAX][2];
	const float* P[CARSIM_HULL_MAX + 1];
	for (int k = 0; k < np; k++) {
		float p[3], q[3];
		carsim_body_point(sim, k, p);
		p[2] += HS_POINT_LIFT;
		toWorld(q, p, rot, origin);
		const float t = -(q[2] - origin[2]) * oneOverZ;
		pt[k][0] = q[0] + t * L[0];
		pt[k][1] = q[1] + t * L[1];
		P[k] = pt[k];
	}
	const int nh = ch2d(P, np);

	// Drop each corner onto the road. One with no road, or too far from the car's ground
	// point or plane, is left out. At the lowest detail the first corner's height serves
	// for all (convex_hull, 0x802361e8).
	float xy[CARSIM_HULL_MAX * 2], ez[CARSIM_HULL_MAX], en[CARSIM_HULL_MAX * 3];
	bool eh[CARSIM_HULL_MAX];
	for (int i = 0; i < nh; i++) {
		xy[i * 2] = P[i][0];
		xy[i * 2 + 1] = P[i][1];
	}
	const bool one = lod > 1;
	elevations(w, xy, one ? 1 : nh, origin[2] + PORT_PROBE_CEILING, ez, eh, en);
	float hv[CARSIM_HULL_MAX][3];
	int m = 0;
	for (int i = 0; i < nh; i++) {
		const int e = one ? 0 : i;
		const float z = ez[e] + HS_ROAD_LIFT;
		if (!eh[e] || fabsf(z - (gz + HS_ROAD_LIFT)) > HS_MAX_STEP)
			continue;
		const float plane = (z - gz) * gn[2] + (P[i][0] - origin[0]) * gn[0] +
		                    (P[i][1] - origin[1]) * gn[1];
		if (fabsf(plane) >= HS_MAX_PLANE)
			continue;
		hv[m][0] = P[i][0];
		hv[m][1] = P[i][1];
		hv[m][2] = z;
		m++;
	}
	if (m < 1)
		return;

	// Round each corner by making it three: part way back along the edge before it, part
	// way along the one after, and one between them set in (smooth_shadow_corners,
	// 0x80236510). Retail does this at every level of detail.
	float sv[HS_SMOOTH_MAX][3];
	float prev[3];
	for (int c = 0; c < 3; c++)
		prev[c] = (hv[0][c] - hv[m - 1][c]) * HS_CORNER;
	for (int i = 0; i < m; i++) {
		const int j = i + 1 == m ? 0 : i + 1;
		for (int c = 0; c < 3; c++) {
			const float cur = (hv[j][c] - hv[i][c]) * HS_CORNER;
			sv[i * 3][c] = hv[i][c] - prev[c];
			sv[i * 3 + 1][c] = hv[i][c] + (cur - prev[c]) * HS_CORNER;
			sv[i * 3 + 2][c] = hv[i][c] + cur;
			prev[c] = cur;
		}
	}
	const int n = m * 3;

	// The centre (half way from the first corner to the middle one), the rim's reach,
	// smaller as the car rises, and the alpha: gone at SH_HEIGHT, and at lod 2 faded
	// further by `lodFade`.
	float C[3];
	for (int c = 0; c < 3; c++)
		C[c] = (sv[0][c] + sv[n / 2][c]) * 0.5f;
	const float edge = HS_EDGE + HS_EDGE_RISE * h;
	float a = HS_ALPHA - HS_ALPHA * h;
	if (lod == 2)
		a *= lodFade;
	const u32 rgba = ((u32)clampChan((int)a, SH_CHAN_MAX) << 24) | 0x808080u;
	if (!(rgba >> 24))
		return;
	if (!s_hullLogged) {
		s_hullLogged = true;
		char b[160];
		snprintf(b, sizeof(b), "shadow: hull shadow, %d points, %d corners, %d on the road, "
			"%d smoothed; h %.2f, alpha %d, lod %d", np, nh, m, n, (double)h,
			(int)(rgba >> 24), lod);
		slog(b);
	}

	const int nv = 1 + n * 2, ni = n * 9;
	const size_t vbytes = ((size_t)nv * sizeof(ShadowVert) + 15) & ~(size_t)15;
	const size_t need = vbytes + (((size_t)ni * sizeof(u16) + 15) & ~(size_t)15);
	if (s_hoff + need > HS_RING_BYTES)
		s_hoff = 0;
	ShadowVert* const vb = (ShadowVert*)(s_hbuf + s_hoff);
	u16* const ib = (u16*)(s_hbuf + s_hoff + vbytes);
	s_hoff += need;

	// The ramp texture's u runs from the centre (0) through the hull's edge (HS_U_HULL) to
	// the rim (1), all on its first row. The rim is the corners pushed out from the centre
	// in plan, at the corners' heights.
	const float u0 = sub->left, du = sub->right - sub->left;
	const float v0 = 1.0f - sub->top;
	ShadowVert* q = put(vb, C, rgba, u0, v0);
	for (int i = 0; i < n; i++)
		q = put(q, sv[i], rgba, u0 + HS_U_HULL * du, v0);
	for (int i = 0; i < n; i++) {
		const float o[3] = { C[0] + (sv[i][0] - C[0]) * edge,
		                     C[1] + (sv[i][1] - C[1]) * edge, sv[i][2] };
		q = put(q, o, rgba, u0 + du, v0);
	}
	// A triangle from the centre to each pair of neighbouring corners, and a quad from
	// that pair out to the rim.
	u16* k = ib;
	for (int i = 0; i < n; i++) {
		const u16 v1 = (u16)(1 + i), v2 = (u16)(1 + (i + 1) % n);
		*k++ = 0;
		*k++ = v1;
		*k++ = v2;
		*k++ = v1;
		*k++ = (u16)(v1 + n);
		*k++ = v2;
		*k++ = v2;
		*k++ = (u16)(v1 + n);
		*k++ = (u16)(v2 + n);
	}
	GSPGPU_FlushDataCache(vb, (u32)need);

	beginPasses(vp);
	BufInfo_Init(C3D_GetBufInfo());
	BufInfo_Add(C3D_GetBufInfo(), vb, sizeof(ShadowVert), 3, 0x210);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA,
		GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
	C3D_TexBind(0, (C3D_Tex*)ramp);
	C3D_DrawElements(GPU_TRIANGLES, ni, C3D_UNSIGNED_SHORT, ib);
	endPasses();
}
