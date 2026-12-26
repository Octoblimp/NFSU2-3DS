// The career prologue's state machine -- see stage0.h for the states.

#include "stage0.h"

#include <stdio.h>
#include <string.h>

#include "dbglog.h"

static void dlog(const char* msg) { dbglog_line(NULL, msg); }

// The one wait every timed state uses, in seconds. Retail compares the same 2.0
// against (WorldTimer - stamp) * 0.00025f.
#define STAGE0_WAIT 2.0f

typedef struct {
	int   state;       // +0x00
	float since;       // +0x04, as seconds elapsed rather than a stamp
	bool  gate[2];     // +0x08, +0x0C
	bool  gpsCarLot;   // MaybeTargetGPSForShopEvent has run
	int   gpsCalls;    // ... and how many times since the caller last asked
	bool  smsRaised;   // AddExternalMessage("SMS_INSTRUCTION") has run
	bool  smsPopup;    // ... and DoAutopopup after it (3 -> 5 only)
	bool  phone;       // TriggerStage0Intro is due (state 1), not yet taken
} Stage0;

static Stage0 s;

// Moves to a state, restarts its clock and logs it.
static void enter(int next)
{
	s.state = next;
	s.since = 0.0f;
	char msg[96];
	snprintf(msg, sizeof(msg), "stage0: -> state %d", next);
	dlog(msg);
}

// Starts one of the prologue's four voice lines. Retail makes each one with
// SpeechCmdCareer(CR_Event, CharId 0x20) and DoSpeechCall.
//
// PORT: in retail state 1 does not speak. It raises the phone
// (FEngHud::TriggerStage0Intro -> EventIndicator::AddEvent(0x14, 2)), and the phone
// widget starts Stage0Intro when the call is answered. Here the line starts together
// with the phone.
static void speak(SpeechLine line)
{
	speechPlay(line);
}

// Whether the current line has finished (retail CareerSpeech::Stage0IsSpeechDone,
// 0x8018A998). Always true when the card has no speech files, so the machine then
// runs on its timers instead of stalling.
static bool speechDone(void)
{
	return !speechIsPlaying();
}

static bool waited(void)
{
	return s.since > STAGE0_WAIT;
}

void stage0Reset(void)
{
	memset(&s, 0, sizeof(s));
}

bool stage0NotifyBeginIntro(bool nisBusy)
{
	// Only from state 0, and never over an NIS.
	if (s.state != 0 || nisBusy)
		return false;
	dlog("stage0: the prologue begins -- the car is not the player's yet");
	enter(1);
	return true;
}

void stage0Update(float dt)
{
	if (s.state <= 0 || s.state >= 9)
		return;
	s.since += dt;

	switch (s.state) {
	case 1:
		// The phone indicator goes up (stage0TakeIntroTrigger()), and the line
		// starts with it; see speak().
		s.phone = true;
		speak(SPEECH_STAGE0_INTRO);
		enter(2);
		break;

	case 2:
		if (waited())
			enter(3);
		break;

	case 3:
		// The one state that does not wait: retail tests only the speech and
		// then jumps past 4.
		if (speechDone()) {
			enter(5);
			speak(SPEECH_STAGE0_SMS);
			// SMSMessageQueue::AddExternalMessage(bStringHash("SMS_INSTRUCTION")),
			// FEngHud::NotifySMSMessage(true, 1), DoAutopopup().
			s.smsRaised = true;
			s.smsPopup = true;
			dlog("stage0: SMS_INSTRUCTION raised");
		}
		break;

	case 4:
		// Nothing enters 4 in the shipped flow; ported as retail has it.
		if (waited() && speechDone())
			enter(5);
		break;

	case 5:
		if (waited() && speechDone() && s.gate[0] && s.gate[1]) {
			enter(6);
			speak(SPEECH_STAGE0_MINIMAP);
		}
		break;

	case 6:
		if (waited() && speechDone()) {
			enter(7);
			// The GPS is pointed at the car lot (retail RecalcUnlockedZones() and
			// MaybeTargetGPSForShopEvent(bStringHash("DDAY_EVENT_A"))). The recalc
			// needs no call here: the world's trigger search is suppressed only
			// while stage0HasControl().
			s.gpsCarLot = true;
			s.gpsCalls++;
			dlog("stage0: GPS -> DDAY_EVENT_A (the car lot)");
			speak(SPEECH_STAGE0_CARLOT);
		}
		break;

	case 7:
		// Retail calls Stage0IsSpeechDone here and ignores the answer, unlike in
		// every other state. Kept.
		(void)speechDone();
		if (waited())
			enter(8);
		break;

	case 8:
		stage0RelinquishControl();
		break;

	default:
		break;
	}
}

bool stage0TakeIntroTrigger(void)
{
	const bool t = s.phone;
	s.phone = false;
	return t;
}

bool stage0HasControl(void)
{
	return s.state != 0 && s.state != 9;
}

void stage0RelinquishControl(void)
{
	// The SMS and the GPS target are repeated here so that a skipped prologue ends
	// in the same state as one played to the end.
	s.state = 9;
	s.since = 0.0f;
	s.smsRaised = true;
	s.gpsCarLot = true;
	s.gpsCalls++;
	dlog("stage0: control handed back -- the car is the player's, "
	     "the car lot is on the GPS");
}

void stage0RequestSkip(bool allowed)
{
	if (allowed && stage0HasControl())
		stage0RelinquishControl();
}

void stage0SetTutorialCompleted(void)
{
	s.state = 9;
	s.since = 0.0f;
}

// The two setters state 5 waits on. Retail: SMS NotifyReadMessage (0x80130668, whose
// hash argument it ignores) and NotifySMSDialogDismissed (0x80130674).
void stage0NotifyReadMessage(void)
{
	s.gate[0] = true;
}

void stage0NotifySmsDialogDismissed(void)
{
	s.gate[1] = true;
}

// The HUD queries. While the prologue has control, FEngHud::DetermineHudFeatures
// (0x802158F8) shows only what these allow: the phone or engage tab, the minimap, the
// tach and turbo. Everything else (bank, nitrous, ...) stays off until HasControl
// goes false. Retail: ShowTelephone 0x801304D4, ShowMinimap 0x80130580, ShowGauges
// 0x801305CC, ShowCarLot 0x80130618.
bool stage0ShowTelephone(void)
{
	return stage0HasControl() && s.state == 2;
}

// Past the phone, except while state 5 waits with the instruction SMS already read:
// the widget steps aside for the message reader (retail 0x8013051C).
bool stage0ShowEngageEventThingy(void)
{
	return stage0HasControl() && s.state > 2 && !(s.state == 5 && s.gate[0]);
}

// Retail's tests here are "greater than", not "equal": the minimap appears at state 6
// and stays, and ShowGauges can never be true under control, so the gauges are off
// for the whole prologue.
bool stage0ShowMinimap(void)
{
	return stage0HasControl() && s.state > 5;
}

bool stage0ShowGauges(void)
{
	return stage0HasControl() && s.state > 8;
}

bool stage0ShowCarLot(void)
{
	return stage0HasControl() && s.state >= 7;
}

int stage0State(void)
{
	return s.state;
}

bool stage0GpsTargetsCarLot(void)
{
	return s.gpsCarLot;
}

bool stage0TakeGpsCall(void)
{
	if (s.gpsCalls <= 0)
		return false;
	s.gpsCalls--;
	return true;
}

bool stage0SmsRaised(void)
{
	return s.smsRaised;
}

bool stage0SmsAutopopup(void)
{
	return s.smsPopup;
}

void stage0ClearSms(void)
{
	s.smsRaised = false;
	s.smsPopup = false;
}
