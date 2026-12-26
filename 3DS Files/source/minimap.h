#pragma once
#include <3ds.h>
#include <citro2d.h>
#include <stdbool.h>

#include "trackmap.h"

// The minimap on the bottom screen: the city map round the car, with markers for shops,
// events, racers and the GPS target. minimap_draw() is retail's round one;
// minimap_draw_view() can also fill a rectangle, pan and zoom.
//
// Retail's code (Speed.elf)
//   Minimap::Minimap                              0x80115CBC
//   Minimap::Tick                                 0x80115FBC
//   Minimap::GetScreenPositionForWorldCoordinate  0x8011668C
//   Minimap::AddUnlockedTriggerZone               0x80115B6C
//   MinimapElement::Update                        0x801156F4
//   MinimapWrapper::UpdateGPS                     0x8010EEB8
//
// Placement
//   artX = (worldX - originX) / span
//   artY = (originY - worldY) / span      originY is the art's top edge
//   window = 0.3 / zoom                   the share of the art shown across the panel
// The window is centred on the car. The origin, span and zoom come from the track's record
// (+0xAC / +0xB0 / +0xB4 / +0xC0, see trackdb.h).
//
// Rotation
// The map turns with the car only when the Explore Map Mode option (FEDatabase+0x5A) is
// Rotate, which is retail's default (GameplaySettings::Default, 0x80130B88).
//
// What the port does differently
//   * Retail's minimap is a 128-unit inset over the 3D view. Here it is the biggest circle
//     the panel holds, at retail's scale: the same stretch of city, drawn larger.
//   * The mask's and ring's alphas are translucencies meant for the 3D view. The panel has
//     only black behind it, so they are rescaled to opaque at load (texpack.h) and only
//     the shapes are used.
//   * Retail pins an off-map icon 0.55 windows out, across the ring. Here it is pinned on
//     the disc's edge (MM_PIN).
//
// Markers
// A trigger zone's marker sits at the middle of the zone's box. Its MinimapElementType
// picks the art and colour, both authored on HUD_SingleRace.fng's indicator widgets:
//
//   element  1      start line                Minimap_Icon_Start_Line  0x059B3EC6
//   element  3, 4   AI racer, player          Minimap_Icon_Car         0xADA85247
//   element  5      showcase                  Minimap_Icon_Cop_star    0x9B34E14C
//   element  6..11  crib and the five shops   Minimap_Icon_Safe_House  0x2CFD5273
//   element 12..18  the seven event types     Minimap_Icon_Circuit     0x25559384
//
// The art is a white shape in a black outline, multiplied by the widget's colour
// (kElementColor), and colour is all that tells the shops apart. That is retail's own
// authoring: only the event types change texture in code, to Minimap_Icon_Cross.
//
// The ring
// MINIMAP_BORDER is one quarter of the ring. Four copies turned by 90 degrees make the
// whole, just outside the mask's disc.
//
// The GPS
// An icon more than a limit away is not drawn: 1 window normally, 10 while the GPS is
// engaged or the career stage is 0. Inside the limit but off the map, it is pinned to the
// edge, so the GPS target always shows. While the GPS is engaged retail also hides every
// other trigger zone's icon (MinimapElement::IsRenderable, 0x801154D8); the caller applies
// that to the marker list.
//
// The target's icon is two Minimap_GPS_Selector rings that grow and fade in a 1600 ms loop
// (script 0x03826A28). The "searching" group, with its satellite icon and error text, is
// drawn by main.c.

// The Explore Map Mode option's values.
typedef enum {
	MINIMAP_MODE_OFF = 0,
	MINIMAP_MODE_STATIC = 1,
	MINIMAP_MODE_ROTATE = 2,
} MinimapMode;

#define MINIMAP_MODE_DEFAULT MINIMAP_MODE_ROTATE

typedef struct Minimap Minimap;

// Loads the map art and the HUD textures. `mapPath` is TRACKS/TRACKMAP<trackId>.BIN,
// `hudBunPath` GLOBAL/InGameCommon.bun, which has the MINIMAP_* art, and `freeRoamBunPath`
// GLOBAL/InGameFreeRoam.bun, which has only the GPS satellite (NULL to go without).
// `originX/originY/span/zoom` are the track record's. `log` may be NULL.
//
// A missing file is logged, not fatal: the panel still draws what it has, and
// minimap_have_map() says whether the map itself loaded. NULL only when out of memory.
Minimap* minimap_open(const char* mapPath, int trackId, const char* hudBunPath,
	const char* freeRoamBunPath, float originX, float originY, float span, float zoom,
	void (*log)(const char*));

void minimap_close(Minimap* m);

// False when TRACKMAP<id>.BIN could not be read. The frame still draws.
bool minimap_have_map(const Minimap* m);

// The loaded map art and its placement, which the in-game world map borrows rather than
// decode the same picture twice. False when no map is loaded; the placement is still
// filled in as long as `m` isn't NULL, and `out` then has no texture.
bool minimap_map_art(const Minimap* m, C2D_Image* out, float* originX, float* originY,
	float* span);

// Retail's MinimapElementType, in MinimapEntityNames' order (Speed.elf 0x8035B884).
// Nothing uses type 2.
typedef enum {
	MINIMAP_ELEM_NONE = 0,
	MINIMAP_ELEM_STARTLINE = 1,
	MINIMAP_ELEM_AIRACER = 3,
	MINIMAP_ELEM_PLAYERCAR = 4,
	MINIMAP_ELEM_SHOWCASE = 5,
	MINIMAP_ELEM_CRIB = 6,
	MINIMAP_ELEM_PAINTSHOP = 7,
	MINIMAP_ELEM_PARTSSHOP = 8,
	MINIMAP_ELEM_ICESHOP = 9,
	MINIMAP_ELEM_PERFORMANCESHOP = 10,
	MINIMAP_ELEM_CARLOT = 11,
	MINIMAP_ELEM_CIRCUITEVENT = 12,
	MINIMAP_ELEM_DRAGEVENT = 13,
	MINIMAP_ELEM_STREETEVENT = 14,
	MINIMAP_ELEM_DRIFTEVENT = 15,
	MINIMAP_ELEM_SPRINTEVENT = 16,
	MINIMAP_ELEM_URLEVENT = 17,
	MINIMAP_ELEM_SUVEVENT = 18,
	MINIMAP_ELEM_COUNT
} MinimapElementType;

// One marker at a world point. `texHash` is one of the MINIMAP_ICON_* textures below (any
// other draws nothing), and `element`, a MinimapElementType, picks its colour.
typedef struct {
	float worldX, worldY;
	u32 texHash;
	u8 element;

	// Which way it faces, in the port's world yaw (0 = world +X, counter-clockwise). Only
	// read when `turns` is set, which is for the other cars; shops and events stay
	// upright.
	bool  turns;
	float heading;

	// Drawn half transparent: retail does this to an AI racer that isn't leading its race
	// (MinimapElement::Update).
	bool  dim;
} MinimapMarker;

// The marker icons, by retail's texture hash. A new one also needs an entry in minimap.c's
// kTexHash.
#define MINIMAP_ICON_SAFE_HOUSE 0x2CFD5273u

// Minimap_Icon_Car, for the AI racers. The player's own is drawn by minimap.c.
#define MINIMAP_ICON_CAR 0xADA85247u

// The career events: CROSS for a sponsor event, CIRCUIT for any other.
#define MINIMAP_ICON_CIRCUIT 0x25559384u
#define MINIMAP_ICON_CROSS   0xB90F50BBu

// Minimap_Icon_Cop_star, for showcases and world challenges (element 5).
#define MINIMAP_ICON_STAR 0x9B34E14Cu

// Swaps in another track's map art and placement, as retail does for a race: every
// TRACKMAP<id>.BIN is the same city plate, with that track's route in white and the rest
// dimmed. Free roam uses 4000, which has no route.
//
// False when the file won't load, which leaves the panel with no map. A track that is
// already up is a no-op.
bool minimap_set_track(Minimap* m, const char* mapPath, int trackId,
	float originX, float originY, float span, float zoom,
	void (*log)(const char*));

// The GPS's state for the frame, see "The GPS" above.
typedef struct {
	bool  engaged;   // GetGPSStatus reads 0..3
	bool  stageZero; // the stage global 0x803BB288 reads 0
	bool  icon;      // the GPS is started: draw the rings at iconX/iconY
	float iconX, iconY;
	u32   ms;        // a free-running millisecond clock for the rings' loop
} MinimapGps;

// Sets the GPS rings' colour, 0xRRGGBB. PORT: a profile option; the default is retail's.
void minimap_set_gps_colour(u32 rgb);

// Draws the round minimap centred in (x, y, w, h), as big as the shorter side allows. The
// target must be the bottom screen, as the scissor is set in its coordinates.
// `headingRad` is the car's world yaw: 0 facing +X, increasing counter-clockwise.
// `markers` may be NULL with a count of 0; the ones too far away are skipped, so the whole
// list can be passed every frame. `gps` NULL means the GPS is idle.
void minimap_draw(Minimap* m, float worldX, float worldY, float headingRad,
	float x, float y, float w, float h, MinimapMode mode,
	const MinimapMarker* markers, int markerCount, const MinimapGps* gps);

// ICON_SATELLITE, for the caller that draws the GPS search group. False when
// InGameFreeRoam.bun didn't give it.
bool minimap_satellite(const Minimap* m, C2D_Image* out);

// PORT: how to frame the panel, for the "3DS bottom screen" option. `centreX/Y` is the
// world point at its centre (the car, unless the player has panned) and `zoomMul`
// multiplies the track's zoom, 2 being twice as close. `rect` fills the whole rectangle,
// with no disc, ring or north indicator; icons off the panel are then dropped, except the
// player's car, which is pinned to the edge.
typedef struct {
	float centreX, centreY;
	float zoomMul;
	bool  rect;
} MinimapView;

// minimap_draw() with a view. `view` NULL is the plain round minimap.
void minimap_draw_view(Minimap* m, float worldX, float worldY, float headingRad,
	float x, float y, float w, float h, MinimapMode mode,
	const MinimapMarker* markers, int markerCount, const MinimapGps* gps,
	const MinimapView* view);

// The player-car arrow (MINIMAP_ICON_CAR, points up), for the compass.
bool minimap_car_art(const Minimap* m, C2D_Image* out);
// The loaded track record's zoom (the window is 0.3 / zoom of the art).
float minimap_track_zoom(const Minimap* m);
// World units per screen pixel, for a panel whose short side is `shortAxisPx` at `zoomMul`,
// to turn a drag into a pan. 0 when nothing is loaded.
float minimap_world_per_px(const Minimap* m, float shortAxisPx, float zoomMul);
