// Light Trails, and the Over Bright and Depth of Field passes that share its buffers. All
// three are SPEED2.EXE display options. See trails.c.
//
// Call trails_frame() once a frame. Then for each eye: trails_begin() before the flare pass
// (every carlights_draw() and carlights_world_draw() of the main view), trails_end() after
// it, and trails_post() at the end of the view.
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

// Where this module's log lines go.
void trails_set_log(void (*sink)(const char* msg));

// Starts a frame, `dt` seconds after the last. `on`: Light Trails and Light Glow are both set
// and the world is drawn. `overBright`: Over Bright is set too, so the buffer is added in
// trails_post() instead of trails_end().
void trails_frame(bool on, bool overBright, float dt);

// Call before eye `eye`'s flare pass (0 the top screen or left eye, 1 the right), with
// `eyeTarget` bound and its 3D drawn. Fades the eye's trail buffer and binds it in place of
// `eyeTarget`, with a copy of its depth. False when the trails are off or have no buffer:
// draw the flares on `eyeTarget` and do not call trails_end().
bool trails_begin(C3D_RenderTarget* eyeTarget, int eye);

// Call after the flare pass if trails_begin() returned true. Adds the buffer over
// `eyeTarget` (unless Over Bright leaves that to trails_post()) and binds `eyeTarget` again,
// with the world's depth test and blend.
void trails_end(C3D_RenderTarget* eyeTarget, int eye);

// Over Bright, at the end of eye `eye`'s view and before the horizon fog: adds the frame's
// glow to the trail buffer and the buffer to `eyeTarget`, which is left bound. False, and
// nothing drawn, when Over Bright is off or the eye's buffer was not drawn this frame.
bool trails_post(C3D_RenderTarget* eyeTarget, int eye);

// Depth of Field, at the end of the eye's view before the Bleach Bypass grade, with
// `eyeTarget` bound and its depth buffer intact. Blurs what lies outside the camera's sharp
// span: `focus` is its middle and `span` its length, in metres (nis_dof()). `depthAt` turns
// a view depth into a depth buffer value (the world's projection through
// C3D_DepthMap(true, -1, 0)); `nearZ` and `farZ` are that projection's planes. Leaves
// `eyeTarget` bound with the world's depth test and blend. False when nothing was drawn.
bool trails_dof(C3D_RenderTarget* eyeTarget, float focus, float span, float nearZ,
	float farZ, float (*depthAt)(float z));

// Frees every buffer. Call outside a frame, when the world closes.
void trails_release(void);

// Makes the left eye's buffer in VRAM at world entry, before the textures fill it, if `want`.
// `width` is the eye target's (240) and `rows` its tallest: 800 with Resolution Auto
// (stereo.h), else 400. Falls back to 400 if 800 does not fit.
void trails_world_buffer(bool want, u16 width, u16 rows, GPU_DEPTHBUF depthFmt);
