/*
 * video_looper.h — Video buffer looper for wavehaze
 *
 * Records webcam frames into a ring buffer, loops segments on clock,
 * and provides tiled frame output as GL textures.
 *
 * Features:
 *   - Record/loop arbitrary segments of webcam video
 *   - BPM-synced or freerunning loop playback
 *   - Tiled output (NxM grid of loop instances at different phases)
 *   - External clock sync via WHIP beat_phase or manual BPM
 *
 * Usage:
 *   VidLoop vl = {0};
 *   vidloop_init(&vl, 640, 480, 300);  // 300 frames @ 30fps = 10 seconds
 *
 *   // In render loop:
 *   vidloop_push_frame(&vl, webcam_rgba, w, h);
 *
 *   // Start looping the last 2 seconds:
 *   vidloop_set_loop(&vl, vl.write_pos - 60, 60);
 *
 *   // Get current playback frame (clock-synced):
 *   uint8_t *frame = vidloop_get_frame(&vl, beat_phase, bpm);
 *
 *   // Tiled: get frame for tile (col,row) in a 2x2 grid:
 *   uint8_t *tile = vidloop_get_tile_frame(&vl, col, row, 2, 2, beat_phase, bpm);
 */

#ifndef VIDEO_LOOPER_H
#define VIDEO_LOOPER_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* ── Constants ──────────────────────────────────────────── */

#define VIDLOOP_MAX_FRAMES  600   /* 10s at 60fps or 20s at 30fps */
#define VIDLOOP_MAX_TILES   16    /* max 4x4 grid */

/* ── Loop modes ─────────────────────────────────────────── */

#define VLOOP_FREE     0   /* freerunning at capture framerate */
#define VLOOP_BPM      1   /* synced to BPM (1 loop = N beats) */
#define VLOOP_PHASE    2   /* synced to external beat_phase 0..1 */

/* ── Tile phase offsets ─────────────────────────────────── */

typedef struct {
    float phase_offset;    /* 0..1, shifts loop start for this tile */
    float speed;           /* playback speed multiplier (1.0 = normal) */
    int   reverse;         /* 1 = play backwards */
    int   active;          /* 0 = show live, 1 = show loop */
} TileConfig;

/* ── Main context ───────────────────────────────────────── */

typedef struct {
    /* Frame buffer */
    uint8_t    **frames;          /* array of RGBA frame pointers */
    int          frame_count;     /* allocated frame slots */
    int          frame_w;
    int          frame_h;
    int          frame_stride;    /* w * 4 bytes */

    /* Ring write state */
    int          write_pos;       /* next write position */
    int          total_written;   /* total frames ever written */

    /* Loop region */
    int          loop_start;      /* frame index where loop begins */
    int          loop_len;        /* number of frames in loop */
    int          loop_active;     /* 0 = passthrough, 1 = looping */

    /* Clock */
    int          mode;            /* VLOOP_FREE / VLOOP_BPM / VLOOP_PHASE */
    float        bpm;             /* target BPM for VLOOP_BPM mode */
    int          beats_per_loop;  /* how many beats = 1 loop cycle */
    float        internal_phase;  /* 0..1 freerunning phase */
    float        fps;             /* capture fps estimate */

    /* Tiles */
    TileConfig   tiles[VIDLOOP_MAX_TILES];
    int          tile_cols;
    int          tile_rows;

    /* Composite output (tiled frame) */
    uint8_t     *composite;       /* assembled tiled RGBA output */
    int          comp_w;
    int          comp_h;

    int          initialized;
} VidLoop;

/* ── Init / destroy ─────────────────────────────────────── */

static inline int vidloop_init(VidLoop *vl, int w, int h, int max_frames)
{
    memset(vl, 0, sizeof(*vl));
    if (max_frames > VIDLOOP_MAX_FRAMES) max_frames = VIDLOOP_MAX_FRAMES;

    vl->frame_w = w;
    vl->frame_h = h;
    vl->frame_stride = w * 4;
    vl->frame_count = max_frames;
    vl->fps = 30.0f;
    vl->bpm = 120.0f;
    vl->beats_per_loop = 4;
    vl->tile_cols = 1;
    vl->tile_rows = 1;

    /* Allocate frame pointers */
    vl->frames = (uint8_t **)calloc(max_frames, sizeof(uint8_t *));
    if (!vl->frames) return -1;

    /* Allocate each frame buffer */
    int frame_bytes = w * h * 4;
    for (int i = 0; i < max_frames; i++) {
        vl->frames[i] = (uint8_t *)calloc(1, frame_bytes);
        if (!vl->frames[i]) return -1;
    }

    /* Default: all tiles active at different phase offsets */
    for (int i = 0; i < VIDLOOP_MAX_TILES; i++) {
        vl->tiles[i].phase_offset = 0;
        vl->tiles[i].speed = 1.0f;
        vl->tiles[i].reverse = 0;
        vl->tiles[i].active = 1;
    }

    vl->initialized = 1;
    return 0;
}

static inline void vidloop_destroy(VidLoop *vl)
{
    if (vl->frames) {
        for (int i = 0; i < vl->frame_count; i++)
            free(vl->frames[i]);
        free(vl->frames);
    }
    if (vl->composite) free(vl->composite);
    memset(vl, 0, sizeof(*vl));
}

/* ── Push a captured frame ──────────────────────────────── */

static inline void vidloop_push_frame(VidLoop *vl, const uint8_t *rgba, int w, int h)
{
    if (!vl->initialized || !rgba) return;

    int dst_bytes = vl->frame_w * vl->frame_h * 4;
    uint8_t *dst = vl->frames[vl->write_pos % vl->frame_count];

    if (w == vl->frame_w && h == vl->frame_h) {
        memcpy(dst, rgba, dst_bytes);
    } else {
        /* Simple nearest-neighbor resize */
        for (int y = 0; y < vl->frame_h; y++) {
            int sy = y * h / vl->frame_h;
            for (int x = 0; x < vl->frame_w; x++) {
                int sx = x * w / vl->frame_w;
                int si = (sy * w + sx) * 4;
                int di = (y * vl->frame_w + x) * 4;
                dst[di]     = rgba[si];
                dst[di + 1] = rgba[si + 1];
                dst[di + 2] = rgba[si + 2];
                dst[di + 3] = rgba[si + 3];
            }
        }
    }

    vl->write_pos = (vl->write_pos + 1) % vl->frame_count;
    vl->total_written++;
}

/* ── Set loop region ────────────────────────────────────── */

static inline void vidloop_set_loop(VidLoop *vl, int start, int len)
{
    if (len <= 0 || len > vl->frame_count) return;
    if (start < 0) start = 0;

    vl->loop_start = start % vl->frame_count;
    vl->loop_len = len;
    vl->loop_active = 1;
    vl->internal_phase = 0;
}

/* Loop last N frames */
static inline void vidloop_loop_last(VidLoop *vl, int n_frames)
{
    if (n_frames <= 0) n_frames = 1;
    if (n_frames > vl->frame_count) n_frames = vl->frame_count;
    if (n_frames > vl->total_written) n_frames = vl->total_written;

    int start = (vl->write_pos - n_frames + vl->frame_count) % vl->frame_count;
    vidloop_set_loop(vl, start, n_frames);
}

static inline void vidloop_stop_loop(VidLoop *vl)
{
    vl->loop_active = 0;
}

/* ── Get a single frame at a given phase ────────────────── */

static inline uint8_t *vidloop_get_frame_at_phase(VidLoop *vl, float phase, int tile_idx)
{
    if (!vl->initialized || !vl->loop_active || vl->loop_len <= 0)
        return NULL;

    TileConfig *tc = &vl->tiles[tile_idx < VIDLOOP_MAX_TILES ? tile_idx : 0];

    /* Apply tile's phase offset and speed */
    float p = phase * tc->speed + tc->phase_offset;
    p = p - floorf(p);  /* wrap to 0..1 */

    if (tc->reverse) p = 1.0f - p;

    /* Map phase to frame index within loop */
    int frame_offset = (int)(p * vl->loop_len) % vl->loop_len;
    int idx = (vl->loop_start + frame_offset) % vl->frame_count;

    return vl->frames[idx];
}

/* ── Get current playback frame (clock-aware) ───────────── */

static inline uint8_t *vidloop_get_frame(VidLoop *vl, float beat_phase, float bpm, float dt)
{
    if (!vl->initialized) return NULL;

    /* If not looping, return the most recent captured frame */
    if (!vl->loop_active) {
        int latest = (vl->write_pos - 1 + vl->frame_count) % vl->frame_count;
        return vl->frames[latest];
    }

    float phase;
    switch (vl->mode) {
    case VLOOP_PHASE:
        /* Direct external beat phase */
        phase = beat_phase;
        break;

    case VLOOP_BPM:
        /* Compute phase from BPM: one loop = beats_per_loop beats */
        {
            float beat_dur = 60.0f / (bpm > 0 ? bpm : 120.0f);
            float loop_dur = beat_dur * vl->beats_per_loop;
            vl->internal_phase += dt / loop_dur;
            vl->internal_phase -= floorf(vl->internal_phase);
            phase = vl->internal_phase;
        }
        break;

    default: /* VLOOP_FREE */
        /* Freerunning at captured fps */
        {
            float loop_dur = vl->loop_len / (vl->fps > 0 ? vl->fps : 30.0f);
            vl->internal_phase += dt / loop_dur;
            vl->internal_phase -= floorf(vl->internal_phase);
            phase = vl->internal_phase;
        }
        break;
    }

    return vidloop_get_frame_at_phase(vl, phase, 0);
}

/* ── Configure tiling ───────────────────────────────────── */

static inline void vidloop_set_tiles(VidLoop *vl, int cols, int rows)
{
    if (cols < 1) cols = 1;
    if (rows < 1) rows = 1;
    if (cols * rows > VIDLOOP_MAX_TILES) return;

    vl->tile_cols = cols;
    vl->tile_rows = rows;

    /* Auto-distribute phase offsets across tiles */
    int n = cols * rows;
    for (int i = 0; i < n; i++) {
        vl->tiles[i].phase_offset = (float)i / (float)n;
        vl->tiles[i].speed = 1.0f;
        vl->tiles[i].reverse = (i % 2);  /* alternate reverse */
        vl->tiles[i].active = 1;
    }
}

/* ── Build composite tiled frame ────────────────────────── */

/*
 * Assembles a tiled output texture: NxM grid of loop frames,
 * each at a different phase offset. Output is RGBA, same total
 * resolution as a single frame.
 *
 * Returns pointer to composite buffer (valid until next call).
 */
static inline uint8_t *vidloop_composite(VidLoop *vl, float beat_phase,
                                          float bpm, float dt)
{
    if (!vl->initialized || !vl->loop_active) return NULL;

    int tw = vl->frame_w / vl->tile_cols;
    int th = vl->frame_h / vl->tile_rows;
    if (tw <= 0 || th <= 0) return NULL;

    /* Allocate composite if needed */
    int comp_size = vl->frame_w * vl->frame_h * 4;
    if (!vl->composite) {
        vl->composite = (uint8_t *)calloc(1, comp_size);
        if (!vl->composite) return NULL;
    }
    vl->comp_w = vl->frame_w;
    vl->comp_h = vl->frame_h;

    /* Update master phase */
    float phase;
    switch (vl->mode) {
    case VLOOP_PHASE:
        phase = beat_phase;
        break;
    case VLOOP_BPM: {
        float beat_dur = 60.0f / (bpm > 0 ? bpm : 120.0f);
        float loop_dur = beat_dur * vl->beats_per_loop;
        vl->internal_phase += dt / loop_dur;
        vl->internal_phase -= floorf(vl->internal_phase);
        phase = vl->internal_phase;
        break;
    }
    default: {
        float loop_dur = vl->loop_len / (vl->fps > 0 ? vl->fps : 30.0f);
        vl->internal_phase += dt / loop_dur;
        vl->internal_phase -= floorf(vl->internal_phase);
        phase = vl->internal_phase;
        break;
    }
    }

    /* Fill each tile */
    for (int row = 0; row < vl->tile_rows; row++) {
        for (int col = 0; col < vl->tile_cols; col++) {
            int tile_idx = row * vl->tile_cols + col;
            uint8_t *src = vidloop_get_frame_at_phase(vl, phase, tile_idx);
            if (!src) continue;

            /* Blit source frame (downsampled) into tile region */
            int dx = col * tw;
            int dy = row * th;
            for (int y = 0; y < th; y++) {
                int sy = y * vl->frame_h / th;
                for (int x = 0; x < tw; x++) {
                    int sx = x * vl->frame_w / tw;
                    int si = (sy * vl->frame_w + sx) * 4;
                    int di = ((dy + y) * vl->frame_w + (dx + x)) * 4;
                    vl->composite[di]     = src[si];
                    vl->composite[di + 1] = src[si + 1];
                    vl->composite[di + 2] = src[si + 2];
                    vl->composite[di + 3] = src[si + 3];
                }
            }
        }
    }

    return vl->composite;
}

#endif /* VIDEO_LOOPER_H */
