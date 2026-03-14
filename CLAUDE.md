# wavehaze

Standalone GLSL audio visualizer that connects to any audio source via WHIP (WaveHaze Input Protocol).

## Architecture

```
[Audio Source] → [WHIP Connector] → shared memory → [wavehaze] → OpenGL shader
                                                   → [codewave] → LLM recipe → GLSL
```

- **wavehaze** (`src/wavehaze.c`) — C program, reads WHIP shared memory, renders fragment shaders
- **codewave** (`codewave/`) — Python agent, uses local LLMs to generate/modify shader recipes
- **connectors** (`connectors/`) — small programs that bridge audio sources to WHIP

## WHIP Protocol

See `WHIP.md` for full spec. Key points:
- Shared memory name: `WaveHaze_WHIP`
- Header: `src/whip.h` (single-header, include in both connectors and wavehaze)
- Tiers: 0 (PCM only), 1 (+ bands/features), 2 (+ transport/FX)

## Connectors

| Connector | Source | Tier | Status |
|-----------|--------|------|--------|
| whip-wasapi | System audio (loopback) | 0 | Ready |
| whip-waveloop | WaveLoop X1 Viz shared memory | 2 | Ready |
| whip-asio | ASIO audio interface | 0 | Needs ASIO SDK |

## Build

```bash
cmake -B build -G "Visual Studio 17 2022"
cmake --build build --config Release
```

Produces: `wavehaze.exe`, `whip-wasapi.exe`, `whip-waveloop.exe`

## Usage

1. Start a connector: `whip-wasapi.exe` (or `whip-waveloop.exe` if WaveLoop is running)
2. Start wavehaze: `wavehaze.exe -s shaders/default.glsl`
3. Tab to open chat overlay, type shader instructions

## Shader Uniforms

```glsl
uniform float     iTime, iTimeDelta;
uniform vec2      iResolution;
uniform sampler2D iChannel0;    // 512x2 audio texture (row 0: waveform, row 1: FFT)
uniform sampler2D iChannel1;    // previous frame (feedback)
uniform float     iBass, iMid, iHigh, iPeak, iRMS;
```
