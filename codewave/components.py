"""
Shader effect components for the recipe system.
Each component is a proven GLSL snippet with parameterizable values.
"""

# Helper functions that components can require
HELPERS = {
    "hash": "float hash(float n) { return fract(sin(n) * 43758.5453); }",
    "palette": """vec3 palette(float t, vec3 a, vec3 b, vec3 c, vec3 d) {
    return a + b * cos(6.2832 * (c * t + d));
}""",
}

# Color mode presets — used in main() to compute col1/col2 from angle+time+fft
COLOR_MODES = {
    "rainbow": {
        "col1": "vec3(0.5) + 0.5 * cos(6.2832 * (hue + vec3(0.0, 0.33, 0.67)))",
        "col2": "vec3(0.5) + 0.5 * cos(6.2832 * (hue * 1.5 + vec3(0.1, 0.5, 0.8)))",
    },
    "blue_pink": {
        "col1": "mix(vec3(0.302, 0.549, 0.902), vec3(0.902, 0.400, 0.549), 0.5 + 0.5 * sin(hue * 6.2832))",
        "col2": "mix(vec3(0.902, 0.400, 0.549), vec3(0.302, 0.549, 0.902), 0.5 + 0.5 * sin(hue * 6.2832 + 1.0))",
    },
    "fire": {
        "col1": "mix(vec3(1.0, 0.2, 0.0), vec3(1.0, 0.8, 0.0), 0.5 + 0.5 * sin(hue * 6.2832))",
        "col2": "mix(vec3(1.0, 0.5, 0.0), vec3(1.0, 0.1, 0.0), 0.5 + 0.5 * sin(hue * 6.2832 + 2.0))",
    },
    "mono": {
        "col1": "vec3(1.0)",
        "col2": "vec3(0.7)",
    },
    "cyber": {
        "col1": "mix(vec3(0.0, 1.0, 0.8), vec3(1.0, 0.0, 1.0), 0.5 + 0.5 * sin(hue * 6.2832))",
        "col2": "mix(vec3(0.0, 0.5, 1.0), vec3(0.0, 1.0, 0.5), 0.5 + 0.5 * sin(hue * 6.2832 + 1.5))",
    },
}

# Audio bind expressions — maps bind name to GLSL uniform
AUDIO_EXPR = {
    "bass": "iBass",
    "mid": "iMid",
    "high": "iHigh",
    "peak": "iPeak",
    "rms": "iRMS",
    "none": "0.0",
}


def _audio(bind: str) -> str:
    return AUDIO_EXPR.get(bind, "0.0")


# ── Component definitions ──────────────────────────────────────

COMPONENTS = {
    "spiral": {
        "needs_helpers": [],
        "params": {
            "arms": {"type": "int", "default": 5, "min": 2, "max": 12},
            "speed": {"type": "float", "default": 0.3, "min": 0.05, "max": 2.0},
            "tightness": {"type": "float", "default": 12.0, "min": 4.0, "max": 30.0},
            "intensity": {"type": "float", "default": 0.5, "min": 0.1, "max": 1.0},
            "audio": {"type": "enum", "default": "bass", "options": ["bass", "mid", "high", "peak", "none"]},
        },
        "build": lambda p: f"""    // spiral
    float _sp_spin = iTime * ({p['speed']} + {_audio(p['audio'])} * 0.5);
    float _sp_arms = sin(a * {p['arms']}.0 - r * {p['tightness']} + _sp_spin) * 0.5 + 0.5;
    float _sp_arms2 = sin(a * {max(2, p['arms']-2)}.0 + r * {p['tightness'] * 0.7:.1f} - _sp_spin * 0.7) * 0.5 + 0.5;
    col += col1 * _sp_arms * {p['intensity']} * (1.0 + {_audio(p['audio'])} * 0.4);
    col += col2 * _sp_arms2 * {p['intensity'] * 0.5:.2f};""",
    },

    "rings": {
        "needs_helpers": [],
        "params": {
            "count": {"type": "int", "default": 4, "min": 2, "max": 8},
            "thickness": {"type": "float", "default": 0.0015, "min": 0.0005, "max": 0.005},
            "spacing": {"type": "float", "default": 0.07, "min": 0.03, "max": 0.15},
            "audio": {"type": "enum", "default": "bass", "options": ["bass", "mid", "high", "peak", "none"]},
        },
        "build": lambda p: f"""    // rings
    float _rng_breath = 0.6 + 0.4 * (0.5 + 0.5 * sin(iTime * 0.4));
    for (int i = 0; i < {p['count']}; i++) {{
        float _rng_r = (0.08 + float(i) * {p['spacing']}) * (_rng_breath + float(i) * 0.04);
        _rng_r += {_audio(p['audio'])} * 0.06;
        float _rng_d = abs(r - _rng_r);
        float _rng_g = {p['thickness']} / (_rng_d + {p['thickness']});
        float _rng_fade = 1.0 - float(i) * {1.0 / max(1, p['count']):.2f};
        col += col1 * _rng_g * 0.12 * _rng_fade;
    }}""",
    },

    "particles": {
        "needs_helpers": ["hash"],
        "params": {
            "count": {"type": "int", "default": 30, "min": 10, "max": 60},
            "size": {"type": "float", "default": 0.004, "min": 0.002, "max": 0.01},
            "drift_speed": {"type": "float", "default": 0.15, "min": 0.05, "max": 0.5},
            "spread": {"type": "float", "default": 0.42, "min": 0.2, "max": 0.8},
            "audio": {"type": "enum", "default": "bass", "options": ["bass", "mid", "high", "peak", "none"]},
        },
        "build": lambda p: f"""    // particles
    for (int i = 0; i < {p['count']}; i++) {{
        float _pt_seed = float(i) * 137.0 + 47.0;
        float _pt_spd = 1.0 + hash(_pt_seed) * 0.5;
        float _pt_sx = sin(_pt_seed + iTime * {p['drift_speed']} * _pt_spd);
        float _pt_sy = sin(_pt_seed * 1.7 + iTime * {p['drift_speed'] * 0.8:.3f} * _pt_spd);
        vec2 _pt_pp = vec2(_pt_sx, _pt_sy) * {p['spread']};
        _pt_pp *= 1.0 + {_audio(p['audio'])} * 0.15;
        float _pt_dist = length(p - _pt_pp);
        float _pt_blink = 0.4 + 0.6 * (0.5 + 0.5 * sin(_pt_seed * 2.3 + iTime * 1.5));
        float _pt_sz = (mod(float(i), 3.0) == 0.0) ? {p['size'] * 1.5:.4f} : {p['size']:.4f};
        _pt_sz *= 1.0 + {_audio(p['audio'])} * 0.2;
        float _pt_g = _pt_sz / (_pt_dist + _pt_sz);
        col += col1 * _pt_g * 0.08 * _pt_blink;
    }}""",
    },

    "waveform": {
        "needs_helpers": [],
        "params": {
            "y_pos": {"type": "float", "default": 0.5, "min": 0.1, "max": 0.9},
            "amplitude": {"type": "float", "default": 0.15, "min": 0.05, "max": 0.4},
            "thickness": {"type": "float", "default": 0.002, "min": 0.001, "max": 0.005},
            "intensity": {"type": "float", "default": 0.7, "min": 0.1, "max": 1.0},
        },
        "build": lambda p: f"""    // waveform
    float _wv_wave = texture(iChannel0, vec2(uv.x, 0.25)).r;
    float _wv_y = {p['y_pos']} + _wv_wave * {p['amplitude']} * (1.0 + iPeak * 0.5);
    float _wv_d = abs(uv.y - _wv_y);
    float _wv_g = {p['thickness']} / (_wv_d + {p['thickness']});
    col += col1 * _wv_g * {p['intensity']};""",
    },

    "waveform_dual": {
        "needs_helpers": [],
        "params": {
            "y_pos": {"type": "float", "default": 0.5, "min": 0.1, "max": 0.9},
            "amplitude": {"type": "float", "default": 0.15, "min": 0.05, "max": 0.4},
            "thickness": {"type": "float", "default": 0.002, "min": 0.001, "max": 0.005},
        },
        "build": lambda p: f"""    // dual waveform
    float _wvd_w1 = texture(iChannel0, vec2(uv.x, 0.25)).r;
    float _wvd_w2 = texture(iChannel0, vec2(fract(uv.x + 0.3), 0.25)).r;
    float _wvd_y1 = {p['y_pos']} + _wvd_w1 * {p['amplitude']} * (1.0 + iPeak * 0.5);
    float _wvd_d1 = abs(uv.y - _wvd_y1);
    col += col1 * ({p['thickness']} / (_wvd_d1 + {p['thickness']})) * 0.7;
    float _wvd_y2 = {p['y_pos']} + _wvd_w2 * {p['amplitude'] * 0.8:.3f} * (1.0 + iPeak * 0.3);
    _wvd_y2 += 0.01 * sin(iTime * 0.4);
    float _wvd_d2 = abs(uv.y - _wvd_y2);
    col += col2 * ({p['thickness'] * 0.75:.4f} / (_wvd_d2 + {p['thickness'] * 0.75:.4f})) * 0.35;""",
    },

    "fft_bars": {
        "needs_helpers": [],
        "params": {
            "height": {"type": "float", "default": 0.15, "min": 0.05, "max": 0.4},
            "intensity": {"type": "float", "default": 0.3, "min": 0.1, "max": 0.8},
        },
        "build": lambda p: f"""    // fft bars
    if (uv.y < {p['height']}) {{
        float _fb_fft = texture(iChannel0, vec2(uv.x, 0.75)).r;
        float _fb_h = _fb_fft * {p['height']};
        if (uv.y < _fb_h) {{
            float _fb_t = uv.y / max(_fb_h, 0.001);
            vec3 _fb_c = mix(col1, col2, _fb_t * _fb_t + iMid * 0.3);
            col += _fb_c * {p['intensity']} * _fb_fft;
        }}
    }}""",
    },

    "fft_radial": {
        "needs_helpers": [],
        "params": {
            "scale": {"type": "float", "default": 1.0, "min": 0.5, "max": 3.0},
            "intensity": {"type": "float", "default": 0.4, "min": 0.1, "max": 0.8},
            "audio": {"type": "enum", "default": "bass", "options": ["bass", "mid", "high", "none"]},
        },
        "build": lambda p: f"""    // fft radial
    float _fr_pulse = 1.0 + {_audio(p['audio'])} * 0.3;
    float _fr_fft = texture(iChannel0, vec2(r * {p['scale']} * _fr_pulse, 0.75)).r;
    float _fr_wave = sin(r * 20.0 - iTime * 2.0) * 0.5 + 0.5;
    col += _fr_fft * col1 * {p['intensity']} * _fr_wave;""",
    },

    "center_glow": {
        "needs_helpers": [],
        "params": {
            "radius": {"type": "float", "default": 0.015, "min": 0.005, "max": 0.05},
            "color": {"type": "vec3", "default": [0.4, 0.2, 1.0]},
            "intensity": {"type": "float", "default": 0.5, "min": 0.1, "max": 1.0},
            "audio": {"type": "enum", "default": "bass", "options": ["bass", "mid", "high", "peak", "none"]},
        },
        "build": lambda p: f"""    // center glow
    float _cg_glow = {p['radius']} / (r + {p['radius']});
    col += vec3({p['color'][0]}, {p['color'][1]}, {p['color'][2]}) * _cg_glow * (0.3 + {_audio(p['audio'])} * 0.7) * {p['intensity']};""",
    },

    "tunnel": {
        "needs_helpers": [],
        "params": {
            "speed": {"type": "float", "default": 2.0, "min": 0.5, "max": 5.0},
            "ring_count": {"type": "float", "default": 15.0, "min": 5.0, "max": 30.0},
            "intensity": {"type": "float", "default": 0.3, "min": 0.1, "max": 0.6},
            "audio": {"type": "enum", "default": "bass", "options": ["bass", "mid", "high", "none"]},
        },
        "build": lambda p: f"""    // tunnel
    float _tn_z = 1.0 / (r + 0.01);
    float _tn_pattern = sin(_tn_z * {p['ring_count']} - iTime * {p['speed']} + {_audio(p['audio'])} * 1.0) * 0.5 + 0.5;
    float _tn_twist = sin(a * 2.0 + _tn_z * 0.5 + iTime * 0.3) * 0.5 + 0.5;
    col += col1 * _tn_pattern * _tn_twist * {p['intensity']} * (1.0 / (r * 5.0 + 0.5));""",
    },

    "plasma": {
        "needs_helpers": [],
        "params": {
            "scale": {"type": "float", "default": 4.0, "min": 2.0, "max": 10.0},
            "speed": {"type": "float", "default": 0.5, "min": 0.1, "max": 2.0},
            "intensity": {"type": "float", "default": 0.3, "min": 0.1, "max": 0.6},
        },
        "build": lambda p: f"""    // plasma
    float _pl_v = sin(p.x * {p['scale']} + iTime * {p['speed']});
    _pl_v += sin(p.y * {p['scale']} + iTime * {p['speed'] * 0.7:.2f});
    _pl_v += sin((p.x + p.y) * {p['scale'] * 0.7:.1f} + iTime * {p['speed'] * 1.3:.2f});
    _pl_v += sin(length(p) * {p['scale'] * 1.5:.1f} + iTime * {p['speed'] * 0.5:.2f});
    _pl_v = _pl_v * 0.25 + 0.5;
    col += col1 * _pl_v * {p['intensity']} + col2 * (1.0 - _pl_v) * {p['intensity'] * 0.5:.2f};""",
    },

    "feedback": {
        "needs_helpers": [],
        "is_background": True,
        "params": {
            "persistence": {"type": "float", "default": 0.85, "min": 0.5, "max": 0.98},
            "zoom": {"type": "float", "default": 0.002, "min": -0.01, "max": 0.01},
            "rotate": {"type": "float", "default": 0.0, "min": -0.02, "max": 0.02},
        },
        "build": lambda p: f"""    // feedback — previous frame as base (trails/afterglow)
    vec2 _fb_uv = uv;
    _fb_uv = ((_fb_uv - 0.5) * (1.0 - {p['zoom']})) + 0.5;""" + (f"""
    float _fb_ca = cos({p['rotate']}); float _fb_sa = sin({p['rotate']});
    _fb_uv = vec2((_fb_uv.x-0.5)*_fb_ca - (_fb_uv.y-0.5)*_fb_sa + 0.5,
                  (_fb_uv.x-0.5)*_fb_sa + (_fb_uv.y-0.5)*_fb_ca + 0.5);""" if p['rotate'] != 0.0 else "") + f"""
    col = texture(iChannel1, _fb_uv).rgb * {p['persistence']};""",
    },

    "kaleidoscope": {
        "needs_helpers": [],
        "params": {
            "segments": {"type": "int", "default": 6, "min": 3, "max": 12},
        },
        # kaleidoscope is special — it modifies p and a before other effects
        "is_uv_modifier": True,
        "build": lambda p: f"""    // kaleidoscope
    float _kal_seg = 6.2832 / {p['segments']}.0;
    a = mod(a, _kal_seg);
    if (a > _kal_seg * 0.5) a = _kal_seg - a;
    p = vec2(cos(a), sin(a)) * r;""",
    },
}
