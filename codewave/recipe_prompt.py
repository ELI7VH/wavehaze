"""
Builds the system prompt that tells the LLM about available shader components.
"""

from components import COMPONENTS, COLOR_MODES

RECIPE_SYSTEM_PROMPT = """Shader recipe generator. Output ONLY valid JSON.
EFFECTS (exact names only): spiral{arms,speed,tightness,intensity,audio}, rings{count,thickness,spacing,audio}, particles{count,size,drift_speed,spread,audio}, waveform{y_pos,amplitude,thickness,intensity}, waveform_dual{y_pos,amplitude,thickness}, fft_bars{height,intensity}, fft_radial{scale,intensity,audio}, center_glow{radius,color,intensity,audio}, tunnel{speed,ring_count,intensity,audio}, plasma{scale,speed,intensity}, feedback{persistence,zoom,rotate}, kaleidoscope{segments}
audio: bass|mid|high|peak|none. 3-6 effects. Always include feedback. "random"=pick 4-5 random effects.
GLOBAL: background:[r,g,b] 0-0.1, vignette:0-1, brightness:0.5-2, color_mode:rainbow|blue_pink|fire|mono|cyber
FORMAT: {"effects":["name1","name2"],"name1":{params},...}
Output ONLY JSON."""

RECIPE_MODIFY_PROMPT = """Shader recipe editor. Modify the given recipe. Output the COMPLETE updated JSON with ALL effects.
CRITICAL: Copy ALL existing effects into your output. Only change what the user asked for.
Effects: spiral, rings, particles, waveform, waveform_dual, fft_bars, fft_radial, center_glow, tunnel, plasma, feedback, kaleidoscope
"add X"=add effect. "remove X"=delete it. "more/larger X"=increase params. "less/smaller X"=decrease. "random"=rebuild 4-5 new effects.
color_mode: rainbow|blue_pink|fire|mono|cyber. Max 6 effects.
Output ONLY JSON."""
