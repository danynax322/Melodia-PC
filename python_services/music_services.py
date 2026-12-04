import os
import re
import time
import json
import random
import hashlib
import tempfile
import threading
import logging
import unicodedata
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler
from concurrent.futures import ThreadPoolExecutor, as_completed
from collections import Counter
from typing import List, Dict, Any, Optional, Tuple

import requests
from requests.adapters import HTTPAdapter
from discord_rpc import DiscordRPCManager
from auth_helper import OAuthHelper
from plugin_manager import PluginManager
from spotify_library_manager import SpotifyLibraryManager
from music_catalog import MusicCatalog
from library_transfer import LibraryTransferManager
import base64
from gist_sync import GitHubGistSync

if not getattr(requests.Session.send, "_melodia_guarded", False):
    _ORIG_SESSION_SEND = requests.Session.send

    def _guarded_session_send(self, request, **kwargs):
        if kwargs.get("timeout") is None:
            kwargs["timeout"] = (4.0, 4.0)
        return _ORIG_SESSION_SEND(self, request, **kwargs)

    _guarded_session_send._melodia_guarded = True  # type: ignore[attr-defined]
    requests.Session.send = _guarded_session_send


def _create_pooled_session() -> requests.Session:
    sess = requests.Session()
    adapter = HTTPAdapter(pool_connections=16, pool_maxsize=32, max_retries=1)
    sess.mount("http://", adapter)
    sess.mount("https://", adapter)
    return sess


_SHARED_HTTP_SESSION = _create_pooled_session()

try:
    from yandex_music import Client as YandexClient
    from yandex_music.exceptions import NetworkError, TimedOutError
except ImportError:
    YandexClient = None
    NetworkError = TimedOutError = TimeoutError

try:
    import spotipy
    logging.getLogger("spotipy").setLevel(logging.CRITICAL)
    from spotipy.oauth2 import SpotifyClientCredentials, SpotifyOAuth, SpotifyPKCE
except ImportError:
    spotipy = None

try:
    import mutagen
except ImportError:
    mutagen = None


class _LocalStreamRequestHandler(BaseHTTPRequestHandler):
    """
    Локальный HTTP-стрим-мост (127.0.0.1):
    - Мгновенно отдает закэшированный трек или предзагруженные первые 512 КБ из RAM
    - Продолжает потоковую догрузку оставшихся байтов по HTTP Range без обрывов
    - Подставляет корректные заголовки User-Agent / Referer и проходит редиректы CDN
    """

    protocol_version = "HTTP/1.1"

    def log_message(self, format: str, *args: Any) -> None:
        pass

    def _send_json_response(self, status_code: int, payload: Dict[str, Any], head_only: bool = False) -> None:
        raw = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        self.send_response(status_code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(raw)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Connection", "close")
        self.end_headers()
        if not head_only:
            try:
                self.wfile.write(raw)
                self.wfile.flush()
            except Exception:
                pass

    def do_HEAD(self) -> None:
        self._handle_stream(head_only=True)

    def do_GET(self) -> None:
        self._handle_stream(head_only=False)

    def _handle_stream(self, head_only: bool = False) -> None:
        proxy: "LocalStreamProxy" = self.server.proxy_owner  # type: ignore[attr-defined]
        path = self.path.split("?", 1)[0]

        if not path.startswith("/stream/"):
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()
            return

        sid = path[len("/stream/"):].replace(".mp3", "").replace(".m4a", "").strip()

        # 1. Полный кэш трека в RAM (0 мс)
        cached_entry = proxy.get_cached_bytes(sid)
        if cached_entry is not None:
            data, content_type = cached_entry
            self.send_response(200)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("Connection", "close")
            self.end_headers()
            if not head_only:
                try:
                    self.wfile.write(data)
                    self.wfile.flush()
                except Exception:
                    pass
            proxy.log(f"[StreamProxy] Full RAM cache hit sid={sid} ({len(data)} bytes)")
            return

        upstream_url = proxy.resolve_sid_to_upstream(sid)
        if not upstream_url:
            proxy.log(f"[StreamProxy] Ошибка: не найден источник для sid={sid}")
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()
            return

        base_headers = proxy.build_upstream_headers(upstream_url)

        # 2. Прогрессивный старт: если первые 512 КБ уже предзагружены в _head_cache
        head_entry = proxy.get_head_bytes(sid)
        if head_entry is not None and not head_only:
            head_data, ctype, total_len = head_entry
            head_size = len(head_data)

            if total_len is not None and head_size >= total_len:
                proxy.put_cached_bytes(sid, head_data, ctype)
                self.send_response(200)
                self.send_header("Content-Type", ctype)
                self.send_header("Content-Length", str(head_size))
                self.send_header("Connection", "close")
                self.end_headers()
                try:
                    self.wfile.write(head_data)
                    self.wfile.flush()
                except Exception:
                    pass
                return

            try:
                self.send_response(200)
                self.send_header("Content-Type", ctype)
                if total_len is not None:
                    self.send_header("Content-Length", str(total_len))
                self.send_header("Connection", "close")
                self.end_headers()
                self.wfile.write(head_data)
                self.wfile.flush()

                range_headers = dict(base_headers, Range=f"bytes={head_size}-")
                with _SHARED_HTTP_SESSION.get(upstream_url, headers=range_headers, stream=True,
                                              timeout=(5.0, 25.0)) as response:
                    if response.status_code not in (200, 206):
                        proxy.log(f"[StreamProxy] Продолжение потока вернуло HTTP {response.status_code}")
                        return
                    if response.status_code == 206 and not response.headers.get("Content-Range", "").startswith(f"bytes {head_size}-"):
                        proxy.log("[StreamProxy] Сервер вернул другой диапазон потока")
                        return
                    skip = head_size if response.status_code == 200 else 0
                    cache = bytearray(head_data)
                    transferred = head_size
                    for chunk in response.iter_content(chunk_size=32768):
                        if skip:
                            consumed = min(skip, len(chunk))
                            chunk, skip = chunk[consumed:], skip - consumed
                        if not chunk:
                            continue
                        self.wfile.write(chunk)
                        transferred += len(chunk)
                        if transferred <= 25 * 1024 * 1024:
                            cache.extend(chunk)
                    if len(cache) == transferred and (total_len is None or total_len == transferred):
                        proxy.put_cached_bytes(sid, bytes(cache), ctype)
            except (BrokenPipeError, ConnectionResetError):
                return
            except requests.RequestException as error:
                proxy.log(f"[StreamProxy] Сбой продолжения потока: {type(error).__name__}")
            return

        # 3. Прямая потоковая передача с нуля
        resp = None
        try:
            resp = _SHARED_HTTP_SESSION.get(
                upstream_url,
                headers=base_headers,
                stream=True,
                allow_redirects=True,
                timeout=(5.0, 25.0),
            )
            if resp.status_code not in (200, 206):
                proxy.log(f"[StreamProxy] Код ответа {resp.status_code} для sid={sid}")
                resp.close()
                self.send_response(502)
                self.send_header("Content-Length", "0")
                self.send_header("Connection", "close")
                self.end_headers()
                return

            ctype = resp.headers.get("Content-Type", "audio/mpeg")
            if "text/html" in ctype or "application/json" in ctype:
                proxy.log(f"[StreamProxy] Неподдерживаемый Content-Type '{ctype}' для sid={sid}")
                resp.close()
                self.send_response(502)
                self.send_header("Content-Length", "0")
                self.send_header("Connection", "close")
                self.end_headers()
                return

            clen = resp.headers.get("Content-Length")
            self.send_response(200)
            self.send_header("Content-Type", ctype)
            if clen and clen.isdigit():
                self.send_header("Content-Length", clen)
            self.send_header("Connection", "close")
            self.end_headers()

            if head_only:
                resp.close()
                return

            chunks = []
            total_bytes = 0
            max_cache_bytes = 25 * 1024 * 1024

            for chunk in resp.iter_content(chunk_size=32768):
                if not chunk:
                    continue
                self.wfile.write(chunk)
                self.wfile.flush()
                if total_bytes < max_cache_bytes:
                    chunks.append(chunk)
                total_bytes += len(chunk)

            resp.close()
            if 1024 < total_bytes <= max_cache_bytes:
                proxy.put_cached_bytes(sid, b"".join(chunks), ctype)
            proxy.log(f"[StreamProxy] Поток передан sid={sid} ({total_bytes} байт, {ctype})")
        except (BrokenPipeError, ConnectionResetError):
            return
        except requests.RequestException as error:
            proxy.log(f"[StreamProxy] Сбой передачи потока: {type(error).__name__}")
        finally:
            if resp is not None:
                resp.close()



class LocalStreamProxy:
    """
    Локальный HTTP-сервер на 127.0.0.1 для потоковой передачи аудио в Rust rodio
    с прогрессивным кэшированием первых 256 КБ (head-buffer) и полным RAM-кэшем.
    """

    HEAD_PREFETCH_BYTES = 524288  # 512 KB
    URL_TTL_SECONDS = 1200.0      # 20 минут

    def __init__(self, logger_cb):
        self._log = logger_cb
        self._lock = threading.Lock()
        self._sid_to_url: Dict[str, Tuple[str, float]] = {}
        self._sid_to_raw_spec: Dict[str, str] = {}
        self._url_to_sid: Dict[str, str] = {}
        self._sid_resolver = None

        self._byte_cache: Dict[str, Tuple[bytes, str]] = {}
        self._cache_order: List[str] = []
        self._max_cached_tracks = 10

        self._head_cache: Dict[str, Tuple[bytes, str, Optional[int], float]] = {}
        self._head_order: List[str] = []
        self._max_head_entries = 24
        self._in_flight_prewarm: set = set()

        self._server = ThreadingHTTPServer(("127.0.0.1", 0), _LocalStreamRequestHandler)
        self._server.proxy_owner = self  # type: ignore[attr-defined]
        self.port: int = self._server.server_address[1]

        self._thread = threading.Thread(target=self._server.serve_forever, daemon=True)
        self._thread.start()
        self.log(f"[StreamProxy] Локальный стрим-мост запущен: http://127.0.0.1:{self.port}")

    @staticmethod
    def build_upstream_headers(upstream_url: str) -> Dict[str, str]:
        headers = {
            "User-Agent": (
                "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/126.0.0.0 Safari/537.36"
            ),
            "Accept": "*/*",
            "Accept-Encoding": "identity",
            "Connection": "keep-alive",
        }
        if "yandex" in upstream_url:
            headers["Referer"] = "https://music.yandex.ru/"
        return headers

    def set_lazy_resolver(self, resolver_fn) -> None:
        self._sid_resolver = resolver_fn

    def log(self, msg: str) -> None:
        if self._log:
            self._log(msg)

    def register_url(self, upstream_url: str, key_hint: str = "") -> str:
        clean = (upstream_url or "").strip()
        if not clean:
            return ""
        if clean.startswith(f"http://127.0.0.1:{self.port}/stream/"):
            return clean

        now = time.time()
        with self._lock:
            cache_key = key_hint or clean
            if cache_key in self._url_to_sid:
                sid = self._url_to_sid[cache_key]
                self._sid_to_url[sid] = (clean, now)
                if key_hint:
                    self._sid_to_raw_spec[sid] = key_hint
                return f"http://127.0.0.1:{self.port}/stream/{sid}.mp3"

            sid = hashlib.md5(cache_key.encode("utf-8")).hexdigest()[:14]
            self._url_to_sid[cache_key] = sid
            self._sid_to_url[sid] = (clean, now)
            if key_hint:
                self._sid_to_raw_spec[sid] = key_hint
            return f"http://127.0.0.1:{self.port}/stream/{sid}.mp3"

    def resolve_sid_to_upstream(self, sid: str) -> str:
        now = time.time()
        with self._lock:
            entry = self._sid_to_url.get(sid)
            raw_spec = self._sid_to_raw_spec.get(sid, "")

        if entry is not None:
            url, ts = entry
            if url and not url.startswith(("ym_track://", "spotify_direct://")):
                if (now - ts) < self.URL_TTL_SECONDS:
                    return url
                # Истек 20-минутный TTL ссылки CDN — обновляем через raw_spec
                if not raw_spec:
                    return url

        target_spec = raw_spec or (entry[0] if entry else "")
        if target_spec and self._sid_resolver is not None:
            resolved = self._sid_resolver(target_spec)
            if resolved:
                with self._lock:
                    self._sid_to_url[sid] = (resolved, time.time())
                return resolved
        return ""

    def get_cached_bytes(self, sid: str) -> Optional[Tuple[bytes, str]]:
        with self._lock:
            return self._byte_cache.get(sid)

    def put_cached_bytes(self, sid: str, data: bytes, ctype: str) -> None:
        with self._lock:
            if sid in self._byte_cache:
                self._byte_cache[sid] = (data, ctype)
                return
            while len(self._cache_order) >= self._max_cached_tracks:
                oldest = self._cache_order.pop(0)
                self._byte_cache.pop(oldest, None)
            self._byte_cache[sid] = (data, ctype)
            self._cache_order.append(sid)

    def get_head_bytes(self, sid: str) -> Optional[Tuple[bytes, str, Optional[int]]]:
        now = time.time()
        with self._lock:
            entry = self._head_cache.get(sid)
            if entry is None:
                return None
            data, ctype, total_len, ts = entry
            if (now - ts) > self.URL_TTL_SECONDS:
                self._head_cache.pop(sid, None)
                return None
            return data, ctype, total_len

    def put_head_bytes(self, sid: str, data: bytes, ctype: str, total_len: Optional[int]) -> None:
        with self._lock:
            if sid in self._head_cache:
                self._head_cache[sid] = (data, ctype, total_len, time.time())
                return
            while len(self._head_order) >= self._max_head_entries:
                oldest = self._head_order.pop(0)
                self._head_cache.pop(oldest, None)
            self._head_cache[sid] = (data, ctype, total_len, time.time())
            self._head_order.append(sid)

    def prewarm_head(self, proxy_url: str, max_bytes: int = HEAD_PREFETCH_BYTES) -> None:
        """
        Скачивает и кэширует в RAM только первые 512 КБ аудиопотока,
        чтобы трек стартовал за 0 мс при клике без ожидания полного файла.
        """
        if not proxy_url.startswith(f"http://127.0.0.1:{self.port}/stream/"):
            return
        sid = proxy_url.split("/stream/")[-1].replace(".mp3", "").strip()
        if not sid:
            return

        with self._lock:
            if sid in self._byte_cache or sid in self._head_cache or sid in self._in_flight_prewarm:
                return
            self._in_flight_prewarm.add(sid)

        try:
            upstream_url = self.resolve_sid_to_upstream(sid)
            if not upstream_url:
                return

            headers = self.build_upstream_headers(upstream_url)
            resp = _SHARED_HTTP_SESSION.get(
                upstream_url,
                headers=headers,
                stream=True,
                allow_redirects=True,
                timeout=(4.0, 10.0),
            )
            if resp.status_code not in (200, 206):
                resp.close()
                return

            ctype = resp.headers.get("Content-Type", "audio/mpeg")
            if "text/html" in ctype or "application/json" in ctype:
                resp.close()
                return

            clen_str = resp.headers.get("Content-Length", "")
            total_len = int(clen_str) if clen_str.isdigit() else None

            buf = bytearray()
            for chunk in resp.iter_content(chunk_size=16384):
                if not chunk:
                    continue
                buf.extend(chunk)
                if len(buf) >= max_bytes:
                    break
            resp.close()

            if len(buf) > 512:
                raw_bytes = bytes(buf)
                if total_len is not None and len(raw_bytes) >= total_len:
                    self.put_cached_bytes(sid, raw_bytes, ctype)
                else:
                    self.put_head_bytes(sid, raw_bytes, ctype, total_len)
        except Exception:
            pass
        finally:
            with self._lock:
                self._in_flight_prewarm.discard(sid)


class ServiceManager:
    """
    Ядро музыкальных сервисов Melodia v3.1 (High-Speed Streaming Edition):
    1. Поддержка 5000+ треков в «Мне нравится»: мгновенная отдача первых 100 треков
       и фоновая догрузка остальных пачками по 250 треков через ThreadPoolExecutor.
    2. Кэш прямых MP3-ссылок в RAM с TTL 20 минут + прогрессивный prefetch первых 256 КБ
       в LocalStreamProxy для первых 8 треков открытого списка и следующих 3 треков очереди.
    3. Бесконечная «Моя волна» на 15–20 треков сразу (3 последовательных вызова rotor_station_tracks
       с передачей queue) + автоматическая фоновая догрузка при остатке < 6 треков.
    4. Кэширование ответов вкладок в RAM на 10 минут (0 мс переключение) и полноценный
       публичный режим Spotify (Deezer / iTunes API + стриминг через Яндекс Музыку и LocalStreamProxy).
    """

    CONFIG_PATH = "config/settings.json"
    CLOUD_CACHE_PATH = "config/cloud_sync_cache.json"
    COVER_CACHE_DIR = "assets/covers/cache"

    URL_CACHE_TTL_SEC = 1200.0  # 20 минут
    TAB_CACHE_TTL_SEC = 600.0   # 10 минут

    PUBLIC_SPOTIFY_PLAYLISTS = [
        {"id": "sp_pub_top", "title": "🔥 Global Top Hits (Spotify Chart)", "query": "__chart__"},
        {"id": "sp_pub_phonk", "title": "⚡ Phonk & Drift Essentials", "query": "Phonk Kordhell"},
        {"id": "sp_pub_synth", "title": "🌃 Synthwave & Retrowave", "query": "Kavinsky Synthwave"},
        {"id": "sp_pub_weeknd", "title": "✨ Blinding Lights & Pop Hits", "query": "The Weeknd Daft Punk"},
        {"id": "sp_pub_rock", "title": "🎸 Alternative & Modern Rock", "query": "Linkin Park Bring Me The Horizon"},
        {"id": "sp_pub_postpunk", "title": "🖤 Post-Punk & Coldwave", "query": "Molchat Doma Ploho"},
        {"id": "sp_pub_chill", "title": "🎧 Deep Focus & Chillout", "query": "Lofi Chill Synth"},
    ]

    PUBLIC_WAVE_SEEDS = [
        "The Weeknd",
        "Daft Punk",
        "Kavinsky",
        "Kordhell",
        "Molchat Doma",
        "Mareux",
        "Linkin Park",
        "Gorillaz",
        "Tame Impala",
        "Arctic Monkeys",
        "Perturbator",
        "Bring Me The Horizon",
        "Depeche Mode",
        "Crystal Castles",
        "Ploho",
        "Mujuice",
    ]

    def __init__(self):
        os.makedirs(self.COVER_CACHE_DIR, exist_ok=True)
        self._log_lock = threading.Lock()
        self._debug_logs: List[str] = []

        self.ym_client = None
        self.ym_anon_client = None
        self.sp_client = None
        self.discord = DiscordRPCManager()
        self.direct_stream_enabled = True
        self.local_folders: List[str] = []
        self._lock = threading.Lock()
        self._cloud_cache_write_lock = threading.Lock()
        self._ym_auth_lock = threading.Lock()

        # Кэш прямых upstream-ссылок (TTL 20 минут) и локальных proxy-ссылок
        self._upstream_url_cache: Dict[str, Tuple[str, float]] = {}
        self._stream_cache: Dict[str, Tuple[str, float]] = {}
        self._stream_resolve_locks = [threading.Lock() for _ in range(32)]
        self._stream_source_labels: Dict[str, str] = {}
        self._failed_fallback_cache: Dict[str, float] = {}
        self._fallback_preview_map: Dict[str, str] = {}

        # Кэш вкладок и публичных подборок (TTL 10 минут)
        self._tab_cache: Dict[str, Tuple[List[Dict[str, Any]], float]] = {}
        self._public_sp_cache: Dict[str, Tuple[List[Dict[str, Any]], float]] = {}

        # Отслеживание активной очереди воспроизведения и бесконечной «Моей волны»
        self._active_track_list: List[Dict[str, Any]] = []
        self._wave_last_rotor_id: str = ""

        self.ym_liked_ids: set = set()
        self.sp_liked_ids: set = set()
        self.ym_liked_tracks: List[Dict[str, str]] = []
        self.sp_liked_tracks: List[Dict[str, str]] = []
        self.ym_playlists: List[Dict[str, Any]] = []
        self.sp_playlists: List[Dict[str, Any]] = []
        self._cached_local_tracks: List[Dict[str, str]] = []
        self._wave_cursor = 0

        self.plugins = PluginManager(self._add_log, plugins_dir="plugins")
        self.spotify_library = SpotifyLibraryManager(_SHARED_HTTP_SESSION, self._add_log)
        self.music_catalog = MusicCatalog(self)
        self._spotify_catalog_client = None
        self._sp_client_id: str = ""
        self._sp_client_secret: str = ""
        self._sp_redirect_uri: str = "http://127.0.0.1:8888/callback"
        self._sp_sync_in_progress: bool = False
        self._sp_sync_progress_text: str = ""
        self._sp_sync_percent: int = 0
        self.library_transfer = LibraryTransferManager(self, self._add_log)
        self._wave_recent_keys: List[str] = []
        self._sp_auth_lock = threading.Lock()
        self.proxy = LocalStreamProxy(self._add_log)
        self.proxy.set_lazy_resolver(self._resolve_upstream_raw)

        self._ensure_persistent_config_restored()
        self._load_cloud_cache()
        self._load_saved_credentials()
        self._init_anonymous_clients()

    # ==================== ЖУРНАЛ ОТЛАДКИ ====================

    def _add_log(self, msg: str) -> None:
        ts = time.strftime("%H:%M:%S")
        line = f"[{ts}] {msg}"
        with self._log_lock:
            self._debug_logs.append(line)
            if len(self._debug_logs) > 350:
                self._debug_logs = self._debug_logs[-280:]

    def drain_logs(self) -> List[str]:
        with self._log_lock:
            out = list(self._debug_logs)
            self._debug_logs.clear()
            return out

    # ==================== БЫСТРЫЕ ИНДЕКСЫ И КЭШ ВКЛАДОК ====================

    def _rebuild_like_indexes_locked(self) -> None:
        self.ym_liked_ids = {self._like_track_id(t, "Yandex") for t in self.ym_liked_tracks if t.get("track_id")}
        self.sp_liked_ids = {self._like_track_id(t, "Spotify") for t in self.sp_liked_tracks if t.get("track_id")}

    def _get_cached_tab(self, cache_key: str) -> Optional[List[Dict[str, Any]]]:
        now = time.time()
        with self._lock:
            entry = self._tab_cache.get(cache_key)
            if entry is None:
                return None
            items, ts = entry
            if (now - ts) > self.TAB_CACHE_TTL_SEC:
                self._tab_cache.pop(cache_key, None)
                return None
            # Быстро обновляем актуальные флаги лайков в O(1)

        out: List[Dict[str, Any]] = []
        for tr in items:
            t_copy = dict(tr)
            t_copy["liked_ym"] = self._is_catalog_liked(t_copy, "Yandex")
            t_copy["liked_sp"] = self._is_catalog_liked(t_copy, "Spotify")
            out.append(t_copy)
        return out

    def _set_cached_tab(self, cache_key: str, tracks: List[Dict[str, Any]]) -> None:
        with self._lock:
            self._tab_cache[cache_key] = ([dict(t) for t in tracks], time.time())

    def _invalidate_tab_cache(self, prefix: str = "") -> None:
        with self._lock:
            if not prefix:
                self._tab_cache.clear()
            else:
                keys = [k for k in self._tab_cache if k.startswith(prefix)]
                for k in keys:
                    self._tab_cache.pop(k, None)

    # ==================== ДЕДУПЛИКАЦИЯ ТРЕКОВ ====================

    @staticmethod
    def _normalize_text(text: str) -> str:
        if not text:
            return ""
        s = text.lower().strip()
        s = re.sub(r"\((?:feat|ft|prod|remaster|deluxe|radio edit|bonus|live)[^)]*\)", "", s)
        s = re.sub(r"\[(?:feat|ft|prod|remaster|deluxe|radio edit|bonus|live)[^\]]*\]", "", s)
        s = re.sub(r"-\s*(?:\d{4}\s*)?(?:remaster(?:ed)?|radio edit|single version|album version).*", "", s)
        s = re.sub(r"[^\w\sа-яё]", " ", s, flags=re.UNICODE)
        s = re.sub(r"\s+", " ", s).strip()
        return s

    @classmethod
    def _normalize_track_key(cls, artist: str, title: str) -> str:
        primary_artist = re.split(r"[,&/;]|(?:\s+feat\.?\s+)|(?:\s+ft\.?\s+)", artist or "", maxsplit=1)[0]
        norm_artist = cls._normalize_text(primary_artist) or cls._normalize_text(artist)
        norm_title = cls._normalize_text(title)
        return f"{norm_artist}::{norm_title}"

    def _deduplicate_tracks(self, tracks: List[Dict[str, Any]]) -> List[Dict[str, Any]]:
        seen_ids = set()
        unique_list: List[Dict[str, Any]] = []

        for tr in tracks:
            tid = str(tr.get("track_id", "")).strip()
            identity = (tr.get("service"), tid)
            if not tr.get("title") or (tid and identity in seen_ids):
                continue
            if tid:
                seen_ids.add(identity)
            unique_list.append(tr)

        return unique_list

    @staticmethod
    def _recording_text(value: Any) -> str:
        normalized = unicodedata.normalize("NFKC", str(value or "")).casefold()
        return " ".join(re.findall(r"[^\W_]+", normalized))

    @classmethod
    def _recording_name(cls, track: Dict[str, Any]) -> tuple:
        title = cls._recording_text(track.get("title"))
        version = cls._recording_text(track.get("version"))
        if version and not title.endswith(" " + version):
            title = f"{title} {version}"
        return cls._recording_text(track.get("artist")), title

    @classmethod
    def _same_recording(cls, left: Dict[str, Any], right: Dict[str, Any]) -> bool:
        left_isrc = re.sub(r"[^A-Z0-9]", "", str(left.get("isrc") or "").upper())
        right_isrc = re.sub(r"[^A-Z0-9]", "", str(right.get("isrc") or "").upper())
        if left_isrc and right_isrc and left_isrc != right_isrc:
            return False
        if cls._recording_name(left) != cls._recording_name(right):
            return False
        left_ms, right_ms = (int(t.get("duration_ms") or 0) for t in (left, right))
        if left_isrc and left_isrc == right_isrc:
            return not (left_ms and right_ms) or abs(left_ms - right_ms) <= 3000
        if not (left_ms and right_ms) or abs(left_ms - right_ms) > 1500:
            return False
        edition = r"\b(remix|live|cover|acoustic|demo|instrumental|remaster\w*|edit|version|караоке|ремикс|концерт\w*)\b"
        def album_edition(track):
            album = cls._recording_text(track.get("album"))
            return album if re.search(edition, album) else ""
        if album_edition(left) != album_edition(right):
            return False
        return left.get("explicit") is None or right.get("explicit") is None or left["explicit"] == right["explicit"]

    @staticmethod
    def _catalog_track_source(track: Dict[str, Any]) -> Optional[Dict[str, str]]:
        service = track.get("service")
        if track.get("origin_service", service) != service:
            return None
        raw_id = str(track.get("track_id") or "")
        if service == "Spotify":
            tid = SpotifyLibraryManager.extract_spotify_id(str(track.get("spotify_uri") or raw_id.removeprefix("sp_")))
            if tid:
                return {"track_id": tid, "url": f"https://open.spotify.com/track/{tid}"}
        elif service == "Yandex" and re.fullmatch(r"ym_\d+(?::\d+)?", raw_id):
            return {"track_id": raw_id, "url": f"ym_track://{raw_id[3:]}"}
        return None

    def _like_track_id(self, track: Dict[str, Any], service: str) -> str:
        route = (track.get("sources") or {}).get(service)
        if route is None and track.get("service") == service:
            route = self._catalog_track_source(track)
        return route["track_id"] if route else str(track.get("track_id") or "")

    def _is_catalog_liked(self, track: Dict[str, Any], service: str) -> bool:
        ids = self.ym_liked_ids if service == "Yandex" else self.sp_liked_ids
        return self._like_track_id(track, service) in ids

    def _merge_library_recordings(self, tracks: List[Dict[str, Any]]) -> List[Dict[str, Any]]:
        unique = self._deduplicate_tracks(tracks)
        candidates = {}
        for index, track in enumerate(unique):
            source = self._catalog_track_source(track)
            artist, title = self._recording_name(track)
            if source and artist and title:
                candidates.setdefault((artist, title), {}).setdefault(track["service"], []).append(index)

        paired = {}
        for providers in candidates.values():
            yandex = providers.get("Yandex", [])
            spotify = providers.get("Spotify", [])
            matches = [(ym, sp) for ym in yandex for sp in spotify
                       if self._same_recording(unique[ym], unique[sp])]
            yandex_matches = Counter(ym for ym, _ in matches)
            spotify_matches = Counter(sp for _, sp in matches)
            for ym, sp in matches:
                if yandex_matches[ym] == spotify_matches[sp] == 1:
                    paired[ym] = sp

        hidden = set(paired.values())
        output = []
        for index, track in enumerate(unique):
            if index in hidden:
                continue
            if index in paired:
                other = unique[paired[index]]
                track = dict(track, sources={
                    "Yandex": self._catalog_track_source(track),
                    "Spotify": self._catalog_track_source(other),
                }, spotify_uri=other.get("spotify_uri") or "", liked_ym=True, liked_sp=True)
            output.append(track)
        return output

    # ==================== КЭШ МЕДИАТЕКИ БЕЗ ДЕМО-ТРЕКОВ ====================

    def has_any_auth(self) -> bool:
        return True

    def _init_anonymous_clients(self) -> None:
        if YandexClient is not None and self.ym_anon_client is None:
            def _init_anon():
                try:
                    self.ym_anon_client = YandexClient().init()
                    self._add_log("[Yandex] Публичный клиент каталога готов")
                except Exception as e:
                    self.ym_anon_client = None
                    self._add_log(f"[Yandex] Публичный клиент недоступен: {e}")
            threading.Thread(target=_init_anon, daemon=True).start()

    @staticmethod
    def _is_legacy_demo_track(tr: Dict[str, Any]) -> bool:
        url = str(tr.get("url", "")).lower()
        tid = str(tr.get("track_id", "")).lower()
        if "soundhelix.com" in url:
            return True
        if tid in ("ym_101", "ym_102", "ym_103", "sp_201", "sp_202", "sp_203"):
            return True
        return False

    def _load_cloud_cache(self) -> None:
        self.ym_liked_tracks = []
        self.sp_liked_tracks = []
        self.ym_playlists = []
        self.sp_playlists = []

        if os.path.exists(self.CLOUD_CACHE_PATH):
            try:
                backup_path = os.path.join("config", "cloud_sync_cache.backup_0.45.7.json")
                if not os.path.exists(backup_path):
                    try:
                        import shutil as _shutil
                        _shutil.copy2(self.CLOUD_CACHE_PATH, backup_path)
                    except Exception:
                        pass

                with open(self.CLOUD_CACHE_PATH, "r", encoding="utf-8") as f:
                    data = json.load(f)
                self.ym_liked_tracks = [
                    t for t in data.get("ym_liked_tracks", []) if not self._is_legacy_demo_track(t)
                ]
                self.sp_liked_tracks = [
                    t for t in data.get("sp_liked_tracks", []) if not self._is_legacy_demo_track(t)
                ]

                system_test_ids = {"ym_pl_synth", "ym_pl_phonk", "sp_pl_night", "sp_pl_coding"}
                cleaned_any = False

                for pl in data.get("ym_playlists", []):
                    pid_s = str(pl.get("id") or "")
                    title_low = str(pl.get("title") or "").lower()
                    if pid_s in system_test_ids or "mock" in title_low or "test suite" in title_low:
                        cleaned_any = True
                        continue
                    pl_tracks = [t for t in pl.get("tracks", []) if not self._is_legacy_demo_track(t)]
                    pl["tracks"] = pl_tracks
                    self.ym_playlists.append(pl)

                for pl in data.get("sp_playlists", []):
                    pid_s = str(pl.get("id") or "")
                    title_low = str(pl.get("title") or "").lower()
                    if (
                        pid_s in system_test_ids
                        or pid_s.startswith(("sp_pub_", "sp_dzpl_"))
                        or "mock" in title_low
                        or "test suite" in title_low
                    ):
                        cleaned_any = True
                        continue
                    pl_tracks = [t for t in pl.get("tracks", []) if not self._is_legacy_demo_track(t)]
                    pl["tracks"] = pl_tracks
                    self.sp_playlists.append(pl)

                with self._lock:
                    self._rebuild_like_indexes_locked()
                if cleaned_any:
                    self._save_cloud_cache()
            except Exception as e:
                self._add_log(f"[Cache] Ошибка чтения кэша: {e}")

    def _save_cloud_cache(self) -> bool:
        with self._cloud_cache_write_lock:
            tmp_path = None
            try:
                with self._lock:
                    snapshot = json.dumps({
                        "ym_liked_tracks": self.ym_liked_tracks,
                        "sp_liked_tracks": self.sp_liked_tracks,
                        "ym_playlists": self.ym_playlists,
                        "sp_playlists": self.sp_playlists,
                    }, ensure_ascii=False, indent=2)
                cache_dir = os.path.dirname(self.CLOUD_CACHE_PATH)
                os.makedirs(cache_dir, exist_ok=True)
                with tempfile.NamedTemporaryFile(
                    mode="w", encoding="utf-8", dir=cache_dir,
                    prefix="cloud_sync_cache.", suffix=".tmp", delete=False,
                ) as temporary:
                    tmp_path = temporary.name
                    temporary.write(snapshot)
                os.replace(tmp_path, self.CLOUD_CACHE_PATH)
                tmp_path = None
                self._backup_file_to_appdata(self.CLOUD_CACHE_PATH)
                return True
            except Exception:
                self._add_log("[Cache] Не удалось сохранить медиатеку")
                return False
            finally:
                if tmp_path:
                    try:
                        os.unlink(tmp_path)
                    except OSError:
                        pass

    def _extract_yandex_cover_url(self, tr: Any) -> str:
        cover_uri = getattr(tr, "cover_uri", None)
        if not cover_uri:
            albums = getattr(tr, "albums", None)
            if albums and len(albums) > 0:
                cover_uri = getattr(albums[0], "cover_uri", None)
        if not cover_uri:
            cover_uri = getattr(tr, "og_image", None)
        if not cover_uri:
            return ""
        uri = str(cover_uri).replace("%%", "200x200")
        if uri.startswith("http://") or uri.startswith("https://"):
            return uri
        return "https://" + uri.lstrip("/")

    def _extract_spotify_cover_url(self, tr_dict: Dict[str, Any]) -> str:
        album = tr_dict.get("album") or {}
        images = album.get("images") or []
        if not images:
            return ""
        if len(images) >= 2 and images[1].get("url"):
            return str(images[1]["url"])
        return str(images[0].get("url", ""))

    def _get_cover_local_path_only(self, cover_url: str, prefix: str = "cov") -> str:
        if not cover_url:
            return ""
        if cover_url.startswith("//"):
            cover_url = "https:" + cover_url
        h = hashlib.md5(cover_url.encode("utf-8")).hexdigest()[:14]
        local_path = os.path.join(self.COVER_CACHE_DIR, f"{prefix}_{h}.jpg")
        if os.path.exists(local_path) and os.path.getsize(local_path) > 250:
            return local_path
        return ""

    def _download_cover_cached(self, cover_url: str, prefix: str = "cov") -> str:
        if not cover_url:
            return ""
        try:
            if cover_url.startswith("//"):
                cover_url = "https:" + cover_url
            h = hashlib.md5(cover_url.encode("utf-8")).hexdigest()[:14]
            local_path = os.path.join(self.COVER_CACHE_DIR, f"{prefix}_{h}.jpg")
            if os.path.exists(local_path) and os.path.getsize(local_path) > 250:
                return local_path
            headers = {
                "User-Agent": (
                    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                    "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/126.0.0.0 Safari/537.36"
                )
            }
            resp = _SHARED_HTTP_SESSION.get(cover_url, headers=headers, timeout=3.0)
            if resp.status_code == 200 and len(resp.content) > 250:
                with open(local_path, "wb") as f:
                    f.write(resp.content)
                return local_path
        except Exception:
            pass
        return ""

    def _decorate_track(self, track: Dict[str, Any], allow_cover_download: bool = True) -> Dict[str, Any]:
        tid = str(track.get("track_id", ""))
        artist_str = str(track.get("artist", "Unknown Artist"))
        title_str = str(track.get("title", "Unknown"))
        key_sig = f"{artist_str.lower()}::{title_str.lower()}"

        srv = track.get("origin_service") or track.get("service", "Yandex")
        cover = str(track.get("cover_path", ""))
        cover_url = str(track.get("cover_url", ""))

        if cover and not os.path.exists(cover):
            cover = ""

        if not cover and cover_url:
            prefix = "ym" if srv == "Yandex" else "sp"
            cover = self._get_cover_local_path_only(cover_url, prefix)
            if not cover and allow_cover_download:
                cover = self._download_cover_cached(cover_url, prefix)

        url = str(track.get("url", "")).strip()
        if not url:
            if srv == "Yandex" and tid.startswith("ym_"):
                url = f"ym_track://{tid.replace('ym_', '')}"
            else:
                url = f"spotify_direct://{artist_str} - {title_str}"

        now = time.time()
        cached_proxy = self._stream_cache.get(url)
        if cached_proxy is not None and (now - cached_proxy[1]) < self.URL_CACHE_TTL_SEC:
            url = cached_proxy[0]

        clean_sp_id = ""
        if srv == "Spotify":
            clean_sp_id = (SpotifyLibraryManager.extract_spotify_id(tid.removeprefix("sp_"), "track")
                           or SpotifyLibraryManager.extract_spotify_id(url, "track"))
        spotify_uri = str(track.get("spotify_uri", "")).strip()
        if not spotify_uri and clean_sp_id:
            spotify_uri = f"spotify:track:{clean_sp_id}"

        return {
            "track_id": clean_sp_id or tid or hashlib.md5(key_sig.encode("utf-8")).hexdigest()[:10],
            "spotify_uri": spotify_uri,
            "title": title_str,
            "artist": artist_str,
            "album": str(track.get("album") or track.get("genre") or srv),
            "genre": str(track.get("genre", srv)),
            "url": url,
            "service": srv,
            "cover_path": cover,
            "cover_url": cover_url,
            "duration_ms": int(track.get("duration_ms", 0) or 0),
            "liked_ym": self._is_catalog_liked(track, "Yandex"),
            "liked_sp": self._is_catalog_liked(track, "Spotify"),
            "isrc": str(track.get("isrc") or ""),
            "version": str(track.get("version") or ""),
            "explicit": track.get("explicit"),
            **({"origin_service": track["origin_service"]} if track.get("origin_service") else {}),
            **({"sources": track["sources"]} if track.get("sources") else {}),
        }

    @staticmethod
    def _appdata_config_dir() -> str:
        base = os.environ.get("APPDATA")
        return os.path.join(base, "Melodia", "config") if base else ""

    def _backup_file_to_appdata(self, local_rel_path: str) -> None:
        if not os.path.exists(local_rel_path):
            return
        try:
            import shutil as _shutil
            app_dir = self._appdata_config_dir()
            if not app_dir:
                return
            os.makedirs(app_dir, exist_ok=True)
            dest = os.path.join(app_dir, os.path.basename(local_rel_path))
            _shutil.copy2(local_rel_path, dest)
        except Exception:
            pass

    def _ensure_persistent_config_restored(self) -> None:
        import shutil as _shutil
        os.makedirs("config", exist_ok=True)
        app_dir = self._appdata_config_dir()
        if not app_dir:
            return

        for fname in ("settings.json", ".spotify_oauth_cache", "cloud_sync_cache.json"):
            local_p = os.path.join("config", fname)
            need_restore = not os.path.exists(local_p)
            if fname == "settings.json" and os.path.exists(local_p):
                try:
                    with open(local_p, "r", encoding="utf-8") as f:
                        cur_d = json.load(f)
                    need_restore = not isinstance(cur_d, dict)
                except Exception:
                    need_restore = True

            if need_restore:
                candidate = os.path.join(app_dir, fname)
                if os.path.isfile(candidate) and os.path.abspath(candidate) != os.path.abspath(local_p):
                    try:
                        _shutil.copy2(candidate, local_p)
                        self._add_log(f"[Config] Восстановлен {fname} из резервной копии")
                    except OSError:
                        pass

    def _load_saved_credentials(self) -> None:
        if not os.path.exists(self.CONFIG_PATH):
            return
        try:
            with open(self.CONFIG_PATH, "r", encoding="utf-8") as f:
                data = json.load(f)
            srv = data.get("services", {})
            self.direct_stream_enabled = srv.get("direct_stream_resolver", True)
            integ = data.get("integrations", {})
            self.discord.set_enabled(
                integ.get("discord_rpc_enabled", True),
                integ.get("discord_client_id", "1219384756102938475"),
                integ.get("user_nickname", "Melodia Listener"),
                integ.get("user_status_text", "В потоке музыки • WASAPI x64"),
            )
            ym_token = srv.get("yandex_token", "").strip()
            if ym_token and YandexClient is not None:
                threading.Thread(target=lambda: self.connect_yandex(ym_token), daemon=True).start()

            self._sp_client_id = str(srv.get("spotify_client_id", "")).strip()
            self._sp_client_secret = str(srv.get("spotify_client_secret", "")).strip()
            self._sp_redirect_uri = str(srv.get("spotify_redirect_uri", "")).strip() or "http://127.0.0.1:8888/callback"
            if self._sp_client_id and spotipy is not None:
                self._try_restore_cached_spotify_oauth()
        except Exception as e:
            self._add_log(f"[Config] Ошибка чтения настроек: {e}")

    # ==================== ПУБЛИЧНЫЙ КАТАЛОГ SPOTIFY (БЕЗ OAUTH И БЕЗ PREMIUM) ====================

    def _fetch_public_spotify_catalog(
        self,
        query: str = "__chart__",
        limit: int = 16,
        genre_label: str = "Spotify Public",
    ) -> List[Dict[str, Any]]:
        tracks: List[Dict[str, Any]] = []

        # 1. Публичный API Deezer (глобальный чарт или поиск)
        try:
            if query == "__chart__":
                url = "https://api.deezer.com/chart/0/tracks"
                params: Dict[str, Any] = {"limit": limit}
            else:
                url = "https://api.deezer.com/search"
                params = {"q": query, "limit": limit}

            resp = _SHARED_HTTP_SESSION.get(url, params=params, timeout=3.5)
            if resp.status_code == 200:
                items = resp.json().get("data", [])
                for idx, item in enumerate(items):
                    artist = (item.get("artist") or {}).get("name", "Unknown Artist").strip()
                    title = (item.get("title") or "").strip()
                    if not title:
                        continue
                    album = item.get("album") or {}
                    cov_url = (
                        album.get("cover_medium")
                        or album.get("cover_big")
                        or album.get("cover")
                        or ""
                    )
                    direct_key = f"spotify_direct://{artist} - {title}"
                    preview_mp3 = (item.get("preview") or "").strip()
                    if preview_mp3.startswith("http"):
                        self._fallback_preview_map[direct_key] = preview_mp3

                    tracks.append(
                        self._decorate_track(
                            {
                                "track_id": f"sp_dz_{item.get('id', random.randint(10000, 99999))}",
                                "artist": artist,
                                "title": title,
                                "genre": genre_label,
                                "url": direct_key,
                                "service": "Spotify",
                                "cover_url": cov_url,
                                "cover_path": "",
                            },
                            allow_cover_download=(idx < 14),
                        )
                    )
        except Exception as e:
            self._add_log(f"[SpotifyPublic] Ошибка запроса Deezer API ({query}): {e}")

        # 2. Резервный открытый поиск через iTunes Search API
        if not tracks:
            try:
                term = "Top Hits" if query == "__chart__" else query
                resp = _SHARED_HTTP_SESSION.get(
                    "https://itunes.apple.com/search",
                    params={"term": term, "media": "music", "entity": "song", "limit": limit},
                    timeout=3.5,
                )
                if resp.status_code == 200:
                    for idx, item in enumerate(resp.json().get("results", [])):
                        artist = (item.get("artistName") or "Unknown Artist").strip()
                        title = (item.get("trackName") or "").strip()
                        if not title:
                            continue
                        art100 = (item.get("artworkUrl100") or "").strip()
                        cov_url = art100.replace("100x100bb", "200x200bb") if art100 else ""
                        direct_key = f"spotify_direct://{artist} - {title}"
                        primary_genre = item.get("primaryGenreName") or genre_label

                        tracks.append(
                            self._decorate_track(
                                {
                                    "track_id": f"sp_it_{item.get('trackId', random.randint(10000, 99999))}",
                                    "artist": artist,
                                    "title": title,
                                    "genre": str(primary_genre),
                                    "url": direct_key,
                                    "service": "Spotify",
                                    "cover_url": cov_url,
                                    "cover_path": "",
                                },
                                allow_cover_download=(idx < 14),
                            )
                        )
            except Exception as e:
                self._add_log(f"[SpotifyPublic] Ошибка запроса iTunes API ({query}): {e}")

        # 3. Резервный поиск через Яндекс Музыку
        if not tracks:
            client = self.ym_client or self.ym_anon_client
            if client is not None:
                try:
                    term = random.choice(self.PUBLIC_WAVE_SEEDS) if query == "__chart__" else query
                    sr = client.search(term, type_="track")
                    if sr and sr.tracks and sr.tracks.results:
                        for idx, tr in enumerate(sr.tracks.results[:limit]):
                            artists = ", ".join(a.name for a in tr.artists) if tr.artists else "Artist"
                            cov_url = self._extract_yandex_cover_url(tr)
                            tracks.append(
                                self._decorate_track(
                                    {
                                        "track_id": f"sp_ym_{tr.id}",
                                        "artist": artists,
                                        "title": tr.title,
                                        "genre": genre_label,
                                        "url": f"ym_track://{tr.id}",
                                        "service": "Spotify",
                                        "cover_url": cov_url,
                                        "cover_path": "",
                                    },
                                    allow_cover_download=(idx < 14),
                                )
                            )
                except Exception as e:
                    self._add_log(f"[SpotifyPublic] Ошибка резервного поиска YM: {e}")

        return self._deduplicate_tracks(tracks)

    # ==================== АВТОРИЗАЦИЯ И СИНХРОНИЗАЦИЯ 5000+ ТРЕКОВ ====================

    def open_yandex_login_browser(self) -> str:
        return OAuthHelper.open_yandex_oauth_page()

    def connect_yandex(self, raw_token: str) -> str:
        clean_token = OAuthHelper.extract_token_from_input(raw_token)
        if not clean_token:
            self._add_log("[Yandex] OAuth-токен не указан")
            return "Укажите OAuth-токен Яндекс Музыки в настройках для синхронизации медиатеки"
        if YandexClient is None:
            return "Установите пакет yandex-music (pip install yandex-music)"
        with self._ym_auth_lock:
            try:
                client = YandexClient(clean_token)
                for attempt in range(2):
                    try:
                        client.init(timeout=12)
                        break
                    except (TimeoutError, TimedOutError, NetworkError):
                        if attempt == 1:
                            raise
                self.ym_client = client
                acc = self.ym_client.me.account
                login_name = getattr(acc, "login", "Пользователь Яндекс")
                self._add_log("[Yandex] Авторизация подтверждена")
                synced = self._sync_yandex_library()
                if not synced:
                    return "Яндекс Музыка подключена. Не удалось обновить медиатеку."
                return f"Подключено: {login_name} (Загружено треков: {len(self.ym_liked_tracks)})"
            except (TimeoutError, TimedOutError, NetworkError):
                return "Яндекс Музыка не ответила после повторного запроса."
            except Exception as error:
                self._add_log(f"[Yandex] Ошибка входа: {type(error).__name__}")
                return "Не удалось подключить Яндекс Музыку. Проверьте авторизацию."

    def _parse_ym_track_objects(self, full_tracks: List[Any], default_genre: str = "Yandex Music") -> List[Dict[str, Any]]:
        parsed: List[Dict[str, Any]] = []
        for tr in full_tracks:
            if tr is None:
                continue
            artists = ", ".join(a.name for a in tr.artists) if getattr(tr, "artists", None) else "Яндекс Артист"
            genre = (
                tr.albums[0].genre
                if (getattr(tr, "albums", None) and len(tr.albums) > 0 and getattr(tr.albums[0], "genre", None))
                else default_genre
            )
            cov_url = self._extract_yandex_cover_url(tr)
            dur_ms = int(getattr(tr, "duration_ms", 0) or 0)
            parsed.append({
                "track_id": f"ym_{tr.id}",
                "artist": artists,
                "title": str(getattr(tr, "title", "Unknown")),
                "genre": str(genre),
                "url": f"ym_track://{tr.id}",
                "service": "Yandex",
                "cover_url": cov_url,
                "cover_path": "",
                "duration_ms": dur_ms,
                "album": str(tr.albums[0].title or "") if getattr(tr, "albums", None) else "",
                "album_id": str(tr.albums[0].id or "") if getattr(tr, "albums", None) else "",
                "isrc": str(getattr(tr, "isrc", None) or ""),
                "version": str(getattr(tr, "version", None) or ""),
                "explicit": getattr(tr, "explicit", None),
            })
        return parsed

    def sync_yandex_library(self, progress=None) -> Dict[str, Any]:
        if not self._ym_auth_lock.acquire(blocking=False):
            return {"ok": False, "message": "Синхронизация Яндекс Музыки уже выполняется."}
        try:
            if self.ym_client is None:
                return {"ok": False, "message": "Сначала подключите Яндекс Музыку в настройках."}
            ok = self._sync_yandex_library(progress)
            return {"ok": ok, "message": (
                f"Яндекс Музыка: загружено {len(self.ym_liked_tracks)} треков."
                if ok else "Не удалось обновить медиатеку Яндекс Музыки. Используется сохранённая копия."
            )}
        finally:
            self._ym_auth_lock.release()

    def _sync_yandex_library(self, progress=None) -> bool:
        client = self.ym_client
        if client is None:
            return False
        try:
            likes = client.users_likes_tracks(timeout=12)
            if likes is None or likes.tracks is None:
                return False
            references = {}
            for entry in likes.tracks:
                track_id = str(entry.id)
                references.setdefault(track_id, f"{track_id}:{entry.album_id}" if entry.album_id else track_id)
            with self._lock:
                cached = {str(t["track_id"]): t for t in self.ym_liked_tracks if not t.get("origin_service")}

            def fetch(ids):
                for attempt in range(2):
                    try:
                        return self._parse_ym_track_objects(client.tracks(ids, timeout=15))
                    except (TimeoutError, TimedOutError, NetworkError):
                        if attempt == 1:
                            raise

            ids = list(references.values())
            fetched = {}
            with ThreadPoolExecutor(max_workers=3) as pool:
                batches = {pool.submit(fetch, ids[i:i+100]): len(ids[i:i+100]) for i in range(0, len(ids), 100)}
                completed = 0
                for batch in as_completed(batches):
                    fetched.update({t["track_id"]: t for t in batch.result()})
                    completed += batches[batch]
                    if progress:
                        progress(completed, len(ids))
            tracks = []
            for track_id in references:
                key = f"ym_{track_id}"
                track = fetched.get(key) or cached.get(key)
                if track is None:
                    self._add_log("[YandexSync] Ответ не содержит все записи избранного")
                    return False
                tracks.append(track)

            user_playlists = client.users_playlists_list(timeout=12)
            if user_playlists is None:
                return False
            with self._lock:
                previous = {p["id"]: p for p in self.ym_playlists}
                playlists = []
                for item in user_playlists:
                    kind = str(item.kind)
                    playlist_id = f"ym_kind_{kind}"
                    playlists.append(dict(previous.get(playlist_id, {}),
                                          id=playlist_id, kind=kind, title=f"🟡 {item.title}", service="Yandex"))
                offline = [t for t in self.ym_liked_tracks if t.get("origin_service")]
                self.ym_liked_tracks = tracks + offline
                self.ym_playlists = playlists + [p for p in previous.values() if not p["id"].startswith("ym_kind_")]
                self._rebuild_like_indexes_locked()
            self._invalidate_tab_cache("tab::Yandex")
            self._invalidate_tab_cache("tab::Merged")
            return self._save_cloud_cache()

        except Exception as error:
            self._add_log(f"[YandexSync] Ошибка синхронизации: {type(error).__name__}")
            return False

    SPOTIFY_OAUTH_SCOPES = (
        "user-library-read user-library-modify "
        "playlist-read-private playlist-read-collaborative "
        "playlist-modify-public playlist-modify-private"
    )

    def _build_spotify_auth_manager(self, cid: str, secret: str, redir: str, open_browser: bool, cache_file: str) -> Any:
        if secret:
            return SpotifyOAuth(
                client_id=cid,
                client_secret=secret,
                redirect_uri=redir,
                scope=self.SPOTIFY_OAUTH_SCOPES,
                open_browser=open_browser,
                cache_path=cache_file,
            )
        return SpotifyPKCE(
            client_id=cid,
            redirect_uri=redir,
            scope=self.SPOTIFY_OAUTH_SCOPES,
            open_browser=open_browser,
            cache_path=cache_file,
        )

    def _try_restore_cached_spotify_oauth(self) -> bool:
        if spotipy is None:
            return False
        with self._sp_auth_lock:
            if self.sp_client is not None:
                return True
            if os.path.exists(self.CONFIG_PATH):
                try:
                    with open(self.CONFIG_PATH, "r", encoding="utf-8") as f:
                        srv = (json.load(f).get("services") or {})
                    if not self._sp_client_id:
                        self._sp_client_id = str(srv.get("spotify_client_id", "")).strip()
                    if not self._sp_client_secret:
                        self._sp_client_secret = str(srv.get("spotify_client_secret", "")).strip()
                    self._sp_redirect_uri = str(srv.get("spotify_redirect_uri", "")).strip() or "http://127.0.0.1:8888/callback"
                except Exception:
                    pass

            cid = self._sp_client_id.strip()
            secret = self._sp_client_secret.strip()
            redir = self._sp_redirect_uri.strip() or "http://127.0.0.1:8888/callback"
            cache_file = os.path.join("config", ".spotify_oauth_cache")
            appdata = self._appdata_config_dir()
            if appdata and not os.path.exists(cache_file):
                appdata_cache = os.path.join(appdata, ".spotify_oauth_cache")
                if os.path.exists(appdata_cache):
                    try:
                        import shutil as _shutil
                        os.makedirs("config", exist_ok=True)
                        _shutil.copy2(appdata_cache, cache_file)
                    except Exception:
                        pass

            if not cid or not os.path.exists(cache_file):
                return False
            try:
                auth_manager = self._build_spotify_auth_manager(cid, secret, redir, False, cache_file)
                cached_info = auth_manager.get_cached_token()
                if not cached_info:
                    return False
                if not cached_info.get("access_token"):
                    return False
                self.sp_client = spotipy.Spotify(auth_manager=auth_manager, requests_timeout=8, retries=0)
                self._backup_file_to_appdata(cache_file)
                self._add_log("[SpotifyOAuth] Сессия каталога восстановлена")
                return True
            except Exception as error:
                self._add_log(f"[SpotifyOAuth] Не удалось восстановить сессию ({type(error).__name__})")
                return False

    def get_spotify_sync_status(self) -> Dict[str, Any]:
        return {
            "in_progress": bool(self._sp_sync_in_progress),
            "percent": int(self._sp_sync_percent),
            "message": self._sp_sync_progress_text,
            "authenticated": self.sp_client is not None,
            "liked_count": len(self.sp_liked_tracks),
            "playlists_count": len(self.sp_playlists),
        }

    def connect_spotify(self, client_id: str, client_secret: str, redirect_uri: str = "http://127.0.0.1:8888/callback") -> str:
        cid = (client_id or "").strip()
        secret = (client_secret or "").strip()
        redir = (redirect_uri or "").strip() or "http://127.0.0.1:8888/callback"
        self._sp_client_id = cid
        self._sp_client_secret = secret
        self._sp_redirect_uri = redir
        if not cid:
            self.sp_client = None
            self._add_log("[Spotify] Client ID не указан — активен публичный поиск Open Spotify")
            return "Укажите Spotify Client ID (и Client Secret либо PKCE) для OAuth 2.0 авторизации"
        if spotipy is None:
            return "Пакет spotipy не установлен (выполните: pip install spotipy)"
        try:
            os.makedirs("config", exist_ok=True)
            cache_file = os.path.join("config", ".spotify_oauth_cache")
            with self._sp_auth_lock:
                auth_manager = self._build_spotify_auth_manager(cid, secret, redir, True, cache_file)
                sp_temp = spotipy.Spotify(auth_manager=auth_manager, requests_timeout=8, retries=0)
                user = sp_temp.current_user()
                self.sp_client = sp_temp
            self._backup_file_to_appdata(cache_file)
            self._backup_file_to_appdata(self.CONFIG_PATH)
            display_name = user.get("display_name") or user.get("id") or "Spotify User"
            product = str(user.get("product") or "").lower()
            self._add_log("[Spotify] Сессия каталога подтверждена")
            sync_res = self.sync_spotify_library_full()
            return f"Подключено: {display_name} ({product or 'Spotify'}). {sync_res.get('message', '')}"
        except Exception as e:
            self.sp_client = None
            self._add_log(f"[Spotify] Не удалось подключить каталог ({type(e).__name__})")
            return "Не удалось подключить Spotify Web API. Проверьте согласие в браузере и настройки приложения."

    def sync_spotify_library_full(self) -> Dict[str, Any]:
        if self.sp_client is None:
            return {
                "ok": False,
                "auth_required": True,
                "message": "Для синхронизации медиатеки подключите Spotify Web API. Ключ Soloist используется для воспроизведения.",
            }
        if self._sp_sync_in_progress:
            return {"ok": False, "message": "Синхронизация Spotify уже выполняется..."}

        self._sp_sync_in_progress = True
        self._sp_sync_percent = 5
        self._sp_sync_progress_text = "Подключение к Spotify Web API..."
        try:
            def _on_progress(text: str, cur: int, tot: int) -> None:
                self._sp_sync_progress_text = text
                if tot > 0:
                    self._sp_sync_percent = min(95, max(10, int((cur * 90) / tot)))
                self._add_log(f"[SpotifySync] {text}")

            synced = self.spotify_library.sync_full_library(self.sp_client, progress_cb=_on_progress)
            loaded_sp = self._deduplicate_tracks(synced.get("liked_tracks") or [])
            synced_collections = synced.get("playlists") or []

            with self._lock:
                offline = [t for t in self.sp_liked_tracks if t.get("origin_service")]
                self.sp_liked_tracks = loaded_sp + offline
                synced_ids = {str(p.get("id")) for p in synced_collections}
                retryable = set(synced.get("retryable_playlists", []))
                retained = [
                    p for p in self.sp_playlists
                    if p.get("id") not in synced_ids and (
                        p.get("id") in retryable or str(p.get("id", "")).startswith(("sp_custom_", "sp_transfer_"))
                    )
                ]
                self.sp_playlists = synced_collections + retained
                self._rebuild_like_indexes_locked()

            self._invalidate_tab_cache("tab::Spotify")
            self._invalidate_tab_cache("tab::Merged")
            if not self._save_cloud_cache():
                return {"ok": False, "message": "Не удалось сохранить медиатеку Spotify на диск."}
            self._sp_sync_percent = 100
            summary = (
                f"Синхронизировано: {len(self.sp_liked_tracks)} избранных треков, "
                f"{len(synced_collections)} плейлистов и альбомов"
            )
            self._sp_sync_progress_text = summary
            self._add_log(f"[SpotifySync] {summary}")
            return {
                "ok": True,
                "liked_count": len(self.sp_liked_tracks),
                "playlists_count": len(synced_collections),
                "message": summary,
            }
        except Exception as e:
            status = getattr(e, "http_status", None)
            if status == 401:
                self.sp_client = None
            err_msg = f"Ошибка синхронизации Spotify ({status or type(e).__name__})"
            self._sp_sync_progress_text = err_msg
            self._add_log(f"[SpotifySync] {err_msg}")
            return {"ok": False, "message": err_msg, "auth_required": status == 401}
        finally:
            self._sp_sync_in_progress = False

    def _sync_spotify_library(self) -> None:
        self.sync_spotify_library_full()

    # ==================== ПОТОКОВЫЙ СТРИМИНГ, КЭШ URL (20 МИН) И PREFETCH 256 КБ ====================

    def _get_cached_upstream(self, raw_key: str) -> str:
        now = time.time()
        with self._lock:
            entry = self._upstream_url_cache.get(raw_key)
            if entry is None:
                return ""
            url, ts = entry
            if (now - ts) < self.URL_CACHE_TTL_SEC:
                return url
            self._upstream_url_cache.pop(raw_key, None)
            return ""

    def _set_cached_upstream(self, raw_key: str, upstream_url: str) -> None:
        if not raw_key or not upstream_url:
            return
        with self._lock:
            self._upstream_url_cache[raw_key] = (upstream_url, time.time())

    def _extract_yandex_mp3_link(self, track_id_or_obj: Any, preferred_client: Any = None) -> str:
        client = preferred_client or self.ym_client or self.ym_anon_client
        if client is None:
            return ""
        try:
            if isinstance(track_id_or_obj, (str, int)):
                clean_id = str(track_id_or_obj).replace("ym_", "").strip()
                if not clean_id:
                    return ""
                cache_key = f"ym_track://{clean_id}"
                cached = self._get_cached_upstream(cache_key)
                if cached:
                    return cached
                info_list = client.tracks_download_info(clean_id, get_direct_links=True)
            else:
                clean_id = str(getattr(track_id_or_obj, "id", ""))
                cache_key = f"ym_track://{clean_id}" if clean_id else ""
                if cache_key:
                    cached = self._get_cached_upstream(cache_key)
                    if cached:
                        return cached
                info_list = track_id_or_obj.get_download_info(get_direct_links=True)

            if not info_list:
                return ""

            mp3_infos = [
                i for i in info_list
                if getattr(i, "codec", "").lower() == "mp3" and getattr(i, "direct_link", "")
            ]
            if mp3_infos:
                mp3_infos.sort(key=lambda x: getattr(x, "bitrate_in_kbps", 0), reverse=True)
                best = mp3_infos[0]
                if cache_key:
                    self._set_cached_upstream(cache_key, best.direct_link)
                self._add_log(
                    f"[YandexMP3] Прямой поток MP3 ({getattr(best, 'bitrate_in_kbps', '?')} kbps)"
                )
                return best.direct_link

            for i in info_list:
                codec = getattr(i, "codec", "").lower()
                link = getattr(i, "direct_link", "")
                if link and "aac" not in codec:
                    if cache_key:
                        self._set_cached_upstream(cache_key, link)
                    return link
        except Exception as e:
            err_s = str(e)
            if "451" in err_s or "Unavailable" in err_s:
                self._add_log(f"[YandexMP3] Трек недоступен по региону/правам (451 Legal): {track_id_or_obj}")
            else:
                self._add_log(f"[YandexMP3] Ошибка получения MP3-ссылки: {err_s[:120]}")
        return ""

    @classmethod
    def _is_track_match(cls, query: str, cand_artist: str, cand_title: str) -> bool:
        if " - " in query:
            exp_artist, exp_title = query.split(" - ", 1)
            return cls._is_artist_and_title_match(exp_artist, exp_title, cand_artist, cand_title)
        q_tokens = set(cls._normalize_text(query).split())
        c_tokens = set(cls._normalize_text(f"{cand_artist} {cand_title}").split())
        if not q_tokens or not c_tokens:
            return False
        overlap = len(q_tokens & c_tokens) / max(1, len(q_tokens))
        return overlap >= 0.65

    @classmethod
    def _is_artist_and_title_match(
        cls, exp_artist: str, exp_title: str, cand_artist: str, cand_title: str
    ) -> bool:
        norm_exp_title = cls._normalize_text(exp_title)
        norm_cand_title = cls._normalize_text(cand_title)
        if not norm_exp_title or not norm_cand_title:
            return False
        t_exp = set(norm_exp_title.split())
        t_cand = set(norm_cand_title.split())
        title_overlap = len(t_exp & t_cand) / max(1, len(t_exp))
        if title_overlap < 0.65 and norm_exp_title not in norm_cand_title:
            return False

        primary_exp_art = re.split(r"[,&/;]|(?:\s+feat\.?\s+)|(?:\s+ft\.?\s+)", exp_artist or "", maxsplit=1)[0]
        a_exp = set(cls._normalize_text(primary_exp_art or exp_artist).split())
        a_cand = set(cls._normalize_text(cand_artist).split())
        if not a_exp or not a_cand:
            return False
        artist_overlap = len(a_exp & a_cand) / max(1, len(a_exp))
        return artist_overlap >= 0.50

    def _resolve_via_yandex_search(self, search_query: str) -> str:
        clean_q = re.sub(r"\s+", " ", (search_query or "").replace("\xa0", " ")).strip()
        if not clean_q:
            return ""
        q_key = f"ym_search::{clean_q.lower()}"
        cached = self._get_cached_upstream(q_key)
        if cached:
            return cached

        for client in (self.ym_client, self.ym_anon_client):
            if client is None:
                continue
            try:
                sr = client.search(clean_q, type_="track")
                results = (sr.tracks.results if (sr and sr.tracks and sr.tracks.results) else [])[:6]
                for ym_tr in results:
                    if getattr(ym_tr, "available", True) is False:
                        self._add_log(f"[Bridge->YM] Пропуск недоступного трека id={ym_tr.id}")
                        continue
                    cand_art = ", ".join(a.name for a in ym_tr.artists) if getattr(ym_tr, "artists", None) else ""
                    cand_tit = str(getattr(ym_tr, "title", ""))
                    if not self._is_track_match(clean_q, cand_art, cand_tit):
                        continue
                    mp3_url = self._extract_yandex_mp3_link(ym_tr.id, preferred_client=client)
                    if mp3_url:
                        self._set_cached_upstream(q_key, mp3_url)
                        self._add_log(f"[Bridge->YM] Найден полный MP3 для '{clean_q}' (id={ym_tr.id})")
                        return mp3_url
            except Exception as e:
                self._add_log(f"[Bridge->YM] Ошибка кросс-поиска: {str(e)[:120]}")
        return ""

    def _resolve_via_deezer_mp3(self, search_query: str) -> str:
        clean_q = re.sub(r"\s+", " ", (search_query or "").replace("\xa0", " ")).strip()
        if not clean_q:
            return ""
        try:
            resp = _SHARED_HTTP_SESSION.get(
                "https://api.deezer.com/search",
                params={"q": clean_q, "limit": 4},
                timeout=(4.0, 4.0),
            )
            if resp.status_code == 200:
                for item in resp.json().get("data", []):
                    cand_art = str((item.get("artist") or {}).get("name", ""))
                    cand_tit = str(item.get("title", ""))
                    if not self._is_track_match(clean_q, cand_art, cand_tit):
                        continue
                    preview = (item.get("preview") or "").strip()
                    if preview.startswith("http"):
                        self._add_log(f"[Bridge->Deezer] Получен 30-сек превью MP3-поток (Deezer) для '{clean_q}'")
                        return preview
        except Exception as e:
            self._add_log(f"[Bridge->Deezer] Таймаут/ошибка: {str(e)[:100]}")
        return ""

    def _resolve_via_audius_mp3(self, search_query: str) -> str:
        clean_q = re.sub(r"\s+", " ", (search_query or "").replace("\xa0", " ")).strip()
        if not clean_q:
            return ""
        try:
            resp = _SHARED_HTTP_SESSION.get(
                "https://discoveryprovider.audius.co/v1/tracks/search",
                params={"query": clean_q, "app_name": "Melodia"},
                timeout=(4.0, 4.0),
            )
            if resp.status_code == 200:
                data = resp.json().get("data", [])
                for item in data[:5]:
                    tid = item.get("id")
                    if not tid:
                        continue
                    cand_art = str((item.get("user") or {}).get("name", ""))
                    cand_tit = str(item.get("title", ""))
                    if not self._is_track_match(clean_q, cand_art, cand_tit):
                        continue
                    stream_u = (
                        f"https://discoveryprovider.audius.co/v1/tracks/{tid}/stream"
                        "?app_name=Melodia"
                    )
                    try:
                        chk = _SHARED_HTTP_SESSION.head(stream_u, allow_redirects=True, timeout=(3.0, 3.0))
                        if chk.status_code in (200, 206):
                            self._add_log(f"[Bridge->Audius] Получен полный MP3-поток для '{clean_q}'")
                            return stream_u
                    except Exception:
                        continue
        except Exception as e:
            self._add_log(f"[Bridge->Audius] Таймаут/ошибка: {str(e)[:100]}")
        return ""

    def _resolve_upstream_raw(self, raw_spec: str) -> str:
        try:
            raw = (raw_spec or "").strip()
            if not raw:
                return ""

            cached = self._get_cached_upstream(raw)
            if cached:
                return cached

            if raw.startswith("ym_track://"):
                ym_id = raw.replace("ym_track://", "").strip()
                mp3 = self._extract_yandex_mp3_link(ym_id)
                if mp3:
                    self._set_cached_upstream(raw, mp3)
                    return mp3
                return ""

            if raw.startswith("spotify_direct://"):
                now_ts = time.time()
                with self._lock:
                    fail_ts = self._failed_fallback_cache.get(raw, 0.0)
                if (now_ts - fail_ts) < 300.0:
                    return ""
                query = raw.replace("spotify_direct://", "").strip()
                ym_mp3 = self._resolve_via_yandex_search(query)
                if ym_mp3:
                    self._set_cached_upstream(raw, ym_mp3)
                    self._stream_source_labels[raw] = "Резервный поток: Яндекс Музыка (полный трек)"
                    return ym_mp3
                au_mp3 = self._resolve_via_audius_mp3(query)
                if au_mp3:
                    self._set_cached_upstream(raw, au_mp3)
                    self._stream_source_labels[raw] = "Резервный поток: Audius (полный трек)"
                    return au_mp3
                dz_mp3 = self._resolve_via_deezer_mp3(query)
                if dz_mp3:
                    self._set_cached_upstream(raw, dz_mp3)
                    self._stream_source_labels[raw] = "Резервный поток: Deezer (30 сек превью)"
                    return dz_mp3
                if raw in self._fallback_preview_map:
                    dz_cached = self._fallback_preview_map[raw]
                    self._set_cached_upstream(raw, dz_cached)
                    self._stream_source_labels[raw] = "Резервный поток: Deezer (30 сек превью)"
                    return dz_cached
                with self._lock:
                    self._failed_fallback_cache[raw] = now_ts
                return ""

            return raw
        except Exception as e:
            self._add_log(f"[Resolver] Изолированная ошибка резолвинга: {str(e)[:120]}")
            return ""

    def _on_track_activated_in_queue(self, proxy_or_raw_url: str) -> None:
        """
        При старте или предзагрузке трека из активной очереди:
        1. Прогревает следующие 3 трека в очереди (прямые ссылки + первые 512 КБ).
        """
        if not proxy_or_raw_url:
            return

        # 1. Прогрев следующих 3 треков в текущем отображаемом списке
        with self._lock:
            active_snapshot = list(self._active_track_list)

        found_idx = -1
        for idx, tr in enumerate(active_snapshot):
            if tr.get("url") == proxy_or_raw_url:
                found_idx = idx
                break

        if found_idx >= 0:
            next_three = active_snapshot[found_idx + 1 : found_idx + 4]
            if next_three:
                self._warm_up_streams_parallel(next_three, max_items=3)

    def get_stream_source_label(self, url_or_query: str) -> str:
        raw = (url_or_query or "").strip()
        with self._lock:
            return self._stream_source_labels.get(raw, "")

    def resolve_direct_stream(self, url_or_query: str, refresh: bool = False) -> str:
        raw = (url_or_query or "").strip()
        if not raw:
            self._add_log("[Resolver] Пустой идентификатор потока")
            return ""

        if raw.startswith(f"http://127.0.0.1:{self.proxy.port}/stream/"):
            self._on_track_activated_in_queue(raw)
            return raw

        if not raw.startswith(("http://", "https://", "ym_track://", "spotify_direct://")):
            if os.path.exists(raw):
                return raw
            self._add_log(f"[Resolver] Локальный файл не найден: {raw}")
            return ""

        proxy_url = self._registered_stream(raw, refresh)
        if proxy_url:
            self._on_track_activated_in_queue(proxy_url)
        return proxy_url

    def _registered_stream(self, raw, refresh=False):
        if raw.startswith(f"http://127.0.0.1:{self.proxy.port}/stream/"):
            return raw
        with self._stream_resolve_locks[hash(raw) % len(self._stream_resolve_locks)]:
            with self._lock:
                if refresh:
                    self._stream_cache.pop(raw, None)
                    self._upstream_url_cache.pop(raw, None)
                    self._failed_fallback_cache.pop(raw, None)
                cached = self._stream_cache.get(raw)
            if cached and time.time() - cached[1] < self.URL_CACHE_TTL_SEC:
                return cached[0]
            upstream = self._resolve_upstream_raw(raw)
            if not upstream:
                return ""
            proxy_url = self.proxy.register_url(upstream, key_hint=raw)
            with self._lock:
                self._stream_cache[raw] = (proxy_url, time.time())
            return proxy_url

    def prefetch_stream(self, url_or_query: str) -> str:
        raw = (url_or_query or "").strip()
        if not raw:
            return ""
        if not raw.startswith(("ym_track://", "spotify_direct://", "http://", "https://")):
            return raw if os.path.exists(raw) else ""

        try:
            proxy_url = self._registered_stream(raw)
            if proxy_url.startswith("http://127.0.0.1:"):
                self.proxy.prewarm_head(proxy_url, max_bytes=524288)
                self._add_log(f"[PreFetch 512KB] Предзагружен поток: {proxy_url}")
            return proxy_url
        except Exception as e:
            self._add_log(f"[PreFetch] Ошибка предзагрузки: {e}")
            return "" 

    def _warm_up_streams_parallel(self, tracks: List[Dict[str, Any]], max_items: int = 8) -> None:
        """
        В фоновом потоке резолвит прямые MP3-ссылки и прогревает первые 512 КБ
        в LocalStreamProxy для первых max_items треков списка.
        """
        targets = [
            tr for tr in tracks[:max_items]
            if str(tr.get("url", "")).startswith(
                ("ym_track://", "spotify_direct://", f"http://127.0.0.1:{self.proxy.port}/stream/")
            )
        ]
        if not targets:
            return

        def _bg_warm():
            def _warm_one(tr: Dict[str, Any]) -> None:
                raw_u = str(tr.get("url", ""))
                if not raw_u:
                    return
                proxy_url = self._registered_stream(raw_u)
                if proxy_url:
                    self.proxy.prewarm_head(proxy_url)

            with ThreadPoolExecutor(max_workers=4) as pool:
                futs = [pool.submit(_warm_one, t) for t in targets]
                for fut in as_completed(futs):
                    try:
                        fut.result()
                    except Exception:
                        pass

        threading.Thread(target=_bg_warm, daemon=True).start()

    def _register_active_list_and_warm(self, tracks: List[Dict[str, Any]], warm_count: int = 8) -> List[Dict[str, Any]]:
        with self._lock:
            self._active_track_list = list(tracks)
        if tracks and warm_count > 0:
            self._warm_up_streams_parallel(tracks, max_items=warm_count)
        return tracks

    # ==================== ПОИСК И БЕСКОНЕЧНАЯ «МОЯ ВОЛНА» (15–20 ТРЕКОВ) ====================

    def spotify_catalog_client(self):
        if self.sp_client is not None or spotipy is None:
            return self.sp_client
        if self._spotify_catalog_client is None:
            cid = os.environ.get("SPOTIPY_CLIENT_ID") or self._sp_client_id
            secret = os.environ.get("SPOTIPY_CLIENT_SECRET") or self._sp_client_secret
            if cid and secret:
                manager = SpotifyClientCredentials(client_id=cid, client_secret=secret)
                self._spotify_catalog_client = spotipy.Spotify(auth_manager=manager, requests_timeout=5,
                                                               retries=0)
        return self._spotify_catalog_client

    def search_catalog(self, query, source, kind):
        return self.music_catalog.search(query, source, kind)

    def open_catalog_entity(self, entity):
        result = self.music_catalog.open(entity)
        tracks = [self._decorate_track(track, allow_cover_download=False) for track in result["tracks"]]
        return dict(result, tracks=self._register_active_list_and_warm(tracks, warm_count=3))

    def global_search(self, query: str, source_filter: str = "All") -> List[Dict[str, Any]]:
        q = query.strip()
        if not q:
            return self.get_merged_tracks()

        sp_tid = self.spotify_library.extract_spotify_id(q, "track")
        if sp_tid and ("spotify" in q.lower() or len(q) == 22):
            self._add_log(f"[Search] Распознан прямой Spotify Track ID: {sp_tid}")
            tr_obj = self.spotify_library.import_public_track_by_link(sp_tid)
            if tr_obj:
                dec = self._decorate_track(tr_obj, allow_cover_download=False)
                return self._register_active_list_and_warm([dec], warm_count=0)
            return []

        sp_aid = self.spotify_library.extract_spotify_id(q, "album")
        if sp_aid and ("spotify" in q.lower()):
            self._add_log(f"[Search] Распознана ссылка на альбом Spotify: id={sp_aid}")
            alb = self.spotify_library.import_public_album_by_link(sp_aid)
            if alb and alb.get("tracks"):
                dec_tracks = [self._decorate_track(t, allow_cover_download=False) for t in alb["tracks"]]
                return self._register_active_list_and_warm(dec_tracks, warm_count=0)
            return []

        sp_pid = self._extract_spotify_playlist_id(q)
        if sp_pid:
            self._add_log(f"[Search] Распознана ссылка на плейлист Spotify: id={sp_pid}")
            scraped = self.spotify_library.import_public_playlist_by_link(sp_pid) or self._scrape_spotify_embed_playlist(sp_pid)
            if scraped and scraped.get("tracks"):
                self.save_custom_spotify_playlist(scraped)
                return self._register_active_list_and_warm(scraped["tracks"], warm_count=3)
            return []

        self._add_log(f"[Search] Поиск '{q}' (фильтр: {source_filter})")
        results_ym: List[Dict[str, Any]] = []
        results_sp: List[Dict[str, Any]] = []
        results_loc: List[Dict[str, Any]] = []

        def _search_yandex():
            if source_filter not in ("All", "Yandex"):
                return
            client = self.ym_client or self.ym_anon_client
            if client is None and YandexClient is not None:
                try:
                    self.ym_anon_client = YandexClient().init()
                    client = self.ym_anon_client
                except Exception:
                    client = None

            if client is not None:
                try:
                    search_res = client.search(q, type_="track")
                    if search_res and search_res.tracks and search_res.tracks.results:
                        for tr in search_res.tracks.results[:15]:
                            parsed = self._parse_ym_track_objects([tr])
                            results_ym.extend(self._decorate_track(t, False) for t in parsed)
                except Exception as e:
                    self._add_log(f"[Search YM] Ошибка: {e}")

        def _search_spotify():
            if source_filter not in ("All", "Spotify"):
                return
            raw_sp: List[Dict[str, Any]] = []

            client = self.spotify_catalog_client()
            if client is not None:
                try:
                    res = client.search(q=q, type="track", limit=10)
                    for tr in (res.get("tracks") or {}).get("items", []):
                        if tr and tr.get("id"):
                            payload = self.spotify_library.web_track_payload(tr)
                            raw_sp.append(self._decorate_track(payload, allow_cover_download=False))
                except Exception:
                    self._add_log("[Search SP] Spotify Web API недоступен, использую публичный поиск")

            if not raw_sp:
                with self._lock:
                    local_sp_pool = list(self.sp_liked_tracks)
                    for pl in self.sp_playlists:
                        local_sp_pool.extend(pl.get("tracks") or [])
                open_sp_tracks = self.spotify_library.search_open_spotify_tracks(
                    q, limit=12, local_spotify_pool=local_sp_pool
                )
                for item in open_sp_tracks:
                    raw_sp.append(self._decorate_track(item, allow_cover_download=False))

            if not raw_sp:
                self._add_log(
                    f"[Search SP] Open Spotify не вернул треков с настоящим Spotify URI по запросу '{q}' "
                    "(подмена на Deezer/iTunes отключена)"
                )

            results_sp.extend(self._deduplicate_tracks(raw_sp)[:12])

        def _search_local():
            if source_filter not in ("All", "Local"):
                return
            tokens = self._recording_text(q).split()
            for tr in self._cached_local_tracks:
                fields = self._recording_text(f"{tr.get('artist', '')} {tr.get('title', '')}")
                if tokens and all(token in fields for token in tokens):
                    results_loc.append(self._decorate_track(tr, allow_cover_download=False))

        with ThreadPoolExecutor(max_workers=3) as pool:
            f1 = pool.submit(_search_yandex)
            f2 = pool.submit(_search_spotify)
            f3 = pool.submit(_search_local)
            f1.result()
            f2.result()
            f3.result()

        results_ym = self._deduplicate_tracks(results_ym)
        results_sp = self._deduplicate_tracks(results_sp)

        combined: List[Dict[str, Any]] = []
        max_len = max(len(results_ym), len(results_sp), len(results_loc), 0)
        for i in range(max_len):
            if i < len(results_ym):
                combined.append(results_ym[i])
            if i < len(results_sp):
                combined.append(results_sp[i])
            if i < len(results_loc):
                combined.append(results_loc[i])

        normalized_query = self._recording_text(q)
        tokens = normalized_query.split()

        def relevance(track):
            artist, title = self._recording_name(track)
            if normalized_query in (title, f"{artist} {title}", f"{title} {artist}"):
                return 0
            if artist == normalized_query or title.startswith(normalized_query):
                return 1
            if tokens and all(token in f"{artist} {title}" for token in tokens):
                return 2
            return 3

        combined.sort(key=relevance)
        self._add_log(f"[Search] Найдено результатов: {len(combined)}")
        return self._register_active_list_and_warm(combined, warm_count=8)

    def _load_listening_history_profile(self, max_lines: int = 150) -> tuple:
        artist_counts: Dict[str, int] = {}
        recent_keys: set = set()
        hist_path = os.path.join("config", "listening_history.log")
        if os.path.exists(hist_path):
            try:
                with open(hist_path, "r", encoding="utf-8", errors="ignore") as hf:
                    lines = [ln.strip() for ln in hf.read().splitlines() if ln.strip()][-max_lines:]
                for ln in lines:
                    # Формат: [YYYY-MM-DD HH:MM:SS] [Service] Artist — Title
                    m = re.match(r"^\[[^\]]+\]\s*\[([^\]]+)\]\s*(.+?)\s+[—-]\s+(.+)$", ln)
                    if not m:
                        continue
                    art = m.group(2).strip()
                    tit = m.group(3).strip()
                    primary = art.split(",")[0].strip()
                    if primary and primary.lower() not in ("unknown", "spotify", "yandex"):
                        artist_counts[primary] = artist_counts.get(primary, 0) + 1
                    recent_keys.add(self._normalize_track_key(art, tit))
            except Exception:
                pass

        for tr in (self.ym_liked_tracks[:40] + self.sp_liked_tracks[:40]):
            primary = str(tr.get("artist") or "").split(",")[0].strip()
            if primary and primary.lower() not in ("unknown", "spotify", "yandex"):
                artist_counts[primary] = artist_counts.get(primary, 0) + 2

        ranked_artists = [a for a, _ in sorted(artist_counts.items(), key=lambda kv: kv[1], reverse=True)]
        with self._lock:
            recent_keys.update(self._wave_recent_keys[-60:])
        return ranked_artists, recent_keys

    def _fetch_wave_batch(self, source_filter: str = "All", rotor_calls: int = 3) -> List[Dict[str, Any]]:
        """
        Формирует пачку из 15–20 треков единой «Волны Melodia»:
        - Яндекс Музыка: Rotor API + персонализированные сиды из истории прослушивания и лайков
        - Spotify: реальные треки с настоящими spotify:track:<ID> через Open Spotify / OAuth / медиатеку
        - Исключает недавно проигранные треки и фиктивные Deezer/iTunes ID
        """
        self._wave_cursor += 1
        ym_wave: List[Dict[str, Any]] = []
        sp_wave: List[Dict[str, Any]] = []
        ranked_artists, recent_keys = self._load_listening_history_profile()
        seed_pool = ranked_artists + self.PUBLIC_WAVE_SEEDS

        if source_filter in ("All", "Yandex"):
            if self.ym_client is not None:
                last_queue_id: Optional[str] = self._wave_last_rotor_id or None
                seen_rotor_ids: set = set()
                for call_idx in range(rotor_calls):
                    try:
                        if last_queue_id:
                            rotor = self.ym_client.rotor_station_tracks("user:onyourwave", queue=last_queue_id)
                        else:
                            rotor = self.ym_client.rotor_station_tracks("user:onyourwave")
                        seqs = getattr(rotor, "sequence", None) or []
                        if not seqs:
                            break
                        for seq in seqs:
                            tr = getattr(seq, "track", None)
                            if tr is None:
                                continue
                            tid_raw = str(getattr(tr, "id", ""))
                            if not tid_raw:
                                continue
                            last_queue_id = tid_raw
                            if tid_raw in seen_rotor_ids:
                                continue
                            seen_rotor_ids.add(tid_raw)
                            artists = ", ".join(a.name for a in tr.artists) if getattr(tr, "artists", None) else "Яндекс Артист"
                            title_str = str(getattr(tr, "title", "Unknown"))
                            if self._normalize_track_key(artists, title_str) in recent_keys:
                                continue
                            cov_url = self._extract_yandex_cover_url(tr)
                            ym_wave.append(
                                self._decorate_track(
                                    {
                                        "track_id": f"ym_{tid_raw}",
                                        "artist": artists,
                                        "title": title_str,
                                        "genre": "🌊 Волна Melodia (Яндекс)",
                                        "url": f"ym_track://{tid_raw}",
                                        "service": "Yandex",
                                        "cover_url": cov_url,
                                        "cover_path": "",
                                    },
                                    allow_cover_download=(len(ym_wave) < 12),
                                )
                            )
                    except Exception as e:
                        self._add_log(f"[Wave YM] Ошибка Rotor API (шаг {call_idx + 1}): {e}")
                        break

                if last_queue_id:
                    self._wave_last_rotor_id = last_queue_id

            if len(ym_wave) < 10:
                seed = seed_pool[self._wave_cursor % len(seed_pool)]
                fallback_ym = self.global_search(seed, source_filter="Yandex")[:12]
                for item in fallback_ym:
                    if self._normalize_track_key(item.get("artist", ""), item.get("title", "")) in recent_keys:
                        continue
                    item["genre"] = f"🌊 Волна Melodia • {item.get('genre', 'Yandex')}"
                    ym_wave.append(item)

        if source_filter in ("All", "Spotify"):
            if len(sp_wave) < 10:
                with self._lock:
                    local_sp_pool = list(self.sp_liked_tracks)
                    for pl in self.sp_playlists:
                        local_sp_pool.extend(pl.get("tracks") or [])

                # 1. Ищем через Open Spotify по любимым/недавним исполнителям пользователя
                seed_a = seed_pool[self._wave_cursor % len(seed_pool)]
                seed_b = seed_pool[(self._wave_cursor + 3) % len(seed_pool)]
                open_hits = self.spotify_library.search_open_spotify_tracks(
                    seed_a, limit=8, local_spotify_pool=local_sp_pool
                ) + self.spotify_library.search_open_spotify_tracks(
                    seed_b, limit=8, local_spotify_pool=local_sp_pool
                )

                # 2. Добавляем треки из внутреннего пула Open Spotify (без засорения пользовательских плейлистов)
                internal_pool = self.spotify_library._get_internal_open_spotify_pool()
                if internal_pool:
                    random.shuffle(internal_pool)
                    open_hits.extend(internal_pool[:12])

                # 3. Перемешиваем личные лайки Spotify с реальными URI
                liked_sp_copy = list(local_sp_pool)
                random.shuffle(liked_sp_copy)
                open_hits.extend(liked_sp_copy[:12])

                for idx, cand in enumerate(open_hits):
                    clean_id = self.spotify_library.extract_spotify_id(
                        str(cand.get("spotify_uri") or cand.get("track_id") or cand.get("url") or ""), "track"
                    )
                    if not clean_id:
                        continue
                    if self._normalize_track_key(cand.get("artist", ""), cand.get("title", "")) in recent_keys:
                        continue
                    dec = self._decorate_track(cand, allow_cover_download=(idx < 12))
                    dec["genre"] = "🌊 Волна Melodia (Spotify)"
                    sp_wave.append(dec)

        ym_wave = self._deduplicate_tracks(ym_wave)
        sp_wave = self._deduplicate_tracks(sp_wave)

        if source_filter == "Yandex":
            target_tracks = ym_wave[:18]
        elif source_filter == "Spotify":
            target_tracks = sp_wave[:18]
        else:
            combined: List[Dict[str, Any]] = []
            seen_wave_keys = set()
            max_len = max(len(ym_wave), len(sp_wave), 0)
            for i in range(max_len):
                for candidate_list in (ym_wave, sp_wave):
                    if i < len(candidate_list):
                        tr = candidate_list[i]
                        k = f"{tr.get('service')}::{self._normalize_track_key(tr.get('artist', ''), tr.get('title', ''))}"
                        if k not in seen_wave_keys:
                            seen_wave_keys.add(k)
                            combined.append(tr)
            target_tracks = combined[:20]

        shuffled = self.smart_shuffle_tracks(target_tracks) if len(target_tracks) > 2 else target_tracks
        with self._lock:
            for tr in shuffled:
                rk = self._normalize_track_key(tr.get("artist", ""), tr.get("title", ""))
                if rk:
                    self._wave_recent_keys.append(rk)
            if len(self._wave_recent_keys) > 120:
                self._wave_recent_keys = self._wave_recent_keys[-80:]
        return shuffled

    def get_my_wave_recommendations(self, source_filter: str = "All", restart: bool = False) -> List[Dict[str, Any]]:
        self._add_log(f"[Wave] Запрос потока 'Моя волна' ({source_filter})")
        batch = self._fetch_wave_batch(source_filter=source_filter, rotor_calls=3)
        return self._register_active_list_and_warm(batch, warm_count=8)

    def get_track_radio(self, track: Dict[str, Any]) -> List[Dict[str, Any]]:
        artist = track.get("artist", "").split(",")[0].strip()
        query = artist or track.get("title", "")
        if not query:
            return []

        candidates = self._deduplicate_tracks(self.global_search(query, source_filter="All"))
        for c in candidates:
            c["genre"] = f"📻 Радио по треку «{track.get('title', '')[:20]}»"
        shuffled = self.smart_shuffle_tracks(candidates)
        return self._register_active_list_and_warm(shuffled, warm_count=8)

    # ==================== ЛАЙКИ, ПЛЕЙЛИСТЫ И ЛОКАЛЬНЫЕ ПАПКИ ====================

    def toggle_like(self, track: Dict[str, Any], target_service: str = "") -> Dict[str, Any]:
        srv = target_service if target_service in ("Yandex", "Spotify", "Both") else track.get("service", "Yandex")
        if srv == "Local":
            srv = "Yandex"

        targets = ("Yandex", "Spotify") if srv == "Both" else (srv,)
        status_parts = []
        updates = []

        with self._lock:
            for service in targets:
                route = (track.get("sources") or {}).get(service)
                if route is None and track.get("service") == service:
                    route = self._catalog_track_source(track)
                tid = route["track_id"] if route else str(track.get("track_id") or "")
                liked_list = self.ym_liked_tracks if service == "Yandex" else self.sp_liked_tracks
                existing = next((i for i, t in enumerate(liked_list) if self._like_track_id(t, service) == tid), None)
                label = "Яндекс Музыка" if service == "Yandex" else "Spotify"
                if existing is not None and srv != "Both":
                    removed = liked_list.pop(existing)
                    updates.append((removed, service, False))
                    status_parts.append(f"Удалено из избранного ({label})")
                elif existing is None:
                    added = {k: v for k, v in track.items() if k != "sources"}
                    if route:
                        added.update(route, service=service)
                        added.pop("origin_service", None)
                        added["spotify_uri"] = f"spotify:track:{tid}" if service == "Spotify" else ""
                    else:
                        added["origin_service"] = track.get("origin_service") or track.get("service")
                        added["service"] = service
                    liked_list.insert(0, added)
                    updates.append((added, service, True))
                    status_parts.append(f"Добавлено в избранное ({label})" if route
                                        else f"Сохранено в Melodia для {label}")

            self._rebuild_like_indexes_locked()

        self._invalidate_tab_cache()
        self._save_cloud_cache()
        for item, service, add in updates:
            self._sync_cloud_like_async(item, service, add)
        return {
            "liked_ym": self._is_catalog_liked(track, "Yandex"),
            "liked_sp": self._is_catalog_liked(track, "Spotify"),
            "message": " | ".join(status_parts) if status_parts else "Статус «Мне нравится» обновлён",
        }

    def _sync_cloud_like_async(self, track: Dict[str, Any], target_service: str, add: bool) -> None:
        route = self._catalog_track_source(track)
        if not route or track.get("service") != target_service:
            return

        def worker():
            try:
                tid = route["track_id"]
                if target_service == "Yandex" and self.ym_client is not None:
                    method = self.ym_client.users_likes_tracks_add if add else self.ym_client.users_likes_tracks_remove
                    method(tid[3:])
                elif target_service == "Spotify" and self.sp_client is not None:
                    method = self.sp_client.current_user_saved_tracks_add if add else self.sp_client.current_user_saved_tracks_delete
                    method([tid])
            except Exception:
                self._add_log(f"[Library] Не удалось синхронизировать избранное {target_service}")

        threading.Thread(target=worker, daemon=True).start()

    def get_dual_playlists(self) -> Dict[str, List[Dict[str, str]]]:
        ym_list = [{"id": p["id"], "title": p["title"], "service": "Yandex"} for p in self.ym_playlists]
        sp_list = [{"id": p["id"], "title": p["title"], "service": "Spotify"} for p in self.sp_playlists]
        return {
            "yandex": ym_list,
            "spotify": sp_list,
        }

    def add_track_to_playlist(self, track: Dict[str, Any], target_service: str, playlist_id: str) -> str:
        with self._lock:
            target_list = self.ym_playlists if target_service == "Yandex" else self.sp_playlists
            for pl in target_list:
                if str(pl.get("id")) == str(playlist_id):
                    tracks = pl.setdefault("tracks", [])
                    tr_copy = dict(track)
                    tr_copy["service"] = target_service
                    tracks.insert(0, tr_copy)
                    playlist_title = pl.get("title")
                    break
            else:
                return "Плейлист не найден"
        self._invalidate_tab_cache()
        self._save_cloud_cache()
        return f"Трек «{track.get('title')}» добавлен в плейлист «{playlist_title}» ({target_service})"

    def create_playlist_and_add(self, track: Dict[str, Any], target_service: str, playlist_title: str) -> str:
        clean_title = playlist_title.strip() or "Новый плейлист"
        new_id = f"{target_service.lower()}_{random.randint(1000, 9999)}"
        icon = "📁" if target_service == "Yandex" else "🎧"
        tr_copy = dict(track)
        tr_copy["service"] = target_service

        with self._lock:
            new_pl = {
                "id": new_id,
                "title": f"{icon} {clean_title}",
                "service": target_service,
                "tracks": [tr_copy],
            }
            if target_service == "Yandex":
                self.ym_playlists.append(new_pl)
            else:
                self.sp_playlists.append(new_pl)
        self._invalidate_tab_cache()
        self._save_cloud_cache()

        def _cloud_create():
            try:
                if target_service == "Yandex" and self.ym_client is not None:
                    self.ym_client.users_playlists_create(clean_title)
                elif target_service == "Spotify" and self.sp_client is not None:
                    uid = self.sp_client.current_user()["id"]
                    self.sp_client.user_playlist_create(uid, clean_title)
            except Exception:
                pass

        threading.Thread(target=_cloud_create, daemon=True).start()
        return f"Создан плейлист «{clean_title}» ({target_service}) и добавлен трек «{track.get('title')}»"

    def smart_shuffle_tracks(self, tracks: List[Dict[str, Any]]) -> List[Dict[str, Any]]:
        if not tracks:
            return []

        buckets: Dict[str, List[Dict[str, Any]]] = {"Yandex": [], "Spotify": [], "Local": []}
        for idx, tr in enumerate(tracks):
            srv = tr.get("service", "Yandex")
            buckets.setdefault(srv, []).append(
                self._decorate_track(tr, allow_cover_download=(idx < 15))
            )

        for srv in buckets:
            random.shuffle(buckets[srv])

        result: List[Dict[str, Any]] = []
        service_order = ["Yandex", "Spotify", "Local"]
        last_artist = None

        total_remaining = sum(len(v) for v in buckets.values())
        step = 0
        while total_remaining > 0:
            srv = service_order[step % len(service_order)]
            step += 1
            bucket = buckets.get(srv, [])
            if not bucket:
                continue

            chosen_idx = 0
            for idx, cand in enumerate(bucket):
                if cand.get("artist", "").lower() != (last_artist or "").lower():
                    chosen_idx = idx
                    break

            chosen = bucket.pop(chosen_idx)
            last_artist = chosen.get("artist", "")
            result.append(chosen)
            total_remaining -= 1

        return result

    def get_service_playlists(self, service: str) -> List[Dict[str, str]]:
        if service == "Yandex":
            playlists = [
                {
                    "id": "liked",
                    "title": "Мне нравится",
                    "count": len(self.ym_liked_tracks),
                    "service": "Yandex",
                }
            ]
            for pl in self.ym_playlists:
                cnt = len(pl.get("tracks", []))
                suffix = f" ({cnt})" if cnt > 0 else ""
                playlists.append({
                    "id": str(pl["id"]),
                    "title": f"{pl['title']}{suffix}",
                    "service": "Yandex",
                })
            return playlists

        if service == "Spotify":
            playlists = [
                {
                    "id": "liked",
                    "title": "Любимые треки",
                    "count": len(self.sp_liked_tracks),
                    "service": "Spotify",
                }
            ]
            for pl in self.sp_playlists:
                if not pl.get("tracks") and str(pl.get("id", "")).startswith("sp_remote_"):
                    continue
                cnt = len(pl.get("tracks", []))
                suffix = f" ({cnt})" if cnt > 0 else ""
                playlists.append({
                    "id": str(pl["id"]),
                    "title": f"{pl['title']}{suffix}",
                    "service": "Spotify",
                })

            return playlists

        if service == "Local":
            playlists = [{"id": "all_local", "title": "💽 Все локальные аудиофайлы", "service": "Local"}]
            for folder in self.local_folders:
                playlists.append({
                    "id": folder,
                    "title": f"📂 {os.path.basename(folder) or folder}",
                    "service": "Local",
                })
            return playlists

        merged = [
            {"id": "merged_all", "title": "🔗 Вся объединённая медиатека", "service": "Merged"},
            {"id": "merged_liked", "title": "❤️+💚 Все «Мне нравится» (YM + SP)", "service": "Merged"},
        ]
        merged.extend(self.get_service_playlists("Yandex")[1:])
        merged.extend(self.get_service_playlists("Spotify")[1:])
        merged.extend(self.get_service_playlists("Local"))
        return merged

    def fetch_yandex_tracks(self, token: str = "", playlist_id: str = "liked") -> List[Dict[str, Any]]:
        if token.strip() and self.ym_client is None and YandexClient is not None:
            self.connect_yandex(token.strip())

        tab_key = f"tab::Yandex::{playlist_id}"
        cached = self._get_cached_tab(tab_key)
        if cached is not None:
            return self._register_active_list_and_warm(cached, warm_count=8)

        if playlist_id == "liked":
            with self._lock:
                raw_list = list(self.ym_liked_tracks)
            tracks = [
                self._decorate_track(t, allow_cover_download=False)
                for t in raw_list
            ]
        else:
            tracks = []
            for pl in self.ym_playlists:
                if str(pl.get("id")) == str(playlist_id):
                    if not pl.get("tracks") and pl.get("kind") and self.ym_client is not None:
                        try:
                            full_pl = self.ym_client.users_playlists(pl["kind"])
                            pl_tracks: List[Dict[str, Any]] = []
                            for item in (full_pl.tracks or [])[:300]:
                                tr = item.track or item
                                artists = (
                                    ", ".join(a.name for a in tr.artists)
                                    if getattr(tr, "artists", None)
                                    else "Яндекс Артист"
                                )
                                cov_url = self._extract_yandex_cover_url(tr)
                                pl_tracks.append({
                                    "track_id": f"ym_{tr.id}",
                                    "artist": artists,
                                    "title": tr.title,
                                    "genre": pl.get("title", "Yandex Playlist"),
                                    "url": f"ym_track://{tr.id}",
                                    "service": "Yandex",
                                    "cover_url": cov_url,
                                    "cover_path": "",
                                })
                            pl["tracks"] = pl_tracks
                            self._save_cloud_cache()
                        except Exception as e:
                            self._add_log(f"[Yandex] Ошибка загрузки плейлиста {playlist_id}: {e}")
                    tracks = [
                        self._decorate_track(t, allow_cover_download=False)
                        for t in pl.get("tracks", [])
                    ]
                    break

        if tracks:
            self._set_cached_tab(tab_key, tracks)
        return self._register_active_list_and_warm(tracks, warm_count=8)

    def fetch_spotify_tracks(self, client_id: str = "", client_secret: str = "", playlist_id: str = "liked") -> List[Dict[str, Any]]:
        tab_key = f"tab::Spotify::{playlist_id}"
        cached = self._get_cached_tab(tab_key)
        if cached is not None:
            return self._register_active_list_and_warm(cached, warm_count=8)

        now = time.time()
        tracks: List[Dict[str, Any]] = []



        # 2. Раздел «Любимые треки» (liked) и сохранённые плейлисты Spotify
        if playlist_id == "liked":
            if self.sp_liked_tracks:
                tracks = [
                    self._decorate_track(t, allow_cover_download=False)
                    for t in self.sp_liked_tracks
                ]
        else:
            # 3. Пользовательские плейлисты Spotify
            for pl in self.sp_playlists:
                if str(pl.get("id")) == str(playlist_id):
                    if not pl.get("tracks") and pl.get("remote_id") and self.sp_client is None:
                        scraped = self._scrape_spotify_embed_playlist(str(pl["remote_id"]))
                        if scraped and scraped.get("tracks"):
                            pl["tracks"] = scraped["tracks"]
                            self._save_cloud_cache()
                    if not pl.get("tracks") and pl.get("remote_id") and self.sp_client is not None:
                        try:
                            remote_id = str(pl["remote_id"])
                            if str(pl["id"]).startswith("sp_album_"):
                                album = self.sp_client.album(remote_id)
                                rows = (album.get("tracks") or {}).get("items") or []
                                pl["tracks"] = [self.spotify_library.web_track_payload(t, album)
                                                for t in rows if t.get("id")]
                            else:
                                pl["tracks"] = self.spotify_library.fetch_all_oauth_playlist_tracks(
                                    self.sp_client, remote_id, pl.get("title", "Spotify"), pl.get("cover_url", ""),
                                )
                            self._save_cloud_cache()
                        except Exception as e:
                            self._add_log(f"[Spotify] Ошибка загрузки плейлиста {playlist_id}: {e}")
                    tracks = [
                        self._decorate_track(t, allow_cover_download=False)
                        for t in pl.get("tracks", [])
                    ]
                    break

        tracks = self._deduplicate_tracks(tracks)
        if tracks:
            self._set_cached_tab(tab_key, tracks)
        return self._register_active_list_and_warm(tracks, warm_count=8)

    def scan_local_directory(self, folder_path: str) -> List[Dict[str, Any]]:
        if folder_path and folder_path not in self.local_folders and os.path.isdir(folder_path):
            self.local_folders.append(folder_path)

        tab_key = f"tab::Local::{folder_path or 'all_local'}"
        cached = self._get_cached_tab(tab_key)
        if cached is not None:
            return self._register_active_list_and_warm(cached, warm_count=0)

        supported_ext = (".mp3", ".flac", ".wav", ".ogg")
        tracks = []

        folders_to_scan = [folder_path] if (folder_path and os.path.isdir(folder_path)) else self.local_folders
        for base_folder in folders_to_scan:
            for root, _, files in os.walk(base_folder):
                for file in files:
                    if file.lower().endswith(supported_ext):
                        full_path = os.path.join(root, file)
                        artist = "Local Audio"
                        title = os.path.splitext(file)[0]

                        if mutagen is not None:
                            try:
                                audio = mutagen.File(full_path, easy=True)
                                if audio:
                                    artist = ", ".join(audio.get("artist", [artist]))
                                    title = ", ".join(audio.get("title", [title]))
                            except Exception:
                                pass

                        tracks.append(
                            self._decorate_track(
                                {
                                    "track_id": f"loc_{hashlib.md5(full_path.encode('utf-8')).hexdigest()[:8]}",
                                    "artist": artist,
                                    "title": title,
                                    "genre": "Local Lossless / Audio",
                                    "url": full_path,
                                    "service": "Local",
                                    "cover_path": "",
                                },
                                allow_cover_download=False,
                            )
                        )
        self._cached_local_tracks = tracks
        if tracks:
            self._set_cached_tab(tab_key, tracks)
        return self._register_active_list_and_warm(tracks, warm_count=0)

    def get_merged_tracks(self, smart_shuffle: bool = False) -> List[Dict[str, Any]]:
        if not smart_shuffle:
            tab_key = "tab::Merged::default"
            cached = self._get_cached_tab(tab_key)
            if cached is not None:
                return self._register_active_list_and_warm(cached, warm_count=8)

        with self._lock:
            ym_snap = list(self.ym_liked_tracks)
            sp_snap = list(self.sp_liked_tracks)
            loc_snap = list(self._cached_local_tracks)

        merged: List[Dict[str, Any]] = []
        for track in ym_snap + sp_snap + loc_snap:
            merged.append(self._decorate_track(track, allow_cover_download=False))
        merged = self._merge_library_recordings(merged)
        if smart_shuffle:
            shuffled = self.smart_shuffle_tracks(merged)
            return self._register_active_list_and_warm(shuffled, warm_count=8)

        self._set_cached_tab("tab::Merged::default", merged)
        return self._register_active_list_and_warm(merged, warm_count=8)

    def reload_plugins(self) -> List[str]:
        return self.plugins.reload_plugins()

    def update_discord_presence(
        self,
        title: str,
        artist: str,
        service: str,
        is_paused: bool = False,
        cover_url: str = "",
    ) -> None:
        self.discord.update_track(title, artist, service, is_paused, cover_url)
        if is_paused:
            self.plugins.dispatch_playback_paused(True)
        else:
            self.plugins.dispatch_track_started({
                "title": title,
                "artist": artist,
                "service": service,
                "cover_url": cover_url,
            })

    def clear_discord_presence(self) -> None:
        self.discord.clear()

    def configure_discord(
        self,
        enabled: bool,
        client_id: str,
        nickname: str = "",
        custom_status: str = "",
        avatar_url: str = "",
    ) -> None:
        self.discord.set_enabled(enabled, client_id, nickname, custom_status, avatar_url)


    # ==================== MELODIA v4.0: ПЛЕЙЛИСТЫ SPOTIFY, OFFLINE ЗАГРУЗКА И GIST SYNC ====================

    @staticmethod
    def _extract_spotify_playlist_id(query_or_url: str) -> str:
        s = (query_or_url or "").strip()
        m = re.search(r"spotify\.com/(?:intl-[a-zA-Z-]+/)?(?:embed/)?playlist/([A-Za-z0-9]+)", s)
        if m:
            return m.group(1)
        m2 = re.search(r"spotify:playlist:([A-Za-z0-9]+)", s)
        return m2.group(1) if m2 else ""

    def _scrape_spotify_embed_playlist(self, playlist_id: str) -> Optional[Dict[str, Any]]:
        url = f"https://open.spotify.com/embed/playlist/{playlist_id}"
        headers = {
            "User-Agent": (
                "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/126.0.0.0 Safari/537.36"
            ),
            "Accept-Language": "ru-RU,ru;q=0.9,en-US;q=0.8",
        }
        try:
            resp = _SHARED_HTTP_SESSION.get(url, headers=headers, timeout=(4.0, 4.0))
            if resp.status_code != 200:
                self._add_log(f"[SpotifyEmbed] HTTP {resp.status_code} для playlist/{playlist_id}")
                return None

            html_txt = resp.text
            entity: Dict[str, Any] = {}

            m_next = re.search(r'<script id="__NEXT_DATA__"[^>]*>(.*?)</script>', html_txt, re.S)
            if m_next:
                try:
                    nd = json.loads(m_next.group(1))
                    entity = (
                        nd.get("props", {}).get("pageProps", {}).get("state", {}).get("data", {}).get("entity", {})
                    )
                except Exception:
                    entity = {}

            if not entity:
                m_init = re.search(r'<script id="initial-state"[^>]*>(.*?)</script>', html_txt, re.S)
                if m_init:
                    try:
                        decoded = base64.b64decode(m_init.group(1).strip()).decode("utf-8", errors="ignore")
                        st_obj = json.loads(decoded)
                        entity = st_obj.get("data", {}).get("entity", {}) or st_obj.get("entity", {})
                    except Exception:
                        entity = {}

            if not entity:
                m_ent = re.search(r"Spotify\.Entity\s*=\s*(\{.*?\});", html_txt, re.S)
                if m_ent:
                    try:
                        entity = json.loads(m_ent.group(1))
                    except Exception:
                        entity = {}

            if not entity:
                self._add_log(f"[SpotifyEmbed] Не найден JSON entity в embed/playlist/{playlist_id}")
                return None

            pl_title = str(entity.get("name") or entity.get("title") or f"Spotify Playlist {playlist_id[:6]}").strip()
            subtitle = str(entity.get("subtitle") or (entity.get("owner") or {}).get("display_name") or "Spotify User").strip()
            sources = (entity.get("coverArt") or {}).get("sources") or entity.get("images") or []
            cov_url = str(sources[0].get("url", "")) if sources else ""
            cov_local = self._download_cover_cached(cov_url, "sp") if cov_url else ""

            tracks: List[Dict[str, Any]] = []
            raw_list = entity.get("trackList") or []
            if raw_list:
                for idx, item in enumerate(raw_list):
                    t_title = re.sub(r"\s+", " ", str(item.get("title") or "").replace("\xa0", " ")).strip()
                    t_artist = re.sub(r"\s+", " ", str(item.get("subtitle") or "Spotify Artist").replace("\xa0", " ")).strip()
                    if not t_title:
                        continue
                    t_uri = str(item.get("uri") or "")
                    t_id = t_uri.split(":")[-1] if ":" in t_uri else f"{playlist_id}_{idx}"
                    tracks.append(self._decorate_track({
                        "track_id": f"sp_{t_id}",
                        "artist": t_artist,
                        "title": t_title,
                        "genre": pl_title,
                        "url": f"spotify_direct://{t_artist} - {t_title}",
                        "service": "Spotify",
                        "cover_url": cov_url,
                        "cover_path": cov_local,
                        "duration_ms": int(item.get("duration") or 0),
                    }, allow_cover_download=False))
            else:
                items = (entity.get("tracks") or {}).get("items") or []
                for idx, it in enumerate(items):
                    tr = it.get("track") or it
                    if not isinstance(tr, dict):
                        continue
                    t_title = str(tr.get("name") or "").strip()
                    artists = ", ".join(a.get("name", "") for a in (tr.get("artists") or []) if a.get("name")).strip() or "Spotify Artist"
                    if not t_title:
                        continue
                    t_cov = self._extract_spotify_cover_url(tr) or cov_url
                    tracks.append(self._decorate_track({
                        "track_id": f"sp_{tr.get('id', f'{playlist_id}_{idx}')}",
                        "artist": artists,
                        "title": t_title,
                        "genre": pl_title,
                        "url": f"spotify_direct://{artists} - {t_title}",
                        "service": "Spotify",
                        "cover_url": t_cov,
                        "cover_path": cov_local,
                        "duration_ms": int(tr.get("duration_ms") or 0),
                    }, allow_cover_download=False))

            self._add_log(f"[SpotifyEmbed] Плейлист «{pl_title}» успешно загружен ({len(tracks)} треков)")
            return {
                "id": f"sp_custom_{playlist_id}",
                "remote_id": playlist_id,
                "title": pl_title,
                "author": subtitle,
                "track_count": len(tracks),
                "cover_url": cov_url,
                "cover_path": cov_local,
                "service": "Spotify",
                "tracks": tracks,
            }
        except Exception as e:
            self._add_log(f"[SpotifyEmbed] Ошибка разбора playlist/{playlist_id}: {str(e)[:120]}")
            return None

    def search_spotify_playlists(self, query_or_url: str) -> List[Dict[str, Any]]:
        q = (query_or_url or "").strip()
        if not q:
            return self.get_all_library_playlists()
        pid = self._extract_spotify_playlist_id(q)
        if pid:
            scraped = self.spotify_library.import_public_playlist_by_link(pid) or self._scrape_spotify_embed_playlist(pid)
            if scraped and scraped.get("tracks"):
                self.save_custom_spotify_playlist(scraped)
                return [scraped]
            return []
        aid = self.spotify_library.extract_spotify_id(q, "album")
        if aid:
            alb = self.spotify_library.import_public_album_by_link(aid)
            if alb and alb.get("tracks"):
                self.save_custom_spotify_playlist(alb)
                return [alb]
            return []

        results: List[Dict[str, Any]] = []
        if self.sp_client is not None:
            try:
                res = self.sp_client.search(q=q, type="playlist", limit=10)
                for item in (res.get("playlists") or {}).get("items") or []:
                    if not isinstance(item, dict):
                        continue
                    sp_id = str(item.get("id") or "").strip()
                    p_title = str(item.get("name") or "Playlist").strip()
                    if not sp_id or sp_id in self.spotify_library.unavailable_playlists:
                        continue
                    if item.get("items") is None and item.get("tracks") is None:
                        continue
                    owner = str((item.get("owner") or {}).get("display_name") or "Spotify")
                    nb_tracks = int((item.get("tracks") or {}).get("total") or 0)
                    imgs = item.get("images") or []
                    cov_url = str(imgs[0].get("url", "")) if imgs and isinstance(imgs[0], dict) else ""
                    results.append({
                        "id": f"sp_remote_{sp_id}",
                        "remote_id": sp_id,
                        "title": p_title,
                        "author": owner,
                        "track_count": nb_tracks,
                        "cover_url": cov_url,
                        "cover_path": "",
                        "service": "Spotify",
                    })
            except Exception as e:
                self._add_log(f"[SpotifyAPI] Ошибка поиска плейлистов: {e}")

        q_low = q.lower()
        for pl in self.get_all_library_playlists():
            if q_low in str(pl.get("title") or "").lower() or q_low in str(pl.get("author") or "").lower():
                if not any(r.get("id") == pl.get("id") for r in results):
                    results.append(pl)
        return results

    def open_custom_playlist_tracks(self, playlist_meta: Dict[str, Any]) -> List[Dict[str, Any]]:
        pid = str(playlist_meta.get("id", ""))
        remote_id = str(playlist_meta.get("remote_id", ""))
        srv = str(playlist_meta.get("service", "Spotify"))
        if srv == "Yandex":
            return self.fetch_yandex_tracks("", pid)
        if srv == "Local":
            return self.scan_local_directory("" if pid == "all_local" else pid)
        for pl in self.sp_playlists:
            if str(pl.get("id")) == pid and pl.get("tracks"):
                return [self._decorate_track(t, allow_cover_download=False) for t in pl["tracks"]]
        if remote_id and remote_id not in self.spotify_library.unavailable_playlists:
            if self.sp_client is not None:
                try:
                    oauth_tracks = self.spotify_library.fetch_all_oauth_playlist_tracks(
                        self.sp_client,
                        remote_id,
                        str(playlist_meta.get("title") or "Spotify Playlist"),
                        str(playlist_meta.get("cover_url") or ""),
                    )
                    if oauth_tracks:
                        return [self._decorate_track(t, allow_cover_download=False) for t in oauth_tracks]
                except Exception:
                    return []
            scraped = self.spotify_library.import_public_playlist_by_link(remote_id) or self._scrape_spotify_embed_playlist(remote_id)
            if scraped:
                return scraped.get("tracks", [])
        return self.fetch_spotify_tracks(playlist_id=pid)

    def save_custom_spotify_playlist(self, playlist_meta: Dict[str, Any]) -> str:
        pid = str(playlist_meta.get("id", f"sp_custom_{random.randint(1000, 9999)}"))
        title = str(playlist_meta.get("title", "Spotify Playlist")).strip()
        with self._lock:
            if any(str(p.get("id")) == pid for p in self.sp_playlists):
                return f"Плейлист «{title}» сохранён"
            self.sp_playlists.insert(0, {
                "id": pid,
                "remote_id": str(playlist_meta.get("remote_id", "")),
                "title": f"🟢 {title}",
                "author": str(playlist_meta.get("author", "Spotify")),
                "cover_url": str(playlist_meta.get("cover_url", "")),
                "cover_path": str(playlist_meta.get("cover_path", "")),
                "service": "Spotify",
                "tracks": list(playlist_meta.get("tracks", [])),
            })
        self._save_cloud_cache()
        return f"Плейлист «{title}» сохранён"

    def get_all_library_playlists(self) -> List[Dict[str, Any]]:
        out: List[Dict[str, Any]] = [{
            "id": "liked",
            "title": "Мне нравится (Яндекс Музыка)",
            "author": "Яндекс Музыка",
            "track_count": len(self.ym_liked_tracks),
            "cover_url": "",
            "cover_path": "",
            "service": "Yandex",
        }]
        for pl in self.ym_playlists:
            out.append({
                "id": str(pl.get("id", "")),
                "title": str(pl.get("title", "")).replace("🟡 ", ""),
                "author": "Яндекс Музыка",
                "track_count": len(pl.get("tracks", [])),
                "cover_url": "",
                "cover_path": "",
                "service": "Yandex",
            })
        for pl in self.sp_playlists:
            if not pl.get("tracks") and str(pl.get("id", "")).startswith("sp_remote_"):
                continue
            out.append({
                "id": str(pl.get("id", "")),
                "remote_id": str(pl.get("remote_id", "")),
                "title": str(pl.get("title", "")).replace("🟢 ", ""),
                "author": str(pl.get("author", "Spotify")),
                "track_count": len(pl.get("tracks", [])),
                "cover_url": str(pl.get("cover_url", "")),
                "cover_path": str(pl.get("cover_path", "")),
                "service": "Spotify",
            })

        out.append({
            "id": "all_local",
            "title": "Все локальные аудиофайлы",
            "author": "Локальный диск",
            "track_count": len(self._cached_local_tracks),
            "cover_url": "",
            "cover_path": "",
            "service": "Local",
        })
        return out

    def add_track_to_local_playlist(self, track: Dict[str, Any], playlist_title: str = "Локальный избранный") -> str:
        clean_title = playlist_title.strip() or "Локальный плейлист"
        pl_id = f"local_pl_{hashlib.md5(clean_title.lower().encode('utf-8')).hexdigest()[:8]}"
        with self._lock:
            target = next((p for p in self.ym_playlists if p.get("id") == pl_id), None)
            if target is None:
                target = {"id": pl_id, "title": f"💾 {clean_title}", "service": "Yandex", "tracks": []}
                self.ym_playlists.append(target)
            target.setdefault("tracks", []).insert(0, dict(track))
        self._invalidate_tab_cache()
        self._save_cloud_cache()
        return f"Трек «{track.get('title')}» добавлен в локальный плейлист «{clean_title}»"

    def add_playlist_tracks_to_service(self, tracks: List[Dict[str, Any]], target_service: str, playlist_title: str) -> str:
        if not tracks:
            return "Список треков пуст"
        clean_title = playlist_title.strip() or "Плейлист"
        if target_service == "Local":
            for tr in reversed(tracks):
                self.add_track_to_local_playlist(tr, clean_title)
            return f"Сохранено {len(tracks)} треков в локальный плейлист «{clean_title}»"
        msg = self.create_playlist_and_add(tracks[0], target_service, clean_title)
        with self._lock:
            target_list = self.ym_playlists if target_service == "Yandex" else self.sp_playlists
            if target_list:
                for tr in tracks[1:]:
                    c = dict(tr, service=target_service)
                    target_list[-1].setdefault("tracks", []).append(c)
        self._save_cloud_cache()
        return f"{msg} (всего: {len(tracks)})"

    @staticmethod
    def _sanitize_filename(name: str) -> str:
        return re.sub(r'[\\/*?:"<>|]', "_", name or "track").strip()[:120] or "track"

    def download_track_to_disk(self, track: Dict[str, Any], output_dir: str = "") -> Dict[str, Any]:
        target_dir = output_dir.strip() or os.path.join(os.path.expanduser("~"), "Downloads", "Melodia_Music")
        os.makedirs(target_dir, exist_ok=True)
        artist = str(track.get("artist", "Unknown Artist")).strip()
        title = str(track.get("title", "Unknown")).strip()
        safe_name = self._sanitize_filename(f"{artist} - {title}") + ".mp3"
        dest_path = os.path.join(target_dir, safe_name)

        if os.path.exists(dest_path) and os.path.getsize(dest_path) > 4096:
            self.scan_local_directory(target_dir)
            return {"ok": True, "path": dest_path, "message": f"Уже скачано: {safe_name}"}

        raw_url = str(track.get("url", "")).strip()
        if not raw_url:
            tid = str(track.get("track_id", ""))
            raw_url = f"ym_track://{tid.replace('ym_', '')}" if tid.startswith("ym_") else f"spotify_direct://{artist} - {title}"

        upstream_url = self._resolve_upstream_raw(raw_url)
        if not upstream_url:
            return {"ok": False, "message": f"Не удалось получить поток: {artist} - {title}"}

        try:
            resp = _SHARED_HTTP_SESSION.get(upstream_url, headers=LocalStreamProxy.build_upstream_headers(upstream_url), stream=True, timeout=(6.0, 30.0))
            if resp.status_code not in (200, 206):
                resp.close()
                return {"ok": False, "message": f"Ошибка HTTP {resp.status_code}"}
            tmp_path = dest_path + ".part"
            with open(tmp_path, "wb") as f:
                for chunk in resp.iter_content(chunk_size=32768):
                    if chunk:
                        f.write(chunk)
            resp.close()
            os.replace(tmp_path, dest_path)
            if mutagen is not None:
                try:
                    from mutagen.id3 import ID3, TIT2, TPE1, TALB, APIC, ID3NoHeaderError
                    try:
                        tags = ID3(dest_path)
                    except ID3NoHeaderError:
                        tags = ID3()
                    tags.add(TIT2(encoding=3, text=title))
                    tags.add(TPE1(encoding=3, text=artist))
                    tags.add(TALB(encoding=3, text=str(track.get("genre", "Melodia Offline"))))
                    cov_p = str(track.get("cover_path", ""))
                    if (not cov_p or not os.path.exists(cov_p)) and track.get("cover_url"):
                        cov_p = self._download_cover_cached(str(track["cover_url"]), "id3")
                    if cov_p and os.path.exists(cov_p):
                        with open(cov_p, "rb") as imf:
                            tags.add(APIC(encoding=3, mime="image/jpeg", type=3, desc="Cover", data=imf.read()))
                    tags.save(dest_path, v2_version=3)
                except Exception:
                    pass
            self._invalidate_tab_cache("tab::Local")
            self.scan_local_directory(target_dir)
            return {"ok": True, "path": dest_path, "message": f"Скачано: {safe_name}"}
        except Exception as e:
            return {"ok": False, "message": f"Ошибка скачивания: {e}"}

    def download_playlist_to_disk(self, tracks: List[Dict[str, Any]], playlist_title: str = "", output_dir: str = "") -> Dict[str, Any]:
        base_dir = output_dir.strip() or os.path.join(os.path.expanduser("~"), "Downloads", "Melodia_Music")
        if playlist_title.strip():
            base_dir = os.path.join(base_dir, self._sanitize_filename(playlist_title))
        os.makedirs(base_dir, exist_ok=True)
        ok_cnt = 0
        for tr in tracks:
            if self.download_track_to_disk(tr, base_dir).get("ok"):
                ok_cnt += 1
        self._invalidate_tab_cache("tab::Local")
        self.scan_local_directory(base_dir)
        return {"ok": ok_cnt > 0, "message": f"Скачано треков: {ok_cnt} из {len(tracks)} в {base_dir}"}

    def set_plugin_enabled(self, plugin_name: str, enabled: bool) -> List[str]:
        return self.plugins.set_plugin_enabled(plugin_name, enabled)

    def set_disabled_plugins(self, disabled_list: List[str]) -> List[str]:
        return self.plugins.set_disabled_plugins(disabled_list)

    def sync_profile_to_gist(self, github_token: str, gist_id: str, settings_payload: Dict[str, Any]) -> Dict[str, Any]:
        history_lines: List[str] = []
        if os.path.exists("config/listening_history.log"):
            try:
                with open("config/listening_history.log", "r", encoding="utf-8") as hf:
                    history_lines = [l.strip() for l in hf.read().splitlines() if l.strip()][-200:]
            except Exception:
                pass
        with self._lock:
            payload = {
                "settings": settings_payload,
                "ym_playlists": list(self.ym_playlists),
                "sp_playlists": list(self.sp_playlists),
                "ym_liked_tracks": list(self.ym_liked_tracks),
                "sp_liked_tracks": list(self.sp_liked_tracks),
                "listening_history": history_lines,
            }
        return GitHubGistSync.upload_profile(github_token, gist_id, payload)

    def restore_profile_from_gist(self, github_token: str, gist_id: str) -> Dict[str, Any]:
        res = GitHubGistSync.download_profile(github_token, gist_id)
        if not res.get("ok"):
            return res
        doc = res.get("data") or {}
        library_fields = ("ym_playlists", "sp_playlists", "ym_liked_tracks", "sp_liked_tracks")
        incoming = {field: doc[field] for field in library_fields if field in doc}
        if any(not isinstance(items, list) or not all(isinstance(item, dict) for item in items)
               for items in incoming.values()):
            return {"ok": False, "message": "Некорректный формат медиатеки GitHub Gist"}

        with self._lock:
            snapshot = {field: list(getattr(self, field)) for field in library_fields}
            if any(items != snapshot[field] for field, items in incoming.items()) and any(snapshot.values()):
                try:
                    cache_dir = os.path.dirname(self.CLOUD_CACHE_PATH)
                    os.makedirs(cache_dir, exist_ok=True)
                    with tempfile.NamedTemporaryFile(
                        mode="w", encoding="utf-8", dir=cache_dir,
                        prefix="cloud_sync_cache.before_gist.", suffix=".json", delete=False,
                    ) as backup:
                        json.dump(snapshot, backup, ensure_ascii=False, indent=2)
                except OSError:
                    return {"ok": False, "message": "Не удалось создать локальную копию медиатеки перед восстановлением"}
            for field, items in incoming.items():
                # В старом формате пустой список Spotify мог быть следствием неполной синхронизации.
                if field == "sp_liked_tracks" and not items and "ym_liked_tracks" not in doc:
                    continue
                setattr(self, field, items)
            self._rebuild_like_indexes_locked()
        self._invalidate_tab_cache()
        self._save_cloud_cache()
        return {"ok": True, "gist_id": res.get("gist_id", gist_id), "settings": doc.get("settings") or {}, "message": res.get("message", "OK")}


    # ==================== СИНХРОНИЗАЦИЯ ЛИЧНОГО АККАУНТА SPOTIFY (WEB ENGINE) ====================

    def import_spotify_web_session_library(self, playlists_json: str, liked_tracks_json: str) -> Dict[str, Any]:
        imported_pls = 0
        imported_liked = 0
        try:
            raw_pls = json.loads(playlists_json) if playlists_json else []
            raw_liked = json.loads(liked_tracks_json) if liked_tracks_json else []
        except Exception as e:
            self._add_log(f"[SpotifyWebSync] Ошибка парсинга JSON сессии: {e}")
            return {
                "ok": False,
                "playlists_count": 0,
                "liked_count": 0,
                "message": "Не удалось получить библиотеку: ошибка разбора ответа Spotify",
            }

        new_sp_playlists: List[Dict[str, Any]] = []
        if isinstance(raw_pls, list):
            for p in raw_pls:
                if not isinstance(p, dict):
                    continue
                pid = str(p.get("id", "")).strip()
                title = str(p.get("title", "")).strip()
                if not pid or not title:
                    continue
                author = str(p.get("author", "Spotify User")).strip()
                cov_url = str(p.get("cover_url", "")).strip()
                cov_local = self._download_cover_cached(cov_url, "sp") if cov_url else ""
                tracks_in = p.get("tracks") or []
                parsed_tracks: List[Dict[str, Any]] = []
                for idx, t in enumerate(tracks_in):
                    if not isinstance(t, dict):
                        continue
                    t_title = str(t.get("title", "")).strip()
                    t_artist = str(t.get("artist", "Spotify Artist")).strip()
                    if not t_title:
                        continue
                    tid = str(t.get("track_id", f"{pid}_{idx}")).strip()
                    if not tid.startswith("sp_"):
                        tid = f"sp_{tid}"
                    parsed_tracks.append(self._decorate_track({
                        "track_id": tid,
                        "artist": t_artist,
                        "title": t_title,
                        "genre": title,
                        "url": f"spotify_direct://{t_artist} - {t_title}",
                        "service": "Spotify",
                        "cover_url": str(t.get("cover_url") or cov_url),
                        "cover_path": cov_local,
                        "duration_ms": int(t.get("duration_ms") or 0),
                    }, allow_cover_download=False))
                new_sp_playlists.append({
                    "id": f"sp_custom_{pid}",
                    "remote_id": pid,
                    "title": f"🟢 {title}",
                    "author": author,
                    "cover_url": cov_url,
                    "cover_path": cov_local,
                    "service": "Spotify",
                    "tracks": parsed_tracks,
                })
                imported_pls += 1

        new_sp_liked: List[Dict[str, Any]] = []
        if isinstance(raw_liked, list):
            for idx, t in enumerate(raw_liked):
                if not isinstance(t, dict):
                    continue
                t_title = str(t.get("title", "")).strip()
                t_artist = str(t.get("artist", "Spotify Artist")).strip()
                if not t_title:
                    continue
                tid = str(t.get("track_id", f"liked_{idx}")).strip()
                if not tid.startswith("sp_"):
                    tid = f"sp_{tid}"
                new_sp_liked.append(self._decorate_track({
                    "track_id": tid,
                    "artist": t_artist,
                    "title": t_title,
                    "genre": "Spotify Liked",
                    "url": f"spotify_direct://{t_artist} - {t_title}",
                    "service": "Spotify",
                    "cover_url": str(t.get("cover_url", "")),
                    "cover_path": "",
                    "duration_ms": int(t.get("duration_ms") or 0),
                    "liked_sp": True,
                }, allow_cover_download=(idx < 25)))
                imported_liked += 1

        with self._lock:
            if new_sp_liked:
                self.sp_liked_tracks = self._deduplicate_tracks(new_sp_liked)
            if new_sp_playlists:
                existing_ids = {str(x.get("id")) for x in new_sp_playlists}
                kept_old = [x for x in self.sp_playlists if str(x.get("id")) not in existing_ids]
                self.sp_playlists = new_sp_playlists + kept_old
            self._rebuild_like_indexes_locked()

        if imported_liked == 0 and imported_pls == 0:
            msg = "Синхронизация завершена: библиотека аккаунта Spotify пуста (0 плейлистов, 0 любимых треков)"
            self._add_log(f"[SpotifyWebSync] {msg}")
            return {
                "ok": True,
                "playlists_count": 0,
                "liked_count": 0,
                "message": msg,
            }

        self._invalidate_tab_cache("tab::Spotify")
        self._invalidate_tab_cache("tab::Merged")
        self._save_cloud_cache()
        msg = f"Синхронизация завершена: {imported_liked} любимых треков, {imported_pls} плейлистов"
        self._add_log(f"[SpotifyWebSync] {msg}")
        return {
            "ok": True,
            "playlists_count": imported_pls,
            "liked_count": imported_liked,
            "message": msg,
        }

    def clear_spotify_web_session_library(self) -> None:
        with self._lock:
            self.sp_liked_tracks = []
            self.sp_playlists = []
            self._rebuild_like_indexes_locked()
        self._invalidate_tab_cache("tab::Spotify")
        self._invalidate_tab_cache("tab::Merged")
        self._save_cloud_cache()
        self._add_log("[SpotifyWebSync] Сессия и локальный кэш Spotify очищены")


    def import_spotify_url(self, url_or_uri: str) -> Dict[str, Any]:
        s = (url_or_uri or "").strip()
        if not s:
            return {"ok": False, "message": "Укажите ссылку или Spotify URI"}

        pl_data = self.spotify_library.import_public_playlist_by_link(s)
        if pl_data and pl_data.get("tracks"):
            decorated_tracks = [self._decorate_track(t, allow_cover_download=(i < 15)) for i, t in enumerate(pl_data["tracks"])]
            pl_data["tracks"] = decorated_tracks
            self.save_custom_spotify_playlist(pl_data)
            partial_note = " (частичный срез публичного плейлиста)" if pl_data.get("is_partial") else ""
            return {
                "ok": True,
                "message": f"Импортирован плейлист «{pl_data['title']}» ({len(decorated_tracks)} треков){partial_note}",
            }

        tr_data = self.spotify_library.import_public_track_by_link(s)
        if tr_data:
            dec = self._decorate_track(tr_data, allow_cover_download=True)
            with self._lock:
                self.sp_liked_tracks.insert(0, dec)
                self.sp_liked_tracks = self._deduplicate_tracks(self.sp_liked_tracks)
                self._rebuild_like_indexes_locked()
            self._invalidate_tab_cache("tab::Spotify")
            self._save_cloud_cache()
            return {
                "ok": True,
                "message": f"Импортирован трек «{dec['artist']} — {dec['title']}» ({dec['spotify_uri']})",
            }

        return {
            "ok": False,
            "message": "Не удалось импортировать ссылку Spotify (проверьте корректность URI/ссылки и публичный доступ)",
        }


    # ==================== МГНОВЕННОЕ ПЕРЕКЛЮЧЕНИЕ ИСТОЧНИКА И МАССОВЫЙ ПЕРЕНОС ====================

    def resolve_track_for_service(self, track: Dict[str, Any], target_service: str) -> Dict[str, Any]:
        target_srv = "Yandex" if target_service == "Yandex" else "Spotify"
        artist = str(track.get("artist") or "").strip()
        title = str(track.get("title") or "").strip()

        if target_srv == "Yandex":
            raw_u = str(track.get("url") or "")
            if raw_u.startswith("ym_track://") or raw_u.startswith("http://127.0.0.1:"):
                resolved_u = self.resolve_direct_stream(raw_u)
                if resolved_u:
                    out = dict(track, service="Yandex", url=resolved_u)
                    return {"ok": True, "track": out, "message": f"Переключено на Яндекс Музыку: {artist} — {title}"}

            found_ym = self.library_transfer._find_best_match_in_yandex(track, relaxed=False)
            if not found_ym:
                found_ym = self.library_transfer._find_best_match_in_yandex(track, relaxed=True)
            if found_ym:
                # Сохраняем исходный spotify_uri на случай обратного переключения на Spotify
                if track.get("spotify_uri"):
                    found_ym["spotify_uri"] = track["spotify_uri"]
                return {
                    "ok": True,
                    "track": found_ym,
                    "message": f"Яндекс Музыка: {found_ym['artist']} — {found_ym['title']}",
                }
            return {
                "ok": False,
                "track": dict(track),
                "message": f"Композиция «{artist} — {title}» не найдена в Яндекс Музыке",
            }

        # target_srv == "Spotify"
        found_sp = self.library_transfer._find_best_match_in_spotify(track, relaxed=False)
        if not found_sp:
            found_sp = self.library_transfer._find_best_match_in_spotify(track, relaxed=True)
        if found_sp and found_sp.get("spotify_uri"):
            return {
                "ok": True,
                "track": found_sp,
                "message": f"Spotify Desktop: {found_sp['artist']} — {found_sp['title']} ({found_sp['spotify_uri']})",
            }
        return {
            "ok": False,
            "track": dict(track),
            "message": f"Композиция «{artist} — {title}» не найдена в Open Spotify (нет Spotify URI)",
        }

    def transfer_preview(self, source_mode: str, target_service: str, extra_input: str = "") -> Dict[str, Any]:
        src_tracks = self.library_transfer.collect_source_tracks(source_mode, extra_input)
        if not src_tracks:
            return {
                "ok": False,
                "total": 0,
                "matched_count": 0,
                "already_exists_count": 0,
                "unmatched_count": 0,
                "matched": [],
                "unmatched": [],
                "message": "В выбранном источнике не найдено композиций для переноса",
            }
        res = self.library_transfer.match_tracks(src_tracks, target_service, relaxed=False)
        res["message"] = (
            f"Найдено: {res['matched_count']} из {res['total']} "
            f"(уже в медиатеке: {res['already_exists_count']}, не совпало: {res['unmatched_count']})"
        )
        return res

    def transfer_retry_unmatched(self, unmatched_json: str, target_service: str) -> Dict[str, Any]:
        try:
            items = json.loads(unmatched_json) if unmatched_json else []
        except Exception:
            items = []
        if not items:
            return {"ok": False, "matched": [], "unmatched": [], "message": "Список несовпавших треков пуст"}
        res = self.library_transfer.match_tracks(items, target_service, relaxed=True)
        res["message"] = f"Повторный поиск: найдено {res['matched_count']}, осталось несовпавших: {res['unmatched_count']}"
        return res

    def transfer_execute(self, target_service: str, matched_tracks_json: str, playlist_name: str = "") -> Dict[str, Any]:
        try:
            items = json.loads(matched_tracks_json) if matched_tracks_json else []
        except Exception:
            items = []
        return self.library_transfer.execute_batch_transfer(target_service, items, playlist_name)


    def check_github_connection(self, github_token: str = "") -> Dict[str, Any]:
        return GitHubGistSync.check_connection(github_token)
