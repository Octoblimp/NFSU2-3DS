#pragma once
#include <3ds.h>
#include <citro2d.h>
#include <stdbool.h>

// The Engage widget: the rounded panel with the D-pad rosette in the top-left corner
// of the in-game HUD. It tells the player what the D-pad opens right now, a shop or a
// race (up) and waiting mail (right), and plays the sounds that announce them.
//
// It is HUD_SingleRace.fng's group 904267 (InGameFreeRoam.bun), retail's
// EventIndicator (ctor Speed.elf 0x801117C0). Its widgets, by name hash and guid:
//
//   0x50910822  3rdperson_DPAD_PS2.tga    904700  the rosette centre
//   0xA206A0B4  Engage_DPAD_Highlight.tga 902460  the right arrow
//   0x0A729B1B  Engage_DPAD_Highlight.tga 902463  the up arrow
//   0x3B1B624A  Mode_Icon_Circuit.tga     900478  the tab
//   0x4B9B8F5A  Engage_SMS_mail.tga       919770  the envelope
//   0x668C9CD6  (FEString)                923595  the count line
//   0x99F665F4  Engage_Backing.tga        903853  the panel
//   0xB996A84C  Engage_DPAD_Backing.tga   903864  the rosette
//
// Positions, tints and alphas are the .fng's own (PA parent chain and SA blobs).
//
// What shows when
// ---------------
//   Nothing to announce: the panel, the rosette and the Cingular icon in the centre
//   (SetResetState 0x80111988).
//
//   In a trigger zone (EngageEvent::UpdateGeneric 0x80110E0C): a pulsing phone in the
//   centre, the up arrow lit, and above it the tab with the event's own icon. This
//   outranks waiting mail for the centre.
//
//   Unread mail (EngageEvent::UpdateSMS 0x80111014): the envelope to the right of the
//   rosette, and the right arrow lit between the two.
//
// The D-pad half of this is Player::RacingJoyHandler (0x8021A930): up engages, down
// opens the world map, left the status screen and right the mail.
//
// For a shop, the tab's icon comes from the zone's ShopDataDesc kind byte
// (engage_shop_indicator_type, eventdb.h).
//
// After the first frame the GameCube swaps the phone for a picture of its own D-pad.
// The PC keeps the phone (SPEED2.EXE 0x4C8C6A), and so does this port.
//
// Not drawn: the count line, guid 923595. Retail makes it visible but prints an empty
// string into it, so nothing shows there either.
//
// The group is drawn at the HUD's half scale (hud.h), the 640x480 canvas against a
// 400x240 screen, anchored to the screen's left and top edges.

typedef struct Engage Engage;

// Loads the widget's textures. `freeRoamBunPath` is GLOBAL/InGameFreeRoam.bun (panel,
// rosette, arrows, envelopes) and `globalBunPath` GLOBAL/GLOBALB.BUN (the tab's icons).
// Either may be NULL, and a missing file or texture only costs the pieces it holds.
// Returns NULL only if the allocation fails. `log` may be NULL.
Engage* engage_open(const char* freeRoamBunPath, const char* globalBunPath,
	void (*log)(const char*));

void engage_close(Engage* e);

// The EventIndicatorType for a shop's kind byte (ShopRec::kind, eventdb.h), to pass to
// engage_draw() as `indicatorType`. An unlisted kind gives 1, the circuit icon, as in
// retail (_get_shop_indicator_type, Speed.elf 0x80111CA4).
int engage_shop_indicator_type(int shopKind);

// No tab. Real EventIndicatorTypes start at 1.
#define ENGAGE_INDICATOR_NONE 0

// Draws the widget onto the current citro2d target, which must be the top screen.
//   smsWaiting     there is unread mail: envelope and right arrow
//   canEngage      the car is in a trigger zone: pulsing phone and up arrow, animated
//                  from the first frame this is true
//   indicatorType  the tab's icon, an EventIndicatorType or ENGAGE_INDICATOR_NONE. A
//                  type whose texture is in neither pack draws no tab.
void engage_draw(Engage* e, bool smsWaiting, bool canEngage, int indicatorType);

// The prologue's phone event: pass engage_events_state() of ENGAGE_EVENT_STAGE0 before
// engage_draw(). State 2 pulses the phone in the centre, 3 and 4 hold it. It shows only
// when there is no zone and no mail (EngageEvent::UpdateCareerStage0 0x80110D40).
void engage_set_stage0_phone(Engage* e, int slotState);

// A message's arrival animation: pass the SMS event's slot state (engage_events_state(),
// 0 none) and the message's category (sms_arrival_envelope()) before engage_draw().
// In states 2 and 3 the envelope blinks with the category's art and colour while the
// arrow and the centre pulse; from state 4 the envelope is the plain orange one.
void engage_set_sms_arrival(Engage* e, int slotState, int envelope);

// PORT: which arrow stands for Enter Shop (retail's up) and for the SMS (retail's
// right), from the profile's controls: 0 up, 1 right, 2 down, 3 left. Use
// ENGAGE_DIR_BUTTON for an action bound to a button: no arrow lights, and the caller
// draws that button's badge at engage_key_anchor() instead.
#define ENGAGE_DIR_BUTTON (-1)
void engage_set_dirs(int shopDir, int smsDir);

// The screen point of the arrow for direction `dir` (0..3), for a badge
// drawn in its place.
void engage_key_anchor(int dir, float* x, float* y);

// ---------------------------------------------------------------- the events
//
// Which events the widget announces, and when it makes a sound (EventIndicator's eight
// EngageEvents at +0x60 and their state machine). This part is independent of the
// drawing above. A slot's state is 0 empty, 1 waiting its turn, 2 and 3 arriving,
// 4 shown.
//
// Entering a trigger zone adds the zone's type and leaving it removes it
// (FEngHud::EnterTriggerZone 0x801136D4 / ExitTriggerZone 0x80113804). Mail is
// added when the unread count rises and removed when it reaches zero.
//
// Only one event arrives at a time, the highest priority first. A higher one cuts in on
// one still arriving: an SMS then goes straight to shown, anything else is dropped.
//
// The sounds go through FrontendSoundMap (playSound 0x80110C88):
//   on arrival            trigger 0xF for an SMS, else 0xD
//   state 2 -> 3, at 1 s  trigger 0xE (an SMS waits while the prologue has control)
//   state 3 -> 4, at 4 s  silent
// The prologue's phone is silent, and stays in state 2 for `count` seconds.

// The event types the port adds by name; race and shop zones use the
// EventIndicatorTypes directly.
#define ENGAGE_EVENT_RANDOM_ENCOUNTER 0x09  // an Outrun is on offer
#define ENGAGE_EVENT_SHOWCASE  0x11         // a showcase's trigger
#define ENGAGE_EVENT_CHALLENGE 0x12         // a world challenge's start
#define ENGAGE_EVENT_SMS    0x13
#define ENGAGE_EVENT_STAGE0 0x14            // the prologue's phone
#define ENGAGE_EVENT_SLOTS  8

#define ENGAGE_SND_EVENT       0xB  // the FrontendSoundEvent row
#define ENGAGE_SND_ARRIVE      0xD
#define ENGAGE_SND_ARRIVE_LATE 0xE
#define ENGAGE_SND_ARRIVE_SMS  0xF

// One slot. The trailing offsets are retail's.
typedef struct {
	signed char state;  // +0
	signed char type;   // +1, an EventIndicatorType
	float start;        // +4, the world timer at Start, in seconds here
	int count;          // +0x10, AddEvent's second argument
} EngageEvent;

typedef struct {
	EngageEvent ev[ENGAGE_EVENT_SLOTS];
	float now;          // world time in seconds (retail counts 4000 ticks a second)
	int smsSeen;        // the unread count last announced
	// Plays FrontendSoundMap[ENGAGE_SND_EVENT][trigger]; may be NULL.
	void (*sound)(int trigger);
} EngageEvents;

// Starts afresh for a new HUD. No mail counts as seen, so mail already waiting is
// announced again on the first update. `sound` may be NULL.
void engage_events_reset(EngageEvents* q, void (*sound)(int trigger));
// Adds an event of `type`, or removes it. `count` is the unread count for an SMS and the
// seconds to pulse for the prologue's phone.
void engage_events_add(EngageEvents* q, int type, int count);
void engage_events_remove(EngageEvents* q, int type);
// Adds or removes the mail event for the current unread count.
void engage_events_sms(EngageEvents* q, int unread);
// The state of the first slot holding `type`, 0 with none.
int engage_events_state(const EngageEvents* q, int type);
// Advances the events by `dt` seconds of world time, once a frame. `stage0Control` is
// true while the prologue has control (Stage0StateManager::HasControl).
void engage_events_update(EngageEvents* q, float dt, bool stage0Control);
