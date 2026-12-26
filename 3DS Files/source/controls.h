#pragma once
// PORT: remappable driving controls, saved per profile. Retail's console Controls
// screen offers four fixed schemes (options.c's kControlActions); here there is one
// default, retail's scheme 0, and each action can be moved to another button.
//
// There are fourteen control slots, those of UI_OptionsController's picture. Slot 2 is
// the Circle Pad, which always steers. The other thirteen are every New 3DS button but
// START, which stays pause, and the default puts one action on each.
//
// A button never does two things, but an action may have no button ("Not Used"):
// moving an action onto a button takes that button off the action that had it.
//
// The bindings are kept in <save>.controls, a text file of "Action=Button" lines, so
// the save itself stays byte for byte the PC's. A missing or invalid file gives the
// default.

#include <3ds.h>
#include <stdbool.h>

#define CONTROLS_SLOTS   14 // options.h OPTIONS_CONTROL_BUTTONS
#define CONTROLS_ACTIONS 13 // every action but Steer
#define CONTROLS_STICK_SLOT 2

// The KEY_ bits of slot `slot` (0 for the Circle Pad), and its name ("A",
// "D-Pad Up", ...).
u32 controls_slot_keys(int slot);
const char* controls_slot_name(int slot);

// The English.bin key (OPT_ACT_*) of rebindable action `i`, 0..12, in the
// order the Controls page lists them.
u32 controls_action_hash(int i);

// The action slot `slot` performs (OPT_ACT_STEER on the stick), 0 out of range.
u32 controls_action_at(int slot);

// The slot rebindable action `i` is on, -1 when it has none.
int controls_slot_of(int i);

// Moves action `i` to the next (right) or previous button; one stop past SELECT is
// "none". A button another action had is taken off it, but only for good where the row
// stops: if the same row steps on, that action gets its button back.
// controls_step_commit() ends a row's run; call it when the cursor leaves the row.
void controls_step(int i, bool right);
void controls_step_commit(void);

// Delete All Controls: takes every action off its button.
void controls_clear(void);

// Back to the default, retail's scheme 0.
void controls_default(void);
bool controls_is_default(void);

// Read / write <savePath>.controls. Loading a missing or invalid file returns false
// and leaves the default. An action written "None", or not written, has no button.
bool controls_load(const char* savePath);
bool controls_save(const char* savePath);

// "Accelerate=A Brake=B ..." for the log.
void controls_describe(char* out, int cap);

// The binding is for driving only: menus, dialogs and prompts always read the real
// buttons, A confirming and B backing out. So these two return their argument
// unchanged. They mark the call sites that read the pad for a menu (keys) or turn menu
// bits back into real buttons (phys).
u32 controls_menu_keys(u32 phys);
u32 controls_menu_phys(u32 logical);
void controls_menu_commit(void);
