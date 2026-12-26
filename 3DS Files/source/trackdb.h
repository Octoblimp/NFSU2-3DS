#pragma once
#include <3ds.h>
#include "eventdb.h"

// NFSU2's track database: one record per track (name, region, race types,
// distance, map placement, traffic), and the row builder for the Quick Race
// track-select screen.
//
// The table is a top-level bChunk of type 0x00034201 in GLOBAL/GLOBALB.BUN,
// 131 records of 296 bytes in the shipped PC file. The engine's loader is
// SPEED2.EXE 0x5D3EB0; it indexes the records with 0x5D3E80.
//
// Record layout, the fields the port reads (more at the TrackRec fields):
//   +0x00 char[32] dev name       "(4011) Short Circuit #1"
//   +0x20 char[32] track path     "Location4\Track_4011"
//   +0x40 char[]   region         "L4RA": the track set the track loads with.
//                                  SPEED2.EXE formats it into TRACKS\%s.BUN
//                                  (0x57DD4B) and TRACKS\STREAM%s.BUN
//                                  (0x57A5A8), off the loading track's record
//                                  ([0x883DAC] + 0x40), and BeginGameFlow-
//                                  SwitchTrack (Speed.elf 0x801971E8) reloads
//                                  the region only when the old and new
//                                  records' names differ (bStrCmp). Shipped:
//                                  L4RA the city, L4RB/L4RD drags, L4RC drift,
//                                  L4RF Street X, L4RG the URL speedways,
//                                  L4RH the dyno, L4RR the replay cameras.
//   +0x7C dword    region icon    0..5, selects the location icon (0x4984B0)
//   +0x80 dword    traffic flag    1 -> the mode-options screen offers a Traffic
//                                  row on this track (drift builder 0x4CD7EE)
//   +0x85 byte     point to point  1 on every sprint and drag: the race has a
//                                  finish line instead of a lap count (Race
//                                  params +0x18, FigureOutBoundaries)
//   +0x86 byte     reverse flag    1 -> the track can be driven reversed, which
//                                  is what gates the Track Direction option row
//                                  (every builder, e.g. 0x4CCFCD)
//   +0x88 byte     exclude        non-zero -> never listed (0x4987C0)
//   +0x8A word     track id       4000..4901; the language-key and TRACKMAP id
//   +0x94 dword    race type mask bit per race type (0x4987C0 / table 0x498880)
//   +0x98 dword    distance       metres (0x4CE355)
//   +0x9C float    par time       milliseconds, kind 0 (0x502AA0's fallback)
//   +0xA0 float    par time       milliseconds, kind != 0
//   +0xA4 dword    par score      kind 0 (0x502C50's fallback)
//   +0xA8 dword    par score      kind != 0
//   +0xAC float    map origin X   world X at the TRACKMAP art's left edge
//   +0xB0 float    map origin Y   world Y at the art's top edge
//   +0xB4 float    map span       world units the (square) art covers
//   +0xC0 float    map zoom       the minimap window is 0.3 / zoom of the art
//
// The last four are the minimap's, from Speed.elf's Minimap::Tick (0x80115fbc)
// and Minimap::GetScreenPositionForWorldCoordinate (0x8011668c). The art is a
// square window on the world, so a world point is at UV ((wx - originX) / span,
// (originY - wy) / span). Note the Y flip: +0xB0 is the TOP edge, and V runs
// south.

// 131 in the shipped PC data; headroom for other SKUs' tables.
#define TRACKDB_MAX_RECORDS 192

// One track's record, decoded.
typedef struct {
	u16 trackId;      // +0x8A
	char regionName[8]; // +0x40, "L4RA"
	u8 regionIcon;    // +0x7C, 0..5
	u8 exclude;       // +0x88, non-zero: never listed
	u8 allowsTraffic; // +0x80 == 1
	u8 allowsReverse; // +0x86 == 1
	u8 pointToPoint;  // +0x85 != 0: a finish line, no laps
	u32 raceTypeMask; // +0x94, see trackdb_race_type_allows()
	u32 distanceM;    // +0x98, metres
	float parTimeMs[2];  // +0x9C, +0xA0, by kind: 0 forward, 1 reversed
	s32 parScore[2];     // +0xA4, +0xA8, same
	float mapOriginX;    // +0xAC
	float mapOriginY;    // +0xB0
	float mapSpan;       // +0xB4
	float mapZoom;       // +0xC0
	// Where the world map zooms in for this track (PlayableEvent ctor, SPEED2.EXE
	// 0x4B1200; TrackMapScroller::ZoomIn, 0x498630): the centre and size of the
	// window on the TRACKMAP art, in 512-unit art space, and whether it snaps
	// there instead of animating. Zero on most records.
	float selCentreX;    // +0x118
	float selCentreY;    // +0x11C
	float selZoom;       // +0x120
	u8 selSnap;          // +0x124 != 0
	// +0xEC, how many traffic cars the track runs, by [reversed + level * 2]
	// for the four traffic levels: RaceStarter::AddTrafficCars (Speed.elf
	// 0x80119E20) adds min(16, this) of them. Track 4000, free roam, carries
	// 12 12 10 10 12 12 16 16, and StartCareerFreeRoam sets level 3: 16 cars.
	#define TRACKDB_TRAFFIC_LEVELS 4
	u8 trafficCars[TRACKDB_TRAFFIC_LEVELS * 2];
	// +0xF4 + reversed: when 0, CanPlaceCarHere (Speed.elf 0x8002F130) puts
	// no traffic car within +0xF8[reversed] metres past the start line before
	// the race starts. 0 on every record but 4174-4179's forward byte.
	u8 trafficStartOk[2];
	// +0xF6, signed: the track's car configuration, which a race-start NIS
	// candidate's +8 must match (CRaceStartAnimSelectionContext::Build, SpeedPS
	// 0x80045968; DoesCarConfigPass 0x80045A58). 1 on most race tracks,
	// 2 / 3 / 6 / 7 (the drags) on the rest.
	s8 carConfig;
	// +0xF8 + reversed * 4: the distance trafficStartOk refers to, m.
	float trafficStartClear[2];
	// +0x100 + reversed * 4, the spacing PlaceNewCarOntoRaceTrack (Speed.elf
	// 0x8002D0B0) keeps between the cars it first puts down, m.
	float trafficSpacing[2];
	// +0x108 + level * 4: the share of traffic cars WantTrafficCarGoingForwards-
	// WRTRace (0x8002F4C8) sends against the race, 0..1.
	float trafficOncoming[TRACKDB_TRAFFIC_LEVELS];
	// +0xE4: when a racer may take a fork (AIGoal::DecideSignpostAsRacer,
	// 0x8000A914). -1 for once Race::GracePeriodIsActive is over; otherwise
	// once the race clock is past this many seconds.
	s16 forkAfterSec;
} TrackRec;

typedef struct {
	TrackRec recs[TRACKDB_MAX_RECORDS];
	int count;
} TrackDb;

// Frontend contexts, the engine's values for global 0x850078. The recovered
// functions branch on them (LAN and Online read the race type from 0x850088
// instead). See docs/formats/lan-lobby-pc-re.md.
#define TRACKDB_CTX_QUICKRACE 0x2
#define TRACKDB_CTX_SPLITSCREEN 0x4
#define TRACKDB_CTX_ONLINE 0x8
#define TRACKDB_CTX_LAN 0x200

// One built row of the selection ring, in the engine's own order.
typedef struct {
	u16 trackId;
	bool locked;   // node+8: !IsUnlocked(ctx, trackId) -- SPEED2.EXE:0x4B4C10
	u32 iconHash;  // texture hash for the ring slot -- SPEED2.EXE:0x4984B0
	u32 distanceM; // record +0x98, metres
	s32 bestTime;  // 1/4000 s ticks -- see trackdb_best_time_ticks()
	s32 bestScore; // points -- see trackdb_best_score()
} TrackRow;

// A track's par time and score, for when the profile holds no best for it.
// Retail looks through the profile's best table first (SPEED2.EXE 0x502AA0 for
// the smallest time, 0x502C50 for the largest score) and falls back to these
// two values in the track record; the port's profile bests are in
// profile_save.c.
//
// Times come back in the engine's 1/4000 s ticks. `kind` is 0 for forward and
// non-zero for reversed; the track-select path always passes 0. All the par
// fields are zero in the shipped PC file, which is why retail's panel reads
// "0.00" on a track with no best.
s32 trackdb_best_time_ticks(const TrackRec* r, int kind);
s32 trackdb_best_score(const TrackRec* r, int kind);

// The record for one track id, NULL when the table has no such row
// [SPEED2.EXE 0x5D3E40].
const TrackRec* trackdb_find(const TrackDb* db, u16 trackId);

// Reads the table from `bunPath` (GLOBAL/GLOBALB.BUN); false when it is missing.
// Only the one chunk is read, never the whole container, and a second call for
// the same path is answered from memory.
bool trackdb_load(const char* bunPath, TrackDb* out);

// Whether `r` belongs in the list for `raceType` [SPEED2.EXE 0x4987C0].
// `secondary` is the engine's second argument: 0 for track select, and drag,
// drift and type 0xC need it to be.
bool trackdb_race_type_allows(const TrackRec* r, int raceType, int secondary);

// The texture hash of a row's icon [SPEED2.EXE 0x4984B0].
u32 trackdb_row_icon_hash(const TrackRec* r, int raceType, bool locked);

// English.bin key for the RACE_TYPE info field [SPEED2.EXE 0x498970].
u32 trackdb_race_type_label_hash(int raceType);

// English.bin key of a track's name [SPEED2.EXE 0x516280].
u32 trackdb_track_name_hash(u16 trackId);

// Builds the track-select list for a race type: filtered, with each row's lock,
// icon and bests, unlocked rows first [SPEED2.EXE 0x4CDED0]. Returns how many
// rows it wrote, at most `maxRows`. The few tracks the port leaves out on
// purpose (trackdb_port_excludes() in trackdb.c) are dropped here too.
//
// `unlocks` is the career event table the lock comes from; NULL marks every row
// unlocked. `prog`/`progCount` are the loaded career's state records (retail's
// progress table, DAT_00862840 / DAT_0086283C): an event won there unlocks its
// tracks. NULL / 0 for a profile with no career.
int trackdb_build_rows(const TrackDb* db, int raceType, const EventDb* unlocks,
	const EventProgress* prog, int progCount, TrackRow* rows, int maxRows);
