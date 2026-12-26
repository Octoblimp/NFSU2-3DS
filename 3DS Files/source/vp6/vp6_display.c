/*
 * vp6_display.c -- plays an EA VP6 movie on the GPU: demux, decode, colour
 * conversion, texture. See vp6_display.h.
 *
 * The PICA200 samples textures stored as 8x8 tiles (3dbrew.org, "Texture
 * Format"). Tiles are row-major, top row of the image first, and the 64 texels
 * in a tile are in Z-order (Morton), the low bits of x and y interleaved:
 *   index = x0 | (y0<<1) | (x1<<2) | (y1<<3) | (x2<<4) | (y2<<5)
 * (x0/x1/x2 = bits 0/1/2 of x, y0/y1/y2 = bits 0/1/2 of y).
 *
 * C3D_TexUpload() does not tile a linear source, so the swizzle here is required.
 * A wrong bit order shows as fine blocky corruption, and a round trip through the
 * same formula cannot catch it: check changes on the console.
 */
#include "vp6_display.h"
#include "../dbglog.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

/* Through dbglog.c like every other writer: it is safe from any thread,
 * which matters here because the decode worker logs too. */
static void perflog(const char *msg) {
    dbglog_line("[vp6-thread] ", msg);
}

/* Set by main.c via vp6_set_decode_core() before any players are opened. */
static int g_decode_core_id = -1;

void vp6_set_decode_core(int coreId) {
    g_decode_core_id = coreId;
    char b[64];
    snprintf(b, sizeof(b), "decode core set to %d", coreId);
    perflog(b);
}

/* Whether players may use the y2r:u hardware for colour; see vp6_set_hw_colour(). */
static bool g_hw_colour = true;

void vp6_set_hw_colour(bool enable) {
    g_hw_colour = enable;
}

#define VP6_DECODE_THREAD_STACK_SIZE (64 * 1024)
#define VP6_DECODE_THREAD_PRIO 0x30

/* AVCodecContext.execute2 for the decoder: runs the jobs one after another. */
static int execute2_single_thread(AVCodecContext *avctx,
                                   int (*func)(AVCodecContext *c2, void *arg, int jobnr, int threadnr),
                                   void *arg, int *ret, int count) {
    for (int i = 0; i < count; i++) {
        int r = func(avctx, arg, i, 0);
        if (ret) ret[i] = r;
    }
    return 0;
}

/* The next power of two strictly above v, at least 8. Never v itself, so a frame
 * always has padding above it in its texture for the bilinear filter; without it a
 * 512-line clip showed a noise band along its top edge. */
static int next_pow2(int v) {
    int p = 1;
    while (p <= v) p <<= 1;
    return p < 8 ? 8 : p;
}

/* Lookup-table clamp: a branch-per-pixel clamp is branch-predictor-unfriendly
 * on the 3DS's simple in-order ARM11 core, and this runs 3x per pixel every
 * frame. Covers the full range r/g/b can reach (Y in [0,255] plus/minus a
 * chroma contribution of up to ~230). */
static uint8_t g_clip_lut[768];
static bool g_clip_lut_ready = false;

static void init_clip_lut(void) {
    if (g_clip_lut_ready)
        return;
    for (int i = 0; i < 768; i++) {
        int v = i - 256;
        g_clip_lut[i] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
    }
    g_clip_lut_ready = true;
}

static inline uint8_t clip_u8(int v) {
    int idx = v + 256;
    if (idx < 0) idx = 0;
    else if (idx > 767) idx = 767;
    return g_clip_lut[idx];
}

/* BT.601 YUV -> RGB factors in 16.16 fixed point. The ARM11 is very slow at double
 * precision, and this runs for every pixel of every frame. */
#define FP_SHIFT 16
#define FP_R_V   91881   /* round(1.402    * 65536) */
#define FP_G_U   22554   /* round(0.344136 * 65536) */
#define FP_G_V   46802   /* round(0.714136 * 65536) */
#define FP_B_U  116130   /* round(1.772    * 65536) */

/* The CPU colour path: YUV420P -> RGBA8 and the 8x8-tile swizzle in one pass, so each
 * pixel is written only once.
 *
 * out_w/out_h are the decoded size divided by `div` (2 or 4), sampled nearest-neighbour
 * at the source's (px*div, py*div). Chroma is already half the luma's resolution, so it
 * is stepped by div/2. */
static void yuv420p_to_tiled_rgba(const AVFrame *f, int out_w, int out_h, int div,
                                   uint8_t *tiled, int tex_w, int tex_h) {
    int chromaStep = div / 2;
    const uint8_t *y_plane = f->data[0];
    /* Plain BT.601 with data[1] = U and data[2] = V, as ffmpeg has them. Do not swap
     * or negate the chroma to fix a tint: these planes match ffmpeg's own decode. */
    const uint8_t *u_plane = f->data[1];
    const uint8_t *v_plane = f->data[2];
    int y_stride = f->linesize[0];
    int u_stride = f->linesize[1];
    int v_stride = f->linesize[2];
    int blocks_x = tex_w >> 3;

    /* No clear here: the loop overwrites the whole frame area every time, and the
     * padding around it is cleared once, when the buffer is allocated. */

    for (int py = 0; py < out_h; py++) {
        const uint8_t *yrow = y_plane + (py * div) * y_stride;
        const uint8_t *urow = u_plane + (py * chromaStep) * u_stride;
        const uint8_t *vrow = v_plane + (py * chromaStep) * v_stride;
        int ty_block = py >> 3, ly = py & 7;

        for (int px = 0; px < out_w; px++) {
            int U = urow[px * chromaStep] - 128;
            int V = vrow[px * chromaStep] - 128;
            int dr = (FP_R_V * V) >> FP_SHIFT;
            int dg = -((FP_G_U * U + FP_G_V * V) >> FP_SHIFT);
            int db = (FP_B_U * U) >> FP_SHIFT;
            int Y = yrow[px * div];

            int tx_block = px >> 3, lx = px & 7;
            int local = (lx & 1) | ((ly & 1) << 1) | (((lx >> 1) & 1) << 2) |
                        (((ly >> 1) & 1) << 3) | (((lx >> 2) & 1) << 4) | (((ly >> 2) & 1) << 5);
            uint8_t *dest = tiled + ((size_t)(ty_block * blocks_x + tx_block) * 64 + local) * 4;
            /* GPU_RGBA8 names the 32-bit word from its top byte down, so in memory
             * the bytes are A, B, G, R. */
            dest[0] = 255;
            dest[1] = clip_u8(Y + db);
            dest[2] = clip_u8(Y + dg);
            dest[3] = clip_u8(Y + dr);
        }
    }
}

/* Hardware colour conversion on the y2r:u block (on every 3DS model, and emulated by
 * Azahar). Y2R reads the decoder's three YUV420 planes by DMA and writes RGB565 in the
 * GPU's 8x8-tile layout straight into tex[]. That replaces yuv420p_to_tiled_rgba(), the
 * tiled_rgba[] buffers and C3D_TexUpload's copy, so only the VP6 bitstream decode is
 * left on the ARM11.
 *
 * COEFFICIENT_ITU_R_BT_601 is BT.601 with PC (full) range, the same formula
 * as the CPU path's FP_* constants (Y used as-is, R = Y + 1.402 V, ...), so
 * colours match the CPU path to within rounding. */
#define Y2R_TIMEOUT_NS 200000000LL /* a 768x512 frame takes a few ms */

static void y2r_log_fail(Vp6Player *p, const char *what, Result rc) {
    /* First failure only; vp6_player_close() logs the total. */
    if (p->y2rFails++ == 0) {
        char b[96];
        snprintf(b, sizeof(b), "y2r: %s failed (0x%08lX), keeping the previous frame", what, (unsigned long)rc);
        perflog(b);
    }
}

/* Converts p->frame into tex[buf] and waits for the DMA to land. Runs on the
 * thread that decoded the frame (the worker, after the first frame), which
 * sleeps on the transfer-end event while the hardware works. tex[buf] is
 * never the texture being drawn this frame -- see vp6_player_advance(). */
static bool y2r_convert(Vp6Player *p, int buf) {
    const AVFrame *f = p->frame;
    int w = p->vid_w, h = p->vid_h;
    u64 t0 = svcGetSystemTick();

    /* The decoder wrote these planes through the data cache, and Y2R reads
     * memory by DMA: push them out first. tex[] needs no maintenance here --
     * the CPU never touches it after ensure_texture()'s one clear+flush. */
    GSPGPU_FlushDataCache(f->data[0], (u32)f->linesize[0] * h);
    GSPGPU_FlushDataCache(f->data[1], (u32)f->linesize[1] * (h / 2));
    GSPGPU_FlushDataCache(f->data[2], (u32)f->linesize[2] * (h / 2));

    /* In: one plane line per transfer, with the gap stepping over the
     * decoder's edge border to the next line. Out: one tile row (8 lines)
     * per transfer, with the gap stepping over the texture's padding
     * columns, so each tile lands where a tex_w-wide texture keeps it. */
    Result rc = Y2RU_SetSendingY(f->data[0], (u32)w * h, w, f->linesize[0] - w);
    if (R_SUCCEEDED(rc))
        rc = Y2RU_SetSendingU(f->data[1], (u32)w * h / 4, w / 2, f->linesize[1] - w / 2);
    if (R_SUCCEEDED(rc))
        rc = Y2RU_SetSendingV(f->data[2], (u32)w * h / 4, w / 2, f->linesize[2] - w / 2);
    if (R_SUCCEEDED(rc))
        rc = Y2RU_SetReceiving(p->tex[buf].data, (u32)w * h * 2, w * 8 * 2, (p->tex_w - w) * 8 * 2);
    if (R_SUCCEEDED(rc))
        rc = Y2RU_StartConversion();
    if (R_FAILED(rc)) {
        y2r_log_fail(p, "setup", rc);
        return false;
    }

    rc = svcWaitSynchronization(p->y2rEvent, Y2R_TIMEOUT_NS);
    if (R_FAILED(rc) || rc == 0x09401BFE /* timed out */) {
        Y2RU_StopConversion();
        y2r_log_fail(p, "wait for transfer end", rc);
        return false;
    }
    /* libctru notes the event can fire before the last DMA unit lands with
     * small transfer units; ours are a whole tile row, but check anyway. */
    bool busy = true;
    for (int i = 0; i < 20 && R_SUCCEEDED(Y2RU_IsBusyConversion(&busy)) && busy; i++)
        svcSleepThread(500000);
    if (busy) {
        Y2RU_StopConversion();
        y2r_log_fail(p, "conversion still busy", 0);
        return false;
    }

    u64 dt = svcGetSystemTick() - t0;
    p->y2rFrames++;
    p->y2rTicksTotal += dt;
    if (dt > p->y2rTicksMax)
        p->y2rTicksMax = dt;
    return true;
}

/* Called once the first frame gives the decoded size. Y2R takes line widths
 * that are a multiple of 8 up to 1024, and 8x8-block output needs whole tile
 * rows; GPU textures stop at 1024 too. On success sets vid/tex sizes for the
 * full-size frame; on failure releases the service so the CPU path runs. */
static bool y2r_configure(Vp6Player *p) {
    char b[160];
    int w = p->ctx.width, h = p->ctx.height;
    if (w % 8 || h % 8 || w > 1024 || h > 1024) {
        snprintf(b, sizeof(b), "y2r: %dx%d is outside its limits, converting colour on the CPU", w, h);
        perflog(b);
        return false;
    }
    Y2RU_ConversionParams params = {
        .input_format = INPUT_YUV420_INDIV_8,
        .output_format = OUTPUT_RGB_16_565,
        .rotation = ROTATION_NONE,
        .block_alignment = BLOCK_8_BY_8,
        .input_line_width = (s16)w,
        .input_lines = (s16)h,
        .standard_coefficient = COEFFICIENT_ITU_R_BT_601,
        .alpha = 0xFF,
    };
    Result rc = Y2RU_SetConversionParams(&params);
    if (R_SUCCEEDED(rc))
        rc = Y2RU_SetTransferEndInterrupt(true);
    if (R_SUCCEEDED(rc))
        rc = Y2RU_GetTransferEndEvent(&p->y2rEvent);
    if (R_FAILED(rc)) {
        snprintf(b, sizeof(b), "y2r: configuring %dx%d failed (0x%08lX), converting colour on the CPU",
                 w, h, (unsigned long)rc);
        perflog(b);
        return false;
    }
    p->vid_w = w;
    p->vid_h = h;
    /* next_pow2() always pads, but a 1024 frame must still fit the GPU's 1024 limit.
     * The output gap is then at most 1024*8*2 bytes, inside Y2R's 32 KB unit+gap
     * ceiling. */
    p->tex_w = next_pow2(w) > 1024 ? 1024 : next_pow2(w);
    p->tex_h = next_pow2(h) > 1024 ? 1024 : next_pow2(h);
    snprintf(b, sizeof(b), "y2r: converting %dx%d into a %dx%d RGB565 texture in hardware",
             w, h, p->tex_w, p->tex_h);
    perflog(b);
    return true;
}

bool vp6_player_open(Vp6Player *p, const char *path, int downscaleDiv) {
    memset(p, 0, sizeof(*p));
    init_clip_lut();
    p->downscaleDiv = (downscaleDiv == 4) ? 4 : 2;

    if (!ea_demux_open(&p->demux, path))
        return false;

    p->fps = p->demux.fps;
    p->nb_frames = p->demux.nb_frames;

    p->ctx.priv_data = av_mallocz(sizeof(VP56Context));
    if (!p->ctx.priv_data) {
        ea_demux_close(&p->demux);
        return false;
    }
    p->ctx.codec_id = AV_CODEC_ID_VP6;
    static const AVCodecDesc vp6_codec_desc = { AV_CODEC_ID_VP6 };
    p->ctx.codec = &vp6_codec_desc;
    p->ctx.execute2 = execute2_single_thread;

    if (vp6_decode_init(&p->ctx) < 0) {
        av_free(p->ctx.priv_data);
        ea_demux_close(&p->demux);
        return false;
    }

    p->frame = av_frame_alloc();
    if (!p->frame) {
        vp6_decode_free(&p->ctx);
        av_free(p->ctx.priv_data);
        ea_demux_close(&p->demux);
        return false;
    }

    /* Connect to y2r:u now, so movie.c's open log already names the colour path;
     * y2r_configure() confirms it once the size is known. If the service is not
     * running this fails and the CPU path is used. y2r:u is not a dependency in
     * app.rsf, which says why. */
    if (g_hw_colour) {
        Result rc = y2rInit();
        p->y2r = R_SUCCEEDED(rc);
        if (!p->y2r) {
            char b[96];
            snprintf(b, sizeof(b), "y2r:u unavailable (0x%08lX), converting colour on the CPU", (unsigned long)rc);
            perflog(b);
        }
    }

    p->dispBuf = 0;
    p->workBuf = 0;
    /* The decode thread starts in the first vp6_player_advance(), once the first
     * frame has given the size and ensure_texture() has made the buffers. */
    p->threaded = false;
    p->pipelineStarted = false;
    p->decodeInFlight = false;
    p->shouldStop = false;

    return true;
}

/* CPU colour path: sizes the downscaled frame and allocates the tiled_rgba[]
 * buffers yuv420p_to_tiled_rgba() writes and C3D_TexUpload() reads. */
static bool cpu_configure(Vp6Player *p) {
    /* VP6 always decodes at full size, but the clips are drawn smaller than that on
     * the 400x240 top screen. Converting only every downscaleDiv-th pixel each way
     * cuts the conversion (the largest CPU cost after the decode) and the texture
     * upload by 4 or 16. The decoded size must divide evenly; the boot clips'
     * 768x512 does for both 2 and 4. */
    p->vid_w = p->ctx.width / p->downscaleDiv;
    p->vid_h = p->ctx.height / p->downscaleDiv;
    /* Always larger than the frame; see next_pow2(). */
    p->tex_w = next_pow2(p->vid_w);
    p->tex_h = next_pow2(p->vid_h);

    /* Linear heap, not malloc: C3D_TexUpload's source is read by its physical address,
     * and only the linear heap is physically contiguous. A malloc'd buffer shows
     * garbage bands or whole garbage frames. */
    size_t bufBytes = (size_t)p->tex_w * p->tex_h * 4;
    p->tiled_rgba[0] = (uint8_t *)linearMemAlign(bufBytes, 128);
    p->tiled_rgba[1] = (uint8_t *)linearMemAlign(bufBytes, 128);
    if (!p->tiled_rgba[0] || !p->tiled_rgba[1]) {
        linearFree(p->tiled_rgba[0]);
        linearFree(p->tiled_rgba[1]);
        p->tiled_rgba[0] = p->tiled_rgba[1] = NULL;
        return false;
    }
    /* Clears the padding outside the frame, once: the conversion never writes there. */
    memset(p->tiled_rgba[0], 0, bufBytes);
    memset(p->tiled_rgba[1], 0, bufBytes);
    return true;
}

static bool ensure_texture(Vp6Player *p) {
    if (p->tex_ready)
        return true;
    if (p->ctx.width <= 0 || p->ctx.height <= 0)
        return false;

    if (p->y2r && !y2r_configure(p)) {
        y2rExit();
        p->y2r = false;
    }
    if (!p->y2r && !cpu_configure(p))
        return false;

    for (int i = 0; i < 2; i++) {
        if (!C3D_TexInit(&p->tex[i], (u16)p->tex_w, (u16)p->tex_h, p->y2r ? GPU_RGB565 : GPU_RGBA8))
            return false;
        if (p->y2r) {
            /* Y2R writes straight into tex[] and the padding outside the
             * frame stays as cleared here: black, for the bilinear filter to
             * blend at the frame's edges. Flushed so no dirty cache line from
             * this clear can later be evicted over what Y2R wrote by DMA. */
            size_t bytes = (size_t)p->tex_w * p->tex_h * 2;
            memset(p->tex[i].data, 0, bytes);
            GSPGPU_FlushDataCache(p->tex[i].data, (u32)bytes);
        }
        /* The clips are always drawn scaled, and nearest looks blocky. */
        C3D_TexSetFilter(&p->tex[i], GPU_LINEAR, GPU_LINEAR);
        C3D_TexSetWrap(&p->tex[i], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

        p->subtex[i].width  = (u16)p->vid_w;
        p->subtex[i].height = (u16)p->vid_h;
        p->subtex[i].left   = 0.0f;
        p->subtex[i].top    = 1.0f;
        p->subtex[i].right  = (float)p->vid_w / (float)p->tex_w;
        p->subtex[i].bottom = 1.0f - (float)p->vid_h / (float)p->tex_h;

        p->image[i].tex = &p->tex[i];
        p->image[i].subtex = &p->subtex[i];
    }

    p->tex_ready = true;
    return true;
}

/* Decodes the next video packet's VP6 bitstream into p->frame. It touches only the
 * demuxer, the codec and p->frame, never a buffer or anything the GPU sees, so it can
 * run on the worker, or before ensure_texture() for the first frame. False at the end
 * of the clip or on an error. *wroteFrame is false for a duplicate (empty) chunk, which
 * leaves nothing new to show. */
static bool decode_bitstream_frame(Vp6Player *p, bool *wroteFrame) {
    *wroteFrame = false;

    uint8_t *data = NULL;
    int size = 0;
    bool key = false;

    if (!ea_demux_read_video_packet(&p->demux, &data, &size, &key))
        return false;

    if (size == 0)
        return true; /* duplicate/empty chunk */

    AVPacket pkt = { .data = data, .size = size };
    int got_frame = 0;
    int ret = ff_vp56_decode_frame(&p->ctx, p->frame, &got_frame, &pkt);
    av_free(data);

    if (ret < 0 || !got_frame)
        return false;

    *wroteFrame = true;
    return true;
}

/* Turns the decoded p->frame into buffer `buf`'s pixels: by DMA straight
 * into tex[buf] under Y2R, else into tiled_rgba[buf] on the CPU (for
 * upload_frame() to upload). Returns false only if Y2R failed. */
static bool convert_frame(Vp6Player *p, int buf) {
    if (p->y2r)
        return y2r_convert(p, buf);
    yuv420p_to_tiled_rgba(p->frame, p->vid_w, p->vid_h, p->downscaleDiv, p->tiled_rgba[buf], p->tex_w, p->tex_h);
    return true;
}

/* Main thread, after C3D_FrameBegin: makes buffer `buf` the drawable one.
 * Nothing to do under Y2R, which already wrote tex[buf] itself. */
static void upload_frame(Vp6Player *p, int buf) {
    if (p->y2r)
        return;
    GSPGPU_FlushDataCache(p->tiled_rgba[buf], (u32)p->tex_w * p->tex_h * 4);
    C3D_TexUpload(&p->tex[buf], p->tiled_rgba[buf]);
}

/* One whole frame: decodes it and, if it is a new one, converts it into buffer `buf`.
 * Safe on the worker thread, since `buf` is never the buffer being drawn. A failed Y2R
 * conversion reports no new frame, so the last one stays up. */
static bool decode_one_frame(Vp6Player *p, int buf, bool *wroteFrame) {
    if (!decode_bitstream_frame(p, wroteFrame))
        return false;
    if (*wroteFrame && !convert_frame(p, buf))
        *wroteFrame = false;
    return true;
}

/* The decode worker's thread body. Each evStart asks for one frame into p->workBuf and
 * evDone reports it finished, so the decoder runs exactly one frame ahead and needs no
 * queue. Pinned to g_decode_core_id, so it overlaps the main thread's work instead of
 * sharing its core. */
static void vp6_decode_worker(void *arg) {
    Vp6Player *p = (Vp6Player *)arg;
    for (;;) {
        LightEvent_Wait(&p->evStart);
        LightEvent_Clear(&p->evStart);
        if (p->shouldStop)
            return;

        bool wroteFrame = false;
        bool ok = decode_one_frame(p, p->workBuf, &wroteFrame);
        p->decodeOk = ok;
        p->decodeWroteFrame = wroteFrame;
        LightEvent_Signal(&p->evDone);
    }
}

/* Starts the worker. False if the thread could not be made; decoding is then
 * synchronous. */
static bool start_decode_thread(Vp6Player *p) {
    LightEvent_Init(&p->evStart, RESET_ONESHOT);
    LightEvent_Init(&p->evDone, RESET_ONESHOT);
    p->shouldStop = false;

    p->decodeThread = threadCreate(vp6_decode_worker, p, VP6_DECODE_THREAD_STACK_SIZE,
                                    VP6_DECODE_THREAD_PRIO, g_decode_core_id, false);
    if (!p->decodeThread) {
        char b[128];
        snprintf(b, sizeof(b), "threadCreate for decode worker on core %d FAILED, falling back to synchronous decode", g_decode_core_id);
        perflog(b);
        return false;
    }

    char b[64];
    snprintf(b, sizeof(b), "decode worker thread started on core %d", g_decode_core_id);
    perflog(b);
    return true;
}

/* Starts the worker on p->workBuf. Wait on p->evDone before reading decodeOk or
 * decodeWroteFrame, or touching that buffer. */
static void request_decode(Vp6Player *p) {
    p->decodeInFlight = true;
    LightEvent_Signal(&p->evStart);
}

bool vp6_player_advance(Vp6Player *p) {
    if (!p->pipelineStarted) {
        p->pipelineStarted = true;

        /* The first frame is always decoded here, on the calling thread: the bitstream
         * gives the size, and until ensure_texture() has used it there are no buffers
         * for a worker to write into. */
        bool wroteFrame = false;
        p->dispBuf = 0;
        p->workBuf = 0;
        if (!decode_bitstream_frame(p, &wroteFrame))
            return false;
        if (!wroteFrame) {
            /* A duplicate chunk before any real frame: nothing to show yet, so try
             * again on the next call. */
            p->pipelineStarted = false;
            p->frames_decoded++;
            return true;
        }

        if (!ensure_texture(p))
            return false;

        convert_frame(p, 0);
        upload_frame(p, 0);
        p->frames_decoded++;

        if (g_decode_core_id >= 0)
            p->threaded = start_decode_thread(p);

        if (p->threaded) {
            /* Decode the second frame into buffer 1 while this one is shown. */
            p->workBuf = 1;
            request_decode(p);
        }
        return true;
    }

    if (!p->threaded) {
        /* No worker: decode straight into the displayed buffer. */
        bool wroteFrame = false;
        if (!decode_one_frame(p, p->dispBuf, &wroteFrame))
            return false;
        if (wroteFrame)
            upload_frame(p, p->dispBuf);
        p->frames_decoded++;
        return true;
    }

    /* The worker has been decoding p->workBuf since the last call. Take its result, then
     * start it on the next frame while this one is shown. */
    LightEvent_Wait(&p->evDone);
    LightEvent_Clear(&p->evDone);
    p->decodeInFlight = false;

    if (!p->decodeOk)
        return false;

    if (p->decodeWroteFrame) {
        upload_frame(p, p->workBuf);
        p->dispBuf = p->workBuf;
        p->workBuf = 1 - p->dispBuf;
    }
    /* Otherwise it was a duplicate chunk: dispBuf stays up, and workBuf, which was not
     * written, is used again. */

    p->frames_decoded++;
    request_decode(p);
    return true;
}

void vp6_player_draw(Vp6Player *p, float boxX, float boxY, float boxW, float boxH) {
    if (!p->tex_ready)
        return;
    C2D_DrawImageAt(p->image[p->dispBuf], boxX, boxY, 0.5f, NULL,
                    boxW / (float)p->vid_w, boxH / (float)p->vid_h);
}

void vp6_player_close(Vp6Player *p) {
    if (p->threaded) {
        /* A decode is normally in flight. Let it finish before stopping the worker, so
         * p->frame and p->ctx are not freed under it, then wake it with shouldStop
         * set. */
        if (p->decodeInFlight) {
            LightEvent_Wait(&p->evDone);
            p->decodeInFlight = false;
        }
        p->shouldStop = true;
        LightEvent_Signal(&p->evStart);
        threadJoin(p->decodeThread, U64_MAX);
        threadFree(p->decodeThread);
        p->threaded = false;
    }

    /* After the join: the worker is the one issuing Y2R conversions. */
    if (p->y2r) {
        double tickMs = SYSCLOCK_ARM11 / 1000.0;
        char b[200];
        snprintf(b, sizeof(b), "y2r: %u frames, %.2f ms avg / %.2f ms max per frame "
                 "(cache flush + hardware convert, decode thread asleep during the convert), %u failed",
                 p->y2rFrames, p->y2rFrames ? p->y2rTicksTotal / tickMs / p->y2rFrames : 0.0,
                 p->y2rTicksMax / tickMs, p->y2rFails);
        perflog(b);
        y2rExit();
    }

    if (p->tex_ready) {
        C3D_TexDelete(&p->tex[0]);
        C3D_TexDelete(&p->tex[1]);
    }
    linearFree(p->tiled_rgba[0]);
    linearFree(p->tiled_rgba[1]);
    if (p->frame)
        av_frame_free(&p->frame);
    if (p->ctx.priv_data) {
        vp6_decode_free(&p->ctx);
        av_free(p->ctx.priv_data);
    }
    ea_demux_close(&p->demux);
    memset(p, 0, sizeof(*p));
}
