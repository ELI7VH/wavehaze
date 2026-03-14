# wavehaze

Standalone GLSL audio visualizer hub. Connects to any audio source, any LLM shader editor, and optional webcam — all via open protocols.

## Architecture

```
[Audio Source] → [WHIP Connector] → shared memory ─┐
[Webcam] ───────────────────────────────────────────┤
                                                    ├→ [wavehaze] → OpenGL shader
[LLM Tool] ← HTTP (SHADER_API.md) ─────────────────┘
```

- **wavehaze** (`src/wavehaze.c`) — C program, visualization hub
- **connectors** (`connectors/`) — small programs that bridge audio sources to WHIP
- **Shader editing** is external — any tool that speaks the Shader API (see `SHADER_API.md`)

## Key Specs

| Spec | File | Purpose |
|------|------|---------|
| WHIP | `WHIP.md` + `src/whip.h` | Audio input protocol (shared memory) |
| Shader API | `SHADER_API.md` | HTTP API for external shader editors |
| Config | `wavehaze.example.json` | Runtime configuration |

## Connectors

| Connector | Source | Tier |
|-----------|--------|------|
| whip-wasapi | System audio (WASAPI loopback) | 0 |
| whip-waveloop | WaveLoop X1 Viz shared memory | 2 |
| whip-asio | ASIO audio interface | 0 |

## Inputs (Shader Channels)

| Channel | Source | Notes |
|---------|--------|-------|
| iChannel0 | Audio (512x2 R32F) | Row 0: waveform, Row 1: FFT |
| iChannel1 | Previous frame | Feedback/trails (ping-pong FBO) |
| iChannel2 | Webcam (RGBA) | Enabled with `-w` flag |
| iChannel3 | Reserved | Future expansion |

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
```

## Build

```bash
cmake -B build -G "Visual Studio 17 2022"
cmake --build build --config Release
```

## Usage

```bash
# 1. Start audio connector
whip-wasapi.exe                    # system audio
whip-waveloop.exe                  # if WaveLoop is running

# 2. Start wavehaze
wavehaze.exe -s shaders/default.glsl
wavehaze.exe -s shaders/default.glsl -w    # with webcam

# 3. Tab to open chat, type shader instructions
```

## Writing a WHIP Connector

A connector is a standalone program that captures audio and writes to WHIP shared memory. See `WHIP.md` for the full spec. Minimum viable connector:

1. `#include "whip.h"`
2. `whip_create()` to create shared memory
3. `whip_init_header()` to set source name + sample rate
4. In your audio callback: `whip_write_pcm()` + increment `sequence`

That's it. ~50 lines of C for a Tier 0 connector.
