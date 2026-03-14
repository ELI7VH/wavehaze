import asyncio
from pathlib import Path
from watchdog.observers import Observer
from watchdog.events import FileSystemEventHandler, FileModifiedEvent


class FileChangeHandler(FileSystemEventHandler):
    """Tracks file modifications and notifies via asyncio queue."""

    def __init__(self, queue: asyncio.Queue, loop: asyncio.AbstractEventLoop):
        self.queue = queue
        self.loop = loop

    def on_modified(self, event):
        if isinstance(event, FileModifiedEvent):
            self.loop.call_soon_threadsafe(self.queue.put_nowait, event.src_path)


class FileWatcher:
    def __init__(self):
        self.observer = Observer()
        self.queue: asyncio.Queue[str] = asyncio.Queue()
        self.watched: dict[str, str] = {}  # path -> watch key
        self._started = False

    def watch(self, file_path: str):
        path = Path(file_path).resolve()
        key = str(path)
        if key in self.watched:
            return
        loop = asyncio.get_event_loop()
        handler = FileChangeHandler(self.queue, loop)
        self.observer.schedule(handler, str(path.parent), recursive=False)
        self.watched[key] = str(path.parent)

        if not self._started:
            self.observer.start()
            self._started = True
        print(f"  watching: {path}")

    def stop(self):
        if self._started:
            self.observer.stop()
            self.observer.join()

    async def changes(self):
        """Async generator yielding changed file paths."""
        while True:
            path = await self.queue.get()
            yield path
