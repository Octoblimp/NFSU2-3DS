#pragma once
#include <3ds.h>
#include "eventdb.h"
#include "trackdb.h"
#include "profile_save.h"

// The crib's WORLD MAP screen (retail CribWorldMapScreen, UI_CareerWorldMap.fng), where
// the player looks over the regions and events of the stages completed so far. This is
// the screen's model only; the full decode with addresses is in
// docs/formats/crib-world-map-re.md. It covers:
//
//   * the region list (Scrollerina) -- one "Stage %d" per completed stage;
//   * the region's events (SetupRegionEvents / BuildEventList), the region
//     node first;
//   * the vertical icon strip (ThumbnailScroller): its spline, which nodes
//     show, their size and alpha;
//   * the 0.3 s settle after a scroll, then the map (TrackMapScroller): which
//     TRACKMAP<id> is wanted and the zoom window it closes in on.
//
// main.c owns the widgets, the strings, the texture load and the pad.

// Most events a region lists: BuildEventList (PC 0x4B1360) stops past 0x46 added.
#define CRIBMAP_MAX_EVENTS 71
#define CRIBMAP_MAX_NODES (CRIBMAP_MAX_EVENTS + 1)

// Strip layout, in canvas units: its origin (the MINI_MASTER widget) and the distance
// between nodes, which is the node height 16 plus the scroller's spacing 20.
#define CRIBMAP_MASTER_X   (-264.0f)
#define CRIBMAP_MASTER_Y   24.0f
#define CRIBMAP_NODE_SIZE  16.0f
#define CRIBMAP_NODE_STEP  36.0f
// Height of the strip's visible window, centred on the origin, and the size every node
// but the current one draws at (0.8 x 16).
#define CRIBMAP_WINDOW     273.0f
#define CRIBMAP_SMALL_SIZE 12.8f

// SideScrollBar_Backing's extent (8x290 at y 22) and its handle's length.
#define CRIBMAP_SIDEBAR_TOP    (-123.0f)
#define CRIBMAP_SIDEBAR_LEN    290.0f
#define CRIBMAP_SIDEBAR_HANDLE 16.0f

// The selection has to sit this long before the map follows it (0x78758C).
#define CRIBMAP_SETTLE_MS 300

// One icon on the strip: the region itself (node 0) or one of its events.
typedef struct {
	const EventRec* ev;  // NULL on the region node
	s8 type;             // event +0x0F, an EventType
	u8 kind;             // direction on the first track: 1 = reversed (0x4FFDC0)
	bool completed;      // HasCompletedEvent: state record == 1
	s32 best;            // drift: points; otherwise 1/4000 s ticks
	u32 distanceM;       // lap or route length, metres (TrackInfo +0x98)
	// The map the node shows, and the window over its 512-unit art that the zoom
	// closes in on (PlayableEvent ctor 0x4B1200, PlayableRegion 0x4E0B50).
	int mapId;
	float centreX, centreY, zoom;
	bool snap;
	// Set each frame by moveObjectsTo().
	float drawY;         // canvas centre y
	bool shown;
	u8 alpha;
} CribMapNode;

// The whole screen's state.
typedef struct {
	int regionCount;     // regions listed: stages 1.. while completed
	int region;          // the current one, 1-based
	int nodeCount;
	int current;         // 0-based; node 0 is the region
	CribMapNode nodes[CRIBMAP_MAX_NODES];
	int poolCount;       // EVENT_ICONS widgets the package carries

	// The strip's scroll: position, velocity, target, then the running spline's cubic
	// coefficients (sa..sd) and progress `st` 0..1.
	float pos, vel, target;
	float sa, sb, sc, sd, st;
	int splineState;     // 0 idle, 1 running, 2 restart
	bool visible, fade;  // ThumbnailScroller +0x31 and +0x2F

	// The settle timer: set on every move, cleared once the settled node's map has
	// been asked for.
	bool selPending;
	u64 selMs;

	// The map panel (TrackMapScroller, 0x4CDD40). Ids are TRACKMAP<id>, -1 for none;
	// mapLoaded follows mapWanted once main.c calls cribmap_map_loaded().
	int mapWanted, mapLoaded;
	float mapCx, mapCy, mapZoom;
	bool mapSnap;
	int zoomTicks;       // 1/4000 s
	bool zoomSnapPending;
	float u0, v0, u1, v1; // ZoomIn's window over the art, 0..1
} CribMap;

// Sets the screen up as it opens: region 1, its strip at the head. `alpha` is the
// EVENT_ICONS widgets' authored alpha, the nodes' starting value; `poolCount` is how
// many of those widgets there are, which caps the nodes.
void cribmap_init(CribMap* m, const EventDb* events, const TrackDb* tracks,
	const NfsProfile* p, int poolCount, u8 alpha, u64 nowMs);

// Move the event or region selection by `dir`, -1 or +1. True when it moved, the only
// case retail plays a sound (retail ScrollEvent 0x4CC140, ScrollRegion 0x4E0E50).
bool cribmap_scroll_event(CribMap* m, int dir, u64 nowMs, float dt);
bool cribmap_scroll_region(CribMap* m, const EventDb* events, const TrackDb* tracks,
	const NfsProfile* p, int dir, u64 nowMs, float dt);

// PORT: jumps straight to node `k`, for a tap on its icon.
bool cribmap_select_node(CribMap* m, int k, u64 nowMs, float dt);

// Hide and bring back the strip while a dialog is up (retail StartDim / StopDim).
void cribmap_start_dim(CribMap* m);
void cribmap_stop_dim(CribMap* m);

// Per-frame update: the strip, the settle timer, then the map's zoom.
void cribmap_tick(CribMap* m, u64 nowMs, float dt);

// Call when the texture for mapWanted has finished loading.
void cribmap_map_loaded(CribMap* m);

// Centre y of the scroll bar's handle (retail 0x52E320).
float cribmap_side_handle_y(const CribMap* m);

// Whether a scroll arrow shows: `end` 0 is the head end (left / up), 1 the tail.
bool cribmap_region_arrow_shown(const CribMap* m, int end);
bool cribmap_event_arrow_shown(const CribMap* m, int end);
// The scroll bar's handle shows only when there is more than one node.
bool cribmap_side_handle_shown(const CribMap* m);

// The event the A button would act on, NULL on the region node.
const EventRec* cribmap_current_event(const CribMap* m);
