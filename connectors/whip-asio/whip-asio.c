/*
 * whip-asio — ASIO driver connector for wavehaze
 *
 * Captures audio from an ASIO device and writes it to WHIP shared memory.
 * Tier 0 connector (raw PCM only).
 *
 * ASIO is callback-based and low-latency — the audio arrives in the
 * bufferSwitch callback and we write directly to WHIP from there.
 *
 * Build: cl whip-asio.c /I ../../src /I <asiosdk>/common
 *        (requires Steinberg ASIO SDK headers)
 *
 * Usage: whip-asio.exe                    (uses first ASIO driver)
 *        whip-asio.exe "Focusrite USB"    (uses named driver)
 *
 * NOTE: ASIO SDK is not redistributable. Users must download it from
 * Steinberg and place the SDK headers alongside this file.
 * This file uses the ASIO host interface via COM/registry directly.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../../src/whip.h"

/*
 * ── ASIO Interface ────────────────────────────────────────
 *
 * We define the minimal ASIO types inline rather than requiring
 * the full SDK. The actual driver is loaded via COM from the registry.
 */

typedef long ASIOError;
typedef long ASIOBool;
typedef long long ASIOSamples;
typedef long long ASIOTimeStamp;

#define ASE_OK            0
#define ASE_SUCCESS       0x3f4847a0
#define ASIOTrue          1
#define ASIOFalse         0

#define ASIOSTInt16LSB    16
#define ASIOSTInt24LSB    17
#define ASIOSTInt32LSB    18
#define ASIOSTFloat32LSB  19
#define ASIOSTFloat64LSB  20

typedef struct {
    long index;
    long channel;
    long isInput;
    long isActive;
    long channelGroup;
    long sampleType;
    char name[32];
} ASIOChannelInfo;

typedef struct {
    ASIOBool isInput;
    long channelNum;
    void *buffers[2];
} ASIOBufferInfo;

typedef struct {
    long bufferSize;
    long inputChannels;
    long outputChannels;
    double sampleRate;
} ASIODriverInfo;

/* Forward declarations for ASIO callbacks */
typedef struct ASIOCallbacks {
    void (*bufferSwitch)(long doubleBufferIndex, ASIOBool directProcess);
    void (*sampleRateDidChange)(double sRate);
    long (*asioMessage)(long selector, long value, void *message, double *opt);
    void *bufferSwitchTimeInfo;  /* ASIOTime* (*)(ASIOTime*, long, ASIOBool) */
} ASIOCallbacks;

/* ── ASIO driver interface (COM vtable) ────────────────── */
/* In practice you'd use the ASIO SDK's IASIO interface.
   This is a simplified version showing the approach. */

typedef struct IASIO IASIO;
struct IASIO {
    struct IASIOVtbl {
        /* IUnknown */
        long (__stdcall *QueryInterface)(IASIO*, const GUID*, void**);
        unsigned long (__stdcall *AddRef)(IASIO*);
        unsigned long (__stdcall *Release)(IASIO*);
        /* IASIO */
        ASIOBool (__stdcall *init)(IASIO*, void *sysHandle);
        void (__stdcall *getDriverName)(IASIO*, char *name);
        long (__stdcall *getDriverVersion)(IASIO*);
        void (__stdcall *getErrorMessage)(IASIO*, char *string);
        ASIOError (__stdcall *start)(IASIO*);
        ASIOError (__stdcall *stop)(IASIO*);
        ASIOError (__stdcall *getChannels)(IASIO*, long *numInput, long *numOutput);
        ASIOError (__stdcall *getLatencies)(IASIO*, long *inputLatency, long *outputLatency);
        ASIOError (__stdcall *getBufferSize)(IASIO*, long *minSize, long *maxSize, long *preferredSize, long *granularity);
        ASIOError (__stdcall *canSampleRate)(IASIO*, double sampleRate);
        ASIOError (__stdcall *getSampleRate)(IASIO*, double *sampleRate);
        ASIOError (__stdcall *setSampleRate)(IASIO*, double sampleRate);
        ASIOError (__stdcall *getClockSources)(IASIO*, void *clocks, long *numSources);
        ASIOError (__stdcall *setClockSource)(IASIO*, long reference);
        ASIOError (__stdcall *getSamplePosition)(IASIO*, ASIOSamples *sPos, ASIOTimeStamp *tStamp);
        ASIOError (__stdcall *getChannelInfo)(IASIO*, ASIOChannelInfo *info);
        ASIOError (__stdcall *createBuffers)(IASIO*, ASIOBufferInfo *bufferInfos, long numChannels, long bufferSize, ASIOCallbacks *callbacks);
        ASIOError (__stdcall *disposeBuffers)(IASIO*);
        ASIOError (__stdcall *controlPanel)(IASIO*);
        ASIOError (__stdcall *future)(IASIO*, long selector, void *opt);
        ASIOError (__stdcall *outputReady)(IASIO*);
    } *lpVtbl;
};

/* ── Globals ───────────────────────────────────────────── */

static volatile int running = 1;
static void on_signal(int s) { (void)s; running = 0; }

static void         *whip_base = NULL;
static HANDLE        whip_handle = NULL;
static IASIO        *asio_driver = NULL;
static ASIOBufferInfo asio_buffers[2];  /* 2 input channels */
static long          asio_buf_size = 0;
static int           asio_sample_type = ASIOSTFloat32LSB;
static LARGE_INTEGER perf_freq, perf_start;

/* ── Convert ASIO sample to float ──────────────────────── */

static float asio_sample_to_float(void *buf, int index, int sample_type) {
    switch (sample_type) {
    case ASIOSTFloat32LSB:
        return ((float *)buf)[index];
    case ASIOSTFloat64LSB:
        return (float)((double *)buf)[index];
    case ASIOSTInt32LSB:
        return ((int *)buf)[index] / 2147483648.0f;
    case ASIOSTInt24LSB: {
        unsigned char *p = (unsigned char *)buf + index * 3;
        int v = (p[0] | (p[1] << 8) | (p[2] << 16));
        if (v & 0x800000) v |= ~0xFFFFFF;  /* sign extend */
        return v / 8388608.0f;
    }
    case ASIOSTInt16LSB:
        return ((short *)buf)[index] / 32768.0f;
    default:
        return 0.0f;
    }
}

/* ── ASIO Callbacks ────────────────────────────────────── */

static void asio_buffer_switch(long index, ASIOBool direct) {
    (void)direct;
    if (!whip_base || !running) return;

    WhipHeader *hdr = whip_header(whip_base);
    float *pcm = whip_pcm(whip_base);
    int cap = hdr->pcm_capacity;
    int pos = hdr->pcm_write_pos;
    int frames = asio_buf_size;
    if (frames > cap) frames = cap;

    void *buf_l = asio_buffers[0].buffers[index];
    void *buf_r = asio_buffers[1].buffers[index];

    for (int i = 0; i < frames; i++) {
        int idx = ((pos + i) % cap) * 2;
        pcm[idx]     = asio_sample_to_float(buf_l, i, asio_sample_type);
        pcm[idx + 1] = buf_r ? asio_sample_to_float(buf_r, i, asio_sample_type) : pcm[idx];
    }

    hdr->pcm_write_pos = (pos + frames) % cap;
    hdr->pcm_frames = frames;

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    hdr->timestamp_us = (uint64_t)((now.QuadPart - perf_start.QuadPart) * 1000000 / perf_freq.QuadPart);
    hdr->sequence++;
}

static void asio_sample_rate_changed(double rate) {
    if (whip_base) {
        whip_header(whip_base)->sample_rate = (uint32_t)rate;
    }
    fprintf(stderr, "whip-asio: sample rate changed to %.0f Hz\n", rate);
}

static long asio_message(long selector, long value, void *message, double *opt) {
    (void)value; (void)message; (void)opt;
    /* kAsioSelectorSupported = 1, kAsioEngineVersion = 2 */
    if (selector == 1) return 1;  /* we support selectors */
    if (selector == 2) return 2;  /* ASIO 2.0 */
    return 0;
}

static ASIOCallbacks asio_callbacks = {
    asio_buffer_switch,
    asio_sample_rate_changed,
    asio_message,
    NULL  /* bufferSwitchTimeInfo */
};

/* ── Find ASIO driver CLSID from registry ──────────────── */

static int find_asio_driver(const char *name, GUID *out_clsid) {
    HKEY asio_key;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\ASIO", 0, KEY_READ, &asio_key) != ERROR_SUCCESS)
        return -1;

    char subkey_name[256];
    for (DWORD i = 0; ; i++) {
        DWORD name_len = sizeof(subkey_name);
        if (RegEnumKeyExA(asio_key, i, subkey_name, &name_len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;

        /* If name specified, filter */
        if (name && name[0] && _strnicmp(subkey_name, name, strlen(name)) != 0)
            continue;

        HKEY driver_key;
        char path[256];
        snprintf(path, sizeof(path), "SOFTWARE\\ASIO\\%s", subkey_name);
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &driver_key) == ERROR_SUCCESS) {
            char clsid_str[64] = {0};
            DWORD sz = sizeof(clsid_str);
            if (RegQueryValueExA(driver_key, "CLSID", NULL, NULL, (BYTE *)clsid_str, &sz) == ERROR_SUCCESS) {
                /* Convert string CLSID to GUID */
                wchar_t wclsid[64];
                MultiByteToWideChar(CP_UTF8, 0, clsid_str, -1, wclsid, 64);
                if (CLSIDFromString(wclsid, out_clsid) == S_OK) {
                    fprintf(stderr, "whip-asio: found driver: %s\n", subkey_name);
                    RegCloseKey(driver_key);
                    RegCloseKey(asio_key);
                    return 0;
                }
            }
            RegCloseKey(driver_key);
        }
    }

    RegCloseKey(asio_key);
    return -1;
}

/* ── Main ──────────────────────────────────────────────── */

int main(int argc, char **argv)
{
    const char *driver_name = (argc > 1) ? argv[1] : NULL;
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    /* Find ASIO driver */
    GUID clsid;
    if (find_asio_driver(driver_name, &clsid) != 0) {
        fprintf(stderr, "whip-asio: no ASIO driver found%s%s\n",
                driver_name ? " matching: " : "", driver_name ? driver_name : "");
        return 1;
    }

    /* Create COM instance */
    GUID iid_iasio = {0}; /* IASIO interface GUID — same as CLSID for ASIO drivers */
    memcpy(&iid_iasio, &clsid, sizeof(GUID));
    HRESULT hr = CoCreateInstance(&clsid, NULL, CLSCTX_INPROC_SERVER, &iid_iasio, (void **)&asio_driver);
    if (FAILED(hr) || !asio_driver) {
        fprintf(stderr, "whip-asio: CoCreateInstance failed: 0x%08lx\n", hr);
        return 1;
    }

    /* Init driver */
    if (!asio_driver->lpVtbl->init(asio_driver, NULL)) {
        char err[128];
        asio_driver->lpVtbl->getErrorMessage(asio_driver, err);
        fprintf(stderr, "whip-asio: init failed: %s\n", err);
        asio_driver->lpVtbl->Release(asio_driver);
        return 1;
    }

    char drv_name[64];
    asio_driver->lpVtbl->getDriverName(asio_driver, drv_name);
    fprintf(stderr, "whip-asio: driver: %s (v%ld)\n", drv_name, asio_driver->lpVtbl->getDriverVersion(asio_driver));

    /* Get format info */
    double sample_rate;
    asio_driver->lpVtbl->getSampleRate(asio_driver, &sample_rate);

    long num_in, num_out;
    asio_driver->lpVtbl->getChannels(asio_driver, &num_in, &num_out);
    fprintf(stderr, "whip-asio: %.0f Hz, %ld in / %ld out\n", sample_rate, num_in, num_out);

    if (num_in < 1) {
        fprintf(stderr, "whip-asio: no input channels available\n");
        asio_driver->lpVtbl->Release(asio_driver);
        return 1;
    }

    /* Get preferred buffer size */
    long min_sz, max_sz, pref_sz, gran;
    asio_driver->lpVtbl->getBufferSize(asio_driver, &min_sz, &max_sz, &pref_sz, &gran);
    asio_buf_size = pref_sz;
    fprintf(stderr, "whip-asio: buffer size: %ld (min=%ld, max=%ld)\n", pref_sz, min_sz, max_sz);

    /* Get sample type from channel info */
    ASIOChannelInfo ch_info;
    ch_info.channel = 0;
    ch_info.isInput = 1;
    asio_driver->lpVtbl->getChannelInfo(asio_driver, &ch_info);
    asio_sample_type = ch_info.sampleType;
    fprintf(stderr, "whip-asio: sample type: %d (%s)\n", asio_sample_type, ch_info.name);

    /* Create WHIP shared memory */
    whip_base = whip_create(&whip_handle);
    if (!whip_base) {
        fprintf(stderr, "whip-asio: failed to create WHIP shared memory\n");
        asio_driver->lpVtbl->Release(asio_driver);
        return 1;
    }

    char source_label[32];
    snprintf(source_label, sizeof(source_label), "ASIO: %s", drv_name);
    source_label[31] = 0;
    whip_init_header(whip_base, source_label, (uint32_t)sample_rate, 0);

    QueryPerformanceFrequency(&perf_freq);
    QueryPerformanceCounter(&perf_start);

    /* Create ASIO buffers (2 input channels) */
    int ch_count = (num_in >= 2) ? 2 : 1;
    for (int i = 0; i < ch_count; i++) {
        asio_buffers[i].isInput = 1;
        asio_buffers[i].channelNum = i;
        asio_buffers[i].buffers[0] = NULL;
        asio_buffers[i].buffers[1] = NULL;
    }

    ASIOError err_code = asio_driver->lpVtbl->createBuffers(asio_driver, asio_buffers, ch_count, pref_sz, &asio_callbacks);
    if (err_code != ASE_OK) {
        fprintf(stderr, "whip-asio: createBuffers failed: %ld\n", err_code);
        whip_destroy(whip_base, whip_handle);
        asio_driver->lpVtbl->Release(asio_driver);
        return 1;
    }

    /* Start streaming */
    err_code = asio_driver->lpVtbl->start(asio_driver);
    if (err_code != ASE_OK) {
        fprintf(stderr, "whip-asio: start failed: %ld\n", err_code);
        asio_driver->lpVtbl->disposeBuffers(asio_driver);
        whip_destroy(whip_base, whip_handle);
        asio_driver->lpVtbl->Release(asio_driver);
        return 1;
    }

    fprintf(stderr, "whip-asio: streaming → WHIP (Tier 0)\n");

    /* ── Wait for exit ─────────────────────────────────── */
    while (running) Sleep(100);

    /* ── Cleanup ───────────────────────────────────────── */
    fprintf(stderr, "whip-asio: shutting down\n");
    asio_driver->lpVtbl->stop(asio_driver);
    asio_driver->lpVtbl->disposeBuffers(asio_driver);
    asio_driver->lpVtbl->Release(asio_driver);
    CoUninitialize();
    whip_destroy(whip_base, whip_handle);
    return 0;
}
