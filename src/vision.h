/*
 * vision.h — Computer vision input protocol for wavehaze
 *
 * Shared memory protocol for ML vision data: hand tracking, pose
 * estimation, body segmentation. External processes (Python + MediaPipe,
 * OpenPose, etc.) write to this region, wavehaze reads it and maps
 * to shader uniforms and textures.
 *
 * Architecture:
 *   [Python + MediaPipe] → writes shared memory → [wavehaze reads]
 *
 * The vision connector is a separate process. This keeps wavehaze
 * lean C while the ML stuff runs in Python with GPU acceleration.
 *
 * Shared memory name: "WaveHaze_Vision"
 * Total size: ~2MB (enough for landmarks + segmentation mask)
 *
 * Data layout:
 *   0x0000  VisionHeader (256 bytes)
 *   0x0100  Hand landmarks (2 hands × 21 points × 3 floats = 504 bytes)
 *   0x0300  Pose landmarks (33 points × 4 floats = 528 bytes)
 *   0x0510  Face landmarks (468 points × 3 floats = 5616 bytes)
 *   0x1B00  Segmentation mask (up to 640×480 uint8 = 307,200 bytes)
 *   Total: ~310 KB used, pad to 512 KB for future
 *
 * Shader uniforms provided:
 *   iHandL[21]     — left hand landmarks (vec3: x, y, confidence)
 *   iHandR[21]     — right hand landmarks
 *   iHandCount     — number of detected hands (0, 1, or 2)
 *   iPose[33]      — body pose landmarks (vec4: x, y, z, confidence)
 *   iPoseDetected  — 1.0 if pose is detected
 *   iChannel3      — segmentation mask texture (R8, 640x480)
 *
 * Coordinates: normalized 0..1 (top-left origin), matching webcam frame
 */

#ifndef VISION_H
#define VISION_H

#include <stdint.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#endif

/* ── Constants ──────────────────────────────────────────── */

#define VISION_MAGIC          0x56495332u  /* "VIS2" */
#define VISION_VERSION        1
#define VISION_SHM_NAME       "WaveHaze_Vision"
#define VISION_SHM_SIZE       (512 * 1024)   /* 512 KB */

#define VISION_HEADER_OFFSET  0x0000
#define VISION_HANDS_OFFSET   0x0100
#define VISION_POSE_OFFSET    0x0300
#define VISION_FACE_OFFSET    0x0510
#define VISION_MASK_OFFSET    0x1B00

#define VISION_HAND_POINTS    21
#define VISION_POSE_POINTS    33
#define VISION_FACE_POINTS    468
#define VISION_MASK_W         640
#define VISION_MASK_H         480

/* ── Feature flags (bitmask in header.features) ─────────── */

#define VISION_HAS_HANDS      (1 << 0)
#define VISION_HAS_POSE       (1 << 1)
#define VISION_HAS_FACE       (1 << 2)
#define VISION_HAS_MASK       (1 << 3)
#define VISION_HAS_GESTURE    (1 << 4)

/* ── Header ─────────────────────────────────────────────── */

typedef struct {
    uint32_t    magic;              /* VISION_MAGIC */
    uint32_t    version;            /* VISION_VERSION */
    uint32_t    features;           /* bitmask of VISION_HAS_* */
    uint32_t    flags;              /* reserved */

    volatile int64_t sequence;      /* incremented every update */
    uint64_t    timestamp_us;       /* µs since connector start */

    char        source_name[32];    /* "MediaPipe", "OpenPose", etc. */
    char        source_version[16];

    /* Detection counts */
    uint32_t    hand_count;         /* 0, 1, or 2 */
    uint32_t    pose_detected;      /* 0 or 1 */
    uint32_t    face_detected;      /* 0 or 1 */
    uint32_t    mask_w;             /* actual mask width */
    uint32_t    mask_h;             /* actual mask height */

    /* Gesture recognition (simple) */
    uint32_t    gesture_left;       /* enum: 0=none, 1=open, 2=closed, 3=pinch, 4=point, 5=peace */
    uint32_t    gesture_right;

    /* Aggregate metrics for easy shader use */
    float       hand_spread_l;     /* 0..1, how open is left hand */
    float       hand_spread_r;     /* 0..1, how open is right hand */
    float       body_height;       /* 0..1, normalized body height in frame */
    float       body_center_x;     /* 0..1, body center x */
    float       body_center_y;     /* 0..1, body center y */

    float       _pad[8];

    /* 256 bytes total */
} VisionHeader;

/* ── Hand landmark (21 points per hand) ─────────────────── */

typedef struct {
    float x;            /* 0..1, left to right */
    float y;            /* 0..1, top to bottom */
    float confidence;   /* 0..1 */
} VisionPoint3;

/* ── Pose landmark (33 points, MediaPipe compatible) ────── */

typedef struct {
    float x;
    float y;
    float z;            /* depth, 0..1 */
    float confidence;
} VisionPoint4;

/* ── Data accessors ─────────────────────────────────────── */

static inline VisionHeader *vision_header(void *base) {
    return (VisionHeader *)((uint8_t *)base + VISION_HEADER_OFFSET);
}

static inline VisionPoint3 *vision_hand_left(void *base) {
    return (VisionPoint3 *)((uint8_t *)base + VISION_HANDS_OFFSET);
}

static inline VisionPoint3 *vision_hand_right(void *base) {
    return (VisionPoint3 *)((uint8_t *)base + VISION_HANDS_OFFSET +
                            VISION_HAND_POINTS * sizeof(VisionPoint3));
}

static inline VisionPoint4 *vision_pose(void *base) {
    return (VisionPoint4 *)((uint8_t *)base + VISION_POSE_OFFSET);
}

static inline VisionPoint3 *vision_face(void *base) {
    return (VisionPoint3 *)((uint8_t *)base + VISION_FACE_OFFSET);
}

static inline uint8_t *vision_mask(void *base) {
    return (uint8_t *)base + VISION_MASK_OFFSET;
}

static inline int vision_valid(void *base) {
    return base && vision_header(base)->magic == VISION_MAGIC;
}

/* ── Platform-specific create/open ──────────────────────── */

#ifdef _WIN32

static inline void *vision_create(HANDLE *out_handle) {
    HANDLE h = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL,
                                   PAGE_READWRITE, 0, VISION_SHM_SIZE, VISION_SHM_NAME);
    if (!h) return NULL;
    void *base = MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, VISION_SHM_SIZE);
    if (!base) { CloseHandle(h); return NULL; }
    if (out_handle) *out_handle = h;
    return base;
}

static inline void *vision_open(HANDLE *out_handle) {
    HANDLE h = OpenFileMappingA(FILE_MAP_READ, FALSE, VISION_SHM_NAME);
    if (!h) return NULL;
    void *base = MapViewOfFile(h, FILE_MAP_READ, 0, 0, VISION_SHM_SIZE);
    if (!base) { CloseHandle(h); return NULL; }
    if (out_handle) *out_handle = h;
    return base;
}

static inline void vision_close(void *base, HANDLE handle) {
    if (base) UnmapViewOfFile(base);
    if (handle) CloseHandle(handle);
}

static inline void vision_destroy(void *base, HANDLE handle) {
    if (base) {
        vision_header(base)->magic = 0;
        UnmapViewOfFile(base);
    }
    if (handle) CloseHandle(handle);
}

#endif /* _WIN32 */

/* ── Writer helper for connectors ───────────────────────── */

static inline void vision_init_header(void *base, const char *name, uint32_t features) {
    VisionHeader *hdr = vision_header(base);
    memset(base, 0, VISION_SHM_SIZE);
    hdr->magic = VISION_MAGIC;
    hdr->version = VISION_VERSION;
    hdr->features = features;
    hdr->mask_w = VISION_MASK_W;
    hdr->mask_h = VISION_MASK_H;
    strncpy(hdr->source_name, name, 31);
}

#endif /* VISION_H */
