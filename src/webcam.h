/*
 * webcam.h — Minimal webcam capture for wavehaze (Windows Media Foundation)
 *
 * Single-header webcam capture. Provides RGBA frames for use as iChannel2.
 *
 * Usage:
 *   WebcamCtx cam = {0};
 *   if (webcam_open(&cam, 0, 640, 480) == 0) {
 *       // In render loop:
 *       if (webcam_poll(&cam)) {
 *           // cam.pixels has RGBA data, cam.width x cam.height
 *           glTexSubImage2D(..., cam.width, cam.height, GL_RGBA, GL_UNSIGNED_BYTE, cam.pixels);
 *       }
 *   }
 *   webcam_close(&cam);
 */

#ifndef WEBCAM_H
#define WEBCAM_H

#include <stdint.h>

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

typedef struct {
    IMFSourceReader *reader;
    uint8_t         *pixels;       /* RGBA, width * height * 4 */
    int              width;
    int              height;
    int              active;
    int              new_frame;    /* set to 1 when new frame available */
    CRITICAL_SECTION lock;
} WebcamCtx;

static inline int webcam_open(WebcamCtx *ctx, int device_index, int req_w, int req_h)
{
    memset(ctx, 0, sizeof(*ctx));
    InitializeCriticalSection(&ctx->lock);

    HRESULT hr;

    /* Init Media Foundation */
    hr = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
    if (FAILED(hr)) return -1;

    /* Enumerate video capture devices */
    IMFAttributes *config = NULL;
    hr = MFCreateAttributes(&config, 1);
    if (FAILED(hr)) { MFShutdown(); return -1; }

    hr = config->lpVtbl->SetGUID(config,
        &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
        &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (FAILED(hr)) { config->lpVtbl->Release(config); MFShutdown(); return -1; }

    IMFActivate **devices = NULL;
    UINT32 device_count = 0;
    hr = MFEnumDeviceSources(config, &devices, &device_count);
    config->lpVtbl->Release(config);

    if (FAILED(hr) || device_count == 0) {
        fprintf(stderr, "webcam: no video capture devices found\n");
        MFShutdown();
        return -1;
    }

    if (device_index >= (int)device_count) device_index = 0;

    /* Activate the device */
    IMFMediaSource *source = NULL;
    hr = devices[device_index]->lpVtbl->ActivateObject(devices[device_index],
        &IID_IMFMediaSource, (void **)&source);

    /* Get device name for logging */
    WCHAR *name_w = NULL;
    UINT32 name_len = 0;
    devices[device_index]->lpVtbl->GetAllocatedString(devices[device_index],
        &MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name_w, &name_len);
    if (name_w) {
        char name[128];
        WideCharToMultiByte(CP_UTF8, 0, name_w, -1, name, 128, NULL, NULL);
        fprintf(stderr, "webcam: using device: %s\n", name);
        CoTaskMemFree(name_w);
    }

    /* Release device list */
    for (UINT32 i = 0; i < device_count; i++)
        devices[i]->lpVtbl->Release(devices[i]);
    CoTaskMemFree(devices);

    if (FAILED(hr) || !source) { MFShutdown(); return -1; }

    /* Create source reader */
    IMFAttributes *reader_attrs = NULL;
    MFCreateAttributes(&reader_attrs, 1);

    hr = MFCreateSourceReaderFromMediaSource(source, reader_attrs, &ctx->reader);
    if (reader_attrs) reader_attrs->lpVtbl->Release(reader_attrs);
    source->lpVtbl->Release(source);

    if (FAILED(hr)) { MFShutdown(); return -1; }

    /* Request RGB32 output */
    IMFMediaType *out_type = NULL;
    MFCreateMediaType(&out_type);
    out_type->lpVtbl->SetGUID(out_type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    out_type->lpVtbl->SetGUID(out_type, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
    hr = ctx->reader->lpVtbl->SetCurrentMediaType(ctx->reader,
        (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, out_type);
    out_type->lpVtbl->Release(out_type);

    if (FAILED(hr)) {
        fprintf(stderr, "webcam: failed to set RGB32 output\n");
        ctx->reader->lpVtbl->Release(ctx->reader);
        ctx->reader = NULL;
        MFShutdown();
        return -1;
    }

    /* Get actual output dimensions */
    IMFMediaType *actual = NULL;
    ctx->reader->lpVtbl->GetCurrentMediaType(ctx->reader,
        (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &actual);
    if (actual) {
        UINT64 frame_size = 0;
        actual->lpVtbl->GetUINT64(actual, &MF_MT_FRAME_SIZE, &frame_size);
        ctx->width  = (int)(frame_size >> 32);
        ctx->height = (int)(frame_size & 0xFFFFFFFF);
        actual->lpVtbl->Release(actual);
    }

    if (ctx->width == 0 || ctx->height == 0) {
        ctx->width = req_w;
        ctx->height = req_h;
    }

    fprintf(stderr, "webcam: capture at %dx%d\n", ctx->width, ctx->height);

    ctx->pixels = (uint8_t *)calloc(ctx->width * ctx->height * 4, 1);
    if (!ctx->pixels) {
        ctx->reader->lpVtbl->Release(ctx->reader);
        ctx->reader = NULL;
        MFShutdown();
        return -1;
    }

    ctx->active = 1;
    return 0;
}

static inline int webcam_poll(WebcamCtx *ctx)
{
    if (!ctx->active || !ctx->reader) return 0;

    DWORD flags = 0;
    IMFSample *sample = NULL;
    HRESULT hr = ctx->reader->lpVtbl->ReadSample(ctx->reader,
        (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM,
        0, NULL, &flags, NULL, &sample);

    if (FAILED(hr) || !sample) return 0;

    if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
        sample->lpVtbl->Release(sample);
        return 0;
    }

    IMFMediaBuffer *buffer = NULL;
    hr = sample->lpVtbl->ConvertToContiguousBuffer(sample, &buffer);
    if (SUCCEEDED(hr) && buffer) {
        BYTE *data = NULL;
        DWORD len = 0;
        hr = buffer->lpVtbl->Lock(buffer, &data, NULL, &len);
        if (SUCCEEDED(hr) && data) {
            int size = ctx->width * ctx->height * 4;
            if ((int)len >= size) {
                /* MF gives BGRA, convert to RGBA and flip vertically */
                EnterCriticalSection(&ctx->lock);
                for (int y = 0; y < ctx->height; y++) {
                    int src_row = (ctx->height - 1 - y);  /* flip */
                    uint8_t *src = data + src_row * ctx->width * 4;
                    uint8_t *dst = ctx->pixels + y * ctx->width * 4;
                    for (int x = 0; x < ctx->width; x++) {
                        dst[x*4 + 0] = src[x*4 + 2]; /* R */
                        dst[x*4 + 1] = src[x*4 + 1]; /* G */
                        dst[x*4 + 2] = src[x*4 + 0]; /* B */
                        dst[x*4 + 3] = 255;           /* A */
                    }
                }
                ctx->new_frame = 1;
                LeaveCriticalSection(&ctx->lock);
            }
            buffer->lpVtbl->Unlock(buffer);
        }
        buffer->lpVtbl->Release(buffer);
    }
    sample->lpVtbl->Release(sample);

    return ctx->new_frame;
}

static inline void webcam_close(WebcamCtx *ctx)
{
    ctx->active = 0;
    if (ctx->reader) {
        ctx->reader->lpVtbl->Release(ctx->reader);
        ctx->reader = NULL;
    }
    if (ctx->pixels) {
        free(ctx->pixels);
        ctx->pixels = NULL;
    }
    DeleteCriticalSection(&ctx->lock);
    MFShutdown();
}

#endif /* _WIN32 */
#endif /* WEBCAM_H */
