// The career prologue: what happens when a new career first drops into the world
// (retail Stage0StateManager).
//
// Rachel calls, the car is held at the airport until she is done, the GPS then
// points at the car lot, and there is nothing else in the world to go to. Retail
// keeps the object at PlayerCareerState + 0x6824 (NotifyBeginStage0Intro, Speed.elf
// 0x80126CAC) and drives it from Update (0x80130680).
//
// Retail's layout:
//     +0x00  the state: 0 not begun, 1..8 running, 9 done
//     +0x04  the WorldTimer stamp the current state started at (1/4000 s ticks)
//     +0x08  two flags state 5 waits on, set from outside Update
//     +0x0C
//
// The machine (every wait is 2 seconds):
//     1  the phone goes up: FEngHud::TriggerStage0Intro(hud, 2)        -> 2
//     2  wait                                                          -> 3
//     3  speech done -> 5, speaking Stage0SMS() and raising the
//        SMS_INSTRUCTION message with its automatic popup
//     4  wait and speech done                                          -> 5
//     5  wait, speech done and both flags set -> 6, speaking Stage0Minimap()
//     6  wait and speech done -> 7, unlocking the zones
//        (RecalcUnlockedZones), targeting the GPS at the car lot
//        (DDAY_EVENT_A) and speaking Stage0Carlot()
//     7  wait                                                          -> 8
//     8  RelinquishControl()                                           -> 9
//
// Nothing enters state 4, since state 3 goes straight to 5; it is ported as retail
// has it.
//
// The car is locked at the airport through the input mode. RelinquishControl
// (0x801303F4) is the only caller of Player::SetInputMode(player, 2), so in states
// 1..8 the car is not the player's. HasControl means "the tutorial is driving".
//
// No races show during the prologue because RecalcUnlockedZones runs only at 6 -> 7
// and in RelinquishControl. Until then no trigger zone resolves, so there are no event
// circles, nothing on the minimap or GPS and nothing to start. After it, stage 0's
// races also wait on CareerSpeech (main.c's event list).
#pragma once

#include <stdbool.h>

#include "speech.h"

// Back to state 0, both flags clear (retail 0x80130374).
void stage0Reset(void);

// Starts the prologue, 0 -> 1 (retail NotifyBeginIntro, 0x80130388). It never starts
// over an NIS, so pass in `nisBusy` whether a shop NIS is playing or loading. True
// when it actually started.
bool stage0NotifyBeginIntro(bool nisBusy);

// Runs the machine once a tick (retail Update, 0x80130680). `dt` in seconds.
void stage0Update(float dt);

// True once, on the first call after state 1 has run: time to put up the phone
// indicator (retail EventIndicator::AddEvent(0x14, 2)). State 1 lasts a single
// update, so polling stage0State() for it would miss it.
bool stage0TakeIntroTrigger(void);

// The tutorial is driving, so the player is not. This holds the car at the airport and
// suppresses the world's event triggers (retail HasControl, 0x801304B0).
bool stage0HasControl(void);

// Ends the prologue: state 9, the car handed to the player, the SMS raised again and
// the car lot targeted (retail RelinquishControl, 0x801303F4).
void stage0RelinquishControl(void);

// Skips the prologue if `allowed` (retail RequestSkip, 0x80130484). Retail gates it on
// a global flag whose setter is not worked out, so the caller decides.
void stage0RequestSkip(bool allowed);

// Marks the prologue done with none of RelinquishControl's side effects, for a career
// loaded past it (retail SetTutorialCompleted, 0x801303E8).
void stage0SetTutorialCompleted(void);

// The two flags state 5 waits on. The prologue holds there until the player has opened
// the SMS_INSTRUCTION message and closed the reader again.
void stage0NotifyReadMessage(void);
void stage0NotifySmsDialogDismissed(void);

// What the HUD may show during the prologue. All false outside it.
bool stage0ShowTelephone(void);          // state 2
bool stage0ShowEngageEventThingy(void);  // past 2, but not 5 once the SMS is read
bool stage0ShowMinimap(void);            // state 6 and after
bool stage0ShowGauges(void);             // past 8: never, under control
bool stage0ShowCarLot(void);             // state 7 and after

// The state number, 0..9 as above.
int stage0State(void);

// True once the GPS has been sent to DDAY_EVENT_A, the career's first shop event: the
// car lot.
bool stage0GpsTargetsCarLot(void);

// True once for each time the machine wants the GPS set to the car lot (at 6 -> 7 and
// in RelinquishControl), for the caller to carry out.
bool stage0TakeGpsCall(void);

// The instruction SMS has been raised and the world has not queued it yet; call
// stage0ClearSms() once it has.
bool stage0SmsRaised(void);
// Whether the message should open by itself: it does at 3 -> 5, not after
// RelinquishControl.
bool stage0SmsAutopopup(void);
void stage0ClearSms(void);
