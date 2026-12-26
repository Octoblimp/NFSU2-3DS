/*
 * vp6_display.h -- the software movie player: ea_demux and the vendored VP6 decoder,
 * with each frame put into a GPU texture for citro2d to draw. The hardware player is
 * mvd_player.c; movie.c picks between them.
 */
#ifndef VP6_DISPLAY_H
#define VP6_DISPLAY_H

#include <3ds.h>
#include <citro2d.h>
#include <stdbool.h>
#include "vp6_api.h"
#include "ea_demux.h"

typedef struct Vp6Player {
    EaDemuxer       demux;
    AVCodecContext  ctx;
    AVFrame        *frame;

    int      vid_w, vid_h;   /* displayed frame size: after downscaleDiv on the CPU
                                path, the full decoded size under Y2R */
    int      tex_w, tex_h;   /* power-of-2 texture size the frame is tiled into */
    int      downscaleDiv;   /* 2 or 4; CPU colour path only, see vp6_player_open() */

    /* Colour conversion on the y2r:u block instead of the CPU. When set, each frame goes
     * from the decoder's YUV planes straight into tex[] (RGB565, already tiled) by DMA,
     * and tiled_rgba[] is never allocated. Decided at open (service reachable) and
     * confirmed at the first frame (size within Y2R's limits). */
    bool     y2r;
    Handle   y2rEvent;       /* transfer-end event; owned by the service */
    unsigned y2rFrames, y2rFails;
    u64      y2rTicksTotal, y2rTicksMax;   /* system ticks, for the close log */

    /* Two of everything, so the worker thread can prepare the next frame in one buffer
     * while the GPU reads the other. With no worker (threaded == false) only buffer 0
     * is used and vp6_player_advance() decodes on the spot. tiled_rgba[] belongs to the
     * CPU colour path; dispBuf and workBuf index tex[] on both paths. */
    uint8_t *tiled_rgba[2];
    int      dispBuf;        /* index being drawn */
    int      workBuf;        /* index the worker is decoding into (threaded only) */

    Thread     decodeThread;
    LightEvent evStart;      /* main -> worker: "decode a frame into workBuf" */
    LightEvent evDone;       /* worker -> main: that decode finished */
    bool       threaded;
    bool       pipelineStarted;
    volatile bool decodeOk;         /* result of the worker's last decode */
    volatile bool decodeWroteFrame; /* false for duplicate/empty EA chunks */
    volatile bool decodeInFlight;   /* from request_decode() until evDone is waited on;
                                        close() must drain it before stopping the worker */
    volatile bool shouldStop;       /* tells the worker to exit at its next evStart */

    /* One texture per buffer, indexed the same way. Do not share a single one: it would
     * be rewritten every frame, possibly while a queued draw still samples it, which
     * corrupts the picture on longer clips. */
    C3D_Tex          tex[2];
    Tex3DS_SubTexture subtex[2];
    C2D_Image        image[2];
    bool             tex_ready;

    double fps;
    unsigned nb_frames;       /* from the container's header */
    unsigned frames_decoded;  /* duplicate chunks included */
} Vp6Player;

/* The CPU core for the decode workers of players opened afterward: 2 is the New 3DS's
 * extra core, -1 (the default) means no worker, decoding on the calling thread. Call it
 * once at startup. */
void vp6_set_decode_core(int coreId);

/* Whether players opened afterward may convert colour on the y2r:u block rather than the
 * CPU. Default true; movie.c clears it for HwVideo=0, so that setting is all-CPU. */
void vp6_set_hw_colour(bool enable);

/* Opens an EA movie (an MVhd/MV0K container, e.g. ealogo.vp6) and starts the decoder.
 * False if the file is missing or malformed or the decoder will not start.
 *
 * downscaleDiv, 2 or 4 (anything else counts as 2), divides each dimension of the
 * picture when the CPU converts the colour. VP6 itself always decodes at full size, so
 * this saves conversion time and texture memory only; 4 is for clips that fall behind
 * their audio at 2. Both dimensions must divide evenly by it. Ignored under Y2R, which
 * costs the CPU nothing per pixel: the frame stays full size and the GPU scales it. */
bool vp6_player_open(Vp6Player *p, const char *path, int downscaleDiv);

/* Moves to the next video frame and gets it into the texture to draw. Call it after
 * C3D_FrameBegin. False when the clip has ended or on a decode error. */
bool vp6_player_advance(Vp6Player *p);

/* Draws the current frame stretched over the boxW x boxH box with its top-left at (boxX,
 * boxY), as the PC's clips fill their .fng's Movie widget. Draws nothing until a frame
 * has been decoded. */
void vp6_player_draw(Vp6Player *p, float boxX, float boxY, float boxW, float boxH);

/* Stops the worker and frees everything. */
void vp6_player_close(Vp6Player *p);

#endif /* VP6_DISPLAY_H */
