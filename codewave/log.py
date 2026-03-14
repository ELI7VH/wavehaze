"""
codewave logging — file + stderr, with levels and timestamps.
Logs go to .logs/codewave.log (rotated daily) and stderr.
"""

import sys
import logging
from pathlib import Path
from logging.handlers import TimedRotatingFileHandler

LOG_DIR = Path(__file__).parent / ".logs"
LOG_DIR.mkdir(exist_ok=True)

_fmt = logging.Formatter(
    "%(asctime)s %(levelname)-5s [%(name)s] %(message)s",
    datefmt="%H:%M:%S",
)

# file handler — rotates daily, keeps 7 days
_fh = TimedRotatingFileHandler(
    LOG_DIR / "codewave.log",
    when="midnight",
    backupCount=7,
    encoding="utf-8",
)
_fh.setFormatter(_fmt)

# stderr handler
_sh = logging.StreamHandler(sys.stderr)
_sh.setFormatter(_fmt)

_root = logging.getLogger("codewave")
_root.setLevel(logging.DEBUG)
_root.addHandler(_fh)
_root.addHandler(_sh)


def get(name: str = "") -> logging.Logger:
    """Get a codewave logger. Usage: log = log.get('llm')"""
    if name:
        return _root.getChild(name)
    return _root
