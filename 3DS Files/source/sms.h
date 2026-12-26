#pragma once
#include <3ds.h>
#include <stdbool.h>
#include "eventdb.h"
#include "profile_save.h"

// The Cingular mailbox: which of the save's queued messages a tab shows and in what order,
// which language labels their texts come from, and the triggers that queue new ones. It
// follows retail's SMSMailboxViewer, SMSMessage and SMSMessageQueue (Speed.elf).
//
// This file decides what goes in each row; main.c draws it, as the .fng screens
// (UI_SMS_Mailbox, UI_EngageMessageDialog) and the language table are there. So a text is
// returned as an SmsTextRef, the hashes to look up, and not as a string.

// The mailbox tabs, in retail's order (GetMailboxCategoryLanguageHash, 0x800DC84C). Their
// label hashes are the SMS_CAT_*_ID in eventdb.h.
typedef enum {
	SMS_MAILBOX_MISC = 0,
	SMS_MAILBOX_INBOX = 1,
	SMS_MAILBOX_TIPS = 2,
	SMS_MAILBOX_EVENTS = 3,
	SMS_MAILBOX_RACHEL = 4,
	SMS_MAILBOX_UNLOCKS = 5
} SmsMailboxCategory;

// Where a message's subject or body text comes from (retail GetSubject 0x8012BA10, GetBody
// 0x8012BB04): a format string when the queue slot carries one, else a plain label.
//
//   frameId != 0 -> the text is GetLocalizedString(frameId) with its one %s
//                   replaced by GetLocalizedString(argId).
//   frameId == 0 -> the text is GetLocalizedString(labelId), where labelId is
//                   the hash of a label built from the message's name.
typedef struct {
	u32 frameId;
	u32 argId;
	u32 labelId;
} SmsTextRef;

// One tab's messages, newest first. `idx` holds indices into Profile.sms[], which stays in
// the order the messages arrived.
#define SMS_VIEW_MAX PROFILE_MAX_SMS

typedef struct {
	int category;
	int count;
	unsigned short idx[SMS_VIEW_MAX];
} SmsView;

// Whether a message belongs in a tab. Deleted ones show nowhere, one not sorted yet only in
// the Inbox, and a sorted one only in its own category (retail
// CanDisplayMessageInCurrentList, 0x800DD1DC).
bool sms_can_display(const EventDb* db, const ProfileSmsSlot* m, int category);

// Lists one tab's rows, in the order they are drawn.
void sms_build_view(const NfsProfile* p, const EventDb* db, int category, SmsView* out);

// The language hash of the tab's heading, 0 for an unknown category.
u32 sms_category_label_id(int category);

// Where the message's subject and body come from. `db` may be NULL, but then only a
// message with its own format string can be resolved; the rest need the record's name.
void sms_subject_ref(const EventDb* db, const ProfileSmsSlot* m, SmsTextRef* out);
void sms_body_ref(const EventDb* db, const ProfileSmsSlot* m, SmsTextRef* out);

// The sender's language hash from the message's record, 0 without one (retail GetFrom,
// 0x8012BA04).
u32 sms_from_id(const EventDb* db, const ProfileSmsSlot* m);

// The colour of a message's envelope icon, 0xRRGGBBAA (retail
// SMSGetEnvelopeImageHashAndColour, 0x800DC308, used by SyncCurrentButton 0x800DD0CC).
// The icon's texture depends only on whether it has been read: one of the two below.
#define SMS_ENVELOPE_READ_TEX 0xEE28AC57u
#define SMS_ENVELOPE_NEW_TEX  0x4B9B8F5Au
u32 sms_envelope_color(const EventDb* db, const ProfileSmsSlot* m);

// The envelope category (1..7, 0 for the default) for the "message arrived" popup, taken
// from the newest message neither read nor deleted. Index 0 is never looked at, as in
// retail (UpdateSMS, 0x80111014).
int sms_arrival_envelope(const NfsProfile* p, const EventDb* db);

// The envelope colour for a category, 0xRRGGBBAA.
u32 sms_envelope_color_of(int envelope);

// Mark a message read or deleted, keeping the unread count right. The caller writes the
// save (retail NotifyReadMessage 0x8012C588, NotifyDeleteMessage 0x8012C610).
void sms_mark_read(NfsProfile* p, int slotIndex);
void sms_mark_deleted(NfsProfile* p, int slotIndex);

// Moves every message already read out of the Inbox into its own category's tab. Retail
// does this when the SMS viewer goes back to driving (BackToExplore, 0x800DC598) and when
// the reader backs out to the mailbox. Returns how many it moved; the caller writes the
// save (retail MarkAllReadMessagesSortable, 0x8012C3F4).
int sms_mark_all_read_sortable(NfsProfile* p);

// The category in the message's record, -1 without one. Backing out of the reader opens
// the mailbox on this tab.
int sms_record_category(const EventDb* db, const ProfileSmsSlot* m);

// Queues the career table's message `nameHash` (bStringHash of its name), unread, in the
// next free slot. Returns its index in p->sms[], or -1 when the table has no such message,
// it is already queued, or all 256 slots are used (retail AddExternalMessage 0x8012BD30,
// AddMessage 0x8012C000). No speech plays: retail's HandleSMS (SpeedPS.elf 0x80189140) is
// empty, and the prologue plays its own line for SMS_INSTRUCTION.
int sms_add_external_message(NfsProfile* p, const EventDb* db, u32 nameHash);

// The same, for a message whose subject and body are format strings: `bodyFrameId` and
// `subjectFrameId` with `argId` filled in. The world challenges' SMS_MAG_* and SMS_UNIQUE_*
// messages use this (retail AddMagazineMessage 0x8012C098, AddWorldChallengeMessage
// 0x8012BD88).
int sms_add_magazine_message(NfsProfile* p, const EventDb* db, u32 nameHash,
	u32 bodyFrameId, u32 subjectFrameId, u32 argId);

// Call on every win: queues the messages that winning `eventId` makes due and that are not
// queued yet, in table order. Returns how many (retail NotifyCompleteEvent, 0x8012C6D4).
int sms_notify_complete_event(NfsProfile* p, const EventDb* db, u32 eventId);

// Call when a DVD cover's star threshold is first reached: queues the trigger 14 messages
// for that many `stars`. Returns how many (retail NotifyDVDCoverElegible, SpeedPS.elf
// 0x8012C754).
int sms_notify_dvd_cover_eligible(NfsProfile* p, const EventDb* db, u32 stars);

// Queues every message with this trigger that is not queued yet; returns how many. Used by
// the getaway: 4 when it begins (retail NotifyBeginGetAway, 0x8012C87C), then 5 for a win
// or 6 for a loss (NotifyFinishGetaway, 0x8012C8F4).
int sms_notify_trigger(NfsProfile* p, const EventDb* db, int trigger);

// The trigger of the messages that driving into a zone queues: the ENGAGE_TIPS_* game tips,
// worth $25 or $50 each. The zones are TrackPathZone type 0x12 (TPZ_SMS_TRIGGER) in
// PathsFreeRoam.bin, and each one's +0x30 equals its record's arg0.
#define SMS_TRIGGER_AUTO_ZONE 15

// Call when the player drives into such a zone: queues its message unless it was queued
// before. Returns the slot, or -1. On success `*cash` gets the reward the caller must pay
// (retail NotifyInSMSAutoTriggerZone, SpeedPS.elf 0x8012C9A8; paid by 0x801260BC).
int sms_notify_auto_trigger_zone(NfsProfile* p, const EventDb* db, u32 zoneParam, u32* cash);

// Whether the zone still has a message to give (retail CanHelpTriggerZoneBeActivated,
// 0x8012CA54).
bool sms_help_zone_can_activate(const NfsProfile* p, const EventDb* db, u32 zoneParam);

// Queues the trigger 3 messages whose time, in seconds, the career clock has passed.
// Returns how many (retail SMSMessageQueue::Tick, SPEED2.EXE 0x529750, SpeedPS.elf
// 0x8012C488).
int sms_notify_career_time(NfsProfile* p, const EventDb* db, float careerTime);

// Whether a queued message that pops up by itself has not done so yet (retail
// AnyUnseenAutoPopups, 0x8012BC38).
bool sms_any_unseen_autopopups(const NfsProfile* p, const EventDb* db);

// Marks all of those as shown (retail MarkAllAutoPopupsSeen, 0x8012BCC4).
void sms_mark_all_autopopups_seen(NfsProfile* p, const EventDb* db);

// Messages neither read nor deleted, counted from the queue (retail GetNumMessagesUnread,
// 0x8012C36C, with a false argument).
unsigned int sms_count_unread(const NfsProfile* p);
