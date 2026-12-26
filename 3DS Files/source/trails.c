// Light Trails, Over Bright and Depth of Field (SPEED2.EXE's g_LightStreaksEnable,
// g_OverBrightEnable and g_DepthOfFieldEnable). See trails.h; Depth of Field has its own
// notes further down.
//
// Light Trails (FUN_005cbb00). With Light Glow also on, the flares are drawn into a buffer of
// their own instead of the screen:
//   1. fade the buffer: each channel keeps the fraction in kKeep, so a light leaves a trail
//      that turns blue as it fades;
//   2. draw the flares into it, depth tested against the scene;
//   3. add the buffer to the screen.
// The buffer is never cleared, so a light that holds still builds up to its flare over
// (1 - keep).
//
// Over Bright (FUN_005cc8b0, FUN_005cca00). Needs both options above. Step 3 then waits for
// the end of the view, after the frame's own glow has gone into the buffer:
//   C       the frame, at half size
//   A       (a l)^2, with a = sat(4 (C - threshold / 2)) and l the luminance of a
//   A       blurred along x then y, twice: 1/3 at +-1 texel, 1/6 at +-3
//   A       -= C x OB_SUB
//   buffer  += A x OB_ADD
//
// PORT:
// - One buffer per eye, RGBA8, in VRAM only, with its own copy of the eye's depth.
// - The fade is the PC's per frame at 60 frames a second, so a trail lasts as long at any
//   frame rate.
// - A buffer not drawn last frame is cleared rather than showing stale light.
// - To add a buffer to the screen it is first copied into the speed smear's capture texture
//   (smear.h).
// - The PC eases Over Bright's threshold and add with the camera; these are the values it
//   settles at in the world.
// - The glow is 120x200, half the panel, with the blur's taps spaced to the PC's 320 texels
//   across the screen.
#include "trails.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "model3d.h"
#include "shaders.h"
#include "smear.h"

#define PANEL_W    240
#define PANEL_H    400
#define TEX_W      256
#define TEX_H      512
#define TRAIL_EYES 2
#define PC_FPS     60.0f   // the frame rate kKeep is for

// What the fade keeps of red, green and blue each frame (D3DRS_BLENDFACTOR 0xFF785AAA).
static const float kKeep[3] = { 0x78 / 255.0f, 0x5A / 255.0f, 0xAA / 255.0f };

// The glow's size, and its buffers': a texture's width, and 8 rows more than the glow, left
// black for the blur to read past the edge.
#define GLOW_W     120
#define GLOW_H     200
#define GLOW_BUF_W 128
#define GLOW_BUF_H 208
#define GLOW_TEX_H 256
#define PC_GLOW_W  320   // the PC's glow across its screen, half of 640

// Over Bright's in-world constants, as 8-bit greys for the TEV.
#define OB_THRESHOLD 185  // [0x7ff10c], settled
#define OB_OFF  (OB_THRESHOLD / 2)  // the pixel shader halves it
#define OB_GREY 75        // GreyScale, 150 halved (fe_post.c has why)
#define BLUR_1  85        // 1/3, at -1 and +1
#define BLUR_3A 43        // 1/6, at -3 ...
#define BLUR_3B 42        // ... and +3: the four make 255
#define OB_SUB  0xB0      // how much of the frame is subtracted from the glow
#define OB_ADD  22        // [0x7ff114], settled

// One of the glow's two buffers, as a target and as a texture.
typedef struct {
	C3D_RenderTarget target;   // not linked, no depth
	C3D_Tex tex;               // a view of its colour buffer; owns nothing
	void* buf;
	bool vram;
} GlowBuf;

typedef struct {
	float x, y;   // clip space
	float u, v;   // 0..1 across the screen
} TrailVert;

// One eye's trail buffer.
typedef struct {
	C3D_RenderTarget target;   // not linked: never shown, never transferred
	void* buf;
	bool vram;
	void* depth;               // its own depth, the eye's copied in each frame
	bool depthVram;
	GPU_DEPTHBUF depthFmt;     // as the eye's now; the memory is sized for D24S8
	bool failed;
	u16 width;                 // the eye target's, 240
	u16 rows;                  // the eye target's: 400, or 800 wide (stereo.h)
	u16 cap;                   // the rows the buffers have room for
	u16 failedRows;            // a height that found no VRAM, not tried again
	bool alias;                // eye 1 only: uses the last 400 rows of eye 0's 800
	u32 drawn;                 // s.frame when last drawn into
} TrailEye;

static struct {
	bool tried, ready;
	void (*log)(const char*);
	shaderProgram_s prog;
	int uMap0;
	int uMap[3];               // map0 is uMap0 too
	TrailVert* quad;
	TrailEye eye[TRAIL_EYES];
	u32 frame;
	bool on;
	bool post;                 // Over Bright: the buffer is added at the end of the view
	u32 keep;                  // this frame's fade colour, 0xAABBGGRR
	GlowBuf glow[2];
	bool glowFailed, glowCleared;
} s;

void trails_set_log(void (*sink)(const char* msg)) { s.log = sink; }

static void say(const char* m) {
	if (s.log)
		s.log(m);
}

// Loads the shader and makes the quad on first use; a failure is remembered.
static bool init(void) {
	if (s.tried)
		return s.ready;
	s.tried = true;
	DVLE_s* dvle = shaders_get(SHADER_POST);
	if (!dvle) {
		say("trails: the post shader would not load -- no light trails");
		return false;
	}
	shaderProgramInit(&s.prog);
	shaderProgramSetVsh(&s.prog, dvle);
	s.uMap0 = shaderInstanceGetUniformLocation(s.prog.vertexShader, "map0");
	s.uMap[0] = s.uMap0;
	s.uMap[1] = shaderInstanceGetUniformLocation(s.prog.vertexShader, "map1");
	s.uMap[2] = shaderInstanceGetUniformLocation(s.prog.vertexShader, "map2");
	s.quad = (TrailVert*)linearAlloc(sizeof(TrailVert) * 4);
	if (!s.quad) {
		say("trails: no linear memory for the quad -- no light trails");
		return false;
	}
	// The whole screen as a strip in the target's clip space, which is turned like the panel
	// (smear.c's toClip()). Each corner shows its own corner of the buffer.
	static const float kClip[4][2] = { { 1, 1 }, { 1, -1 }, { -1, 1 }, { -1, -1 } };
	for (int k = 0; k < 4; k++) {
		s.quad[k].x = kClip[k][0];
		s.quad[k].y = kClip[k][1];
		s.quad[k].u = (kClip[k][0] + 1.0f) * 0.5f;
		s.quad[k].v = (kClip[k][1] + 1.0f) * 0.5f;
	}
	GSPGPU_FlushDataCache(s.quad, sizeof(TrailVert) * 4);
	s.ready = true;
	return true;
}

void trails_frame(bool on, bool overBright, float dt) {
	s.frame++;
	s.on = on;
	s.post = on && overBright;
	if (!on)
		return;
	// The PC's fade raised to the 60 fps frames that passed.
	float f = dt * PC_FPS;
	if (f < 1.0f) f = 1.0f;
	if (f > 15.0f) f = 15.0f;
	u32 c = 0xFF000000u;
	for (int i = 0; i < 3; i++) {
		int v = (int)(powf(kKeep[i], f) * 255.0f + 0.5f);
		if (v > 255) v = 255;
		c |= (u32)v << (8 * i);
	}
	s.keep = c;
}

static void freeMem(void* p, bool vram) {
	if (!p)
		return;
	if (vram)
		vramFree(p);
	else
		linearFree(p);
}

static void freeEye(TrailEye* e) {
	if (!e->alias) {
		freeMem(e->buf, e->vram);
		freeMem(e->depth, e->depthVram);
	}
	memset(e, 0, sizeof(*e));
	// Eye 1 may be using eye 0's buffers (aliasEye()).
	if (e == &s.eye[0] && s.eye[1].alias)
		memset(&s.eye[1], 0, sizeof(s.eye[1]));
}

// The largest block a VRAM bank could give now, to 16 KB. For the log.
static u32 largestBlock(vramAllocPos bank) {
	u32 lo = 0, hi = 3u << 20;
	while (hi - lo > 16u << 10) {
		const u32 mid = (lo + hi) / 2;
		void* p = vramAllocAt(mid, bank);
		if (p) {
			vramFree(p);
			lo = mid;
		} else {
			hi = mid;
		}
	}
	return lo;
}

// Changes how many of its rows a buffer uses, within what it has room for. The trails start
// afresh. The 800-wide top screen (stereo.h) needs 800 rows.
static void eyeRows(TrailEye* e, u16 rows) {
	if (e->rows == rows)
		return;
	e->rows = rows;
	C3D_FrameBufAttrib(&e->target.frameBuf, e->width, rows, false);
	e->drawn = 0;
	if (e == &s.eye[0])
		s.eye[1].drawn = 0;   // eye 1 may share the rows a wide frame drew over
}

// Lets eye 1 use the last 400 rows of eye 0's buffers when those were made for 800, as
// stereo.c packs the right eye. The 800-wide mode has no stereo, so the two never clash.
// False when eye 1 needs buffers of its own.
static bool aliasEye(u16 width, u16 rows, GPU_DEPTHBUF depthFmt) {
	const TrailEye* l = &s.eye[0];
	TrailEye* e = &s.eye[1];
	if (rows > PANEL_H || !l->buf || l->cap < 2 * PANEL_H || l->width != width ||
			l->depthFmt != depthFmt) {
		if (e->alias)
			memset(e, 0, sizeof(*e));
		return false;
	}
	if (e->alias) {
		if (e->depthFmt != depthFmt) {   // eye 0's format changed in place
			e->depthFmt = depthFmt;
			e->depth = (u8*)l->depth + C3D_CalcDepthBufSize(width, PANEL_H, depthFmt);
			C3D_FrameBufDepth(&e->target.frameBuf, e->depth, depthFmt);
			e->drawn = 0;
		}
		return true;
	}
	freeEye(e);
	e->alias = true;
	e->width = width;
	e->depthFmt = depthFmt;
	e->cap = e->rows = PANEL_H;
	e->buf = (u8*)l->buf + (u32)width * PANEL_H * 4;
	e->depth = (u8*)l->depth + C3D_CalcDepthBufSize(width, PANEL_H, depthFmt);
	e->vram = e->depthVram = true;
	C3D_FrameBufAttrib(&e->target.frameBuf, width, PANEL_H, false);
	C3D_FrameBufColor(&e->target.frameBuf, e->buf, GPU_RB_RGBA8);
	C3D_FrameBufDepth(&e->target.frameBuf, e->depth, depthFmt);
	say("trails: eye 1's buffer is the last 400 rows of eye 0's 800, no VRAM of its own");
	return true;
}

// Gives eye `i` a colour and depth buffer of `rows` rows matching the eye target's width and
// depth format, reusing what it has when that fits. False when there is no VRAM; it is not
// tried again until the size changes.
//
// PORT: the buffer has its own depth, with the eye's copied in (copyDepth()). Binding the
// eye's own depth buffer under a second colour buffer mid-frame hangs a real 3DS's GPU.
static bool makeEye(int i, u16 width, u16 rows, GPU_DEPTHBUF depthFmt) {
	if (i == 1 && aliasEye(width, rows, depthFmt))
		return true;
	TrailEye* e = &s.eye[i];
	if (e->width != width)
		freeEye(e);
	else if (e->buf && e->depthFmt != depthFmt) {
		// The memory is sized for D24S8, the largest format, so a change is made in place.
		e->depthFmt = depthFmt;
		C3D_FrameBufDepth(&e->target.frameBuf, e->depth, depthFmt);
		e->drawn = 0;
	}
	e->width = width;
	if (e->buf && e->cap >= rows) {
		eyeRows(e, rows);
		return true;
	}
	if (e->failed || e->failedRows == rows)
		return false;
	// Larger: the new pair first, the old kept should it not fit.
	TrailEye old = *e;
	if (old.buf) {
		e->buf = e->depth = NULL;
		e->vram = e->depthVram = false;
	}
	const u32 bytes = (u32)width * rows * 4;
	// Sized for D24S8 whatever the format is now, so it can change in place.
	const u32 dbytes = C3D_CalcDepthBufSize(width, rows, GPU_RB_DEPTH24_STENCIL8);
	// VRAM only: drawing to a target in linear memory is unproven on hardware. Try every
	// placement of the pair, opposite banks first as citro3d prefers, since the free VRAM
	// can be in pieces.
	static const vramAllocPos pairs[4][2] = {
		{VRAM_ALLOC_A, VRAM_ALLOC_B}, {VRAM_ALLOC_B, VRAM_ALLOC_A},
		{VRAM_ALLOC_A, VRAM_ALLOC_A}, {VRAM_ALLOC_B, VRAM_ALLOC_B},
	};
	for (int k = 0; k < 4 && !e->depth; k++) {
		e->buf = vramAllocAt(bytes, pairs[k][0]);
		if (!e->buf)
			continue;
		e->depth = vramAllocAt(dbytes, pairs[k][1]);
		if (!e->depth) {
			vramFree(e->buf);
			e->buf = NULL;
		}
	}
	e->vram = e->buf != NULL;
	e->depthVram = e->depth != NULL;
	char b[200];
	if (!e->buf || !e->depth) {
		freeMem(e->buf, e->vram);
		freeMem(e->depth, e->depthVram);
		if (old.buf) {
			*e = old;               // the smaller pair stays for the 400-row frames
			e->failedRows = rows;
		} else {
			memset(e, 0, sizeof(*e));
			e->failed = true;
			e->width = width;   // not tried again until the width changes
		}
		snprintf(b, sizeof(b), "trails: no VRAM for eye %d's %ux%u buffer (%u + %u KB, %lu KB "
			"left, largest A %lu KB B %lu KB) -- no light trails there", i, (unsigned)width,
			(unsigned)rows,
			(unsigned)(bytes >> 10), (unsigned)(dbytes >> 10),
			(unsigned long)(vramSpaceFree() >> 10), (unsigned long)(largestBlock(VRAM_ALLOC_A) >> 10),
			(unsigned long)(largestBlock(VRAM_ALLOC_B) >> 10));
		say(b);
		return false;
	}
	freeMem(old.buf, old.vram);
	freeMem(old.depth, old.depthVram);
	e->depthFmt = depthFmt;
	e->width = width;
	e->cap = rows;
	e->failedRows = 0;
	memset(&e->target, 0, sizeof(e->target));
	C3D_FrameBufAttrib(&e->target.frameBuf, width, rows, false);
	C3D_FrameBufColor(&e->target.frameBuf, e->buf, GPU_RB_RGBA8);
	C3D_FrameBufDepth(&e->target.frameBuf, e->depth, depthFmt);
	e->rows = rows;
	e->drawn = 0;
	snprintf(b, sizeof(b), "trails: eye %d's %ux%u light trail buffer, colour %u KB %s, its own "
		"depth %u KB %s (%lu KB VRAM left)", i, (unsigned)width, (unsigned)rows,
		(unsigned)(bytes >> 10),
		e->vram ? "VRAM" : "linear", (unsigned)(dbytes >> 10), e->depthVram ? "VRAM" : "linear",
		(unsigned long)(vramSpaceFree() >> 10));
	say(b);
	return true;
}

void trails_world_buffer(bool want, u16 width, u16 rows, GPU_DEPTHBUF depthFmt) {
	if (!want)
		return;
	s.eye[0].failed = false;
	s.eye[0].failedRows = 0;
	if (!makeEye(0, width, rows, depthFmt) && rows > PANEL_H)
		makeEye(0, width, PANEL_H, depthFmt);
}

// Copies the eye's depth so far into the buffer's own.
static void copyDepth(const C3D_RenderTarget* eyeTarget, TrailEye* e) {
	const u32 dbytes = C3D_CalcDepthBufSize(e->width, e->rows, e->depthFmt);
	const u32 line = dbytes / (e->rows / 8u);
	// The split must flush: the copy submits the draws so far without flushing them, and a
	// real 3DS can then read the command list before the cache is written back.
	C3D_FrameSplit(GX_CMDLIST_FLUSH);
	C3D_SyncTextureCopy((u32*)eyeTarget->frameBuf.depthBuf, GX_BUFFER_DIM(line >> 4, 0),
		(u32*)e->depth, GX_BUFFER_DIM(line >> 4, 0), dbytes, GX_TRANSFER_RAW_COPY(1));
}

// Sets up the full-screen quad: its program, vertices and texture map, with culling and the
// alpha and depth tests off.
static void bindQuad(void) {
	C3D_BindProgram(&s.prog);
	C3D_AttrInfo* ai = C3D_GetAttrInfo();
	AttrInfo_Init(ai);
	AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 2);
	AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 2);
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, s.quad, sizeof(TrailVert), 2, 0x10);
	// The screen's part of the capture: 240 of its 256 columns and the top 400 of its 512
	// rows. 800 of 1024 is the same share.
	C3D_FVUnifSet(GPU_VERTEX_SHADER, s.uMap0, (float)PANEL_W / TEX_W, (float)PANEL_H / TEX_H,
		0.0f, 1.0f - (float)PANEL_H / TEX_H);
	C3D_CullFace(GPU_CULL_NONE);
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
	model3d_post_pass_prime();   // keeps the world's fog off these quads on real hardware
}

// Puts back the TEV, blend and depth test the world's passes expect.
static void restore(void) {
	for (int i = 0; i < 6; i++)
		C3D_TexEnvInit(C3D_GetTexEnv(i));
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
		GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
	C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
}

bool trails_begin(C3D_RenderTarget* eyeTarget, int eye) {
	if (!s.on || eye < 0 || eye >= TRAIL_EYES || !eyeTarget || !eyeTarget->frameBuf.depthBuf)
		return false;
	// Without the smear's capture the buffer could not be added to the screen.
	if (!init() || !smear_texture() ||
			!makeEye(eye, eyeTarget->frameBuf.width, eyeTarget->frameBuf.height,
				eyeTarget->frameBuf.depthFmt))
		return false;
	TrailEye* e = &s.eye[eye];
	copyDepth(eyeTarget, e);
	const bool fresh = e->drawn + 1 != s.frame;
	e->drawn = s.frame;
	C3D_FrameDrawOn(&e->target);

	// Fade: multiply the buffer by the quad's colour, leaving its alpha. A stale buffer is
	// multiplied by 0.
	bindQuad();
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_CONSTANT, GPU_CONSTANT, GPU_CONSTANT);
	C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
	C3D_TexEnvColor(env, fresh ? 0xFF000000u : s.keep);
	for (int i = 1; i < 6; i++)
		C3D_TexEnvInit(C3D_GetTexEnv(i));
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ZERO, GPU_SRC_COLOR, GPU_ZERO, GPU_ONE);
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
	restore();
	return true;
}

// Adds the eye's buffer over `eyeTarget`, leaving its alpha, and leaves `eyeTarget` bound.
static void composite(C3D_RenderTarget* eyeTarget, TrailEye* e) {
	const C3D_Tex* tex = e->buf ? smear_capture(&e->target, false) : NULL;
	C3D_FrameDrawOn(eyeTarget);
	if (!tex)
		return;
	bindQuad();
	C3D_ProcTexBind(0, NULL);
	C3D_TexBind(0, (C3D_Tex*)tex);
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
	for (int i = 1; i < 6; i++)
		C3D_TexEnvInit(C3D_GetTexEnv(i));
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ONE, GPU_ZERO, GPU_ONE);
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
	restore();
}

void trails_end(C3D_RenderTarget* eyeTarget, int eye) {
	if (eye < 0 || eye >= TRAIL_EYES || !eyeTarget)
		return;
	if (s.post) {
		// Over Bright: the buffer waits for trails_post().
		C3D_FrameDrawOn(eyeTarget);
		return;
	}
	composite(eyeTarget, &s.eye[eye]);
}

// ---- Over Bright -------------------------------------------------------

// Makes the glow's two buffers on first use; a failure is remembered until release.
static bool makeGlow(void) {
	if (s.glow[1].buf)
		return true;
	if (s.glowFailed)
		return false;
	const u32 bytes = GLOW_BUF_W * GLOW_BUF_H * 4;
	for (int i = 0; i < 2; i++) {
		GlowBuf* g = &s.glow[i];
		g->buf = vramAlloc(bytes);
		g->vram = g->buf != NULL;   // VRAM only, like the trail buffers
		if (!g->buf) {
			s.glowFailed = true;
			say("trails: no memory for Over Bright's glow -- the trails go on without it");
			return false;
		}
		memset(&g->target, 0, sizeof(g->target));
		C3D_FrameBufAttrib(&g->target.frameBuf, GLOW_BUF_W, GLOW_BUF_H, false);
		C3D_FrameBufColor(&g->target.frameBuf, g->buf, GPU_RB_RGBA8);
		memset(&g->tex, 0, sizeof(g->tex));
		g->tex.data = g->buf;
		g->tex.fmt = GPU_RGBA8;
		g->tex.size = GLOW_BUF_W * GLOW_TEX_H * 4;
		g->tex.width = GLOW_BUF_W;
		g->tex.height = GLOW_TEX_H;
		g->tex.param = GPU_TEXTURE_MODE(GPU_TEX_2D);
		C3D_TexSetFilter(&g->tex, GPU_LINEAR, GPU_LINEAR);
		C3D_TexSetWrap(&g->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
	}
	s.glowCleared = false;
	char b[140];
	snprintf(b, sizeof(b), "trails: Over Bright's glow, 2 x %u KB %s (%lu KB VRAM left)",
		(unsigned)(bytes >> 10), s.glow[0].vram && s.glow[1].vram ? "VRAM" : "partly linear memory",
		(unsigned long)(vramSpaceFree() >> 10));
	say(b);
	return true;
}

// Points texture unit `unit` through map `m`, moved by (du, dv): one tap of the filter.
static void unitMap(int unit, const float m[4], float du, float dv) {
	C3D_FVUnifSet(GPU_VERTEX_SHADER, s.uMap[unit], m[0], m[1], m[2] + du, m[3] + dv);
}

// Where the frame sits in the capture texture and the glow in its buffer, as scale and
// offset: the first columns and the top rows.
static const float kSceneMap[4] = {
	(float)PANEL_W / TEX_W, (float)PANEL_H / TEX_H, 0.0f, 1.0f - (float)PANEL_H / TEX_H,
};
static const float kGlowMap[4] = {
	(float)GLOW_W / GLOW_BUF_W, (float)GLOW_H / GLOW_TEX_H, 0.0f, 1.0f - (float)GLOW_H / GLOW_TEX_H,
};

// Sets TEV stage `id` to `func` over (a, b, c) for the colour, with a constant of
// `grey`/255 and an opaque alpha.
static C3D_TexEnv* stage(int id, GPU_COMBINEFUNC func, GPU_TEVSRC a, GPU_TEVSRC b,
	GPU_TEVSRC c, u8 grey) {
	C3D_TexEnv* env = C3D_GetTexEnv(id);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_RGB, a, b, c);
	C3D_TexEnvFunc(env, C3D_RGB, func);
	C3D_TexEnvSrc(env, C3D_Alpha, GPU_CONSTANT, GPU_CONSTANT, GPU_CONSTANT);
	C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
	C3D_TexEnvColor(env, 0xFF000000u | grey * 0x010101u);
	return env;
}

// Starts a pass: the quad, no blending, and every TEV stage passing the last one through.
static void passSetup(void) {
	bindQuad();
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	C3D_ProcTexBind(0, NULL);
	for (int i = 0; i < 6; i++)
		C3D_TexEnvInit(C3D_GetTexEnv(i));
}

// Binds glow buffer `i` for drawing into its 120x200 (the viewport's y counts from the
// buffer's last row).
static void glowOn(int i) {
	C3D_FrameDrawOn(&s.glow[i].target);
	C3D_SetViewport(0, GLOW_BUF_H - GLOW_H, GLOW_W, GLOW_H);
}

// Blurs glow `src` into `dst` along the panel's 400 side (the textures' t) or its 240. There
// are three texture units, so it takes two draws: taps -3, -1 and +1, then +3 added.
static void blur(int dst, int src, bool along400) {
	const float k = (float)GLOW_H / PC_GLOW_W;
	const float du = along400 ? 0.0f : k / GLOW_BUF_W;
	const float dv = along400 ? k / GLOW_TEX_H : 0.0f;
	glowOn(dst);
	passSetup();
	for (int i = 0; i < 3; i++)
		C3D_TexBind(i, &s.glow[src].tex);
	unitMap(0, kGlowMap, -3.0f * du, -3.0f * dv);
	unitMap(1, kGlowMap, -du, -dv);
	unitMap(2, kGlowMap, du, dv);
	stage(0, GPU_MODULATE, GPU_TEXTURE1, GPU_CONSTANT, GPU_PRIMARY_COLOR, BLUR_1);
	stage(1, GPU_MULTIPLY_ADD, GPU_TEXTURE2, GPU_CONSTANT, GPU_PREVIOUS, BLUR_1);
	stage(2, GPU_MULTIPLY_ADD, GPU_TEXTURE0, GPU_CONSTANT, GPU_PREVIOUS, BLUR_3A);
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
	unitMap(0, kGlowMap, 3.0f * du, 3.0f * dv);
	stage(0, GPU_MODULATE, GPU_TEXTURE0, GPU_CONSTANT, GPU_PRIMARY_COLOR, BLUR_3B);
	C3D_TexEnvInit(C3D_GetTexEnv(1));
	C3D_TexEnvInit(C3D_GetTexEnv(2));
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ONE, GPU_ONE, GPU_ZERO);
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
}

// Clears both glow buffers once. The passes only write the glow's 120x200, and the blur
// reads the black past it.
static void clearGlow(void) {
	if (s.glowCleared)
		return;
	for (int i = 0; i < 2; i++) {
		C3D_FrameDrawOn(&s.glow[i].target);
		passSetup();
		stage(0, GPU_REPLACE, GPU_CONSTANT, GPU_CONSTANT, GPU_CONSTANT, 0);
		C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
	}
	s.glowCleared = true;
}

// Adds the frame's glow to the eye's trail buffer; the steps are listed at the top of the
// file. `scene` is the eye's frame as a texture.
static void overBright(TrailEye* e, const C3D_Tex* scene) {
	clearGlow();
	// A, the bright parts. Stage 0 makes a and keeps it in the combiner buffer, 1-3 make
	// half its luminance l, 4 makes a l / 2, and 5 squares that times 4: (a l)^2.
	glowOn(0);
	passSetup();
	unitMap(0, kSceneMap, 0.0f, 0.0f);
	C3D_TexBind(0, (C3D_Tex*)scene);
	C3D_TexEnvScale(stage(0, GPU_SUBTRACT, GPU_TEXTURE0, GPU_CONSTANT, GPU_PRIMARY_COLOR, OB_OFF),
		C3D_RGB, GPU_TEVSCALE_4);
	C3D_TexEnvBufUpdate(C3D_RGB, 1);
	C3D_TexEnvOpRgb(stage(1, GPU_MODULATE, GPU_PREVIOUS, GPU_CONSTANT, GPU_PRIMARY_COLOR, OB_GREY),
		GPU_TEVOP_RGB_SRC_R, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR);
	C3D_TexEnvOpRgb(stage(2, GPU_MULTIPLY_ADD, GPU_PREVIOUS_BUFFER, GPU_CONSTANT, GPU_PREVIOUS,
		OB_GREY), GPU_TEVOP_RGB_SRC_G, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR);
	C3D_TexEnvOpRgb(stage(3, GPU_MULTIPLY_ADD, GPU_PREVIOUS_BUFFER, GPU_CONSTANT, GPU_PREVIOUS,
		OB_GREY), GPU_TEVOP_RGB_SRC_B, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR);
	stage(4, GPU_MODULATE, GPU_PREVIOUS_BUFFER, GPU_PREVIOUS, GPU_PRIMARY_COLOR, 0);
	C3D_TexEnvScale(stage(5, GPU_MODULATE, GPU_PREVIOUS, GPU_PREVIOUS, GPU_PRIMARY_COLOR, 0),
		C3D_RGB, GPU_TEVSCALE_4);
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
	C3D_TexEnvBufUpdate(C3D_Both, 0);
	for (int i = 0; i < 2; i++) {
		blur(1, 0, true);
		blur(0, 1, false);
	}
	// A -= C x OB_SUB, into glow 1.
	glowOn(1);
	passSetup();
	unitMap(0, kSceneMap, 0.0f, 0.0f);
	unitMap(1, kGlowMap, 0.0f, 0.0f);
	C3D_TexBind(0, (C3D_Tex*)scene);
	C3D_TexBind(1, &s.glow[0].tex);
	stage(0, GPU_MODULATE, GPU_TEXTURE0, GPU_CONSTANT, GPU_PRIMARY_COLOR, OB_SUB);
	stage(1, GPU_SUBTRACT, GPU_TEXTURE1, GPU_PREVIOUS, GPU_PRIMARY_COLOR, 0);
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
	// Add A x OB_ADD to the whole trail buffer.
	C3D_FrameDrawOn(&e->target);
	passSetup();
	unitMap(0, kGlowMap, 0.0f, 0.0f);
	C3D_TexBind(0, &s.glow[1].tex);
	stage(0, GPU_MODULATE, GPU_TEXTURE0, GPU_CONSTANT, GPU_PRIMARY_COLOR, OB_ADD);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ONE, GPU_ZERO, GPU_ONE);
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
	// Units 1 and 2 still hold the glow; the world's passes expect them off.
	model3d_tex_unit_off(1, &s.glow[0].tex);
	model3d_tex_unit_off(2, &s.glow[1].tex);
	restore();
}

bool trails_post(C3D_RenderTarget* eyeTarget, int eye) {
	if (!s.post || eye < 0 || eye >= TRAIL_EYES || !eyeTarget)
		return false;
	TrailEye* e = &s.eye[eye];
	if (!e->buf || e->drawn != s.frame || e->rows != eyeTarget->frameBuf.height)
		return false;
	if (makeGlow()) {
		const C3D_Tex* scene = smear_capture(eyeTarget, false);
		if (scene)
			overBright(e, scene);
	}
	composite(eyeTarget, e);
	return true;
}

// ---- Depth of Field ------------------------------------------------------
//
// Counts only while the camera has a focus: the middle of its sharp span and the span's
// length, in metres (camera +0xB4 and +0xB8). Only NIS cameras set them (nis_dof()).
//
// The PC writes view depth into the frame's alpha, blurs a half-size copy as Over Bright
// does, and blends that copy over the frame with a weight per pixel (FUN_005cccd0). The
// weight is 0 inside the sharp span and ramps up by 0.05 / span a metre beyond either end,
// to 0.8 at most.
//
// PORT: no pass here can read depth, but it can be tested. The blurred copy is laid over the
// frame in bands, one quad per 0.05 of weight. Each quad sits at the depth where the weight
// is halfway to its own and is depth tested against the frame: GREATER beyond the span, LESS
// before it. Its alpha takes the pixels it covers from the last band's weight to its own, so
// the result is within 0.025 of the PC's.
#define DOF_LEVELS 16
#define DOF_MAX    0.8f

bool trails_dof(C3D_RenderTarget* eyeTarget, float focus, float span, float nearZ,
		float farZ, float (*depthAt)(float z)) {
	if (span <= 0.0f || !depthAt || !eyeTarget || !eyeTarget->frameBuf.depthBuf)
		return false;
	if (!init() || !smear_texture() || !makeGlow())
		return false;
	const C3D_Tex* scene = smear_capture(eyeTarget, false);
	if (!scene)
		return false;
	clearGlow();
	// Halve the frame: each glow texel's bilinear tap falls between four of its pixels.
	glowOn(0);
	passSetup();
	unitMap(0, kSceneMap, 0.0f, 0.0f);
	C3D_TexBind(0, (C3D_Tex*)scene);
	stage(0, GPU_REPLACE, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR, 0);
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
	for (int i = 0; i < 2; i++) {
		blur(1, 0, true);
		blur(0, 1, false);
	}
	// Lay the bands over the eye, tested against its depth.
	C3D_FrameDrawOn(eyeTarget);
	passSetup();
	unitMap(0, kGlowMap, 0.0f, 0.0f);
	C3D_TexBind(0, &s.glow[0].tex);
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_RGB, GPU_REPLACE);
	C3D_TexEnvSrc(env, C3D_Alpha, GPU_CONSTANT, GPU_CONSTANT, GPU_CONSTANT);
	C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
		GPU_ZERO, GPU_ONE);
	const float perM = 0.05f / span;
	// perM is the weight gained per metre outside the span.
	int bands = 0;
	for (int side = 0; side < 2; side++) {
		const bool far = side == 0;
		C3D_DepthTest(true, far ? GPU_GREATER : GPU_LESS, GPU_WRITE_COLOR);
		float before = 0.0f;
		for (int i = 1; i <= DOF_LEVELS; i++) {
			const float w = DOF_MAX * (float)i / DOF_LEVELS;
			const float past = (w - DOF_MAX * 0.5f / DOF_LEVELS) / perM;
			float z = far ? focus + span * 0.5f + past : focus - span * 0.5f - past;
			if (!far && z <= nearZ)
				break;
			if (far && z > farZ)
			// A zero scale in the depth map puts the whole quad at depthAt(z).
				z = farZ;   // only the sky (cleared to 0) is behind it
			const float a = 1.0f - (1.0f - w) / (1.0f - before);
			before = w;
			int ai = (int)(a * 255.0f + 0.5f);
			if (ai < 1)
				continue;
			C3D_TexEnvColor(env, (u32)(ai > 255 ? 255 : ai) << 24);
			C3D_DepthMap(true, 0.0f, depthAt(z));
			C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
			bands++;
		}
	}
	C3D_DepthMap(true, -1.0f, 0.0f);
	// Units 1 and 2 still hold a glow buffer; the world's passes expect them off.
	model3d_tex_unit_off(1, &s.glow[1].tex);
	model3d_tex_unit_off(2, &s.glow[1].tex);
	restore();
	return bands > 0;
}

void trails_release(void) {
	for (int i = 0; i < TRAIL_EYES; i++)
		freeEye(&s.eye[i]);
	for (int i = 0; i < 2; i++) {
		GlowBuf* g = &s.glow[i];
		if (g->buf) {
			if (g->vram)
				vramFree(g->buf);
			else
				linearFree(g->buf);
		}
		memset(g, 0, sizeof(*g));
	}
	s.glowFailed = false;
	s.glowCleared = false;
}
