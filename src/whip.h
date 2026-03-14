/*
 * whip.h — WaveHaze Input Protocol
 *
 * Single-header shared memory protocol for feeding audio to wavehaze.
 * Include this in both connectors (writers) and wavehaze (reader).
 *
 * See WHIP.md for full specification.
 */

#ifndef WHIP_H
#define WHIP_H

#include <stdint.h>
#include <string.h>

/* ── Constants ─────────────────────────────────────────── */

#define WHIP_MAGIC          0x57484950u  /* "WHIP" */
#define WHIP_VERSION        1
#define WHIP_SHM_NAME       "WaveHaze_WHIP"
#define WHIP_SHM_SIZE       65536        /* 64KB total */

#define WHIP_HEADER_OFFSET  0x0000
#define WHIP_PCM_OFFSET     0x0100
#define WHIP_BANDS_OFFSET   0x4100
#define WHIP_TRANSPORT_OFFSET 0x4200

#define WHIP_PCM_CAPACITY   2048         /* frames (stereo) */
#define WHIP_PCM_SIZE       (WHIP_PCM_CAPACITY * 2 * sizeof(float))  /* 16KB */

/* ── Tier 0: Header ────────────────────────────────────── */

typedef struct {
    uint32_t    magic;              /* WHIP_MAGIC */
    uint32_t    version;            /* WHIP_VERSION */
    uint32_t    tier;               /* highest tier: 0, 1, or 2 */
    uint32_t    flags;              /* reserved */

    volatile int64_t sequence;      /* incremented every write */
    uint64_t    timestamp_us;       /* µs since connector start */

    char        source_name[32];    /* human-readable source */
    char        source_version[16]; /* connector version */

    uint32_t    sample_rate;        /* 44100, 48000, etc. */
    uint32_t    channels;           /* 1 or 2 */
    uint32_t    pcm_frames;         /* frames this period */
    uint32_t    pcm_write_pos;      /* ring write position */
    uint32_t    pcm_capacity;       /* ring capacity (frames) */
    uint32_t    _pad[3];
} WhipHeader;

/* ── Tier 1: Bands + Features ──────────────────────────── */

typedef struct {
    float   bass;
    float   mid;
    float   high;
    float   sub;

    float   peak;
    float   rms;
    float   brightness;
    float   zcr;
    float   onset;
    float   energy_delta;

    float   rms_slow;
    float   brightness_slow;

    float   bpm;
    float   beat_phase;
    float   density;
    float   dynamics;

    float   user[8];
    char    user_labels[8][16];
} WhipBands;

/* ── Tier 2: Transport + FX ────────────────────────────── */

typedef struct {
    int32_t     playing;
    int32_t     recording;
    int32_t     looping;
    float       speed;
    int64_t     position;
    int64_t     length;
    int64_t     loop_in;
    int64_t     loop_out;

    float       volume;
    float       input_volume;
    float       pan;
    float       _pad_vol;

    int32_t     fx1_type;
    float       fx1_param1;
    float       fx1_param2;
    float       fx1_mix;

    int32_t     fx2_type;
    float       fx2_param1;
    float       fx2_param2;
    float       fx2_mix;
} WhipTransport;

/* ── Pointer helpers ───────────────────────────────────── */

static inline WhipHeader *whip_header(void *base) {
    return (WhipHeader *)((uint8_t *)base + WHIP_HEADER_OFFSET);
}

static inline float *whip_pcm(void *base) {
    return (float *)((uint8_t *)base + WHIP_PCM_OFFSET);
}

static inline WhipBands *whip_bands(void *base) {
    return (WhipBands *)((uint8_t *)base + WHIP_BANDS_OFFSET);
}

static inline WhipTransport *whip_transport(void *base) {
    return (WhipTransport *)((uint8_t *)base + WHIP_TRANSPORT_OFFSET);
}

static inline int whip_valid(void *base) {
    return base && whip_header(base)->magic == WHIP_MAGIC;
}

/* ── Writer helpers (for connectors) ───────────────────── */

static inline void whip_write_pcm(void *base, const float *interleaved, int frames) {
    WhipHeader *hdr = whip_header(base);
    float *pcm = whip_pcm(base);
    int cap = hdr->pcm_capacity;
    int pos = hdr->pcm_write_pos;

    for (int i = 0; i < frames; i++) {
        int idx = ((pos + i) % cap) * 2;
        pcm[idx]     = interleaved[i * 2];
        pcm[idx + 1] = interleaved[i * 2 + 1];
    }

    hdr->pcm_write_pos = (pos + frames) % cap;
    hdr->pcm_frames = frames;
}

static inline void whip_init_header(void *base, const char *name, uint32_t rate, uint32_t tier) {
    WhipHeader *hdr = whip_header(base);
    memset(base, 0, WHIP_SHM_SIZE);
    hdr->magic = WHIP_MAGIC;
    hdr->version = WHIP_VERSION;
    hdr->tier = tier;
    hdr->sample_rate = rate;
    hdr->channels = 2;
    hdr->pcm_capacity = WHIP_PCM_CAPACITY;
    strncpy(hdr->source_name, name, 31);
}

/* ── Platform-specific create/open ─────────────────────── */

#ifdef _WIN32
#include <windows.h>

static inline void *whip_create(HANDLE *out_handle) {
    HANDLE h = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL,
                                   PAGE_READWRITE, 0, WHIP_SHM_SIZE, WHIP_SHM_NAME);
    if (!h) return NULL;
    void *base = MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, WHIP_SHM_SIZE);
    if (!base) { CloseHandle(h); return NULL; }
    if (out_handle) *out_handle = h;
    return base;
}

static inline void *whip_open(HANDLE *out_handle) {
    HANDLE h = OpenFileMappingA(FILE_MAP_READ, FALSE, WHIP_SHM_NAME);
    if (!h) return NULL;
    void *base = MapViewOfFile(h, FILE_MAP_READ, 0, 0, WHIP_SHM_SIZE);
    if (!base) { CloseHandle(h); return NULL; }
    if (out_handle) *out_handle = h;
    return base;
}

static inline void whip_close(void *base, HANDLE handle) {
    if (base) UnmapViewOfFile(base);
    if (handle) CloseHandle(handle);
}

static inline void whip_destroy(void *base, HANDLE handle) {
    if (base) {
        whip_header(base)->magic = 0;  /* signal shutdown */
        UnmapViewOfFile(base);
    }
    if (handle) CloseHandle(handle);
}

#endif /* _WIN32 */

#endif /* WHIP_H */
