#pragma once
// The career's data tables: events, shops, stages, sponsors, SMS messages, car
// unlocks, showcases, world challenges and bank pickups, plus the lookups and the
// engage dialog text built from them.
//
// All of them are sub-chunks of a 0x80034A10 container in GLOBAL/GLOBALB.BUN. Counts
// are derived (chunk size / record stride), not stored. The file has two such
// containers, a full one and a stripped one; retail's loader (SPEED2.EXE:0x512C00)
// decodes only the first, so eventdb_load() does too.
//
// A `+0xNN` in a field comment is its offset in the shipped record.
#include <3ds.h>
#include <stddef.h>

// Table capacities. The shipped tables are smaller (224 events, 24 shops); records
// past a limit are dropped.
#define EVENTDB_MAX_SHOPS 64

#define EVENTDB_MAX_EVENTS 256

// An event record's track list is four entries at +0x18..+0x27 (retail
// EndianSwap__15CareerEventData, Speed.elf 0x8012185C, walks exactly four). The
// shipped table uses at most three.
#define EVENTDB_MAX_EVENT_TRACKS 4

// One track an event can be run on, event record +0x18 + i*4.
typedef struct {
	s16 trackId;
	u8 flags;   // bit 0x2: the track is available from the start
	u8 extra;
} EventTrackEntry;

// Opponents an event can have: the array at +0x40 has room for five before the next
// field, and no shipped record has more.
#define EVENTDB_MAX_OPPONENTS 5

// bStringHash("RANDOM"): an opponent's car is picked at random instead of loaded from
// a preset. Nearly every shipped opponent has it.
#define EVENTDB_OPPONENT_CAR_RANDOM 0x7710F0E0u

// One opponent of an event (CareerEventOpponentData), the 0x0C-byte record at event
// +0x40 + i*0x0C. Layout as retail AddCareerEventAIOpponents reads it (Speed.elf
// 0x8011A22C):
//
//   +0x00 u16   name, a career string blob offset
//   +0x02 s8    how its performance is matched, an EventOppMatch
//   +0x03 s8    the performance measure for EVENTOPP_MATCH_FIXED; always 0
//   +0x04 u32   the car: bStringHash of a preset name, or RANDOM above
//   +0x08 s8[3] the driver's skill, one per difficulty
//   +0x0B s8    DriverInfo's last argument; always 1
typedef struct {
	char name[20];
	s8   match;      // +0x02, an EventOppMatch
	s8   matchValue; // +0x03
	u32  carHash;    // +0x04
	s8   skill[3];   // +0x08, by difficulty
	s8   flag;       // +0x0B
} EventOpponent;

// How strong an opponent's car is made. The shipped table uses only PLAYER and STAGE.
typedef enum {
	// RidePhysicsInfo::MatchPerformance against the player's own ride: the
	// opponent is built to the player's exact performance measure.
	EVENTOPP_MATCH_PLAYER = 1,
	// No matching at all -- whatever the preset or the random pick came with.
	EVENTOPP_MATCH_NONE = 2,
	// RuntimeCareerStageInfo::GetAIPerformanceMatchingParameter for the
	// career's current stage, plus the engine's own bias.
	EVENTOPP_MATCH_STAGE = 3,
	// The measure is the record's own +0x03 byte. Unused by the shipped table.
	EVENTOPP_MATCH_FIXED = 0,
} EventOppMatch;

// The event's race type, the signed byte at +0x0F. DDAY is only used by DDAY_EVENT_A
// and DDAY_EVENT_B, the career's opening events.
typedef enum {
	EVENT_TYPE_CIRCUIT = 0,
	EVENT_TYPE_SPRINT  = 1,
	EVENT_TYPE_STREET  = 2, // Street X -- retail's own string is _STREET_
	EVENT_TYPE_DDAY    = 3,
	EVENT_TYPE_DRAG    = 4,
	EVENT_TYPE_DRIFT   = 5,
	EVENT_TYPE_COUNT
} EventType;

// The event's class, the byte at +0x34: which dialog family, icon and purse it uses.
typedef enum {
	EVENT_CLASS_DDAY    = 0, // the two opening events
	EVENT_CLASS_SPON    = 1, // sponsored race, the sponsor pays the purse
	EVENT_CLASS_URL     = 2, // Underground Racing League
	EVENT_CLASS_REGULAR = 3  // ordinary world race
} EventClass;

// One career event, reduced to the fields this port reads from its 0x88-byte record
// (layout from retail EndianSwap__15CareerEventData).
typedef struct {
	// +0x00, a u16 offset into the career string blob (sub-chunk 0x34A1D), not an
	// inline string.
	char name[32];

	// +0x08, the bStringHash of `name`. The save's progress table is keyed by it.
	u32 eventId;

	// +0x10, read two ways. On a URL event it holds the race counts urlRule asks
	// for, see below. On S5_CIRCUIT_36 it is an event id, S5_URL_9: once that is won
	// and S5_CIRCUIT_36 is not, stage 5 offers S5_CIRCUIT_36 alone (retail
	// BuildListOfEvents, Speed.elf 0x80125A30). Unread on the other records.
	u32 field10;

	// +0x0C, the rule for offering a URL event (retail CanDoURL, 0x80124DAC):
	//   3  (s32)field10 >> 16 <= the stage's world races won
	//      (S4_URL_1's 0x00010004 asks for 1)
	//   4  the stage's required showcases done, and field10's bytes
	//      (>> 8 & 0xFF) <= world races, (>> 24) <= URL races and
	//      (>> 16 & 0xFF) <= sponsor races won (S5_URL_9's 0x08032305:
	//      35 world, 8 URL, 3 sponsor)
	//   anything else: never. 0..2 on the non-URL records, unread there.
	s8 urlRule;

	// +0x28, the free-roam trigger zone that offers this event (a TrackPathZone
	// handle). Only the DDAY pair have none. Many start points serve several events,
	// so a handle alone does not identify one: which is open is decided by the
	// career's event pile (main.c's careerFirstUnlockedEvent).
	u32 triggerHandle;

	u32 purse;     // +0x30, what CommitWinEvent deposits (Speed.elf 0x80127100)
	s8  type;      // +0x0F, an EventType
	s8  cls;       // +0x34, an EventClass
	s8  traffic;   // +0x36, the traffic level 0..3 StartCareerEvent (0x8011D02C)
	               // writes to TheRaceParameters +0x08 (AddTrafficCars reads it)
	s8  stage;     // +0x37, the career stage; indexes RuntimeCareerStageInfo
	               // in CommitWinEvent, and agrees with the S<n>_ prefix on all
	               // 214 shipped records that carry one
	u8  isSUV;     // +0x0D; gates on DoesPlayerOwnSUV. Set on the S*_SUV_* names
	u8  isHidden;  // +0x7F; 33 records, 32 of them named *_H_*. IsEventVisible-
	               // OnRadar returns false for these, and NotifyEventDiscovered
	               // gives them a permanent minimap marker once driven into
	EventTrackEntry tracks[EVENTDB_MAX_EVENT_TRACKS];
	s8 trackCount; // +0x7E, a signed byte in the engine's own loops

	// +0x7C, how many cars race against the player, 0..5.
	u8 opponentCount;

	// +0x40, the other drivers on the grid. Only the first `opponentCount` are filled.
	EventOpponent opponents[EVENTDB_MAX_OPPONENTS];

	// Opponent 0's name (the same string as opponents[0].name). The engage dialog
	// is signed with it when the record has no sender of its own.
	char fromName[24];

	// +0x84, the language hash of the dialog's sender, preferred over fromName when
	// nonzero. Only S2_URL_1 has one ("Rachel").
	u32 senderStringId;

	// +0x3C, the shop a shop event sends the player to: a ShopRec's `handle`. The
	// GPS is pointed at it, e.g. the car lot for DDAY_EVENT_A (retail
	// MaybeTargetGPSForShopEvent, Speed.elf 0x80126BB4).
	u32 shopHandle;

	// +0x2C, the preset car the player drives in this event: bStringHash of a
	// PresetRide name, or 0 to keep the current ride. Only DDAY_EVENT_A names one,
	// 0xF7E19102 = DDAY_PLAYER_CAR (retail BuildRideForPlayer, Speed.elf 0x8012731C).
	u32 presetCar;

	// +0x02 / +0x04, career string blob offsets: the movies played before and after
	// the race. Empty on most events; STAGE_1_DRAG_1's pre is "DRAGTUT", S2_URL_3's
	// post "SUBURBAN".
	char preMovie[16];
	char postMovie[16];
} EventRec;

// One shop (sub-chunk 0x34A12, 0xA0-byte ShopDataDesc), reduced to the fields the
// free-roam HUD, the unlock rules and a walk-in read.
typedef struct {
	char name[32]; // +0x00, e.g. "UC_BODYSHOP" -- kept because it is the one
	               // field that makes a wrong mapping obvious in the log
	u32 handle;        // +0x38, what an event's +0x3C names to send the
	                   // player here (FindShopDataDescByHandle)
	u32 triggerHandle; // +0x3C, the TrackPathZone handle that opens this shop
	// +0x40, the room the shop's frontend stands in: a file under
	// FRONTEND\PLATFORMS, e.g. "PERFSHOP01.BIN".
	char platform[16];
	s8 kind;           // +0x50: 0 crib, 1 graphics, 2 body, 3 performance, 4 car lot,
	                   // 5 car specialty (interiors)

	// When the shop is open, as retail IsShopEnterable (Speed.elf 0x801243B8) and
	// IsShopUnlocked (0x80122044) read it. Performance parts can be gated on it too
	// (perfdb.h, PERFDB_UNLOCK_SHOP).
	//   needsEvent  +0x51: when set, the shop opens only once the career state
	//               record keyed on this shop's own `handle` is completed.
	//   unlockArg   +0x74: the event id or race count IsShopUnlocked's kind
	//               takes.
	//   unlockKind  +0x9C: 0 always, 1 HasCompletedEvent(unlockArg), 2 URL
	//               races, 3 world races, 4 sponsor races -- each of the last
	//               three `>= unlockArg` in stage `stage`. Anything else is
	//               locked.
	//   stage       +0x9D: the career stage the shop opens in, and the stage
	//               IsShopUnlocked counts races in.
	s8 needsEvent;
	u32 unlockArg;
	s8 unlockKind;
	s8 stage;

	// +0x20, the movie played on the first walk-in (retail MaybeEnterShop, Speed.elf
	// 0x800E7B20). "SCENE05" on CC_CAR_LOT_1, "SCENE06" on CRIB_1, empty elsewhere.
	char movie[24];
} ShopRec;

// The career's per-stage data, sub-chunk 0x34A18, 0x50 bytes a record. Six ship, one
// per stage 0..5; look them up with eventdb_stage().
#define EVENTDB_MAX_STAGES 8

// The sponsors a stage offers. Kept as name hashes; eventdb_sponsor_by_hash() finds
// the record.
#define EVENTDB_STAGE_SPONSORS 5

typedef struct {
	s8  stage;            // +0x00, the stage this record is for
	s8  sponsorCount;     // +0x01, how many of sponsorHash[] are live. 0 on
	                      // stages 0 and 1, 5 on the rest
	u16 encounterPurse;   // +0x02, what an outrun pays (GetRandomEncounterPurse,
	                      // 0x801275f4)
	u16 starRatingPurse;  // +0x04, what a star rating pays (GetStarRatingPurse,
	                      // 0x80127628). 0 on stages 0 and 1
	u32 sponsorHash[EVENTDB_STAGE_SPONSORS]; // +0x08, bStringHash of each name
	// +0x1C: the world races of the stage to win before sponsor i is offered (retail
	// NeedToAskForSponsor, 0x80124940). 1 for every shipped sponsor.
	s16 reqWorldRaces[EVENTDB_STAGE_SPONSORS];
	// +0x28: the event whose win clears the stage (along with its showcases), or 0
	// for "every event of the stage" (retail CheckIfClearedStage, 0x80124CE8). Stage
	// 0's is DDAY_EVENT_B; only stage 1 has 0.
	u32 clearEvent;
	// +0x42 / +0x44 / +0x48: the 0..10 performance measure an EVENTOPP_MATCH_STAGE
	// opponent is upgraded to, rising from aiPerfLo to aiPerfHi as aiRaces of the
	// stage's world, sponsor and URL races get won; see eventdb_stage_ai_perf().
	s16 aiRaces;
	float aiPerfLo;
	float aiPerfHi;
	// +0x30..+0x37: how many events of each kind the stage offers at once: circuit
	// [0], drag [1], Street X [2], drift [3], sprint [4] and SUV [7]; [5] and [6]
	// are unread (retail GetMaxNumberOfEventsByType, 0x80125614).
	s8 maxByKind[8];
	// +0x41, the most hidden events (*_H_*) offered at once; -1 for no cap.
	s8 hiddenCap;
	// +0x40, the outruns that can be won in the stage before no more are offered; -1
	// for no cap (retail CheckForRightConditions, SpeedPS.elf 0x80127890).
	s8 outrunCap;
} StageRec;

// The performance measure for stage record `s` with `racesWon` of its world, sponsor
// and URL races won (retail GetAIPerformanceMatchingParameter, 0x80124598).
float eventdb_stage_ai_perf(const StageRec* s, int racesWon);

// One car locked behind an event, sub-chunk 0x34A1F, 12 bytes a record. Every car
// starts unlocked; the car here is locked until the event for the build region
// (eventId[0] on region 0, else [1]) is won. An id that names no event leaves it
// unlocked, as MIATA's 0 does (retail BuildUnlockedCareerCarList, Speed.elf 0x801273D8).
#define EVENTDB_MAX_CAR_UNLOCKS 32

typedef struct {
	u32 carHash;     // the car type name's hash (CarTypeInfo+0xD0)
	u32 eventId[2];
} CarUnlockRec;

// One bank pickup (a cash bonus found in free roam), sub-chunk 0x34A1E, 12 bytes a
// record. It can be claimed once: type 1 needs the career stage above `param`, type 2
// the event `param` won, any other type nothing (retail CanClaimBankReward,
// Speed.elf 0x80126164).
#define EVENTDB_MAX_BANK_TRIGGERS 128

typedef struct {
	u16 amount;     // cash
	u8  type;
	u8  flag;       // index of its "claimed" flag in the save
	u32 param;
	u32 zoneHash;   // the BANK_TRIGGER zone's +0x30
} BankTriggerRec;

// One showcase (a magazine or DVD cover shoot), sub-chunk 0x34A16, 0x40 bytes a
// record. 30 ship; the ten required ones are the STAGE_<n>_DVD_<k> covers, one on
// stage 2 rising to four on stage 5. Stages 0 and 1 have none.
#define EVENTDB_MAX_SHOWCASES 40

typedef struct {
	char  name[32];     // +0x00, inline (STAGE_2_SHOW_1_PICTURE, STAGE_3_DVD_2)
	u32   handle;       // +0x20, bStringHash(name): the state record's id and
	                    // FindShowcaseDataByHandle's key (0x801224D4)
	s8    type;         // +0x24, 1 in-game magazine, 2 in-game DVD, 3 frontend
	                    // magazine, 4 frontend DVD (DoesThisRequireFE: 3 and 4)
	s8    stage;        // +0x25
	u16   field26;      // +0x26, 500 on all 30
	u32   magHash;      // +0x28, the magazine / cover the shoot is for:
	                    // AddWorldChallengeMessage's "_TITLE" continuation hash
	u32   triggerHandle;// +0x2C, the zone FindShowcaseDataByTriggerZone
	                    // (0x80122514) matches
	float snapshotTime; // +0x30, InitSnapshotTimeLimit's argument; 0 on all 30
	s8    cond;         // +0x34, what unlocks it: 0 any shop, 1 the shop at
	                    // +0x38, 2 the event at +0x38, 3 pictures, 4 a DVD star
	u8    required;     // +0x35, the stage needs it done before it can clear
	                    // (CheckThatRequiredShowcasesHaveBeenCompleted)
	u16   field36;      // +0x36, 0 on all 30
	u32   condArg;      // +0x38
	float starRating;   // +0x3C, RecalcDVDUnlocks' star threshold
} ShowcaseRec;

// One world challenge (reach a shop or a photo shoot within a time limit), sub-chunk
// 0x34A1B, 0x18 bytes a record. 28 ship, on stages 2 to 5: twenty magazine shoots and
// eight runs to a shop for unique parts. Retail readers: MaybeAddWorldChallenge
// (0x80125104), AddWorldChallengeMessage (0x8012BD88), GetUniquesPartsList.
#define EVENTDB_MAX_CHALLENGES 32

// What unlockCount counts, by unlockKind.
#define WC_UNLOCK_WORLD_RACES 0  // GetNumWorldRacesCompleted
#define WC_UNLOCK_URL_RACES   1  // GetNumURLRacesCompleted
#define WC_UNLOCK_OUTRUNS     2  // RuntimeCareerStageInfo +0xDC, outrun wins
#define WC_UNLOCK_SPONSOR     3  // the sponsor races

// The challenge's kind, which picks its dialog and SMS text.
#define WC_TYPE_VISUAL   1
#define WC_TYPE_PERF     2
#define WC_TYPE_3        3
#define WC_TYPE_SHOWCASE 4

typedef struct {
	char name[32];         // +0x00, a career blob offset (STAGE_2_SHOW_1)
	u32  nameHash;         // bStringHash(name): the state record's id
	char startTrigger[40]; // +0x02, a career blob offset; the longest shipped
	                       // is TRIGGER_START_STAGE_3_VISUAL_2, 30 characters
	u32  startHandle;      // bStringHash(startTrigger): the start zone's handle
	s16  stage;            // +0x04
	s8   unlockKind;       // +0x06, WC_UNLOCK_*
	s8   unlockCount;      // +0x07, the counter must reach this
	u32  smsHash;          // +0x08, the SMS that announces it
	u32  goalHandle;       // +0x0C, a shop's +0x38 handle or a showcase's +0x20
	s32  timeLimit;        // +0x10, seconds
	u8   type;             // +0x14, WC_TYPE_*
	s8   sub[3];           // +0x15, the uniques part kinds; -1 / 0 = none
} WorldChallengeRec;

// One sponsor, sub-chunk 0x34A19, 16 bytes a record. 20 ship, five a stage from stage
// 2, each stage's five in ascending minAvgPoints.
#define EVENTDB_MAX_SPONSORS 32

typedef struct {
	char name[24];      // +0x00, a u16 offset into the career string blob
	                    // (GetSponsorName); "NITROUS_EXPRESS" is the longest
	u32  nameHash;      // bStringHash(name): FindSponsorDataByName's key, and
	                    // what a save keeps in place of the pointer
	u16  purse;         // +0x02, a sponsored race's purse (GetEventPurse) and
	                    // the screen's "Sponsor Race Purse:"
	u8   raceType[4];   // +0x04, the race types the contract asks for, one
	                    // eSponsorCategories each (1 circuit, 2 drift, 3 drag,
	                    // 4 sprint, 5 Street X; 0 none -- the fourth byte is 0
	                    // on every shipped sponsor). GetMaxSponsoredEventTypes
	                    // (0x80125540) counts all four; SPONSOR_INFO_<name> is
	                    // the screen's text for them
	u32  field8;        // +0x08, not read by any function decoded so far
	s16  bonus;         // +0x0C, the signing bonus NotifyChooseSponsor pays
	s16  minAvgPoints;  // +0x0E, the average sponsor points per race the
	                    // stage before must have reached to be offered it
} SponsorRec;

// One SMS message, sub-chunk 0x34A17, 0x14 bytes a record (167 ship):
//
//   +0x00 u16  the message's name, a career string blob offset. The subject and body
//              are language labels built from it, <NAME>_SUBJECT and <NAME>_BODY
//              (see sms.h).
//   +0x02 s8   what raises it: 1 completing an event (arg0/arg1 its id), 2 a named
//              shop (its +0x38 handle), 7 entering a zone, 8 any shop, 14 having a DVD
//              cover. The table also uses 3..6, 9, 10, 12, 13 and 15, not decoded.
//   +0x03 s8   the mailbox tab it is filed under, in SMS_CAT_* order: 2 Game Tips,
//              3 Special Events, 4 Rachel, 5 Unlocks (0 is Misc and 1 the Inbox,
//              which no record names).
//   +0x04 u8   1: pops up by itself when it arrives.
//   +0x05 u8   the envelope icon's colour class, not the mailbox tab: 1..7 pick a
//              colour, anything else is the default green (retail
//              SMSGetEnvelopeImageHashAndColour, 0x800DC308).
//   +0x06 u8   0x88 on every record, unread.
//   +0x07 u8   0 on every record, unread.
//   +0x08 u32  first argument, its meaning set by the trigger: an event id, a shop or
//              zone handle, a DVD cover number, or a language hash for ENGAGE_TIPS_*.
//   +0x0C u32  second argument, checked like the first by the shop and zone
//              triggers. 0 except on ENGAGE_TIPS_* (25 or 50).
//   +0x10 u32  the sender's name, a language hash.
//
// EVENTDB_MAX_NAME also bounds the labels sms.c builds; the longest shipped name is 18
// characters.
#define EVENTDB_MAX_NAME 32
#define EVENTDB_MAX_SMS 192

typedef struct {
	char name[EVENTDB_MAX_NAME]; // +0x00, resolved through the career string blob
	u32  nameHash;   // eventdb_feng_hash(name): what a save slot holds in place of the
	                 // record, and eventdb_sms_find()'s key
	s8   trigger;    // +0x02
	s8   category;   // +0x03
	u8   autoPopup;  // +0x04
	u8   envelope;   // +0x05, an SMSMessageCategories
	u8   field6;     // +0x06, 0x88 throughout
	u8   field7;     // +0x07, 0 throughout
	u32  arg0;       // +0x08
	u32  arg1;       // +0x0C
	u32  fromId;     // +0x10, a language hash
} SmsRec;

// The mailbox tabs' language hashes, in category order: Misc, Inbox, Game Tips, Special
// Events, Rachel, Unlocks (retail GetMailboxCategoryLanguageHash, Speed.elf 0x800DC84C).
#define SMS_CATEGORY_COUNT 6
#define SMS_CAT_MISC_ID     0xB0819356u
#define SMS_CAT_INBOX_ID    0xC06E138Au
#define SMS_CAT_TIPS_ID     0xF8CB19A3u
#define SMS_CAT_EVENTS_ID   0x06F8E5BFu
#define SMS_CAT_RACHEL_ID   0xE2442059u
#define SMS_CAT_UNLOCKS_ID  0xEA33E5B6u

// The hash the frontend addresses widgets and messages by: bStringHash over the
// upper-cased string, so `Body_Text_1` and `BODY_TEXT_1` are the same (retail
// FEngHashString, Speed.elf 0x8014B6C4).
u32 eventdb_feng_hash(const char* s);

// Every table, as eventdb_load() fills it. Each count is 0 when its chunk is missing.
typedef struct {
	EventRec recs[EVENTDB_MAX_EVENTS];
	int count;
	ShopRec shops[EVENTDB_MAX_SHOPS];
	int shopCount;
	StageRec stages[EVENTDB_MAX_STAGES];
	int stageCount;
	SponsorRec sponsors[EVENTDB_MAX_SPONSORS];
	int sponsorCount;
	SmsRec sms[EVENTDB_MAX_SMS];
	int smsCount;
	CarUnlockRec carUnlocks[EVENTDB_MAX_CAR_UNLOCKS];
	int carUnlockCount;
	ShowcaseRec showcases[EVENTDB_MAX_SHOWCASES];
	int showcaseCount;
	WorldChallengeRec challenges[EVENTDB_MAX_CHALLENGES];
	int challengeCount;
	BankTriggerRec banks[EVENTDB_MAX_BANK_TRIGGERS];
	int bankCount;
} EventDb;

// The pickup whose zoneHash is `zoneHash` (a BANK_TRIGGER zone's +0x30), or NULL
// (retail FindCareerBankTrigger, 0x801233BC).
const BankTriggerRec* eventdb_bank_by_zone(const EventDb* db, u32 zoneHash);

// The index in db->sms of the message with this nameHash, or -1 (retail
// GetSMSMessageDataByNameHash, 0x8012B77C).
int eventdb_sms_find(const EventDb* db, u32 nameHash);

// One entry of the profile's event-progress table (SPEED2.EXE DAT_00862840, count in
// DAT_0086283C). Retail never fills that table, so callers can pass none; the
// parameter is there for a save layer that wants to.
typedef struct {
	u32 eventId;
	u8 type;  // +4, unread here
	u8 pad;
	u8 state; // +6, 1 unlocks the event's tracks
	u8 pad2;
} EventProgress;

// Loads every table from the first 0x80034A10 container of `bunPath`. Returns true if
// the event table loaded; the others are independent and report by their own count.
bool eventdb_load(const char* bunPath, EventDb* out);

// The event with this id, or NULL (retail FindCareerEventDataByHandle).
const EventRec* eventdb_event_by_id(const EventDb* db, u32 eventId);

// Just the presetCar field of event `eventId`, read straight off the file: the frontend
// picks the career's car before the world loads the table. 0 when the event names
// none, or is not there.
u32 eventdb_event_preset_car(const char* bunPath, u32 eventId);

// Which icon the Engage widget's tab shows for an event (an EventIndicatorType, for
// engage_draw()). SUV and URL events have their own; the rest go by race type (retail
// _get_career_event_indicator_type, Speed.elf 0x80111C1C).
int eventdb_event_indicator_type(const EventRec* ev);

// The event's minimap marker, a MinimapElementType always in 12..18 (retail
// get_event_trigger_zone_type, 0x80123770, then
// _map_trigger_zone_type_to_element_type, 0x80114E88).
int eventdb_event_minimap_element(const EventRec* ev);

// The shop's minimap marker, a MinimapElementType in 6..11: crib, paint, parts, ICE,
// performance or car lot (retail get_shop_trigger_zone_type, Speed.elf 0x80123808,
// then 0x80114E88).
int eventdb_shop_minimap_element(const ShopRec* shop);

// The shop a free-roam SHOP_TRIGGER zone opens, by the handle at the zone's +0x30, or
// NULL (retail FindShopDataDescByTriggerZone, Speed.elf 0x80121F54).
const ShopRec* eventdb_shop_by_trigger(const EventDb* db, u32 triggerHandle);

// The shop whose own `handle` this is, or NULL (retail FindShopDataDescByHandle,
// Speed.elf 0x80121F14).
const ShopRec* eventdb_shop_by_handle(const EventDb* db, u32 handle);

// The showcase with this `handle` / `triggerHandle`, or NULL (retail
// FindShowcaseDataByHandle, Speed.elf 0x801224D4, FindShowcaseDataByTriggerZone,
// 0x80122514).
const ShowcaseRec* eventdb_showcase_by_handle(const EventDb* db, u32 handle);
const ShowcaseRec* eventdb_showcase_by_trigger(const EventDb* db, u32 handle);

// The challenge that starts at the zone with this handle, or NULL (retail
// FindWorldChallengeByTriggerZone, Speed.elf 0x80122E1C).
const WorldChallengeRec* eventdb_challenge_by_trigger(const EventDb* db,
	u32 handle);

// What winning this event pays, for both the engage dialog and the deposit (retail
// GetEventPurse, Speed.elf 0x801275b0). A sponsored event pays the purse of the
// sponsor chosen for the career's *current* stage, not the one in its own record,
// unless none is chosen yet. `chosenSponsor` is that sponsor's name hash (what the
// save keeps), 0 for none.
u32 eventdb_event_purse(const EventDb* db, const EventRec* ev, u32 chosenSponsor);

// The sponsor whose name hashes to `nameHash`; NULL for 0 or none (retail
// FindSponsorDataByName, Speed.elf 0x80122AEC).
const SponsorRec* eventdb_sponsor_by_hash(const EventDb* db, u32 nameHash);

// The record of career stage `stage`, or NULL (retail FindStageDataByStage, Speed.elf
// 0x801230A0).
const StageRec* eventdb_stage(const EventDb* db, int stage);

// The purse of the first URL event of `stage` in table order, 0 when the stage has none
// (retail GetURLPurse, Speed.elf 0x80125F2C).
u32 eventdb_url_purse(const EventDb* db, int stage);

// ---------------------------------------------------------------------------
// The engage race dialog's text
// ---------------------------------------------------------------------------
//
// The seven widgets of UI_EngageRaceDialog.fng the dialog fills in (retail
// RaceEngageDialog::Setup, Speed.elf 0x800E8570), and what each is given:
//
//   0x2C167533  "Subject: %s"  <- the race-type name, eventdb_engage_subject_id
//   0x15E1351B  the same family's short name, eventdb_engage_type_id
//   0xDE075B62  the body, eventdb_engage_body_label
//   0xFECED617  "From: %s"     <- senderStringId, else fromName
//   0x080C9DAA  "%$f %s"       <- track length / 1600, then "mi" or "km";
//                                 EA's %f with no precision is 3 places
//   0xB54B81A7  "%$d"          <- GetEventPurse, digit-grouped
//   0x0F365871  an Image, hidden outright
#define ENGAGE_DLG_SUBJECT_HASH  0x2C167533u
#define ENGAGE_DLG_TYPE_HASH     0x15E1351Bu
#define ENGAGE_DLG_BODY_HASH     0xDE075B62u
#define ENGAGE_DLG_FROM_HASH     0xFECED617u
#define ENGAGE_DLG_DISTANCE_HASH 0x080C9DAAu
#define ENGAGE_DLG_PURSE_HASH    0xB54B81A7u
#define ENGAGE_DLG_HIDE_HASH     0x0F365871u

// Language hashes of the "Subject:" / "From:" formats and the two unit words.
#define ENGAGE_DLG_SUBJECT_FMT_ID 0x17EA64F8u // "Subject: %s"
#define ENGAGE_DLG_FROM_FMT_ID    0x9F29D70Du // "From: %s"
#define ENGAGE_DLG_UNIT_MILES_ID  0xAC3A4F4Cu // "mi"
#define ENGAGE_DLG_UNIT_KM_ID     0xB5D640B1u // "km"

// Track length in metres -> the distance the dialog prints. Retail's own constant
// (Speed.elf 0x80323D50), kept rather than corrected to real metres per mile.
#define ENGAGE_DLG_DISTANCE_DIVISOR 1600.0f

// Language hashes of the race-type name on the dialog's Subject line, and of the
// shorter one under it. Picked by class first, then type; a circuit race and a DDAY
// event are both plain "Circuit".
u32 eventdb_engage_subject_id(const EventRec* ev);
u32 eventdb_engage_type_id(const EventRec* ev);

// The dialog's body text. Outside stage 0 it is one of N written variants, looked up by
// a label such as ENGAGE_SPON_DRIFT_RANDOM_7; a stage 0 event has one body of its own,
// ENGAGE_<event name>. eventdb_engage_body_variants() gives N; pass a random `variant`
// in 1..N to eventdb_engage_body_label(), which returns the label's hash and, if `out`
// is given, its text (retail GetEngageDialogBody, 0x80121B88).
int eventdb_engage_body_variants(const EventRec* ev);
u32 eventdb_engage_body_label(const EventRec* ev, int variant,
	char* out, size_t outSize);

// Whether a fresh or given profile may pick `trackId` in Quick Race: true when any
// event on that track marks it available from the start (flag bit 0x2) or has been
// completed in `prog` (retail SPEED2.EXE:0x5143C0). `prog` may be NULL. The shipped
// table marks eight tracks, one or two per race type.
bool eventdb_track_unlocked(const EventDb* db, u16 trackId,
	const EventProgress* prog, int progCount);
