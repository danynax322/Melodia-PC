"""Catalog search and identity-based browsing for the connected providers."""

from concurrent.futures import ThreadPoolExecutor
from threading import Lock
from time import monotonic
import re
import unicodedata


def _names(artists):
    return ", ".join(a.name for a in artists or [] if a.name)


def _spotify_image(item):
    return next((image["url"] for image in item.get("images") or [] if image and image.get("url")), "")


def _search_words(value):
    value = unicodedata.normalize("NFKC", value).casefold().replace("ё", "е")
    return " ".join(re.findall(r"[^\W_]+", value))


def _yandex_image(item):
    cover = getattr(item, "cover", None)
    uri = getattr(item, "cover_uri", None) or getattr(cover, "uri", None) or getattr(item, "og_image", None)
    if not uri:
        return ""
    uri = uri.removeprefix("http://").removeprefix("https://").removeprefix("//")
    return ("https://" + uri).replace("%%", "200x200")


class MusicCatalog:
    def __init__(self, service):
        self.service = service
        self.cache = {}
        self.lock = Lock()

    def _cached(self, key, fetch):
        now = monotonic()
        with self.lock:
            entry = self.cache.get(key)
            if entry and now - entry[0] < 300:
                return entry[1]
        value = fetch()
        if value.get("cacheable", True):
            with self.lock:
                if len(self.cache) >= 64:
                    self.cache.pop(next(iter(self.cache)))
                self.cache[key] = (monotonic(), value)
        return value

    def search(self, query, scope, kind):
        if kind not in ("artist", "album", "playlist") or not query.strip():
            return {"items": [], "message": ""}
        query = query.strip()
        key = query if ":" in query or "/" in query else query.casefold()
        result = self._cached(("search", scope, kind, key), lambda: self._search(query, scope, kind))
        if kind == "playlist":
            denied = self.service.spotify_library.unavailable_playlists
            return dict(result, items=[item for item in result["items"]
                                       if item["source"] != "Spotify" or item["id"] not in denied])
        return result

    def _search(self, query, scope, kind):
        providers = [p for p in ("Spotify", "Yandex") if scope in ("All", p)]
        if not providers:
            return {"items": [], "message": "Для локальных файлов доступен поиск по трекам"}
        items, errors = [], []
        with ThreadPoolExecutor(max_workers=2) as pool:
            jobs = {p: pool.submit(self._search_provider, p, query, kind) for p in providers}
            for provider, job in jobs.items():
                try:
                    items.extend(job.result())
                except RuntimeError as err:
                    errors.append(str(err))
                except Exception:
                    errors.append(f"{provider} временно не вернул результаты")
        if kind == "album" and not any(marker in query for marker in (":", "/")):
            items = self._rank_albums(items, query)
        return {"items": items, "message": " · ".join(errors), "cacheable": not errors}

    @staticmethod
    def _rank_albums(items, query):
        needle = _search_words(query)
        if not needle:
            return items
        scored = []
        seen = set()
        for item in items:
            key = (item["source"], item["id"])
            if key in seen:
                continue
            seen.add(key)
            artists = [_search_words(name) for name in item.get("artists", [])]
            title = _search_words(item["title"])
            if needle in artists:
                score = 5
            elif title == needle:
                score = 4
            elif any(f" {needle} " in f" {artist} " for artist in artists):
                score = 3
            elif set(needle.split()) <= set((" ".join(artists) + " " + title).split()):
                score = 2
            elif needle in title or any(needle in artist for artist in artists):
                score = 1
            else:
                continue
            scored.append((score, item))
        exact_artist = any(score == 5 for score, _ in scored)
        return [item for score, item in sorted(scored, key=lambda pair: -pair[0]) if not exact_artist or score >= 3]

    def _search_provider(self, source, query, kind):
        if source == "Spotify":
            client = self.service.spotify_catalog_client()
            library = self.service.spotify_library
            direct = library.extract_spotify_id(query, kind)
            if client is None:
                if kind == "artist":
                    if direct and "artist" in query.lower():
                        artist = library.public_artist(direct)
                        if artist:
                            return [self._spotify_item(artist, kind)]
                    raise RuntimeError("Для поиска исполнителей Spotify подключите Spotify Web API")
                collection = {"album": self.service.spotify_library.import_public_album_by_link,
                              "playlist": self.service.spotify_library.import_public_playlist_by_link}[kind]
                tid = self.service.spotify_library.extract_spotify_id(query, kind)
                if tid and (kind in query.lower() or len(query.strip()) == 22):
                    item = collection(tid)
                    if item:
                        return [{"id": tid, "source": source, "kind": kind, "title": item["title"],
                                 "subtitle": item.get("author", ""), "cover_url": item.get("cover_url", "")}]
                raise RuntimeError("Для поиска по каталогу Spotify подключите Spotify Web API")
            if direct and kind in query.lower():
                result = [getattr(client, kind)(direct)]
            else:
                result = client.search(q=query, type=kind, limit=10).get(kind + "s", {}).get("items", [])
            return [self._spotify_item(item, kind) for item in result
                    if item and item.get("id") and item["id"] not in library.unavailable_playlists]

        client = self.service.ym_client or self.service.ym_anon_client
        if client is None:
            raise RuntimeError("Каталог Яндекс Музыки недоступен")
        result = client.search(query, type_=kind)
        bucket = getattr(result, kind + "s", None)
        return [self._yandex_item(item, kind) for item in (getattr(bucket, "results", None) or [])[:20]
                if getattr(item, "kind" if kind == "playlist" else "id", None) is not None]

    @staticmethod
    def _spotify_item(item, kind):
        subtitle = ", ".join(a["name"] for a in item.get("artists") or [] if a.get("name"))
        if kind == "playlist":
            subtitle = (item.get("owner") or {}).get("display_name") or ""
        return {"id": item["id"], "source": "Spotify", "kind": kind,
                "title": item.get("name") or "", "subtitle": subtitle, "cover_url": _spotify_image(item),
                "artists": [a["name"] for a in item.get("artists") or [] if a.get("name")]}

    @staticmethod
    def _yandex_item(item, kind):
        subtitle = _names(getattr(item, "artists", []))
        if kind == "playlist":
            subtitle = getattr(item.owner, "name", None) or getattr(item.owner, "login", None) or ""
        description = getattr(item, "description", None)
        bio = (getattr(item, "hand_made_description", None) or getattr(description, "text", None)) if kind == "artist" else None
        return {"id": str(item.kind if kind == "playlist" else item.id), "source": "Yandex", "kind": kind,
                "owner": str((item.uid or getattr(item.owner, "uid", None)) or "") if kind == "playlist" else "",
                "title": (item.name if kind == "artist" else item.title) or "",
                "subtitle": subtitle, "cover_url": _yandex_image(item), "bio": bio or "",
                "artists": [a.name for a in getattr(item, "artists", []) or [] if a.name]}

    def open(self, entity):
        key = ("entity", entity["source"], entity["kind"], entity["id"], entity.get("owner"))
        return self._cached(key, lambda: self._open(entity))

    def _open(self, entity):
        try:
            if entity["source"] == "Spotify":
                result = self._open_spotify(entity)
            else:
                result = self._open_yandex(entity)
        except Exception:
            return dict(entity=entity, tracks=[], albums=[], message="Не удалось загрузить страницу",
                        cacheable=False)
        return result

    def _open_spotify(self, entity):
        tid, kind = entity["id"], entity["kind"]
        client = self.service.spotify_catalog_client()
        library = self.service.spotify_library
        if kind == "artist":
            if client is None:
                artist = library.public_artist(tid)
                return dict(entity=self._spotify_item(artist, kind) if artist else entity,
                            tracks=[], albums=[],
                            message="Для списка треков и альбомов подключите Spotify Web API.",
                            cacheable=False)
            with ThreadPoolExecutor(max_workers=2) as pool:
                artist_job = pool.submit(client.artist, tid)
                albums_job = pool.submit(client.artist_albums, tid, limit=10)
                artist = artist_job.result()
                if artist.get("id") != tid:
                    raise ValueError("Spotify returned a different artist")
                message = ""
                try:
                    albums = [self._spotify_item(album, "album") for album in albums_job.result()["items"]]
                except Exception:
                    albums = []
                    message = "Spotify не вернул альбомы исполнителя."
                try:
                    result = client.search(q=f'artist:"{artist["name"]}"', type="track", limit=10)
                    raw_tracks = (result.get("tracks") or {}).get("items", [])
                except Exception:
                    raw_tracks = []
                    message = "Часть каталога Spotify временно недоступна."
            tracks = [library.web_track_payload(t) for t in raw_tracks
                      if t.get("id") and any(a.get("id") == tid for a in t.get("artists") or [])]
            profile = self._spotify_item(artist, kind)
            if not profile["cover_url"]:
                profile["cover_url"] = entity.get("cover_url") or library.public_thumbnail(tid, "artist")
            track_covers = {track["album_id"]: track["cover_url"] for track in tracks
                            if track.get("album_id") and track.get("cover_url")}
            for album in albums:
                if not album["cover_url"]:
                    album["cover_url"] = track_covers.get(album["id"], "")
            missing = [album for album in albums if not album["cover_url"]][:6]
            if missing:
                with ThreadPoolExecutor(max_workers=3) as pool:
                    jobs = [pool.submit(library.public_thumbnail, album["id"], "album") for album in missing]
                    for album, job in zip(missing, jobs):
                        album["cover_url"] = job.result()
            album_covers = {album["id"]: album["cover_url"] for album in albums if album["cover_url"]}
            for track in tracks:
                if not track["cover_url"]:
                    track["cover_url"] = album_covers.get(track["album_id"], "")
            return dict(entity=profile, tracks=tracks, albums=albums, message=message, cacheable=not message)

        collection = None
        if client is not None:
            try:
                if kind == "album":
                    album = client.album(tid)
                    tracks = (album.get("tracks") or {}).get("items", [])
                    collection = (album, [library.web_track_payload(track, album) for track in tracks if track.get("id")])
                else:
                    try:
                        playlist = client.playlist(tid)
                    except Exception:
                        playlist = None
                    metadata = playlist or {}
                    tracks = library.fetch_all_oauth_playlist_tracks(
                        client, tid, metadata.get("name") or entity.get("title", "Spotify"),
                        _spotify_image(metadata) or entity.get("cover_url", ""))
                    return dict(entity=self._spotify_item(playlist, kind) if playlist else entity,
                                tracks=tracks, albums=[], message="")
            except Exception as error:
                if kind == "playlist":
                    if getattr(error, "http_status", None) in (403, 404):
                        library.unavailable_playlists.add(tid)
                    return dict(entity=entity, tracks=[], albums=[],
                                message="Spotify не предоставил доступ к трекам плейлиста.",
                                cacheable=tid in library.unavailable_playlists)
        if collection:
            item, tracks = collection
            return dict(entity=self._spotify_item(item, kind), tracks=tracks, albums=[], message="")
        found = (library.import_public_album_by_link(tid) if kind == "album"
                 else library.import_public_playlist_by_link(tid))
        if not found:
            raise RuntimeError("Коллекция Spotify недоступна")
        return dict(entity=entity, tracks=found.get("tracks", []), albums=[], message="")

    def _open_yandex(self, entity):
        client = self.service.ym_client or self.service.ym_anon_client
        tid, kind = entity["id"], entity["kind"]
        if client is None:
            raise RuntimeError("Каталог Яндекс Музыки недоступен")
        albums = []
        if kind == "artist":
            with ThreadPoolExecutor(max_workers=3) as pool:
                artist_job = pool.submit(client.artists, tid)
                tracks_job = pool.submit(client.artists_tracks, tid, page_size=20)
                albums_job = pool.submit(client.artists_direct_albums, tid, page_size=20)
                artist = next(a for a in artist_job.result() if str(a.id) == tid)
                tracks = getattr(tracks_job.result(), "tracks", None) or artist.popular_tracks or []
                albums = [self._yandex_item(a, "album") for a in getattr(albums_job.result(), "albums", []) or []]
                entity = self._yandex_item(artist, kind)
        elif kind == "album":
            album = client.albums_with_tracks(tid)
            tracks = [track for volume in album.volumes or [] for track in volume]
        else:
            collection = client.users_playlists(tid, entity.get("owner") or None)
            rows = collection.tracks or []
            tracks = [row.track for row in rows if row.track is not None]
            missing = [f"{t.id}:{t.album_id}" if t.album_id else str(t.id) for t in rows if t.track is None]
            if missing:
                # Restore service order if some playlist entries were returned as lightweight IDs.
                by_id = {str(t.id): t for t in tracks + client.tracks(missing) if t is not None}
                tracks = [by_id.get(str(row.id)) for row in rows]
        return dict(entity=entity, tracks=self.service._parse_ym_track_objects(tracks), albums=albums, message="")
