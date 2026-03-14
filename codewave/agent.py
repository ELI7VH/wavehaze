"""
codewave: agentic file-scoped coder with REPL + HTTP API.
First target: GLSL shader editing for wavehaze.

Usage:
  python agent.py                    # REPL only
  python agent.py --serve            # REPL + HTTP API on port 7777
  python agent.py --serve --port 8000
"""

import asyncio
import sys
import shlex
from pathlib import Path

import log
from config import Config
from llm import chat_edit, chunk_edit, fim_edit, list_models, recipe_edit, system_prompt_for, strip_fences
from validator import get_validator
from compiler import compile_recipe
from watcher import FileWatcher

logger = log.get("agent")

config = Config()
watcher = FileWatcher()
current_model: str = config.default_model


# ── core edit loop ──────────────────────────────────────────────

async def edit_file(file_path: str, instruction: str, model: str | None = None) -> dict:
    """
    Core edit loop: read → prompt → validate → retry → write.
    Returns {success, content, error, attempts}.
    """
    path = Path(file_path).resolve()
    if not path.exists():
        logger.warning("file not found: %s", path)
        return {"success": False, "error": f"File not found: {path}", "attempts": 0}

    original = path.read_text(encoding="utf-8")
    sys_prompt = system_prompt_for(str(path))
    validator = get_validator(str(path))
    use_model = model or current_model

    # load edit history for context
    history = config.load_history(str(path)) if config.memory_enabled else []

    logger.info("edit %s — %r (model=%s)", path.name, instruction, use_model)

    last_error = None
    for attempt in range(config.max_retries):
        temp = config.initial_temperature if attempt == 0 else config.retry_temperature
        logger.debug("attempt %d/%d (temp=%.2f)", attempt + 1, config.max_retries, temp)

        try:
            # use chunk_edit for large files, chat_edit for small ones
            edit_fn = chunk_edit if len(original.splitlines()) >= 60 else chat_edit
            result = await edit_fn(
                file_content=original,
                instruction=instruction,
                config=config,
                model=use_model,
                system=sys_prompt,
                temperature=temp,
                history=history,
                compile_error=last_error,
            )
        except Exception as e:
            last_error = str(e)
            logger.error("LLM error: %s", last_error)
            continue

        ok, err = validator.validate(result)
        if ok:
            path.write_text(result, encoding="utf-8")
            config.append_edit(str(path), instruction, success=True)
            logger.info("OK — wrote %d bytes (%d attempts)", len(result), attempt + 1)
            return {"success": True, "content": result, "error": None, "attempts": attempt + 1}

        last_error = err
        logger.warning("validation failed: %s", err)

    config.append_edit(str(path), instruction, success=False, error=last_error)
    logger.error("FAILED after %d attempts: %s", config.max_retries, last_error)
    return {"success": False, "error": last_error, "attempts": config.max_retries}


async def fim_at_line(file_path: str, line_num: int, model: str | None = None) -> dict:
    """FIM edit: split file at line, let model fill the middle."""
    path = Path(file_path).resolve()
    if not path.exists():
        return {"success": False, "error": f"File not found: {path}"}

    lines = path.read_text(encoding="utf-8").split("\n")
    if line_num < 1 or line_num > len(lines):
        return {"success": False, "error": f"Line {line_num} out of range (1-{len(lines)})"}

    prefix = "\n".join(lines[: line_num - 1]) + "\n"
    suffix = "\n" + "\n".join(lines[line_num:])
    use_model = model or current_model

    logger.info("FIM %s line %d (model=%s)", path.name, line_num, use_model)
    try:
        middle = await fim_edit(prefix, suffix, config, model=use_model)
        new_content = prefix + middle + suffix
        validator = get_validator(str(path))
        ok, err = validator.validate(new_content)
        if ok:
            path.write_text(new_content, encoding="utf-8")
            logger.info("OK — inserted %d chars at line %d", len(middle), line_num)
            return {"success": True, "content": new_content, "inserted": middle}
        logger.warning("FIM validation failed: %s", err)
        return {"success": False, "error": err}
    except Exception as e:
        logger.error("FIM error: %s", e)
        return {"success": False, "error": str(e)}


def _recipe_path(shader_path: Path) -> Path:
    """Recipe state file sits next to the shader: default.glsl → default.glsl.recipe.json"""
    return shader_path.parent / (shader_path.name + ".recipe.json")


def _load_recipe(shader_path: Path) -> dict | None:
    """Load existing recipe state, or None if no prior recipe."""
    import json
    rp = _recipe_path(shader_path)
    if rp.exists():
        try:
            return json.loads(rp.read_text(encoding="utf-8"))
        except Exception:
            return None
    return None


def _save_recipe(shader_path: Path, recipe: dict):
    """Persist recipe state alongside shader."""
    import json
    rp = _recipe_path(shader_path)
    rp.write_text(json.dumps(recipe, indent=2), encoding="utf-8")


async def recipe_file(file_path: str, instruction: str, model: str | None = None) -> dict:
    """
    Recipe flow: instruction → LLM → JSON recipe → compile → validate → write.
    If a prior recipe exists, sends it for modification instead of generating from scratch.
    """
    path = Path(file_path).resolve()
    use_model = model or current_model

    # load existing recipe for incremental modification
    # "random"/"randomize"/"start fresh" → create from scratch
    fresh_keywords = ("random", "randomize", "start fresh", "from scratch", "new")
    instr_lower = instruction.strip().lower()
    is_fresh = instr_lower in fresh_keywords or instr_lower.startswith("random ")
    current_recipe = None if is_fresh else _load_recipe(path)
    if current_recipe:
        logger.info("recipe MODIFY %s — %r (model=%s, %d existing effects)",
                    path.name, instruction, use_model,
                    len(current_recipe.get("effects", [])))
    else:
        logger.info("recipe CREATE %s — %r (model=%s)", path.name, instruction, use_model)

    for attempt in range(config.max_retries):
        temp = 0.3 if attempt == 0 else 0.2
        logger.debug("recipe attempt %d/%d", attempt + 1, config.max_retries)

        try:
            recipe = await recipe_edit(
                instruction, config, model=use_model,
                temperature=temp, current_recipe=current_recipe,
            )
        except Exception as e:
            logger.error("LLM/JSON error: %s", e)
            continue

        # sanitize: strip unknown effects, cap at 6
        from components import COMPONENTS
        effects = recipe.get("effects", [])
        valid = [e for e in effects if e in COMPONENTS]
        if len(valid) != len(effects):
            dropped = [e for e in effects if e not in COMPONENTS]
            logger.warning("dropped unknown effects: %s", dropped)
            effects = valid
        if len(effects) > 6:
            logger.warning("capping effects from %d to 6", len(effects))
            effects = effects[:6]
        recipe["effects"] = effects
        # remove param keys for dropped effects
        for key in list(recipe.keys()):
            if key not in ("effects", "background", "vignette", "brightness", "color_mode") and key not in effects:
                del recipe[key]
        logger.info("effects: %s", effects)

        try:
            glsl = compile_recipe(recipe)
        except Exception as e:
            logger.error("compile error: %s", e)
            continue

        validator = get_validator(str(path))
        ok, err = validator.validate(glsl)
        if ok:
            path.write_text(glsl, encoding="utf-8")
            _save_recipe(path, recipe)
            config.append_edit(str(path), f"[recipe] {instruction}", success=True)
            logger.info("OK — wrote %d bytes (%d effects, %d attempts)",
                       len(glsl), len(effects), attempt + 1)
            return {"success": True, "recipe": recipe, "effects": effects, "attempts": attempt + 1}

        logger.warning("validation failed: %s", err)

    config.append_edit(str(path), f"[recipe] {instruction}", success=False, error="max retries")
    logger.error("recipe FAILED after %d attempts", config.max_retries)
    return {"success": False, "error": "max retries exhausted", "attempts": config.max_retries}


# ── REPL ────────────────────────────────────────────────────────

HELP = """
commands:
  recipe <file> "<instruction>"  generate shader from recipe (recommended)
  edit <file> "<instruction>"    edit a file via chat completion
  fim <file> <line>              fill-in-middle at line number
  watch <file>                  watch file for external changes
  model <name>                  switch active model
  models                        list available models
  history <file>                show edit history for file
  status                        show agent state
  help                          this message
  quit                          exit
""".strip()


async def repl():
    global current_model
    logger.info("codewave ready — model=%s server=%s", current_model, config.llm_base_url)
    print("codewave ready")
    print(f"  model: {current_model}")
    print(f"  server: {config.llm_base_url}")
    print(f"  type 'help' for commands\n")

    while True:
        try:
            line = await asyncio.get_event_loop().run_in_executor(None, lambda: input("agent> "))
        except (EOFError, KeyboardInterrupt):
            print("\nbye")
            break

        line = line.strip()
        if not line:
            continue

        try:
            parts = shlex.split(line)
        except ValueError:
            parts = line.split()

        cmd = parts[0].lower()

        if cmd == "quit" or cmd == "exit":
            print("bye")
            break

        elif cmd == "help":
            print(HELP)

        elif cmd == "recipe" and len(parts) >= 3:
            file_path = parts[1]
            instruction = " ".join(parts[2:])
            result = await recipe_file(file_path, instruction)
            if not result["success"]:
                print(f"  FAILED after {result['attempts']} attempts: {result['error']}")

        elif cmd == "edit" and len(parts) >= 3:
            file_path = parts[1]
            instruction = " ".join(parts[2:])
            result = await edit_file(file_path, instruction)
            if not result["success"]:
                print(f"  FAILED after {result['attempts']} attempts: {result['error']}")

        elif cmd == "fim" and len(parts) == 3:
            file_path = parts[1]
            try:
                line_num = int(parts[2])
            except ValueError:
                print("  line number must be an integer")
                continue
            result = await fim_at_line(file_path, line_num)
            if not result["success"]:
                print(f"  FAILED: {result['error']}")

        elif cmd == "watch" and len(parts) == 2:
            watcher.watch(parts[1])
            logger.info("watching %s", parts[1])

        elif cmd == "model" and len(parts) == 2:
            current_model = parts[1]
            logger.info("model switched to %s", current_model)
            print(f"  model set to: {current_model}")

        elif cmd == "models":
            try:
                models = await list_models(config)
                for m in models:
                    marker = " *" if m == current_model else ""
                    print(f"  {m}{marker}")
            except Exception as e:
                print(f"  error: {e}")

        elif cmd == "history" and len(parts) == 2:
            h = config.load_history(parts[1])
            if not h:
                print("  no history")
            for entry in h:
                status = "OK" if entry["success"] else f"FAIL: {entry.get('error', '?')}"
                print(f"  [{status}] {entry['instruction']}")

        elif cmd == "status":
            print(f"  model: {current_model}")
            print(f"  server: {config.llm_base_url}")
            print(f"  watching: {list(watcher.watched.keys()) or 'none'}")
            print(f"  memory: {'on' if config.memory_enabled else 'off'}")
            print(f"  log: {log.LOG_DIR / 'codewave.log'}")

        else:
            print(f"  unknown command. type 'help'")


# ── HTTP API ────────────────────────────────────────────────────

def make_app():
    from fastapi import FastAPI
    from pydantic import BaseModel

    app = FastAPI(title="codewave")

    class EditRequest(BaseModel):
        file: str
        instruction: str
        model: str | None = None

    class FIMRequest(BaseModel):
        file: str
        line: int
        model: str | None = None

    @app.post("/edit")
    async def api_edit(req: EditRequest):
        return await edit_file(req.file, req.instruction, req.model)

    class RecipeRequest(BaseModel):
        file: str
        instruction: str
        model: str | None = None

    @app.post("/recipe")
    async def api_recipe(req: RecipeRequest):
        return await recipe_file(req.file, req.instruction, req.model)

    @app.post("/fim")
    async def api_fim(req: FIMRequest):
        return await fim_at_line(req.file, req.line, req.model)

    @app.get("/status")
    async def api_status():
        return {
            "model": current_model,
            "server": config.llm_base_url,
            "watching": list(watcher.watched.keys()),
            "memory": config.memory_enabled,
        }

    @app.get("/models")
    async def api_models():
        return {"models": await list_models(config)}

    @app.get("/history/{file_name}")
    async def api_history(file_name: str):
        return {"history": config.load_history(file_name)}

    return app


# ── main ────────────────────────────────────────────────────────

async def main():
    serve = "--serve" in sys.argv

    if serve:
        import uvicorn

        port = config.api_port
        if "--port" in sys.argv:
            idx = sys.argv.index("--port")
            port = int(sys.argv[idx + 1])

        app = make_app()
        uvi_config = uvicorn.Config(app, host="0.0.0.0", port=port, log_level="warning")
        server = uvicorn.Server(uvi_config)

        logger.info("HTTP API on http://0.0.0.0:%d", port)
        # run server and REPL concurrently
        await asyncio.gather(
            server.serve(),
            repl(),
        )
    else:
        await repl()

    watcher.stop()


if __name__ == "__main__":
    asyncio.run(main())
