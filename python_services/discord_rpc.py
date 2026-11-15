import time
import threading
from typing import Optional, Dict, Any

try:
    from pypresence import Presence
except ImportError:
    Presence = None


class DiscordRPCManager:
    """
    Неблокирующий клиент Discord Rich Presence для Melodia v3.0 (Windows 11):
    - Подключается строго в отдельном фоновом потоке (не тормозит запуск при закрытом Discord)
    - Передаёт реальный URL обложки трека в large_image
    - Передаёт мини-аватар и никнейм пользователя Melodia в small_image / small_text
    """

    def __init__(self, client_id: str = "1219384756102938475"):
        self.client_id = client_id.strip() or "1219384756102938475"
        self.enabled = True
        self.user_nickname = "Melodia Listener"
        self.user_status = "В потоке музыки • Melodia"
        self.user_avatar_url = ""
        self.rpc: Optional[Any] = None
        self.connected = False
        self._last_connect_attempt = 0.0
        self._lock = threading.Lock()
        self._last_track: Optional[Dict[str, Any]] = None

    def _close_existing_locked(self) -> None:
        if self.rpc is not None:
            try:
                self.rpc.clear()
            except Exception:
                pass
            try:
                self.rpc.close()
            except Exception:
                pass
        self.rpc = None
        self.connected = False

    def set_enabled(
        self,
        enabled: bool,
        client_id: str = "",
        nickname: str = "",
        custom_status: str = "",
        avatar_url: str = "",
    ) -> None:
        new_id = client_id.strip() or self.client_id
        if nickname.strip():
            self.user_nickname = nickname.strip()
        if custom_status.strip():
            self.user_status = custom_status.strip()
        if avatar_url.strip():
            self.user_avatar_url = avatar_url.strip()

        def _reconfigure_worker():
            with self._lock:
                id_changed = new_id != self.client_id
                self.client_id = new_id
                self.enabled = enabled

                if not enabled or id_changed:
                    self._close_existing_locked()
                    self._last_connect_attempt = 0.0

                if enabled:
                    if self._ensure_connected_locked(force=True) and self._last_track:
                        self._send_presence_locked(
                            self._last_track["title"],
                            self._last_track["artist"],
                            self._last_track["service"],
                            self._last_track["is_paused"],
                            self._last_track.get("cover_url", ""),
                        )

        threading.Thread(target=_reconfigure_worker, daemon=True).start()

    def _ensure_connected_locked(self, force: bool = False) -> bool:
        if not self.enabled or Presence is None or not self.client_id:
            return False
        if self.connected and self.rpc is not None:
            return True
        now = time.time()
        if not force and (now - self._last_connect_attempt) < 15.0:
            return False
        self._last_connect_attempt = now
        try:
            rpc_inst = Presence(self.client_id)
            rpc_inst.connect()
            self.rpc = rpc_inst
            self.connected = True
            return True
        except Exception:
            self.connected = False
            self.rpc = None
            return False

    def _send_presence_locked(
        self,
        title: str,
        artist: str,
        service: str,
        is_paused: bool,
        cover_url: str = "",
    ) -> None:
        if not self._ensure_connected_locked():
            return
        try:
            state_str = f"{artist} • [{service}]"
            if is_paused:
                state_str = f"⏸ Пауза • {state_str}"

            large_img = (
                cover_url.strip()
                if cover_url and cover_url.strip().startswith(("http://", "https://"))
                else "melodia_logo"
            )
            small_img = (
                self.user_avatar_url
                if self.user_avatar_url.startswith(("http://", "https://"))
                else "melodia_logo"
            )

            kwargs: Dict[str, Any] = {
                "details": f"{title}"[:128],
                "state": state_str[:128],
                "large_image": large_img[:256],
                "large_text": f"Melodia • {self.user_status}"[:128],
                "small_image": small_img[:256],
                "small_text": f"{self.user_nickname} • Melodia"[:128],
            }
            if not is_paused:
                kwargs["start"] = int(time.time())
            self.rpc.update(**kwargs)
        except Exception:
            self._close_existing_locked()

    def update_track(
        self,
        title: str,
        artist: str,
        service: str,
        is_paused: bool = False,
        cover_url: str = "",
    ) -> None:
        self._last_track = {
            "title": title,
            "artist": artist,
            "service": service,
            "is_paused": is_paused,
            "cover_url": cover_url,
        }
        if not self.enabled:
            return

        def _worker():
            with self._lock:
                self._send_presence_locked(title, artist, service, is_paused, cover_url)

        threading.Thread(target=_worker, daemon=True).start()

    def clear(self) -> None:
        self._last_track = None

        def _worker():
            with self._lock:
                if self.rpc and self.connected:
                    try:
                        self.rpc.clear()
                    except Exception:
                        self._close_existing_locked()

        threading.Thread(target=_worker, daemon=True).start()
