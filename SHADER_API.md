# Wavehaze Shader API

This document describes how external tools (LLMs, editors, scripts) can modify wavehaze shaders at runtime.

Wavehaze exposes a simple HTTP endpoint for shader editing. Any tool that can make HTTP POST requests can be a shader editor — Claude Code, codewave, a VS Code extension, a custom script, etc.

## Quick Start

wavehaze listens on a configurable endpoint (default `http://127.0.0.1:7778`).

### Edit a shader (recipe mode)

```
POST /recipe
Content-Type: application/json

{
  "instruction": "add some fire particles with bass reactivity",
  "file": "C:/path/to/shader.glsl"
}
```

Response:
```json
{
  "success": true,
  "message": "Shader updated",
  "file": "C:/path/to/shader.glsl"
}
```

### Write a shader directly

```
POST /shader
Content-Type: application/json

{
  "file": "C:/path/to/shader.glsl",
  "glsl": "#version 330 core\nout vec4 fragColor;\nvoid main() { ... }"
}
```

### Get current state

```
GET /state
```

Response:
```json
{
  "shader_file": "C:/path/to/shader.glsl",
  "audio_connected": true,
  "audio_source": "WASAPI Loopback",
  "webcam_active": false,
  "inputs": {
    "iChannel0": "audio (512x2 R32F)",
    "iChannel1": "previous frame (feedback)",
    "iChannel2": "webcam (if active)",
    "iChannel3": "reserved"
  },
  "uniforms": {
    "iTime": 142.5,
    "iBass": 0.42,
    "iMid": 0.18,
    "iHigh": 0.05,
    "iPeak": 0.67,
    "iRMS": 0.23
  }
}
```

### List available inputs

```
GET /inputs
```

Response:
```json
{
  "audio": { "connected": true, "source": "WASAPI Loopback", "tier": 0 },
  "webcam": { "active": false, "device": null },
  "feedback": { "active": true }
}
```

### Toggle inputs

```
POST /inputs
Content-Type: application/json

{
  "webcam": true,
  "feedback": true
}
```

## Shader Interface

Your GLSL fragment shader receives these uniforms and textures. Declare only what you use.

### Uniforms

```glsl
// Always available
uniform float     iTime;          // seconds since start
uniform float     iTimeDelta;     // frame delta (seconds)
uniform vec2      iResolution;    // window size (pixels)

// Audio (from WHIP connector)
uniform float     iBass;          // 0-1, low frequency energy
uniform float     iMid;           // 0-1, mid frequency energy
uniform float     iHigh;          // 0-1, high frequency energy
uniform float     iPeak;          // 0-1, peak amplitude
uniform float     iRMS;           // 0-1, RMS loudness

// Extended audio (Tier 1+ WHIP connectors)
uniform float     iSub;           // 0-1, sub-bass (<80 Hz)
uniform float     iBrightness;    // 0-1, HF energy ratio
uniform float     iOnset;         // 0-1, transient strength
uniform float     iEnergyDelta;   // -1 to 1, energy rate of change

// Transport (Tier 2 WHIP connectors)
uniform float     iBPM;           // beats per minute (0 if unknown)
uniform float     iBeatPhase;     // 0-1 ramp per beat
uniform float     iPlaying;       // 0 or 1
uniform float     iSpeed;         // playback speed multiplier
```

### Textures

```glsl
uniform sampler2D iChannel0;      // Audio: 512x2 R32F
                                  //   row 0 (y≈0.25): waveform, -1 to 1
                                  //   row 1 (y≈0.75): FFT magnitude, 0 to 1

uniform sampler2D iChannel1;      // Previous frame (ping-pong FBO, for feedback/trails)

uniform sampler2D iChannel2;      // Webcam (RGBA, if enabled)

uniform sampler2D iChannel3;      // Reserved for future inputs
```

### Sampling examples

```glsl
// Waveform (time domain)
float wave = texture(iChannel0, vec2(uv.x, 0.25)).r;

// FFT (frequency domain, 256 bins in left half)
float fft = texture(iChannel0, vec2(freq * 0.5, 0.75)).r;

// Previous frame (feedback)
vec4 prev = texture(iChannel1, uv);

// Webcam
vec4 cam = texture(iChannel2, uv);
```

### Shader requirements

- First line: `#version 330 core`
- Second line: `out vec4 fragColor;`
- Must have `void main() { ... }` writing to `fragColor`
- Use `gl_FragCoord.xy` for pixel position
- GLSL 330 only — no compute, SSBO, or image load/store

## Error Handling

| Code | Meaning |
|------|---------|
| 200 | Success |
| 400 | Bad request (missing fields, invalid JSON) |
| 422 | Shader failed to compile (error in response body) |
| 500 | Internal error |

Compile error response:
```json
{
  "success": false,
  "error": "compile_error",
  "message": "0:15: error: undeclared identifier 'foo'"
}
```

## Connecting Your LLM

If you're using Claude Code, Cursor, or any LLM-powered editor:

1. Point your tool at this file for context
2. Have it `GET /state` to see current shader + inputs
3. Have it `POST /shader` with the full GLSL source
4. wavehaze hot-reloads automatically

The tool doesn't need to know about recipes, components, or any internal format — it just writes valid GLSL that uses the uniforms and textures above.

## Configuration

wavehaze reads `wavehaze.json` (next to the exe, or `~/.wavehaze.json`) for endpoint config:

```json
{
  "api_port": 7778,
  "shader_editor": {
    "endpoint": "http://127.0.0.1:7777/recipe",
    "model": "auto"
  }
}
```

When the user types in the chat overlay, wavehaze forwards the message to `shader_editor.endpoint`. This can be codewave, a custom API, or any service that accepts the `/recipe` POST format and returns `{"success": true}` after writing the shader file.
