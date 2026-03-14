/*
 * whip-wasapi — WASAPI loopback connector for wavehaze
 *
 * Captures system audio via WASAPI loopback and writes it to WHIP shared memory.
 * This is a Tier 0 connector (raw PCM only — wavehaze does its own FFT/bands).
 *
 * Build: cl whip-wasapi.c /I ../../src ole32.lib
 * Usage: whip-wasapi.exe          (runs until Ctrl+C)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

#include "../../src/whip.h"

/* ── COM GUIDs ─────────────────────────────────────────── */

static const GUID IID_IAudioClient         = {0x1CB9AD4C,0xDBFA,0x4c32,{0xB1,0x78,0xC2,0xF5,0x68,0xA7,0x03,0xB2}};
static const GUID IID_IAudioCaptureClient  = {0xC8ADBD64,0xE71E,0x48a0,{0xA4,0xDE,0x18,0x5C,0x39,0x5C,0xD3,0x17}};
static const GUID IID_IMMDeviceEnumerator  = {0xA95664D2,0x9614,0x4F35,{0xA7,0x46,0xDE,0x8D,0xB6,0x36,0x17,0xE6}};
static const GUID CLSID_MMDeviceEnumerator = {0xBCDE0395,0xE52F,0x467C,{0x8E,0x3D,0xC4,0x57,0x92,0x91,0x69,0x2E}};

/* ── Globals ───────────────────────────────────────────── */

static volatile int running = 1;
static void on_signal(int s) { (void)s; running = 0; }

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    /* Create WHIP shared memory */
    HANDLE shm_handle = NULL;
    void *base = whip_create(&shm_handle);
    if (!base) {
        fprintf(stderr, "Failed to create WHIP shared memory\n");
        return 1;
    }
    whip_init_header(base, "WASAPI Loopback", 0, 0);  /* sample_rate set after device init */
    WhipHeader *hdr = whip_header(base);

    fprintf(stderr, "whip-wasapi: WHIP shared memory created\n");

    /* Init COM */
    CoInitializeEx(NULL, COINIT_MULTITHREADED);

    /* Get default audio output device */
    IMMDeviceEnumerator *enumerator = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                                  &IID_IMMDeviceEnumerator, (void **)&enumerator);
    if (FAILED(hr)) {
        fprintf(stderr, "Failed to create device enumerator: 0x%08lx\n", hr);
        whip_destroy(base, shm_handle);
        return 1;
    }

    IMMDevice *device = NULL;
    hr = enumerator->lpVtbl->GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device);
    if (FAILED(hr)) {
        fprintf(stderr, "No audio output device found: 0x%08lx\n", hr);
        enumerator->lpVtbl->Release(enumerator);
        whip_destroy(base, shm_handle);
        return 1;
    }

    /* Create audio client in loopback mode */
    IAudioClient *client = NULL;
    hr = device->lpVtbl->Activate(device, &IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&client);
    if (FAILED(hr)) {
        fprintf(stderr, "Failed to activate audio client: 0x%08lx\n", hr);
        device->lpVtbl->Release(device);
        enumerator->lpVtbl->Release(enumerator);
        whip_destroy(base, shm_handle);
        return 1;
    }

    WAVEFORMATEX *fmt = NULL;
    hr = client->lpVtbl->GetMixFormat(client, &fmt);
    if (FAILED(hr)) {
        fprintf(stderr, "GetMixFormat failed: 0x%08lx\n", hr);
        client->lpVtbl->Release(client);
        device->lpVtbl->Release(device);
        enumerator->lpVtbl->Release(enumerator);
        whip_destroy(base, shm_handle);
        return 1;
    }

    fprintf(stderr, "whip-wasapi: device format: %d Hz, %d ch, %d bits\n",
            fmt->nSamplesPerSec, fmt->nChannels, fmt->wBitsPerSample);

    hdr->sample_rate = fmt->nSamplesPerSec;
    hdr->channels = (fmt->nChannels > 2) ? 2 : fmt->nChannels;

    /* Initialize in loopback mode (AUDCLNT_STREAMFLAGS_LOOPBACK) */
    hr = client->lpVtbl->Initialize(client,
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_LOOPBACK,
        200000,  /* 20ms buffer in 100ns units */
        0, fmt, NULL);
    if (FAILED(hr)) {
        fprintf(stderr, "Initialize failed: 0x%08lx\n", hr);
        CoTaskMemFree(fmt);
        client->lpVtbl->Release(client);
        device->lpVtbl->Release(device);
        enumerator->lpVtbl->Release(enumerator);
        whip_destroy(base, shm_handle);
        return 1;
    }

    IAudioCaptureClient *capture = NULL;
    hr = client->lpVtbl->GetService(client, &IID_IAudioCaptureClient, (void **)&capture);
    if (FAILED(hr)) {
        fprintf(stderr, "GetService(CaptureClient) failed: 0x%08lx\n", hr);
        CoTaskMemFree(fmt);
        client->lpVtbl->Release(client);
        device->lpVtbl->Release(device);
        enumerator->lpVtbl->Release(enumerator);
        whip_destroy(base, shm_handle);
        return 1;
    }

    hr = client->lpVtbl->Start(client);
    if (FAILED(hr)) {
        fprintf(stderr, "Start failed: 0x%08lx\n", hr);
        CoTaskMemFree(fmt);
        capture->lpVtbl->Release(capture);
        client->lpVtbl->Release(client);
        device->lpVtbl->Release(device);
        enumerator->lpVtbl->Release(enumerator);
        whip_destroy(base, shm_handle);
        return 1;
    }

    fprintf(stderr, "whip-wasapi: capturing system audio → WHIP\n");

    int src_ch = fmt->nChannels;
    int is_float = (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) ||
                   (fmt->wFormatTag == 0xFFFE /* EXTENSIBLE */ && fmt->wBitsPerSample == 32);

    LARGE_INTEGER freq, start;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);

    /* ── Capture loop ──────────────────────────────────── */
    while (running) {
        Sleep(5);  /* ~200 Hz poll */

        UINT32 packet_len = 0;
        hr = capture->lpVtbl->GetNextPacketSize(capture, &packet_len);
        if (FAILED(hr)) break;

        while (packet_len > 0) {
            BYTE *data = NULL;
            UINT32 frames_available = 0;
            DWORD flags = 0;

            hr = capture->lpVtbl->GetBuffer(capture, &data, &frames_available, &flags, NULL, NULL);
            if (FAILED(hr)) break;

            if (frames_available > 0 && !(flags & 2 /* AUDCLNT_BUFFERFLAGS_SILENT */)) {
                /* Convert to interleaved stereo float and write to WHIP */
                float *pcm = whip_pcm(base);
                int cap = hdr->pcm_capacity;
                int pos = hdr->pcm_write_pos;
                int write_frames = (int)frames_available;
                if (write_frames > cap) write_frames = cap;  /* clamp */

                if (is_float) {
                    float *src = (float *)data;
                    for (int i = 0; i < write_frames; i++) {
                        int idx = ((pos + i) % cap) * 2;
                        if (src_ch >= 2) {
                            pcm[idx]     = src[i * src_ch];
                            pcm[idx + 1] = src[i * src_ch + 1];
                        } else {
                            pcm[idx] = pcm[idx + 1] = src[i * src_ch];
                        }
                    }
                } else {
                    /* 16-bit PCM fallback */
                    short *src = (short *)data;
                    for (int i = 0; i < write_frames; i++) {
                        int idx = ((pos + i) % cap) * 2;
                        if (src_ch >= 2) {
                            pcm[idx]     = src[i * src_ch]     / 32768.0f;
                            pcm[idx + 1] = src[i * src_ch + 1] / 32768.0f;
                        } else {
                            pcm[idx] = pcm[idx + 1] = src[i * src_ch] / 32768.0f;
                        }
                    }
                }

                hdr->pcm_write_pos = (pos + write_frames) % cap;
                hdr->pcm_frames = write_frames;

                LARGE_INTEGER now;
                QueryPerformanceCounter(&now);
                hdr->timestamp_us = (uint64_t)((now.QuadPart - start.QuadPart) * 1000000 / freq.QuadPart);
                hdr->sequence++;
            }

            capture->lpVtbl->ReleaseBuffer(capture, frames_available);

            hr = capture->lpVtbl->GetNextPacketSize(capture, &packet_len);
            if (FAILED(hr)) { packet_len = 0; break; }
        }
    }

    /* ── Cleanup ───────────────────────────────────────── */
    fprintf(stderr, "whip-wasapi: shutting down\n");

    client->lpVtbl->Stop(client);
    CoTaskMemFree(fmt);
    capture->lpVtbl->Release(capture);
    client->lpVtbl->Release(client);
    device->lpVtbl->Release(device);
    enumerator->lpVtbl->Release(enumerator);
    CoUninitialize();

    whip_destroy(base, shm_handle);
    return 0;
}
