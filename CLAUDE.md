# wavehaze

Standalone GLSL visualization hub. Connects to any audio source, any LLM shader editor, webcam, video looper, and ML vision — all via open protocols.

## Architecture

```
[Audio Source] → [WHIP Connector] → shared memory ─┐
[Webcam] ───────────────────────────────────────────┤
[Video Looper] (webcam → record/loop/tile) ─────────┤
[Vision] → [MediaPipe Connector] → shared memory ──┤→ [wavehaze] → OpenGL shader
[System Audio] → built-in WASAPI loopback ──────────┤
[LLM Tool] ← HTTP (SHADER_API.md) ─────────────────┘
```

- **wavehaze** (`src/wavehaze.c`) — C program, visualization hub
- **connectors** (`connectors/`) — bridge external sources to wavehaze
- **Shader editing** is external — any tool that speaks the Shader API (see `SHADER_API.md`)

## Key Specs

| Spec | File | Purpose |
|------|------|---------|
| WHIP | `WHIP.md` + `src/whip.h` | Audio input protocol (shared memory) |
| Vision | `src/vision.h` | ML vision input protocol (shared memory) |
| Shader API | `SHADER_API.md` | HTTP API for external shader editors |
| Config | `wavehaze.example.json` | Runtime configuration |

## Connectors

| Connector | Source | Type |
|-----------|--------|------|
| whip-wasapi | System audio (WASAPI loopback) | Audio Tier 0 |
| whip-waveloop | WaveLoop X1 Viz shared memory | Audio Tier 2 |
| whip-asio | ASIO audio interface | Audio Tier 0 |
| vision-mediapipe | Hand/pose/segmentation via MediaPipe | Vision |

## Inputs (Shader Channels)

| Channel | Source | Notes |
|---------|--------|-------|
| iChannel0 | Audio (512x2 R32F) | Row 0: waveform, Row 1: FFT |
| iChannel1 | Previous frame | Feedback/trails (ping-pong FBO) |
| iChannel2 | Webcam (RGBA) | Enabled with `-w` flag |
| iChannel3 | Video looper (RGBA) | Tiled/looped webcam, `--loop` flag |
| iChannel4 | Segmentation mask (R8) | From vision connector |

## Uniforms

```glsl
// Core
uniform float iTime, iTimeDelta;
uniform vec2  iResolution;
uniform float iBass, iMid, iHigh, iPeak, iRMS;

// Extended (Tier 1+ WHIP)
uniform float iSub, iBrightness, iOnset, iEnergyDelta;
uniform float iBPM, iBeatPhase;

// Transport (Tier 2 WHIP)
uniform float iPlaying, iSpeed;

// Vision (from vision connector)
uniform float iHandCount;          // 0, 1, or 2
uniform float iPoseDetected;       // 0 or 1
uniform float iHandSpreadL;        // 0..1, how open left hand is
uniform float iHandSpreadR;        // 0..1, how open right hand is
uniform float iGestureL, iGestureR; // 0=none,1=open,2=fist,3=pinch,4=point,5=peace
uniform vec2  iHandPosL, iHandPosR; // index fingertip position (0..1)
uniform float iBodyCenterX, iBodyCenterY; // body center (0..1)
uniform float iBodyHeight;         // 0..1

// Video looper
uniform float iLoopActive;        // 1.0 when looping
uniform float iLoopPhase;         // 0..1 current loop position
```

## Build

```bash
cmake -B build -G "Visual Studio 17 2022"
cmake --build build --config Release
```

## Usage

```bash
# Simplest — system audio, no webcam
wavehaze.exe -s shaders/default.glsl

# With webcam
wavehaze.exe -s shaders/default.glsl -w

# With webcam + video looper
wavehaze.exe -s shaders/default.glsl -w --loop

# With external audio (start connector first)
whip-wasapi.exe &
wavehaze.exe -s shaders/default.glsl

# With vision (start connector first)
cd connectors/vision-mediapipe
python vision_connector.py --all
# In another terminal:
wavehaze.exe -s shaders/default.glsl -w

# Tab = toggle chat overlay
```

## Writing a WHIP Connector

A connector is a standalone program that captures audio and writes to WHIP shared memory. See `WHIP.md` for the full spec. Minimum viable connector:

1. `#include "whip.h"`
2. `whip_create()` to create shared memory
3. `whip_init_header()` to set source name + sample rate
4. In your audio callback: `whip_write_pcm()` + increment `sequence`

~50 lines of C for a Tier 0 connector.

## Writing a Vision Connector

Same pattern — write to `WaveHaze_Vision` shared memory. See `src/vision.h`:

1. `#include "vision.h"`
2. `vision_create()` to create shared memory
3. `vision_init_header()` with feature flags
4. Write landmarks/mask data, increment `sequence`

Reference implementation: `connectors/vision-mediapipe/vision_connector.py`

## Video Looper

Built-in webcam frame recorder/looper (`src/video_looper.h`):
- Records webcam frames into a ring buffer (up to 600 frames / 10s at 60fps)
- Loops arbitrary segments with clock sync (freerunning, BPM, or external beat_phase)
- Tiled output: NxM grid of loop instances at different phase offsets
- Output available as iChannel3 texture

Controlled via chat commands (planned): `loop 2s`, `loop 4 beats`, `tiles 3x3`, `stop loop`
