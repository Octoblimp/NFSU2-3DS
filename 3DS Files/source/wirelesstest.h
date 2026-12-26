// A soak test of the wireless link between consoles, run in place of the game.
//
// The config's "WirelessTest 1" hosts for WirelessTestConsoles consoles (2 to
// WIRELESS_MAX_CONSOLES); "WirelessTest 2" joins the first host it finds. It runs before
// citro3d is up, with the top screen as a text console. START leaves at any time.
//
// For WirelessTestSeconds, both sides of each link send numbered reliable messages and one
// unreliable message a tick, 30 ticks a second. Their bytes follow from their number, so
// the receiver can check them (tools/src/wlproto_test.c does the same). Then each side
// sends its total. The test passes when every reliable message on every link came intact
// and in order, no unreliable one was damaged, and all the consoles were on the network at
// once. The screen and the log show the counts each second and the result at the end.

#ifndef WIRELESSTEST_H
#define WIRELESSTEST_H

#include "wireless.h"

// Returns 0 when it passed, 1 when it failed, 2 when it ended with no result (START). `mode`
// is the config's WirelessTest; `seconds` of 0 or less means 120.
int wirelesstest_run(int mode, int seconds, int consoles,
                      WirelessLogFn log);

#endif
