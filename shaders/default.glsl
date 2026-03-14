#version 330 core
out vec4 fragColor;

uniform float     iTime;          // seconds since start
uniform float     iTimeDelta;     // frame delta in seconds
uniform vec2      iResolution;    // window size in pixels
uniform sampler2D iChannel0;      // 512x2 audio texture:
                                  //   row 0 (y=0.25) = waveform, range -1..1
                                  //   row 1 (y=0.75) = FFT magnitude, range 0..1
                                  //   x axis = sample/bin index (0..1 maps to 512 values)
uniform float     iBass;          // 0-1, energy in 0-200 Hz
uniform float     iMid;           // 0-1, energy in 200-2000 Hz
uniform float     iHigh;          // 0-1, energy in 2000-20000 Hz
uniform float     iPeak;          // 0-1, peak amplitude
uniform float     iRMS;           // 0-1, RMS level

// WaveLoop palette
const vec3 BLUE = vec3(0.302, 0.549, 0.902);   // #4D8CE6
const vec3 PINK = vec3(0.902, 0.400, 0.549);   // #E6668C
const vec3 DIM  = vec3(0.08, 0.08, 0.12);

// Hash for pseudo-random particle positions
float hash(float n) { return fract(sin(n) * 43758.5453); }

void main() {
    vec2 uv = gl_FragCoord.xy / iResolution.xy;
    vec2 p  = (gl_FragCoord.xy - 0.5 * iResolution.xy) / iResolution.y;
    float r = length(p);

    // ── Dark background with breathing ──
    float breath = 0.5 + 0.5 * sin(iTime * 0.4);
    vec3 col = DIM * (0.8 + 0.2 * breath + iRMS * 0.6);

    // ── Breathing concentric rings (screensaver #2 style) ──
    float breathR = 0.6 + 0.4 * breath;
    for (int i = 0; i < 4; i++) {
        float baseR = (0.08 + float(i) * 0.07) * (breathR + float(i) * 0.04);
        baseR += iBass * 0.06;
        float ring = abs(r - baseR);
        float glow = 0.0015 / (ring + 0.0015);
        float fade = 1.0 - float(i) * 0.2;
        col += BLUE * glow * 0.12 * fade;
    }

    // ── Waveform (screensaver #0 / #3 style — dual wave) ──
    float wave1 = texture(iChannel0, vec2(uv.x, 0.25)).r;
    float wave2 = texture(iChannel0, vec2(fract(uv.x + 0.3), 0.25)).r;

    // Main wave — blue
    float wY1 = 0.5 + wave1 * 0.15 * (1.0 + iPeak * 0.5);
    float d1  = abs(uv.y - wY1);
    float g1  = 0.002 / (d1 + 0.002);
    col += BLUE * g1 * 0.7;

    // Trailing ghost wave — shifted, dimmer
    float phase = iTime * 0.4;
    float wY2 = 0.5 + wave2 * 0.12 * (1.0 + iPeak * 0.3);
    wY2 += 0.01 * sin(phase);
    float d2 = abs(uv.y - wY2);
    float g2 = 0.0015 / (d2 + 0.0015);
    col += PINK * g2 * 0.35;

    // White interference highlight where waves overlap
    float wDiff = abs(wY1 - wY2);
    if (wDiff < 0.02) {
        float mid = (wY1 + wY2) * 0.5;
        float dMid = abs(uv.y - mid);
        float ig = 0.001 / (dMid + 0.001);
        col += vec3(1.0) * ig * 0.15 * (1.0 - wDiff / 0.02);
    }

    // ── Drifting particles (screensaver #1 style) ──
    for (int i = 0; i < 40; i++) {
        float seed = float(i) * 137.0 + 47.0;
        float speed = 1.0 + hash(seed) * 0.5;
        float sx = sin(seed + iTime * 0.15 * speed);
        float sy = sin(seed * 1.7 + iTime * 0.12 * speed);
        vec2 pp = vec2(sx, sy) * 0.42;

        // Audio reactivity: bass pushes particles outward
        pp *= 1.0 + iBass * 0.3;

        float dist = length(p - pp);
        float blink = 0.4 + 0.6 * (0.5 + 0.5 * sin(seed * 2.3 + iTime * 1.5));

        // Size: some particles are bigger
        float sz = (mod(float(i), 3.0) == 0.0) ? 0.005 : 0.003;
        sz *= 1.0 + iHigh * 0.5;

        float pg = sz / (dist + sz);
        col += BLUE * pg * 0.08 * blink;
    }

    // ── Subtle FFT glow along bottom ──
    if (uv.y < 0.15) {
        float fft = texture(iChannel0, vec2(uv.x, 0.75)).r;
        float barH = fft * 0.15;
        if (uv.y < barH) {
            float t = uv.y / max(barH, 0.001);
            vec3 barCol = mix(BLUE, PINK, t * t + iMid * 0.3);
            col += barCol * 0.3 * fft;
        }
    }

    // ── Vignette ──
    col *= 1.0 - 0.5 * dot(uv - 0.5, uv - 0.5) * 2.5;

    fragColor = vec4(col, 1.0);
}
