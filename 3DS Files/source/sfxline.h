// Small envelope helpers for the sound code: an eased line, a chain of lines and a
// running average. enginectl.c and carsfx.c step them once a frame with the frame's dt.
#pragma once

// A value eased from `start` to `end` over `dur` seconds (cInterpLine: ctor 0x800850CC,
// Initialize 0x80085128, Update 0x800851F0 and 0x800851A4).
typedef struct {
	float elapsed;  // +0x00
	float dur;      // +0x04
	float start;    // +0x08
	float end;      // +0x0C
	int   curve;    // +0x10, see ease()
	float cur;      // +0x14, the value now
	int   done;     // +0x18, 1 once it has reached `end`
} InterpLine;

// Up to five such lines run back to back (cPathLine: Initialize 0x80084CEC, ClearStages
// 0x80084D50, AddStage 0x80084DA8, Update 0x80084E9C).
typedef struct {
	float elapsed;   // [0x00]
	float dur[6];    // [0x01]
	float start[6];  // [0x07]
	float end[6];    // [0x0D]
	int   link[6];   // [0x13] start where the last stage ended; AddStage clears it, nothing sets it
	int   curve[6];  // [0x19]
	int   count;     // [0x1F] stages added
	int   stage;     // [0x20] the one running
	float cur;       // [0x21] +0x84, the value now
	int   done;      // [0x22] +0x88, 1 after the last stage
} PathLine;

// The mean of the last `size` values (Average: ctor 0x801A5494, Record 0x801A571C, Flush
// 0x801A5834, Recalculate 0x801A5680).
#define AVERAGE_MAX 15
typedef struct {
	int   size;     // +0x01
	int   count;    // +0x02
	int   idx;      // +0x03, the slot to write next
	float sum;      // +0x08
	float avg;      // +0x0C
	// +0x14. Retail allocates anything over 5 values; the port keeps up to 15 in place.
	float data[AVERAGE_MAX];
} Average;

// The value `e` seconds into a line of `d` seconds from a to b. Curve 2 eases in, 3 eases
// out, 6 follows a mix map shape, anything else is straight.
float ease(int curve, float e, float d, float a, float b);
// Makes a finished line resting at 0.
void lineIdle(InterpLine* l);
// Starts a line from a to b over `ms`. Curve 1 holds a until the end, then jumps to b.
void lineInit(InterpLine* l, float a, float b, int ms, int curve);
void lineUpdate(InterpLine* l, float dt);
// Like lineUpdate, but the end moves to `target`; once finished it stays on the target.
void lineTrack(InterpLine* l, float dt, float target);
// pathClear empties a path; pathAdd adds a stage (a sixth is ignored); pathInit starts one
// over with a single straight stage.
void pathClear(PathLine* p);
void pathAdd(PathLine* p, float a, float b, int ms, int curve);
void pathInit(PathLine* p, float a, float b, int ms);
void pathUpdate(PathLine* p, float dt);
// avgInit sets the length (1..15), avgRecord adds a value, avgFlush fills it with one,
// avgRecalc re-adds the sum so that rounding errors don't build up.
void avgInit(Average* a, int size);
void avgRecord(Average* a, float v);
void avgFlush(Average* a, float v);
void avgRecalc(Average* a);
