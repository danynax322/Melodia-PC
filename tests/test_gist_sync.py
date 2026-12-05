import json
import sys
import tempfile
import threading
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "python_services"))

from gist_sync import GitHubGistSync
from music_services import ServiceManager


class GitHubGistSyncTests(unittest.TestCase):
    def test_import_playlist_and_add_track_persist_without_self_deadlock(self):
        manager = ServiceManager.__new__(ServiceManager)
        manager._lock = threading.Lock()
        manager._cloud_cache_write_lock = threading.Lock()
        manager._tab_cache = {"tab::Spotify": ([], 0)}
        manager.ym_playlists = []
        manager.sp_playlists = []
        manager.ym_liked_tracks = []
        manager.sp_liked_tracks = []
        manager._backup_file_to_appdata = Mock()
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "cloud_sync_cache.json"
            manager.CLOUD_CACHE_PATH = str(path)

            def update_playlist():
                manager.save_custom_spotify_playlist({"id": "test", "title": "Test"})
                manager.add_track_to_playlist({"title": "Track", "track_id": "track"}, "Spotify", "test")

            worker = threading.Thread(target=update_playlist, daemon=True)
            worker.start()
            worker.join(timeout=2)
            self.assertFalse(worker.is_alive(), "Playlist update blocked on the library lock")
            snapshot = json.loads(path.read_text())
            self.assertEqual(snapshot["sp_playlists"][0]["tracks"][0]["track_id"], "track")
            self.assertEqual(manager._tab_cache, {})
            self.assertEqual(list(path.parent.glob("*.tmp")), [])

    @patch("gist_sync.requests.post")
    def test_upload_excludes_credentials_and_keeps_user_data(self, post):
        post.return_value = Mock(status_code=201, json=lambda: {"id": "test-gist"})
        settings = {
            "appearance": {"theme": "dark"},
            "services": {"yandex_token": "local-ym", "spotify_client_secret": "local-sp"},
            "integrations": {"github_token": "local-gh", "github_gist_id": "test-gist"},
        }
        payload = {"settings": settings, "sp_liked_tracks": [{"track_id": "track"}]}

        self.assertTrue(GitHubGistSync.upload_profile("local-gh", "", payload)["ok"])

        request = post.call_args.kwargs
        self.assertEqual(request["headers"]["Authorization"], "Bearer local-gh")
        document = json.loads(request["json"]["files"][GitHubGistSync.GIST_FILENAME]["content"])
        self.assertEqual(document["settings"]["services"], {})
        self.assertEqual(document["settings"]["appearance"], {"theme": "dark"})
        self.assertEqual(document["settings"]["integrations"], {"github_gist_id": "test-gist"})
        self.assertEqual(document["sp_liked_tracks"], [{"track_id": "track"}])
        self.assertEqual(settings["services"]["yandex_token"], "local-ym")

    def test_profile_removes_machine_local_paths_and_signed_urls(self):
        source = {
            "appearance": {"wallpaper_path": "/tmp/melodia-fixture/wallpaper.png"},
            "integrations": {"user_avatar_path": r"C:\Users\Example\avatar.png", "user_nickname": "Listener"},
            "tracks": [
                {"track_id": "ym_1", "url": "http://127.0.0.1:1234/stream/key", "cover_url": "https://cdn.example/cover.png"},
                {"track_id": "ym_2", "url": "ym_track://2", "cover_url": "https://cdn.example/cover.png?token=redacted"},
            ],
        }
        profile = GitHubGistSync._without_credentials(source)
        self.assertEqual(profile["appearance"], {})
        self.assertEqual(profile["integrations"], {"user_nickname": "Listener"})
        self.assertEqual(profile["tracks"], [{"track_id": "ym_1", "cover_url": "https://cdn.example/cover.png"},
                                              {"track_id": "ym_2", "url": "ym_track://2"}])

    @patch("gist_sync.requests.get")
    def test_restore_drops_legacy_credentials_and_keeps_bearer_on_github_api(self, get):
        raw_url = "https://gist.githubusercontent.com/user/gist/raw/profile"
        get.side_effect = [
            Mock(status_code=200, json=lambda: {
                "files": {GitHubGistSync.GIST_FILENAME: {"truncated": True, "raw_url": raw_url}}
            }),
            Mock(status_code=200, text=json.dumps({
                "settings": {"services": {"spotify_client_secret": "legacy", "direct_stream_resolver": True}}
            })),
        ]

        result = GitHubGistSync.download_profile("local-gh", "test-gist")

        self.assertTrue(result["ok"])
        self.assertEqual(result["data"]["settings"]["services"], {"direct_stream_resolver": True})
        self.assertEqual(get.call_args_list[0].kwargs["headers"]["Authorization"], "Bearer local-gh")
        get.assert_called_with(raw_url, timeout=GitHubGistSync.REQ_TIMEOUT)

    @patch("gist_sync.requests.get")
    def test_restore_rejects_non_gist_raw_url(self, get):
        get.return_value = Mock(status_code=200, json=lambda: {
            "files": {GitHubGistSync.GIST_FILENAME: {
                "truncated": True, "raw_url": "https://example.com/profile"
            }}
        })

        self.assertFalse(GitHubGistSync.download_profile("local-gh", "test-gist")["ok"])
        self.assertEqual(get.call_count, 1)

    def test_profile_includes_all_likes_and_keeps_backup_on_restore(self):
        manager = ServiceManager.__new__(ServiceManager)
        manager._lock = threading.Lock()
        manager.ym_playlists = []
        manager.sp_playlists = []
        manager.ym_liked_tracks = [{"track_id": "ym_1"}]
        manager.sp_liked_tracks = [{"track_id": f"sp_{number}"} for number in range(250)]
        manager._rebuild_like_indexes_locked = Mock()
        manager._invalidate_tab_cache = Mock()
        manager._save_cloud_cache = Mock()
        with patch.object(GitHubGistSync, "upload_profile") as upload:
            manager.sync_profile_to_gist("local-gh", "", {})
        profile = upload.call_args.args[2]
        self.assertEqual(len(profile["sp_liked_tracks"]), 250)
        self.assertEqual(profile["ym_liked_tracks"], [{"track_id": "ym_1"}])

        with tempfile.TemporaryDirectory() as cache_dir:
            manager.CLOUD_CACHE_PATH = str(Path(cache_dir) / "cloud_sync_cache.json")
            with patch.object(GitHubGistSync, "download_profile", return_value={
                "ok": True, "data": {"ym_liked_tracks": [], "sp_liked_tracks": [{"track_id": "sp_new"}]}
            }):
                result = manager.restore_profile_from_gist("local-gh", "test-gist")
            self.assertTrue(result["ok"])
            self.assertEqual(manager.ym_liked_tracks, [])
            self.assertEqual(manager.sp_liked_tracks, [{"track_id": "sp_new"}])
            backup, = Path(cache_dir).glob("cloud_sync_cache.before_gist.*.json")
            self.assertEqual(len(json.loads(backup.read_text())["sp_liked_tracks"]), 250)


if __name__ == "__main__":
    unittest.main()
