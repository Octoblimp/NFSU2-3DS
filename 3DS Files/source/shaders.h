// The shared shader blob: every vertex program drawn in the world, in one file.
//
// citro3d uploads a program's whole code blob whenever the next program bound comes
// from another DVLB (C3D_BindProgram compares the DVLPs), and drains the pipeline
// around it. An in-world frame switches programs about 110 times, so with a blob
// each most of those switches would pay for an upload. From one blob, worldsh (the
// Makefile's SHADER_GROUP), a switch only reconfigures the entry point, the output
// map and the program's constants.
//
// The order is the Makefile's SHADER_GROUP order: keep the two the same.
#pragma once
#include <3ds.h>

typedef enum {
	SHADER_SCENE,      // scene.v.pica: the world's sections, the skydome
	SHADER_SCENEHL,    // scenehl.v.pica: the projected headlight
	SHADER_SCENERF,    // scenerf.v.pica: the road's reflection
	SHADER_CARSH,      // carsh.v.pica: the in-world car's harmonics light
	SHADER_CARENV,     // carenv.v.pica: the in-world car's reflection
	SHADER_CAR,        // car.v.pica: the frontend car
	SHADER_ENVMAP,     // envmap.v.pica: the env sphere's fold
	SHADER_PARTICLE,   // particle.v.pica: flares, shadows, neon, fog, effects
	SHADER_POST,       // post.v.pica: full-screen passes
	SHADER_CARGE,      // carge.v.pica: the in-world car's gloss + reflection
	SHADER_COUNT
} ShaderId;

// The program's DVLE in the shared blob, or NULL if the blob would not parse. Owned
// here and never freed.
DVLE_s* shaders_get(ShaderId id);
