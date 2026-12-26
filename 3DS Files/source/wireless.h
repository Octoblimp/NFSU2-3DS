// The local wireless link between consoles, over UDS (the 3DS's local wireless service).
//
// PORT: up to six consoles race each other, as many as retail's grid has cars. One hosts a
// UDS network; the others scan for it and join. The network is a star: a client talks only
// to the host, over one wlproto link (wlproto.h), and the host has one link per client.
// The links are what make messages arrive once, in order and intact. This file only runs
// UDS and moves packets between it and the links.
//
// The host takes clients until wireless_set_open(0), or until the network is full. A client
// that leaves or goes quiet keeps its place in the host's list, with `alive` 0, until
// wireless_forget_lost(). During a race it may be let back into that place
// (wireless_set_rejoin on the host, wireless_rejoin on the client).
//
// The host's beacon holds a tag, wlproto's version and a few bytes from the lobby, so a
// scan lists only the port's hosts that speak the same protocol, and what each is hosting.
//
// Everything runs on the caller's thread: call wireless_pump() once a frame.
// wireless_scan() and wireless_rejoin() block while the radio listens for beacons.
//
// docs/formats/wireless.md has the layout of the beacon and the packets.

#ifndef WIRELESS_H
#define WIRELESS_H

#include <stddef.h>
#include <stdint.h>

#include "wlproto.h"

#define WIRELESS_COMM_ID      0x4e465532u   // "NFU2": the port's networks
#define WIRELESS_ID8          0x01u
#define WIRELESS_CHANNEL      1             // UDS's data channel
#define WIRELESS_MAX_CONSOLES 6             // retail's grid: six cars (RACE_MAX_AI + 1)
#define WIRELESS_MAX_PEERS    (WIRELESS_MAX_CONSOLES - 1)
#define WIRELESS_MAX_HOSTS    8
#define WIRELESS_APPDATA_MAX  64
#define WIRELESS_NAME_MAX     32            // a console's name, UTF-8

typedef enum WirelessState {
    WIRELESS_OFF,          // UDS not up
    WIRELESS_IDLE,         // up, on no network
    WIRELESS_HOSTING,      // a network made; its clients are the peers
    WIRELESS_CONNECTED,    // on a host's network, the host the one peer
    WIRELESS_LOST          // a client whose host left or went quiet
} WirelessState;

typedef struct WirelessHost {
    char     name[WIRELESS_NAME_MAX];       // the host console's user name
    uint8_t  appdata[WIRELESS_APPDATA_MAX]; // what the host said it hosts
    size_t   appdataSize;
    int      consoles;                      // on its network now
    int      maxConsoles;
    int      scanIndex;                     // for wireless_join
} WirelessHost;

typedef void (*WirelessLogFn)(const char *fmt, ...);

// Starts UDS. Returns 0, with the reason logged, when there is no local wireless (turned
// off, or no nwm::UDS service).
int  wireless_start(WirelessLogFn log, uint32_t nowMs);
void wireless_stop(void);

// Whether wireless is turned off in the console's settings, from the shared page's
// NETWORK_STATE (3dbrew, "Configuration Memory"). Works with UDS up or not. Azahar always
// reports it as on.
int  wireless_radio_off(void);

// Makes a network for `consoles` consoles, this one included (2 to WIRELESS_MAX_CONSOLES),
// with `appdata` in its beacon. It starts open. Returns 0 on failure.
int  wireless_host(int consoles, const void *appdata, size_t n);

// Host only: whether new clients may join.
void wireless_set_open(int open);

// Host only, for a race: while on, a console that was lost may take its old place again
// with a new link, if its user name matches (and its friend code seed, when both have one)
// and `ok` says the race still holds for that peer. Any other console is sent away.
typedef int (*WirelessRejoinFn)(int peer);
void wireless_set_rejoin(int on, WirelessRejoinFn ok);

// Client only, once its host is lost (WIRELESS_LOST): leaves the old network, looks for the
// same host by its MAC address and joins it again. Returns 1 when joined; otherwise try
// again. Blocks while it scans.
int  wireless_rejoin(void);

// For testing a dropout (the config's WirelessTestDropFrame): for `ms` this console hears
// and sends nothing, as if out of range, so both ends lose the link. wireless_rejoin()
// also waits until it is over.
void wireless_test_deaf(uint32_t ms);

// Lists the hosts in range that aren't full, up to `max`. Returns how many, or -1 when the
// scan failed. Their scanIndex is good until the next scan.
int  wireless_scan(WirelessHost *out, int max);

// Joins the host with this scanIndex from the last scan.
int  wireless_join(int scanIndex);

// Leaves the network, or as host closes it.
void wireless_leave(void);

// Call once a frame: reads the network's status, hands the packets that came to their
// links, and ticks the links at `nowMs`, which sends what they have queued.
void wireless_pump(uint32_t nowMs);

WirelessState wireless_state(void);
int           wireless_is_host(void);

// The peers, by place: a client has one, the host; the host has its clients in the order
// they came. A place stays when its console goes.
int           wireless_peer_count(void);
int           wireless_peer_alive(int i);
uint16_t      wireless_peer_node(int i);
const char   *wireless_peer_name(int i);

// Peer i's link, for wl_link_send and wl_link_recv; NULL once it has gone.
WlLink       *wireless_peer_link(int i);

// Host only: sends client i off the network. Its place stays, as if it had been lost. For a
// console the race stops waiting for while it loads.
void          wireless_drop(int i);

// Host only: clears the places of consoles that went, so the later ones move down.
void          wireless_forget_lost(void);

// How long a peer may be silent before it counts as lost, for every link now and later (0:
// WL_TIMEOUT_MS). netrace.c asks for longer while the consoles load. wireless_start()
// resets it.
void          wireless_set_patience(uint32_t ms);
// The same for peer i's link alone, until the next wireless_set_patience() or until the
// peer comes back with a new link.
void          wireless_set_peer_patience(int i, uint32_t ms);

// This console's user name as the network has it (UTF-8), "" off a network.
const char   *wireless_self_name(void);

// Counts for the log, mostly of errors at the UDS level.
typedef struct WirelessStats {
    uint32_t sendErrors;     // udsSendTo failed (not the ignorable one)
    uint32_t pullErrors;
    uint32_t rebinds;        // the receive queue dropped for a stuck frame
    uint32_t strays;         // packets from a node that is not a peer
    uint32_t statusChanges;
    uint16_t self;           // this console's node
    uint16_t nodes;          // on the network, this one among them
} WirelessStats;

void wireless_stats(WirelessStats *out);

#endif
