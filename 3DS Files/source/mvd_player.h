/*
 * mvd_player.h -- plays a boot/cutscene movie through the New 3DS's hardware
 * H.264 decoder (the `mvd:STD` service), sparing the CPU the VP6 decode.
 *
 * Input is <GameDir>/video/<name>.mvd, written by tools/fmv_mvd_pack.py from the
 * real MOVIES/<name>.vp6: the same frames as baseline H.264, with an index. The
 * decoder writes each frame as linear RGB565 and the GPU's transfer engine tiles
 * it into a texture.
 *
 * Decoding runs on its own thread (core 2), a few frames ahead of the screen;
 * the main thread only picks the newest frame that is due and queues its copy.
 *
 * mvd_player_open() refuses, and logs why, when the decoder or the file is not
 * there or no first frame comes out; the caller then plays the .vp6 (movie.c).
 * That is always so on an emulator: Azahar registers the service but has no
 * decoder behind it. Config HwVideoSelfTest=1 runs a test card through the same
 * slots, thread and transfer instead.
 */
#ifndef MVD_PLAYER_H
#define MVD_PLAYER_H

#include <3ds.h>
#include <citro2d.h>
#include <stdbool.h>
#include <stdio.h>

/* Decoder output buffers: one being decoded, one being copied to the
 * texture, the rest decoded ahead. */
#define MVD_SLOTS 4

typedef struct MvdPlayer {
    FILE    *f;
    u32     *index;          /* frameCount x {file offset, size} */
    u32      frameCount;
    u32      maxAu;          /* largest access unit (one frame's data), bytes */
    u32      nextAu;         /* next access unit to feed the decoder */

    u16      codedW, codedH; /* decoder output == texture size, powers of two */
    u16      picX, picY, picW, picH; /* the real picture inside it */
    u8       levelIdc;

    u8      *packet;         /* linear: one access unit, read straight from SD */
    u8      *out[MVD_SLOTS]; /* linear: decoder output, codedW x codedH RGB565 */
    MVDSTD_Config cfg[MVD_SLOTS]; /* one per output buffer */
    bool     mvdOpen;        /* mvdstdInit() succeeded, mvdstdExit() owed */
    bool     selfTest;       /* synthetic frames instead of MVD -- see .c */
    bool     first;          /* next access unit is the clip's first */
    bool     skip;           /* last feed already produced its frame: drain
                                any pending output before feeding more */

    /* Slots, shared with the decode thread under 'lock'. */
    u8       slotState[MVD_SLOTS]; /* SLOT_* in the .c */
    u32      slotFrame[MVD_SLOTS]; /* the frame number each one holds */
    u32      produced;       /* frames decoded so far (the next one's number) */
    bool     ended;          /* the thread has stopped: end of clip or error */
    bool     failed;         /* ... because of a decoder error */
    volatile bool stop;      /* close asked the thread to stop */
    LightLock      lock;
    LightSemaphore freeSlots; /* wakes the decode thread */
    Thread   thread;         /* NULL: decoded on the main thread instead */

    /* Two, so the one on screen is never the one being written. */
    C3D_Tex           tex[2];
    Tex3DS_SubTexture subtex;
    C2D_Image         image[2];
    int      dispTex;        /* the one on screen */
    bool     tex_ready;

    double   fps;
    unsigned nb_frames;      /* the clip's length */
    unsigned frames_decoded; /* number of the frame on screen + 1, as
                                Vp6Player.frames_decoded */

    /* diagnostics, logged at close */
    u32      statFed, statNoOutput, statDrained, statRenderSpins;
    u32      statShown, statDropped, statStarved;
    u64      statDecodeTicks, statMaxDecodeTicks;
} MvdPlayer;

/* Opens the clip and decodes its first frame. False (with the reason in the
 * log) when it cannot be played in hardware; p is then empty. */
bool mvd_player_open(MvdPlayer *p, const char *path, bool selfTest);

/* Shows the newest decoded frame numbered below frames_decoded + count (the
 * frames it passes over are dropped, never transferred). Call between
 * C3D_FrameBegin() and the draw. false = the clip is over. */
bool mvd_player_advance(MvdPlayer *p, unsigned count);

/* Stretches the current frame over the box, top-left at (boxX, boxY). */
void mvd_player_draw(MvdPlayer *p, float boxX, float boxY, float boxW, float boxH);

void mvd_player_close(MvdPlayer *p);

#endif /* MVD_PLAYER_H */
