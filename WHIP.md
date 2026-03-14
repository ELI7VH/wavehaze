# WHIP — WaveHaze Input Protocol

Standardized shared memory protocol for feeding audio data to wavehaze from any source.

## Design Goals

- **Simple enough for an LLM to write a connector** — Tier 0 is ~50 lines of C
- **Rich enough for deep integration** — Tier 2 carries transport, FX, markers
- **Cross-platform** — Windows shared memory now, POSIX shm_open later
- **Zero dependencies** — single `whip.h` header, no libraries

## Connection

- **Name**: `WaveHaze_WHIP`
- **Windows**: `OpenFileMappingA(FILE_MAP_READ, FALSE, "WaveHaze_WHIP")` + `MapViewOfFile`
- **Linux** (future): `shm_open("/wavehaze_whip", O_RDONLY, 0)` + `mmap`
- **Total size**: fixed 64KB (65536 bytes)

## Tiers

Connectors implement one or more tiers. Wavehaze handles missing tiers gracefully.

| Tier | What it provides | Connector complexity | Example sources |
|------|-----------------|---------------------|----------------|
| 0 | Raw PCM samples | ~50 lines | WASAPI loopback, mic, file player |
| 1 | Pre-computed bands + features | ~100 lines | DAWs with metering APIs |
| 2 | Transport, FX, waveform buffer | ~200 lines | WaveLoop, Ableton Link |

**Wavehaze behavior by tier:**
- Tier 0 only → wavehaze computes its own FFT, bands, and features from PCM
- Tier 1 present → wavehaze uses provided bands/features (skips internal DSP)
- Tier 2 present → wavehaze can react to transport state, FX params, full waveform

## Memory Layout

```
Offset    Size       Content
0x0000    256 bytes  WhipHeader
0x0100    16KB       PCM ring buffer (Tier 0)
0x4100    256 bytes  Bands + Features (Tier 1)
0x4200    256 bytes  Transport + FX (Tier 2)
0x4300    48KB       Extended waveform (Tier 2, optional)
```

Total: 64KB fixed allocation. Simple, predictable, no dynamic sizing.

## WhipHeader (256 bytes, offset 0x0000)

```c
typedef struct {
    /* ── Identity ────────────────────────────── */
    uint32_t    magic;              /* 0x57484950 ("WHIP") */
    uint32_t    version;            /* 1 */
    uint32_t    tier;               /* highest tier populated: 0, 1, or 2 */
    uint32_t    flags;              /* reserved, set to 0 */

    /* ── Timing ──────────────────────────────── */
    volatile int64_t sequence;      /* incremented every write (~30-60 Hz) */
    uint64_t    timestamp_us;       /* microseconds since connector start */

    /* ── Source info ─────────────────────────── */
    char        source_name[32];    /* "WASAPI Loopback", "WaveLoop X1", etc. */
    char        source_version[16]; /* connector version string */

    /* ── Audio format ────────────────────────── */
    uint32_t    sample_rate;        /* 44100, 48000, etc. */
    uint32_t    channels;           /* 1=mono, 2=stereo */
    uint32_t    pcm_frames;         /* frames written this period (0-1024) */
    uint32_t    pcm_write_pos;      /* ring buffer write position (frame index) */
    uint32_t    pcm_capacity;       /* ring buffer capacity in frames (default 2048) */
    uint32_t    _pad[3];

    /* ── Bytes 0x70..0xFF reserved ───────────── */

} WhipHeader; /* 112 bytes used of 256 */
```

## PCM Ring Buffer (Tier 0, offset 0x0100, 16KB)

- Format: interleaved float32 `[L0, R0, L1, R1, ...]`
- Capacity: 2048 stereo frames = 2048 × 2 × 4 = 16,384 bytes
- Ring buffer: connector writes at `pcm_write_pos`, increments modulo `pcm_capacity`
- Wavehaze reads the latest `pcm_frames` samples ending at `pcm_write_pos`

### Minimal write example (C):

```c
float *pcm = (float *)((uint8_t *)base + 0x100);
int pos = header->pcm_write_pos;
for (int i = 0; i < frame_count; i++) {
    int idx = ((pos + i) % header->pcm_capacity) * 2;
    pcm[idx]     = left_samples[i];
    pcm[idx + 1] = right_samples[i];
}
header->pcm_write_pos = (pos + frame_count) % header->pcm_capacity;
header->pcm_frames = frame_count;
header->sequence++;
```

## Bands + Features (Tier 1, offset 0x4100, 256 bytes)

```c
typedef struct {
    /* ── Band energy (0.0-1.0) ───────────────── */
    float   bass;           /* <300 Hz */
    float   mid;            /* 300 Hz - 2 kHz */
    float   high;           /* >2 kHz */
    float   sub;            /* <80 Hz (optional, 0 if unavailable) */

    /* ── Scalar features (0.0-1.0) ──────────── */
    float   peak;           /* peak amplitude */
    float   rms;            /* RMS loudness */
    float   brightness;     /* HF energy ratio */
    float   zcr;            /* zero-crossing rate */
    float   onset;          /* transient strength */
    float   energy_delta;   /* rate of change, -1 to +1 */

    /* ── Slow-smoothed (0.0-1.0) ────────────── */
    float   rms_slow;       /* ~200ms smoothed RMS */
    float   brightness_slow;

    /* ── Optional extras ────────────────────── */
    float   bpm;            /* 0 if unknown */
    float   beat_phase;     /* 0.0-1.0 ramp per beat, 0 if unknown */
    float   density;        /* spectral density */
    float   dynamics;       /* crest factor */

    /* ── Custom user slots ──────────────────── */
    float   user[8];        /* connector-defined, labeled in user_labels */
    char    user_labels[8][16]; /* names for custom slots */

    /* padded to 256 bytes */
} WhipBands;
```

## Transport + FX (Tier 2, offset 0x4200, 256 bytes)

```c
typedef struct {
    /* ── Transport ───────────────────────────── */
    int32_t     playing;
    int32_t     recording;
    int32_t     looping;
    float       speed;          /* 0.5=half, 1.0=normal, 2.0=double */
    int64_t     position;       /* playback position in frames */
    int64_t     length;         /* total length in frames */
    int64_t     loop_in;
    int64_t     loop_out;

    /* ── Volumes ─────────────────────────────── */
    float       volume;         /* 0.0-2.0 */
    float       input_volume;
    float       pan;            /* -1 to +1 */
    float       _pad_vol;

    /* ── FX chain 1 ──────────────────────────── */
    int32_t     fx1_type;       /* 0=off, app-defined enum */
    float       fx1_param1;
    float       fx1_param2;
    float       fx1_mix;

    /* ── FX chain 2 ──────────────────────────── */
    int32_t     fx2_type;
    float       fx2_param1;
    float       fx2_param2;
    float       fx2_mix;

    /* padded to 256 bytes */
} WhipTransport;
```

## Update Frequency

| Field | Rate | Notes |
|-------|------|-------|
| `sequence` | 30-60 Hz | Every audio callback or display tick |
| PCM buffer | per audio callback | ~5-20ms periods |
| Bands/features | 30-60 Hz | Match display rate |
| Transport | 30 Hz | State changes only matter at visual rate |

## Writing a Connector

A connector is a standalone program that:
1. Opens/creates the `WaveHaze_WHIP` shared memory region
2. Captures audio from its source
3. Writes PCM + optional bands/transport to the shared memory
4. Increments `sequence` after each write

### Minimal connector (pseudocode):

```c
#include "whip.h"

int main() {
    void *base = whip_create();  // creates shared memory
    WhipHeader *hdr = (WhipHeader *)base;

    hdr->magic = WHIP_MAGIC;
    hdr->version = 1;
    hdr->tier = 0;
    hdr->sample_rate = 48000;
    hdr->channels = 2;
    hdr->pcm_capacity = WHIP_PCM_CAPACITY;
    strncpy(hdr->source_name, "My Source", 32);

    while (running) {
        float samples[256 * 2];
        capture_audio(samples, 256);
        whip_write_pcm(base, samples, 256);
        hdr->sequence++;
    }

    whip_destroy(base);
}
```

## Coexistence

Multiple connectors should NOT write to the same region simultaneously.
If a user wants to switch sources, they stop one connector and start another.
Wavehaze detects source changes via `source_name` field updates.

## Version History

- **v1** (2026-03-14): Initial release.
