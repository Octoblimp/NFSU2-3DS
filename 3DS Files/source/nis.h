// The in-game NIS ("non-interactive sequence") player: the camera side of the
// scripted scenes (shop entry, race starts, career start).
//
// A scene is a bundle, NIS/Scene_<name>_BundleB.bun: a header (chunk 0x37030: the
// bStringHash, the name, the type and the length in 30 Hz frames) and its EAGL anim
// banks (0x00E34010). Its camera is a DragCameraGroup of the same hash in the
// in-game bundle's NIS camera set (chunk 0x8003B201, LoadCameraSet 0x80069660),
// which IceCameraMover plays against the scene's parameter, time / length.
//
// Ported here: the header, one track of the camera group, and IceCameraMover's
// evaluation of it: the choice of key, the eye, look and lens cubics (SetDesired
// 0x80073FC4, MakeCoeffs 0x801A10D8, GetEye / GetLook / GetFOV 0x80074DD8..), and
// the letterbox (eDisplayLetterBoxes 0x801DA8A4).
// PORT: keys whose ends are shared with a neighbour (KeysShared's blended slope) and
// blend-in keys (+1) are played as unshared hard cuts, and the Car and Hybrid spaces
// as World. Scene space goes through nis_set_scene_matrix().
#ifndef NIS_H
#define NIS_H

#include <stdbool.h>
#include <stdint.h>

#define NIS_MAX_KEYS 16

// One camera key: a move from the [0] values to the [1] values. The offsets are in
// the file's 0x88-byte key.
typedef struct {
	uint8_t flags[4];     // +0 smooth, +1 blend, +2 eye / fov cubic, +3 look cubic
	uint8_t space[2];     // +4 eye, +5 look (0 Car, 1 World, 2 Hybrid, 3 Scene)
	float t;              // +0xC the start, as a share of the scene's length (0..1)
	float tan[2];         // +0x10 tangent scale at the start and the end
	float eye[2][3];      // +0x18
	float look[2][3];     // +0x30
	float lens[2];        // +0x48 lens length, mm
	float focal[2];       // +0x68 the focal distance, metres
	uint8_t aperture[2];  // +0x70 the aperture number, 37 and up shut
	uint8_t letterbox[2]; // +0x72
} NisCamKey;

typedef struct {
	bool loaded;
	uint32_t hash;
	char name[20];
	int type;             // header +0x18 (3 shop enter, 4 career start / shop exit)
	int frames;           // header +0x28
	float length;         // seconds
	int goFrames;         // header +0x2C: when a race start's GO comes, in frames
	int countdownFrames;  // header +0x30: when the countdown starts, in frames
	int keyCount;
	NisCamKey key[NIS_MAX_KEYS];
	int track;            // the camera group's track played, as asked for
	float scene[4][3];    // Scene space (3) -> world, rows as axes, row 3 the origin
} NisScene;

// The camera at one moment of a scene.
typedef struct {
	float eye[3], look[3];
	float fovDeg;         // camera +0xC4 in degrees
	float letterbox;      // each bar's share of the view's height
	float focal;          // the focal distance, metres
	float aperture;       // the aperture number
	int key;              // the index of the key in use
} NisView;

uint32_t nis_hash(const char* s);   // bStringHash
// Loads the header out of `sceneBun` and the camera group of the same hash out of
// `camBun`. False, with `log` told why, when either is missing.
bool nis_load(NisScene* s, const char* sceneBun, const char* camBun, void (*log)(const char*));
// The same with the header out of `chunk` (a .crowd's scene chunk, crowd.h) and a
// chosen camera track (the End NIS candidate's +4).
bool nis_load_mem(NisScene* s, const void* chunk, uint32_t bytes, const char* camBun, int track,
	void (*log)(const char*));
// Where Scene-space (3) keys stand in the world (FindRaceAnimMatricies);
// identity after a load.
void nis_set_scene_matrix(NisScene* s, const float m[4][3]);
// Reads the body of the top-level chunk `want` of the bundle at `path`. The caller
// frees it; NULL when missing.
uint8_t* nis_read_chunk(const char* path, uint32_t want, uint32_t* size);
// The camera at scene time `t` seconds.
void nis_view(const NisScene* s, float t, NisView* v);
// The depth of field the view's lens gives, as the camera's two values: the middle
// of the sharp span (+0xB4, metres) and its length (+0xB8). False, both 0, when the
// aperture is shut (37 and up), as on all but a few keys.
bool nis_dof(const NisView* v, float* focus, float* span);

#endif
