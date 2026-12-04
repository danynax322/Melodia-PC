import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "python_services"))
from download_tags import write_download_tags


class DownloadTagsTests(unittest.TestCase):
    def test_retains_audio_and_unrelated_frames_when_retagging(self):
        audio = b"\xff\xfb\x90\x64" + b"\0" * 100
        artwork = b"\xff\xd8example jpeg\xff\xd9"
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "download.part"
            cover = Path(directory) / "cover.jpg"
            cover.write_bytes(artwork)
            path.write_bytes(audio)
            self.assertTrue(write_download_tags(path, "Название", "Исполнитель", "Альбом", cover))
            self.assertTrue(write_download_tags(path, "Обновление", "Исполнитель", "Альбом"))
            output = path.read_bytes()
            self.assertTrue(output.startswith(b"ID3\x03"))
            self.assertTrue(output.endswith(audio))
            self.assertIn(artwork, output)
            self.assertIn("Обновление".encode("utf-16"), output)
            self.assertNotIn("Название".encode("utf-16"), output)

    def test_leaves_unknown_id3_layout_untouched(self):
        data = b"ID3\x03\0\x80\0\0\0\0" + b"\xff\xfb\x90\x64"
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "download.part"
            path.write_bytes(data)
            self.assertFalse(write_download_tags(path, "Title", "Artist", "Album"))
            self.assertEqual(path.read_bytes(), data)
