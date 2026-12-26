// The retail particle system ("Acid", after its AcidEmitter chunk names): the
// floating mode icons, ground rings and smoke that mark every event, shop and
// bank, the industrial smoke stacks, the bits a knocked-loose prop throws, and a
// car's nitrous purge.
//
// The effects are data, not code. tools/afx_pack.py writes ACIDFX.nfsa next to
// the world: the AcidEmitterData templates byte for byte, the placed emitters
// out of STREAM<track>.BUN, the trigger groups, and their textures. This module
// is the runtime half, transcribed from SPEED2.EXE:
//
//   TriggerEmitter   0x491e50  spawning, both cone modes, the per-emitter
//                              xorshift stream in retail's draw order
//   DoTimeStep       0x492e10  ageing, drag, gravity, atlas animation, the
//                              on/off timers and the condition gate
//   RenderEffects    0x48bdf0  colour and size curves, the screen-size clamp,
//                              upright billboards (list 0) and oriented quads
//                              (list 1)
//   SetEffectLocation 0x6054b0 / 0x602220  the trigger slots
//
// Not here: tyre smoke and sparks, the per-player visibility masks, and the
// smaller pool of the PC's lowest detail setting.
#ifndef AFX_H
#define AFX_H

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

// The trigger slots, one per marker kind, in the order of UpdateTriggerEffects'
// table (SPEED2.EXE 0x802300); afx_pack.py writes the groups in the same order.
//
// AFX_SLOT_DVD (XEE_DVD) is never lit, as in retail: the table matches it to
// trigger zone type 8, which GetTriggerZoneType (0x500DE0) never returns.
enum {
	AFX_SLOT_CIRCUIT = 0,
	AFX_SLOT_DRAG,
	AFX_SLOT_STREET,
	AFX_SLOT_DRIFT,
	AFX_SLOT_SPRINT,
	AFX_SLOT_URL,
	AFX_SLOT_SHOWCASE,
	AFX_SLOT_WORLD_CHALLENGE,
	AFX_SLOT_SUV,
	AFX_SLOT_DVD,
	AFX_SLOT_GAME_TIP,
	AFX_SLOT_BANK,
	AFX_SLOTS
};

// The camera the particles face. right/up/fwd are the view's world-space basis
// (unit, right-handed: right = fwd x up). projScale is screen pixels per unit
// of size/depth on the 240-line top screen, which is what the per-emitter
// maximum screen size is measured against.
typedef struct {
	float eye[3];
	float right[3];
	float up[3];
	float fwd[3];
	float projScale;
} AfxView;

typedef struct Afx Afx;

// Where log lines go (NULL for nowhere).
void afx_set_log(void (*sink)(const char* msg));

// Opens the pack at `path`. NULL, with a line in the log, when it is absent or
// malformed; the world has to run without it.
Afx* afx_open(const char* path);
void afx_close(Afx* a);

// Turns on the emitters gated by scenery condition `hash`: FREE_ROAM,
// FREE_ROAM_STAGE0 or FREE_ROAM_STAGE0A, as bStringHash (0x5d7440). 0 turns
// every gated emitter off; emitters with no condition run regardless.
// `also` is a second condition (0 for none). PORT: the stage 0 career puts
// FREE_ROAM there too, so the shops' circles show before the first garage
// visit; retail lists only the stage 0 name.
void afx_set_condition(Afx* a, u32 hash, u32 also);

// The particle-effects option (retail g_ParticleSystemEnable). Off, only
// templates marked for low detail (+0x21) spawn. Particles already alive live
// out their time.
void afx_set_particles(bool on);

// Puts trigger slot `slot` at `pos`, the zone's entry point; the caller
// resolves a zero Z to the ground first. A slot already within a millimetre of
// `pos` is left alone; one that moves is cleared, particles and all, and its
// group copied afresh (retail SetEffectLocation).
void afx_set_trigger(Afx* a, int slot, const float pos[3]);
// Removes the slot's emitters and every particle they own at once (0x602220).
void afx_clear_trigger(Afx* a, int slot);

// Advances everything by `dt` seconds. `view` is the camera position: an emitter
// only spawns while it is within its own maximum distance of it.
void afx_update(Afx* a, float dt, const float view[3]);

// Draws into the current target, after the opaque world. Leaves the GPU's
// shader, attribute and TEV state changed, which the caller's 2D pass
// (C2D_Prepare) resets; blend and depth it puts back itself, because
// C2D_Prepare does not.
void afx_draw(Afx* a, const C3D_Mtx* vp, const AfxView* view);

// Emitters carried by props (smokeable.c), such as the crash barrels' water or
// the greenhouse door's glass. afx_attach starts a copy of each member of the
// pack's prop group `group` at `m` (rows: x, y, z axes, then the position; m[15]
// 1) and writes their handles to `out`. Returns how many started: 0 for a group
// the pack does not have or with every prop emitter busy. (Retail
// Smokeable::Awaken 0x801D4CE4 and AddAutoEmitter 0x800C1208.)
#define AFX_PROP_EMITTERS 4
int afx_attach(Afx* a, u32 group, const float m[16], s16 out[AFX_PROP_EMITTERS]);
// Sets where the emitter is now (`m`) and the velocity its particles inherit
// (`vel`); NULL leaves either as it was (ServiceEmitters 0x801D4418).
void afx_attach_move(Afx* a, s16 h, const float m[16], const float vel[3]);
// The prop is gone: the emitter stops; its particles live out their lives.
void afx_detach(Afx* a, s16 h);

// A car's effects (carfx.c: the nitrous purge spray). Their pack,
// GLOBAL/CARFX.nfsa, has no placed emitters or groups, only templates, which
// these take by index.
int afx_tmpl_count(const Afx* a);
// The template's +0x5c: which of CarRenderInfo's position lists its copies
// fire at (28 the purge's hood nozzles, 29 its wheel nozzles).
u32 afx_tmpl_pos_type(const Afx* a, int tmpl);
// A copy of template `tmpl` in one of the attach slots, as afxCopyEmitter
// leaves it: never emitting on its own, only through afx_burst. -1 when no
// slot is free. afx_detach lets it go.
s16 afx_car_emitter(Afx* a, int tmpl);
// Fires one burst from an afx_car_emitter copy (CarRenderInfo::TriggerEffect):
// the copy moves to `m` (rows as afx_attach), inherits `vel` (NULL to leave it)
// and spawns `intensity` seconds' worth of particles at once. `color` (16
// floats, kept by the caller; NULL for the template's) is the colour cubic they
// are drawn with, as the purge parts' tints are.
void afx_burst(Afx* a, s16 h, const float m[16], const float vel[3], float intensity,
	const float* color, const float view[3]);

// For the status readout: live emitters (placed, trigger copies and props')
// and particles.
void afx_stats(const Afx* a, int* emitters, int* particles);

// Debug: the quads the last afx_draw() put up (-1 when it had none), and their
// summed area in px^2 on the top screen.
int afx_last_quads(const Afx* a);
float afx_last_area(const Afx* a);
// PORT: an extra cap on a particle's on-screen size, in 240-line pixels (0 = the
// template's only). Shipped off: a cap saves fill near a marker, but its ring
// visibly shrinks up close.
#define AFX_SCREEN_CAP_3DS 0.0f
void afx_set_screen_cap(float px);
// Skips particles and texels too faint to change the picture (default on).
void afx_set_lean(bool on);
// Debug: up to `max` of emitter `h`'s particles: position, life fraction (0 new,
// 1 dying), colour (0..255) and size. Returns how many.
int afx_probe(const Afx* a, s16 h, int max, float (*pos)[3], float* tl, float (*col)[4],
	float* size);

#endif
