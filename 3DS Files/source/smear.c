// The speed smear (motion blur) and its nitrous boost, from Speed.elf's eMotionBlurEffect
// (0x801DC9B4). See smear.h.
//
// The finished frame is copied and laid back over itself up to six times. Each copy is
// pulled in from the screen's edges along the camera's motion and blended in at its own
// alpha, leaving a trail behind everything the camera moves past. It fades in with the
// camera's speed.
//
// Nitrous (retail's ScreenEffectDB effect 1) ramps a counter up while the bottle burns and
// down after. Along that ramp the copies spread further apart and get stronger, the last
// two copies fade in, and each copy is a little brighter than the one before.
//
// Each copy shows the frame's luminance (0.257 R + 0.504 G + 0.098 B + 16/255) times the
// copy's colour. Its quad, in the GameCube's 640x480 view, is
//   left   X0 + (x + z) D    right   X1 + (x - z) D
//   top    Y0 + (y + z) D    bottom  Y1 + (y - z) D
// where (x, y, z) is the camera's unit velocity in its own frame and D the copy's distance.
// Straight ahead, the copies shrink to the middle; sideways or vertical drift slides them.
//
// PORT:
// - The frame here is x right, y down the screen, z ahead, and 640x480 is scaled to
//   400x240 per axis.
// - The capture is a raw copy of the eye's colour buffer into the frontend's scene buffer
//   (fe_post.h), idle while the world draws. The TEV works out the luminance.
// - The ramp counts the GameCube's 30 frames a second in real time, so it lasts as long at
//   any frame rate.
// - The camera's velocity is its eye's move over the frame; more than SMEAR_CUT_M in one
//   frame is a camera cut, not motion.
#include "smear.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "display.h"
#include "fe_post.h"
#include "model3d.h"
#include "shaders.h"

// Retail's tuning, with its variable names (Speed.elf .sdata / .data).
#define N_SMEARS        6
#define NOS_TIMER       15.0f     // NOStimer: the nitrous ramp's top, in 30 fps frames
#define GC_FPS          30.0f
#define SMEAR_MIN_SPEED 3.0f      // m/s; the smear fades in between these
#define SMEAR_MAX_SPEED 20.0f
#define SMEAR_MAX_ALPHA 1.0f      // SmearMaxAlphaScale
#define SMEAR_DIST_MUL  1.2f      // SmearDistanceMultiplier
#define SMEAR_DIST_BASE 2.0f      // DAT_80333c9c, the distances' scale without nitrous
#define SMEAR_DIST_NOS  4.0f      // SmearDistModNOS
#define SMEAR_NOS_ALPHA 1.5f      // SmearNOSAlphaBonus
#define SMEAR_RGB       130       // SmearR, SmearG, SmearB
#define SMEAR_CUT_M     20.0f     // metres in one frame that count as a cut

// The top screen's framebuffer (it is stored sideways), the capture texture around it, and
// the view size the GameCube's distances are in.
#define PANEL_W 240
#define PANEL_H 400
#define TEX_W   256
#define TEX_H   512
#define GC_W    640.0f
#define GC_H    480.0f

static const float kDist[N_SMEARS] = { 2.3f, 6.4f, 8.8f, 11.4f, 22.0f, 40.0f };   // SmearDistances
static const int kSub[3] = { -10, -10, -28 };   // Rsub, Gsub, Bsub: subtracted per copy, so brighter

typedef struct {
	float x, y;   // clip space
	float u, v;   // 0..1 across the screen
} SmearVert;

// Vertex ring: three frames' worth, each with room for every copy in both eyes.
#define RING_FRAMES 3
#define RING_VERTS  (2 * N_SMEARS * 4)

static struct {
	bool tried, ready;
	void (*log)(const char*);
	shaderProgram_s prog;
	int uMap0;
	C3D_Tex tex;            // the capture, a view of whichever buffer is in use
	void* own;              // our buffer, when fe_post has none
	bool ownVram;           // own is smear_world_buffer()'s VRAM
	void* wide;             // the 800-row capture, 256x1024 in linear memory
	bool wideTried;
	SmearVert* ring;
	int ringFrame, ringUsed;

	bool haveEye;
	float lastEye[3];
	float speedK;           // how strong the smear is for the camera's speed, 0..1
	float vel[3];           // the camera's unit velocity: x right, y down, z ahead
	// The nitrous ramp.
	int nosState;           // 0 off, 1 rising, 2 falling, 3 full
	float nosT;             // 0..NOS_TIMER
	bool look;              // draw with the nitrous look this frame
	bool en4, en5;          // SmearSubStageEnable[4], [5]
	float alpha45[2];       // SmearAlphas[4], [5]
} s = { .alpha45 = { 8.0f, 4.0f } };

void smear_set_log(void (*sink)(const char* msg)) { s.log = sink; }

static void say(const char* m) {
	if (s.log)
		s.log(m);
}

// Loads the shader and the vertex ring on first use; a failure is remembered.
static bool init(void) {
	if (s.tried)
		return s.ready;
	s.tried = true;
	DVLE_s* dvle = shaders_get(SHADER_POST);
	if (!dvle) {
		say("smear: the post shader would not load -- no motion blur");
		return false;
	}
	shaderProgramInit(&s.prog);
	shaderProgramSetVsh(&s.prog, dvle);
	s.uMap0 = shaderInstanceGetUniformLocation(s.prog.vertexShader, "map0");
	s.ring = (SmearVert*)linearAlloc(sizeof(SmearVert) * RING_VERTS * RING_FRAMES);
	if (!s.ring) {
		say("smear: no linear memory for its quads -- no motion blur");
		return false;
	}
	s.ready = true;
	return true;
}

// Points s.tex at the buffer to capture into: the frontend's scene buffer (at least 256x512
// RGBA8), or one of our own in linear memory without it. `rows` is the eye's height.
//
// PORT: the 800-row top screen (stereo.h) uses a 256x1024 buffer in linear memory instead,
// which leaves VRAM to the world's textures. 800 of 1024 is the same share as 400 of 512,
// so everything that maps the capture (also bleach.c, trails.c and rain.c) works for both.
// With Resolution Auto the 400-row frames use that buffer's first half too.
static bool bindBuffer(u16 rows) {
	void* data = NULL;
	u16 texH = TEX_H;
	const bool autoRes = g_display.b.racingRes == DISPLAY_RES_AUTO;
	if (rows > TEX_H || (autoRes && !s.own && !fepost_target())) {
		if (!s.wide && !s.wideTried) {
			s.wideTried = true;
			s.wide = linearAlloc(TEX_W * 2 * TEX_H * 4);
			say(s.wide ? "smear: the 800-row capture, 256x1024 in 1 MB of linear memory"
				: "smear: no linear memory for the 800-row capture -- no screen copies there");
		}
		data = s.wide;
		texH = rows > TEX_H ? 2 * TEX_H : TEX_H;
		if (!data)
			return false;
	}
	C3D_RenderTarget* fe = data ? NULL : fepost_target();
	if (!data)
		data = fe ? fe->frameBuf.colorBuf : NULL;
	if (!data) {
		if (!s.own) {
			s.own = linearAlloc(TEX_W * TEX_H * 4);
			char b[120];
			snprintf(b, sizeof(b), "smear: no frontend scene buffer -- %s",
				s.own ? "512 KB of linear memory for the capture" : "and no memory: no motion blur");
			say(b);
		}
		data = s.own;
	}
	if (!data)
		return false;
	if (s.tex.data != data || s.tex.height != texH) {
		memset(&s.tex, 0, sizeof(s.tex));
		s.tex.data = data;
		s.tex.fmt = GPU_RGBA8;
		s.tex.size = (u32)TEX_W * texH * 4;
		s.tex.width = TEX_W;
		s.tex.height = texH;
		s.tex.param = GPU_TEXTURE_MODE(GPU_TEX_2D);
		C3D_TexSetFilter(&s.tex, GPU_LINEAR, GPU_LINEAR);
		C3D_TexSetWrap(&s.tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
	}
	return true;
}

void smear_update(bool on, float dt, const float eye[3], const float right[3],
	const float up[3], const float fwd[3], bool nos) {
	s.ringFrame = (s.ringFrame + 1) % RING_FRAMES;
	s.ringUsed = 0;
	if (!on) {
		s.haveEye = false;
		s.speedK = 0.0f;
		s.nosState = 0;
		s.nosT = 0.0f;
		s.look = s.en4 = s.en5 = false;
		return;
	}

	// The camera's velocity, and how strong the smear is at that speed.
	float v[3] = { 0.0f, 0.0f, 0.0f };
	if (s.haveEye && dt > 0.0f) {
		const float d[3] = { eye[0] - s.lastEye[0], eye[1] - s.lastEye[1], eye[2] - s.lastEye[2] };
		const float dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
		if (dl <= SMEAR_CUT_M)
			for (int i = 0; i < 3; i++)
				v[i] = d[i] / dt;
	}
	memcpy(s.lastEye, eye, sizeof(s.lastEye));
	s.haveEye = true;
	const float speed = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	float k = 0.0f;
	if (speed > SMEAR_MIN_SPEED) {
		k = 1.0f;
		if (speed < SMEAR_MAX_SPEED)
			k = (speed - SMEAR_MIN_SPEED) / (SMEAR_MAX_SPEED - SMEAR_MIN_SPEED);
	}
	if (k > SMEAR_MAX_ALPHA)
		k = SMEAR_MAX_ALPHA;
	s.speedK = k;
	if (speed > 0.0f) {
		// Into the camera's frame, y down the screen.
		s.vel[0] = (v[0] * right[0] + v[1] * right[1] + v[2] * right[2]) / speed;
		s.vel[1] = -(v[0] * up[0] + v[1] * up[1] + v[2] * up[2]) / speed;
		s.vel[2] = (v[0] * fwd[0] + v[1] * fwd[1] + v[2] * fwd[2]) / speed;
	}

	// The nitrous ramp: up 2 a GameCube frame while it burns, down 1 after.
	const float frames = dt * GC_FPS;
	if (!nos) {
		s.look = false;
		if (s.nosState != 0) {
			s.nosState = 2;
			s.look = true;
		} else {
			s.en4 = s.en5 = false;
		}
	} else {
		if (s.nosState == 0) {
			s.nosT = 0.0f;
			s.nosState = 1;
		}
		s.look = true;
		s.en4 = s.en5 = true;
	}
	if (s.nosState == 1) {
		s.nosT += 2.0f * frames;
		if (s.nosT >= NOS_TIMER) {
			s.nosT = NOS_TIMER;
			s.nosState = 3;
		}
	} else if (s.nosState == 2) {
		s.nosT -= frames;
		if (s.nosT < 1.0f) {
			s.nosState = 0;
			s.nosT = 0.0f;
		}
	}
	if (s.look) {
		s.alpha45[0] = s.nosT * 8.0f / NOS_TIMER;
		s.alpha45[1] = s.nosT * 4.0f / NOS_TIMER;
	}
}

// Screen pixels (400x240, y down) to the top target's clip space, which is turned like the
// panel (citro2d's Mtx_OrthoTilt).
static void toClip(float sx, float sy, float* cx, float* cy) {
	*cx = 1.0f - sy / 120.0f;
	*cy = 1.0f - sx / 200.0f;
}

// Sets TEV stage `id` with the constant `rgba` (0xAABBGGRR); its alpha comes from `asrc`.
static C3D_TexEnv* stage(int id, GPU_COMBINEFUNC func, GPU_TEVSRC a, GPU_TEVSRC b,
	GPU_TEVSRC c, GPU_TEVSRC asrc, u32 rgba) {
	C3D_TexEnv* env = C3D_GetTexEnv(id);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_RGB, a, b, c);
	C3D_TexEnvFunc(env, C3D_RGB, func);
	C3D_TexEnvSrc(env, C3D_Alpha, asrc, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
	C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
	C3D_TexEnvColor(env, rgba);
	return env;
}

// Copies the eye's colour buffer into s.tex and binds `target` again. It goes a tile row
// (8 lines) at a time, the gap padding 240 pixels out to the texture's 256.
static void capture(C3D_RenderTarget* target) {
	const u32 rows = target->frameBuf.height;
	const u32 line = PANEL_W * 8 * 4;
	const u32 gap = (TEX_W - PANEL_W) * 8 * 4;
	// The split must flush: the copy submits the draws so far without flushing them, and a
	// real 3DS can then read the command list before the cache is written back.
	C3D_FrameSplit(GX_CMDLIST_FLUSH);
	C3D_SyncTextureCopy((u32*)target->frameBuf.colorBuf, GX_BUFFER_DIM(line >> 4, 0),
		(u32*)s.tex.data, GX_BUFFER_DIM(line >> 4, gap >> 4), line * (rows / 8),
		GX_TRANSFER_RAW_COPY(1));
	C3D_FrameDrawOn(target);
}

const C3D_Tex* smear_capture(C3D_RenderTarget* target, bool copied) {
	if (!target || !bindBuffer(target->frameBuf.height))
		return NULL;
	if (!copied)
		capture(target);
	return &s.tex;
}

const C3D_Tex* smear_texture(void) {
	return bindBuffer(PANEL_H) ? &s.tex : NULL;
}

bool smear_draw(C3D_RenderTarget* target) {
	if (s.speedK < 1.0f / 255.0f || !target || !init() || !bindBuffer(target->frameBuf.height))
		return false;
	if (s.ringUsed + N_SMEARS * 4 > RING_VERTS)
		return false;

	// Each copy's colour and alpha, packed with ORs as the GameCube does: the sixth copy's
	// blue of 270 spills into its green. Kept on purpose.
	const float bonus = s.look ? SMEAR_NOS_ALPHA : 1.0f;
	const float distK = s.look
		? s.nosT * (SMEAR_DIST_NOS - SMEAR_DIST_BASE) / NOS_TIMER + SMEAR_DIST_BASE
		: SMEAR_DIST_BASE;
	static const float kAlpha[4] = { 50.0f, 35.0f, 28.0f, 17.0f };
	SmearVert* q = s.ring + s.ringFrame * RING_VERTS + s.ringUsed;
	u32 rgba[N_SMEARS];
	int n = 0;
	int first = s.ringUsed;
	for (int i = 0; i < N_SMEARS; i++) {
		if (i == 4 && !s.en4) continue;
		if (i == 5 && !s.en5) continue;
		const float a = i < 4 ? kAlpha[i] : s.alpha45[i - 4];
		const u32 alpha = (u32)(int)(a * s.speedK * bonus);
		if (!alpha)
			continue;
		u32 c[3];
		for (int j = 0; j < 3; j++)
			c[j] = (u32)(SMEAR_RGB - (s.look ? i * kSub[j] : 0));
		const u32 gx = alpha | c[2] << 8 | c[1] << 16 | c[0] << 24;   // GX order, to 0xAABBGGRR
		rgba[n] = (gx >> 24) | ((gx >> 8) & 0xFF00u) | ((gx << 8) & 0xFF0000u) | (gx << 24);

		// The quad in the GameCube's 640x480, then scaled to 400x240.
		const float D = kDist[i] * distK * SMEAR_DIST_MUL;
		const float x = s.vel[0], y = s.vel[1], z = s.vel[2];
		float l = (x + z) * D, t = (y + z) * D;
		float r = GC_W + (x - z) * D, b = GC_H + (y - z) * D;
		r = l + fabsf(r - l);
		b = t + fabsf(b - t);
		const float sx[2] = { l * (400.0f / GC_W), r * (400.0f / GC_W) };
		const float sy[2] = { t * (240.0f / GC_H), b * (240.0f / GC_H) };
		// Strip order (l,t) (r,t) (l,b) (r,b); each corner shows the matching corner of
		// the screen.
		for (int k = 0; k < 4; k++) {
			const int ix = k & 1, iy = k >> 1;
			SmearVert* p = &q[n * 4 + k];
			toClip(sx[ix], sy[iy], &p->x, &p->y);
			float ux, uy;
			toClip(ix ? 400.0f : 0.0f, iy ? 240.0f : 0.0f, &ux, &uy);
			p->u = (ux + 1.0f) * 0.5f;
			p->v = (uy + 1.0f) * 0.5f;
		}
		n++;
	}
	if (!n)
		return false;
	s.ringUsed += n * 4;
	GSPGPU_FlushDataCache(q, sizeof(SmearVert) * 4 * n);

	capture(target);

	C3D_BindProgram(&s.prog);
	C3D_AttrInfo* ai = C3D_GetAttrInfo();
	AttrInfo_Init(ai);
	AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 2);
	AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 2);
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, s.ring + s.ringFrame * RING_VERTS, sizeof(SmearVert), 2, 0x10);
	// The screen's part of the texture: 240 of its 256 columns and the top 400 of its 512
	// rows (t = 1 is the buffer's first row). 800 of 1024 is the same share.
	C3D_FVUnifSet(GPU_VERTEX_SHADER, s.uMap0, (float)PANEL_W / TEX_W, (float)PANEL_H / TEX_H,
		0.0f, 1.0f - (float)PANEL_H / TEX_H);
	C3D_CullFace(GPU_CULL_NONE);
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
	model3d_post_pass_prime();   // keeps the world's fog off these quads on real hardware
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
		GPU_ZERO, GPU_ONE);
	C3D_ProcTexBind(0, NULL);
	C3D_TexBind(0, &s.tex);
	// Luminance in the TEV. DOT3 gives 4 (a - 1/2).(b - 1/2), so stage 0 makes t/2 + 1/2
	// and stage 1 dots it with 1/2 + w/2, leaving t.w. Stage 2 adds 16/255 and stage 3
	// multiplies by the copy's colour.
	stage(0, GPU_MULTIPLY_ADD, GPU_TEXTURE0, GPU_CONSTANT, GPU_CONSTANT, GPU_CONSTANT,
		0xFF808080u);
	stage(1, GPU_DOT3_RGB, GPU_PREVIOUS, GPU_CONSTANT, GPU_CONSTANT, GPU_PREVIOUS,
		0xFF000000u | (u32)(0.5f * 255 + 0.098f * 127.5f + 0.5f) << 16 |
		(u32)(0.5f * 255 + 0.504f * 127.5f + 0.5f) << 8 | (u32)(0.5f * 255 + 0.257f * 127.5f + 0.5f));
	stage(2, GPU_ADD, GPU_PREVIOUS, GPU_CONSTANT, GPU_CONSTANT, GPU_PREVIOUS, 0xFF101010u);
	for (int i = 4; i < 6; i++)
		C3D_TexEnvInit(C3D_GetTexEnv(i));
	for (int i = 0; i < n; i++) {
		// Stage 0 passes the copy's alpha down; stage 3 has its colour.
		C3D_TexEnvColor(C3D_GetTexEnv(0), 0x00808080u | (rgba[i] & 0xFF000000u));
		stage(3, GPU_MODULATE, GPU_PREVIOUS, GPU_CONSTANT, GPU_CONSTANT, GPU_PREVIOUS, rgba[i]);
		C3D_DrawArrays(GPU_TRIANGLE_STRIP, first + i * 4, 4);
	}

	for (int i = 0; i < 6; i++)
		C3D_TexEnvInit(C3D_GetTexEnv(i));
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
		GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
	C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
	return true;
}

void smear_world_buffer(bool on) {
	if (on) {
		if (s.own || fepost_target() || g_display.b.racingRes == DISPLAY_RES_AUTO)
			return;
		s.own = vramAlloc(TEX_W * TEX_H * 4);
		s.ownVram = s.own != NULL;
		char b[120];
		snprintf(b, sizeof(b), "smear: the capture in VRAM of its own while the world is open, "
			"512 KB (%lu KB free)", (unsigned long)(vramSpaceFree() >> 10));
		if (s.own)
			say(b);
	} else if (s.own && s.ownVram) {
		vramFree(s.own);
		s.own = NULL;
		s.ownVram = false;
		memset(&s.tex, 0, sizeof(s.tex));
	}
}

void smear_debug(float* speedK, float* nosT, int* nosState) {
	if (speedK) *speedK = s.speedK;
	if (nosT) *nosT = s.nosT;
	if (nosState) *nosState = s.nosState;
}
