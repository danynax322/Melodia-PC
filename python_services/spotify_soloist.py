"""Local transport for Spotify Soloist's documented WebSocket API."""

import json
import os
from pathlib import Path
from queue import Empty, Full, Queue
from threading import Lock, Thread
from time import sleep

from websockets.exceptions import WebSocketException
from websockets.sync.client import connect


class SoloistConnection:
    def __init__(self, data_dir: Path):
        self.data_dir = data_dir
        self.commands = Queue(maxsize=64)
        self.events = Queue(maxsize=256)
        self.lock = Lock()
        self.online = False
        Thread(target=self._listen, name="spotify-soloist", daemon=True).start()

    def exchange(self, commands):
        with self.lock:
            events = self._drain(self.events)
            if self.online and not any(event.get("type") == "connection_lost" for event in events):
                for command in commands:
                    try:
                        self.commands.put_nowait(command)
                    except Full:
                        return {"ok": False, "events": events}
            return {"ok": True, "events": events}

    @staticmethod
    def _drain(queue):
        items = []
        while True:
            try:
                items.append(queue.get_nowait())
            except Empty:
                return items

    def _endpoint(self):
        if (self.data_dir / "ws.addr").read_text().strip() != "127.0.0.1":
            raise ValueError("Soloist must listen on 127.0.0.1")
        port = int((self.data_dir / "ws.port").read_text().strip())
        if not 1 <= port <= 65535:
            raise ValueError("Invalid Soloist WebSocket port")
        return f"ws://127.0.0.1:{port}"

    def _listen(self):
        while True:
            try:
                with connect(self._endpoint(), proxy=None, open_timeout=2, close_timeout=0.25,
                             max_size=1024 * 1024) as socket:
                    with self.lock:
                        self.online = True
                        self.events.put_nowait({"type": "connection_opened"})
                    while True:
                        for command in self._drain(self.commands):
                            socket.send(json.dumps(command))
                        try:
                            message = socket.recv(timeout=0.1)
                        except TimeoutError:
                            continue
                        event = json.loads(message)
                        if isinstance(event, dict):
                            self.events.put_nowait(event)
            except (OSError, ValueError, TimeoutError, WebSocketException, Full):
                # Commands accepted by a lost connection must never be replayed.
                with self.lock:
                    self._drain(self.commands)
                    if self.online:
                        if self.events.full():
                            self.events.get_nowait()
                        self.events.put_nowait({"type": "connection_lost"})
                    self.online = False
                sleep(0.75)


_connection = None


def exchange(commands, data_dir=None):
    global _connection
    if _connection is None:
        _connection = SoloistConnection(Path(data_dir or os.environ["MELODIA_SOLOIST_DATA_DIR"]))
    return _connection.exchange(json.loads(commands))
