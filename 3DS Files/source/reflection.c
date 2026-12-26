// The wet road's reflection capture and its blur. See reflection.h. FUN_* names are
// SPEED2.EXE's, the others Speed.elf's.
#include "reflection.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shaders.h"
#include "model3d.h"

// The capture's size: about half the top screen's 240x400 framebuffer, rounded to powers
// of two, in the same orientation (x along the 240 side).
#define REFL_W 128
#define REFL_H 256

// The blur's tap weights out of 255, as in fe_post.c.
#define BLUR_1    85    // 1/3, at -1 and +1
#define BLUR_3A   43    // 1/6, at -3 ...
#define BLUR_3B   42    // ... and +3: the four make 255

// The clear quad's vertex; envmap.v.pica's layout.
typedef struct {
	float x, y;   // clip space
	float s, t;   // unused here
	float a;
} ReflVert;

// The blur quad's vertex; post.v.pica's layout.
typedef struct {
	float x, y;   // clip space
	float u, v;   // 0..1 across the target
} PostVert;

struct Reflection {
	C3D_Tex           tex;        // the capture
	C3D_RenderTarget* target;
	DVLE_s*           dvle;       // owned by the shared shader blob (shaders.h)
	shaderProgram_s   prog;
	ReflVert*         quad;
	// The blur: a second target, the capture seen as a plain 2D texture, and the
	// filter's program.
	bool              blurReady;
	C3D_Tex           tmp;
	C3D_RenderTarget* tmpTarget;
	C3D_Tex           texView;   // tex's memory; owns nothing
	DVLE_s*           postDvle;   // owned by the shared shader blob (shaders.h)
	shaderProgram_s   postProg;
	int               uMap[3];
	PostVert*         postQuad;
};

void reflection_destroy(Reflection* r)
{
	if (!r)
		return;
	if (r->target)
		C3D_RenderTargetDelete(r->target);
	if (r->tex.data)
		C3D_TexDelete(&r->tex);
	if (r->quad)
		linearFree(r->quad);
	if (r->dvle) {
		shaderProgramFree(&r->prog);
	}
	if (r->tmpTarget)
		C3D_RenderTargetDelete(r->tmpTarget);
	if (r->tmp.data)
		C3D_TexDelete(&r->tmp);
	if (r->postQuad)
		linearFree(r->postQuad);
	if (r->postDvle) {
		shaderProgramFree(&r->postProg);
	}
	free(r);
}

static void say(void (*log)(const char*), const char* what)
{
	if (!log)
		return;
	char b[200];
	snprintf(b, sizeof(b), "reflection: %s", what);
	log(b);
}

// Makes what reflection level 3 needs for its blur. If anything is missing, blurReady stays
// false and level 3 draws as level 2 (retail FUN_005BA060).
static void blurCreate(Reflection* r, void (*log)(const char*))
{
	const C3D_TexInitParams tp = { REFL_W, REFL_H, 0, GPU_RGB565, GPU_TEX_2D, true };
	if (!C3D_TexInitWithParams(&r->tmp, NULL, tp)) {
		say(log, "no VRAM for level 3's blur -- drawn as level 2");
		return;
	}
	C3D_TexSetFilter(&r->tmp, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(&r->tmp, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
	// No depth: the filter tests none.
	r->tmpTarget = C3D_RenderTargetCreateFromTex(&r->tmp, GPU_TEXFACE_2D, 0, -1);
	if (!r->tmpTarget) {
		say(log, "no VRAM for level 3's blur -- drawn as level 2");
		return;
	}
	// The capture itself is a GPU_TEX_PROJECTION texture for the wet road; the filter
	// needs a flat view of the same memory. PORT: clamped to its edge, where the PC sets
	// no address mode.
	r->texView = r->tex;
	r->texView.param = GPU_TEXTURE_MODE(GPU_TEX_2D);
	C3D_TexSetFilter(&r->texView, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(&r->texView, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

	r->postDvle = shaders_get(SHADER_POST);
	if (!r->postDvle) {
		say(log, "the filter's shader would not load -- level 3 drawn as level 2");
		return;
	}
	shaderProgramInit(&r->postProg);
	shaderProgramSetVsh(&r->postProg, r->postDvle);
	r->uMap[0] = shaderInstanceGetUniformLocation(r->postProg.vertexShader, "map0");
	r->uMap[1] = shaderInstanceGetUniformLocation(r->postProg.vertexShader, "map1");
	r->uMap[2] = shaderInstanceGetUniformLocation(r->postProg.vertexShader, "map2");
	r->postQuad = (PostVert*)linearAlloc(sizeof(PostVert) * 4);
	if (!r->postQuad) {
		say(log, "no linear memory for the filter -- level 3 drawn as level 2");
		return;
	}
	static const PostVert kQuad[4] = {
		{ -1.0f, -1.0f, 0.0f, 0.0f }, { 1.0f, -1.0f, 1.0f, 0.0f },
		{ -1.0f,  1.0f, 0.0f, 1.0f }, { 1.0f,  1.0f, 1.0f, 1.0f },
	};
	memcpy(r->postQuad, kQuad, sizeof(kQuad));
	GSPGPU_FlushDataCache(r->postQuad, sizeof(kQuad));
	r->blurReady = true;
}

Reflection* reflection_create(void (*log)(const char*))
{
	Reflection* r = (Reflection*)calloc(1, sizeof(Reflection));
	if (!r) {
		say(log, "no memory -- the road is drawn dry");
		return NULL;
	}
	const u32 vram0 = vramSpaceFree();
	// GPU_TEX_PROJECTION: scenerf.v.pica passes texture unit 0 (s w, t w, w).
	const C3D_TexInitParams tp = { REFL_W, REFL_H, 0, GPU_RGB565, GPU_TEX_PROJECTION, true };
	bool ok = C3D_TexInitWithParams(&r->tex, NULL, tp);
	if (ok) {
		C3D_TexSetFilter(&r->tex, GPU_LINEAR, GPU_LINEAR);
		reflection_set_edge_clamp(r, false);
		r->target = C3D_RenderTargetCreateFromTex(&r->tex, GPU_TEXFACE_2D, 0,
			GPU_RB_DEPTH24_STENCIL8);
		ok = r->target != NULL;
	}
	if (!ok) {
		say(log, "no VRAM for the capture -- the road is drawn dry");
		reflection_destroy(r);
		return NULL;
	}
	r->dvle = shaders_get(SHADER_ENVMAP);
	if (!r->dvle) {
		say(log, "shader would not load -- the road is drawn dry");
		reflection_destroy(r);
		return NULL;
	}
	shaderProgramInit(&r->prog);
	shaderProgramSetVsh(&r->prog, r->dvle);
	r->quad = (ReflVert*)linearAlloc(sizeof(ReflVert) * 4);
	if (!r->quad) {
		say(log, "no linear memory -- the road is drawn dry");
		reflection_destroy(r);
		return NULL;
	}
	static const ReflVert kQuad[4] = {
		{ -1.0f, -1.0f, 0, 0, 0 }, { 1.0f, -1.0f, 0, 0, 0 },
		{ -1.0f,  1.0f, 0, 0, 0 }, { 1.0f,  1.0f, 0, 0, 0 },
	};
	memcpy(r->quad, kQuad, sizeof(kQuad));
	GSPGPU_FlushDataCache(r->quad, sizeof(kQuad));
	blurCreate(r, log);
	if (log) {
		char b[160];
		snprintf(b, sizeof(b), "reflection: %dx%d capture%s, %lu KB VRAM (%lu KB left)",
			REFL_W, REFL_H, r->blurReady ? " and its blur target" : "",
			(unsigned long)((vram0 - vramSpaceFree()) >> 10),
			(unsigned long)(vramSpaceFree() >> 10));
		log(b);
	}
	return r;
}

// The clear is drawn as a quad, colour 0 and far depth, because real hardware can hang on
// GX memory fills here; see envClear() in envmap.c.
//
// PORT: black, which adds nothing to the road where nothing is reflected. No fog in the
// capture either: the road it lands on is fogged in the main view, so it fades with it.
void reflection_begin(Reflection* r)
{
	if (!r)
		return;
	C3D_FrameDrawOn(r->target);
	C3D_BindProgram(&r->prog);
	C3D_AttrInfo* ai = C3D_GetAttrInfo();
	AttrInfo_Init(ai);
	AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 2);
	AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 3);
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, r->quad, sizeof(ReflVert), 2, 0x10);
	C3D_CullFace(GPU_CULL_NONE);
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	C3D_DepthTest(true, GPU_ALWAYS, GPU_WRITE_ALL);
	C3D_DepthMap(true, 0.0f, 0.0f);
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_CONSTANT, GPU_CONSTANT, GPU_CONSTANT);
	C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
	C3D_TexEnvColor(env, 0);
	for (int i = 1; i < 6; i++)
		C3D_TexEnvInit(C3D_GetTexEnv(i));
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
	C3D_DepthMap(true, -1.0f, 0.0f);
	C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
}

const C3D_Tex* reflection_texture(const Reflection* r)
{
	return r ? &r->tex : NULL;
}

// Sets TEV stage `id` to `func` over (a, b, c) for the colour, with a constant of
// `grey`/255 and an opaque alpha.
static void stage(int id, GPU_COMBINEFUNC func, GPU_TEVSRC a, GPU_TEVSRC b, GPU_TEVSRC c,
	u8 grey)
{
	C3D_TexEnv* env = C3D_GetTexEnv(id);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_RGB, a, b, c);
	C3D_TexEnvFunc(env, C3D_RGB, func);
	C3D_TexEnvSrc(env, C3D_Alpha, GPU_CONSTANT, GPU_CONSTANT, GPU_CONSTANT);
	C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
	C3D_TexEnvColor(env, 0xFF000000u | grey * 0x010101u);
}

// Points texture unit `unit` at the source shifted by `n` taps of (ds, dt).
static void tapAt(const Reflection* r, int unit, float n, float ds, float dt)
{
	C3D_FVUnifSet(GPU_VERTEX_SHADER, r->uMap[unit], 1.0f, 1.0f, n * ds, n * dt);
}

// Blurs `src` into `dst` along (ds, dt) (FUN_005C5F70). There are only three texture
// units, so it takes two draws: taps -3, -1 and +1, then +3 added over them.
static void blurPass(Reflection* r, C3D_RenderTarget* dst, C3D_Tex* src, float ds, float dt)
{
	C3D_FrameDrawOn(dst);
	C3D_BindProgram(&r->postProg);
	C3D_AttrInfo* ai = C3D_GetAttrInfo();
	AttrInfo_Init(ai);
	AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 2);
	AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 2);
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, r->postQuad, sizeof(PostVert), 2, 0x10);
	C3D_CullFace(GPU_CULL_NONE);
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
	C3D_DepthMap(true, 0.0f, 0.0f);
	// Keep the capture's depth: the lights drawn into it afterwards test against it.
	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	C3D_ProcTexBind(0, NULL);
	for (int i = 1; i < 6; i++)
		C3D_TexEnvInit(C3D_GetTexEnv(i));
	for (int i = 0; i < 3; i++)
		C3D_TexBind(i, src);
	tapAt(r, 0, -3.0f, ds, dt);
	tapAt(r, 1, -1.0f, ds, dt);
	tapAt(r, 2, 1.0f, ds, dt);
	stage(0, GPU_MODULATE, GPU_TEXTURE1, GPU_CONSTANT, GPU_PRIMARY_COLOR, BLUR_1);
	stage(1, GPU_MULTIPLY_ADD, GPU_TEXTURE2, GPU_CONSTANT, GPU_PREVIOUS, BLUR_1);
	stage(2, GPU_MULTIPLY_ADD, GPU_TEXTURE0, GPU_CONSTANT, GPU_PREVIOUS, BLUR_3A);
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
	tapAt(r, 0, 3.0f, ds, dt);
	stage(0, GPU_MODULATE, GPU_TEXTURE0, GPU_CONSTANT, GPU_PRIMARY_COLOR, BLUR_3B);
	C3D_TexEnvInit(C3D_GetTexEnv(1));
	C3D_TexEnvInit(C3D_GetTexEnv(2));
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ONE, GPU_ONE, GPU_ZERO);
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
}

// The taps are texels of the PC's 320x240 capture (FUN_005C7E40). One is 1/320 of the
// screen's width, or 1.25 of the panel's 400 pixels: 1/320 of the capture's t, and
// 1.25/240 of its s.
bool reflection_blur(Reflection* r)
{
	if (!r || !r->blurReady)
		return false;
	blurPass(r, r->tmpTarget, &r->texView, 0.0f, 1.0f / 320.0f);
	blurPass(r, r->target, &r->tmp, 1.25f / 240.0f, 0.0f);
	// Restore the world's state, with the capture still bound, and turn texture units 1
	// and 2 off (see model3d.h).
	C3D_DepthMap(true, -1.0f, 0.0f);
	C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
		GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
	C3D_TexEnvInit(C3D_GetTexEnv(0));
	model3d_tex_unit_off(1, &r->tmp);
	model3d_tex_unit_off(2, &r->tmp);
	return true;
}

// PORT: the default is a black border. A projection that goes out of range would otherwise
// read one edge texel everywhere and tint the whole street; with a black border such reads
// add nothing. Normal reads stay inside, so only the outermost half texel changes.
void reflection_set_edge_clamp(Reflection* r, bool edge)
{
	if (!r)
		return;
	const GPU_TEXTURE_WRAP_PARAM w = edge ? GPU_CLAMP_TO_EDGE : GPU_CLAMP_TO_BORDER;
	C3D_TexSetWrap(&r->tex, w, w);
	r->tex.border = 0;
}

// Index of a capture texel (x along its 128 side, y down its 256 rows) in the GPU's
// tiling: 8x8 tiles row by row, Morton order inside each.
static u32 tiledAt(u32 x, u32 y)
{
	u32 m = 0;
	for (int i = 0; i < 3; i++)
		m |= (((x >> i) & 1u) << (2 * i)) | (((y >> i) & 1u) << (2 * i + 1));
	return ((y >> 3) * (REFL_W >> 3) + (x >> 3)) * 64u + m;
}

// RGB565 to three 0..255 channels.
static void rgbOf(u16 p, u32 out[3])
{
	out[0] = ((p >> 11) & 0x1Fu) * 255u / 31u;
	out[1] = ((p >> 5) & 0x3Fu) * 255u / 63u;
	out[2] = (p & 0x1Fu) * 255u / 31u;
}

bool reflection_probe(const Reflection* r, const char* bmpPath, char* stats, int statsSize)
{
	if (stats && statsSize > 0)
		stats[0] = 0;
	if (!r || !r->tex.data)
		return false;
	const u32 size = REFL_W * REFL_H * 2;
	u16* px = (u16*)linearAlloc(size);
	if (!px)
		return false;
	// Copy the capture out of VRAM. The split must flush: the copy submits the draws so
	// far without flushing them, and a real 3DS can then read the command list before the
	// cache is written back.
	C3D_FrameSplit(GX_CMDLIST_FLUSH);
	C3D_SyncTextureCopy((u32*)r->tex.data, 0, (u32*)px, 0, size, 8);
	GSPGPU_InvalidateDataCache(px, size);

	u64 sum[3] = { 0, 0, 0 };
	u32 hi[3] = { 0, 0, 0 };
	u32 lit = 0;
	for (u32 i = 0; i < REFL_W * REFL_H; i++) {
		u32 c[3];
		rgbOf(px[i], c);
		for (int k = 0; k < 3; k++) {
			sum[k] += c[k];
			if (c[k] > hi[k])
				hi[k] = c[k];
		}
		if (c[0] > 8 || c[1] > 8 || c[2] > 8)
			lit++;
	}
	static const u16 kAt[5][2] = {
		{ 0, 0 }, { REFL_W - 1, 0 }, { 0, REFL_H - 1 }, { REFL_W - 1, REFL_H - 1 },
		{ REFL_W / 2, REFL_H / 2 },
	};
	u32 at[5][3];
	for (int k = 0; k < 5; k++)
		rgbOf(px[tiledAt(kAt[k][0], kAt[k][1])], at[k]);
	const u32 n = REFL_W * REFL_H;
	if (stats && statsSize > 0)
		snprintf(stats, (size_t)statsSize, "capture mean %lu,%lu,%lu max %lu,%lu,%lu lit %lu%%, "
			"corners %lu,%lu,%lu %lu,%lu,%lu %lu,%lu,%lu %lu,%lu,%lu centre %lu,%lu,%lu",
			(unsigned long)(sum[0] / n), (unsigned long)(sum[1] / n), (unsigned long)(sum[2] / n),
			(unsigned long)hi[0], (unsigned long)hi[1], (unsigned long)hi[2],
			(unsigned long)(lit * 100u / n),
			(unsigned long)at[0][0], (unsigned long)at[0][1], (unsigned long)at[0][2],
			(unsigned long)at[1][0], (unsigned long)at[1][1], (unsigned long)at[1][2],
			(unsigned long)at[2][0], (unsigned long)at[2][1], (unsigned long)at[2][2],
			(unsigned long)at[3][0], (unsigned long)at[3][1], (unsigned long)at[3][2],
			(unsigned long)at[4][0], (unsigned long)at[4][1], (unsigned long)at[4][2]);

	bool ok = true;
	if (bmpPath) {
		// 256x128, bottom row first. A BMP row is one of the capture's 128 columns, so the
		// image comes out the right way up like the screenshots.
		FILE* f = fopen(bmpPath, "wb");
		ok = f != NULL;
		if (f) {
			static const u8 head[54] = {
				'B', 'M', 0x36, 0x80, 0x01, 0, 0, 0, 0, 0, 54, 0, 0, 0,   // 54 + 98304 bytes
				40, 0, 0, 0, 0x00, 0x01, 0, 0, 0x80, 0, 0, 0,             // 256 x 128, bottom up
				1, 0, 24, 0, 0, 0, 0, 0, 0x00, 0x80, 0x01, 0,             // 24-bit, 98304 bytes
				0x13, 0x0B, 0, 0, 0x13, 0x0B, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
			};
			static u8 row[REFL_H * 3];
			ok = fwrite(head, 1, sizeof(head), f) == sizeof(head);
			for (u32 x = 0; x < REFL_W && ok; x++) {
				for (u32 y = 0; y < REFL_H; y++) {
					u32 c[3];
					rgbOf(px[tiledAt(x, y)], c);
					row[y * 3 + 0] = (u8)c[2];
					row[y * 3 + 1] = (u8)c[1];
					row[y * 3 + 2] = (u8)c[0];
				}
				ok = fwrite(row, 1, sizeof(row), f) == sizeof(row);
			}
			fclose(f);
		}
	}
	linearFree(px);
	return ok;
}

// Mirrors about the car's own floor plane in world space, p - 2 ((p - o).n) n with n the
// car's up axis, folded into the view-projection. Retail negates a row of the car's matrix
// instead (RenderCarReflections, 0x80240c88); this keeps the real car's lighting.
void reflection_car_vp(C3D_Mtx* out, const C3D_Mtx* vp, const float rot[3][3],
	const float origin[3])
{
	float n[3] = { rot[2][0], rot[2][1], rot[2][2] };
	const float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
	if (l < 1e-6f) {
		*out = *vp;
		return;
	}
	for (int i = 0; i < 3; i++)
		n[i] /= l;
	const float on = origin[0] * n[0] + origin[1] * n[1] + origin[2] * n[2];
	C3D_Mtx m;
	Mtx_Identity(&m);
	for (int i = 0; i < 3; i++) {
		m.r[i].x = (i == 0 ? 1.0f : 0.0f) - 2.0f * n[i] * n[0];
		m.r[i].y = (i == 1 ? 1.0f : 0.0f) - 2.0f * n[i] * n[1];
		m.r[i].z = (i == 2 ? 1.0f : 0.0f) - 2.0f * n[i] * n[2];
		m.r[i].w = 2.0f * on * n[i];
	}
	Mtx_Multiply(out, (C3D_Mtx*)vp, &m);
}
