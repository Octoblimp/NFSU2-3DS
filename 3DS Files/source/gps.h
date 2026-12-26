#pragma once
#include <3ds.h>
#include <stdbool.h>

#include "trackroute.h"

// The free-roam GPS: the route search, the path follow and the arrow above the car. Also
// the loaded road network itself, which traffic and the other cars drive on (below).
//
// Four retail objects, each ported as one static instance here because retail
// keeps exactly one of each:
//
//   ThePathfindingManager  a time-sliced A* over TRACKS/ROUTESL4RA/
//                          RoutesFreeRoam.bin's TrackRoutes, from the car to a
//                          goal. Its answer is one PathfindingNode: the start
//                          point, the start direction and the list of signpost
//                          decisions (take / don't take) along the way.
//   TheGPSManager          what the career and the world map talk to: Start on
//                          a trigger zone's GPS position, Stop, and the status
//                          the map and the minimap print.
//   RealController's GPS   UpdateGPSFuturePoints (0x800326C4): keeps the
//                          player's GPS FuturePoints -- up to 40 points walked
//                          down the route by the path's decisions -- in front
//                          of the car, re-finding its place on the path when
//                          the car leaves the road and asking for a new search
//                          when it cannot.
//   Player::RenderGPSArrow (0x8021800C): the arrow's target is the point
//                          CalculateGPSArrowLookaheadDistance metres down that
//                          path from the car, and RenderArrow (0x802181AC)
//                          hangs MARKER_GPS_AID above the middle of the screen
//                          pointing at it.
//
// PORT: notes in gps.c say where the port takes a narrower path than retail.

// gps_status()'s answers, which choose the world map's GPS text and the minimap's icon
// (retail GPSManager::GetGPSStatus, 0x8012ADA0).
enum {
	GPS_STATUS_SEARCHING = 0, // the search is running
	GPS_STATUS_LOST      = 1, // no posted road under the car to start from
	GPS_STATUS_NO_PATH   = 2, // started on a road, but no path reaches the goal
	GPS_STATUS_ACTIVE    = 3, // a path is being followed
	GPS_STATUS_IDLE      = 4, // not started
};

// What the GPS needs to know about the player's car each frame.
typedef struct {
	float pos[3];     // Car +0x58, world metres
	float fwd[2];     // the car's forward axis, x and y; only its sign against a
	                  // road matters
	float speed;      // Car +0x440, m/s
	float halfWidth;  // half the car-space bounding box's y extent
} GpsCar;

// Loads the free-roam routes. False when the file is missing or holds no
// routes; every other call is then a no-op. `log` may be NULL.
bool gps_load(const char* routesPath, void (*log)(const char* msg));
void gps_unload(void);
bool gps_loaded(void);

// A race's own routes, TRACKS/ROUTESL4RA/Routes<track><F|B>.bin, for its traffic. Retail
// holds that file in place of RoutesFreeRoam.bin during a race; the port keeps both, and
// the road-network calls further down read whichever gps_net_select() last chose.
// Everything else here (the search, the follow, the arrow) is free roam's and must only
// run with GPS_NET_FREEROAM selected. gps_race_unload() selects free roam again.
enum { GPS_NET_FREEROAM = 0, GPS_NET_RACE = 1 };
bool gps_race_load(const char* routesPath, void (*log)(const char* msg));
void gps_race_unload(void);
// Selects the network to read, and returns the one selected before.
int  gps_net_select(int net);

// Closes roads on the free-roam network for the career stage, so nothing routes through
// its barriers. `ids` are the bStringHash of the barrier names; the gates come from
// `pathsFile` (PathsFreeRoam.bin's 0x3414D chunk). Each call starts again from the
// file's own data. Returns the number of signpost changes, or -1 when the set is the one
// already applied or nothing is loaded. Logs one line.
int  gps_set_barriers(const char* pathsFile, const u32* ids, int nIds, void (*log)(const char* msg));

// The selected network as a source for trackroute_nearest(), which a free-roam reset uses
// to find the nearest road. No routes when nothing is loaded.
TrackRouteSource gps_route_source(void);

// The road ahead of the player's car as a list of points, for the jump and crash cameras
// (retail RealController +0x68, UpdateFuturePoints 0x80032404). Built on demand from
// route point `start` of the selected network, the way `fwd` says, until it covers `need`
// metres: at most 40 points, gaps over 16 m cut every 8 m. Returns the count; `*closest`
// is the index nearest `carPos`, or -1. The points hold everything the cameras read, so
// they stay valid if another network is selected afterwards.
typedef struct {
	float D;          // +0x50: metres down the path from the first point
	float pos[3];     // GetPosition(D, L = 0)
	float right[2];   // a metre to the right of the path, in x and y
	float zPerL;      // and in height (the road's cross slope)
	float minL, maxL; // GetUnadjustedMinL / MaxL: the road's edges, L metres
} GpsPfpPoint;
int  gps_pfp_build(int start, bool fwd, const float carPos[3], float need, int* closest);
const GpsPfpPoint* gps_pfp_point(int i);   // NULL past the last
// World position L metres right of the path at point i.
void gps_pfp_position(int i, float L, float out[3]);

// Start, stop and query the GPS. `target` is the trigger zone's GPS position (its three
// ints at +0x34 as floats); `icon` is the zone's entry point (+0x04), where the minimap
// draws the GPS icon.
void gps_start(const GpsCar* car, const float target[3], const float icon[2]);
void gps_stop(void);
int  gps_status(void);
bool gps_is_target(const float target[3]);
// The icon position while started; false when the GPS is idle.
bool gps_icon(float out[2]);
// The follow's state (retail RealController +0x3EC): 0 off, 1 following, 3 no path. The
// minimap hides its "searching" group while it reads 1 or 2.
int  gps_follow_state(void);

// One frame of the free-roam GPS: the search's time slice (1 ms with 0.4 ms of headroom,
// as retail), then the follow.
void gps_update(const GpsCar* car);

// The world point the arrow should point at; false when there is no arrow to draw. While
// the path is briefly unavailable the last target is used. Call once per rendered frame,
// and gps_arrow_reset() whenever the arrow is not drawn, which forgets that target.
bool gps_arrow_target(const GpsCar* car, float out[3]);
void gps_arrow_reset(void);

// The arrow's model matrix (retail Player::RenderArrow), row-vector form: world =
// x*rows[0] + y*rows[1] + z*rows[2] + rows[3]. `eye`, `fwd` and `up` are the camera's
// world position and its forward and screen-up axes; `fovU16` its field of view in
// retail's 65536-per-turn units (cam+0xC4).
void gps_arrow_matrix(const float eye[3], const float fwd[3], const float up[3],
	u16 fovU16, const float target[3], float rows[4][3]);

// Diagnostics for the log: the follow's state, the search's stage, the number of future
// points and the path's signpost decisions.
void gps_debug(int* state, int* pmState, int* fpCount, int* pathDecisions);

// ---------------------------------------------------------------------------
// The road network, for traffic
//
// The loaded routes, read the way retail's TrackRoute, TrackRoutePoint and Signpost
// accessors do. A point `p` is an index into the file's points, all routes back to back;
// a route `r` an index in file order; a signpost `s` an index in its chunk. `fwd` is
// true for the route's own direction. The count calls return 0 while nothing is loaded;
// the others do not check, so only pass indices those counts allow.
//
// The driving lines: 0-1 are the racing lines, 2-5 the forward traffic lanes
// (IsForwardsTrafficLane, 0x800188B4) and 6-9 the backward ones (IsTrafficLane,
// 0x800188D8, is 2-9).
#define GPS_LINE_TRAFFIC_FWD  2
#define GPS_LINE_TRAFFIC_BACK 6
#define GPS_LANES_PER_SIDE    4

int   gps_num_routes(void);
int   gps_num_points(void);
int   gps_route_first(int r);
int   gps_route_points(int r);
// The box round the route's points (TrackRoute +0x60 / +0x68).
void  gps_route_bbox(int r, float mn[2], float mx[2]);
int   gps_point_route(int p);
// Whether the route has driving line `line` (TrackRoute +0x82 + line).
bool  gps_route_has_line(int r, int line);
// Whether it has any traffic lane on the side `fwd` says (retail HasTrafficLaneData,
// 0x801F8A58).
bool  gps_route_has_traffic(int r, bool fwd);

void  gps_point_pos(int p, float out[3]);
void  gps_point_fwd(int p, float d[2]);   // the route's direction there, unit vector
void  gps_point_back(int p, float d[2]);  // the way back
float gps_point_len(int p);               // metres to the next point
float gps_point_len_back(int p);          // the length behind it
float gps_point_half(int p);              // the wider of the two half-widths
// The road's two half-widths at the point, +0x14 and +0x16: its left and right
// edges, metres either side of the route's own direction.
void  gps_point_halves(int p, float* left, float* right);
u32   gps_point_bits(int p);              // +0x0C
// The point's distance round the race in metres (+0x08), the same measure as the cars'
// own track distance (Car +0x8EC). 0 throughout RoutesFreeRoam.bin.
float gps_point_race_dist(int p);
// The route's flags (TrackRoute +0x70). Bit 1: it runs against the race. Bit 6: it is
// relevant, i.e. in use. Bit 9: its points' race distances are not to be used
// (retail DistanceAroundTrackIsValid, 0x801F4E28).
u32   gps_route_bits(int r);
// The next point the way `fwd` faces, -1 at the route's end.
int   gps_point_next(int p, bool fwd);
// Where driving line `line` lies across the road at the point: metres right of the
// route's own direction (retail GetForwardsDrivingLineOffset, 0x801F846C).
float gps_line_offset(int p, int line);
// The same as the lane's own traffic sees it: metres right of the way it drives.
float gps_lane_offset(int p, int line);

// TrackRoutePoint +0x2C + line: the line's speed, m/s.
float gps_lane_speed(int p, int line);
// Whether traffic may be put down at the point, driving that way (bits 25 / 26; retail
// GetPostedForTrafficForward 0x803024B0 / Backward 0x803024DC).
bool  gps_point_posted_traffic(int p, bool fwd);
// Whether anyone may drive the point that way: racers (bits 11 / 18), traffic (25 / 26)
// or the player (27 / 28) (retail IsPostedAtAll 0x801F839C, backwards 0x801F8404).
bool  gps_point_posted_at_all(int p, bool fwd);
// The signposts in the network, and those at a point (at most two).
int   gps_num_signs(void);

int   gps_point_num_signs(int p);
int   gps_point_sign(int p, int i);
u32   gps_sign_bits(int s);    // +0x0C
// The point a taken signpost lands on, -1 if it does not resolve.
int   gps_sign_to(int s);

// The traffic intersections: where two routes cross and traffic on one gives way to the
// other. An index in chunk 0x34123. Which car goes next is traffic.c's business.
int   gps_num_intersections(void);
// Point `p`'s intersection (its bits 19-24), -1 for none or for one whose routes are not
// both in use (retail GetTrafficIntersection, 0x801F7BF4).
int   gps_point_intersection(int p);
// +0x00: 1 the second route gives way, 2 it stops first, 3 both stop.
int   gps_intersection_type(int i);
// Which of the intersection's two routes `r` is, 0 or 1; -1 for neither (retail
// GetIntersectionRoute, 0x8002C174).
int   gps_intersection_side(int i, int r);
// How many metres before the crossing point on route `side`, driving the way `fwd` says,
// the other road's near edge is (retail GetLength, 0x8002B930).
float gps_intersection_length(int i, int side, bool fwd);
