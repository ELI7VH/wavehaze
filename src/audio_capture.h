/*
 * audio_capture.h — Built-in WASAPI loopback capture for wavehaze
 *
 * Captures system audio on a background thread and writes interleaved
 * stereo floats to a ring buffer. wavehaze can use this directly when
 * no external WHIP connector is running.
 *
 * Usage:
 *   AudioCapture cap = {0};
 *   if (audio_capture_start(&cap) == 0) {
 *       // In render loop:
 *       int frames = audio_capture_read(&cap, buf, 1024);
 *       if (frames > 0) process_audio(buf, frames);
 *   }
 *   audio_capture_stop(&cap);
 */

#ifndef AUDIO_CAPTURE_H
#define AUDIO_CAPTURE_H

#include <stdint.h>

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

#pragma comment(lib, "ole32.lib")

/* ── COM GUIDs ─────────────────────────────────────────── */

static const GUID AC_IID_IAudioClient        = {0x1CB9AD4C,0xDBFA,0x4c32,{0xB1,0x78,0xC2,0xF5,0x68,0xA7,0x03,0xB2}};
static const GUID AC_IID_IAudioCaptureClient = {0xC8ADBD64,0xE71E,0x48a0,{0xA4,0xDE,0x18,0x5C,0x39,0x5C,0xD3,0x17}};
static const GUID AC_IID_IMMDeviceEnumerator = {0xA95664D2,0x9614,0x4F35,{0xA7,0x46,0xDE,0x8D,0xB6,0x36,0x17,0xE6}};
static const GUID AC_CLSID_MMDeviceEnumerator = {0xBCDE0395,0xE52F,0x467C,{0x8E,0x3D,0xC4,0x57,0x92,0x91,0x69,0x2E}};

#define AC_RING_FRAMES 4096

typedef struct {
    /* Ring buffer: interleaved stereo float */
    float            ring[AC_RING_FRAMES * 2];
    volatile long    write_pos;    /* frames written (mod AC_RING_FRAMES) */
    volatile long    read_pos;     /* frames read (mod AC_RING_FRAMES) */

    /* Thread */
    HANDLE           thread;
    volatile int     running;
    uint32_t         sample_rate;
    int              active;
    char             device_name[128];
} AudioCapture;

/* ── Capture thread ────────────────────────────────────── */

static DWORD WINAPI ac_thread_fn(LPVOID param)
{
    AudioCapture *cap = (AudioCapture *)param;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);

    IMMDeviceEnumerator *enumerator = NULL;
    HRESULT hr = CoCreateInstance(&AC_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                                  &AC_IID_IMMDeviceEnumerator, (void **)&enumerator);
    if (FAILED(hr)) goto done;

    IMMDevice *device = NULL;
    hr = enumerator->lpVtbl->GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device);
    if (FAILED(hr)) goto cleanup_enum;

    IAudioClient *client = NULL;
    hr = device->lpVtbl->Activate(device, &AC_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&client);
    if (FAILED(hr)) goto cleanup_dev;

    WAVEFORMATEX *fmt = NULL;
    hr = client->lpVtbl->GetMixFormat(client, &fmt);
    if (FAILED(hr)) goto cleanup_client;

    cap->sample_rate = fmt->nSamplesPerSec;
    int src_ch = fmt->nChannels;
    int is_float = (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) ||
                   (fmt->wFormatTag == 0xFFFE && fmt->wBitsPerSample == 32);

    hr = client->lpVtbl->Initialize(client, AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_LOOPBACK, 200000, 0, fmt, NULL);
    if (FAILED(hr)) goto cleanup_fmt;

    IAudioCaptureClient *capture = NULL;
    hr = client->lpVtbl->GetService(client, &AC_IID_IAudioCaptureClient, (void **)&capture);
    if (FAILED(hr)) goto cleanup_fmt;

    hr = client->lpVtbl->Start(client);
    if (FAILED(hr)) goto cleanup_capture;

    cap->active = 1;

    while (cap->running) {
        Sleep(5);

        UINT32 packet_len = 0;
        hr = capture->lpVtbl->GetNextPacketSize(capture, &packet_len);
        if (FAILED(hr)) break;

        while (packet_len > 0) {
            BYTE *data = NULL;
            UINT32 frames_available = 0;
            DWORD flags = 0;

            hr = capture->lpVtbl->GetBuffer(capture, &data, &frames_available, &flags, NULL, NULL);
            if (FAILED(hr)) break;

            if (frames_available > 0) {
                int silent = (flags & 2);  /* AUDCLNT_BUFFERFLAGS_SILENT */
                long wp = cap->write_pos;

                for (UINT32 i = 0; i < frames_available; i++) {
                    int idx = ((wp + i) % AC_RING_FRAMES) * 2;
                    if (silent) {
                        cap->ring[idx] = 0;
                        cap->ring[idx + 1] = 0;
                    } else if (is_float) {
                        float *src = (float *)data;
                        cap->ring[idx]     = src[i * src_ch];
                        cap->ring[idx + 1] = (src_ch >= 2) ? src[i * src_ch + 1] : src[i * src_ch];
                    } else {
                        short *src = (short *)data;
                        cap->ring[idx]     = src[i * src_ch] / 32768.0f;
                        cap->ring[idx + 1] = (src_ch >= 2) ? src[i * src_ch + 1] / 32768.0f
                                                           : src[i * src_ch] / 32768.0f;
                    }
                }
                cap->write_pos = (wp + frames_available) % AC_RING_FRAMES;
            }

            capture->lpVtbl->ReleaseBuffer(capture, frames_available);
            hr = capture->lpVtbl->GetNextPacketSize(capture, &packet_len);
            if (FAILED(hr)) { packet_len = 0; break; }
        }
    }

    client->lpVtbl->Stop(client);

cleanup_capture:
    capture->lpVtbl->Release(capture);
cleanup_fmt:
    CoTaskMemFree(fmt);
cleanup_client:
    client->lpVtbl->Release(client);
cleanup_dev:
    device->lpVtbl->Release(device);
cleanup_enum:
    enumerator->lpVtbl->Release(enumerator);
done:
    CoUninitialize();
    cap->active = 0;
    return 0;
}

/* ── Public API ────────────────────────────────────────── */

static inline int audio_capture_start(AudioCapture *cap)
{
    memset(cap, 0, sizeof(*cap));
    cap->running = 1;
    cap->thread = CreateThread(NULL, 0, ac_thread_fn, cap, 0, NULL);
    if (!cap->thread) { cap->running = 0; return -1; }

    /* Wait briefly for init */
    for (int i = 0; i < 20 && !cap->active; i++) Sleep(50);

    if (cap->active) {
        fprintf(stderr, "audio: system loopback @ %d Hz\n", cap->sample_rate);
        return 0;
    }

    fprintf(stderr, "audio: loopback capture failed to start\n");
    cap->running = 0;
    WaitForSingleObject(cap->thread, 2000);
    CloseHandle(cap->thread);
    cap->thread = NULL;
    return -1;
}

/*
 * Read available frames into `out` (interleaved stereo float).
 * Returns number of frames read (0 if none available).
 * `max_frames` should match your processing buffer size.
 */
static inline int audio_capture_read(AudioCapture *cap, float *out, int max_frames)
{
    if (!cap->active) return 0;

    long wp = cap->write_pos;
    long rp = cap->read_pos;
    long avail = (wp - rp + AC_RING_FRAMES) % AC_RING_FRAMES;
    if (avail <= 0) return 0;
    if (avail > max_frames) avail = max_frames;

    for (long i = 0; i < avail; i++) {
        int idx = ((rp + i) % AC_RING_FRAMES) * 2;
        out[i * 2]     = cap->ring[idx];
        out[i * 2 + 1] = cap->ring[idx + 1];
    }

    cap->read_pos = (rp + avail) % AC_RING_FRAMES;
    return (int)avail;
}

static inline void audio_capture_stop(AudioCapture *cap)
{
    cap->running = 0;
    if (cap->thread) {
        WaitForSingleObject(cap->thread, 3000);
        CloseHandle(cap->thread);
        cap->thread = NULL;
    }
    cap->active = 0;
}

#endif /* _WIN32 */
#endif /* AUDIO_CAPTURE_H */
