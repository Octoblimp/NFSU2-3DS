#ifndef NFSU2_DBGLOG_H
#define NFSU2_DBGLOG_H

#include <stdarg.h>
#include <stdbool.h>

// sdmc:/nfsu2_debug.txt, the port's one debug log.
//
// Every writer in the port comes through here, from any thread. A call copies
// the line into a RAM ring and returns; one background thread owns the file
// and does every SD access. The game never waits on the card to log a line.
//
// The file is kept at a whole number of 2 MB steps from one run to the next and
// overwritten from the start, because growing a file can hold the card for
// seconds. What is past the end of this run's text is blank lines (spaces), not
// the old run.
//
// The log is off unless the config says DebugLogging=1. Lines logged before the
// config is read wait in the RAM ring; dbglog_start() then either opens the file
// and writes them, or drops them and every line after.

// Sets up the ring. Call first thing in main(); nothing reaches the card until
// dbglog_start().
void dbglog_init(void);

// Once the config is read: `on` opens the file and starts the writer (a line
// is written synchronously if the thread will not start); otherwise the queued
// lines are dropped and logging stops for the run. Only the first call counts.
void dbglog_start(bool on);

// False once logging has been turned off, so work done only for a log line can be
// skipped.
bool dbglog_on(void);

// Ticks the main thread has spent handing lines over since the last call, for
// the stutter report.
unsigned long long dbglog_take_ticks(void);

// `prefix` (may be NULL) + `msg` + '\n'.
void dbglog_line(const char* prefix, const char* msg);

// `prefix` (may be NULL) + the formatted text, with no newline added -- for
// writers whose format strings carry their own (the vp6 shim's).
void dbglog_vprintf(const char* prefix, const char* fmt, va_list ap);

// Raises the writer above the main thread, or puts it back. gpuwatch.c needs it
// for a stall report that has to reach the card while the main thread never
// yields.
void dbglog_urgent(bool on);

// Blocks until everything logged so far is on the card, or ~3 s pass.
void dbglog_flush(void);

// Flushes, stops the writer and closes the file.
void dbglog_exit(void);

#endif
