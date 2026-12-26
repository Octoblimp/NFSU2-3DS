// Reads and writes NFSU2 save files in the PC game's own format: an EA `MC02` container
// (header and three checksums) around one 0xD692-byte `UserProfile` payload. A save
// from the PC game loads here, and one written here loads there.
//
// docs/formats/savefile.md Part 2 has the whole derivation: container, checksum, field
// map, and the evidence for each field. Read it before changing this file. (Part 1 is
// the GameCube serializer, whose field widths and payload size differ.)
//
// NfsProfile below holds only the decoded fields. The rest of the payload is kept byte
// for byte when a save is rewritten, and left at zero in a new one.
//
// PORT: the PC game saves under Documents. Here the same tree sits in the game
// directory, <GameDir>/SAVE/NFS Underground 2/<Name>/<Name>, so a PC save folder can be
// copied to the SD card as it is.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "options.h"

// Some versions of libctru's frd.h have a typedef named Profile too. <3ds.h> is included
// first so that one keeps its name; from here on `Profile` means NfsuProfile.
#include <3ds.h>
#define Profile NfsuProfile

// ---- container (docs/formats/savefile.md Part 2, "Container: MC02") -------
#define PROFILE_MC02_MAGIC     0x4D433032u // 'MC02'
#define PROFILE_MC02_HDR_SIZE  0x1C
#define PROFILE_MC02_BLOCKA    0x08
#define PROFILE_MC02_DATA_OFF  (PROFILE_MC02_HDR_SIZE + PROFILE_MC02_BLOCKA) // 0x24

// Size of the UserProfile payload (UserProfile::GetSaveBufferSize, FUN_0052a440). It is
// constant: every array in it has a fixed count, so a new save is as big as a full one.
#define PROFILE_PAYLOAD_SIZE   0xD692
#define PROFILE_FILE_SIZE      (PROFILE_MC02_DATA_OFF + PROFILE_PAYLOAD_SIZE) // 54,966
// Suffix of the save's second copy, "<Name>/<Name>.mirror". It is rewritten before the
// save itself, so that a write cut short always leaves one of the two whole.
#define PROFILE_MIRROR_EXT     ".mirror"

// A saved magazine or DVD cover: a 512x512 picture, bytes B, G, R, A, rows top down
// (the PC's A8R8G8B8 grab, SPEED2.EXE FUN_005C3120).
#define PROFILE_COVER_DIM      512
#define PROFILE_COVER_SIZE     (PROFILE_COVER_DIM * PROFILE_COVER_DIM * 4) // 0x100000

// ---- payload slot counts --------------------------------------------------
#define PROFILE_NUM_STOCK_SLOTS   48
#define PROFILE_NUM_TUNED_SLOTS   20
#define PROFILE_NUM_CAREER_SLOTS   5
#define PROFILE_NUM_ONLINE_SLOTS   6
#define PROFILE_NUM_STATE_RECORDS 384
#define PROFILE_NUM_BANK_FLAGS    256

// How many entries of a car record's part array (PresetCarSlot, indexed by CarSlotId)
// are kept: entry 0, the car's name hash, then one for each of RideInfo's 0xAA part
// slots, covering body parts, paints, vinyls, decals and neon. That is everything
// FillWithRide (Speed.elf 0x80134F38) writes, so a bought car can be saved whole.
#define PROFILE_CAR_SLOTS 0xAB

// Number of ePhysicsPerformanceParts ids: 68 fitted-part bytes and 68 brand slots a car.
// Same as perfdb.h's PERFDB_NUM_PARTS, repeated so this layer doesn't depend on it.
#define PROFILE_NUM_PERF_PARTS 68
// Bytes a career car's OwnedPartInventory takes in the save.
#define PROFILE_INV_BLOCK_SIZE 0x3C0
// The 20 floats a PhysicsUpgradeSpecification opens with: the level of each upgrade path.
#define PROFILE_NUM_UPGRADE_PATHS 20

// One slot past the save's five in every career array: the car the garage is editing when
// CUSTOMIZE was opened from the main menu, or a preset car being shown or driven.
// PORT: retail's garage edits the tuned car itself; this one only works on the career
// arrays, so the car is copied in and back out (profile_tuned_to_work,
// profile_work_to_tuned). The work slot is never saved.
#define PROFILE_WORK_SLOT      PROFILE_NUM_CAREER_SLOTS
#define PROFILE_CAREER_ARRAYS  (PROFILE_NUM_CAREER_SLOTS + 1)

// careerCarWrite bits: resets the next save must make in a car's record.
//   FILLED: a new car was put in the slot (FECarConfig::FillFromStockCar, Speed.elf
//           0x80135388): zero its performance spec, set its tunings to 100.
//   TRADED: the old car was traded in (CareerCarTrade, 0x80133FF4): empty the inventory
//           of parts bought for it as well.
#define PROFILE_CAREER_WRITE_FILLED 0x01
#define PROFILE_CAREER_WRITE_TRADED 0x02

// A car's custom tuning: five blocks (record +0x35C), one per eTuningSetting (0 Circuit,
// 1 Drag, 2 Drift, 3 Street X, 4 URL; custtune.h). Each of a block's 0x29 bytes is one
// slider, 100 being the car's own value (DefaultCustomTuningSpecs, 0x80135004).
#define PROFILE_NUM_TUNING_SETTINGS 5
#define PROFILE_TUNING_SIZE         0x29
#define PROFILE_TUNING_DEFAULT      100

// Name hash of career slot n's record: "CAREER_SLOT_<n>" (DefaultCareerCars, Speed.elf
// 0x801340A4).
unsigned int profile_career_slot_hash(int slot);

// Which car list a record belongs to (FECarRecord::MatchesFilter, 0x80135198).
#define PROFILE_FILTER_STOCK   1
#define PROFILE_FILTER_TUNED   2
#define PROFILE_FILTER_CAREER  4
#define PROFILE_FILTER_ONLINE 16

#define PROFILE_NAME_MAX 31  // 32-byte on-disk field, always NUL-terminated
#define PROFILE_PATH_MAX 256

// One car of the save, stock, tuned, career or online. The first five fields come from
// the FECarRecord base all four share.
typedef struct {
	unsigned int  nameHash;    // +0x04 "STOCK_<CAR>" / "CAREER_SLOT_<n>" / "ONLINE_CAREER_<MODE>"
	float         perf;        // +0x08 performance measure (RidePhysicsInfo), 0 until computed
	unsigned int  inUse;       // +0x0C 1 once the record holds a car or is a career slot
	unsigned int  filter;      // +0x10 PROFILE_FILTER_*
	unsigned int  carType;     // stock only: +0x14, index into the car data table
	unsigned int  carTypeHash; // the others: +0x1C, hash of the car's name
	// The others: +0x14, set to 1 when a car is put in the record (FillWithRide,
	// 0x80134F38). 0 on a career slot that has never held one.
	unsigned int  hasRide;

	// Career slots only, bytes +0x430 and +0x431. Together they give the three states the
	// crib's car select shows (BuildListOfCars, GC 0x800D59AC): locked, open for a
	// sponsor car (neither set), or holding a car (chosen).
	unsigned char locked;
	unsigned char chosen;

	// Paint, copied out of the record's part array (PROFILE_SLOT_*). Each is the hash of
	// a part name; tools/paint_pack.py's PAINT.nfsp gives its colour. 0 means the slot is
	// empty, i.e. the same as the body.
	unsigned int  basePaint;      // PROFILE_SLOT_BASE_PAINT
	unsigned int  paintRoof;
	unsigned int  paintSpoiler;
	unsigned int  paintMirror;
	unsigned int  paintRim;
	unsigned int  paintSpinner;
	// The four vinyl layers, as part name hashes.
	unsigned int  vinylLayer[4];

	// Neon: four colours and a style, part name hashes again, resolved by carneon.c
	// through GLOBAL/NEON.nfsn. "None" is the NO NEON part here, not 0, on any car that
	// has been to the shop. Only `neon` ever shows in the world; carneon.h says why.
	unsigned int  neon;           // PROFILE_SLOT_NEON
	unsigned int  neonEngine;
	unsigned int  neonCabin;
	unsigned int  neonTrunk;
	unsigned int  cabinNeonFrame; // the style, not a colour: how many cabin tubes
} ProfileCarRecord;

// One entry of the career's event progress table, laid out as in the save. The two pad
// bytes are real but not decoded, and are written back as they were read.
typedef struct {
	unsigned int  eventId; // +0x00, the event's name hash
	unsigned char type;    // +0x04
	unsigned char pad;     // +0x05
	unsigned char state;   // +0x06, 1 = completed
	unsigned char pad2;    // +0x07
} ProfileStateRecord;

// Career stage records (RuntimeCareerStageInfo), 8 of them at payload 0x993E, stride
// 0x101, indexed by stage number. The PC record is the GameCube's 0x104 bytes less
// three: its completed flag at +0xFC is a single byte.
#define PROFILE_NUM_STAGES 8
#define PROFILE_STAGE_WORLD_RACES 35
#define PROFILE_STAGE_SPONSOR_RACES 4
#define PROFILE_STAGE_URL_RACES 10
#define PROFILE_STAGE_SPONSORS 5
#define PROFILE_STAGE_SHOWCASES 6

typedef struct {
	// +0x00 / +0x8C / +0x9C: ids of the events won this stage, by class: world races,
	// sponsor races, URL events. A win goes in the first slot that is empty or already
	// has it (NotifyWonEvent, 0x801247C4); the counts are the non-zero slots.
	unsigned int worldRace[PROFILE_STAGE_WORLD_RACES];
	unsigned int sponsorRace[PROFILE_STAGE_SPONSOR_RACES];
	unsigned int urlRace[PROFILE_STAGE_URL_RACES];
	// +0xC4: handles of the showcases done during this stage, filled the same way
	// (NotifyShowcaseCompleted, SpeedPS.elf 0x80124730).
	unsigned int showcase[PROFILE_STAGE_SHOWCASES];
	// +0xE0 / +0xE4: sponsor points won this stage and the number of races they came from,
	// kept for the average per race (NotifyCommitSponsorPoints, 0x80124B08).
	float        sponsorPoints;
	int          sponsorPointRaces;
	// +0xE8: name hashes of the stage's sponsors, 0 for none. Only [0], the one the
	// player chose, is ever written (NotifyChooseSponsor, 0x80124B00).
	unsigned int sponsor[PROFILE_STAGE_SPONSORS];
	// +0xDC: outrun races won this stage. Some unique challenges unlock at a given count
	// (MaybeAddWorldChallenge, 0x80125104).
	int          outrunWins;
} ProfileStageInfo;

// The high score table's records (HighScoresDatabase, payload 0xC731), 8 bytes each:
// the best lap or drift score for one track, direction and lap count.
#define PROFILE_NUM_HIGHSCORES 320
typedef struct {
	short         trackId;  // +0x00
	unsigned char category; // +0x02, the race's lap count
	unsigned char kind;     // +0x03, 1 = reversed (0x4FFDC0)
	int           value;    // +0x04, 1/4000 s ticks, or drift points
} ProfileHighScore;

// SMS messages: SMSMessageQueue, 256 records of 0x14 bytes at payload 0xAE76
// (SMSMessageQueue::SaveToBuffer, Speed.elf 0x8012CAD8).
//
//   +0x00 u32  hash of the message's name, looked up with eventdb_sms_find(); 0 = empty
//   +0x04 u8   read
//   +0x05 u8   popped: its automatic pop-up has been shown
//   +0x06 u8   deleted
//   +0x07 u8   sortable: until set the message shows only in the Inbox, afterwards only
//              in its own category (CanDisplayMessageInCurrentList, 0x800DD1DC)
//   +0x08 u32  body frame: a language hash of a format string that takes `arg`, used
//              in place of the <NAME>_BODY label
//   +0x0C u32  the argument for both frames, a language hash too
//   +0x10 u32  subject frame, the same for <NAME>_SUBJECT
//
// The last three are 0 on ordinary messages. Only the SMS_MAG_* and SMS_UNIQUE_*
// families set them (MakeMagazineMessage, 0x8012B9F4), having no labels of their own.
#define PROFILE_MAX_SMS 256

// Size of CareerSpeech's saved block (the GameCube's is 0x1D8: ints for its flags).
#define PROFILE_SPEECH_BLOCK 0x190

typedef struct {
	unsigned short slot;  // which of the 256 slots in the file this came from, so it
	                      // can be written back to the same place
	unsigned int id;      // +0x00
	unsigned char read;   // +0x04
	unsigned char popped; // +0x05
	unsigned char deleted;// +0x06
	unsigned char sortable;// +0x07
	unsigned int bodyFrameId;    // +0x08
	unsigned int argId;          // +0x0C
	unsigned int subjectFrameId; // +0x10
} ProfileSmsSlot;

// A save file's decoded contents.
typedef struct {
	char name[32];

	unsigned int cash;            // CareerWallet balance (PlayerCareerState +0x7134)
	// +0x872c: races entered, one more at every event start (NotifyEnterEvent,
	// SPEED2.EXE 0x541160). Shown on the status screen, also as the win ratio.
	unsigned int racesEntered;
	// Body 0x009 and 0x00A: the two flags that open and close stage 0's races
	// (BuildListOfEvents, Speed.elf 0x80125A30). csCanSeeEvents opens them, 15 s into
	// DDAY_EVENT_A (NotifyCSCanSeeEvents, 0x8012AE4C); stage0Timeout closes them after
	// the third race (NotifyCSStage0Timeout, 0x8012AE1C).
	bool stage0Timeout;
	bool csCanSeeEvents;
	unsigned int careerStage;     // +0x7af8, 0..7
	unsigned int numStateRecords; // +0x7afc
	unsigned int numCompleted;    // non-empty records counted in the whole table
	unsigned int stateRecCount;   // live entries in stateRec[]
	unsigned int numBankPickups;  // how many of bankFlags are set
	// Which bank pickups have been claimed, by CareerBankTrigger flag index (body 0xC30;
	// ClaimBankReward).
	unsigned char bankFlags[PROFILE_NUM_BANK_FLAGS];
	unsigned int careerSettings;  // payload 0xC723
	// The Autosave option, two bytes: `autosave` saves when the career moves on (payload
	// 0xC72C), `autosaveNoPrompt` does it without asking (0xC72B). Off, Prompt and Auto
	// are 0/0, 1/0 and 1/1.
	bool autosave;
	bool autosaveNoPrompt;
	// The world map's legend filters (payload 0xC27F), one per trigger zone type,
	// 1 = shown. All are on by default.
	unsigned char mapFilter[16];
	// The career's speech state (payload 0xC28F), a raw block that main.c unpacks into
	// its CareerSpeech struct on load and packs again before each save.
	unsigned char speechBlock[PROFILE_SPEECH_BLOCK];
	// The settings (payload 0xC4FB) and the EA Trax table before them; see options.h.
	ProfileOptions options;

	// +0x873c: the career has started, i.e. its first movie has played (DoWhatNext,
	// 0x80183E80). Decides between Resume Career and Start New Career
	// (UIStartCareer::Setup, 0x800D1F7C).
	bool         careerStarted;

	unsigned int currentCarHash;  // +0x8740, a CAREER_SLOT_<n> record hash
	int          currentCarSlot;  // that record's index in careerCar[], or -1
	// +0x873d: the career has a car of its own. Until then the main menu shows
	// DDAY_PLAYER_CAR (UIMain, Speed.elf 0x800d1a14), and on stage 0 it also picks the
	// free roam scenery group (InitTopologyAndSceneryGroups, 0x80196cb8).
	bool         hasCareerCar;
	// +0x8868, payload 0xA14A: the pause menu offers Jump to Garage. Set the first time
	// the player drives into the crib with a shop event under way and never cleared
	// (NotifyEnterShopFromFreeRoam, Speed.elf 0x80126DB0; NeedToSeeJumpToGarage,
	// 0x801000E8).
	bool         jumpToGarage;

	float          respawnPos[3]; // +0x8750, where career free roam starts
	unsigned short respawnHeading;// +0x8760, 0..0xFFFF = a full turn
	// +0x8744, payload 0xAD5F: the respawn point is usable. Set whenever retail stores
	// one (entering a shop, leaving free roam or a race...). While it is clear
	// StartCareerFreeRoam (0x8011CBAC) puts the car on track 4000's grid instead.
	bool           respawnValid;
	// The career clock: seconds driven in career free roam, -1 on a new career
	// (PlayerCareerState::UpdateTick, SPEED2.EXE 0x551320). Some SMS messages wait on it.
	float          careerTime;    // +0x8764

	// The SMS queue. Both counts are taken from the messages on load, as retail does, not
	// from the totals in the file. Unread means not read and not deleted
	// (GetNumMessagesUnread, Speed.elf 0x8012c36c).
	unsigned int smsCount;        // non-empty slots
	unsigned int smsUnread;
	// The messages in order, without the file's empty slots.
	ProfileSmsSlot sms[PROFILE_MAX_SMS];

	unsigned int numStockCars;    // FEPlayerCarDB +0x480
	unsigned int numCareerCars;   // FEPlayerCarDB +0x812c
	unsigned int numOnlineCars;   // FEPlayerCarDB +0x9a80

	ProfileCarRecord stockCar[PROFILE_NUM_STOCK_SLOTS];
	ProfileCarRecord tunedCar[PROFILE_NUM_TUNED_SLOTS];
	ProfileCarRecord careerCar[PROFILE_CAREER_ARRAYS];
	ProfileCarRecord onlineCar[PROFILE_NUM_ONLINE_SLOTS];

	// Each career car's whole part array, by CarSlotId: what carkit.c builds the car
	// from.
	unsigned int careerParts[PROFILE_CAREER_ARRAYS][PROFILE_CAR_SLOTS];

	// The same for the tuned cars, with their upgrade levels and fitted parts: what the
	// garage edits. They sit at the same offsets as in a career record. A tuned car has
	// no inventory of owned parts.
	unsigned int  tunedParts[PROFILE_NUM_TUNED_SLOTS][PROFILE_CAR_SLOTS];
	unsigned char tunedInstalledParts[PROFILE_NUM_TUNED_SLOTS][PROFILE_NUM_PERF_PARTS];
	float         tunedUpgradePath[PROFILE_NUM_TUNED_SLOTS][PROFILE_NUM_UPGRADE_PATHS];
	// Each tuned car's five tuning blocks.
	unsigned char tunedTuning[PROFILE_NUM_TUNED_SLOTS][PROFILE_NUM_TUNING_SETTINGS]
		[PROFILE_TUNING_SIZE];
	// PROFILE_CAREER_WRITE_FILLED on a tuned slot that was just filled or emptied, so
	// that the next save resets its record.
	unsigned char tunedCarWrite[PROFILE_NUM_TUNED_SLOTS];

	// The performance half of a career car: the parts it owns, those fitted, the brands
	// bought from and the money spent. With perfdb.h this decides what the performance
	// shop sells and at what price.
	//
	// OwnedPartInventory::SaveToBuffer (Speed.elf 0x80135AE8) doesn't write its fields in
	// the object's order; these are its offsets in the file:
	//
	//   ownedParts     block +0x15C, 16 bytes, bit (id & 7) of byte (id >> 3)
	//                  (OwnsPerfPart, 0x801359A8)
	//   ownedBrands    block +0x2A0, 68 brand name hashes, the first 0 ends the list
	//                  (OwnsBrand, 0x801359E8)
	//   partsSpend     block +0x294, money spent on this car's parts, performance and
	//                  visual (shown by CareerStatisticScreen)
	//   installedParts PhysicsUpgradeSpecification +0x50, a byte per part id
	//                  (IsPerfPartInstalled, 0x801C4270)
	//   upgradePath    the same spec's first 20 floats, which the physics reads
	unsigned char careerOwnedParts[PROFILE_CAREER_ARRAYS][16];
	unsigned char careerInstalledParts[PROFILE_CAREER_ARRAYS][PROFILE_NUM_PERF_PARTS];
	unsigned int  careerOwnedBrands[PROFILE_CAREER_ARRAYS][PROFILE_NUM_PERF_PARTS];
	unsigned int  careerPartsSpend[PROFILE_CAREER_ARRAYS];
	float         careerUpgradePath[PROFILE_CAREER_ARRAYS][PROFILE_NUM_UPGRADE_PATHS];
	// The inventory's visual half, as the block's own bytes: the per-entity words (+0x000
	// to +0x15C), the rims, roof, spoiler and mirror (+0x16C to +0x294), the hood (+0x298)
	// and slot 0xA2 (+0x3B0). The performance fields that share the block are ignored
	// here; the arrays above are what gets saved.
	unsigned char careerVisualInv[PROFILE_CAREER_ARRAYS][PROFILE_INV_BLOCK_SIZE];

	// Each career car's five tuning blocks. The race's eTuningSetting picks the one
	// ridephys_build_tuned() applies (PresetCarSlot::FillRideWith, 0x80134D4C).
	unsigned char careerTuning[PROFILE_CAREER_ARRAYS][PROFILE_NUM_TUNING_SETTINGS]
		[PROFILE_TUNING_SIZE];

	// PROFILE_CAREER_WRITE_* bits per slot: resets the next save has to make in the
	// record. Set when a car is bought or traded, cleared once saved.
	unsigned char careerCarWrite[PROFILE_CAREER_ARRAYS];

	// The event progress table. An event missing from it has not been done, and only
	// state 1 counts as completed (GetStateRecord, Speed.elf 0x801238C0;
	// HasCompletedEvent, 0x801271DC). Ids are the event name hashes of eventdb.h.
	// Entries from `stateRecCount` on are stale file bytes: don't read them.
	ProfileStateRecord stateRec[PROFILE_NUM_STATE_RECORDS];

	// Whether each stage is completed (record +0xFC). The world map lists those stages.
	bool stageCompleted[PROFILE_NUM_STAGES];
	// The rest of each stage's record.
	ProfileStageInfo stage[PROFILE_NUM_STAGES];

	// The high score records; see profile_best_time() and profile_best_score().
	ProfileHighScore highScores[PROFILE_NUM_HIGHSCORES];

	// False for the built-in default profile (profile_default_player1()), true for one
	// read from a file.
	bool isLoaded;
	char sourcePath[PROFILE_PATH_MAX]; // the save file it was read from
} NfsProfile;

// One entry of profile_list(): the profile's name, and its path for profile_load_file().
typedef struct {
	char name[32];
	char path[PROFILE_PATH_MAX];
	bool legacy; // a *.sav file from an early build of this port, name only
} ProfileEntry;

// The game's name hash, bStringHash: h = 0xFFFFFFFF, then h = h * 33 + c per character.
unsigned int profile_ea_hash(const char* s);

// Sets the folder the saves live in, `sdmc:<GameDir>/SAVE/NFS Underground 2`. Call once
// the config is loaded; the default is `sdmc:/nfsu2data/SAVE/NFS Underground 2`.
void profile_set_save_root(const char* sdmcSaveRoot);
const char* profile_save_root(void);

// Reads one save file into `out`. False, with the reason logged, when the container's
// magic, sizes or checksums are wrong, as retail would refuse it (FUN_006fd2f6). A save
// that fails is replaced by its .mirror copy if that one is whole.
bool profile_load_file(const char* path, NfsProfile* out);

// Lists the saves: every <root>/<Name>/<Name>, then the *.sav files early builds of this
// port left in sdmc:/nfsu2data/profiles (a name, no career). Returns how many.
int profile_list(ProfileEntry* out, int maxEntries);

// Deletes a listed profile: its folder and the covers it collected (MemoryCard::Delete).
// True when the folder went.
bool profile_delete(const ProfileEntry* e);

// Fills `out` with the profile used when none is loaded: "Player 1", a new career.
void profile_default_player1(NfsProfile* out);

// Creates a new save, `<root>/<name>/<name>`, with the default options and a fresh career:
// no car, one of the five career slots open, and `startCash` in the wallet (the cheat
// codes' bonus, 0x576090). Fields that are not decoded stay zero.
bool profile_save_create(const char* name, unsigned startCash);

// Writes the career, cars, options, SMS queue and high scores back into the save `p` was
// loaded from and redoes the checksums. Everything else in the file is kept as it is.
//
// The first call keeps a `<save>.bak` of the original. Each one rewrites the .mirror
// copy, then the save, both in place. False, with the reason logged, when the save on
// the card is no longer valid or can't be written. Clears careerCarWrite and
// tunedCarWrite once written.
bool profile_save_career(NfsProfile* p);

// Tuned cars, the main menu's My Cars.
// The first free tuned slot, or -1 when all are taken (FindEmptyTunedCarSlot).
int  profile_tuned_free_slot(const NfsProfile* p);
// Puts a stock car in tuned slot `slot`: `parts` is its part array, `perf` its measure.
// False for a bad slot (AddNewTunedCar, 0x80134314).
bool profile_tuned_add(NfsProfile* p, int slot, const unsigned int parts[PROFILE_CAR_SLOTS],
	float perf);
// Empties a tuned slot.
void profile_tuned_delete(NfsProfile* p, int slot);
// Copies a tuned car into PROFILE_WORK_SLOT for the garage to edit.
void profile_tuned_to_work(NfsProfile* p, int slot);
// Puts a preset car (presetcar.h) into PROFILE_WORK_SLOT with no performance parts.
void profile_preset_to_work(NfsProfile* p, const unsigned int parts[PROFILE_CAR_SLOTS]);
// Copies the edited car from PROFILE_WORK_SLOT back to its tuned slot.
void profile_work_to_tuned(NfsProfile* p, int slot);

// Saves a magazine or DVD cover beside the profiles, as `<root>/<title>/<title>`, `title`
// being "<profile> Magazine N" or "<profile> DVD N" (SPEED2.EXE FUN_004D9C60). `bgra` is
// PROFILE_COVER_SIZE bytes. Replaces a cover already there. False, with the reason
// logged, when it can't be written.
bool profile_save_cover(const char* title, const unsigned char* bgra);

// Reads one back (FUN_00565B50): the picture in a buffer the caller frees, or NULL with
// the reason logged.
unsigned char* profile_load_cover(const char* title);

// Puts a car in career slot `slot`, the end of both buying and trading at the car lot:
// `parts` is its part array, `perf` its measure, `traded` empties the old car's inventory
// too. It doesn't make the slot the current car; the caller does if it should be
// (ChooseCarForSlot, Speed.elf 0x801348D8).
void profile_career_choose(NfsProfile* p, int slot, const unsigned int parts[PROFILE_CAR_SLOTS],
	float perf, bool traded);

// The best (lowest) time stored for a track and direction. False when there is none; use
// the track's par time then, trackdb_best_time_ticks() (SPEED2.EXE 0x502AA0).
bool profile_best_time(const NfsProfile* p, int trackId, int kind, int* out);

// The best drift score stored for a track and direction. 0 means none; use the par score
// then, trackdb_best_score() (SPEED2.EXE 0x502C50).
int profile_best_score(const NfsProfile* p, int trackId, int kind);

// The race type a track's high scores are filed under, from its race type mask (TrackInfo
// +0x94). The first bit set wins: bit 0 circuit, 1 drag, 2 sprint, 3 drift. NONE when no
// bit is set, as in free roam (CalcRaceTypeForHighScores, Speed.elf 0x801322FC).
enum {
	PROFILE_HS_SPRINT = 0,
	PROFILE_HS_DRAG = 1,
	PROFILE_HS_DRIFT = 2,
	PROFILE_HS_CIRCUIT = 3,
	PROFILE_HS_NONE = -1,
};
int profile_high_score_race_type(unsigned int raceTypeMask);

// Stores a finished race's best lap, or drift score, if it beats the record for that
// track, direction (`kind`, 1 = reversed) and lap count (`category`), or if there is none
// yet. Returns 1 when a record was written, which the post-race screens flag, and 0 when
// not or when the table is full (MaybeAddTrackHighScore, Speed.elf 0x801314FC).
//
// `bestLapTicks` is in 1/4000 s and ignored for drift; `driftScore` is only for drift.
//
// PORT: the career totals after the records (HighScoresDatabase +0xA00 to +0xA50: races
// entered and won per type, winnings) are not updated.
int profile_commit_high_score(NfsProfile* p, int raceType, int trackId, int kind,
	int category, int bestLapTicks, int driftScore);
