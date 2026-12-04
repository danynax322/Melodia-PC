# Melodia 0.52 — Universal Playback Plugin API

## 1. Назначение и архитектура
`PlaybackPlugin API` (`src/PlaybackPluginAPI.h`) реализован на **C++20** и определяет асинхронный контракт `IPlaybackPlugin` для внутренних модулей воспроизведения, работающих в основном процессе `Melodia.exe` под управлением `PlaybackManager` (`src/PlaybackManager.h/.cpp`).

В текущей версии 0.52 подключены нативные C++ провайдеры:
- `SpotifyPlaybackPlugin` (`spotify_desktop`) — управление официальным Spotify Desktop через Windows SMTC и `spotify:track:<ID>`.
- `MockPlaybackPlugin` (`mock_playback`) — автономный симулятор для проверки контракта и UI.

### Подключение будущих Python-плагинов (в т.ч. Claude-модулей)
Прямая регистрация Python-классов в `PlaybackManager` в 0.52 пока не встроена (текущий `PluginManager` обслуживает только Python-хуки событий). Для подключения будущего Python-провайдера воспроизведения добавляется единственный C++ мост `PyPlaybackPluginAdapter : public IPlaybackPlugin`:
1. `PyPlaybackPluginAdapter` хранит `pybind11::object` и вызывает его методы в отдельном рабочем потоке C++ под `py::gil_scoped_acquire` с передачей `requestId`.
2. При вызове `initialize` в Python-объект передаётся sink-объект, пересылающий события в `PlaybackManager` через `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`.
3. При обнаружении манифеста `plugins/<name>/plugin.json` с `"type": "playback"` `MainWindow` оборачивает Python-объект в `PyPlaybackPluginAdapter` и регистрирует его через `m_playbackManager->registerPlugin(...)`.

## 2. Формат передаваемых данных трека (`PlaybackTrackInfo`)
```json
{
  "track_id": "7ouMYWpwJ422jRcDASZB7P",
  "spotify_uri": "spotify:track:7ouMYWpwJ422jRcDASZB7P",
  "title": "Knights of Cydonia",
  "artist": "Muse",
  "album": "Black Holes and Revelations",
  "duration_ms": 366213,
  "service": "Spotify"
}
```

## 3. Асинхронные методы `IPlaybackPlugin`
- `initialize(config, requestId)`
- `shutdown()`
- `isAvailable()`
- `connectPlugin(requestId)`
- `disconnectPlugin(requestId)`
- `getCapabilities()`
- `play(track, requestId)`
- `pause(requestId)` / `resume(requestId)` / `togglePlayPause(requestId)`
- `seek(positionMs, requestId)`
- `getPlaybackState()`
- `cancelRequest(requestId)`

## 4. События (Qt Signals)
- `pluginReady(pluginId, requestId)`
- `playbackStarted(track, requestId)`
- `playbackTrackMismatch(actualTrack, requestedTrack, requestId)`
- `playbackPaused(positionMs)`
- `playbackStopped()`
- `playbackPositionChanged(positionMs, durationMs)`
- `trackChanged(track)`
- `playbackFailed(errorCode, reason, requestId)`
- `pluginDisconnected(reason)`
- `capabilitiesChanged(caps)`
