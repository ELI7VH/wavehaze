/*
 * whip-waveloop — WaveLoop X1 → WHIP connector
 *
 * Reads WaveLoopX1_Viz shared memory (full tape state + waveform)
 * and writes to WHIP shared memory as a Tier 2 connector.
 *
 * This bridges the rich WaveLoop Viz data into the standardized
 * WHIP protocol so wavehaze can consume it.
 *
 * Build: cl whip-waveloop.c /I ../../src
 * Usage: whip-waveloop.exe       (runs until Ctrl+C or WaveLoop exits)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../../src/whip.h"

/* ── WaveLoop VizHeader (from VIZ_SPEC.md) ─────────────── */

#define VIZ_MAGIC       0x574C565Au  /* "WLVZ" */
#define VIZ_HEADER_SIZE 512

typedef struct {
    uint32_t    magic;
    uint32_t    version;
    int64_t     sequence;
    int64_t     waveform_sequence;

    uint32_t    sample_rate;
    uint32_t    channels;
    int64_t     capacity;

    int32_t     playing;
    int32_t     recording;
    int32_t     reverse;
    int32_t     loop_enabled;
    int32_t     overwrite;
    int32_t     speed;
    int32_t     input_cfg;
    int32_t     _pad_transport;

    int64_t     head_pos;
    int64_t     write_end;
    int64_t     loop_in;
    int64_t     loop_out;

    int32_t     ref_on;
    int32_t     _pad_ref;
    int64_t     ref_start;
    int64_t     ref_len;

    float       peak_in_l;
    float       peak_in_r;
    float       peak_out_l;
    float       peak_out_r;

    float       band_sub;
    float       band_bass;
    float       band_mid;
    float       band_hi;

    float       rms;
    float       peak;
    float       brightness;
    float       zcr;
    float       onset;
    float       density;
    float       dynamics;
    float       rms_slow;
    float       brightness_slow;
    float       energy_delta;

    float       play_vol;
    float       input_vol;
    float       input_pan;
    float       _pad_vol;

    uint32_t    burn_active;
    uint32_t    _pad_burn;

    int32_t     fx_in_type;
    float       fx_in_param1;
    float       fx_in_param2;
    float       fx_in_input_mix;
    float       fx_in_output_mix;
    float       fx_in_gate;
    float       fx_in_comp;
    float       _pad_fx_in;

    int32_t     fx_out_type;
    float       fx_out_param1;
    float       fx_out_param2;
    float       fx_out_input_mix;
    float       fx_out_output_mix;
    float       _pad_fx_out[3];

    int32_t     fx_independent;
    int32_t     tape_loss;
} VizHeader;

/* ── Globals ───────────────────────────────────────────── */

static volatile int running = 1;
static void on_signal(int s) { (void)s; running = 0; }

/* ── WaveLoop shared memory helpers ────────────────────── */

static HANDLE  viz_handle = NULL;
static void   *viz_base   = NULL;

static int viz_open(void) {
    viz_handle = OpenFileMappingA(FILE_MAP_READ, FALSE, "WaveLoopX1_Viz");
    if (!viz_handle) return -1;
    viz_base = MapViewOfFile(viz_handle, FILE_MAP_READ, 0, 0, 0);
    if (!viz_base) { CloseHandle(viz_handle); viz_handle = NULL; return -1; }
    VizHeader *h = (VizHeader *)viz_base;
    if (h->magic != VIZ_MAGIC) {
        UnmapViewOfFile(viz_base); CloseHandle(viz_handle);
        viz_base = NULL; viz_handle = NULL;
        return -1;
    }
    return 0;
}

static void viz_close(void) {
    if (viz_base) UnmapViewOfFile(viz_base);
    if (viz_handle) CloseHandle(viz_handle);
    viz_base = NULL; viz_handle = NULL;
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    /* Wait for WaveLoop */
    fprintf(stderr, "whip-waveloop: waiting for WaveLoopX1_Viz...\n");
    while (running && viz_open() != 0) {
        Sleep(500);
    }
    if (!running) return 0;

    VizHeader *viz = (VizHeader *)viz_base;
    float *viz_wave = (float *)((uint8_t *)viz_base + VIZ_HEADER_SIZE);
    fprintf(stderr, "whip-waveloop: connected to WaveLoop (%d Hz, %d ch, capacity %lld)\n",
            viz->sample_rate, viz->channels, (long long)viz->capacity);

    /* Create WHIP shared memory */
    HANDLE shm_handle = NULL;
    void *base = whip_create(&shm_handle);
    if (!base) {
        fprintf(stderr, "Failed to create WHIP shared memory\n");
        viz_close();
        return 1;
    }
    whip_init_header(base, "WaveLoop X1", viz->sample_rate, 2);
    WhipHeader *hdr = whip_header(base);
    strncpy(hdr->source_version, "1.0", 15);

    fprintf(stderr, "whip-waveloop: WHIP bridge active (Tier 2)\n");

    int64_t last_seq = -1;
    LARGE_INTEGER freq, start_time;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start_time);

    /* ── Main loop ─────────────────────────────────────── */
    while (running) {
        /* Check WaveLoop still alive */
        if (viz->magic != VIZ_MAGIC) {
            fprintf(stderr, "whip-waveloop: WaveLoop disconnected, waiting...\n");
            viz_close();
            while (running && viz_open() != 0) Sleep(500);
            if (!running) break;
            viz = (VizHeader *)viz_base;
            viz_wave = (float *)((uint8_t *)viz_base + VIZ_HEADER_SIZE);
            last_seq = -1;
            continue;
        }

        int64_t seq = viz->sequence;
        if (seq == last_seq) {
            Sleep(8);  /* ~120 Hz poll, Viz updates at ~30 Hz */
            continue;
        }
        last_seq = seq;

        /* ── Tier 0: PCM from around the playhead ────── */
        {
            int64_t head = viz->head_pos;
            int64_t we = viz->write_end;
            int pcm_frames = 1024;  /* grab 1024 frames around playhead */

            int64_t read_start = head - pcm_frames;
            if (read_start < 0) read_start = 0;
            if (read_start + pcm_frames > we) {
                pcm_frames = (int)(we - read_start);
                if (pcm_frames < 0) pcm_frames = 0;
            }

            if (pcm_frames > 0) {
                float *pcm = whip_pcm(base);
                int cap = hdr->pcm_capacity;
                int pos = hdr->pcm_write_pos;

                for (int i = 0; i < pcm_frames && i < cap; i++) {
                    int64_t frame = read_start + i;
                    int idx = ((pos + i) % cap) * 2;
                    pcm[idx]     = viz_wave[frame * 2];
                    pcm[idx + 1] = viz_wave[frame * 2 + 1];
                }

                int written = (pcm_frames > cap) ? cap : pcm_frames;
                hdr->pcm_write_pos = (pos + written) % cap;
                hdr->pcm_frames = written;
            }
        }

        /* ── Tier 1: Bands + Features ────────────────── */
        {
            WhipBands *bands = whip_bands(base);
            bands->bass       = viz->band_bass;
            bands->mid        = viz->band_mid;
            bands->high       = viz->band_hi;
            bands->sub        = viz->band_sub;
            bands->peak       = viz->peak;
            bands->rms        = viz->rms;
            bands->brightness = viz->brightness;
            bands->zcr        = viz->zcr;
            bands->onset      = viz->onset;
            bands->energy_delta = viz->energy_delta;
            bands->rms_slow     = viz->rms_slow;
            bands->brightness_slow = viz->brightness_slow;
            bands->density    = viz->density;
            bands->dynamics   = viz->dynamics;
            bands->bpm        = 0;  /* WaveLoop doesn't track BPM */
            bands->beat_phase = 0;

            /* Custom slots: WaveLoop-specific data */
            bands->user[0] = viz->peak_in_l;
            bands->user[1] = viz->peak_in_r;
            bands->user[2] = viz->peak_out_l;
            bands->user[3] = viz->peak_out_r;
            bands->user[4] = (float)viz->burn_active;
            bands->user[5] = viz->play_vol;
            bands->user[6] = viz->input_vol;
            bands->user[7] = viz->input_pan;
            strncpy(bands->user_labels[0], "peak_in_l", 15);
            strncpy(bands->user_labels[1], "peak_in_r", 15);
            strncpy(bands->user_labels[2], "peak_out_l", 15);
            strncpy(bands->user_labels[3], "peak_out_r", 15);
            strncpy(bands->user_labels[4], "burn_active", 15);
            strncpy(bands->user_labels[5], "play_vol", 15);
            strncpy(bands->user_labels[6], "input_vol", 15);
            strncpy(bands->user_labels[7], "input_pan", 15);
        }

        /* ── Tier 2: Transport + FX ──────────────────── */
        {
            WhipTransport *tr = whip_transport(base);
            tr->playing   = viz->playing;
            tr->recording = viz->recording;
            tr->looping   = viz->loop_enabled;
            tr->speed     = (viz->speed == 0) ? 0.5f : (viz->speed == 2) ? 2.0f : 1.0f;
            tr->position  = viz->head_pos;
            tr->length    = viz->write_end;
            tr->loop_in   = viz->loop_in;
            tr->loop_out  = viz->loop_out;
            tr->volume    = viz->play_vol;
            tr->input_volume = viz->input_vol;
            tr->pan       = viz->input_pan;

            tr->fx1_type   = viz->fx_in_type;
            tr->fx1_param1 = viz->fx_in_param1;
            tr->fx1_param2 = viz->fx_in_param2;
            tr->fx1_mix    = viz->fx_in_output_mix;

            tr->fx2_type   = viz->fx_out_type;
            tr->fx2_param1 = viz->fx_out_param1;
            tr->fx2_param2 = viz->fx_out_param2;
            tr->fx2_mix    = viz->fx_out_output_mix;
        }

        /* ── Update header ───────────────────────────── */
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        hdr->timestamp_us = (uint64_t)((now.QuadPart - start_time.QuadPart) * 1000000 / freq.QuadPart);
        hdr->sequence++;
    }

    /* ── Cleanup ───────────────────────────────────────── */
    fprintf(stderr, "whip-waveloop: shutting down\n");
    whip_destroy(base, shm_handle);
    viz_close();
    return 0;
}
