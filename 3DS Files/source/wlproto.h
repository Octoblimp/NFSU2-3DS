// The local wireless link's protocol: a reliable, ordered channel between two consoles.
//
// PORT: retail's two players share one PS2; here each console runs the race and they send
// each other small messages. UDS, the 3DS's local wireless, carries frames of up to 1478
// bytes but may lose, repeat or reorder them. This layer on top of it offers two kinds:
//
//   - A reliable message arrives once, intact and in the order sent, or the link is lost.
//     Each has a 15-bit sequence number. Every packet carries an ack, the next number its
//     sender is waiting for, so the other side can forget everything below it. A message
//     not acked within WL_RESEND_MS is sent again. At most WL_WINDOW can be unacked.
//   - An unreliable message goes in the next packet only, and may be lost, repeated or
//     reordered. The race's per-frame messages are of this kind; each repeats the last few
//     frames, so a lost one is made up by the next packet.
//
// Each packet has a CRC-16. One that fails it, or is badly framed, is dropped whole.
//
// It knows nothing of UDS: wireless.c passes in the packets and the time, and sends what
// comes out through `send`. tools/wlproto_check.py tests two links over a channel that
// drops, repeats, delays and cuts packets. docs/formats/wireless.md has the packet layout.

#ifndef WLPROTO_H
#define WLPROTO_H

#include <stddef.h>
#include <stdint.h>

#define WL_MAGIC        0x48u    // 'H'
#define WL_VERSION      2u       // a scan leaves out hosts with another one
#define WL_PACKET_MAX   1024     // under UDS's 1478
#define WL_HEADER       7        // magic, version, ack (2), count, crc (2)
#define WL_MSG_HEADER   4        // seq (2), type, len
#define WL_MSG_MAX      240      // a message's payload
#define WL_WINDOW       32       // reliable messages in flight
#define WL_UNREL_MAX    8        // unreliable messages for the next packet
#define WL_INBOX        64       // messages waiting to be read
#define WL_RESEND_MS    100      // an unacked reliable message goes again
#define WL_KEEPALIVE_MS 100      // with nothing to say, send an empty packet this often
#define WL_TIMEOUT_MS   3000     // silence that loses the link, unless set otherwise

#define WL_SEQ_MASK     0x7fffu
#define WL_UNRELIABLE   0x8000u  // in a message's seq

typedef struct WlMsg {
    uint16_t seq;                // the sequence number, or WL_UNRELIABLE
    uint8_t  type;               // the caller's own
    uint8_t  len;
    uint8_t  data[WL_MSG_MAX];
} WlMsg;

// Sends one packet to the other console; `ctx` is the one given to wl_link_init.
typedef void (*WlSendFn)(void *ctx, const uint8_t *buf, size_t n);

// One end of a link.
typedef struct WlLink {
    WlSendFn send;
    void    *ctx;
    uint32_t now;                // ms, as wl_link_tick last had it
    uint32_t lastHeard;          // a well-formed packet came
    uint32_t lastSent;
    int      heard;              // anything at all yet
    uint32_t timeout;            // ms of silence that lose the link

    // Outgoing. The reliable messages not yet acked are numbers base up to next, each in
    // out[seq % WL_WINDOW] with the time it is next due and how often it has been sent.
    uint16_t base, next;
    WlMsg    out[WL_WINDOW];
    uint32_t dueAt[WL_WINDOW];
    uint8_t  tries[WL_WINDOW];
    WlMsg    unrel[WL_UNREL_MAX];
    int      numUnrel;

    // Incoming. `expect` is the next number to deliver. Reliable messages that came early,
    // or found the inbox full, wait in held[seq % WL_WINDOW]; the inbox holds what is
    // ready to be read.
    uint16_t expect;
    WlMsg    held[WL_WINDOW];
    uint8_t  isHeld[WL_WINDOW];
    WlMsg    inbox[WL_INBOX];
    int      inHead, inCount;
    int      ackDue;             // a reliable message came: ack it

    // Counts for the log. `dropped` is unreliable messages that found the inbox full.
    uint32_t packetsIn, packetsOut, malformed, repeats, resends, dropped;
} WlLink;

void wl_link_init(WlLink *l, WlSendFn send, void *ctx, uint32_t now);

// Queues a message for the next tick. Returns 0 when it can't: too long, WL_WINDOW reliable
// ones still unacked, or the unreliable queue full. The caller must then try again itself.
int wl_link_send(WlLink *l, uint8_t type, const void *data, size_t n,
                 int reliable);

// Takes in a packet that came from the other console.
void wl_link_packet_in(WlLink *l, const uint8_t *buf, size_t n);

// Sets the time to `now` (ms) and sends what is due: new messages, resends, and an ack or a
// keepalive when there is nothing else.
void wl_link_tick(WlLink *l, uint32_t now);

// Takes the next message into *out; 0 when there is none.
int wl_link_recv(WlLink *l, WlMsg *out);

// The same but leaves it in the inbox, so a reader can leave a message meant for another
// reader (netstep.c leaves the lobby's after a race).
int wl_link_peek(const WlLink *l, WlMsg *out);

// Whether anything has been heard, and within the link's timeout.
int wl_link_alive(const WlLink *l);

// Changes how long a silence loses the link; 0 is WL_TIMEOUT_MS. netrace.c raises it while
// the consoles load a track, as their loops stop for seconds.
void wl_link_set_timeout(WlLink *l, uint32_t ms);

// How many reliable messages are not yet acked.
int wl_link_unacked(const WlLink *l);

#endif
