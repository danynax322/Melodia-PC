import os
import time


def setup(api):
    """
    Встроенный плагин Melodia v3.0:
    Ведёт журнал прослушанных треков в config/listening_history.log.
    """

    @api.on_track_started
    def log_played_track(track):
        os.makedirs("config", exist_ok=True)
        ts = time.strftime("%Y-%m-%d %H:%M:%S")
        artist = track.get("artist", "Unknown")
        title = track.get("title", "Unknown")
        service = track.get("service", "Melodia")
        with open("config/listening_history.log", "a", encoding="utf-8") as f:
            f.write(f"[{ts}] [{service}] {artist} — {title}\n")
