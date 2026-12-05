import sys
import tempfile
import unittest
from pathlib import Path
from threading import Lock
from types import SimpleNamespace
from unittest.mock import Mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "python_services"))

from music_catalog import MusicCatalog
from music_services import ServiceManager
from spotify_library_manager import SpotifyLibraryManager


SPOTIFY_ID = "4cOdK2wGLETKBW3PvgPWqT"


class LibraryRecordingTests(unittest.TestCase):
    def setUp(self):
        self.service = ServiceManager.__new__(ServiceManager)
        self.spotify = dict(service="Spotify", track_id=SPOTIFY_ID, title="Example",
                            artist="First Artist & Second Artist", duration_ms=180100, isrc="USABC2612345")
        self.yandex = dict(self.spotify, service="Yandex", track_id="ym_1234", title="Example!",
                           duration_ms=180550, isrc="US-ABC-26-12345")

    def test_merge_preserves_both_routes_and_input(self):
        track, = self.service._merge_library_recordings([self.yandex, self.spotify])
        self.assertEqual(track["sources"]["Spotify"]["track_id"], SPOTIFY_ID)
        self.assertEqual(track["sources"]["Yandex"]["url"], "ym_track://1234")
        self.assertNotIn("sources", self.yandex)
        self.assertNotIn("sources", self.spotify)

    def test_versions_and_ambiguous_candidates_stay_separate(self):
        for variant in (
            dict(self.yandex, version="Live"),
            dict(self.yandex, isrc="USABC2612346"),
            dict(self.yandex, artist="First Artist"),
            dict(self.yandex, duration_ms=193000),
            dict(self.yandex, isrc="", album="Example (Remastered)"),
            dict(self.yandex, isrc="", duration_ms=0),
        ):
            with self.subTest(variant=variant):
                self.assertEqual(len(self.service._merge_library_recordings([variant, self.spotify])), 2)
        duplicate = dict(self.yandex, track_id="ym_5678")
        self.assertEqual(len(self.service._merge_library_recordings([self.yandex, duplicate, self.spotify])), 3)

    def test_toggles_exact_source_without_removing_other_originals(self):
        service = self.service
        service._lock = Lock()
        service._invalidate_tab_cache = Mock()
        service._save_cloud_cache = Mock(return_value=True)
        service._sync_cloud_like_async = Mock()
        variant = dict(self.spotify, track_id="0123456789012345678901", isrc="OTHER")
        service.ym_liked_tracks = [self.yandex]
        legacy = dict(self.spotify, track_id="sp_" + SPOTIFY_ID)
        service.sp_liked_tracks = [legacy, variant]
        service._rebuild_like_indexes_locked()
        track, = service._merge_library_recordings([self.yandex, self.spotify])
        result = service.toggle_like(track, "Spotify")
        self.assertEqual(service.sp_liked_tracks, [variant])
        self.assertEqual(service.ym_liked_tracks, [self.yandex])
        self.assertTrue(result["liked_ym"])
        self.assertFalse(result["liked_sp"])
        service._sync_cloud_like_async.assert_called_once_with(legacy, "Spotify", False)

    def test_yandex_sync_refreshes_empty_remote_library_and_keeps_offline_entries(self):
        service = self.service
        service._lock = Lock()
        service._ym_auth_lock = Lock()
        service._sync_in_progress = False
        service._add_log = Mock()
        service._invalidate_tab_cache = Mock()
        service._save_cloud_cache = Mock(return_value=True)
        service.ym_client = Mock()
        service.ym_client.users_likes_tracks.return_value = SimpleNamespace(tracks=[])
        service.ym_client.users_playlists_list.return_value = []
        imported = dict(self.spotify, service="Yandex", origin_service="Spotify")
        service.ym_liked_tracks = [self.yandex, imported]
        service.sp_liked_tracks = [self.spotify]
        service.ym_playlists = [{"id": "ym_kind_7"}]

        self.assertTrue(service.sync_yandex_library()["ok"])
        self.assertEqual(service.ym_liked_tracks, [imported])
        self.assertEqual(service.ym_playlists, [])
        self.assertEqual(service.sp_liked_tracks, [self.spotify])

    def test_loads_1527_yandex_likes_and_preserves_a_complete_snapshot(self):
        service = self.service
        service._lock = Lock()
        service._ym_auth_lock = Lock()
        service._cloud_cache_write_lock = Lock()
        service._add_log = Mock()
        service._invalidate_tab_cache = Mock()
        service._backup_file_to_appdata = Mock()
        service.ym_client = Mock()
        service.ym_playlists = []
        service.sp_playlists = []
        service.ym_liked_tracks = []
        service.sp_liked_tracks = []
        entries = [SimpleNamespace(id=n, album_id=1) for n in range(1, 1528)]
        service.ym_client.users_likes_tracks.return_value = SimpleNamespace(tracks=entries + [entries[-1]])
        service.ym_client.users_playlists_list.return_value = []
        service.ym_client.tracks.side_effect = lambda ids, timeout: ids
        service._parse_ym_track_objects = lambda ids: [
            dict(track_id="ym_" + i.split(":")[0], title="Recording", artist="Artist", service="Yandex")
            for i in ids
        ]
        with tempfile.TemporaryDirectory() as output:
            service.CLOUD_CACHE_PATH = str(Path(output) / "cloud_sync_cache.json")
            progress = Mock()
            self.assertTrue(service.sync_yandex_library(progress)["ok"])
            self.assertEqual(len(service.ym_liked_tracks), 1527)
            progress.assert_called_with(1527, 1527)
            self.assertEqual(service.ym_client.tracks.call_count, 16)
            saved = Path(service.CLOUD_CACHE_PATH).read_bytes()
            service.ym_client.tracks.side_effect = TimeoutError
            self.assertFalse(service.sync_yandex_library()["ok"])
            self.assertEqual(Path(service.CLOUD_CACHE_PATH).read_bytes(), saved)
            self.assertEqual(len(service.ym_liked_tracks), 1527)

    def test_spotify_sync_retains_ids_and_metadata_for_likes_and_playlist_items(self):
        service = self.service
        service._lock = Lock()
        service._sp_sync_in_progress = False
        service._add_log = Mock()
        service._invalidate_tab_cache = Mock()
        service._save_cloud_cache = Mock(return_value=True)
        service.spotify_library = SpotifyLibraryManager(None, service._add_log)
        service.sp_client = Mock()
        service.ym_liked_tracks = [self.yandex]
        service.sp_liked_tracks = []
        service.sp_playlists = [{"id": "sp_custom_local"}]
        recording = {"id": SPOTIFY_ID, "name": "Example", "type": "track",
                     "artists": [{"name": "First Artist & Second Artist"}], "duration_ms": 180100,
                     "external_ids": {"isrc": "USABC2612345"}}
        service.sp_client.current_user_saved_tracks.return_value = {"items": [{"track": recording}]}
        service.sp_client.current_user_playlists.return_value = {"items": [{"id": "p1", "name": "Playlist"}]}
        service.sp_client.current_user_saved_albums.return_value = {"items": []}
        service.sp_client.playlist_items.return_value = {"items": [{"item": recording}]}

        self.assertTrue(service.sync_spotify_library_full()["ok"])
        self.assertEqual(service.sp_liked_tracks[0]["isrc"], "USABC2612345")
        self.assertEqual(service.sp_playlists[0]["tracks"][0]["spotify_uri"], f"spotify:track:{SPOTIFY_ID}")
        self.assertEqual(service.sp_playlists[1]["id"], "sp_custom_local")


class CatalogTests(unittest.TestCase):
    def setUp(self):
        self.spotify = Mock()
        self.yandex = Mock()
        self.service = Mock()
        self.service.spotify_catalog_client.return_value = self.spotify
        self.service.spotify_library = SpotifyLibraryManager(None, lambda _: None)
        self.service.ym_client = self.yandex
        self.catalog = MusicCatalog(self.service)

    def test_artist_lookup_uses_exact_id_and_cache(self):
        selected = {"id": "a1", "name": "Same Name", "images": [{"url": "https://i.scdn.co/selected"}]}

        self.spotify.artist.return_value = selected
        self.spotify.artist_albums.return_value = {"items": [{"id": "album1", "name": "Release"}]}
        track = {"id": SPOTIFY_ID, "name": "Track", "artists": [selected], "duration_ms": 180000}
        self.spotify.search.side_effect = [
            {"artists": {"items": [selected, dict(selected, id="a2")]}},
            {"tracks": {"items": [track, dict(track, artists=[{"id": "a2"}])]}}
        ]
        results = self.catalog.search("Same Name", "Spotify", "artist")
        card = self.catalog.open(results["items"][0])
        self.assertEqual(card["entity"]["id"], "a1")
        self.assertEqual(card["entity"]["cover_url"], "https://i.scdn.co/selected")
        self.assertEqual([a["id"] for a in card["albums"]], ["album1"])
        self.assertEqual([t["spotify_uri"] for t in card["tracks"]], [f"spotify:track:{SPOTIFY_ID}"])
        self.assertEqual(self.catalog.open(results["items"][0]), card)
        self.spotify.artist.assert_called_once_with("a1")

    def test_artist_uses_recording_album_art_and_public_thumbnails(self):
        artist = {"id": "artist-without-cover", "name": "Artist"}
        albums = [{"id": "matching-album", "name": "Matching"},
                  {"id": "other-album", "name": "Other"}]
        primary = "https://i.scdn.co/image/matching"
        self.spotify.artist.return_value = artist
        self.spotify.artist_albums.return_value = {"items": albums}
        self.spotify.search.return_value = {"tracks": {"items": [
            {"id": SPOTIFY_ID, "artists": [artist], "album": dict(albums[0], images=[{"url": primary}])}
        ]}}
        self.service.spotify_library.public_thumbnail = Mock(side_effect=[
            "https://i.scdn.co/image/artist", "https://i.scdn.co/image/other"
        ])

        card = self.catalog.open({"id": artist["id"], "source": "Spotify", "kind": "artist"})

        self.assertEqual(card["entity"]["cover_url"], "https://i.scdn.co/image/artist")
        self.assertEqual([album["cover_url"] for album in card["albums"]],
                         [primary, "https://i.scdn.co/image/other"])
        self.assertEqual(card["tracks"][0]["cover_url"], primary)
        self.assertEqual(self.service.spotify_library.public_thumbnail.call_count, 2)

    def test_restricted_spotify_playlist_is_not_retried_or_scraped(self):
        item = {"id": "p1", "source": "Spotify", "kind": "playlist"}
        self.spotify.playlist.return_value = {"id": "p1", "name": "Unavailable"}
        forbidden = RuntimeError("Forbidden")
        forbidden.http_status = 403
        self.spotify.playlist_items.side_effect = forbidden
        result = self.catalog.open(item)
        self.assertEqual(result["tracks"], [])
        self.assertIn("p1", self.service.spotify_library.unavailable_playlists)
        self.assertEqual(self.catalog.open(item), result)
        self.spotify.playlist_items.assert_called_once()

    def test_album_artist_match_excludes_unrelated_provider_results(self):
        albums = [{"id": "unrelated", "name": "Kino Songs", "artists": [{"name": "Other"}]},
                  {"id": "artist-album", "name": "Album", "artists": [{"name": "Kino"}]},
                  {"id": "other", "name": "Unrelated", "artists": [{"name": "Different"}]}]
        self.spotify.search.return_value = {"albums": {"items": albums}}
        result = self.catalog.search("Kino", "Spotify", "album")
        self.assertEqual([item["id"] for item in result["items"]], ["artist-album"])

    def test_playlist_uses_accessible_items_when_metadata_is_unavailable(self):
        entry = {"id": SPOTIFY_ID, "name": "Track", "type": "track"}
        self.spotify.playlist.side_effect = RuntimeError("Unavailable metadata")
        self.spotify.playlist_items.return_value = {"items": [
            {"item": entry}, {"item": dict(entry, is_playable=False)},
            {"item": dict(entry, type="episode")}, {"item": entry}]}
        result = self.catalog.open({"id": "p1", "source": "Spotify", "kind": "playlist", "title": "Shared"})
        self.assertEqual([t["spotify_uri"] for t in result["tracks"]], [f"spotify:track:{SPOTIFY_ID}"] * 2)

    def test_yandex_profile_does_not_use_an_artist_with_the_same_name(self):
        cover = SimpleNamespace(uri="avatars.yandex.net/id/%%")
        selected = SimpleNamespace(id=12, name="Same Name", cover=cover, popular_tracks=[])
        other = SimpleNamespace(id=13, name="Same Name", cover=None)
        self.yandex.search.return_value = SimpleNamespace(artists=SimpleNamespace(results=[selected]))
        self.yandex.artists.return_value = [other, selected]
        self.yandex.artists_tracks.return_value = SimpleNamespace(tracks=[])
        self.yandex.artists_direct_albums.return_value = SimpleNamespace(albums=[])
        self.service._parse_ym_track_objects.return_value = []
        result = self.catalog.open(self.catalog.search("Same Name", "Yandex", "artist")["items"][0])
        self.assertEqual(result["entity"]["id"], "12")
        self.assertEqual(result["entity"]["cover_url"], "https://avatars.yandex.net/id/200x200")
        self.yandex.artists_tracks.assert_called_once_with("12", page_size=20)
        self.yandex.artists_direct_albums.assert_called_once_with("12", page_size=20)


if __name__ == "__main__":
    unittest.main()
