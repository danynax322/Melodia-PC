import base64
import hashlib
import json
import re
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from typing import Any, Callable, Dict, List, Optional
import requests


class SpotifyLibraryManager:
    """
    Единый менеджер интеграции Spotify (Melodia 1.0.0):
    - Поиск треков, альбомов и плейлистов через официальный Spotify Web API и публичный Open Spotify
    - Полная пагинированная синхронизация медиатеки (избранные треки, плейлисты с треками, сохранённые альбомы)
    - Официальное управление воспроизведением через Spotify Web API (/v1/me/player/*) без SMTC и без Spotify.exe
    """

    PLAYER_API_BASE = "https://api.spotify.com/v1/me/player"

    _INTERNAL_SEARCH_PLAYLIST_IDS: List[str] = [
        "37i9dQZEVXbMDoHDwVN2tF",
        "37i9dQZF1DXcBWIGoYBM5M",
        "37i9dQZF1DWXRqgorJj26U",
        "37i9dQZF1DWWQRwui0ExPn",
    ]

    _HEADERS = {
        "User-Agent": (
            "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
            "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/128.0.0.0 Safari/537.36"
        ),
        "Accept-Language": "ru-RU,ru;q=0.9,en-US;q=0.8",
    }

    def __init__(self, http_session: requests.Session, logger_cb: Callable[[str], None]):
        self._http = http_session
        self._log = logger_cb
        self._track_meta_cache: Dict[str, Dict[str, Any]] = {}
        self._internal_pool_cache: List[Dict[str, Any]] = []
        self._internal_pool_ts: float = 0.0
        self.unavailable_playlists = set()

    @staticmethod
    def extract_spotify_id(raw_value: str, expected_kind: str = "track") -> str:
        s = (raw_value or "").strip()
        if not s:
            return ""
        m_uri = re.search(rf"spotify:{expected_kind}:([A-Za-z0-9]{{22}})", s)
        if m_uri:
            return m_uri.group(1)
        m_url = re.search(
            rf"open\.spotify\.com/(?:intl-[a-zA-Z-]+/)?(?:embed/)?{expected_kind}/([A-Za-z0-9]{{22}})",
            s,
        )
        if m_url:
            return m_url.group(1)
        if re.fullmatch(r"[A-Za-z0-9]{22}", s):
            return s
        return ""

    @staticmethod
    def build_track_payload(
        track_id: str,
        title: str,
        artist: str,
        album: str = "Spotify",
        duration_ms: int = 0,
        cover_url: str = "",
        cover_path: str = "",
        liked_sp: bool = False,
    ) -> Dict[str, Any]:
        clean_id = SpotifyLibraryManager.extract_spotify_id(track_id, "track")
        if clean_id:
            norm_id = clean_id
            spotify_uri = f"spotify:track:{clean_id}"
            track_url = f"https://open.spotify.com/track/{clean_id}"
        else:
            digest = hashlib.md5(f"{artist}::{title}".lower().encode("utf-8")).hexdigest()[:12]
            norm_id = f"sp_unverified_{digest}"
            spotify_uri = ""
            track_url = ""

        return {
            "track_id": norm_id,
            "spotify_uri": spotify_uri,
            "title": title.strip() or "Unknown",
            "artist": artist.strip() or "Spotify Artist",
            "album": album.strip() or "Spotify",
            "genre": album.strip() or "Spotify",
            "duration_ms": int(duration_ms or 0),
            "service": "Spotify",
            "url": track_url,
            "cover_url": cover_url,
            "cover_path": cover_path,
            "liked_sp": liked_sp,
        }

    def web_track_payload(self, track: Dict[str, Any], album: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
        album = album or track.get("album") or {}
        images = album.get("images") or []
        payload = self.build_track_payload(
            track_id=track["id"],
            title=track.get("name") or "Spotify",
            artist=", ".join(a["name"] for a in track.get("artists") or [] if a.get("name")),
            album=album.get("name") or "Spotify",
            duration_ms=track.get("duration_ms") or 0,
            cover_url=images[0].get("url", "") if images else "",
        )
        return dict(payload, album_id=str(album.get("id") or ""), isrc=(track.get("external_ids") or {}).get("isrc", ""),
                    explicit=track.get("explicit"))

    @staticmethod
    def _parse_embed_entity_from_html(html_txt: str) -> Dict[str, Any]:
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

        return entity if isinstance(entity, dict) else {}

    def fetch_track_metadata_by_id(self, track_id: str) -> Optional[Dict[str, Any]]:
        tid = self.extract_spotify_id(track_id, "track")
        if not tid:
            return None

        if tid in self._track_meta_cache:
            return dict(self._track_meta_cache[tid])

        try:
            embed_url = f"https://open.spotify.com/embed/track/{tid}"
            resp = self._http.get(embed_url, headers=self._HEADERS, timeout=(3.0, 4.0))
            if resp.status_code == 200:
                entity = self._parse_embed_entity_from_html(resp.text)
                if entity:
                    t_title = re.sub(r"\s+", " ", str(entity.get("name") or entity.get("title") or "").replace("\xa0", " ")).strip()
                    artists_list = entity.get("artists") or []
                    if artists_list and isinstance(artists_list, list):
                        t_artist = ", ".join(str(a.get("name", "")).strip() for a in artists_list if isinstance(a, dict) and a.get("name"))
                    else:
                        t_artist = re.sub(r"\s+", " ", str(entity.get("subtitle") or "").replace("\xa0", " ")).strip()
                    sources = (entity.get("coverArt") or {}).get("sources") or (entity.get("visualIdentity") or {}).get("image") or []
                    cov_url = str(sources[0].get("url", "")) if sources and isinstance(sources[0], dict) else ""
                    dur_ms = int(entity.get("duration") or entity.get("duration_ms") or 0)
                    if t_title:
                        payload = self.build_track_payload(
                            track_id=tid,
                            title=t_title,
                            artist=t_artist or "Spotify",
                            album="Open Spotify",
                            duration_ms=dur_ms,
                            cover_url=cov_url,
                        )
                        self._track_meta_cache[tid] = dict(payload)
                        return payload
        except Exception:
            pass

        oembed_url = f"https://open.spotify.com/oembed?url=https://open.spotify.com/track/{tid}"
        try:
            resp = self._http.get(oembed_url, headers=self._HEADERS, timeout=(3.0, 4.0))
            if resp.status_code == 200:
                data = resp.json()
                raw_title = str(data.get("title") or "").strip()
                cov_url = str(data.get("thumbnail_url") or "").strip()
                title = raw_title
                artist = "Spotify"
                if " - " in raw_title:
                    parts = raw_title.split(" - ", 1)
                    title, artist = parts[0].strip(), parts[1].strip()
                if title:
                    payload = self.build_track_payload(
                        track_id=tid,
                        title=title,
                        artist=artist,
                        album="Open Spotify",
                        cover_url=cov_url,
                    )
                    self._track_meta_cache[tid] = dict(payload)
                    return payload
        except Exception as e:
            self._log(f"[OpenSpotify] Ошибка oEmbed для track/{tid}: {e}")

        return None

    def import_public_track_by_link(self, link_or_uri: str) -> Optional[Dict[str, Any]]:
        tid = self.extract_spotify_id(link_or_uri, "track")
        if not tid:
            return None
        meta = self.fetch_track_metadata_by_id(tid)
        if meta:
            self._log(f"[OpenSpotify] Импортирован трек: {meta['artist']} — {meta['title']} ({meta['spotify_uri']})")
            return meta
        return self.build_track_payload(
            track_id=tid,
            title=f"Spotify Track ({tid[:8]})",
            artist="Spotify",
            album="Open Spotify",
        )

    def public_thumbnail(self, entity_id: str, kind: str) -> str:
        entity_id = self.extract_spotify_id(entity_id, kind)
        if not entity_id or kind not in {"artist", "album"}:
            return ""
        try:
            response = self._http.get(
                "https://open.spotify.com/oembed", params={"url": f"https://open.spotify.com/{kind}/{entity_id}"},
                timeout=(3, 5),
            )
            if response.status_code == 200:
                return response.json().get("thumbnail_url") or ""
        except (requests.RequestException, ValueError):
            pass
        return ""

    def public_artist(self, artist_id: str) -> Optional[Dict[str, Any]]:
        artist_id = self.extract_spotify_id(artist_id, "artist")
        if not artist_id:
            return None
        url = f"https://open.spotify.com/artist/{artist_id}"
        response = self._http.get("https://open.spotify.com/oembed", params={"url": url}, timeout=(3, 5))
        if response.status_code != 200:
            return None
        item = response.json()
        if not item.get("title"):
            return None
        return {"id": artist_id, "name": item["title"],
                "images": [{"url": item.get("thumbnail_url", "")}]}

    def _parse_collection_entity(self, collection_kind: str, collection_id: str, entity: Dict[str, Any]) -> Optional[Dict[str, Any]]:
        if not entity:
            return None

        title_default = f"Spotify {collection_kind.capitalize()} {collection_id[:6]}"
        col_title = str(entity.get("name") or entity.get("title") or title_default).strip()
        author = str(entity.get("subtitle") or (entity.get("owner") or {}).get("display_name") or "Spotify").strip()
        sources = (entity.get("coverArt") or {}).get("sources") or entity.get("images") or []
        cov_url = str(sources[0].get("url", "")) if sources and isinstance(sources[0], dict) else ""

        tracks: List[Dict[str, Any]] = []
        seen_ids = set()
        raw_list = entity.get("trackList") or []
        if raw_list:
            for item in raw_list:
                if not isinstance(item, dict):
                    continue
                t_title = re.sub(r"\s+", " ", str(item.get("title") or "").replace("\xa0", " ")).strip()
                t_artist = re.sub(r"\s+", " ", str(item.get("subtitle") or "Spotify Artist").replace("\xa0", " ")).strip()
                t_uri = str(item.get("uri") or "")
                tid = self.extract_spotify_id(t_uri, "track")
                if not t_title or not tid or tid in seen_ids:
                    continue
                seen_ids.add(tid)
                tracks.append(
                    self.build_track_payload(
                        track_id=tid,
                        title=t_title,
                        artist=t_artist,
                        album=col_title,
                        duration_ms=int(item.get("duration") or 0),
                        cover_url=cov_url,
                    )
                )
        else:
            items = (entity.get("tracks") or {}).get("items") or []
            for it in items:
                tr = (it.get("track") or it) if isinstance(it, dict) else None
                if not isinstance(tr, dict):
                    continue
                tid = self.extract_spotify_id(str(tr.get("id") or tr.get("uri") or ""), "track")
                t_title = str(tr.get("name") or "").strip()
                artists = ", ".join(a.get("name", "") for a in (tr.get("artists") or []) if isinstance(a, dict) and a.get("name")).strip() or "Spotify Artist"
                if not t_title or not tid or tid in seen_ids:
                    continue
                seen_ids.add(tid)
                album_imgs = ((tr.get("album") or {}).get("images")) or []
                t_cov = str(album_imgs[0].get("url", "")) if album_imgs and isinstance(album_imgs[0], dict) else cov_url
                tracks.append(
                    self.build_track_payload(
                        track_id=tid,
                        title=t_title,
                        artist=artists,
                        album=col_title,
                        duration_ms=int(tr.get("duration_ms") or 0),
                        cover_url=t_cov,
                    )
                )

        if not tracks:
            return None

        reported_total = int(((entity.get("tracks") or {}).get("total")) or len(tracks))
        is_partial = (reported_total > len(tracks)) or (len(tracks) >= 100)
        return {
            "id": f"sp_custom_{collection_id}",
            "remote_id": collection_id,
            "kind": collection_kind,
            "title": col_title,
            "author": author,
            "track_count": len(tracks),
            "total_tracks": reported_total,
            "is_partial": is_partial,
            "cover_url": cov_url,
            "cover_path": "",
            "service": "Spotify",
            "tracks": tracks,
        }

    def import_public_album_by_link(self, link_or_uri: str) -> Optional[Dict[str, Any]]:
        aid = self.extract_spotify_id(link_or_uri, "album")
        if not aid:
            return None
        url = f"https://open.spotify.com/embed/album/{aid}"
        try:
            resp = self._http.get(url, headers=self._HEADERS, timeout=(4.0, 5.5))
            if resp.status_code != 200:
                return None
            entity = self._parse_embed_entity_from_html(resp.text)
            parsed = self._parse_collection_entity("album", aid, entity)
            if parsed:
                self._log(f"[OpenSpotify] Импортирован альбом «{parsed['title']}» ({len(parsed['tracks'])} треков)")
            return parsed
        except Exception as e:
            self._log(f"[OpenSpotify] Ошибка разбора album/{aid}: {e}")
            return None

    def import_public_playlist_by_link(self, link_or_uri: str) -> Optional[Dict[str, Any]]:
        pid = self.extract_spotify_id(link_or_uri, "playlist")
        if not pid:
            return None

        url = f"https://open.spotify.com/embed/playlist/{pid}"
        try:
            resp = self._http.get(url, headers=self._HEADERS, timeout=(4.0, 5.5))
            if resp.status_code != 200:
                return None

            entity = self._parse_embed_entity_from_html(resp.text)
            parsed = self._parse_collection_entity("playlist", pid, entity)
            if not parsed:
                return None

            self._log(f"[OpenSpotify] Импортирован плейлист «{parsed['title']}» ({parsed['track_count']} треков)")
            return parsed
        except Exception as e:
            self._log(f"[OpenSpotify] Ошибка разбора playlist/{pid}: {e}")
            return None

    def _get_internal_open_spotify_pool(self) -> List[Dict[str, Any]]:
        now = time.time()
        if self._internal_pool_cache and (now - self._internal_pool_ts) < 1200.0:
            return list(self._internal_pool_cache)

        pool_tracks: List[Dict[str, Any]] = []
        with ThreadPoolExecutor(max_workers=4) as pool:
            futs = [pool.submit(self.import_public_playlist_by_link, pid) for pid in self._INTERNAL_SEARCH_PLAYLIST_IDS]
            for fut in as_completed(futs):
                try:
                    res = fut.result()
                    if res and res.get("tracks"):
                        pool_tracks.extend(res["tracks"])
                except Exception:
                    pass

        if pool_tracks:
            self._internal_pool_cache = list(pool_tracks)
            self._internal_pool_ts = now
        return pool_tracks

    def search_open_spotify_tracks(
        self,
        query: str,
        limit: int = 12,
        local_spotify_pool: Optional[List[Dict[str, Any]]] = None,
    ) -> List[Dict[str, Any]]:
        q = (query or "").strip()
        if not q:
            return []

        direct_tid = self.extract_spotify_id(q, "track")
        if direct_tid:
            tr = self.import_public_track_by_link(direct_tid)
            return [tr] if tr else []

        direct_aid = self.extract_spotify_id(q, "album")
        if direct_aid:
            alb = self.import_public_album_by_link(direct_aid)
            return alb.get("tracks", [])[:limit] if alb else []

        direct_pid = self.extract_spotify_id(q, "playlist")
        if direct_pid:
            pl = self.import_public_playlist_by_link(direct_pid)
            return pl.get("tracks", [])[:limit] if pl else []

        found_ids: List[str] = []
        seen_ids = set()
        encoded_q = requests.utils.quote(q)
        try:
            resp = self._http.get(
                f"https://open.spotify.com/search/{encoded_q}/tracks",
                headers=self._HEADERS,
                timeout=(3.5, 4.5),
            )
            if resp.status_code == 200:
                for m in re.finditer(r"(?:spotify:track:|/track/)([A-Za-z0-9]{22})", resp.text):
                    tid = m.group(1)
                    if tid not in seen_ids:
                        seen_ids.add(tid)
                        found_ids.append(tid)
                        if len(found_ids) >= limit:
                            break
        except Exception:
            pass

        results: List[Dict[str, Any]] = []
        if found_ids:
            with ThreadPoolExecutor(max_workers=4) as pool:
                futs = {pool.submit(self.fetch_track_metadata_by_id, tid): tid for tid in found_ids[:limit]}
                ordered_map: Dict[str, Dict[str, Any]] = {}
                for fut in as_completed(futs):
                    tid = futs[fut]
                    try:
                        meta = fut.result()
                        if meta:
                            ordered_map[tid] = meta
                    except Exception:
                        pass
                for tid in found_ids[:limit]:
                    if tid in ordered_map:
                        results.append(ordered_map[tid])

        q_tokens = [tok for tok in re.sub(r"[^\w\sа-яё]", " ", q.lower()).split() if len(tok) >= 2]
        candidate_pools: List[Dict[str, Any]] = list(local_spotify_pool or [])
        if len(results) < limit and len(candidate_pools) < 40:
            candidate_pools.extend(self._get_internal_open_spotify_pool())

        if q_tokens and candidate_pools:
            for tr in candidate_pools:
                tid = self.extract_spotify_id(str(tr.get("track_id") or tr.get("spotify_uri") or ""), "track")
                if not tid or tid in seen_ids:
                    continue
                haystack = f"{tr.get('artist', '')} {tr.get('title', '')} {tr.get('album', '')}".lower()
                matched_tokens = sum(1 for tok in q_tokens if tok in haystack)
                if matched_tokens == len(q_tokens) or (len(q_tokens) >= 2 and matched_tokens >= len(q_tokens) - 1):
                    seen_ids.add(tid)
                    results.append(
                        self.build_track_payload(
                            track_id=tid,
                            title=str(tr.get("title") or ""),
                            artist=str(tr.get("artist") or "Spotify"),
                            album=str(tr.get("album") or "Open Spotify"),
                            duration_ms=int(tr.get("duration_ms") or 0),
                            cover_url=str(tr.get("cover_url") or ""),
                            cover_path=str(tr.get("cover_path") or ""),
                            liked_sp=bool(tr.get("liked_sp", False)),
                        )
                    )
                    if len(results) >= limit:
                        break

        return results[:limit]

    def fetch_all_oauth_playlist_tracks(
        self, sp_client: Any, playlist_id: str, playlist_title: str, default_cover: str = ""
    ) -> List[Dict[str, Any]]:
        tracks: List[Dict[str, Any]] = []
        offset = 0
        limit = 50
        if playlist_id in self.unavailable_playlists:
            return []
        while True:
            try:
                page = sp_client.playlist_items(playlist_id, limit=limit, offset=offset)
            except Exception as error:
                if getattr(error, "http_status", None) in (403, 404):
                    self.unavailable_playlists.add(playlist_id)
                raise
            items = page.get("items") or []
            if not items:
                break

            for item in items:
                tr = item.get("track") or item.get("item") or {}
                if not isinstance(tr, dict) or item.get("is_local") or tr.get("is_local"):
                    continue
                if tr.get("type", "track") != "track" or tr.get("is_playable") is False:
                    continue
                tid = str(tr.get("id") or "").strip()
                title = str(tr.get("name") or "").strip()
                if not title or not self.extract_spotify_id(tid, "track"):
                    continue
                album = tr.get("album") or {}
                payload = self.web_track_payload(tr, album)
                if not album.get("name"):
                    payload["album"] = playlist_title
                if not payload["cover_url"]:
                    payload["cover_url"] = default_cover
                tracks.append(payload)

            if not page.get("next"):
                break
            offset += len(items)

        return tracks

    def sync_full_library(
        self,
        sp_client: Any,
        progress_cb: Optional[Callable[[str, int, int], None]] = None,
    ) -> Dict[str, Any]:
        """
        Полная пагинированная синхронизация медиатеки Spotify через официальный Web API:
        1. Избранные треки (/v1/me/tracks)
        2. Пользовательские плейлисты и их содержимое (/v1/me/playlists + /v1/playlists/{id}/tracks)
        3. Сохранённые альбомы (/v1/me/albums)
        """
        liked_tracks: List[Dict[str, Any]] = []
        playlists: List[Dict[str, Any]] = []
        seen_track_ids = set()

        offset = 0
        total_liked = 0
        while True:
            page = sp_client.current_user_saved_tracks(limit=50, offset=offset)
            total_liked = int(page.get("total") or total_liked)
            items = page.get("items") or []
            if not items:
                break
            for item in items:
                tr = item.get("track") or {}
                tid = str(tr.get("id") or "").strip()
                if not tid or tid in seen_track_ids:
                    continue
                seen_track_ids.add(tid)
                liked_tracks.append(dict(self.web_track_payload(tr), liked_sp=True))
            if progress_cb:
                progress_cb(
                    f"Синхронизация избранных треков Spotify ({len(liked_tracks)}/{max(total_liked, len(liked_tracks))})...",
                    len(liked_tracks),
                    max(total_liked, len(liked_tracks)),
                )
            if not page.get("next"):
                break
            offset += len(items)

        raw_playlists: List[Dict[str, Any]] = []
        pl_offset = 0
        while True:
            pl_page = sp_client.current_user_playlists(limit=50, offset=pl_offset)
            pl_items = pl_page.get("items") or []
            if not pl_items:
                break
            for pl in pl_items:
                if isinstance(pl, dict) and pl.get("id"):
                    raw_playlists.append(pl)
            if not pl_page.get("next"):
                break
            pl_offset += len(pl_items)

        retryable_playlists = []
        total_collections = len(raw_playlists)
        for idx, pl in enumerate(raw_playlists, 1):
            pid = str(pl.get("id") or "").strip()
            pname = str(pl.get("name") or "Playlist").strip()
            imgs = pl.get("images") or []
            cov = str(imgs[0].get("url", "")) if imgs and isinstance(imgs[0], dict) else ""
            if progress_cb:
                progress_cb(
                    f"Загрузка плейлиста ({idx}/{total_collections}): «{pname}»...",
                    idx,
                    total_collections,
                )
            pl_tracks: List[Dict[str, Any]] = []
            try:
                pl_tracks = self.fetch_all_oauth_playlist_tracks(sp_client, pid, pname, cov)
            except Exception as error:
                status = getattr(error, "http_status", None)
                if status not in (403, 404):
                    retryable_playlists.append(f"sp_remote_{pid}")
                self._log(f"[SpotifySync] Плейлист недоступен ({status or type(error).__name__})")
                continue
            if not pl_tracks:
                continue

            playlists.append({
                "id": f"sp_remote_{pid}",
                "remote_id": pid,
                "title": f"🟢 {pname}",
                "author": (pl.get("owner") or {}).get("display_name", "Spotify"),
                "cover_url": cov,
                "cover_path": "",
                "service": "Spotify",
                "tracks": pl_tracks,
            })

        saved_albums_count = 0
        alb_offset = 0
        while True:
            alb_page = sp_client.current_user_saved_albums(limit=50, offset=alb_offset)
            alb_items = alb_page.get("items") or []
            if not alb_items:
                break
            for item in alb_items:
                alb = (item.get("album") or {}) if isinstance(item, dict) else {}
                aid = str(alb.get("id") or "").strip()
                aname = str(alb.get("name") or "").strip()
                if not aid or not aname:
                    continue
                alb_artists = ", ".join(a["name"] for a in (alb.get("artists") or []) if a.get("name")) or "Spotify"
                imgs = alb.get("images") or []
                cov = str(imgs[0].get("url", "")) if imgs and isinstance(imgs[0], dict) else ""
                alb_tracks_raw = ((alb.get("tracks") or {}).get("items")) or []
                alb_tracks: List[Dict[str, Any]] = []
                for tr in alb_tracks_raw:
                    tid = str(tr.get("id") or "").strip()
                    if not tid:
                        continue
                    t_art = ", ".join(a["name"] for a in (tr.get("artists") or []) if a.get("name")) or alb_artists
                    alb_tracks.append(
                        self.build_track_payload(
                            track_id=tid,
                            title=str(tr.get("name") or "Track"),
                            artist=t_art,
                            album=aname,
                            duration_ms=int(tr.get("duration_ms") or 0),
                            cover_url=cov,
                        )
                    )
                playlists.append({
                    "id": f"sp_album_{aid}",
                    "remote_id": aid,
                    "title": f"💿 {aname} — {alb_artists}",
                    "author": alb_artists,
                    "cover_url": cov,
                    "cover_path": "",
                    "service": "Spotify",
                    "tracks": alb_tracks,
                })
                saved_albums_count += 1
            if progress_cb:
                progress_cb(
                    f"Синхронизация сохранённых альбомов Spotify ({saved_albums_count})...",
                    saved_albums_count,
                    saved_albums_count,
                )
            if not alb_page.get("next"):
                break
            alb_offset += len(alb_items)

        return {
            "liked_tracks": liked_tracks,
            "playlists": playlists,
            "albums_count": saved_albums_count,
            "retryable_playlists": retryable_playlists,
        }
