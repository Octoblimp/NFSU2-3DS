#pragma once
#include <3ds.h>
#include <stdbool.h>

// Free roam's world map screen (retail GameWorldMapScreen, UI_InGame_WorldMap.fng):
// zone markers over the city art, a legend that filters them, and a cursor for picking a
// GPS destination. This is the screen's model only. Its parts, by retail name:
//
//   * WorldMapWrapper (the ctor and Tick): one element per radar-visible
//     trigger zone, placed through the zoom region's window over the city art;
//   * SetupList: the legend's rows, one per element type, with the filter
//     each row shows and toggles (PlayerCareerState +0x7F5C, the save's
//     mapFilter);
//   * ScrollZoomRegion over SectionInfoTable's six regions, and the port's
//     free view on top of them (below);
//   * the GPS locator: BuildTriggerList's cursor list for the highlighted row,
//     ScrollGPS, RebuildGPSLocator, and UpdateGPSButtonText's disabled flag.
//
// main.c owns the widgets, the strings, the textures, the dialogs and the pad.

// Marker types, in the legend's order and that of the "%s%d" widget names. SHOWCASE
// holds the showcases (zone type 6) and the world challenges' starts (15), as on the
// minimap. AIRACER is never a zone element: main.c's drawGameMap() draws the AI cars
// straight from the cars, as it does the player's.
typedef enum {
	GAMEMAP_WME_CIRCUIT = 0,
	GAMEMAP_WME_DRAG,
	GAMEMAP_WME_STREET,
	GAMEMAP_WME_DRIFT,
	GAMEMAP_WME_SPRINT,
	GAMEMAP_WME_URL,
	GAMEMAP_WME_SUV,
	GAMEMAP_WME_PAINTSHOP,
	GAMEMAP_WME_PARTSSHOP,
	GAMEMAP_WME_PERFORMANCESHOP,
	GAMEMAP_WME_CARLOT,
	GAMEMAP_WME_ICESHOP,
	GAMEMAP_WME_CRIB,
	GAMEMAP_WME_SHOWCASE,
	GAMEMAP_WME_AIRACER,
	GAMEMAP_WME_COUNT
} GameMapElemType;

// The closest the view zooms: a quarter of the art's side, a little past
// SectionInfoTable's smallest region (171 of 512).
#define GAMEMAP_ZOOM_MIN 0.25f

// Legend slots, and the rows the package has widgets for (DATA_A_1..DATA_D_14).
#define GAMEMAP_SLOTS      16
#define GAMEMAP_ROW_WIDGETS 14
// Only the first seven rows have a sponsor cross widget (DATA_D).
#define GAMEMAP_CROSS_ROWS 7
#define GAMEMAP_MAX_ELEMS  256
#define GAMEMAP_SECTIONS   6
// The save's 16 filter bytes, one per trigger zone type.
#define GAMEMAP_FILTERS    16

// One trigger zone's marker.
typedef struct {
	float worldX, worldY;  // the zone box's midpoint
	u8 wme;                // GameMapElemType
	u8 zoneType;           // trigger zone type, 0..15: the filter's index
	bool hasEvent;         // the zone carries an event record (SetupList's split)
	bool sponsor;          // event +0x34 == 1: drawn with Minimap_Icon_Cross
	int pool;              // widget number within its type, from 1
	const void* zone;      // main.c's zone, handed back to start the GPS
	// Its place on the whole art (0..1, V down), and whether it is on it at all.
	float au, av;
	bool onArt;
	// Set each tick: the canvas centre, and whether it is inside the map's rect.
	float sx, sy;
	bool onMap;
} GameMapElem;

// One legend row, standing for every marker of a type.
typedef struct {
	u8 wme;
	u8 zoneType;           // the type's first zone's: the legend text and filter
	bool sponsor;          // any zone of the type carries a sponsor event
} GameMapRow;

// The whole screen's state.
typedef struct {
	int elemCount;
	GameMapElem elems[GAMEMAP_MAX_ELEMS];
	int rowCount;
	GameMapRow rows[GAMEMAP_SLOTS];
	int highlight;         // the legend's current row
	unsigned char* filter; // the profile's mapFilter[16], 1 = shown

	// The region shown (index into the .c's kSection) and the stage's last one.
	int section, maxSection;
	// PORT: a free view. L and R zoom and the Circle Pad pans, where retail only steps
	// through its fixed regions. It is a square window over the art, `zoom` of its side
	// (1 is the whole art), centred on (viewU, viewV).
	// `sectionPinned` is set while the view came from a region step: `section` is then
	// that step's region. It must not be derived from the window in that case, because
	// the regions overlap and a smaller one often holds a larger one's centre. Once the
	// view moves freely, `section` is the region it is over, for ZOOM_TEXT.
	bool sectionPinned;
	float zoom, viewU, viewV;
	// Set each tick: the window over the art (0..1, V down) and the icon size.
	float u0, v0, u1, v1;
	float iconSize;

	// World position of the art's top-left and the world span it covers (TrackInfo
	// +0xAC / +0xB0 / +0xB4), then the map image's rect in canvas units.
	float originX, originY, span;
	float mapCx, mapCy, mapW, mapH;

	// The GPS cursor: the highlighted row's markers as element indices, the one it is
	// on, and whether the locator is drawn.
	int cursorCount;
	short cursor[GAMEMAP_MAX_ELEMS];
	int cursorAt;
	bool locatorShown;
	bool rebuild;          // rebuild the cursor list on the next tick
	bool gpsDisabled;      // nothing to pick: A does nothing
} GameMap;

// Trigger zone type to marker type, 0xFF for one with no marker
// (retail GetTranslatedZoneType).
u8 gamemap_wme_for_zone_type(int zoneType);

// Resets the map to the full view with no zones. `filter` is the profile's 16 bytes,
// edited in place; the origin and span are the track's, the last four the image's rect.
void gamemap_init(GameMap* m, unsigned char* filter, int careerStage,
	float originX, float originY, float span,
	float mapCx, float mapCy, float mapW, float mapH);

// Adds a trigger zone's marker and returns its index, or -1. `poolMax[wme]` is how many
// widgets the package has for that type; a zone past them is not placed, as in retail.
int gamemap_add(GameMap* m, float worldX, float worldY, int zoneType, bool hasEvent,
	bool sponsor, const void* zone, const int poolMax[GAMEMAP_WME_COUNT]);

// Call once all zones are added: builds the legend and resets the view and cursor.
void gamemap_setup(GameMap* m);

// Whether the element's zone type is not filtered off (retail IsRenderable).
bool gamemap_renderable(const GameMap* m, const GameMapElem* e);
// Whether row `r`'s type is shown on the map or filtered off.
bool gamemap_row_on(const GameMap* m, int r);

// `gpsIdle` below means no GPS route is running, so the locator may show.
// Moves the legend's highlight, -1 up, +1 down, no wrap. True when it moved (the sound).
bool gamemap_scroll_highlight(GameMap* m, int dir, bool gpsIdle);
// Shows or hides the highlighted row's type. False when there is no row.
bool gamemap_toggle_filter(GameMap* m, bool gpsIdle);
// Steps to the previous (-1, wraps to the stage's last) or next (+1) region, from the
// one the view is over, and shows it whole (retail ScrollZoomRegion).
void gamemap_scroll_zoom(GameMap* m, int dir);
// PORT: the free view. Scale the window by `factor` about its centre, or pan it by
// (du, dv) window widths. Both stay on the art and return whether the view moved.
bool gamemap_zoom_by(GameMap* m, float factor);
bool gamemap_pan(GameMap* m, float du, float dv);
// Centres the view on the cursor's element if it is outside or near the edge.
bool gamemap_show_cursor(GameMap* m);
// Moves the GPS cursor, -1 prev, +1 next, wrapping. True when the list has more than
// one element, which is when retail plays the sound (retail ScrollGPS).
bool gamemap_scroll_gps(GameMap* m, int dir);
// PORT: jumps the cursor to element `e` if it is in the list, for a tap.
bool gamemap_cursor_to(GameMap* m, int e);

// Per-frame update: the view's window, every marker's position, then a pending rebuild.
void gamemap_tick(GameMap* m, bool gpsIdle);
// Rebuilds the GPS cursor's list now (retail RebuildGPSLocator).
void gamemap_rebuild_locator(GameMap* m, bool gpsIdle);
// Refreshes gpsDisabled (retail UpdateGPSButtonText).
void gamemap_update_button(GameMap* m, bool gpsIdle);

// Canvas position of any world point, such as the player's. False when it falls outside
// the map's rect.
bool gamemap_place(const GameMap* m, float worldX, float worldY, float* sx, float* sy);

// The element under the cursor, NULL on an empty list.
const GameMapElem* gamemap_cursor(const GameMap* m);
