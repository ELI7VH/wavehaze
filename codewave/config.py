from dataclasses import dataclass, field
from pathlib import Path
import json

MEMORY_DIR = Path(__file__).parent / ".memory"

@dataclass
class Config:
    llm_base_url: str = "http://localhost:1234"
    default_model: str = "codeqwen-7b"
    fim_model: str = "codeqwen-7b"
    max_retries: int = 3
    initial_temperature: float = 0.5
    retry_temperature: float = 0.3
    max_tokens: int = 4096
    api_port: int = 7777

    # conversation memory
    memory_enabled: bool = True
    max_history_per_file: int = 10  # keep last N edits per file

    def memory_path(self, file_path: str) -> Path:
        """Per-file memory stored alongside the agent."""
        MEMORY_DIR.mkdir(exist_ok=True)
        safe = Path(file_path).name
        return MEMORY_DIR / f"{safe}.json"

    def load_history(self, file_path: str) -> list[dict]:
        p = self.memory_path(file_path)
        if p.exists():
            return json.loads(p.read_text())
        return []

    def save_history(self, file_path: str, history: list[dict]):
        trimmed = history[-self.max_history_per_file:]
        self.memory_path(file_path).write_text(json.dumps(trimmed, indent=2))

    def append_edit(self, file_path: str, instruction: str, success: bool, error: str | None = None):
        history = self.load_history(file_path)
        history.append({
            "instruction": instruction,
            "success": success,
            "error": error,
        })
        self.save_history(file_path, history)
