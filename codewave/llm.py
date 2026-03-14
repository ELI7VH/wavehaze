import re
import httpx
import log
from config import Config

logger = log.get("llm")

GLSL_SYSTEM_PROMPT = """You are a GLSL fragment shader editor for an audio visualizer. RULES - follow ALL of these EXACTLY:
1. Output ONLY valid GLSL code. No English text, no markdown, no code fences, no comments about what you changed.
2. First line MUST be: #version 330 core
3. Second line MUST be: out vec4 fragColor;
4. You MUST declare every uniform you use. Available uniforms:
   uniform float iTime;
   uniform float iTimeDelta;
   uniform vec2 iResolution;
   uniform sampler2D iChannel0;  // 512x2 texture: row0=waveform(-1..1), row1=FFT(0..1)
   uniform sampler2D iChannel1;  // previous frame (ping-pong FBO for feedback/trails)
   uniform float iBass;   // 0-1
   uniform float iMid;    // 0-1
   uniform float iHigh;   // 0-1
   uniform float iPeak;   // 0-1
   uniform float iRMS;    // 0-1
5. You MUST have void main() { ... } that writes to fragColor.
6. Use gl_FragCoord.xy for pixel coordinates. iResolution.xy for window size.
7. Sample audio: texture(iChannel0, vec2(x, 0.25)).r for waveform, texture(iChannel0, vec2(x, 0.75)).r for FFT.
8. ALL braces must be balanced. ALL statements must end with semicolons.
9. Do NOT use features above GLSL 330. No compute shaders, no SSBO, no image load/store.
10. Output the COMPLETE shader - not a diff, not a partial snippet.
CRITICAL: Your response must be ONLY the shader code. Start with #version, end with the closing brace of main."""

GLSL_CHUNK_PROMPT = """You are a GLSL fragment shader editor. You will be shown a SECTION of a shader with line numbers, and asked to modify it.
RULES:
1. Output ONLY the modified lines for the section shown. No line numbers, no markdown, no explanations.
2. Keep the same structure - don't add or remove uniform declarations unless asked.
3. The output replaces the section shown, so include ALL lines of the section (modified or not).
4. Follow GLSL 330 core. No compute shaders, no SSBO, no image load/store.
5. ALL braces must be balanced within the section. ALL statements must end with semicolons.
CRITICAL: Output ONLY the replacement code for the section shown."""

GENERIC_CODE_PROMPT = """You are a code editor. Output ONLY the complete modified file. No markdown fences, no explanations, no comments about changes. Just the code."""

GENERIC_CHUNK_PROMPT = """You are a code editor. You will be shown a SECTION of a file with line numbers, and asked to modify it.
Output ONLY the modified lines for the section shown. No line numbers, no markdown, no explanations.
Include ALL lines of the section (modified or not) since your output replaces the section."""


def system_prompt_for(file_path: str, chunk: bool = False) -> str:
    if file_path.endswith((".glsl", ".frag", ".vert")):
        return GLSL_CHUNK_PROMPT if chunk else GLSL_SYSTEM_PROMPT
    return GENERIC_CHUNK_PROMPT if chunk else GENERIC_CODE_PROMPT


def find_edit_region(file_content: str, instruction: str) -> tuple[int, int] | None:
    """Heuristic: find which region of the file the instruction targets.
    Returns (start_line, end_line) 0-indexed, or None for whole-file."""
    lines = file_content.split("\n")
    instruction_lower = instruction.lower()

    # look for function/section keywords in instruction
    for keyword in ["main", "void main", "background", "color", "particle", "wave", "fft", "bar"]:
        if keyword in instruction_lower:
            # find the section in the file
            for i, line in enumerate(lines):
                if keyword in line.lower():
                    # find the enclosing block
                    start = max(0, i - 2)
                    depth = 0
                    end = i
                    for j in range(i, len(lines)):
                        depth += lines[j].count("{") - lines[j].count("}")
                        end = j
                        if depth <= 0 and j > i:
                            break
                    return start, min(end + 3, len(lines))

    # if file is small enough for full replacement, return None
    if len(lines) < 60:
        return None

    # default: target void main() block for GLSL
    for i, line in enumerate(lines):
        if "void main" in line:
            start = i
            depth = 0
            for j in range(i, len(lines)):
                depth += lines[j].count("{") - lines[j].count("}")
                if depth <= 0 and j > i:
                    return start, j + 1
            return start, len(lines)

    return None


def strip_fences(text: str) -> str:
    """Remove markdown code fences from LLM output."""
    lines = text.split("\n")
    out = []
    in_fence = False
    for line in lines:
        stripped = line.strip()
        if stripped.startswith("```"):
            in_fence = not in_fence
            continue
        out.append(line)
    return "\n".join(out).strip()


def build_history_context(history: list[dict]) -> str:
    """Build a brief context string from edit history."""
    if not history:
        return ""
    recent = history[-5:]  # last 5 edits
    lines = ["Previous edits on this file:"]
    for h in recent:
        status = "OK" if h["success"] else f"FAILED: {h.get('error', '?')}"
        lines.append(f"  - \"{h['instruction']}\" [{status}]")
    return "\n".join(lines)


async def chat_edit(
    file_content: str,
    instruction: str,
    config: Config,
    model: str | None = None,
    system: str | None = None,
    temperature: float | None = None,
    history: list[dict] | None = None,
    compile_error: str | None = None,
) -> str:
    """Full file replacement via /v1/chat/completions."""
    model = model or config.default_model
    system = system or GENERIC_CODE_PROMPT
    temp = temperature if temperature is not None else config.initial_temperature

    messages = [{"role": "system", "content": system}]

    # inject edit history for context
    history_ctx = build_history_context(history or [])
    user_content = f"Current file:\n{file_content}\n\nRequest: {instruction}"
    if history_ctx:
        user_content = f"{history_ctx}\n\n{user_content}"

    messages.append({"role": "user", "content": user_content})

    # if retrying after compile error, add error context
    if compile_error:
        messages.append({"role": "assistant", "content": "(previous attempt had errors)"})
        messages.append({
            "role": "user",
            "content": f"Your previous output had this error:\n{compile_error}\n\nFix the error and output the COMPLETE corrected file. Output ONLY the code, nothing else.",
        })

    logger.debug("chat_edit → %s (temp=%.2f, tokens=%d)", model, temp, config.max_tokens)
    async with httpx.AsyncClient(timeout=120) as client:
        resp = await client.post(
            f"{config.llm_base_url}/v1/chat/completions",
            json={
                "model": model,
                "messages": messages,
                "temperature": temp,
                "max_tokens": config.max_tokens,
            },
        )
        resp.raise_for_status()
        data = resp.json()

    content = data["choices"][0]["message"]["content"]
    result = strip_fences(content)
    logger.debug("chat_edit ← %d chars", len(result))
    return result


async def chunk_edit(
    file_content: str,
    instruction: str,
    config: Config,
    model: str | None = None,
    system: str | None = None,
    temperature: float | None = None,
    history: list[dict] | None = None,
    compile_error: str | None = None,
) -> str:
    """Edit a chunk of a file — sends only the target section to the LLM,
    then splices the result back into the full file. Much better for 7B models
    on large files."""
    lines = file_content.split("\n")
    region = find_edit_region(file_content, instruction)

    if region is None:
        # fallback to full chat_edit for small files
        return await chat_edit(
            file_content, instruction, config, model,
            system=system_prompt_for("file.glsl", chunk=False),
            temperature=temperature, history=history, compile_error=compile_error,
        )

    start, end = region
    chunk_lines = lines[start:end]
    numbered = "\n".join(f"{i+start+1:3d}| {l}" for i, l in enumerate(chunk_lines))

    model = model or config.default_model
    sys = system or system_prompt_for("file.glsl", chunk=True)
    temp = temperature if temperature is not None else config.initial_temperature

    # show context: lines before and after the section
    context_before = "\n".join(lines[max(0, start-5):start])
    context_after = "\n".join(lines[end:min(len(lines), end+5)])

    user_content = f"""File context (lines before section):
{context_before}

=== SECTION TO EDIT (lines {start+1}-{end}) ===
{numbered}
=== END SECTION ===

File context (lines after section):
{context_after}

Request: {instruction}"""

    if compile_error:
        user_content += f"\n\nPrevious attempt had this error:\n{compile_error}\nFix the error."

    messages = [
        {"role": "system", "content": sys},
        {"role": "user", "content": user_content},
    ]

    logger.debug("chunk_edit → %s (temp=%.2f, region=%d-%d)", model, temp, start, end)
    async with httpx.AsyncClient(timeout=120) as client:
        resp = await client.post(
            f"{config.llm_base_url}/v1/chat/completions",
            json={
                "model": model,
                "messages": messages,
                "temperature": temp,
                "max_tokens": config.max_tokens,
            },
        )
        resp.raise_for_status()
        data = resp.json()

    new_chunk = strip_fences(data["choices"][0]["message"]["content"])
    logger.debug("chunk_edit ← %d chars", len(new_chunk))

    # guard: if the model output a full shader (has #version), it ignored
    # the chunk instruction — use it as a full replacement instead
    if "#version" in new_chunk and "void main" in new_chunk:
        return new_chunk

    # splice back into full file
    new_lines = lines[:start] + new_chunk.split("\n") + lines[end:]
    return "\n".join(new_lines)


async def fim_edit(
    prefix: str,
    suffix: str,
    config: Config,
    model: str | None = None,
    max_tokens: int = 512,
    temperature: float | None = None,
) -> str:
    """Surgical insert via /infill endpoint (FIM)."""
    model = model or config.fim_model
    temp = temperature if temperature is not None else config.initial_temperature

    logger.debug("fim_edit → %s (temp=%.2f, max_tokens=%d)", model, temp, max_tokens)
    async with httpx.AsyncClient(timeout=120) as client:
        resp = await client.post(
            f"{config.llm_base_url}/infill",
            json={
                "model": model,
                "input_prefix": prefix,
                "input_suffix": suffix,
                "temperature": temp,
                "n_predict": max_tokens,
            },
        )
        resp.raise_for_status()
        data = resp.json()

    result = data["content"]
    logger.debug("fim_edit ← %d chars", len(result))
    return result


async def recipe_edit(
    instruction: str,
    config: Config,
    model: str | None = None,
    temperature: float | None = None,
    current_recipe: dict | None = None,
) -> dict:
    """Ask the LLM to generate or modify a JSON recipe from a natural language instruction.
    If current_recipe is provided, sends it for modification instead of generating from scratch.
    Returns the parsed recipe dict."""
    import json
    from recipe_prompt import RECIPE_SYSTEM_PROMPT, RECIPE_MODIFY_PROMPT

    model = model or config.default_model
    temp = temperature if temperature is not None else 0.3  # low temp for structured output

    if current_recipe:
        system = RECIPE_MODIFY_PROMPT
        user_content = f"Current recipe:\n{json.dumps(current_recipe, separators=(',',':'))}\n\nRequest: {instruction}"
        logger.debug("recipe_edit (modify) → %s (temp=%.2f)", model, temp)
    else:
        system = RECIPE_SYSTEM_PROMPT
        user_content = instruction
        logger.debug("recipe_edit (create) → %s (temp=%.2f)", model, temp)

    logger.debug("recipe instruction: %s", instruction[:120])
    messages = [
        {"role": "system", "content": system},
        {"role": "user", "content": user_content},
    ]

    async with httpx.AsyncClient(timeout=120) as client:
        resp = await client.post(
            f"{config.llm_base_url}/v1/chat/completions",
            json={
                "model": model,
                "messages": messages,
                "temperature": temp,
                "max_tokens": 512,
            },
        )
        resp.raise_for_status()
        data = resp.json()

    raw = strip_fences(data["choices"][0]["message"]["content"])

    # extract JSON from response — find first { and last }
    start = raw.find("{")
    end = raw.rfind("}")
    if start == -1 or end == -1:
        raise ValueError(f"No JSON found in response: {raw[:200]}")

    recipe = json.loads(raw[start:end + 1])
    logger.info("recipe_edit ← %d effects: %s", len(recipe.get("effects", [])), recipe.get("effects", []))
    return recipe


async def list_models(config: Config) -> list[str]:
    """List models available on the server."""
    logger.debug("listing models from %s", config.llm_base_url)
    async with httpx.AsyncClient(timeout=10) as client:
        resp = await client.get(f"{config.llm_base_url}/v1/models")
        resp.raise_for_status()
        data = resp.json()
    models = [m["id"] for m in data.get("data", [])]
    logger.debug("found %d models", len(models))
    return models
