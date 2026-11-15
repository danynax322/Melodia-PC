import os
import re
import time
import json
import random
import hashlib
import threading
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler
from concurrent.futures import ThreadPoolExecutor, as_completed
from typing import List, Dict, Any, Optional, Tuple

import requests
from discord_rpc import DiscordRPCManager
from auth_helper import OAuthHelper
from plugin_manager import PluginManager

try:
    from yandex_music import Client as YandexClient
except ImportError:
    YandexClient = None

try:
    import spotipy
    from spotipy.oauth2 import SpotifyOAuth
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
                range_headers = dict(base_headers)
                range_headers["Range"] = f"bytes={head_size}-"
                resp = requests.get(
                    upstream_url,
                    headers=range_headers,
                    stream=True,
                    allow_redirects=True,
                    timeout=(5.0, 25.0),
                )
                if resp.status_code in (200, 206):
                    self.send_response(200)
                    self.send_header("Content-Type", ctype)
                    if total_len is not None and total_len > head_size:
                        self.send_header("Content-Length", str(total_len))
                    self.send_header("Connection", "close")
                    self.end_headers()

                    # Мгновенно отдаем первые 512 КБ из RAM
                    self.wfile.write(head_data)
                    self.wfile.flush()

                    chunks: List[bytes] = [head_data]
                    total_bytes = head_size
                    max_cache_bytes = 25 * 1024 * 1024
                    skip_remaining = head_size if resp.status_code == 200 else 0

                    for chunk in resp.iter_content(chunk_size=32768):
                        if not chunk:
                            continue
                        if skip_remaining > 0:
                            if len(chunk) <= skip_remaining:
                                skip_remaining -= len(chunk)
                                continue
                            chunk = chunk[skip_remaining:]
                            skip_remaining = 0

                        self.wfile.write(chunk)
                        self.wfile.flush()
                        if total_bytes < max_cache_bytes:
                            chunks.append(chunk)
                        total_bytes += len(chunk)

                    resp.close()
                    if 1024 < total_bytes <= max_cache_bytes:
                        proxy.put_cached_bytes(sid, b"".join(chunks), ctype)
                    proxy.log(
                        f"[StreamProxy] Head-512KB + stream OK sid={sid} ({total_bytes} bytes, {ctype})"
                    )
                    return
                resp.close()
            except Exception as e:
                proxy.log(f"[StreamProxy] Range-продолжение sid={sid} сбой ({e}), полный запрос...")

        # 3. Прямая потоковая передача с нуля
        try:
            resp = requests.get(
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
        except Exception as e:
            proxy.log(f"[StreamProxy] Обрыв потока sid={sid}: {e}")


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
            resp = requests.get(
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
        self._ym_auth_lock = threading.Lock()
        self._sync_in_progress = False

        # Кэш прямых upstream-ссылок (TTL 20 минут) и локальных proxy-ссылок
        self._upstream_url_cache: Dict[str, Tuple[str, float]] = {}
        self._stream_cache: Dict[str, Tuple[str, float]] = {}
        self._fallback_preview_map: Dict[str, str] = {}

        # Кэш вкладок и публичных подборок (TTL 10 минут)
        self._tab_cache: Dict[str, Tuple[List[Dict[str, Any]], float]] = {}
        self._public_sp_cache: Dict[str, Tuple[List[Dict[str, Any]], float]] = {}

        # Отслеживание активной очереди воспроизведения и бесконечной «Моей волны»
        self._active_track_list: List[Dict[str, Any]] = []
        self._wave_queue: List[Dict[str, Any]] = []
        self._wave_prefetched_batch: List[Dict[str, Any]] = []
        self._wave_source_filter: str = "All"
        self._wave_last_rotor_id: str = ""
        self._wave_topup_in_progress: bool = False

        self.ym_liked_ids: set = set()
        self.sp_liked_ids: set = set()
        self.ym_liked_sigs: set = set()
        self.sp_liked_sigs: set = set()
        self.ym_liked_tracks: List[Dict[str, str]] = []
        self.sp_liked_tracks: List[Dict[str, str]] = []
        self.ym_playlists: List[Dict[str, Any]] = []
        self.sp_playlists: List[Dict[str, Any]] = []
        self._cached_local_tracks: List[Dict[str, str]] = []
        self._wave_cursor = 0

        self.plugins = PluginManager(self._add_log, plugins_dir="plugins")
        self.proxy = LocalStreamProxy(self._add_log)
        self.proxy.set_lazy_resolver(self._resolve_upstream_raw)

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
        self.ym_liked_ids = {str(t.get("track_id", "")) for t in self.ym_liked_tracks if t.get("track_id")}
        self.sp_liked_ids = {str(t.get("track_id", "")) for t in self.sp_liked_tracks if t.get("track_id")}
        self.ym_liked_sigs = {
            f"{str(t.get('artist', '')).lower()}::{str(t.get('title', '')).lower()}"
            for t in self.ym_liked_tracks
        }
        self.sp_liked_sigs = {
            f"{str(t.get('artist', '')).lower()}::{str(t.get('title', '')).lower()}"
            for t in self.sp_liked_tracks
        }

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
            ym_ids = self.ym_liked_ids
            sp_ids = self.sp_liked_ids
            ym_sigs = self.ym_liked_sigs
            sp_sigs = self.sp_liked_sigs

        out: List[Dict[str, Any]] = []
        for tr in items:
            t_copy = dict(tr)
            tid = t_copy.get("track_id", "")
            sig = f"{t_copy.get('artist', '').lower()}::{t_copy.get('title', '').lower()}"
            t_copy["liked_ym"] = (tid in ym_ids) or (sig in ym_sigs)
            t_copy["liked_sp"] = (tid in sp_ids) or (sig in sp_sigs)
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
        seen_keys = set()
        seen_ids = set()
        unique_list: List[Dict[str, Any]] = []

        for tr in tracks:
            tid = str(tr.get("track_id", "")).strip()
            artist = str(tr.get("artist", "")).strip()
            title = str(tr.get("title", "")).strip()
            norm_key = self._normalize_track_key(artist, title)

            if not title or norm_key in seen_keys:
                continue
            if tid and tid in seen_ids:
                continue

            seen_keys.add(norm_key)
            if tid:
                seen_ids.add(tid)
            unique_list.append(tr)

        return unique_list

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
                with open(self.CLOUD_CACHE_PATH, "r", encoding="utf-8") as f:
                    data = json.load(f)
                self.ym_liked_tracks = [
                    t for t in data.get("ym_liked_tracks", []) if not self._is_legacy_demo_track(t)
                ]
                self.sp_liked_tracks = [
                    t for t in data.get("sp_liked_tracks", []) if not self._is_legacy_demo_track(t)
                ]

                for pl in data.get("ym_playlists", []):
                    pl_tracks = [t for t in pl.get("tracks", []) if not self._is_legacy_demo_track(t)]
                    if pl.get("id") not in ("ym_pl_synth", "ym_pl_phonk") or pl_tracks:
                        pl["tracks"] = pl_tracks
                        self.ym_playlists.append(pl)

                for pl in data.get("sp_playlists", []):
                    pl_tracks = [t for t in pl.get("tracks", []) if not self._is_legacy_demo_track(t)]
                    if pl.get("id") not in ("sp_pl_night", "sp_pl_coding") or pl_tracks:
                        pl["tracks"] = pl_tracks
                        self.sp_playlists.append(pl)

                with self._lock:
                    self._rebuild_like_indexes_locked()
            except Exception as e:
                self._add_log(f"[Cache] Ошибка чтения кэша: {e}")

    def _save_cloud_cache(self) -> None:
        try:
            with self._lock:
                snapshot = {
                    "ym_liked_tracks": list(self.ym_liked_tracks),
                    "sp_liked_tracks": list(self.sp_liked_tracks),
                    "ym_playlists": list(self.ym_playlists),
                    "sp_playlists": list(self.sp_playlists),
                }
            os.makedirs(os.path.dirname(self.CLOUD_CACHE_PATH), exist_ok=True)
            tmp_path = self.CLOUD_CACHE_PATH + ".tmp"
            with open(tmp_path, "w", encoding="utf-8") as f:
                json.dump(snapshot, f, ensure_ascii=False, indent=2)
            os.replace(tmp_path, self.CLOUD_CACHE_PATH)
        except Exception:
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
            resp = requests.get(cover_url, headers=headers, timeout=3.0)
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

        srv = track.get("service", "Yandex")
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

        return {
            "track_id": tid or hashlib.md5(key_sig.encode("utf-8")).hexdigest()[:10],
            "title": title_str,
            "artist": artist_str,
            "genre": str(track.get("genre", srv)),
            "url": url,
            "service": srv,
            "cover_path": cover,
            "cover_url": cover_url,
            "duration_ms": int(track.get("duration_ms", 0) or 0),
            "liked_ym": (tid in self.ym_liked_ids) or (key_sig in self.ym_liked_sigs),
            "liked_sp": (tid in self.sp_liked_ids) or (key_sig in self.sp_liked_sigs),
        }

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

            resp = requests.get(url, params=params, timeout=3.5)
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
                resp = requests.get(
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
                self.ym_client = YandexClient(clean_token).init()
                acc = self.ym_client.me.account
                login_name = getattr(acc, "login", "Пользователь Яндекс")
                self._add_log(f"[Yandex] Успешный вход: {login_name}")
                self._sync_yandex_library()
                return f"Подключено: {login_name} (Загружено треков: {len(self.ym_liked_tracks)})"
            except Exception as e:
                self._add_log(f"[Yandex] Ошибка входа: {e}")
                return f"Ошибка авторизации Яндекс: {e}"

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
            })
        return parsed

    def _sync_yandex_library(self) -> None:
        """
        Загружает до 5000+ треков из «Мне нравится» без зависаний:
        1. Мгновенно получает первые 100 треков и отдает их в интерфейс.
        2. Остальные ID догружает в фоне через ThreadPoolExecutor пачками по 250 треков
           и сохраняет в cloud_sync_cache.json.
        """
        if self.ym_client is None:
            return
        try:
            likes_tracks = self.ym_client.users_likes_tracks()
            all_short = list(likes_tracks.tracks) if (likes_tracks and getattr(likes_tracks, "tracks", None)) else []
            total_likes = len(all_short)
            self._add_log(f"[Yandex] Всего треков в «Мне нравится»: {total_likes}")

            # Шаг 1: мгновенно забираем первые 100 треков
            first_short = all_short[:100]
            if first_short:
                first_ids = [
                    f"{t.id}:{t.album_id}" if getattr(t, "album_id", None) else str(t.id)
                    for t in first_short
                ]
                first_full = self.ym_client.tracks(first_ids)
                first_parsed = self._parse_ym_track_objects(first_full)

                with self._lock:
                    if len(self.ym_liked_tracks) > len(first_parsed):
                        # Сохраняем хвост из кэша на время фоновой синхронизации, убирая дубликаты
                        first_id_set = {t["track_id"] for t in first_parsed}
                        tail_cached = [t for t in self.ym_liked_tracks[100:] if t.get("track_id") not in first_id_set]
                        self.ym_liked_tracks = first_parsed + tail_cached
                    else:
                        self.ym_liked_tracks = first_parsed
                    self._rebuild_like_indexes_locked()

                self._invalidate_tab_cache("tab::Yandex")
                self._invalidate_tab_cache("tab::Merged")
                self._save_cloud_cache()

            # Синхронизируем список плейлистов пользователя
            user_pls = self.ym_client.users_playlists_list()
            if user_pls:
                synced_pls: List[Dict[str, Any]] = []
                for pl in user_pls[:30]:
                    kind = str(getattr(pl, "kind", ""))
                    title = str(getattr(pl, "title", "Плейлист Яндекс"))
                    synced_pls.append({
                        "id": f"ym_kind_{kind}",
                        "kind": kind,
                        "title": f"🟡 {title}",
                        "service": "Yandex",
                        "tracks": [],
                    })
                with self._lock:
                    self.ym_playlists = synced_pls
                self._save_cloud_cache()

            # Шаг 2: если треков больше 100 — догружаем остальные пачками по 250 в ThreadPoolExecutor
            if total_likes > 100 and not self._sync_in_progress:
                self._sync_in_progress = True
                remaining_short = all_short[100:6000]
                client_ref = self.ym_client
                head_snapshot = list(first_parsed) if first_short else []

                def _bg_sync_remaining():
                    try:
                        batch_size = 250
                        chunks: List[List[str]] = []
                        for start_i in range(0, len(remaining_short), batch_size):
                            sub = remaining_short[start_i : start_i + batch_size]
                            chunks.append([
                                f"{t.id}:{t.album_id}" if getattr(t, "album_id", None) else str(t.id)
                                for t in sub
                            ])

                        ordered_results: Dict[int, List[Dict[str, Any]]] = {}

                        def _fetch_chunk(chunk_idx: int, ids_batch: List[str]) -> Tuple[int, List[Dict[str, Any]]]:
                            full_objs = client_ref.tracks(ids_batch)
                            return chunk_idx, self._parse_ym_track_objects(full_objs)

                        with ThreadPoolExecutor(max_workers=3) as pool:
                            futures = [
                                pool.submit(_fetch_chunk, idx, b_ids)
                                for idx, b_ids in enumerate(chunks)
                            ]
                            for fut in as_completed(futures):
                                try:
                                    c_idx, c_tracks = fut.result()
                                    ordered_results[c_idx] = c_tracks
                                except Exception as chunk_err:
                                    self._add_log(f"[YandexSync] Ошибка пачки: {chunk_err}")

                        merged_all = list(head_snapshot)
                        for idx in range(len(chunks)):
                            merged_all.extend(ordered_results.get(idx, []))

                        merged_all = self._deduplicate_tracks(merged_all)
                        with self._lock:
                            self.ym_liked_tracks = merged_all
                            self._rebuild_like_indexes_locked()

                        self._invalidate_tab_cache("tab::Yandex")
                        self._invalidate_tab_cache("tab::Merged")
                        self._save_cloud_cache()
                        self._add_log(
                            f"[YandexSync] Фоновая загрузка завершена: всего {len(merged_all)} треков сохранено в кэш"
                        )
                    except Exception as bg_err:
                        self._add_log(f"[YandexSync] Сбой фоновой синхронизации: {bg_err}")
                    finally:
                        self._sync_in_progress = False

                threading.Thread(target=_bg_sync_remaining, daemon=True).start()
        except Exception as e:
            self._add_log(f"[Yandex] Ошибка синхронизации: {e}")

    def connect_spotify(self, client_id: str, client_secret: str) -> str:
        cid = client_id.strip()
        secret = client_secret.strip()
        if not cid or not secret:
            self.sp_client = None
            self._add_log("[Spotify] Активирован публичный режим Spotify (без OAuth и без Premium)")
            return "Публичный режим Spotify активен (поиск, чарты и «Волна Spotify» работают без ключей и без Premium)"
        if spotipy is None:
            return "Публичный режим Spotify активен (пакет spotipy не установлен)"
        try:
            auth_manager = SpotifyOAuth(
                client_id=cid,
                client_secret=secret,
                redirect_uri="http://127.0.0.1:8888/callback",
                scope="user-library-read user-library-modify playlist-read-private playlist-modify-public playlist-modify-private",
                open_browser=True,
            )
            sp_temp = spotipy.Spotify(auth_manager=auth_manager)
            user = sp_temp.current_user()
            self.sp_client = sp_temp
            display_name = user.get("display_name", "Spotify User")
            self._add_log(f"[Spotify] Успешный вход: {display_name}")
            self._sync_spotify_library()
            return f"Подключено: {display_name} (Загружено треков: {len(self.sp_liked_tracks)})"
        except Exception as e:
            self.sp_client = None
            self._add_log(
                f"[Spotify] OAuth недоступен ({e}). Автоматически включен публичный режим Spotify без Premium!"
            )
            return "Включен публичный режим Spotify без Premium (обход 403 активен: чарты, поиск и волна доступны)"

    def _sync_spotify_library(self) -> None:
        if self.sp_client is None:
            return
        try:
            saved = self.sp_client.current_user_saved_tracks(limit=50)
            loaded_sp: List[Dict[str, Any]] = []
            for item in saved.get("items", []):
                tr = item.get("track") or {}
                if not tr:
                    continue
                artists = ", ".join(a["name"] for a in tr.get("artists", []))
                title = tr.get("name", "Unknown")
                cov_url = self._extract_spotify_cover_url(tr)
                direct_key = f"spotify_direct://{artists} - {title}"
                if tr.get("preview_url"):
                    self._fallback_preview_map[direct_key] = str(tr["preview_url"])
                loaded_sp.append({
                    "track_id": f"sp_{tr.get('id', '')}",
                    "artist": artists,
                    "title": title,
                    "genre": "Spotify Library",
                    "url": direct_key,
                    "service": "Spotify",
                    "cover_url": cov_url,
                    "cover_path": "",
                })
            with self._lock:
                self.sp_liked_tracks = self._deduplicate_tracks(loaded_sp)
                self._rebuild_like_indexes_locked()

            pls = self.sp_client.current_user_playlists(limit=20)
            synced_sp_pls: List[Dict[str, Any]] = []
            for pl in pls.get("items", []):
                pid = str(pl.get("id", ""))
                pname = str(pl.get("name", "Spotify Playlist"))
                synced_sp_pls.append({
                    "id": f"sp_remote_{pid}",
                    "remote_id": pid,
                    "title": f"🟢 {pname}",
                    "service": "Spotify",
                    "tracks": [],
                })
            with self._lock:
                self.sp_playlists = synced_sp_pls

            self._invalidate_tab_cache("tab::Spotify")
            self._invalidate_tab_cache("tab::Merged")
            self._save_cloud_cache()
            self._add_log(
                f"[Spotify] Синхронизировано: {len(self.sp_liked_tracks)} треков, {len(self.sp_playlists)} плейлистов"
            )
        except Exception as e:
            self._add_log(f"[Spotify] Ошибка синхронизации OAuth ({e}), используется публичный каталог Spotify")
            self.sp_client = None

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

    def _extract_yandex_mp3_link(self, track_id_or_obj: Any) -> str:
        client = self.ym_client or self.ym_anon_client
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
            self._add_log(f"[YandexMP3] Ошибка получения MP3-ссылки: {e}")
        return ""

    def _resolve_via_yandex_search(self, search_query: str) -> str:
        q_key = f"ym_search::{search_query.lower().strip()}"
        cached = self._get_cached_upstream(q_key)
        if cached:
            return cached

        for client in (self.ym_client, self.ym_anon_client):
            if client is None:
                continue
            try:
                sr = client.search(search_query, type_="track")
                if sr and sr.tracks and sr.tracks.results:
                    ym_tr = sr.tracks.results[0]
                    mp3_url = self._extract_yandex_mp3_link(ym_tr.id)
                    if mp3_url:
                        self._set_cached_upstream(q_key, mp3_url)
                        self._add_log(f"[Bridge->YM] Найден полный MP3 для '{search_query}' (id={ym_tr.id})")
                        return mp3_url
            except Exception as e:
                self._add_log(f"[Bridge->YM] Ошибка кросс-поиска: {e}")
        return ""

    def _resolve_via_deezer_mp3(self, search_query: str) -> str:
        try:
            resp = requests.get(
                "https://api.deezer.com/search",
                params={"q": search_query, "limit": 3},
                timeout=2.5,
            )
            if resp.status_code == 200:
                for item in resp.json().get("data", []):
                    preview = (item.get("preview") or "").strip()
                    if preview.startswith("http"):
                        self._add_log(f"[Bridge->Deezer] Получен MP3-поток для '{search_query}'")
                        return preview
        except Exception:
            pass
        return ""

    def _resolve_via_audius_mp3(self, search_query: str) -> str:
        try:
            resp = requests.get(
                "https://discoveryprovider.audius.co/v1/tracks/search",
                params={"query": search_query, "app_name": "Melodia"},
                timeout=2.5,
            )
            if resp.status_code == 200:
                data = resp.json().get("data", [])
                if data and data[0].get("id"):
                    tid = data[0]["id"]
                    stream_u = (
                        f"https://discoveryprovider.audius.co/v1/tracks/{tid}/stream"
                        "?app_name=Melodia"
                    )
                    self._add_log(f"[Bridge->Audius] Получен MP3-поток для '{search_query}'")
                    return stream_u
        except Exception:
            pass
        return ""

    def _resolve_upstream_raw(self, raw_spec: str) -> str:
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
            query = raw.replace("spotify_direct://", "").strip()
            # 1. Приоритет: высококачественный полный MP3 через авторизованный клиент Яндекс Музыки
            ym_mp3 = self._resolve_via_yandex_search(query)
            if ym_mp3:
                self._set_cached_upstream(raw, ym_mp3)
                return ym_mp3
            # 2. Публичный поток Audius (полный трек MP3)
            au_mp3 = self._resolve_via_audius_mp3(query)
            if au_mp3:
                self._set_cached_upstream(raw, au_mp3)
                return au_mp3
            # 3. Сохраненный или публичный MP3-поток Deezer
            if raw in self._fallback_preview_map:
                dz_cached = self._fallback_preview_map[raw]
                self._set_cached_upstream(raw, dz_cached)
                return dz_cached
            dz_mp3 = self._resolve_via_deezer_mp3(query)
            if dz_mp3:
                self._set_cached_upstream(raw, dz_mp3)
                return dz_mp3
            return ""

        return raw

    def _on_track_activated_in_queue(self, proxy_or_raw_url: str) -> None:
        """
        При старте или предзагрузке трека из активной очереди:
        1. Прогревает следующие 3 трека в очереди (прямые ссылки + первые 512 КБ).
        2. Если трек из «Моей волны» и до конца очереди осталось < 6 треков — запускает
           фоновую догрузку новой пачки треков.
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

        # 2. Проверка остатка в бесконечной «Моей волне» (< 6 треков)
        with self._lock:
            wave_snapshot = list(self._wave_queue)

        wave_idx = -1
        for idx, tr in enumerate(wave_snapshot):
            if tr.get("url") == proxy_or_raw_url:
                wave_idx = idx
                break

        if wave_idx >= 0:
            remaining = len(wave_snapshot) - (wave_idx + 1)
            if remaining < 6:
                self._top_up_wave_queue_async()

    def resolve_direct_stream(self, url_or_query: str) -> str:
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

        now = time.time()
        with self._lock:
            cached_proxy = self._stream_cache.get(raw)
        if cached_proxy is not None and (now - cached_proxy[1]) < self.URL_CACHE_TTL_SEC:
            self._on_track_activated_in_queue(cached_proxy[0])
            return cached_proxy[0]

        self._add_log(f"[Resolver] Запрос потока: {raw[:70]}")
        upstream = self._resolve_upstream_raw(raw)
        if not upstream:
            self._add_log(f"[Resolver] Поток недоступен для: {raw[:70]}")
            return ""

        proxy_url = self.proxy.register_url(upstream, key_hint=raw)
        with self._lock:
            self._stream_cache[raw] = (proxy_url, time.time())
        self._add_log(f"[Resolver] Готов локальный поток: {proxy_url}")
        self._on_track_activated_in_queue(proxy_url)
        return proxy_url

    def prefetch_stream(self, url_or_query: str) -> str:
        raw = (url_or_query or "").strip()
        if not raw:
            return ""
        if not raw.startswith(("ym_track://", "spotify_direct://", "http://", "https://")):
            return raw if os.path.exists(raw) else ""

        try:
            proxy_url = self.resolve_direct_stream(raw)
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
                if raw_u.startswith(f"http://127.0.0.1:{self.proxy.port}/stream/"):
                    proxy_u = raw_u
                else:
                    # Резолвим напрямую без рекурсивного вызова _on_track_activated_in_queue
                    upstream = self._resolve_upstream_raw(raw_u)
                    if not upstream:
                        return
                    proxy_u = self.proxy.register_url(upstream, key_hint=raw_u)
                    with self._lock:
                        self._stream_cache[raw_u] = (proxy_u, time.time())
                    tr["url"] = proxy_u

                self.proxy.prewarm_head(proxy_u)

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

    def global_search(self, query: str, source_filter: str = "All") -> List[Dict[str, Any]]:
        q = query.strip()
        if not q:
            return self.get_merged_tracks()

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
                        for idx, tr in enumerate(search_res.tracks.results[:15]):
                            artists = ", ".join(a.name for a in tr.artists) if tr.artists else "Яндекс Артист"
                            genre = (
                                tr.albums[0].genre
                                if (tr.albums and getattr(tr.albums[0], "genre", None))
                                else "Yandex Music"
                            )
                            cov_url = self._extract_yandex_cover_url(tr)
                            results_ym.append(
                                self._decorate_track(
                                    {
                                        "track_id": f"ym_{tr.id}",
                                        "artist": artists,
                                        "title": tr.title,
                                        "genre": str(genre),
                                        "url": f"ym_track://{tr.id}",
                                        "service": "Yandex",
                                        "cover_url": cov_url,
                                        "cover_path": "",
                                    },
                                    allow_cover_download=(idx < 12),
                                )
                            )
                except Exception as e:
                    self._add_log(f"[Search YM] Ошибка: {e}")

        def _search_spotify():
            if source_filter not in ("All", "Spotify"):
                return
            raw_sp: List[Dict[str, Any]] = []

            if self.sp_client is not None:
                try:
                    res = self.sp_client.search(q=q, type="track", limit=15)
                    for idx, tr in enumerate(res.get("tracks", {}).get("items", [])):
                        artists = ", ".join(a["name"] for a in tr.get("artists", []))
                        title = tr.get("name", "Unknown")
                        cov_url = self._extract_spotify_cover_url(tr)
                        direct_key = f"spotify_direct://{artists} - {title}"
                        if tr.get("preview_url"):
                            self._fallback_preview_map[direct_key] = str(tr["preview_url"])
                        raw_sp.append(
                            self._decorate_track(
                                {
                                    "track_id": f"sp_{tr.get('id', '')}",
                                    "artist": artists,
                                    "title": title,
                                    "genre": "Spotify Catalog",
                                    "url": direct_key,
                                    "service": "Spotify",
                                    "cover_url": cov_url,
                                    "cover_path": "",
                                },
                                allow_cover_download=(idx < 12),
                            )
                        )
                except Exception as e:
                    self._add_log(f"[Search SP] OAuth недоступен ({e}), переход на публичный поиск Spotify")
                    self.sp_client = None

            if not raw_sp:
                raw_sp = self._fetch_public_spotify_catalog(
                    query=q,
                    limit=14,
                    genre_label="Spotify Direct",
                )

            results_sp.extend(self._deduplicate_tracks(raw_sp)[:12])

        def _search_local():
            if source_filter not in ("All", "Local"):
                return
            ql = q.lower()
            for tr in self._cached_local_tracks:
                if ql in tr.get("title", "").lower() or ql in tr.get("artist", "").lower():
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

        self._add_log(f"[Search] Найдено результатов: {len(combined)}")
        return self._register_active_list_and_warm(combined, warm_count=8)

    def _fetch_wave_batch(self, source_filter: str = "All", rotor_calls: int = 3) -> List[Dict[str, Any]]:
        """
        Формирует пачку из 15–20 треков «Моей волны»:
        - Делает 3 последовательных вызова rotor_station_tracks("user:onyourwave", queue=last_id)
        - В публичном режиме Spotify подтягивает треки через открытые API (Deezer / iTunes)
        """
        self._wave_cursor += 1
        ym_wave: List[Dict[str, Any]] = []
        sp_wave: List[Dict[str, Any]] = []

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
                            cov_url = self._extract_yandex_cover_url(tr)
                            ym_wave.append(
                                self._decorate_track(
                                    {
                                        "track_id": f"ym_{tid_raw}",
                                        "artist": artists,
                                        "title": str(getattr(tr, "title", "Unknown")),
                                        "genre": "🌊 Моя волна (Яндекс)",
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
                liked_ym_artists = [
                    t.get("artist", "").split(",")[0].strip()
                    for t in self.ym_liked_tracks
                    if t.get("artist")
                ]
                seed_pool = liked_ym_artists + self.PUBLIC_WAVE_SEEDS
                seed = seed_pool[self._wave_cursor % len(seed_pool)]
                fallback_ym = self.global_search(seed, source_filter="Yandex")[:12]
                for item in fallback_ym:
                    item["genre"] = f"🌊 Моя волна • {item.get('genre', 'Yandex')}"
                ym_wave.extend(fallback_ym)

        if source_filter in ("All", "Spotify"):
            if self.sp_client is not None and self.sp_liked_tracks:
                try:
                    seed_ids = [
                        t.get("track_id", "").replace("sp_", "")
                        for t in self.sp_liked_tracks[:5]
                        if t.get("track_id", "").startswith("sp_")
                        and not t.get("track_id", "").startswith(("sp_dz_", "sp_it_", "sp_ym_"))
                    ]
                    if seed_ids:
                        recs = self.sp_client.recommendations(seed_tracks=seed_ids[:3], limit=15)
                        for idx, tr in enumerate(recs.get("tracks", [])):
                            artists = ", ".join(a["name"] for a in tr.get("artists", []))
                            title = tr.get("name", "Unknown")
                            cov_url = self._extract_spotify_cover_url(tr)
                            direct_key = f"spotify_direct://{artists} - {title}"
                            if tr.get("preview_url"):
                                self._fallback_preview_map[direct_key] = str(tr["preview_url"])
                            sp_wave.append(
                                self._decorate_track(
                                    {
                                        "track_id": f"sp_{tr.get('id', '')}",
                                        "artist": artists,
                                        "title": title,
                                        "genre": "🎧 Spotify Wave",
                                        "url": direct_key,
                                        "service": "Spotify",
                                        "cover_url": cov_url,
                                        "cover_path": "",
                                    },
                                    allow_cover_download=(idx < 12),
                                )
                            )
                except Exception as e:
                    self._add_log(f"[Wave SP] OAuth недоступен ({e}), используется публичная волна Spotify")
                    self.sp_client = None

            if not sp_wave:
                user_seeds = [
                    t.get("artist", "").split(",")[0].strip()
                    for t in (self.sp_liked_tracks + self.ym_liked_tracks)
                    if t.get("artist")
                ]
                seed_pool = user_seeds + self.PUBLIC_WAVE_SEEDS
                seed_a = seed_pool[self._wave_cursor % len(seed_pool)]
                seed_b = seed_pool[(self._wave_cursor + 4) % len(seed_pool)]

                part_a = self._fetch_public_spotify_catalog(
                    query=seed_a, limit=10, genre_label="🎧 Spotify Wave"
                )
                part_b = self._fetch_public_spotify_catalog(
                    query=seed_b, limit=10, genre_label="🎧 Spotify Wave"
                )
                sp_wave = self._deduplicate_tracks(part_a + part_b)[:16]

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

        return self.smart_shuffle_tracks(target_tracks) if len(target_tracks) > 2 else target_tracks

    def _top_up_wave_queue_async(self) -> None:
        with self._lock:
            if self._wave_topup_in_progress:
                return
            self._wave_topup_in_progress = True
            flt = self._wave_source_filter

        def _worker():
            try:
                self._add_log(f"[Wave] Осталось < 6 треков — фоновая догрузка новой пачки ({flt})...")
                next_batch = self._fetch_wave_batch(source_filter=flt, rotor_calls=3)
                if next_batch:
                    with self._lock:
                        self._wave_prefetched_batch = next_batch
                        self._wave_queue.extend(next_batch)
                        if len(self._wave_queue) > 80:
                            self._wave_queue = self._wave_queue[-60:]
                    self._warm_up_streams_parallel(next_batch, max_items=8)
                    self._add_log(
                        f"[Wave] Предзагружено {len(next_batch)} новых треков волны (первые 8 прогреты в 256 КБ)"
                    )
            except Exception as e:
                self._add_log(f"[Wave] Ошибка фоновой догрузки: {e}")
            finally:
                with self._lock:
                    self._wave_topup_in_progress = False

        threading.Thread(target=_worker, daemon=True).start()

    def get_my_wave_recommendations(self, source_filter: str = "All") -> List[Dict[str, Any]]:
        self._add_log(f"[Wave] Запрос потока 'Моя волна' ({source_filter})")

        with self._lock:
            same_filter = (self._wave_source_filter == source_filter)
            preloaded = list(self._wave_prefetched_batch) if same_filter else []
            if preloaded:
                self._wave_prefetched_batch.clear()

        if preloaded:
            self._add_log(f"[Wave] Мгновенная подача предзагруженной пачки ({len(preloaded)} треков)")
            return self._register_active_list_and_warm(preloaded, warm_count=8)

        self._wave_source_filter = source_filter
        batch = self._fetch_wave_batch(source_filter=source_filter, rotor_calls=3)
        with self._lock:
            self._wave_queue = list(batch)
        self._add_log(f"[Wave] Сформирована очередь волны: {len(batch)} треков")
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

        tid = str(track.get("track_id", ""))
        artist = str(track.get("artist", "Unknown"))
        title = str(track.get("title", "Unknown"))
        sig = f"{artist.lower()}::{title.lower()}"

        status_parts = []

        with self._lock:
            if srv in ("Yandex", "Both"):
                existing_idx = next(
                    (
                        i for i, t in enumerate(self.ym_liked_tracks)
                        if t.get("track_id") == tid or f"{t.get('artist', '').lower()}::{t.get('title', '').lower()}" == sig
                    ),
                    -1,
                )
                if existing_idx >= 0 and srv != "Both":
                    removed = self.ym_liked_tracks.pop(existing_idx)
                    self.ym_liked_ids.discard(removed.get("track_id", ""))
                    status_parts.append("Удалено из «Мне нравится» (Яндекс Музыка)")
                    self._sync_cloud_like_async(track, "Yandex", add=False)
                elif existing_idx < 0:
                    ym_copy = dict(track)
                    ym_copy["service"] = "Yandex"
                    self.ym_liked_tracks.insert(0, ym_copy)
                    status_parts.append("Добавлено в «Мне нравится» (Яндекс Музыка) 💛")
                    self._sync_cloud_like_async(track, "Yandex", add=True)

            if srv in ("Spotify", "Both"):
                existing_idx = next(
                    (
                        i for i, t in enumerate(self.sp_liked_tracks)
                        if t.get("track_id") == tid or f"{t.get('artist', '').lower()}::{t.get('title', '').lower()}" == sig
                    ),
                    -1,
                )
                if existing_idx >= 0 and srv != "Both":
                    removed = self.sp_liked_tracks.pop(existing_idx)
                    self.sp_liked_ids.discard(removed.get("track_id", ""))
                    status_parts.append("Удалено из «Любимые треки» (Spotify)")
                    self._sync_cloud_like_async(track, "Spotify", add=False)
                elif existing_idx < 0:
                    sp_copy = dict(track)
                    sp_copy["service"] = "Spotify"
                    if not str(sp_copy.get("url", "")).startswith("spotify_direct://"):
                        sp_copy["url"] = f"spotify_direct://{artist} - {title}"
                    self.sp_liked_tracks.insert(0, sp_copy)
                    status_parts.append("Добавлено в «Любимые треки» (Spotify) 💚")
                    self._sync_cloud_like_async(track, "Spotify", add=True)

            self._rebuild_like_indexes_locked()

        self._invalidate_tab_cache()
        self._save_cloud_cache()

        decorated = self._decorate_track(track, allow_cover_download=False)
        return {
            "liked_ym": decorated["liked_ym"],
            "liked_sp": decorated["liked_sp"],
            "message": " | ".join(status_parts) if status_parts else "Статус «Мне нравится» обновлен",
        }

    def _sync_cloud_like_async(self, track: Dict[str, Any], target_service: str, add: bool) -> None:
        def _worker():
            raw_id = str(track.get("track_id", "")).replace("ym_", "").replace("sp_", "")
            if target_service == "Yandex" and self.ym_client is not None:
                try:
                    if not raw_id.isdigit():
                        q = f"{track.get('artist', '')} {track.get('title', '')}"
                        sr = self.ym_client.search(q, type_="track")
                        if sr and sr.tracks and sr.tracks.results:
                            raw_id = str(sr.tracks.results[0].id)
                    if raw_id.isdigit():
                        if add:
                            self.ym_client.users_likes_tracks_add(raw_id)
                        else:
                            self.ym_client.users_likes_tracks_remove(raw_id)
                except Exception:
                    pass
            elif target_service == "Spotify" and self.sp_client is not None:
                try:
                    if len(raw_id) < 15 or raw_id.startswith(("dz_", "it_", "ym_")):
                        q = f"{track.get('artist', '')} {track.get('title', '')}"
                        sr = self.sp_client.search(q=q, type="track", limit=1)
                        items = sr.get("tracks", {}).get("items", [])
                        if items:
                            raw_id = items[0]["id"]
                    if raw_id and not raw_id.startswith(("dz_", "it_", "ym_")):
                        if add:
                            self.sp_client.current_user_saved_tracks_add([raw_id])
                        else:
                            self.sp_client.current_user_saved_tracks_delete([raw_id])
                except Exception:
                    pass

        threading.Thread(target=_worker, daemon=True).start()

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
                    self._invalidate_tab_cache()
                    self._save_cloud_cache()
                    return f"Трек «{track.get('title')}» добавлен в плейлист «{pl.get('title')}» ({target_service})"
        return "Плейлист не найден"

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
                    "title": f"❤️ Мне нравится ({len(self.ym_liked_tracks)})",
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
                    "title": f"💚 Любимые треки ({len(self.sp_liked_tracks)})",
                    "service": "Spotify",
                }
            ]
            for pl in self.sp_playlists:
                cnt = len(pl.get("tracks", []))
                suffix = f" ({cnt})" if cnt > 0 else ""
                playlists.append({
                    "id": str(pl["id"]),
                    "title": f"{pl['title']}{suffix}",
                    "service": "Spotify",
                })
            for pub_pl in self.PUBLIC_SPOTIFY_PLAYLISTS:
                playlists.append({
                    "id": pub_pl["id"],
                    "title": pub_pl["title"],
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
                self._decorate_track(t, allow_cover_download=(idx < 25))
                for idx, t in enumerate(raw_list)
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
                        self._decorate_track(t, allow_cover_download=(idx < 25))
                        for idx, t in enumerate(pl.get("tracks", []))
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

        # 1. Публичные подборки и чарты Spotify (без OAuth и без Premium)
        for pub_pl in self.PUBLIC_SPOTIFY_PLAYLISTS:
            if pub_pl["id"] == str(playlist_id):
                pub_entry = self._public_sp_cache.get(playlist_id)
                if pub_entry is None or (now - pub_entry[1]) > self.TAB_CACHE_TTL_SEC or not pub_entry[0]:
                    self._add_log(f"[SpotifyPublic] Загрузка подборки «{pub_pl['title']}»...")
                    fetched = self._fetch_public_spotify_catalog(
                        query=pub_pl["query"],
                        limit=20,
                        genre_label=pub_pl["title"],
                    )
                    self._public_sp_cache[playlist_id] = (fetched, now)
                else:
                    fetched = pub_entry[0]

                tracks = [
                    self._decorate_track(t, allow_cover_download=(idx < 20))
                    for idx, t in enumerate(fetched)
                ]
                self._set_cached_tab(tab_key, tracks)
                return self._register_active_list_and_warm(tracks, warm_count=8)

        # 2. Раздел «Любимые треки» (liked)
        if playlist_id == "liked":
            if self.sp_liked_tracks:
                tracks = [
                    self._decorate_track(t, allow_cover_download=(idx < 25))
                    for idx, t in enumerate(self.sp_liked_tracks)
                ]
            else:
                pub_entry = self._public_sp_cache.get("sp_pub_top")
                if pub_entry is None or (now - pub_entry[1]) > self.TAB_CACHE_TTL_SEC or not pub_entry[0]:
                    self._add_log("[SpotifyPublic] Загрузка стартового чарта Spotify (режим без OAuth / без Premium)...")
                    fetched = self._fetch_public_spotify_catalog(
                        query="__chart__",
                        limit=20,
                        genre_label="🔥 Spotify Top Chart",
                    )
                    self._public_sp_cache["sp_pub_top"] = (fetched, now)
                else:
                    fetched = pub_entry[0]

                tracks = [
                    self._decorate_track(t, allow_cover_download=(idx < 20))
                    for idx, t in enumerate(fetched)
                ]
        else:
            # 3. Пользовательские плейлисты Spotify
            for pl in self.sp_playlists:
                if str(pl.get("id")) == str(playlist_id):
                    if not pl.get("tracks") and pl.get("remote_id") and self.sp_client is not None:
                        try:
                            res = self.sp_client.playlist_items(pl["remote_id"], limit=100)
                            pl_tracks: List[Dict[str, Any]] = []
                            for item in res.get("items", []):
                                tr = item.get("track") or {}
                                if not tr:
                                    continue
                                artists = ", ".join(a["name"] for a in tr.get("artists", []))
                                title = tr.get("name", "Unknown")
                                cov_url = self._extract_spotify_cover_url(tr)
                                direct_key = f"spotify_direct://{artists} - {title}"
                                if tr.get("preview_url"):
                                    self._fallback_preview_map[direct_key] = str(tr["preview_url"])
                                pl_tracks.append({
                                    "track_id": f"sp_{tr.get('id', '')}",
                                    "artist": artists,
                                    "title": title,
                                    "genre": pl.get("title", "Spotify Playlist"),
                                    "url": direct_key,
                                    "service": "Spotify",
                                    "cover_url": cov_url,
                                    "cover_path": "",
                                })
                            pl["tracks"] = self._deduplicate_tracks(pl_tracks)
                            self._save_cloud_cache()
                        except Exception as e:
                            self._add_log(f"[Spotify] Ошибка загрузки плейлиста {playlist_id}: {e}")
                    tracks = [
                        self._decorate_track(t, allow_cover_download=(idx < 25))
                        for idx, t in enumerate(pl.get("tracks", []))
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
        for idx, t in enumerate(ym_snap):
            merged.append(self._decorate_track(t, allow_cover_download=(idx < 15)))
        for idx, t in enumerate(sp_snap):
            merged.append(self._decorate_track(t, allow_cover_download=(idx < 15)))
        for t in loc_snap:
            merged.append(self._decorate_track(t, allow_cover_download=False))

        if not merged:
            merged.extend(self.fetch_spotify_tracks(playlist_id="sp_pub_top"))

        merged = self._deduplicate_tracks(merged)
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
