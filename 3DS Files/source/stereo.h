// Stereoscopic 3D on the top screen, and the 800x240 wide mode that shares its memory.
//
// PORT: the PC has no stereo. The world is drawn once per eye through
// Mtx_PerspStereoTilt: the left eye into the top screen's own target, the right into one
// that shares its depth buffer. The 2D over it (HUD, Engage tab, pause menu, EA Trax popup)
// is drawn once into an overlay, which is laid over both eyes a few pixels apart so it
// stands in front of the street. Only the world is in stereo; the frontend's car and room
// stay flat (the panel shows the left image to both eyes).
//
// How it looks, from the 3D slider and the steps in display.h's stereo settings:
//   depth  how far apart the eyes' images of the far distance are, up to
//          STEREO_PX_PER_DEPTH pixels a step at the slider's top
//   focus  how far ahead of the camera the screen's plane sits: nearer than
//          that stands out of the screen, further in
//   HUD    how far the 2D stands out of the screen, STEREO_PX_PER_HUD a step
//          shared between the eyes
// The eyes' separation is worked out from the depth in pixels, so the far
// distance stays as deep whatever the chase camera's field of view.
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#define STEREO_PX_PER_DEPTH 1.2f   // pixels of the far distance's separation a depth step
#define STEREO_FOCUS_MIN    1.2f   // the screen's plane at focus 0, in metres
#define STEREO_FOCUS_STEP   0.8f   // and further a focus step: 5.2 m at the
                                   // default 5, about the chase camera's car,
                                   // which then sits in the screen's plane
#define STEREO_PX_PER_HUD   1.0f   // the 2D's separation a HUD step
// 3-D Style Pop Out: the screen's plane goes this many metres further ahead, and the far
// distance's separation is cut by the same ratio. The picture keeps Into Screen's range of
// depth but moves forward, so the car and the road near it stand out of the screen. The HUD
// moves out by as much as the car does, so it stays in front.
#define STEREO_POP_EXTRA    15.0f

// Creates the top screen's target. Call before stereo_init(), which pairs with it. Its
// buffers are also big enough for the wide mode and the 2D's overlay (see stereo.c). If
// VRAM is short it is a plain 240x400 target and there is no wide mode.
C3D_RenderTarget* stereo_top_create(u32 transferFlags);

// Whether this frame's top screen is 800x240 (Display > Resolution > Auto with no 3-D
// showing). The target is then 800 rows tall, its 2D still laid out as 400x240. Decided by
// stereo_frame_start(), before the frame's clears.
bool stereo_wide(void);

// Sets the top screen's depth format, D24 or D24S8. Safe between frames (main.c's
// g_leanDepth).
void stereo_set_depth_fmt(GPU_DEPTHBUF fmt);

// Makes the right eye's target, the overlay and its shader. Call once, outside a frame;
// they are kept. False, with the reason logged, when VRAM, linear memory or the shader is
// missing: the top screen then stays flat.
bool stereo_init(void (*log)(const char*), C3D_RenderTarget* left, u32 transferFlags);

// Right after the frame's clears: nothing of last frame's stereo carries over.
// Also turns the panel's 3D mode on or off as display.h's setting asks.
void stereo_frame_start(void);

// Whether this frame's world goes down twice: the setting on, the 3D slider
// up and the targets made. `allowed` false keeps it flat whatever those say.
// Works out this frame's separations.
bool stereo_world_begin(bool allowed);

// Eye `eye`'s projection (0 the left, 1 the right) for a view whose
// horizontal half-angle has tangent `tanHalfX`: the eye's offset for
// model3d_camera_up_stereo(), signed, and the screen plane's distance.
void stereo_eye(int eye, float tanHalfX, float* iod, float* screen);

// Whether the right eye still fits in the GPU's command buffer. Call after the left eye's
// 3D and full-screen passes. The whole frame shares one buffer (C3D_Init's) and libctru
// panics if it overruns, so this wants room for as much as the left eye wrote plus a
// quarter, and STEREO_CMD_RESERVE words for the 2D, the bottom screen and the frame's end.
// False makes the rest of the frame flat.
#define STEREO_CMD_RESERVE 0x8000
bool stereo_right_fits(void);

// Starts the right eye, after stereo_right_fits(): clears its target to `clearColour`
// (C2D_Color32), the shared depth and the overlay, then binds the right eye's target.
void stereo_right_begin(u32 clearColour);

// The right eye's target, for C2D_SceneBegin(); NULL before stereo_init().
C3D_RenderTarget* stereo_right(void);

// From here to stereo_composite(), the top screen's 2D goes into the overlay:
// sceneBegin() hands its target to stereo_scene_begin() first.
void stereo_overlay_begin(void);

// Binds the overlay for citro2d in place of the top screen when `target` is the left eye's
// and the overlay is open; in wide mode, sets the top target up for 400x240 2D. Returns
// false, having done nothing, when neither applies.
bool stereo_scene_begin(C3D_RenderTarget* target);

// Lays the overlay over both eyes, the HUD's separation apart, and closes it. Does nothing
// if it was not opened this frame. Leaves citro2d ready to draw, with C3D_Init's blend and
// a depth test that always passes.
void stereo_composite(void);

// The config's DbgStereo and DbgStereoSwap (main.c): the slider as if at
// `slider` when it is above 0, and with `swap` each eye on the other side.
// With the slider set here, the log gets a "stereo check" now and then: the
// eyes' separations measured from the framebuffers, against the set ones.
void stereo_debug(float slider, bool swap);

// One line for the debug log: the setting, the slider and the separations.
void stereo_describe(char* out, int outSize);

// Debug: describes the top screen as the display controller scans it out: the GSP's
// framebuffer format word (bit 5 set: the right eye comes from the right framebuffer), the
// two buffers it shows and each one's mean green, the slider and whether the right eye was
// drawn. `left` and `right`, when given, get the shown buffers (NULL for an address the CPU
// can't read).
void stereo_present_probe(char* out, int outSize, const u8** left, const u8** right);

// Debug: the mean green of the shown left buffer, cheap enough for every few frames.
// `left`, when given, gets that buffer (or NULL).
unsigned stereo_shown_green(const u8** left);
