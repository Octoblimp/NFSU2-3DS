// Save files: reading, writing, listing and deleting them. See profile_save.h, and
// docs/formats/savefile.md Part 2 for the format.
#include "profile_save.h"
#include "dbglog.h"

#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <3ds.h>

// Log helpers; lines go to the debug log through dbglog.c.
static void pslog(const char* msg) {
	dbglog_line(NULL, msg);
}

static void pslogf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void pslogf(const char* fmt, ...) {
	char b[320];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	pslog(b);
}

// ---------------------------------------------------------------------------
// Payload offsets (savefile.md Part 2, "Block B -- full field map"; block B is the
// payload)
// ---------------------------------------------------------------------------
#define OFF_STOCKCARS      0x000000 // FEStockCar[48],  stride 0x18
#define OFF_NUM_STOCKCARS  0x000480
#define OFF_TUNEDCARS      0x000484 // FECarConfig[20], stride 0x430
#define OFF_CAREERCARS     0x005844 // FECareerCar[5],  stride 0x7F2
#define OFF_NUM_CAREERCARS 0x007FFE
#define OFF_ONLINECARS     0x008002 // FECarConfig[6],  stride 0x434
#define OFF_NUM_ONLINECARS 0x00993A
#define OFF_STAGEINFO      0x00993E // RuntimeCareerStageInfo[8], stride 0x101
#define STRIDE_STAGEINFO   0x101
#define STAGE_WORLD_RACES  0x000    // u32[35]
#define STAGE_SPONSOR_RACES 0x08C   // u32[4]
#define STAGE_URL_RACES    0x09C    // u32[10]
#define STAGE_SHOWCASES    0x0C4    // u32[6], showcase handles
#define STAGE_OUTRUN_WINS  0x0DC    // s32
#define STAGE_SPONSOR_PTS  0x0E0    // f32
#define STAGE_SPONSOR_PTS_RACES 0x0E4 // s32
#define STAGE_SPONSORS     0x0E8    // u32[5], name hashes
#define STAGE_COMPLETED    0x0FC    // u8, 1 = completed
#define OFF_CAREERBODY     0x00A146 // PlayerCareerState body (after the 8 stage-info records)
#define OFF_SMSQUEUE       0x00AE76 // SMSMessageQueue, 0x1409 (FUN_005014f0)
#define OFF_CAREERTAIL     0x00C27F // the world map's filter bytes
#define CAREERTAIL_FILTERS 16
// CareerSpeech's block, right after the filters. The active career event's handle follows
// it, at 0xC41F.
#define OFF_CAREERSPEECH   (OFF_CAREERTAIL + CAREERTAIL_FILTERS)
// The EA Trax song table, 27 x {u32 song, u8 play, pad} (options.h).
#define OFF_TRAX_SONGS     0x00C423
// OptionsSettings: four blocks, one after the other, each a raw copy of the PC's struct
// (options.h).
#define OFF_OPT_AUDIO      0x00C4FB
#define OFF_OPT_GAMEPLAY   0x00C537
#define OFF_OPT_PLAYER     0x00C547
#define OFF_OPT_VIDEO      0x00C597
#define OFF_CAREERSETTINGS 0x00C723
// HighScoresDatabase, 0xA50 bytes: 320 records of 8, then the career totals.
#define OFF_HIGHSCORES     0x00C731
// The Autosave option's two bytes (Profile.autosave, autosaveNoPrompt).
#define OFF_AUTOSAVE_NOPROMPT 0x00C72B
#define OFF_AUTOSAVE          0x00C72C
#define OFF_PROFILENAME    0x00D201 // char[32]

// The SMS queue: 256 slots, then the summary fields. ProfileSmsSlot in profile_save.h
// describes a slot.
#define SMS_SLOTS       256
#define SMS_SLOT_STRIDE 0x14
#define SMS_SLOT_ID     0x00
#define SMS_SLOT_READ   0x04
#define SMS_SLOT_POPPED  0x05
#define SMS_SLOT_DELETED 0x06
#define SMS_SLOT_SORTABLE 0x07
#define SMS_SLOT_BODYFRAME 0x08
#define SMS_SLOT_ARG      0x0C
#define SMS_SLOT_SUBJFRAME 0x10
// After the slots: the number queued and the number unread, then one more byte.
#define SMS_QUEUE_COUNT  0x1400
#define SMS_QUEUE_UNREAD 0x1404

#define STRIDE_STOCK  0x18
#define STRIDE_TUNED  0x430
#define STRIDE_CAREER 0x7F2
#define STRIDE_ONLINE 0x434

// Field offsets within one car record.
#define REC_NAMEHASH    0x04
#define REC_PERF        0x08
#define REC_INUSE       0x0C
#define REC_FILTER      0x10
#define REC_CARTYPE     0x14 // FEStockCar only: index into the car-data table
#define REC_CARTYPEHASH 0x1C // FECarConfig/FECareerCar: EA hash of the car name
#define REC_CAREER_LOCKED 0x430 // FECareerCar only, u8 (ProfileCarRecord.locked)
#define REC_CAREER_CHOSEN 0x431 // FECareerCar only, u8
// Tuned, career and online: PresetCarSlot's first word, 1 once a car is in the record.
#define REC_HASRIDE     0x14
// The parts of a career or tuned record that are reset when a new car goes in it
// (PROFILE_CAREER_WRITE_*): the performance spec, the five tuning blocks and, on career
// records only, the inventory of owned parts.
#define REC_CAREER_PERF_SPEC   0x2C8
#define REC_CAREER_PERF_SPEC_N 0x94
#define REC_CAREER_TUNING      0x35C
#define REC_CAREER_TUNING_N    0xCD
#define REC_CAREER_TUNING_DEF  0x64
_Static_assert(REC_CAREER_TUNING_N == PROFILE_NUM_TUNING_SETTINGS * PROFILE_TUNING_SIZE &&
               REC_CAREER_TUNING_DEF == PROFILE_TUNING_DEFAULT,
               "the record's tuning blocks are Profile's careerTuning / tunedTuning");
#define REC_CAREER_INVENTORY   0x432
#define REC_CAREER_INVENTORY_N 0x3C0

// Offsets inside the inventory and the performance spec (see careerOwnedParts and the
// fields after it in profile_save.h).
#define INV_OWNED_BITS  0x15C // 16 bytes
#define INV_SPEND       0x294 // u32
#define INV_BRANDS      0x2A0 // 68 u32
// PhysicsUpgradeSpecification: 20 path floats, then one byte per performance part.
#define SPEC_UPGRADES   0x00
#define SPEC_INSTALLED  0x50

// ---------------------------------------------------------------------------
// The part array of a tuned, career or online record (PresetCarSlot).
//
// It starts at the car name hash and is indexed by CarSlotId, that hash being entry 0.
// Every body part, paint, vinyl, decal and neon of the car is one u32 in it: the hash of
// a part name. The ids come from the CarSlotId name table in SPEED2.EXE (.rdata 0x402e1c,
// { const char* name, u32 id }).
#define REC_SLOTARRAY   REC_CARTYPEHASH

#define PROFILE_SLOT_BASE_PAINT    0x40
#define PROFILE_SLOT_VINYL_LAYER0  0x41 // ..0x44, one per layer
#define PROFILE_SLOT_PAINT_SPOILER 0x46
#define PROFILE_SLOT_PAINT_RIM     0x4A
#define PROFILE_SLOT_PAINT_SPINNER 0x4B
#define PROFILE_SLOT_PAINT_ROOF    0x4C
#define PROFILE_SLOT_PAINT_MIRROR  0x4D

// Neon. There are two tables side by side at 0x402e1c: these ids are from the first; the
// second belongs to another enum and reuses the low ids.
#define PROFILE_SLOT_NEON          0x9B
#define PROFILE_SLOT_NEON_ENGINE   0x9C
#define PROFILE_SLOT_NEON_CABIN    0x9D
#define PROFILE_SLOT_NEON_TRUNK    0x9E
#define PROFILE_SLOT_CABIN_NEON_FRAME 0x9F

// The highest slot read above. FEStockCar records are too short to have any.
#define PROFILE_SLOT_MAX           PROFILE_SLOT_CABIN_NEON_FRAME

// PlayerCareerState body, relative to OFF_CAREERBODY.
#define B_CASH            0x000 // u32 CareerWallet balance
#define B_JUMP_TO_GARAGE  0x004 // u8, see Profile.jumpToGarage
#define B_RACES_ENTERED   0x005 // u32, see Profile.racesEntered
#define B_STAGE0_TIMEOUT  0x009 // u8, see Profile.stage0Timeout
#define B_CS_SEE_EVENTS   0x00A // u8, see Profile.csCanSeeEvents
#define B_CAREER_STAGE    0x00B // u32
#define B_NUM_RECORDS     0x00F // u32
#define B_STATE_RECORDS   0x013 // StateRecord[384], 8 bytes each
#define B_CAREER_STARTED  0xC13 // u8, see Profile.careerStarted
#define B_HAS_CAREER_CAR  0xC14 // u8, see Profile.hasCareerCar
#define B_CURRENT_CAR     0xC15 // u32 career-car record hash
#define B_RESPAWN_VALID   0xC19 // u8, see Profile.respawnValid
#define B_RESPAWN_POS     0xC1A // bVector3 + pad
#define B_RESPAWN_HEADING 0xC2A // u16
#define B_CAREER_TIME     0xC2C // float, see Profile.careerTime
#define B_BANK_FLAGS      0xC30 // u8[256]

// ---------------------------------------------------------------------------
// MC02 checksum (FUN_006fe173): the standard table for polynomial 0x04C11DB7, but the
// first four bytes of the data are the initial value, so an ordinary CRC-32 gives a
// different result.
// ---------------------------------------------------------------------------
static unsigned int s_crcTable[256];
static bool s_crcTableReady = false;

static void crcInit(void) {
	if (s_crcTableReady) return;
	for (int i = 0; i < 256; i++) {
		unsigned int c = (unsigned int)i << 24;
		for (int b = 0; b < 8; b++)
			c = (c & 0x80000000u) ? ((c << 1) ^ 0x04C11DB7u) : (c << 1);
		s_crcTable[i] = c;
	}
	s_crcTableReady = true;
}

static unsigned int mcCrc(const unsigned char* p, size_t len) {
	if (len < 4) return 0;
	crcInit();
	unsigned int v = ~(((unsigned int)p[0] << 24) | ((unsigned int)p[1] << 16) |
	                   ((unsigned int)p[2] << 8) | (unsigned int)p[3]);
	for (size_t i = 4; i < len; i++)
		v = ((v << 8) | p[i]) ^ s_crcTable[v >> 24];
	return ~v;
}

// ---------------------------------------------------------------------------
// Little-endian reads and writes, a byte at a time: fields in the payload are not aligned.
// ---------------------------------------------------------------------------
static unsigned int rdU32(const unsigned char* b, size_t o) {
	return (unsigned int)b[o] | ((unsigned int)b[o + 1] << 8) |
	       ((unsigned int)b[o + 2] << 16) | ((unsigned int)b[o + 3] << 24);
}

static unsigned short rdU16(const unsigned char* b, size_t o) {
	return (unsigned short)((unsigned int)b[o] | ((unsigned int)b[o + 1] << 8));
}

static float rdF32(const unsigned char* b, size_t o) {
	unsigned int v = rdU32(b, o);
	float f;
	memcpy(&f, &v, 4);
	return f;
}

static void wrU32(unsigned char* b, size_t o, unsigned int v) {
	b[o]     = (unsigned char)(v & 0xFF);
	b[o + 1] = (unsigned char)((v >> 8) & 0xFF);
	b[o + 2] = (unsigned char)((v >> 16) & 0xFF);
	b[o + 3] = (unsigned char)((v >> 24) & 0xFF);
}

unsigned int profile_ea_hash(const char* s) {
	unsigned int v = 0xFFFFFFFFu;
	for (const unsigned char* p = (const unsigned char*)s; *p; p++)
		v = v * 33u + *p;
	return v;
}

// ---------------------------------------------------------------------------
// save root
// ---------------------------------------------------------------------------
#define LEGACY_PROFILE_DIR "sdmc:/nfsu2data/profiles"

static char s_saveRoot[PROFILE_PATH_MAX] = "sdmc:/nfsu2data/SAVE/NFS Underground 2";

void profile_set_save_root(const char* sdmcSaveRoot) {
	if (!sdmcSaveRoot || !sdmcSaveRoot[0]) return;
	strncpy(s_saveRoot, sdmcSaveRoot, sizeof(s_saveRoot) - 1);
	s_saveRoot[sizeof(s_saveRoot) - 1] = '\0';
	// Trim a trailing slash so path joins below stay single-slashed.
	size_t n = strlen(s_saveRoot);
	while (n > 0 && (s_saveRoot[n - 1] == '/' || s_saveRoot[n - 1] == '\\'))
		s_saveRoot[--n] = '\0';
	pslogf("profile: save root = %s", s_saveRoot);
}

const char* profile_save_root(void) { return s_saveRoot; }

// Creates a directory and every missing one above it. Errors are ignored: most of them
// exist already.
static void mkdirChain(const char* path) {
	char tmp[PROFILE_PATH_MAX];
	strncpy(tmp, path, sizeof(tmp) - 1);
	tmp[sizeof(tmp) - 1] = '\0';
	// Skip past the "sdmc:" drive prefix before looking for separators.
	char* p = strchr(tmp, ':');
	p = p ? p + 1 : tmp;
	if (*p == '/') p++;
	for (; *p; p++) {
		if (*p != '/') continue;
		*p = '\0';
		mkdir(tmp, 0777);
		*p = '/';
	}
	mkdir(tmp, 0777);
}

// ---------------------------------------------------------------------------
// container
// ---------------------------------------------------------------------------

// Checks a whole MC02 file (sizes and all three checksums, as FUN_006fd2f6 does) and
// returns its payload, or NULL with the reason logged. `what` names the file in the log,
// `wantB` is the payload size expected and `kind` what such a payload is called.
static const unsigned char* mc02PayloadSized(const unsigned char* data, size_t len,
		const char* what, unsigned int wantB, const char* kind) {
	if (len < PROFILE_MC02_DATA_OFF) {
		pslogf("profile: %s is %u bytes -- too short for an MC02 header", what, (unsigned)len);
		return NULL;
	}
	unsigned int magic = rdU32(data, 0x00);
	unsigned int total = rdU32(data, 0x04);
	unsigned int sizeA = rdU32(data, 0x08);
	unsigned int sizeB = rdU32(data, 0x0C);
	unsigned int sumA  = rdU32(data, 0x10);
	unsigned int sumB  = rdU32(data, 0x14);
	unsigned int sumH  = rdU32(data, 0x18);

	if (magic != PROFILE_MC02_MAGIC) {
		pslogf("profile: %s bad magic 0x%08X (want 'MC02')", what, magic);
		return NULL;
	}
	if (total != (unsigned int)len) {
		pslogf("profile: %s header totalSize %u != file length %u", what, total, (unsigned)len);
		return NULL;
	}
	if ((size_t)PROFILE_MC02_HDR_SIZE + sizeA + sizeB > len) {
		pslogf("profile: %s block sizes (%u + %u) overrun the file", what, sizeA, sizeB);
		return NULL;
	}

	unsigned int gotH = mcCrc(data, 0x18);
	unsigned int gotA = mcCrc(data + PROFILE_MC02_HDR_SIZE, sizeA);
	unsigned int gotB = mcCrc(data + PROFILE_MC02_HDR_SIZE + sizeA, sizeB);
	if (gotH != sumH || gotA != sumA || gotB != sumB) {
		pslogf("profile: %s checksum mismatch hdr %08X/%08X A %08X/%08X B %08X/%08X",
			what, sumH, gotH, sumA, gotA, sumB, gotB);
		return NULL;
	}
	if (sizeB != wantB) {
		pslogf("profile: %s payload is %u bytes, expected %u -- not %s",
			what, sizeB, wantB, kind);
		return NULL;
	}
	return data + PROFILE_MC02_HDR_SIZE + sizeA;
}

// The same for a profile save.
static const unsigned char* mc02Payload(const unsigned char* data, size_t len, const char* what) {
	return mc02PayloadSized(data, len, what, PROFILE_PAYLOAD_SIZE, "a UserProfile save");
}

// ---------------------------------------------------------------------------
// Payload parsing
// ---------------------------------------------------------------------------
// One entry of the part array of the car record at `rec`.
static unsigned int rdSlot(const unsigned char* b, size_t rec, unsigned int slot) {
	return rdU32(b, rec + REC_SLOTARRAY + (size_t)slot * 4);
}

// Reads `count` car records. `carTypeIsHash` is false only for stock cars, which store a
// car index and have no part array.
static void readRecords(const unsigned char* b, size_t base, size_t stride, int count,
                        ProfileCarRecord* out, bool carTypeIsHash) {
	// Only records long enough to hold the part array have one.
	const bool hasSlots = carTypeIsHash &&
		stride >= REC_SLOTARRAY + (PROFILE_SLOT_MAX + 1) * 4;
	for (int i = 0; i < count; i++) {
		size_t o = base + (size_t)i * stride;
		out[i].nameHash    = rdU32(b, o + REC_NAMEHASH);
		out[i].perf        = rdF32(b, o + REC_PERF);
		out[i].inUse       = rdU32(b, o + REC_INUSE);
		out[i].filter      = rdU32(b, o + REC_FILTER);
		out[i].carType     = carTypeIsHash ? 0 : rdU32(b, o + REC_CARTYPE);
		out[i].carTypeHash = carTypeIsHash ? rdU32(b, o + REC_CARTYPEHASH) : 0;
		if (!hasSlots)
			continue;
		out[i].hasRide      = rdU32(b, o + REC_HASRIDE);
		out[i].basePaint    = rdSlot(b, o, PROFILE_SLOT_BASE_PAINT);
		out[i].paintRoof    = rdSlot(b, o, PROFILE_SLOT_PAINT_ROOF);
		out[i].paintSpoiler = rdSlot(b, o, PROFILE_SLOT_PAINT_SPOILER);
		out[i].paintMirror  = rdSlot(b, o, PROFILE_SLOT_PAINT_MIRROR);
		out[i].paintRim     = rdSlot(b, o, PROFILE_SLOT_PAINT_RIM);
		out[i].paintSpinner = rdSlot(b, o, PROFILE_SLOT_PAINT_SPINNER);
		for (unsigned int v = 0; v < 4; v++)
			out[i].vinylLayer[v] = rdSlot(b, o, PROFILE_SLOT_VINYL_LAYER0 + v);
		out[i].neon           = rdSlot(b, o, PROFILE_SLOT_NEON);
		out[i].neonEngine     = rdSlot(b, o, PROFILE_SLOT_NEON_ENGINE);
		out[i].neonCabin      = rdSlot(b, o, PROFILE_SLOT_NEON_CABIN);
		out[i].neonTrunk      = rdSlot(b, o, PROFILE_SLOT_NEON_TRUNK);
		out[i].cabinNeonFrame = rdSlot(b, o, PROFILE_SLOT_CABIN_NEON_FRAME);
	}
}

// The settings blocks have the same layout on the PC and the 3DS, so they are copied
// whole.
static void writeOptions(unsigned char* b, const ProfileOptions* o) {
	memcpy(b + OFF_OPT_AUDIO, &o->audio, sizeof(o->audio));
	memcpy(b + OFF_OPT_GAMEPLAY, &o->gameplay, sizeof(o->gameplay));
	memcpy(b + OFF_OPT_PLAYER, o->player, sizeof(o->player));
	memcpy(b + OFF_OPT_VIDEO, &o->video, sizeof(o->video));
	memcpy(b + OFF_TRAX_SONGS, o->trax, sizeof(o->trax));
}

static void readOptions(const unsigned char* b, ProfileOptions* o) {
	_Static_assert(OFF_OPT_AUDIO + sizeof(OptAudio) == OFF_OPT_GAMEPLAY &&
	               OFF_OPT_GAMEPLAY + sizeof(OptGameplay) == OFF_OPT_PLAYER &&
	               OFF_OPT_PLAYER + sizeof(OptPlayer) * OPTIONS_PLAYERS == OFF_OPT_VIDEO,
	               "the settings blocks are contiguous in the payload");
	_Static_assert(OFF_TRAX_SONGS + sizeof(OptTraxSong) * OPTIONS_TRAX_SONGS == OFF_OPT_AUDIO,
	               "the EA Trax table ends where AudioSettings starts");
	memcpy(&o->audio, b + OFF_OPT_AUDIO, sizeof(o->audio));
	memcpy(&o->gameplay, b + OFF_OPT_GAMEPLAY, sizeof(o->gameplay));
	memcpy(o->player, b + OFF_OPT_PLAYER, sizeof(o->player));
	memcpy(&o->video, b + OFF_OPT_VIDEO, sizeof(o->video));

	// PORT: early saves of this port hold zeros in all four blocks, which would mean
	// every volume at 0. Retail never writes that, so such a save gets the defaults.
	bool allZero = true;
	for (size_t i = OFF_OPT_AUDIO; i < OFF_OPT_VIDEO + sizeof(OptVideo); i++) {
		if (b[i]) {
			allZero = false;
			break;
		}
	}
	if (allZero) {
		options_default(o, 0);
		pslog("profile options: all four blocks are zero (an early port save) -- using the defaults");
	}

	// The same for the EA Trax table: zeros, or anything that is not a permutation of
	// the 27 songs, is replaced by the default one.
	memcpy(o->trax, b + OFF_TRAX_SONGS, sizeof(o->trax));
	if (!options_trax_valid(o->trax)) {
		options_default_trax(o->trax);
		pslog("profile options: the EA Trax table is not a valid one -- using the default table");
	}
}

unsigned int profile_career_slot_hash(int slot) {
	char name[24];
	snprintf(name, sizeof(name), "CAREER_SLOT_%d", slot);
	return profile_ea_hash(name);
}

void profile_career_choose(NfsProfile* p, int slot, const unsigned int parts[PROFILE_CAR_SLOTS],
	float perf, bool traded)
{
	if (!p || slot < 0 || slot >= PROFILE_NUM_CAREER_SLOTS || !parts)
		return;
	ProfileCarRecord* c = &p->careerCar[slot];
	memcpy(p->careerParts[slot], parts, sizeof(p->careerParts[slot]));
	c->perf = perf;
	c->inUse = 1;
	c->filter = PROFILE_FILTER_CAREER;
	c->chosen = 1;
	// The record has a car now, and entry 0 of the part array says which.
	c->hasRide = 1;
	c->carTypeHash = parts[0];
	// The parts ProfileCarRecord keeps, as readRecords() does.
	c->basePaint    = parts[PROFILE_SLOT_BASE_PAINT];
	c->paintRoof    = parts[PROFILE_SLOT_PAINT_ROOF];
	c->paintSpoiler = parts[PROFILE_SLOT_PAINT_SPOILER];
	c->paintMirror  = parts[PROFILE_SLOT_PAINT_MIRROR];
	c->paintRim     = parts[PROFILE_SLOT_PAINT_RIM];
	c->paintSpinner = parts[PROFILE_SLOT_PAINT_SPINNER];
	for (unsigned int v = 0; v < 4; v++)
		c->vinylLayer[v] = parts[PROFILE_SLOT_VINYL_LAYER0 + v];
	c->neon           = parts[PROFILE_SLOT_NEON];
	c->neonEngine     = parts[PROFILE_SLOT_NEON_ENGINE];
	c->neonCabin      = parts[PROFILE_SLOT_NEON_CABIN];
	c->neonTrunk      = parts[PROFILE_SLOT_NEON_TRUNK];
	c->cabinNeonFrame = parts[PROFILE_SLOT_CABIN_NEON_FRAME];
	// A new car starts with default tunings.
	memset(p->careerTuning[slot], PROFILE_TUNING_DEFAULT, sizeof(p->careerTuning[slot]));
	p->careerCarWrite[slot] |= PROFILE_CAREER_WRITE_FILLED |
		(traded ? PROFILE_CAREER_WRITE_TRADED : 0);
}

// Refreshes the fields ProfileCarRecord keeps out of a part array.
static void recordFromParts(ProfileCarRecord* c, const unsigned int* parts) {
	c->carTypeHash  = parts[0];
	c->basePaint    = parts[PROFILE_SLOT_BASE_PAINT];
	c->paintRoof    = parts[PROFILE_SLOT_PAINT_ROOF];
	c->paintSpoiler = parts[PROFILE_SLOT_PAINT_SPOILER];
	c->paintMirror  = parts[PROFILE_SLOT_PAINT_MIRROR];
	c->paintRim     = parts[PROFILE_SLOT_PAINT_RIM];
	c->paintSpinner = parts[PROFILE_SLOT_PAINT_SPINNER];
	for (unsigned int v = 0; v < 4; v++)
		c->vinylLayer[v] = parts[PROFILE_SLOT_VINYL_LAYER0 + v];
	c->neon           = parts[PROFILE_SLOT_NEON];
	c->neonEngine     = parts[PROFILE_SLOT_NEON_ENGINE];
	c->neonCabin      = parts[PROFILE_SLOT_NEON_CABIN];
	c->neonTrunk      = parts[PROFILE_SLOT_NEON_TRUNK];
	c->cabinNeonFrame = parts[PROFILE_SLOT_CABIN_NEON_FRAME];
}

// FindEmptyTunedCarSlot (Speed.elf 0x8013427C): a slot is free while its name hash is 0.
int profile_tuned_free_slot(const NfsProfile* p) {
	if (!p)
		return -1;
	for (int i = 0; i < PROFILE_NUM_TUNED_SLOTS; i++)
		if (p->tunedCar[i].nameHash == 0)
			return i;
	return -1;
}

// The slot becomes TUNED_CAR_<slot>, a stock-performance car with default tunings.
bool profile_tuned_add(NfsProfile* p, int slot, const unsigned int parts[PROFILE_CAR_SLOTS],
	float perf)
{
	if (!p || slot < 0 || slot >= PROFILE_NUM_TUNED_SLOTS || !parts)
		return false;
	char name[24];
	snprintf(name, sizeof(name), "TUNED_CAR_%d", slot);
	ProfileCarRecord* c = &p->tunedCar[slot];
	memset(c, 0, sizeof(*c));
	c->nameHash = profile_ea_hash(name);
	c->perf = perf;
	c->inUse = 1;
	c->filter = PROFILE_FILTER_TUNED;
	c->hasRide = 1;
	memcpy(p->tunedParts[slot], parts, sizeof(p->tunedParts[slot]));
	recordFromParts(c, p->tunedParts[slot]);
	memset(p->tunedInstalledParts[slot], 0, sizeof(p->tunedInstalledParts[slot]));
	memset(p->tunedUpgradePath[slot], 0, sizeof(p->tunedUpgradePath[slot]));
	memset(p->tunedTuning[slot], PROFILE_TUNING_DEFAULT, sizeof(p->tunedTuning[slot]));
	p->tunedCarWrite[slot] |= PROFILE_CAREER_WRITE_FILLED;
	return true;
}

void profile_tuned_delete(NfsProfile* p, int slot) {
	if (!p || slot < 0 || slot >= PROFILE_NUM_TUNED_SLOTS)
		return;
	memset(&p->tunedCar[slot], 0, sizeof(p->tunedCar[slot]));
	memset(p->tunedParts[slot], 0, sizeof(p->tunedParts[slot]));
	memset(p->tunedInstalledParts[slot], 0, sizeof(p->tunedInstalledParts[slot]));
	memset(p->tunedUpgradePath[slot], 0, sizeof(p->tunedUpgradePath[slot]));
	// 100 on every slider, as in an unused record of a retail save.
	memset(p->tunedTuning[slot], PROFILE_TUNING_DEFAULT, sizeof(p->tunedTuning[slot]));
	p->tunedCarWrite[slot] |= PROFILE_CAREER_WRITE_FILLED;
}

void profile_tuned_to_work(NfsProfile* p, int slot) {
	if (!p || slot < 0 || slot >= PROFILE_NUM_TUNED_SLOTS)
		return;
	const int w = PROFILE_WORK_SLOT;
	p->careerCar[w] = p->tunedCar[slot];
	p->careerCar[w].locked = 0;
	p->careerCar[w].chosen = 1;
	memcpy(p->careerParts[w], p->tunedParts[slot], sizeof(p->careerParts[w]));
	memcpy(p->careerInstalledParts[w], p->tunedInstalledParts[slot],
		sizeof(p->careerInstalledParts[w]));
	memcpy(p->careerUpgradePath[w], p->tunedUpgradePath[slot], sizeof(p->careerUpgradePath[w]));
	memcpy(p->careerTuning[w], p->tunedTuning[slot], sizeof(p->careerTuning[w]));
	memset(p->careerOwnedParts[w], 0, sizeof(p->careerOwnedParts[w]));
	memset(p->careerOwnedBrands[w], 0, sizeof(p->careerOwnedBrands[w]));
	memset(p->careerVisualInv[w], 0, sizeof(p->careerVisualInv[w]));
	p->careerPartsSpend[w] = 0;
	p->careerCarWrite[w] = 0;
}

void profile_preset_to_work(NfsProfile* p, const unsigned int parts[PROFILE_CAR_SLOTS]) {
	if (!p || !parts)
		return;
	const int w = PROFILE_WORK_SLOT;
	memset(&p->careerCar[w], 0, sizeof(p->careerCar[w]));
	recordFromParts(&p->careerCar[w], parts);
	p->careerCar[w].chosen = 1;
	memcpy(p->careerParts[w], parts, sizeof(p->careerParts[w]));
	memset(p->careerInstalledParts[w], 0, sizeof(p->careerInstalledParts[w]));
	memset(p->careerUpgradePath[w], 0, sizeof(p->careerUpgradePath[w]));
	memset(p->careerTuning[w], 0, sizeof(p->careerTuning[w]));
	memset(p->careerOwnedParts[w], 0, sizeof(p->careerOwnedParts[w]));
	memset(p->careerOwnedBrands[w], 0, sizeof(p->careerOwnedBrands[w]));
	memset(p->careerVisualInv[w], 0, sizeof(p->careerVisualInv[w]));
	p->careerPartsSpend[w] = 0;
	p->careerCarWrite[w] = 0;
}

void profile_work_to_tuned(NfsProfile* p, int slot) {
	if (!p || slot < 0 || slot >= PROFILE_NUM_TUNED_SLOTS)
		return;
	const int w = PROFILE_WORK_SLOT;
	memcpy(p->tunedParts[slot], p->careerParts[w], sizeof(p->tunedParts[slot]));
	memcpy(p->tunedInstalledParts[slot], p->careerInstalledParts[w],
		sizeof(p->tunedInstalledParts[slot]));
	memcpy(p->tunedUpgradePath[slot], p->careerUpgradePath[w], sizeof(p->tunedUpgradePath[slot]));
	memcpy(p->tunedTuning[slot], p->careerTuning[w], sizeof(p->tunedTuning[slot]));
	p->tunedCar[slot].perf = p->careerCar[w].perf;
	recordFromParts(&p->tunedCar[slot], p->tunedParts[slot]);
}

// The career cars of a new career (PlayerCareerState::Default, Speed.elf 0x80123934):
// five empty records named CAREER_SLOT_<n>, all locked but the first. The current car is
// "CAREER_0", a name no slot has, so the player has no car until they buy one.
static void defaultCareerCars(NfsProfile* p) {
	for (int i = 0; i < PROFILE_NUM_CAREER_SLOTS; i++) {
		ProfileCarRecord* c = &p->careerCar[i];
		memset(c, 0, sizeof(*c));
		memset(p->careerParts[i], 0, sizeof(p->careerParts[i]));
		memset(p->careerOwnedParts[i], 0, sizeof(p->careerOwnedParts[i]));
		memset(p->careerInstalledParts[i], 0, sizeof(p->careerInstalledParts[i]));
		memset(p->careerOwnedBrands[i], 0, sizeof(p->careerOwnedBrands[i]));
		memset(p->careerUpgradePath[i], 0, sizeof(p->careerUpgradePath[i]));
		memset(p->careerTuning[i], PROFILE_TUNING_DEFAULT, sizeof(p->careerTuning[i]));
		p->careerPartsSpend[i] = 0;
		memset(p->careerVisualInv[i], 0, sizeof(p->careerVisualInv[i]));
		c->nameHash = profile_career_slot_hash(i);
		c->inUse = 1;
		c->filter = PROFILE_FILTER_CAREER;
		c->locked = i != 0;
		c->chosen = 0;
		// Have the next save write the default tunings and an empty inventory too.
		p->careerCarWrite[i] = PROFILE_CAREER_WRITE_FILLED | PROFILE_CAREER_WRITE_TRADED;
	}
	p->numCareerCars = PROFILE_NUM_CAREER_SLOTS;
	p->currentCarHash = profile_ea_hash("CAREER_0");
	p->hasCareerCar = false;
}

// Decodes a whole payload into `p`.
static void parsePayload(const unsigned char* b, NfsProfile* p) {
	memset(p, 0, sizeof(*p));

	memcpy(p->name, b + OFF_PROFILENAME, 32);
	p->name[31] = '\0';

	readRecords(b, OFF_STOCKCARS,  STRIDE_STOCK,  PROFILE_NUM_STOCK_SLOTS,  p->stockCar,  false);
	readRecords(b, OFF_TUNEDCARS,  STRIDE_TUNED,  PROFILE_NUM_TUNED_SLOTS,  p->tunedCar,  true);
	readRecords(b, OFF_CAREERCARS, STRIDE_CAREER, PROFILE_NUM_CAREER_SLOTS, p->careerCar, true);
	readRecords(b, OFF_ONLINECARS, STRIDE_ONLINE, PROFILE_NUM_ONLINE_SLOTS, p->onlineCar, true);
	_Static_assert(STRIDE_CAREER >= REC_SLOTARRAY + PROFILE_CAR_SLOTS * 4 &&
	               PROFILE_SLOT_MAX < PROFILE_CAR_SLOTS,
	               "careerParts must lie inside a career record");
	for (int i = 0; i < PROFILE_NUM_CAREER_SLOTS; i++) {
		const size_t rec = OFF_CAREERCARS + (size_t)i * STRIDE_CAREER;
		for (unsigned int s = 0; s < PROFILE_CAR_SLOTS; s++)
			p->careerParts[i][s] = rdSlot(b, rec, s);
		p->careerCar[i].locked = b[rec + REC_CAREER_LOCKED];
		p->careerCar[i].chosen = b[rec + REC_CAREER_CHOSEN];
		// The performance half: upgrade levels and fitted parts from the spec; owned
		// parts, brands and money spent from the inventory.
		const size_t spec = rec + REC_CAREER_PERF_SPEC;
		const size_t inv = rec + REC_CAREER_INVENTORY;
		for (int u = 0; u < PROFILE_NUM_UPGRADE_PATHS; u++) {
			const unsigned int w = rdU32(b, spec + SPEC_UPGRADES + (size_t)u * 4);
			memcpy(&p->careerUpgradePath[i][u], &w, 4);
		}
		memcpy(p->careerInstalledParts[i], b + spec + SPEC_INSTALLED,
			PROFILE_NUM_PERF_PARTS);
		memcpy(p->careerTuning[i], b + rec + REC_CAREER_TUNING, REC_CAREER_TUNING_N);
		memcpy(p->careerOwnedParts[i], b + inv + INV_OWNED_BITS,
			sizeof(p->careerOwnedParts[i]));
		p->careerPartsSpend[i] = rdU32(b, inv + INV_SPEND);
		for (int k = 0; k < PROFILE_NUM_PERF_PARTS; k++)
			p->careerOwnedBrands[i][k] = rdU32(b, inv + INV_BRANDS + (size_t)k * 4);
		memcpy(p->careerVisualInv[i], b + inv, PROFILE_INV_BLOCK_SIZE);
	}
	// The tuned cars' part arrays and performance specs, at the same record offsets.
	_Static_assert(STRIDE_TUNED >= REC_CAREER_TUNING + REC_CAREER_TUNING_N,
	               "a tuned record holds the slot array, the spec and the tunings");
	for (int i = 0; i < PROFILE_NUM_TUNED_SLOTS; i++) {
		const size_t rec = OFF_TUNEDCARS + (size_t)i * STRIDE_TUNED;
		for (unsigned int s = 0; s < PROFILE_CAR_SLOTS; s++)
			p->tunedParts[i][s] = rdSlot(b, rec, s);
		const size_t spec = rec + REC_CAREER_PERF_SPEC;
		for (int u = 0; u < PROFILE_NUM_UPGRADE_PATHS; u++) {
			const unsigned int w = rdU32(b, spec + SPEC_UPGRADES + (size_t)u * 4);
			memcpy(&p->tunedUpgradePath[i][u], &w, 4);
		}
		memcpy(p->tunedInstalledParts[i], b + spec + SPEC_INSTALLED, PROFILE_NUM_PERF_PARTS);
		memcpy(p->tunedTuning[i], b + rec + REC_CAREER_TUNING, REC_CAREER_TUNING_N);
	}
	p->numStockCars  = rdU32(b, OFF_NUM_STOCKCARS);
	p->numCareerCars = rdU32(b, OFF_NUM_CAREERCARS);
	p->numOnlineCars = rdU32(b, OFF_NUM_ONLINECARS);

	const size_t body = OFF_CAREERBODY;
	p->cash            = rdU32(b, body + B_CASH);
	p->jumpToGarage    = b[body + B_JUMP_TO_GARAGE] != 0;
	p->racesEntered    = rdU32(b, body + B_RACES_ENTERED);
	p->stage0Timeout   = b[body + B_STAGE0_TIMEOUT] != 0;
	p->csCanSeeEvents  = b[body + B_CS_SEE_EVENTS] != 0;
	p->careerStage     = rdU32(b, body + B_CAREER_STAGE);
	p->numStateRecords = rdU32(b, body + B_NUM_RECORDS);
	p->careerStarted   = b[body + B_CAREER_STARTED] != 0;
	p->hasCareerCar    = b[body + B_HAS_CAREER_CAR] != 0;
	p->currentCarHash  = rdU32(b, body + B_CURRENT_CAR);
	p->respawnPos[0]   = rdF32(b, body + B_RESPAWN_POS + 0);
	p->respawnPos[1]   = rdF32(b, body + B_RESPAWN_POS + 4);
	p->respawnPos[2]   = rdF32(b, body + B_RESPAWN_POS + 8);
	p->respawnHeading  = rdU16(b, body + B_RESPAWN_HEADING);
	// PORT: early saves of this port stored a respawn point without setting the flag, so
	// any point other than the origin counts as valid.
	p->respawnValid    = b[body + B_RESPAWN_VALID] != 0 ||
		p->respawnPos[0] != 0.0f || p->respawnPos[1] != 0.0f || p->respawnPos[2] != 0.0f;
	p->careerTime      = rdF32(b, body + B_CAREER_TIME);
	p->careerSettings  = rdU32(b, OFF_CAREERSETTINGS);
	memcpy(p->mapFilter, b + OFF_CAREERTAIL, CAREERTAIL_FILTERS);
	memcpy(p->speechBlock, b + OFF_CAREERSPEECH, PROFILE_SPEECH_BLOCK);
	p->autosave         = b[OFF_AUTOSAVE] != 0;
	p->autosaveNoPrompt = b[OFF_AUTOSAVE_NOPROMPT] != 0;
	readOptions(b, &p->options);

	// The event progress table. `stateRecCount` is the file's own count, limited to the
	// array: entries past it are stale. numCompleted counts every non-empty entry and is
	// only logged beside it; if the two disagree, suspect the layout.
	p->stateRecCount = p->numStateRecords > PROFILE_NUM_STATE_RECORDS
		? PROFILE_NUM_STATE_RECORDS : p->numStateRecords;
	for (int i = 0; i < PROFILE_NUM_STATE_RECORDS; i++) {
		const size_t r = body + B_STATE_RECORDS + (size_t)i * 8;
		if (rdU32(b, r) != 0) p->numCompleted++;
		p->stateRec[i].eventId = rdU32(b, r);
		p->stateRec[i].type    = b[r + 4];
		p->stateRec[i].pad     = b[r + 5];
		p->stateRec[i].state   = b[r + 6];
		p->stateRec[i].pad2    = b[r + 7];
	}
	for (int i = 0; i < PROFILE_NUM_BANK_FLAGS; i++) {
		p->bankFlags[i] = b[body + B_BANK_FLAGS + i];
		if (b[body + B_BANK_FLAGS + i]) p->numBankPickups++;
	}
	for (int s = 0; s < PROFILE_NUM_STAGES; s++) {
		const size_t r = OFF_STAGEINFO + (size_t)s * STRIDE_STAGEINFO;
		ProfileStageInfo* st = &p->stage[s];
		p->stageCompleted[s] = b[r + STAGE_COMPLETED] != 0;
		for (int i = 0; i < PROFILE_STAGE_WORLD_RACES; i++)
			st->worldRace[i] = rdU32(b, r + STAGE_WORLD_RACES + (size_t)i * 4);
		for (int i = 0; i < PROFILE_STAGE_SPONSOR_RACES; i++)
			st->sponsorRace[i] = rdU32(b, r + STAGE_SPONSOR_RACES + (size_t)i * 4);
		for (int i = 0; i < PROFILE_STAGE_URL_RACES; i++)
			st->urlRace[i] = rdU32(b, r + STAGE_URL_RACES + (size_t)i * 4);
		for (int i = 0; i < PROFILE_STAGE_SHOWCASES; i++)
			st->showcase[i] = rdU32(b, r + STAGE_SHOWCASES + (size_t)i * 4);
		st->sponsorPoints = rdF32(b, r + STAGE_SPONSOR_PTS);
		st->sponsorPointRaces = (int)rdU32(b, r + STAGE_SPONSOR_PTS_RACES);
		st->outrunWins = (int)rdU32(b, r + STAGE_OUTRUN_WINS);
		for (int i = 0; i < PROFILE_STAGE_SPONSORS; i++)
			st->sponsor[i] = rdU32(b, r + STAGE_SPONSORS + (size_t)i * 4);
	}
	for (int i = 0; i < PROFILE_NUM_HIGHSCORES; i++) {
		const size_t r = OFF_HIGHSCORES + (size_t)i * 8;
		p->highScores[i].trackId  = (short)rdU16(b, r);
		p->highScores[i].category = b[r + 2];
		p->highScores[i].kind     = b[r + 3];
		p->highScores[i].value    = (int)rdU32(b, r + 4);
	}

	// The SMS queue: empty slots are dropped and both counts redone, as retail's loader
	// does.
	for (int i = 0; i < SMS_SLOTS; i++) {
		const size_t s = OFF_SMSQUEUE + (size_t)i * SMS_SLOT_STRIDE;
		const unsigned int id = rdU32(b, s + SMS_SLOT_ID);
		if (id == 0)
			continue;
		if (p->smsCount < PROFILE_MAX_SMS) {
			ProfileSmsSlot* m = &p->sms[p->smsCount];
			m->slot = (unsigned short)i;
			m->id = id;
			m->read = b[s + SMS_SLOT_READ];
			m->popped = b[s + SMS_SLOT_POPPED];
			m->deleted = b[s + SMS_SLOT_DELETED];
			m->sortable = b[s + SMS_SLOT_SORTABLE];
			m->bodyFrameId = rdU32(b, s + SMS_SLOT_BODYFRAME);
			m->argId = rdU32(b, s + SMS_SLOT_ARG);
			m->subjectFrameId = rdU32(b, s + SMS_SLOT_SUBJFRAME);
		}
		p->smsCount++;
		if (b[s + SMS_SLOT_READ] == 0 && b[s + SMS_SLOT_DELETED] != 1)
			p->smsUnread++;
	}
	if (p->smsCount > PROFILE_MAX_SMS)
		p->smsCount = PROFILE_MAX_SMS;

	// PORT: early saves of this port have no career car records at all, which retail
	// never writes. They get a new career's five.
	bool noCareerCars = p->numCareerCars == 0;
	for (int i = 0; i < PROFILE_NUM_CAREER_SLOTS && noCareerCars; i++)
		if (p->careerCar[i].nameHash != 0)
			noCareerCars = false;
	if (noCareerCars && !p->hasCareerCar) {
		defaultCareerCars(p);
		pslog("profile: no career car records (an early port save) -- using "
		      "Default__17PlayerCareerState's five, slot 0 open");
	}

	p->currentCarSlot = -1;
	for (int i = 0; i < PROFILE_NUM_CAREER_SLOTS; i++) {
		if (p->careerCar[i].nameHash == p->currentCarHash && p->currentCarHash != 0) {
			p->currentCarSlot = i;
			break;
		}
	}
}

// Loads the one file at `path`, with no fallback to its mirror.
static bool loadSaveFile(const char* path, NfsProfile* out) {
	FILE* f = fopen(path, "rb");
	if (!f) {
		pslogf("profile_load_file: fopen(%s) failed", path);
		return false;
	}
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len <= 0 || len > (long)(PROFILE_FILE_SIZE * 2)) {
		pslogf("profile_load_file: %s has implausible length %ld", path, len);
		fclose(f);
		return false;
	}
	unsigned char* data = (unsigned char*)malloc((size_t)len);
	if (!data) {
		pslog("profile_load_file: malloc failed");
		fclose(f);
		return false;
	}
	size_t got = fread(data, 1, (size_t)len, f);
	fclose(f);
	if (got != (size_t)len) {
		pslogf("profile_load_file: short read on %s (%u/%ld)", path, (unsigned)got, len);
		free(data);
		return false;
	}

	const unsigned char* payload = mc02Payload(data, (size_t)len, path);
	if (!payload) {
		free(data);
		return false;
	}

	parsePayload(payload, out);
	out->isLoaded = true;
	strncpy(out->sourcePath, path, sizeof(out->sourcePath) - 1);
	out->sourcePath[sizeof(out->sourcePath) - 1] = '\0';
	free(data);

	char stages[PROFILE_NUM_STAGES + 1];
	for (int s = 0; s < PROFILE_NUM_STAGES; s++)
		stages[s] = out->stageCompleted[s] ? '1' : '0';
	stages[PROFILE_NUM_STAGES] = '\0';
	int highScores = 0;
	for (int i = 0; i < PROFILE_NUM_HIGHSCORES; i++)
		if (out->highScores[i].trackId != 0) highScores++;
	pslogf("profile_load_file: %s -> \"%s\" cash=$%u stage=%u events=%u/%u banks=%u "
	       "cars stock=%u career=%u current=%s sms=%u/%u unread stages=%s highscores=%d",
		path, out->name, out->cash, out->careerStage,
		out->numCompleted, out->numStateRecords, out->numBankPickups,
		out->numStockCars, out->numCareerCars,
		out->currentCarSlot >= 0 ? "yes" : "none",
		out->smsUnread, out->smsCount, stages, highScores);
	return true;
}

bool profile_load_file(const char* path, NfsProfile* out) {
	if (loadSaveFile(path, out))
		return true;
	// A save cut short by a power loss still has its whole mirror beside it. The profile
	// keeps the main file's path, so the next save repairs it (profile_save_career()).
	char mirror[PROFILE_PATH_MAX + 8];
	snprintf(mirror, sizeof(mirror), "%s" PROFILE_MIRROR_EXT, path);
	if (!loadSaveFile(mirror, out))
		return false;
	pslogf("profile_load_file: %s failed its checks -- loaded its mirror instead", path);
	strncpy(out->sourcePath, path, sizeof(out->sourcePath) - 1);
	out->sourcePath[sizeof(out->sourcePath) - 1] = '\0';
	return true;
}

// ---------------------------------------------------------------------------
// Listing
// ---------------------------------------------------------------------------

// Early builds of this port saved a bare GameCube-layout buffer of this size, with no
// container and no profile name inside; the file name is the only name it has.
#define LEGACY_TOTAL_SIZE 48018

// Most of those files are empty but for three flag bytes. Listing them would add a blank
// profile, and with more than one entry the boot flow shows the profile list instead of
// loading the only real save. A real UserProfile has far more non-zero bytes than this.
#define LEGACY_MIN_NONZERO 64

// Checks that `path` is a legacy file with something in it and takes the profile's name
// from the file name ("Player.sav" -> "Player").
static bool readLegacyName(const char* path, char out[32]) {
	FILE* f = fopen(path, "rb");
	if (!f) return false;
	fseek(f, 0, SEEK_END);
	const long len = ftell(f);
	if (len != (long)LEGACY_TOTAL_SIZE) { fclose(f); return false; }

	// Read in small pieces, stopping as soon as there is enough.
	fseek(f, 0, SEEK_SET);
	unsigned char chunk[4096];
	long nonZero = 0;
	size_t got;
	while (nonZero < LEGACY_MIN_NONZERO && (got = fread(chunk, 1, sizeof(chunk), f)) > 0) {
		for (size_t i = 0; i < got; i++)
			if (chunk[i]) nonZero++;
	}
	fclose(f);
	if (nonZero < LEGACY_MIN_NONZERO) {
		pslogf("profile_list: skipping empty legacy file %s (%ld non-zero byte(s))",
			path, nonZero);
		return false;
	}

	const char* base = strrchr(path, '/');
	base = base ? base + 1 : path;
	size_t n = strlen(base);
	if (n > 4) n -= 4; // drop the ".sav" the caller already matched
	if (n == 0 || n > 31) return false;
	memset(out, 0, 32);
	memcpy(out, base, n);
	return true;
}

// Reads the profile name out of a save. The container is checked first, so a corrupt file
// is never listed.
static bool readRealName(const char* path, char out[32]) {
	FILE* f = fopen(path, "rb");
	if (!f) return false;
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len != (long)PROFILE_FILE_SIZE) { fclose(f); return false; }
	unsigned char* data = (unsigned char*)malloc((size_t)len);
	if (!data) { fclose(f); return false; }
	size_t got = fread(data, 1, (size_t)len, f);
	fclose(f);
	if (got != (size_t)len) { free(data); return false; }

	const unsigned char* payload = mc02Payload(data, (size_t)len, path);
	if (!payload) { free(data); return false; }
	memcpy(out, payload + OFF_PROFILENAME, 32);
	out[31] = '\0';
	free(data);
	return out[0] != '\0';
}

int profile_list(ProfileEntry* out, int maxEntries) {
	int count = 0;

	// 1. the real layout: <root>/<Name>/<Name>
	DIR* d = opendir(s_saveRoot);
	if (d) {
		struct dirent* ent;
		while (count < maxEntries && (ent = readdir(d)) != NULL) {
			if (ent->d_name[0] == '.') continue;
			// Covers are sibling folders ("<Profile> Magazine <N>", "<Profile> DVD
			// <N>"). Their payload size differs, so the check below skips them
			// whatever the profile is called.
			char path[PROFILE_PATH_MAX];
			snprintf(path, sizeof(path), "%s/%s/%s", s_saveRoot, ent->d_name, ent->d_name);
			char name[32];
			if (!readRealName(path, name)) {
				// A save cut short is listed by its mirror.
				char mirror[PROFILE_PATH_MAX + 8];
				snprintf(mirror, sizeof(mirror), "%s" PROFILE_MIRROR_EXT, path);
				if (!readRealName(mirror, name)) continue;
			}

			memcpy(out[count].name, name, 32);
			strncpy(out[count].path, path, sizeof(out[count].path) - 1);
			out[count].path[sizeof(out[count].path) - 1] = '\0';
			out[count].legacy = false;
			count++;
		}
		closedir(d);
	} else {
		pslogf("profile_list: %s doesn't exist yet", s_saveRoot);
	}

	// 2. files left by early builds of this port
	d = opendir(LEGACY_PROFILE_DIR);
	if (d) {
		struct dirent* ent;
		while (count < maxEntries && (ent = readdir(d)) != NULL) {
			size_t len = strlen(ent->d_name);
			if (len < 5 || strcmp(ent->d_name + len - 4, ".sav") != 0) continue;
			char path[PROFILE_PATH_MAX];
			snprintf(path, sizeof(path), "%s/%s", LEGACY_PROFILE_DIR, ent->d_name);
			char name[32];
			if (!readLegacyName(path, name)) continue;

			memcpy(out[count].name, name, 32);
			strncpy(out[count].path, path, sizeof(out[count].path) - 1);
			out[count].path[sizeof(out[count].path) - 1] = '\0';
			out[count].legacy = true;
			count++;
		}
		closedir(d);
	}

	pslogf("profile_list: found %d profile(s) under %s (+legacy)", count, s_saveRoot);
	for (int i = 0; i < count; i++)
		pslogf("profile_list:   [%d] \"%s\" %s%s", i, out[i].name, out[i].path,
			out[i].legacy ? "  (legacy)" : "");
	return count;
}

// ---------------------------------------------------------------------------
// Delete
// ---------------------------------------------------------------------------

// Removes every file in `dir`, then `dir` itself. Profile and cover
// directories hold only files, so this does not recurse.
static bool removeDirFiles(const char* dir) {
	DIR* d = opendir(dir);
	if (!d) return false;
	struct dirent* ent;
	while ((ent = readdir(d)) != NULL) {
		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
		char path[PROFILE_PATH_MAX + 64];
		snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
		if (remove(path) != 0) pslogf("profile_delete: remove(%s) failed", path);
	}
	closedir(d);
	if (rmdir(dir) != 0) {
		pslogf("profile_delete: rmdir(%s) failed", dir);
		return false;
	}
	return true;
}

// True for "<name> Magazine <N>" and "<name> DVD <N>", the covers of profile `name`.
static bool isCoverOf(const char* ent, const char* name) {
	const size_t n = strlen(name);
	if (strncmp(ent, name, n) != 0 || ent[n] != ' ') return false;
	const char* r = ent + n + 1;
	if (strncmp(r, "Magazine ", 9) == 0) r += 9;
	else if (strncmp(r, "DVD ", 4) == 0) r += 4;
	else return false;
	if (!*r) return false;
	for (; *r; r++)
		if (*r < '0' || *r > '9') return false;
	return true;
}

// Retail deletes the save and every memory card file whose name starts with the profile's
// (MemoryCard::Delete, SpeedPS.elf 0x8010607C; BuildDeleteList, 0x800F07F4). Here that is
// the profile's folder and its cover folders; a legacy entry is a single file.
bool profile_delete(const ProfileEntry* e) {
	if (!e || !e->name[0]) return false;
	if (e->legacy) {
		const bool ok = remove(e->path) == 0;
		pslogf("profile_delete: legacy %s %s", e->path, ok ? "removed" : "remove failed");
		return ok;
	}
	char dir[PROFILE_PATH_MAX];
	snprintf(dir, sizeof(dir), "%s/%s", s_saveRoot, e->name);
	const bool ok = removeDirFiles(dir);
	int covers = 0;
	DIR* d = opendir(s_saveRoot);
	if (d) {
		// Collect the names first: removing entries while readdir walks the same
		// directory isn't safe.
		char found[32][64];
		int nf = 0;
		struct dirent* ent;
		while (nf < 32 && (ent = readdir(d)) != NULL)
			if (strlen(ent->d_name) < 64 && isCoverOf(ent->d_name, e->name))
				strcpy(found[nf++], ent->d_name);
		closedir(d);
		for (int i = 0; i < nf; i++) {
			char cdir[PROFILE_PATH_MAX + 64];
			snprintf(cdir, sizeof(cdir), "%s/%s", s_saveRoot, found[i]);
			if (removeDirFiles(cdir)) covers++;
		}
	}
	pslogf("profile_delete: \"%s\" %s, %d cover(s) removed", e->name,
		ok ? "removed" : "remove failed", covers);
	return ok;
}

// ---------------------------------------------------------------------------
// Defaults and creation
// ---------------------------------------------------------------------------
void profile_default_player1(NfsProfile* out) {
	memset(out, 0, sizeof(*out));
	strcpy(out->name, "Player 1");
	out->currentCarSlot = -1;
	out->isLoaded = false;
	// UserProfile::Default (SPEED2.EXE 0x515AA0): default options, career settings 1,
	// Autosave on Prompt. What isn't set below is zero in a new profile.
	options_default(&out->options, 0);
	out->careerSettings = 1;
	out->autosave = true;
	out->autosaveNoPrompt = false;
	// The five empty career slots. currentCarSlot stays -1: no car yet.
	defaultCareerCars(out);
	out->currentCarSlot = -1;
	// Unused tuned records hold 100 on every slider too.
	memset(out->tunedTuning, PROFILE_TUNING_DEFAULT, sizeof(out->tunedTuning));
	// Every zone type shown on the world map.
	memset(out->mapFilter, 1, sizeof(out->mapFilter));
	// The career clock starts at -1 (SPEED2.EXE 0x53283D).
	out->careerTime = -1.0f;
}

bool profile_save_create(const char* name, unsigned startCash) {
	char nameBuf[32];
	memset(nameBuf, 0, sizeof(nameBuf));
	strncpy(nameBuf, name, PROFILE_NAME_MAX);
	if (nameBuf[0] == '\0') {
		pslog("profile_save_create: refusing to create an unnamed profile");
		return false;
	}

	unsigned char* payload = (unsigned char*)calloc(1, PROFILE_PAYLOAD_SIZE);
	if (!payload) {
		pslog("profile_save_create: calloc failed");
		return false;
	}
	// The same new profile as profile_default_player1(), written straight into the
	// payload; anything not set stays zero.
	memcpy(payload + OFF_PROFILENAME, nameBuf, 32);
	ProfileOptions opts;
	options_default(&opts, 0);
	writeOptions(payload, &opts);
	wrU32(payload, OFF_CAREERSETTINGS, 1);
	payload[OFF_AUTOSAVE] = 1;
	// The five career slots, as defaultCareerCars() sets them up.
	for (int i = 0; i < PROFILE_NUM_CAREER_SLOTS; i++) {
		const size_t rec = OFF_CAREERCARS + (size_t)i * STRIDE_CAREER;
		wrU32(payload, rec + REC_NAMEHASH, profile_career_slot_hash(i));
		wrU32(payload, rec + REC_INUSE, 1);
		wrU32(payload, rec + REC_FILTER, PROFILE_FILTER_CAREER);
		memset(payload + rec + REC_CAREER_TUNING, REC_CAREER_TUNING_DEF, REC_CAREER_TUNING_N);
		payload[rec + REC_CAREER_LOCKED] = i != 0;
	}
	wrU32(payload, OFF_NUM_CAREERCARS, PROFILE_NUM_CAREER_SLOTS);
	wrU32(payload, OFF_CAREERBODY + B_CURRENT_CAR, profile_ea_hash("CAREER_0"));
	// The wallet: nothing but the cheat codes' bonus.
	wrU32(payload, OFF_CAREERBODY + B_CASH, startCash);
	// Every zone type shown on the world map.
	memset(payload + OFF_CAREERTAIL, 1, CAREERTAIL_FILTERS);
	// The career clock, -1.0f.
	wrU32(payload, OFF_CAREERBODY + B_CAREER_TIME, 0xBF800000u);

	// The MC02 container around it (FUN_006fc226).
	unsigned char blockA[PROFILE_MC02_BLOCKA];
	wrU32(blockA, 0, 0x10D);
	wrU32(blockA, 4, PROFILE_PAYLOAD_SIZE);

	unsigned char hdr[PROFILE_MC02_HDR_SIZE];
	wrU32(hdr, 0x00, PROFILE_MC02_MAGIC);
	wrU32(hdr, 0x04, PROFILE_FILE_SIZE);
	wrU32(hdr, 0x08, PROFILE_MC02_BLOCKA);
	wrU32(hdr, 0x0C, PROFILE_PAYLOAD_SIZE);
	wrU32(hdr, 0x10, mcCrc(blockA, sizeof(blockA)));
	wrU32(hdr, 0x14, mcCrc(payload, PROFILE_PAYLOAD_SIZE));
	wrU32(hdr, 0x18, mcCrc(hdr, 0x18));

	char dir[PROFILE_PATH_MAX];
	snprintf(dir, sizeof(dir), "%s/%s", s_saveRoot, nameBuf);
	mkdirChain(dir);

	char path[PROFILE_PATH_MAX];
	snprintf(path, sizeof(path), "%s/%s", dir, nameBuf);

	FILE* f = fopen(path, "wb");
	if (!f) {
		pslogf("profile_save_create: fopen(%s) failed", path);
		free(payload);
		return false;
	}
	size_t written = fwrite(hdr, 1, sizeof(hdr), f);
	written += fwrite(blockA, 1, sizeof(blockA), f);
	written += fwrite(payload, 1, PROFILE_PAYLOAD_SIZE, f);
	fclose(f);
	free(payload);

	if (written != (size_t)PROFILE_FILE_SIZE) {
		pslogf("profile_save_create: short write to %s (%u/%u)",
			path, (unsigned)written, (unsigned)PROFILE_FILE_SIZE);
		return false;
	}
	pslogf("profile_save_create: wrote %s (%u bytes, MC02, profile \"%s\")",
		path, (unsigned)written, nameBuf);
	return true;
}

// ---------------------------------------------------------------------------
// Writing the career back
// ---------------------------------------------------------------------------

// Reads a whole file into a new buffer; NULL, with the reason logged, on any failure.
static unsigned char* readWhole(const char* path, size_t* outLen) {
	FILE* f = fopen(path, "rb");
	if (!f) {
		pslogf("profile_save_career: fopen(%s) failed", path);
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	unsigned char* data = (len > 0 && len <= (long)(PROFILE_FILE_SIZE * 2))
		? (unsigned char*)malloc((size_t)len) : NULL;
	if (!data || fread(data, 1, (size_t)len, f) != (size_t)len) {
		pslogf("profile_save_career: could not read %s", path);
		free(data);
		fclose(f);
		return NULL;
	}
	fclose(f);
	*outLen = (size_t)len;
	return data;
}

// Creates or replaces a file. False when it was not written whole.
static bool writeWhole(const char* path, const unsigned char* data, size_t len) {
	FILE* f = fopen(path, "wb");
	if (!f)
		return false;
	const bool ok = fwrite(data, 1, len, f) == len;
	return fclose(f) == 0 && ok;
}

// Overwrites a file of the same size where it lies, so that the card has no new space to
// allocate, which can take seconds on a full or slow one. A missing file, or one of
// another size, is created afresh.
static bool writeInPlace(const char* path, const unsigned char* data, size_t len) {
	FILE* f = fopen(path, "r+b");
	if (f) {
		fseek(f, 0, SEEK_END);
		if (ftell(f) != (long)len) {
			fclose(f);
			f = NULL;
		} else {
			fseek(f, 0, SEEK_SET);
		}
	}
	if (!f)
		return writeWhole(path, data, len);
	bool ok = fwrite(data, 1, len, f) == len;
	ok = fflush(f) == 0 && ok;
	return fclose(f) == 0 && ok;
}

bool profile_save_career(NfsProfile* p) {
	if (!p->isLoaded || !p->sourcePath[0]) {
		pslog("profile_save_career: no loaded save to write back to");
		return false;
	}
	char path[PROFILE_PATH_MAX + 8];
	size_t len = 0;
	unsigned char* data = readWhole(p->sourcePath, &len);
	// The new save is built on a valid old one: the main file, or its mirror when a power
	// loss tore the main file.
	const unsigned char* payloadC = data ? mc02Payload(data, len, p->sourcePath) : NULL;
	const bool torn = !payloadC;
	if (torn) {
		free(data);
		snprintf(path, sizeof(path), "%s" PROFILE_MIRROR_EXT, p->sourcePath);
		data = readWhole(path, &len);
		payloadC = data ? mc02Payload(data, len, path) : NULL;
		if (!payloadC) {
			free(data);
			return false;
		}
		pslogf("profile_save_career: %s is damaged -- saving from its mirror", p->sourcePath);
	}

	// Keep a copy of the save as it was before the port first wrote to it.
	snprintf(path, sizeof(path), "%s.bak", p->sourcePath);
	FILE* probe = fopen(path, "rb");
	if (probe) {
		fclose(probe);
	} else if (!writeWhole(path, data, len)) {
		pslogf("profile_save_career: could not write the backup %s -- not saving", path);
		free(data);
		return false;
	}

	// The career's progress: wallet, event records, respawn point, counters and flags.
	unsigned char* b = data + (payloadC - data);
	const size_t body = OFF_CAREERBODY;
	wrU32(b, body + B_CASH, p->cash);
	wrU32(b, body + B_NUM_RECORDS, p->stateRecCount);
	for (unsigned int i = 0; i < p->stateRecCount; i++) {
		const size_t r = body + B_STATE_RECORDS + (size_t)i * 8;
		wrU32(b, r, p->stateRec[i].eventId);
		b[r + 4] = p->stateRec[i].type;
		b[r + 5] = p->stateRec[i].pad;
		b[r + 6] = p->stateRec[i].state;
		b[r + 7] = p->stateRec[i].pad2;
	}
	for (int k = 0; k < 3; k++) {
		unsigned int v;
		memcpy(&v, &p->respawnPos[k], 4);
		wrU32(b, body + B_RESPAWN_POS + (size_t)k * 4, v);
	}
	wrU32(b, body + B_RACES_ENTERED, p->racesEntered);
	// The bank pickups claimed.
	memcpy(b + body + B_BANK_FLAGS, p->bankFlags, PROFILE_NUM_BANK_FLAGS);
	// The flags that open and close stage 0's races.
	b[body + B_STAGE0_TIMEOUT] = p->stage0Timeout ? 1 : 0;
	b[body + B_CS_SEE_EVENTS]  = p->csCanSeeEvents ? 1 : 0;
	b[body + B_JUMP_TO_GARAGE] = p->jumpToGarage ? 1 : 0;
	b[body + B_RESPAWN_VALID]       = p->respawnValid ? 1 : 0;
	b[body + B_RESPAWN_HEADING]     = (unsigned char)(p->respawnHeading & 0xFF);
	b[body + B_RESPAWN_HEADING + 1] = (unsigned char)(p->respawnHeading >> 8);
	{
		unsigned int v;
		memcpy(&v, &p->careerTime, 4);
		wrU32(b, body + B_CAREER_TIME, v);
	}
	// The car the career drives.
	b[body + B_HAS_CAREER_CAR] = p->hasCareerCar ? 1 : 0;
	wrU32(b, body + B_CURRENT_CAR, p->currentCarHash);
	// The first career movie has played.
	b[body + B_CAREER_STARTED] = p->careerStarted ? 1 : 0;
	// The current stage.
	wrU32(b, body + B_CAREER_STAGE, p->careerStage);

	// The tuned cars. An emptied slot is zeroed; one that was never used is left alone.
	for (int i = 0; i < PROFILE_NUM_TUNED_SLOTS; i++) {
		const size_t rec = OFF_TUNEDCARS + (size_t)i * STRIDE_TUNED;
		const ProfileCarRecord* c = &p->tunedCar[i];
		if (!c->nameHash) {
			if (p->tunedCarWrite[i] & PROFILE_CAREER_WRITE_FILLED)
				memset(b + rec, 0, STRIDE_TUNED);
			continue;
		}
		unsigned int perf;
		memcpy(&perf, &c->perf, 4);
		wrU32(b, rec + REC_NAMEHASH, c->nameHash);
		wrU32(b, rec + REC_PERF, perf);
		wrU32(b, rec + REC_INUSE, c->inUse);
		wrU32(b, rec + REC_FILTER, c->filter);
		wrU32(b, rec + REC_HASRIDE, c->hasRide);
		for (unsigned int s = 0; s < PROFILE_CAR_SLOTS; s++)
			wrU32(b, rec + REC_SLOTARRAY + (size_t)s * 4, p->tunedParts[i][s]);
		if (p->tunedCarWrite[i] & PROFILE_CAREER_WRITE_FILLED) {
			memset(b + rec + REC_CAREER_PERF_SPEC, 0, REC_CAREER_PERF_SPEC_N);
			memset(b + rec + REC_CAREER_TUNING, REC_CAREER_TUNING_DEF, REC_CAREER_TUNING_N);
		}
		memcpy(b + rec + REC_CAREER_TUNING, p->tunedTuning[i], REC_CAREER_TUNING_N);
		const size_t spec = rec + REC_CAREER_PERF_SPEC;
		for (int u = 0; u < PROFILE_NUM_UPGRADE_PATHS; u++) {
			unsigned int w;
			memcpy(&w, &p->tunedUpgradePath[i][u], 4);
			wrU32(b, spec + SPEC_UPGRADES + (size_t)u * 4, w);
		}
		memcpy(b + spec + SPEC_INSTALLED, p->tunedInstalledParts[i], PROFILE_NUM_PERF_PARTS);
	}

	// The career cars.
	wrU32(b, OFF_NUM_CAREERCARS, p->numCareerCars);
	for (int i = 0; i < PROFILE_NUM_CAREER_SLOTS; i++) {
		const size_t rec = OFF_CAREERCARS + (size_t)i * STRIDE_CAREER;
		const ProfileCarRecord* c = &p->careerCar[i];
		unsigned int perf;
		memcpy(&perf, &c->perf, 4);
		wrU32(b, rec + REC_NAMEHASH, c->nameHash);
		wrU32(b, rec + REC_PERF, perf);
		wrU32(b, rec + REC_INUSE, c->inUse);
		wrU32(b, rec + REC_FILTER, c->filter);
		wrU32(b, rec + REC_HASRIDE, c->hasRide);
		for (unsigned int s = 0; s < PROFILE_CAR_SLOTS; s++)
			wrU32(b, rec + REC_SLOTARRAY + (size_t)s * 4, p->careerParts[i][s]);
		b[rec + REC_CAREER_LOCKED] = c->locked;
		b[rec + REC_CAREER_CHOSEN] = c->chosen;
		if (p->careerCarWrite[i] & PROFILE_CAREER_WRITE_FILLED) {
			memset(b + rec + REC_CAREER_PERF_SPEC, 0, REC_CAREER_PERF_SPEC_N);
			memset(b + rec + REC_CAREER_TUNING, REC_CAREER_TUNING_DEF, REC_CAREER_TUNING_N);
		}
		if (p->careerCarWrite[i] & PROFILE_CAREER_WRITE_TRADED)
			memset(b + rec + REC_CAREER_INVENTORY, 0, REC_CAREER_INVENTORY_N);
		// The performance half goes after the resets, which only clear what is not
		// written here.
		memcpy(b + rec + REC_CAREER_TUNING, p->careerTuning[i], REC_CAREER_TUNING_N);
		const size_t spec = rec + REC_CAREER_PERF_SPEC;
		const size_t inv = rec + REC_CAREER_INVENTORY;
		for (int u = 0; u < PROFILE_NUM_UPGRADE_PATHS; u++) {
			unsigned int w;
			memcpy(&w, &p->careerUpgradePath[i][u], 4);
			wrU32(b, spec + SPEC_UPGRADES + (size_t)u * 4, w);
		}
		memcpy(b + spec + SPEC_INSTALLED, p->careerInstalledParts[i],
			PROFILE_NUM_PERF_PARTS);
		memcpy(b + inv + INV_OWNED_BITS, p->careerOwnedParts[i],
			sizeof(p->careerOwnedParts[i]));
		wrU32(b, inv + INV_SPEND, p->careerPartsSpend[i]);
		for (int k = 0; k < PROFILE_NUM_PERF_PARTS; k++)
			wrU32(b, inv + INV_BRANDS + (size_t)k * 4, p->careerOwnedBrands[i][k]);
		// The visual parts of the inventory, around the performance fields above.
		static const size_t kVis[4][2] = { { 0x000, 0x15C }, { 0x16C, 0x294 },
			{ 0x298, 0x2A0 }, { 0x3B0, 0x3C0 } };
		for (int k = 0; k < 4; k++)
			memcpy(b + inv + kVis[k][0], p->careerVisualInv[i] + kVis[k][0],
				kVis[k][1] - kVis[k][0]);
	}

	// The stage records, all but the stage number, which never changes.
	for (int s = 0; s < PROFILE_NUM_STAGES; s++) {
		const size_t r = OFF_STAGEINFO + (size_t)s * STRIDE_STAGEINFO;
		const ProfileStageInfo* st = &p->stage[s];
		b[r + STAGE_COMPLETED] = p->stageCompleted[s] ? 1 : 0;
		for (int i = 0; i < PROFILE_STAGE_WORLD_RACES; i++)
			wrU32(b, r + STAGE_WORLD_RACES + (size_t)i * 4, st->worldRace[i]);
		for (int i = 0; i < PROFILE_STAGE_SPONSOR_RACES; i++)
			wrU32(b, r + STAGE_SPONSOR_RACES + (size_t)i * 4, st->sponsorRace[i]);
		for (int i = 0; i < PROFILE_STAGE_URL_RACES; i++)
			wrU32(b, r + STAGE_URL_RACES + (size_t)i * 4, st->urlRace[i]);
		for (int i = 0; i < PROFILE_STAGE_SHOWCASES; i++)
			wrU32(b, r + STAGE_SHOWCASES + (size_t)i * 4, st->showcase[i]);
		unsigned int v;
		memcpy(&v, &st->sponsorPoints, 4);
		wrU32(b, r + STAGE_SPONSOR_PTS, v);
		wrU32(b, r + STAGE_SPONSOR_PTS_RACES, (unsigned int)st->sponsorPointRaces);
		wrU32(b, r + STAGE_OUTRUN_WINS, (unsigned int)st->outrunWins);
		for (int i = 0; i < PROFILE_STAGE_SPONSORS; i++)
			wrU32(b, r + STAGE_SPONSORS + (size_t)i * 4, st->sponsor[i]);
	}

	// The SMS queue, each message in the slot it came from. The id and frames only differ
	// from the file's for messages added since the load.
	unsigned int smsQueued = 0, smsUnread = 0;
	for (unsigned int i = 0; i < p->smsCount && i < PROFILE_MAX_SMS; i++) {
		const ProfileSmsSlot* m = &p->sms[i];
		if (m->slot >= SMS_SLOTS)
			continue;
		const size_t s = OFF_SMSQUEUE + (size_t)m->slot * SMS_SLOT_STRIDE;
		wrU32(b, s + SMS_SLOT_ID, m->id);
		wrU32(b, s + SMS_SLOT_BODYFRAME, m->bodyFrameId);
		wrU32(b, s + SMS_SLOT_ARG, m->argId);
		wrU32(b, s + SMS_SLOT_SUBJFRAME, m->subjectFrameId);
		b[s + SMS_SLOT_READ]     = m->read;
		b[s + SMS_SLOT_POPPED]   = m->popped;
		b[s + SMS_SLOT_DELETED]  = m->deleted;
		b[s + SMS_SLOT_SORTABLE] = m->sortable;
		smsQueued++;
		if (m->read == 0 && m->deleted != 1)
			smsUnread++;
	}
	// The file's two totals. The loader recounts them, but they are kept right all the
	// same.
	wrU32(b, OFF_SMSQUEUE + SMS_QUEUE_COUNT, smsQueued);
	wrU32(b, OFF_SMSQUEUE + SMS_QUEUE_UNREAD, smsUnread);

	// The high score records. The career totals after them are left as they are.
	for (int i = 0; i < PROFILE_NUM_HIGHSCORES; i++) {
		const ProfileHighScore* h = &p->highScores[i];
		const size_t r = OFF_HIGHSCORES + (size_t)i * 8;
		b[r]     = (unsigned char)((unsigned short)h->trackId & 0xFF);
		b[r + 1] = (unsigned char)(((unsigned short)h->trackId >> 8) & 0xFF);
		b[r + 2] = h->category;
		b[r + 3] = h->kind;
		wrU32(b, r + 4, (unsigned int)h->value);
	}

	// The options and the autosave setting.
	writeOptions(b, &p->options);
	wrU32(b, OFF_CAREERSETTINGS, p->careerSettings);
	b[OFF_AUTOSAVE]          = p->autosave ? 1 : 0;
	b[OFF_AUTOSAVE_NOPROMPT] = p->autosaveNoPrompt ? 1 : 0;
	// The world map's filters.
	memcpy(b + OFF_CAREERTAIL, p->mapFilter, CAREERTAIL_FILTERS);
	// The speech state, as main.c last packed it.
	memcpy(b + OFF_CAREERSPEECH, p->speechBlock, PROFILE_SPEECH_BLOCK);

	// The payload's checksum, then the header's, which covers it.
	const unsigned int sizeA = rdU32(data, 0x08), sizeB = rdU32(data, 0x0C);
	wrU32(data, 0x14, mcCrc(data + PROFILE_MC02_HDR_SIZE + sizeA, sizeB));
	wrU32(data, 0x18, mcCrc(data, 0x18));

	// The mirror first, then the save: if the power goes during either write, the other
	// file is whole (see profile_load_file()). A torn save goes first instead, since its
	// mirror is then the only good copy.
	snprintf(path, sizeof(path), "%s" PROFILE_MIRROR_EXT, p->sourcePath);
	const char* first  = torn ? p->sourcePath : path;
	const char* second = torn ? path : p->sourcePath;
	const u64 t0 = osGetTime();
	if (!writeInPlace(first, data, len)) {
		pslogf("profile_save_career: could not write %s -- not saving", first);
		free(data);
		return false;
	}
	const u64 t1 = osGetTime();
	bool ok = writeInPlace(second, data, len);
	free(data);
	if (!ok) {
		pslogf("profile_save_career: could not write %s (%s is whole)", second, first);
		return false;
	}
	pslogf("profile_save_career: in place, %s %u ms + %s %u ms (#235)",
		torn ? "save" : "mirror", (unsigned)(t1 - t0),
		torn ? "mirror" : "save", (unsigned)(osGetTime() - t1));
	// The resets are done. Kept, they would wipe later changes to the same slots.
	memset(p->careerCarWrite, 0, sizeof(p->careerCarWrite));
	memset(p->tunedCarWrite, 0, sizeof(p->tunedCarWrite));
	pslogf("profile_save_career: wrote %s -- cash=$%u, %u state records, respawn %.1f,%.1f,%.1f",
		p->sourcePath, p->cash, p->stateRecCount, p->respawnPos[0], p->respawnPos[1],
		p->respawnPos[2]);
	return true;
}

bool profile_save_cover(const char* title, const unsigned char* bgra) {
	if (!title || !title[0] || !bgra) {
		pslog("profile_save_cover: no title or no picture");
		return false;
	}
	// Block A: 0x10D and the payload's size (FUN_004D9C60).
	unsigned char blockA[PROFILE_MC02_BLOCKA];
	wrU32(blockA, 0, 0x10D);
	wrU32(blockA, 4, PROFILE_COVER_SIZE);

	unsigned char hdr[PROFILE_MC02_HDR_SIZE];
	wrU32(hdr, 0x00, PROFILE_MC02_MAGIC);
	wrU32(hdr, 0x04, PROFILE_MC02_DATA_OFF + PROFILE_COVER_SIZE);
	wrU32(hdr, 0x08, PROFILE_MC02_BLOCKA);
	wrU32(hdr, 0x0C, PROFILE_COVER_SIZE);
	wrU32(hdr, 0x10, mcCrc(blockA, sizeof(blockA)));
	wrU32(hdr, 0x14, mcCrc(bgra, PROFILE_COVER_SIZE));
	wrU32(hdr, 0x18, mcCrc(hdr, 0x18));

	char dir[PROFILE_PATH_MAX];
	snprintf(dir, sizeof(dir), "%s/%s", s_saveRoot, title);
	mkdirChain(dir);
	char path[PROFILE_PATH_MAX], tmp[PROFILE_PATH_MAX];
	snprintf(path, sizeof(path), "%s/%s", dir, title);
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);

	// Write a temporary file first, so that a failure leaves the old cover alone.
	FILE* f = fopen(tmp, "wb");
	if (!f) {
		pslogf("profile_save_cover: fopen(%s) failed", tmp);
		return false;
	}
	size_t written = fwrite(hdr, 1, sizeof(hdr), f);
	written += fwrite(blockA, 1, sizeof(blockA), f);
	written += fwrite(bgra, 1, PROFILE_COVER_SIZE, f);
	const bool closed = fclose(f) == 0;
	if (!closed || written != PROFILE_MC02_DATA_OFF + PROFILE_COVER_SIZE) {
		pslogf("profile_save_cover: short write to %s (%u/%u)", tmp, (unsigned)written,
			(unsigned)(PROFILE_MC02_DATA_OFF + PROFILE_COVER_SIZE));
		remove(tmp);
		return false;
	}
	remove(path);
	if (rename(tmp, path) != 0) {
		pslogf("profile_save_cover: rename %s -> %s failed", tmp, path);
		return false;
	}
	pslogf("profile_save_cover: wrote %s (%u bytes, MC02, crc 0x%08X)", path,
		(unsigned)written, rdU32(hdr, 0x14));
	return true;
}

unsigned char* profile_load_cover(const char* title) {
	if (!title || !title[0]) {
		pslog("profile_load_cover: no title");
		return NULL;
	}
	char path[PROFILE_PATH_MAX];
	snprintf(path, sizeof(path), "%s/%s/%s", s_saveRoot, title, title);
	FILE* f = fopen(path, "rb");
	if (!f) {
		pslogf("profile_load_cover: no %s", path);
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	const long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	unsigned char* data = len > 0 ? (unsigned char*)malloc((size_t)len) : NULL;
	const size_t got = data ? fread(data, 1, (size_t)len, f) : 0;
	fclose(f);
	if (!data || got != (size_t)len) {
		pslogf("profile_load_cover: short read on %s (%u/%ld)", path, (unsigned)got, len);
		free(data);
		return NULL;
	}
	const unsigned char* payload = mc02PayloadSized(data, (size_t)len, path,
		PROFILE_COVER_SIZE, "a cover");
	if (!payload) {
		free(data);
		return NULL;
	}
	// Move the payload to the front and hand over the same buffer: there is no memory for
	// a second megabyte.
	memmove(data, payload, PROFILE_COVER_SIZE);
	pslogf("profile_load_cover: read %s (%ld bytes, MC02)", path, len);
	return data;
}

// Both lookups ignore the lap count, as retail's do.
bool profile_best_time(const NfsProfile* p, int trackId, int kind, int* out) {
	bool found = false;
	int best = 0x7FFFFFFF;
	for (int i = 0; i < PROFILE_NUM_HIGHSCORES; i++) {
		const ProfileHighScore* h = &p->highScores[i];
		if (h->trackId == trackId && h->kind == kind && (h->value < best || !found)) {
			found = true;
			best = h->value;
		}
	}
	*out = best;
	return found;
}

int profile_best_score(const NfsProfile* p, int trackId, int kind) {
	int best = 0;
	for (int i = 0; i < PROFILE_NUM_HIGHSCORES; i++) {
		const ProfileHighScore* h = &p->highScores[i];
		if (h->trackId == trackId && h->kind == kind && best < h->value)
			best = h->value;
	}
	return best;
}

int profile_high_score_race_type(unsigned int mask) {
	if (mask & 0x1u) return PROFILE_HS_CIRCUIT;
	if (mask & 0x2u) return PROFILE_HS_DRAG;
	if (mask & 0x4u) return PROFILE_HS_SPRINT;
	if (mask & 0x8u) return PROFILE_HS_DRIFT;
	return PROFILE_HS_NONE;
}

// The record for this exact track, direction and lap count, or NULL (FindHighScore,
// 0x8013127C).
static ProfileHighScore* findHighScore(NfsProfile* p, int trackId, int kind, int category) {
	for (int i = 0; i < PROFILE_NUM_HIGHSCORES; i++) {
		ProfileHighScore* h = &p->highScores[i];
		if (h->trackId == (short)trackId && (signed char)h->kind == (signed char)kind &&
				(signed char)h->category == (signed char)category)
			return h;
	}
	return NULL;
}

// The first unused record, or NULL when the table is full (GetEmptyHighScore, 0x80131434).
static ProfileHighScore* emptyHighScore(NfsProfile* p) {
	for (int i = 0; i < PROFILE_NUM_HIGHSCORES; i++)
		if (p->highScores[i].trackId == 0)
			return &p->highScores[i];
	return NULL;
}

// False for 0 and for the "never set" value.
static bool lapTimeUsable(int ticks) {
	return ticks != 0 && ticks != 0x7FFFFFFF;
}

// Whether this run beats the record: more points in drift, less time in anything else
// (DidPlayerBreakRecord, 0x80131464).
static bool brokeRecord(int raceType, const ProfileHighScore* rec, int bestLapTicks,
		int driftScore) {
	if (raceType == PROFILE_HS_DRIFT)
		return (float)driftScore > (float)rec->value;
	if (!lapTimeUsable(bestLapTicks))
		return false;
	return bestLapTicks < rec->value;
}

int profile_commit_high_score(NfsProfile* p, int raceType, int trackId, int kind,
		int category, int bestLapTicks, int driftScore) {
	ProfileHighScore* rec = findHighScore(p, trackId, kind, category);
	int wrote = 0;
	if (rec) {
		wrote = brokeRecord(raceType, rec, bestLapTicks, driftScore) ? 1 : 0;
	} else {
		rec = emptyHighScore(p);
		if (!rec)
			return 0;
		// Only a usable value starts a record: a lap time that isn't 0 in seconds,
		// or a drift score that isn't negative.
		bool ok = true;
		if (raceType != PROFILE_HS_DRIFT) {
			if (!lapTimeUsable(bestLapTicks) || (float)bestLapTicks * 0.00025f == 0.0f)
				ok = false;
		}
		if (raceType == PROFILE_HS_DRIFT && (float)driftScore < 0.0f)
			ok = false;
		if (!ok)
			return 0;
		rec->trackId = (short)trackId;
		rec->kind = (unsigned char)kind;
		rec->category = (unsigned char)category;
		wrote = 1;
	}
	if (!wrote)
		return 0;
	if (raceType == PROFILE_HS_DRIFT) {
		rec->value = driftScore;
	} else if (lapTimeUsable(bestLapTicks)) {
		rec->value = bestLapTicks;
	}
	pslogf("high score: track %d kind %d category %d -- %s %d", trackId, kind, category,
		raceType == PROFILE_HS_DRIFT ? "score" : "best lap (ticks)", rec->value);
	return 1;
}
