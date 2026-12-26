// A frontend room's picture, kept from one frame to the next to save GPU time.
// The rooms are fixed shots (the cameras do not move, the rooms are opaque and
// baked), so only the turntable and the car on it change. The room without its
// turntable (model3d_draw_scene_part) is drawn once and its colour and depth
// copied aside; every frame after that the GPU's transfer engine puts the copy
// back and the turntable and the car are drawn over it. Redrawing a room costs
// over 5 ms of GPU a frame on each screen.
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

typedef enum {
	FECACHE_TOP,      // fe_post.c's scene target
	FECACHE_BOTTOM,   // the lower panel's own
	FECACHE_SLOTS
} FeCacheSlot;

// What a picture depends on, compared whole. `gen` is the caller's count of
// rooms loaded, so a room loaded where the last one was freed is not taken
// for it. Build it from a zeroed struct: the padding is compared too.
typedef struct {
	const void* scene;
	u32 gen;
	C3D_Mtx vp;
	float ambient, gain, invGamma;
	const C3D_RenderTarget* target;
} FeCacheKey;

// True when `slot` holds the picture drawn under `key`: fecache_restore()
// then stands in for the clear and the room.
bool fecache_hit(FeCacheSlot slot, const FeCacheKey* key);

// Queues the copy of `slot`'s picture back into `t`, the whole of its colour
// and depth buffers, after the GPU's commands so far.
void fecache_restore(FeCacheSlot slot, C3D_RenderTarget* t);

// Queues a copy of `t` as its commands so far leave it, as `slot`'s picture
// under `key`. The VRAM is taken on the first call and kept; false, logged
// once, without it, and the room then has to be drawn every frame.
bool fecache_store(FeCacheSlot slot, C3D_RenderTarget* t, const FeCacheKey* key,
	void (*log)(const char*));

// Forgets every picture but keeps the VRAM, so the next frame draws its rooms
// afresh.
void fecache_drop(void);
// Forgets them and gives their VRAM back for the world to use, as
// fepost_release() does; the next fecache_store() takes it again.
void fecache_release(void);
