// A watchdog over the main loop and citro3d's GX queue, and a trace that finds
// what the GPU hangs on. A GPU hang on a real 3DS can take the music and the log
// with it, and emulators do not reproduce it, so both are built to get the
// evidence onto the card first.
//
//   - The watchdog thread runs above the main thread's priority, looks four times
//     a second and only reads memory. If GX queue commands are out with no
//     progress for a second, it logs the commands in flight (kind, addresses, the
//     stage that queued a command list). If there is no frame for five seconds
//     with the queue idle, it logs the stage the main thread last named. It raises
//     the log writer's priority so the line gets past a main thread that never
//     yields, and stays quiet while the app is suspended.
//   - The trace: in a traced frame each gpuwatch_trace() puts its line on the
//     card before the GPU sees a command of what it names, then waits for the GPU
//     to finish it. Whatever the GPU dies on is the log's last line.
#pragma once

#include <3ds.h>

// After C3D_Init(); before C3D_Fini().
void gpuwatch_start(void);
void gpuwatch_stop(void);

// The main loop's heartbeat: once a frame, the loading screen's frames too.
void gpuwatch_frame(void);

// Where the main thread is, for a stall report: a string literal, kept until
// the next call.
void gpuwatch_stage(const char* stage);

// Names the command lists queued since the last call after the current
// stage. Call right after a C3D_FrameSplit() or a C3D_FrameEnd().
void gpuwatch_mark_queue(void);

// A traced frame, from begin to end: `kick` hands the GPU what has been
// recorded so far (world_gpu_kick()), `frame` numbers the lines.
void gpuwatch_trace_begin(void (*kick)(void), int frame);
void gpuwatch_trace_end(void);
bool gpuwatch_tracing(void);
// The traced frame's number, 1 to 3; 0 outside one.
int gpuwatch_trace_frame(void);

// In a traced frame: `what` names the work recorded since the last call. Its
// line goes on the card, then the kick, then up to a second's wait for the
// GPU, and the time it took or that it never finished. Nothing outside one.
void gpuwatch_trace(const char* what);

// The same in two halves, for work the caller submits itself (the present's
// C3D_FrameEnd()): the line before, the wait after.
void gpuwatch_trace_say(const char* what);
void gpuwatch_trace_wait(const char* what);
