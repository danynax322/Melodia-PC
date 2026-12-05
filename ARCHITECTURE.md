# Melodia 0.52 — Архитектура гибридного аудиоплеера (Windows 11 x64)

## 1. Разделение ответственности подсистем
Melodia 0.52 объединяет четыре слоя без блокировки GUI-потока:

1. **C++20 / Qt 6 UI & Orchestrator (`src/MainWindow.*`, `src/SettingsDialog.*`, `src/TrackRowWidget.h`, `src/PlaylistsViewWidget.h`)**
   - Безрамочное окно Windows 11 DWM с ленивой пагинацией списков (по 70 карточек), кэшем вкладок (`m_tabTrackCache`), единой очередью воспроизведения (`m_playQueue`) и нижней панелью управления транспортом.

2. **Spotify Playback Adapter & Web Playback SDK Host (`src/PlaybackManager.*`, `src/SpotifyPlaybackPlugin.*`, `src/SpotifyWebSdkHost.*`, `assets/web/spotify_sdk_host.html`)**
   - По умолчанию `SpotifyWebSdkHost` всегда загружает `http://127.0.0.1:<port>/spotify_sdk_host.html?engine=qtwebengine` внутри встроенного `QWebEngineView` и выполняет полную диагностику окружения (User-Agent, версия Chromium, пошаговый тест `requestMediaKeySystemAccess('com.widevine.alpha', ...)`, перехват всех уровней `javaScriptConsoleMessage` и событий `Spotify.Player`).
   - Опциональный запасной контур (`services.allow_external_browser_sdk_fallback`, по умолчанию `false`) запускает внешний установленный браузер (`msedge.exe` / `chrome.exe`) только если пользователь явно включил эту опцию в `config/settings.json` и `QWebEngineView` вернул ошибку инициализации EME/Widevine.
   - Локальный HTTP-мост `LocalStreamProxy` (`127.0.0.1:<port>/sdk/*`) обеспечивает обмен `/sdk/config`, `/sdk/event` и `/sdk/commands` и позволяет открыть `/spotify_sdk_host.html?diag=1` для ручной диагностики.

3. **Нативный аудиодвижок Rust (`rust_audio_engine/src/lib.rs`, FFI `src/RustAudioBridge.h`)**
   - Потоковое воспроизведение Яндекс Музыки и локальных аудиофайлов (`StreamRingBuffer` + `PcmRingBuffer`), поканальный 10-полосный Biquad Peaking EQ (`StereoTenBandEq`, 31.25 Гц – 16 кГц) и БПФ (`rustfft`).

4. **Python Service Layer (`python_services/*`, `pybind11`)**
   - `SpotifyLibraryManager` (`spotify_library_manager.py`): поиск через Spotify Web API / Open Spotify, пагинированная синхронизация избранных треков, плейлистов и альбомов (`sync_full_library`), REST-методы `/v1/me/player/*` и 4-этапная активация `device_id`.
   - `ServiceManager` (`music_services.py`): OAuth 2.0 (Authorization Code + PKCE) с резервированием в `%APPDATA%\Melodia\config`, локальный HTTP-сервер `LocalStreamProxy`, «Волна Melodia», `LibraryTransferManager`, `GitHubGistSync` и Discord RPC.
