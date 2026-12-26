// Bleach Bypass: the visual treatment's colour grade over the 3-D view
// (SPEED2.EXE's g_BleachByPassEnable, FUN_005c68d0). See bleach.c.
//
// Call bleach_draw() for each eye at the end of the view: after the horizon
// fog, before trails_post() (Over Bright reads the graded frame).
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

// Where this module's few log lines go.
void bleach_set_log(void (*sink)(const char* msg));

// Grades `eyeTarget` in place (a 240x400 RGBA8 eye, bound, its 3-D drawn) and
// leaves it bound, with the depth test and blend as the world's passes expect.
// `haze` and `tint` (NULL for none) are the RGB of the rain haze's and the
// screen tint's quads. The PC lays those under the grade, so they are drawn here
// first and the caller must leave them out of its 2D. False when no grade was
// drawn (no capture buffer or shader).
bool bleach_draw(C3D_RenderTarget* eyeTarget, const u8* haze, const u8* tint);
