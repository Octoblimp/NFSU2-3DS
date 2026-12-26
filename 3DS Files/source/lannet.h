// Runs the LAN lobby and race over the console's local wireless: wireless.c's network
// calls, with each message going over its peer's wlproto link. lanlobby.c and lanrace.c
// have no <3ds.h> of their own, so the PC checks (tools/lanlobby_check.py) can run them
// over a fake network instead.

#ifndef LANNET_H
#define LANNET_H

#include <stdint.h>

#include "lanlobby.h"
#include "lanrace.h"

// The LanNet for lanlobby_init. `log` is kept and passed to wireless_start.
const LanNet *lannet_wireless(WirelessLogFn log);

// The LanRaceNet for lanrace_init: a message goes over the console's wlproto link,
// reliable or not as asked.
const LanRaceNet *lannet_race(void);

// Call once a frame on the LAN screens and in a LAN race: pumps the wireless link, then
// runs the lobby's frame.
void lannet_frame(LanLobby *L, uint32_t nowMs);

#endif
