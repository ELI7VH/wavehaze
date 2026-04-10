# Vision Connector Handoff

**Target:** Build a service that runs ML vision models and writes results to shared memory for wavehaze to consume.

## What wavehaze expects

wavehaze reads a Windows shared memory region called `WaveHaze_Vision` (512 KB). It polls this region every frame. If the region exists and has valid magic bytes, wavehaze maps the data to shader uniforms and textures automatically.

No HTTP, no sockets, no IPC. Just shared memory. Fast, zero-copy.

## Shared Memory Spec

**Name:** `WaveHaze_Vision`
**Size:** 524,288 bytes (512 KB)
**Magic:** `0x56495332` ("VIS2")

### Memory Layout

```
Offset    Size        Content
0x0000    256 bytes   VisionHeader
0x0100    504 bytes   Hand landmarks (2 hands × 21 points × 3 floats)
0x0300    528 bytes   Pose landmarks (33 points × 4 floats)
0x0510    5616 bytes  Face landmarks (468 points × 3 floats) [optional]
0x1B00    307200 bytes  Segmentation mask (640×480 uint8)
```

### VisionHeader (256 bytes at 0x0000)

```c
struct VisionHeader {
    uint32_t magic;              // 0x56495332 ("VIS2")
    uint32_t version;            // 1
    uint32_t features;           // bitmask: 1=hands, 2=pose, 4=face, 8=mask, 16=gesture
    uint32_t flags;              // 0 (reserved)

    int64_t  sequence;           // increment every update (~30 Hz)
    uint64_t timestamp_us;       // microseconds since start

    char     source_name[32];    // "MediaPipe", "YOLOv8", etc.
    char     source_version[16]; // version string

    // --- offset 80 (0x50) ---
    uint32_t hand_count;         // 0, 1, or 2
    uint32_t pose_detected;      // 0 or 1
    uint32_t face_detected;      // 0 or 1
    uint32_t mask_w;             // 640
    uint32_t mask_h;             // 480
    uint32_t gesture_left;       // enum below
    uint32_t gesture_right;      // enum below

    float    hand_spread_l;      // 0..1 how open left hand is
    float    hand_spread_r;      // 0..1 how open right hand is
    float    body_height;        // 0..1 normalized body height in frame
    float    body_center_x;      // 0..1 body center x
    float    body_center_y;      // 0..1 body center y

    float    _pad[8];
};
```

### Gesture Enum

```
0 = none
1 = open hand
2 = closed fist
3 = pinch
4 = point (index finger)
5 = peace sign
```

### Hand Landmarks (at 0x0100)

Two hands, 21 landmarks each (MediaPipe hand model). Each landmark:

```c
struct Point3 {
    float x;           // 0..1, left to right in frame
    float y;           // 0..1, top to bottom
    float confidence;  // 0..1
};
```

- Left hand: 21 points starting at offset `0x0100`
- Right hand: 21 points starting at offset `0x0100 + (21 × 12)`

Landmark indices follow MediaPipe convention:
```
0=wrist, 4=thumb_tip, 8=index_tip, 12=middle_tip, 16=ring_tip, 20=pinky_tip
```

### Pose Landmarks (at 0x0300)

33 landmarks (MediaPipe pose model). Each:

```c
struct Point4 {
    float x, y, z;     // 0..1 normalized
    float confidence;   // 0..1
};
```

### Segmentation Mask (at 0x1B00)

- 640×480 uint8 array
- 0 = background, 255 = person
- Row-major, top-left origin
- If the camera resolution differs, resize to 640×480 before writing

## What wavehaze does with this data

### Shader Uniforms (set every frame)

```glsl
uniform float iHandCount;       // 0, 1, or 2
uniform float iPoseDetected;    // 0 or 1
uniform float iHandSpreadL;     // 0..1
uniform float iHandSpreadR;     // 0..1
uniform float iGestureL;        // gesture enum as float
uniform float iGestureR;
uniform vec2  iHandPosL;        // index fingertip (landmark 8) position
uniform vec2  iHandPosR;
uniform float iBodyCenterX;     // 0..1
uniform float iBodyCenterY;
uniform float iBodyHeight;      // 0..1
```

### Shader Textures

```glsl
uniform sampler2D iChannel4;    // segmentation mask (R channel, 640x480)
```

Shaders sample the mask like:
```glsl
float mask = texture(iChannel4, uv).r;  // 0=bg, 1=person
```

## How to write the connector (Python)

### Windows shared memory via ctypes

```python
import ctypes
import struct

kernel32 = ctypes.windll.kernel32

SHM_NAME = b"WaveHaze_Vision"
SHM_SIZE = 512 * 1024
MAGIC = 0x56495332

# Create
handle = kernel32.CreateFileMappingA(
    ctypes.c_void_p(-1).value, None, 0x04,  # PAGE_READWRITE
    0, SHM_SIZE, SHM_NAME
)
base = kernel32.MapViewOfFile(handle, 0xF001F, 0, 0, SHM_SIZE)  # FILE_MAP_ALL_ACCESS

# Write header
header = struct.pack('<IIII', MAGIC, 1, features_bitmask, 0)
ctypes.memmove(base, header, len(header))

# Write hand landmarks at offset 0x0100
for i, landmark in enumerate(hand_landmarks):
    data = struct.pack('<fff', landmark.x, landmark.y, landmark.visibility)
    ctypes.memmove(base + 0x0100 + i * 12, data, 12)

# Write segmentation mask at offset 0x1B00
mask_bytes = mask_uint8_640x480.tobytes()
ctypes.memmove(base + 0x1B00, mask_bytes, len(mask_bytes))

# Increment sequence (offset 16)
seq += 1
ctypes.memmove(base + 16, struct.pack('<q', seq), 8)

# On shutdown: zero the magic
ctypes.memmove(base, struct.pack('<I', 0), 4)
kernel32.UnmapViewOfFile(base)
kernel32.CloseHandle(handle)
```

### Update rate

- Write at ~30 Hz (match display framerate)
- wavehaze detects updates via `sequence` field changes
- If sequence hasn't changed, wavehaze reuses last data (zero cost)

## Models to run

Pick whatever works for your setup. wavehaze doesn't care about the model, only the output format.

| Feature | Suggested Model | Notes |
|---------|----------------|-------|
| Hand tracking | MediaPipe Hands | 21 landmarks per hand, runs on CPU fine |
| Pose estimation | MediaPipe Pose | 33 landmarks, includes visibility |
| Segmentation | MediaPipe Selfie Segmentation | Fast, good enough for real-time |
| Face mesh | MediaPipe Face Mesh | 468 landmarks [optional, wavehaze doesn't use yet] |

Future: YOLO, MoveNet, custom models — as long as the output maps to the struct above, wavehaze doesn't care.

## Feature flags

Set `features` bitmask in header to tell wavehaze what data is populated:

```
0x01  HANDS    — hand landmark data is valid
0x02  POSE     — pose landmark data is valid
0x04  FACE     — face landmark data is valid
0x08  MASK     — segmentation mask is valid
0x10  GESTURE  — gesture enum fields are valid
```

Only populate and flag what you're actually running. wavehaze checks flags before reading each section.

## Lifecycle

1. Connector starts, creates shared memory, writes header with magic
2. Connector runs inference loop, updates landmarks + mask + sequence
3. wavehaze finds the shared memory (polls every 5 seconds), starts reading
4. Connector stops → zeros magic byte → wavehaze detects and shows "vision: not connected"

Connector can restart anytime. wavehaze will reconnect automatically.

## Reference implementation

`connectors/vision-mediapipe/vision_connector.py` in the wavehaze repo has a working MediaPipe implementation. It's a single Python file — move it to your ML repo and adapt as needed.

## Header file

`src/vision.h` in the wavehaze repo has the complete C struct definitions and helper functions. If you're writing a C/C++ connector instead of Python, just `#include "vision.h"`.
