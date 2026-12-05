import csv
import io
import json
import os
import re
from concurrent.futures import ThreadPoolExecutor, as_completed
from typing import Any, Callable, Dict, List, Optional, Tuple


class LibraryTransferManager:
    """
    Массовый перенос любимых треков и плейлистов между Spotify и Яндекс Музыкой:
    - Импорт из избранного Spotify / Яндекс Музыки, публичной ссылки Spotify или файла (.txt / .csv / .json)
    - Автоматическое сопоставление по названию и исполнителю
    - Проверка совпадений и дубликатов до массового добавления
    - Повторный поиск для несовпавших композиций
    - Честное подтверждение результата записи через официальные API
    """

    def __init__(self, service_manager: Any, logger_cb: Callable[[str], None]):
        self._sm = service_manager
        self._log = logger_cb

    @staticmethod
    def _clean_for_retry(text: str) -> str:
        s = (text or "").strip()
        s = re.sub(r"\s*[\(\[][^)\]]*[\)\]]", "", s)
        s = re.sub(r"\s*-\s*(?:\d{4}\s*)?(?:remaster(?:ed)?|radio edit|single|live|acoustic|version).*$", "", s, flags=re.I)
        return re.sub(r"\s+", " ", s).strip()

    @staticmethod
    def _primary_artist(artist: str) -> str:
        parts = re.split(r"[,&/;]|(?:\s+feat\.?\s+)|(?:\s+ft\.?\s+)", artist or "", maxsplit=1, flags=re.I)
        return parts[0].strip()

    def parse_tracks_from_text_or_file(self, text_or_path: str) -> List[Dict[str, Any]]:
        raw_input = (text_or_path or "").strip()
        if not raw_input:
            return []

        content = raw_input
        if os.path.isfile(raw_input):
            try:
                with open(raw_input, "r", encoding="utf-8", errors="ignore") as f:
                    content = f.read()
            except Exception as e:
                self._log(f"[Transfer] Ошибка чтения файла '{raw_input}': {e}")
                return []

        tracks: List[Dict[str, Any]] = []

        # 1. JSON массив или экспорт Spotify (tracks / items)
        stripped = content.lstrip()
        if stripped.startswith(("[", "{")):
            try:
                parsed_json = json.loads(stripped)
                items = parsed_json if isinstance(parsed_json, list) else (
                    parsed_json.get("tracks") or parsed_json.get("items") or parsed_json.get("sp_liked_tracks") or []
                )
                for it in items:
                    if not isinstance(it, dict):
                        continue
                    tr = it.get("track") if isinstance(it.get("track"), dict) else it
                    title = str(tr.get("title") or tr.get("name") or "").strip()
                    artist = str(tr.get("artist") or tr.get("artistName") or "").strip()
                    if not artist and isinstance(tr.get("artists"), list):
                        artist = ", ".join(a.get("name", "") for a in tr["artists"] if isinstance(a, dict))
                    tid = str(tr.get("track_id") or tr.get("id") or tr.get("uri") or "").strip()
                    if title:
                        tracks.append({
                            "track_id": tid,
                            "title": title,
                            "artist": artist or "Unknown",
                            "service": "Spotify" if "spotify" in tid.lower() else "Imported",
                        })
                if tracks:
                    return tracks
            except Exception:
                pass

        # 2. CSV (колонки title/track и artist)
        first_line = content.splitlines()[0] if content.splitlines() else ""
        if "," in first_line and any(k in first_line.lower() for k in ("title", "track", "artist")):
            try:
                reader = csv.DictReader(io.StringIO(content))
                for row in reader:
                    low_row = {str(k).lower().strip(): str(v).strip() for k, v in row.items() if k}
                    title = low_row.get("title") or low_row.get("track") or low_row.get("track name") or ""
                    artist = low_row.get("artist") or low_row.get("artist name") or low_row.get("artists") or ""
                    uri = low_row.get("uri") or low_row.get("spotify_uri") or low_row.get("url") or ""
                    if title or uri:
                        tracks.append({
                            "track_id": uri,
                            "title": title or uri,
                            "artist": artist or "Unknown",
                            "service": "Spotify" if "spotify" in uri.lower() else "Imported",
                        })
                if tracks:
                    return tracks
            except Exception:
                pass

        # 3. Построчный разбор: ссылки Spotify / Яндекс Музыки или строки "Artist - Title"
        for line in content.splitlines():
            ln = line.strip()
            if not ln or ln.startswith("#"):
                continue

            sp_pl_id = self._sm.spotify_library.extract_spotify_id(ln, "playlist")
            if sp_pl_id:
                pl = self._sm.spotify_library.import_public_playlist_by_link(sp_pl_id)
                if pl and pl.get("tracks"):
                    tracks.extend(pl["tracks"])
                continue

            sp_alb_id = self._sm.spotify_library.extract_spotify_id(ln, "album")
            if sp_alb_id:
                alb = self._sm.spotify_library.import_public_album_by_link(sp_alb_id)
                if alb and alb.get("tracks"):
                    tracks.extend(alb["tracks"])
                continue

            sp_tr_id = self._sm.spotify_library.extract_spotify_id(ln, "track")
            if sp_tr_id:
                tr = self._sm.spotify_library.import_public_track_by_link(sp_tr_id)
                if tr:
                    tracks.append(tr)
                continue

            if " — " in ln:
                artist, title = ln.split(" — ", 1)
                tracks.append({"track_id": "", "artist": artist.strip(), "title": title.strip(), "service": "Imported"})
            elif " - " in ln:
                artist, title = ln.split(" - ", 1)
                tracks.append({"track_id": "", "artist": artist.strip(), "title": title.strip(), "service": "Imported"})
            else:
                tracks.append({"track_id": "", "artist": "", "title": ln, "service": "Imported"})

        return tracks

    def collect_source_tracks(self, source_mode: str, extra_input: str = "") -> List[Dict[str, Any]]:
        if source_mode == "spotify_liked":
            with self._sm._lock:
                items = list(self._sm.sp_liked_tracks)
                if not items:
                    for pl in self._sm.sp_playlists:
                        items.extend(pl.get("tracks") or [])
            return self._sm._deduplicate_tracks(items)

        if source_mode == "yandex_liked":
            with self._sm._lock:
                items = list(self._sm.ym_liked_tracks)
            return self._sm._deduplicate_tracks(items)

        if source_mode in ("spotify_url", "file_or_links"):
            parsed = self.parse_tracks_from_text_or_file(extra_input)
            return self._sm._deduplicate_tracks(parsed)

        return []

    def _find_best_match_in_yandex(self, src_track: Dict[str, Any], relaxed: bool = False) -> Optional[Dict[str, Any]]:
        artist = str(src_track.get("artist") or "").strip()
        title = str(src_track.get("title") or "").strip()
        if relaxed:
            artist = self._primary_artist(artist)
            title = self._clean_for_retry(title)
        query = f"{artist} {title}".strip() if artist and artist.lower() not in ("unknown", "spotify") else title
        if not query:
            return None

        client = self._sm.ym_client or self._sm.ym_anon_client
        if client is None:
            return None

        try:
            sr = client.search(query, type_="track")
            results = (sr.tracks.results if (sr and sr.tracks and sr.tracks.results) else [])[:6]
            for ym_tr in results:
                cand_art = ", ".join(a.name for a in ym_tr.artists) if getattr(ym_tr, "artists", None) else ""
                cand_tit = str(getattr(ym_tr, "title", ""))
                matched = False
                if artist and artist.lower() not in ("unknown", "spotify"):
                    matched = self._sm._is_artist_and_title_match(artist, title, cand_art, cand_tit)
                else:
                    matched = self._sm._is_track_match(title, cand_art, cand_tit)

                if matched:
                    cov_url = self._sm._extract_yandex_cover_url(ym_tr)
                    return self._sm._decorate_track(
                        {
                            "track_id": f"ym_{ym_tr.id}",
                            "artist": cand_art or artist,
                            "title": cand_tit or title,
                            "genre": "Yandex Music",
                            "url": f"ym_track://{ym_tr.id}",
                            "service": "Yandex",
                            "cover_url": cov_url,
                            "duration_ms": int(getattr(ym_tr, "duration_ms", 0) or 0),
                        },
                        allow_cover_download=False,
                    )
        except Exception as e:
            self._log(f"[Transfer->YM] Ошибка поиска '{query}': {e}")
        return None

    def _find_best_match_in_spotify(self, src_track: Dict[str, Any], relaxed: bool = False) -> Optional[Dict[str, Any]]:
        # Если у исходного трека уже есть реальный 22-символьный Spotify Track ID
        existing_sp_id = self._sm.spotify_library.extract_spotify_id(
            str(src_track.get("spotify_uri") or src_track.get("track_id") or src_track.get("url") or ""),
            "track",
        )
        if existing_sp_id:
            meta = self._sm.spotify_library.fetch_track_metadata_by_id(existing_sp_id)
            if meta:
                return self._sm._decorate_track(meta, allow_cover_download=False)

        artist = str(src_track.get("artist") or "").strip()
        title = str(src_track.get("title") or "").strip()
        if relaxed:
            artist = self._primary_artist(artist)
            title = self._clean_for_retry(title)
        query = f"{artist} {title}".strip() if artist and artist.lower() not in ("unknown", "yandex") else title
        if not query:
            return None

        candidates: List[Dict[str, Any]] = []
        if self._sm.sp_client is not None:
            try:
                res = self._sm.sp_client.search(q=query, type="track", limit=5)
                for tr in res.get("tracks", {}).get("items", []):
                    tid = str(tr.get("id") or "").strip()
                    if not tid:
                        continue
                    c_art = ", ".join(a["name"] for a in tr.get("artists", []))
                    c_tit = tr.get("name", "")
                    cov = self._sm._extract_spotify_cover_url(tr)
                    candidates.append(
                        self._sm.spotify_library.build_track_payload(
                            track_id=tid,
                            title=c_tit,
                            artist=c_art,
                            album=(tr.get("album") or {}).get("name", "Spotify"),
                            duration_ms=int(tr.get("duration_ms") or 0),
                            cover_url=cov,
                        )
                    )
            except Exception:
                pass

        if not candidates:
            with self._sm._lock:
                local_sp = list(self._sm.sp_liked_tracks)
                for pl in self._sm.sp_playlists:
                    local_sp.extend(pl.get("tracks") or [])
            candidates = self._sm.spotify_library.search_open_spotify_tracks(
                query, limit=6, local_spotify_pool=local_sp
            )

        for cand in candidates:
            c_art = str(cand.get("artist") or "")
            c_tit = str(cand.get("title") or "")
            if artist and artist.lower() not in ("unknown", "yandex"):
                if self._sm._is_artist_and_title_match(artist, title, c_art, c_tit):
                    return self._sm._decorate_track(cand, allow_cover_download=False)
            elif self._sm._is_track_match(title, c_art, c_tit):
                return self._sm._decorate_track(cand, allow_cover_download=False)

        return None

    def match_tracks(
        self,
        source_tracks: List[Dict[str, Any]],
        target_service: str,
        relaxed: bool = False,
    ) -> Dict[str, Any]:
        target_srv = "Yandex" if target_service == "Yandex" else "Spotify"
        matched: List[Dict[str, Any]] = []
        unmatched: List[Dict[str, Any]] = []
        already_exists_count = 0

        with self._sm._lock:
            target_ids = self._sm.ym_liked_ids if target_srv == "Yandex" else self._sm.sp_liked_ids
            target_sigs = self._sm.ym_liked_sigs if target_srv == "Yandex" else self._sm.sp_liked_sigs

        def _worker(idx: int, src: Dict[str, Any]) -> Tuple[int, Dict[str, Any], Optional[Dict[str, Any]]]:
            found = (
                self._find_best_match_in_yandex(src, relaxed=relaxed)
                if target_srv == "Yandex"
                else self._find_best_match_in_spotify(src, relaxed=relaxed)
            )
            return idx, src, found

        ordered_results: Dict[int, Tuple[Dict[str, Any], Optional[Dict[str, Any]]]] = {}
        with ThreadPoolExecutor(max_workers=4) as pool:
            futs = [pool.submit(_worker, i, tr) for i, tr in enumerate(source_tracks)]
            for fut in as_completed(futs):
                try:
                    idx, src, found = fut.result()
                    ordered_results[idx] = (src, found)
                except Exception:
                    pass

        for i in range(len(source_tracks)):
            if i not in ordered_results:
                unmatched.append(dict(source_tracks[i]))
                continue
            src, found = ordered_results[i]
            if found is None:
                unmatched.append(dict(src))
                continue

            tid = str(found.get("track_id") or "")
            sig = f"{str(found.get('artist', '')).lower()}::{str(found.get('title', '')).lower()}"
            exists = (tid in target_ids) or (sig in target_sigs)
            if exists:
                already_exists_count += 1

            matched.append({
                "source_track": dict(src),
                "target_track": dict(found),
                "already_exists": exists,
            })

        return {
            "ok": True,
            "target_service": target_srv,
            "total": len(source_tracks),
            "matched_count": len(matched),
            "already_exists_count": already_exists_count,
            "unmatched_count": len(unmatched),
            "matched": matched,
            "unmatched": unmatched,
        }

    def execute_batch_transfer(
        self,
        target_service: str,
        target_tracks: List[Dict[str, Any]],
        playlist_name: str = "",
    ) -> Dict[str, Any]:
        target_srv = "Yandex" if target_service == "Yandex" else "Spotify"
        if not target_tracks:
            return {
                "ok": False,
                "added_count": 0,
                "failed_count": 0,
                "message": "Нет выбранных композиций для переноса",
            }

        added_count = 0
        failed_count = 0
        clean_pl_name = (playlist_name or "").strip()

        if target_srv == "Yandex":
            if self._sm.ym_client is None:
                return {
                    "ok": False,
                    "added_count": 0,
                    "failed_count": len(target_tracks),
                    "message": "Требуется авторизация в Яндекс Музыке (укажите OAuth-токен в настройках)",
                }

            created_pl_kind = None
            if clean_pl_name:
                try:
                    pl_obj = self._sm.ym_client.users_playlists_create(clean_pl_name)
                    created_pl_kind = getattr(pl_obj, "kind", None)
                except Exception as e:
                    self._log(f"[Transfer->YM] Не удалось создать плейлист '{clean_pl_name}': {e}")

            for tr in target_tracks:
                raw_id = str(tr.get("track_id") or "").replace("ym_", "").strip()
                if not raw_id.isdigit():
                    failed_count += 1
                    continue
                try:
                    ok_like = bool(self._sm.ym_client.users_likes_tracks_add(raw_id))
                    if ok_like:
                        added_count += 1
                        with self._sm._lock:
                            if tr.get("track_id") not in self._sm.ym_liked_ids:
                                c = dict(tr, service="Yandex", liked_ym=True)
                                self._sm.ym_liked_tracks.insert(0, c)
                                self._sm._rebuild_like_indexes_locked()
                        if created_pl_kind is not None:
                            try:
                                full_pl = self._sm.ym_client.users_playlists(created_pl_kind)
                                rev = getattr(full_pl, "revision", 1)
                                self._sm.ym_client.users_playlists_insert_track(
                                    created_pl_kind, raw_id, album_id=None, revision=rev
                                )
                            except Exception:
                                pass
                    else:
                        failed_count += 1
                except Exception as e:
                    self._log(f"[Transfer->YM] Ошибка добавления трека {raw_id}: {e}")
                    failed_count += 1

            self._sm._invalidate_tab_cache()
            self._sm._save_cloud_cache()
            msg = f"Яндекс Музыка: подтверждено добавление {added_count} из {len(target_tracks)} треков"
            if failed_count > 0:
                msg += f" (ошибок/недоступно: {failed_count})"
            return {
                "ok": added_count > 0,
                "added_count": added_count,
                "failed_count": failed_count,
                "message": msg,
            }

        # target_srv == "Spotify"
        valid_sp_ids: List[str] = []
        valid_tracks: List[Dict[str, Any]] = []
        for tr in target_tracks:
            sp_id = self._sm.spotify_library.extract_spotify_id(
                str(tr.get("spotify_uri") or tr.get("track_id") or tr.get("url") or ""),
                "track",
            )
            if sp_id:
                valid_sp_ids.append(sp_id)
                valid_tracks.append(dict(tr, track_id=sp_id, spotify_uri=f"spotify:track:{sp_id}", service="Spotify", liked_sp=True))
            else:
                failed_count += 1

        cloud_ok = False
        if self._sm.sp_client is not None and valid_sp_ids:
            try:
                for start_i in range(0, len(valid_sp_ids), 50):
                    batch_ids = valid_sp_ids[start_i : start_i + 50]
                    self._sm.sp_client.current_user_saved_tracks_add(batch_ids)
                if clean_pl_name:
                    uid = self._sm.sp_client.current_user()["id"]
                    new_pl = self._sm.sp_client.user_playlist_create(uid, clean_pl_name)
                    for start_i in range(0, len(valid_sp_ids), 100):
                        self._sm.sp_client.playlist_add_items(new_pl["id"], valid_sp_ids[start_i : start_i + 100])
                cloud_ok = True
                added_count = len(valid_tracks)
            except Exception as e:
                self._log(f"[Transfer->SP] Ошибка облачного Spotify API: {e}")
                cloud_ok = False

        # Сохраняем подтверждённые треки с реальными spotify:track:<ID> в локальную библиотеку Melodia
        with self._sm._lock:
            for tr in reversed(valid_tracks):
                if tr["track_id"] not in self._sm.sp_liked_ids:
                    self._sm.sp_liked_tracks.insert(0, tr)
            self._sm._rebuild_like_indexes_locked()

        if clean_pl_name and valid_tracks:
            self._sm.save_custom_spotify_playlist({
                "id": f"sp_transfer_{abs(hash(clean_pl_name)) % 100000}",
                "title": clean_pl_name,
                "author": "Melodia Transfer",
                "tracks": valid_tracks,
            })

        self._sm._invalidate_tab_cache()
        self._sm._save_cloud_cache()

        if cloud_ok:
            msg = f"Spotify Cloud API: добавлено {added_count} из {len(target_tracks)} треков"
        else:
            added_count = len(valid_tracks)
            msg = (
                f"Сохранено в библиотеку Melodia (Spotify): {added_count} треков с реальными Spotify URI "
                f"(запись в облачный аккаунт Spotify требует OAuth-подключения)"
            )
        return {
            "ok": added_count > 0,
            "added_count": added_count,
            "failed_count": failed_count,
            "cloud_synced": cloud_ok,
            "message": msg,
        }
