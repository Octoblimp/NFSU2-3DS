// The frontend's top screen as SPEED2.EXE presents it: the room and the car are
// drawn into a target of their own, then the PC's screen filters (the overbright
// glow) go over them and the result is boxed down to the panel. Without it the
// frontend draws straight onto the panel's target. fepost_mode() sets the size of
// the target and of the glow.
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

// Makes the scene target, the filter targets and the shader, once. The scene
// buffer has room for `maxSx` x `maxSy` times the panel's 240x400 (1 or 2 each).
// False, logged, without the VRAM or the shader; later calls repeat that answer
// without trying again until fepost_release().
bool fepost_init(void (*log)(const char*), int maxSx, int maxSy);
// Gives the targets' VRAM back while the world is open, when the frontend does not
// draw. Call outside a frame: citro3d will not free a target inside one. The next
// fepost_init() makes them again; the shader and the quad stay.
void fepost_release(void (*log)(const char*));

// The layout from the next fepost_begin() on. The scene is `sx` x `sy` times the
// panel (1 or 2 each, at most what fepost_init() made room for); 2 along the
// panel's 240 doubles the vertical resolution, which smooths a side-on car's
// sills. The glow is the panel's size over `glowDiv` (1 or 2).
void fepost_mode(int sx, int sy, int glowDiv);

// Opens the frame's scene: binds the scene target and sets the viewport to the
// scene's part of it. With `clear` it is first cleared, colour black and depth 0;
// without, the caller puts the whole of both buffers back itself (fe_cache.h).
// Flush citro2d's batch first (sceneBegin()).
void fepost_begin(bool clear);

// The scene target, for fe_cache.c to copy; NULL before fepost_init().
C3D_RenderTarget* fepost_target(void);

// Binds the scene target again, with its viewport, after something inside the
// 3D has bound another (the reflection's faces).
void fepost_bind(void);

// With `filters`, called after the car's body and before its neon and flares:
// makes the glow from the scene so far, then binds the scene target again.
// Returns the RGB gain to draw those lights at, for carneon_draw() and
// carlights_draw(): on the PC they build up in the glow's buffer over several
// frames, and the gain stands in for that (fe_post.c). NULL without the filters
// or the glow's VRAM: draw the lights as the world does.
const float* fepost_glow(bool filters);

// Runs the screen filters (with `filters`; otherwise the scene alone) and draws
// the result into `out`, the panel's own 240x400 target. `out` is left bound, its
// colour written everywhere and its depth 0, as the 2D after it expects. Makes the
// glow first if fepost_glow() has not. Restores citro3d's depth map and the 3D's
// depth test, and turns off the texture units the filters borrowed.
void fepost_end(C3D_RenderTarget* out, bool filters);
