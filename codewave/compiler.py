"""
Compiles a JSON recipe into a complete GLSL shader string.
"""

from components import COMPONENTS, HELPERS, COLOR_MODES, AUDIO_EXPR

UNIFORMS = """uniform float     iTime;
uniform float     iTimeDelta;
uniform vec2      iResolution;
uniform sampler2D iChannel0;
uniform float     iBass;
uniform float     iMid;
uniform float     iHigh;
uniform float     iPeak;
uniform float     iRMS;"""


def compile_recipe(recipe: dict) -> str:
    """Turn a JSON recipe dict into a complete GLSL shader string."""

    effects = recipe.get("effects", [])
    bg = recipe.get("background", [0.02, 0.0, 0.04])
    vignette = recipe.get("vignette", 0.4)
    brightness = recipe.get("brightness", 1.0)
    color_mode = recipe.get("color_mode", "rainbow")

    # filter out unknown effects
    unknown = [n for n in effects if n not in COMPONENTS]
    if unknown:
        import sys
        print(f"[compiler] WARNING: unknown effects skipped: {unknown}", file=sys.stderr)
    effects = [n for n in effects if n in COMPONENTS]

    # collect needed helpers
    needed_helpers: set[str] = set()
    for name in effects:
        comp = COMPONENTS.get(name)
        if comp:
            for h in comp.get("needs_helpers", []):
                needed_helpers.add(h)

    # build helper section
    helper_lines = []
    for h in sorted(needed_helpers):
        if h in HELPERS:
            helper_lines.append(HELPERS[h])

    # get color expressions
    cm = COLOR_MODES.get(color_mode, COLOR_MODES["rainbow"])

    # build effect code — UV modifiers first, background, then additive effects
    uv_mods = []
    bg_code = None
    additive = []
    has_feedback = "feedback" in effects
    for name in effects:
        comp = COMPONENTS.get(name)
        if not comp:
            continue
        # merge defaults with recipe params
        params = {}
        for pname, pdef in comp["params"].items():
            params[pname] = recipe.get(name, {}).get(pname, pdef["default"])
        # clamp numeric params
        for pname, pdef in comp["params"].items():
            if pdef["type"] in ("int", "float") and "min" in pdef and "max" in pdef:
                params[pname] = max(pdef["min"], min(pdef["max"], params[pname]))

        code = comp["build"](params)
        if comp.get("is_uv_modifier"):
            uv_mods.append(code)
        elif comp.get("is_background"):
            bg_code = code
        else:
            additive.append(code)

    # assemble
    parts = [
        "#version 330 core",
        "out vec4 fragColor;",
        "",
        UNIFORMS,
    ]

    if has_feedback:
        parts.append("uniform sampler2D iChannel1;  // previous frame (feedback)")

    parts.append("")

    if helper_lines:
        parts.extend(helper_lines)
        parts.append("")

    parts.append("void main() {")
    parts.append("    vec2 uv = gl_FragCoord.xy / iResolution.xy;")
    parts.append("    vec2 p = (gl_FragCoord.xy - 0.5 * iResolution.xy) / iResolution.y;")
    parts.append("    float r = length(p);")
    parts.append("    float a = atan(p.y, p.x);")
    parts.append("")

    # UV modifiers (kaleidoscope etc) go first
    for code in uv_mods:
        parts.append(code)
        parts.append("")

    # palette
    parts.append("    // palette")
    parts.append("    float fft_sample = texture(iChannel0, vec2(r, 0.75)).r;")
    parts.append("    float hue = a / 6.2832 + iTime * 0.1 + fft_sample * 0.3;")
    parts.append(f"    vec3 col1 = {cm['col1']};")
    parts.append(f"    vec3 col2 = {cm['col2']};")
    parts.append("")

    # background — feedback replaces static bg when present
    if bg_code:
        parts.append(f"    vec3 col = vec3({bg[0]}, {bg[1]}, {bg[2]});")
        parts.append(bg_code)
    else:
        parts.append(f"    vec3 col = vec3({bg[0]}, {bg[1]}, {bg[2]});")
    parts.append("")

    # additive effects
    for code in additive:
        parts.append(code)
        parts.append("")

    # post-processing
    if brightness != 1.0:
        parts.append(f"    col *= {brightness};")
    parts.append("    col *= 0.9 + iPeak * 0.15;")
    if vignette > 0:
        parts.append(f"    col *= 1.0 - {vignette} * r * r;")
    parts.append("")
    parts.append("    fragColor = vec4(col, 1.0);")
    parts.append("}")
    parts.append("")

    return "\n".join(parts)
