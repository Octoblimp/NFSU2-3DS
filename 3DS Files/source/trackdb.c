#include "trackdb.h"
#include "bunidx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Reads the track table out of GLOBALB.BUN and builds the Quick Race
// track-select rows from it: which tracks a race type lists, in what order,
// locked or not, with which icon and name. See trackdb.h for where the table
// lives and how the engine indexes it.
#define TRACKDB_CHUNK_TYPE 0x00034201u
#define TRACKDB_RECORD_SIZE 296 // 0x128, the stride SPEED2.EXE:0x5D3E80 uses

// Record field offsets, all confirmed against the shipped PC GLOBALB.BUN.
#define TR_OFF_REGION_NAME 0x40 // char[], "L4RA" -- see trackdb.h
#define TR_OFF_REGION 0x7C
#define TR_OFF_TRAFFIC 0x80
#define TR_OFF_P2P 0x85
#define TR_OFF_REVERSE 0x86
#define TR_OFF_EXCLUDE 0x88
#define TR_OFF_TRACKID 0x8A
#define TR_OFF_MASK 0x94
#define TR_OFF_DISTANCE 0x98
#define TR_OFF_PAR_TIME 0x9C  // two floats, kind 0 then kind 1
#define TR_OFF_PAR_SCORE 0xA4 // two ints, same pairing
#define TR_OFF_MAP_ORIGIN 0xAC // two floats: world X of the art's left edge,
                               // world Y of its top edge
#define TR_OFF_MAP_SPAN 0xB4   // world units the square art covers
#define TR_OFF_MAP_ZOOM 0xC0   // Minimap::Tick's divisor; see trackdb.h
#define TR_OFF_SEL_CENTRE 0x118 // two floats, the world map's zoom centre
#define TR_OFF_SEL_ZOOM 0x120   // float, its zoom window
#define TR_OFF_SEL_SNAP 0x124   // byte, snap rather than animate
#define TR_OFF_TRAFFIC_CARS 0xEC // eight bytes, see trackdb.h
#define TR_OFF_TRAFFIC_START_OK 0xF4 // two bytes, see trackdb.h
#define TR_OFF_CAR_CONFIG 0xF6  // s8, see trackdb.h
#define TR_OFF_TRAFFIC_START_CLEAR 0xF8 // two floats
#define TR_OFF_TRAFFIC_SPACING 0x100 // two floats
#define TR_OFF_TRAFFIC_ONCOMING 0x108 // four floats
#define TR_OFF_FORK_AFTER 0xE4  // s16, see trackdb.h

static u32 rd32le(const u8* p) {
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static u16 rd16le(const u8* p) {
	return (u16)((u32)p[0] | ((u32)p[1] << 8));
}
static float rdf32le(const u8* p) {
	u32 bits = rd32le(p);
	float f;
	memcpy(&f, &bits, sizeof(f));
	return f;
}

// The last table read, so that later callers (on any thread) do not go back to
// the SD card for the same records. Filled once, with s_keptReady published
// last, so a reader sees all of it or nothing.
static TrackDb s_kept;
static char s_keptPath[600];
static volatile bool s_keptReady;

static bool trackdb_read(const char* bunPath, TrackDb* out);

bool trackdb_load(const char* bunPath, TrackDb* out) {
	if (__atomic_load_n(&s_keptReady, __ATOMIC_ACQUIRE) && strcmp(s_keptPath, bunPath) == 0) {
		*out = s_kept;
		return true;
	}
	if (!trackdb_read(bunPath, out))
		return false;
	static bool claimed;
	if (strlen(bunPath) < sizeof(s_keptPath) &&
			!__atomic_test_and_set(&claimed, __ATOMIC_ACQ_REL)) {
		s_kept = *out;
		strcpy(s_keptPath, bunPath);
		__atomic_store_n(&s_keptReady, true, __ATOMIC_RELEASE);
	}
	return true;
}

static bool trackdb_read(const char* bunPath, TrackDb* out) {
	memset(out, 0, sizeof(*out));

	FILE* f = fopen(bunPath, "rb");
	if (!f)
		return false;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return false;
	}
	long fileSize = ftell(f);
	if (fileSize <= 0) {
		fclose(f);
		return false;
	}

	// 0x34201 is a top-level chunk, and the shared index (bunidx.h) has walked
	// those headers once already, so this is a lookup and one seek.
	long found = -1;
	u32 foundSize = 0;
	long hdrOff = 0;
	if (bunidx_find(bunPath, TRACKDB_CHUNK_TYPE, &hdrOff, &foundSize))
		found = hdrOff + 8;

	if (found < 0) {
		fclose(f);
		return false;
	}

	int count = (int)(foundSize / TRACKDB_RECORD_SIZE); // exactly the engine's rule
	if (count <= 0) {
		fclose(f);
		return false;
	}
	if (count > TRACKDB_MAX_RECORDS)
		count = TRACKDB_MAX_RECORDS;

	// Only the fields something reads are kept, not the whole 296 bytes. The
	// records come in with one read rather than a seek and a read each.
	u8* all = (u8*)malloc((size_t)count * TRACKDB_RECORD_SIZE);
	if (!all) {
		fclose(f);
		return false;
	}
	if (fseek(f, found, SEEK_SET) != 0)
		count = 0;
	else
		count = (int)fread(all, TRACKDB_RECORD_SIZE, (size_t)count, f);
	int kept = 0;
	for (int i = 0; i < count; i++) {
		const u8* rec = all + (size_t)i * TRACKDB_RECORD_SIZE;
		TrackRec* r = &out->recs[kept++];
		r->trackId = rd16le(rec + TR_OFF_TRACKID);
		memcpy(r->regionName, rec + TR_OFF_REGION_NAME, sizeof(r->regionName) - 1);
		r->regionName[sizeof(r->regionName) - 1] = '\0';
		r->regionIcon = rec[TR_OFF_REGION];
		r->exclude = rec[TR_OFF_EXCLUDE];
		r->allowsTraffic = (rd32le(rec + TR_OFF_TRAFFIC) == 1) ? 1 : 0;
		r->allowsReverse = (rec[TR_OFF_REVERSE] == 1) ? 1 : 0;
		r->pointToPoint = rec[TR_OFF_P2P] != 0;
		r->raceTypeMask = rd32le(rec + TR_OFF_MASK);
		r->distanceM = rd32le(rec + TR_OFF_DISTANCE);
		for (int k = 0; k < 2; k++) {
			r->parTimeMs[k] = rdf32le(rec + TR_OFF_PAR_TIME + k * 4);
			r->parScore[k] = (s32)rd32le(rec + TR_OFF_PAR_SCORE + k * 4);
		}
		r->mapOriginX = rdf32le(rec + TR_OFF_MAP_ORIGIN);
		r->mapOriginY = rdf32le(rec + TR_OFF_MAP_ORIGIN + 4);
		r->mapSpan = rdf32le(rec + TR_OFF_MAP_SPAN);
		r->mapZoom = rdf32le(rec + TR_OFF_MAP_ZOOM);
		r->selCentreX = rdf32le(rec + TR_OFF_SEL_CENTRE);
		r->selCentreY = rdf32le(rec + TR_OFF_SEL_CENTRE + 4);
		r->selZoom = rdf32le(rec + TR_OFF_SEL_ZOOM);
		r->selSnap = rec[TR_OFF_SEL_SNAP] != 0;
		memcpy(r->trafficCars, rec + TR_OFF_TRAFFIC_CARS, sizeof(r->trafficCars));
		for (int k = 0; k < 2; k++) {
			r->trafficStartOk[k] = rec[TR_OFF_TRAFFIC_START_OK + k];
			r->trafficStartClear[k] = rdf32le(rec + TR_OFF_TRAFFIC_START_CLEAR + k * 4);
			r->trafficSpacing[k] = rdf32le(rec + TR_OFF_TRAFFIC_SPACING + k * 4);
		}
		r->carConfig = (s8)rec[TR_OFF_CAR_CONFIG];
		for (int k = 0; k < TRACKDB_TRAFFIC_LEVELS; k++)
			r->trafficOncoming[k] = rdf32le(rec + TR_OFF_TRAFFIC_ONCOMING + k * 4);
		r->forkAfterSec = (s16)rd16le(rec + TR_OFF_FORK_AFTER);
	}
	free(all);
	fclose(f);

	out->count = kept;
	return kept > 0;
}

const TrackRec* trackdb_find(const TrackDb* db, u16 trackId) {
	for (int i = 0; i < db->count; i++) {
		if (db->recs[i].trackId == trackId)
			return &db->recs[i];
	}
	return NULL;
}

// Whether a race type lists this track [SPEED2.EXE 0x4987C0, Quick Race path,
// race type from global 0x83AAB4]. The switch is the jump table at 0x498880 as
// it stands, including the three types that never match and the two that share
// Free Run's bit.
//
// Retail also rejects track ids 0xFA0 and 0x12C1 for LAN and Online (frontend
// contexts 8 and 0x200). That is left out: this is the Quick Race path only.
bool trackdb_race_type_allows(const TrackRec* r, int raceType, int secondary) {
	if (!r)
		return false;
	if (r->exclude != 0)
		return false;
	if (raceType < 0 || raceType > 0xC)
		return false;

	u32 m = r->raceTypeMask;
	switch (raceType) {
	case 0x0: return (m & 0x1u) != 0;                    // Circuit  -> bit 0
	case 0x1: return ((m >> 2) & 0x1u) != 0;             // Sprint   -> bit 2
	case 0x2: return (m & 0x2u) != 0 && secondary == 0;  // Drag     -> bit 1
	case 0x3: return (m & 0x8u) != 0 && secondary == 0;  // Drift    -> bit 3
	case 0x4: return ((m >> 13) & 0x1u) != 0;            // URL Race -> bit 13
	case 0x5: return ((m >> 12) & 0x1u) != 0;            //          -> bit 12
	case 0x6: return false;
	case 0x7: return false;
	case 0x8: return ((m >> 4) & 0x1u) != 0;             // Outrun   -> bit 4
	case 0x9: return ((m >> 4) & 0x1u) != 0;             // Free Run -> bit 4
	case 0xA: return ((m >> 11) & 0x1u) != 0;            // Street X -> bit 11
	case 0xB: return false;
	case 0xC: return (m & 0x5u) != 0 && secondary == 0;  //          -> bit 0|2
	default: return false;
	}
}

// The icon a track's row shows [SPEED2.EXE 0x4984B0]. A locked row shows the
// padlock; otherwise the record's region index picks it, and region 5 (tracks
// with no city region) goes by race type instead [table 0x498574].
//
// The hashes are the exe's own. Track_Icon_Short_Track and
// Track_Icon_U_Racing_League are in no shipped file, but nothing asks for them:
// the only region-5 record is a dev one (4901) with no name string, which the
// frontend drops.
//
// Regions 0 and 2 look crossed and are meant to: the Suburban Hills tracks
// carry region 0, which picks UPPER_CLASS, and the Upper Class ones region 2,
// which picks SUBURBAN_HILLS. That is what the exe does.
#define ICON_TRACK_LOCKED 0xF05704ACu
#define ICON_LOC_UPPER_CLASS 0xB5A633A0u    // "LOCATION_ICON_UPPER_CLASS"
#define ICON_LOC_CITY_CORE 0x79CEAD40u      // "LOCATION_ICON_CITY_CORE"
#define ICON_LOC_SUBURBAN_HILLS 0x4B938E3Cu // "LOCATION_ICON_SUBURBAN_HILLS"
#define ICON_LOC_INDUSTRIAL 0x4FDE6FEBu     // pack name truncated to
                                            // "LOCATION_ICON_INDUSTRIA"; the
                                            // full authored name did not
                                            // survive in the exe's strings
#define ICON_LOC_AIRPORT 0x6BA31820u        // "LOCATION_ICON_AIRPORT"
#define ICON_TRACK_DRAG 0x9574FA59u         // "Track_Icon_Drag"
#define ICON_TRACK_DRIFT 0x441467B4u        // "Track_Icon_Drift"
#define ICON_TRACK_URL 0xC5FA3835u          // "Track_Icon_U_Racing_League"
#define ICON_TRACK_SHORT 0x2B36255Fu        // "Track_Icon_Short_Track"
#define ICON_DEBUG 0x74CE8C0Bu              // "UI_ICON_DEBUG"

u32 trackdb_row_icon_hash(const TrackRec* r, int raceType, bool locked) {
	if (locked)
		return ICON_TRACK_LOCKED;
	if (!r)
		return ICON_DEBUG;
	switch (r->regionIcon) {
	case 0: return ICON_LOC_UPPER_CLASS;
	case 1: return ICON_LOC_CITY_CORE;
	case 2: return ICON_LOC_SUBURBAN_HILLS;
	case 3: return ICON_LOC_INDUSTRIAL;
	case 4: return ICON_LOC_AIRPORT;
	case 5:
		// Table 0x498574, index raceType - 2, bounds-checked unsigned -- so
		// race types 0 and 1 underflow past the table and take the default.
		switch (raceType) {
		case 0x2: return ICON_TRACK_DRAG;
		case 0x3: return ICON_TRACK_DRIFT;
		case 0x4: return ICON_TRACK_URL;
		case 0xA: return ICON_TRACK_SHORT;
		default: return ICON_DEBUG;
		}
	default: return ICON_DEBUG;
	}
}

// English.bin key for the RACE_TYPE info field [SPEED2.EXE 0x4988C0, jump table
// 0x498970]. Types 5..8 read "Circuit" in retail too: it is the table's default.
u32 trackdb_race_type_label_hash(int raceType) {
	switch (raceType) {
	case 0x1: return 0xDCB9F861u; // "Sprint"
	case 0x2: return 0x35102EDFu; // "Drag"
	case 0x3: return 0xD7162CFAu; // "Drift"
	case 0x4: return 0x75F903F4u; // "URL Race"
	case 0x9: return 0x6F2421B7u; // "Free Run"
	case 0xA: return 0x30DA61E1u; // "Street X"
	default: return 0x93FDEE74u;  // "Circuit" -- types 0 and 5..8
	}
}

// English.bin key of a track's name [SPEED2.EXE 0x516280]: the bStringHash
// (seed 0xFFFFFFFF, h = c + h * 0x21) of "TRACK_NAME_<id>". The key is already
// upper case, so the engine's case fold is not repeated here. Retail uses
// "REVERSE_TRACK_NAME_<id>" for a reversed node, which Quick Race never sets.
u32 trackdb_track_name_hash(u16 trackId) {
	char key[32];
	snprintf(key, sizeof(key), "TRACK_NAME_%d", (int)trackId);
	u32 h = 0xFFFFFFFFu;
	for (const unsigned char* p = (const unsigned char*)key; *p; p++)
		h = (u32)*p + h * 0x21u;
	return h;
}

// Tracks the port leaves out of the list by choice, where the engine would
// allow them. Kept apart from trackdb_race_type_allows(), which stays the
// engine's own rule.
//
// Ids 4090..4099 are the "XBL Outrun #1..#10" records: Xbox Live spawn points,
// not track choices, which would all show as "Outrun". Outrun is not offered
// (MenuItem::excluded in main.c) and Free Run has no track screen, so today
// this is only a guard.
static bool trackdb_port_excludes(const TrackRec* r) {
	return r->trackId >= 4090 && r->trackId <= 4099;
}

int trackdb_build_rows(const TrackDb* db, int raceType, const EventDb* unlocks,
		const EventProgress* prog, int progCount, TrackRow* rows, int maxRows) {
	if (!db || !rows || maxRows <= 0)
		return 0;

	// Retail [SPEED2.EXE 0x4CDED0] walks the records in file order, keeps those
	// 0x4987C0 accepts and sorts unlocked rows ahead of locked ones [0x4987A0].
	// Two passes over the records, unlocked first, give the same order.
	//
	// The locked flag [0x4B4C10, 0x5156F0 -> 0x5143C0]: a track is unlocked as
	// soon as one event that lists it passes, either from the event's own flag
	// bit 0x2 or because the career's state records (`prog`) show it won.
	// eventdb.c does that query. No `unlocks` table leaves every row unlocked.
	int n = 0;
	for (int pass = 0; pass < 2 && n < maxRows; pass++) {
		bool wantLocked = (pass == 1);
		for (int i = 0; i < db->count && n < maxRows; i++) {
			const TrackRec* r = &db->recs[i];
			bool locked = unlocks &&
				!eventdb_track_unlocked(unlocks, r->trackId, prog, progCount);
			if (locked != wantLocked)
				continue;
			if (!trackdb_race_type_allows(r, raceType, 0))
				continue;
			if (trackdb_port_excludes(r))
				continue;
			rows[n].trackId = r->trackId;
			rows[n].locked = locked;
			rows[n].iconHash = trackdb_row_icon_hash(r, raceType, locked);
			rows[n].distanceM = r->distanceM;
			// kind 0: SPEED2.EXE:0x4B4C10 zero-fills node+0x10 and the
			// track-select path never writes it -- see trackdb.h.
			rows[n].bestTime = trackdb_best_time_ticks(r, 0);
			rows[n].bestScore = trackdb_best_score(r, 0);
			n++;
		}
	}

	return n;
}

// The best time and score shown for a track when the profile has none: the par
// values in its record [the miss paths of SPEED2.EXE 0x502AA0 / 0x502C50]. See
// trackdb.h.
s32 trackdb_best_time_ticks(const TrackRec* r, int kind) {
	float ms = r->parTimeMs[kind ? 1 : 0];
	// Milliseconds to 1/4000 s ticks. The two multiplies are the engine's own
	// (0x502C22), kept apart so its constants stay recognisable.
	return (s32)(ms * 0.001f * 4000.0f + 0.5f);
}

s32 trackdb_best_score(const TrackRec* r, int kind) {
	return r->parScore[kind ? 1 : 0];
}
