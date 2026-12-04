# Система плагинов Melodia 0.52

## 1. Что такое Playback Plugin
**Playback Plugin** — это встроенный в процесс `Melodia.exe` модуль воспроизведения, реализующий интерфейс `IPlaybackPlugin` (`src/PlaybackPluginAPI.h`). Он отвечает за запуск выбранных композиций, управление воспроизведением и трансляцию событий состояния в `PlaybackManager`.

## 2. Чем Playback Plugin отличается от обычного Python-плагина
| Критерий | Playback Plugin (`IPlaybackPlugin`) | Обычный Python-плагин (`plugins/*.py`) |
|---|---|---|
| Назначение | Воспроизведение аудио, управление сессией, Seek, позиция | Реакция на события треков, логирование, статистика, расширения |
| Реализация в 0.52 | Нативный C++20 (`SpotifyPlaybackPlugin`, `MockPlaybackPlugin`) | Встроенный Python (Pybind11) |
| Диспетчер | `PlaybackManager` (`src/PlaybackManager.h`) | `PluginManager` (`python_services/plugin_manager.py`) |

## 3. Расположение и структура каталогов
- `src/PlaybackPluginAPI.h` — единый контракт `IPlaybackPlugin`.
- `src/PlaybackManager.h` / `.cpp` — внутренний диспетчер плагинов воспроизведения.
- `src/SpotifyPlaybackPlugin.h` / `.cpp` — плагин управления официальным Spotify Desktop.
- `src/MockPlaybackPlugin.h` / `.cpp` — тестовый симулятор плагина.
- `plugins/` — каталог пользовательских плагинов и манифестов `plugin.json`.

## 4. Как работает PluginManager и манифест `plugin.json`
`PluginManager` сканирует `plugins/` при запуске и при нажатии «Перезагрузить плагины» в настройках. Поддерживаются одиночные `.py` модули с функцией `setup(api)` и каталоги с манифестом `plugin.json`:
```json
{
  "id": "listening_history",
  "name": "История прослушивания",
  "version": "1.1.0",
  "type": "extension",
  "entry": "../listening_history_plugin.py",
  "description": "Записывает историю прослушанных треков в config/listening_history.log"
}
```
Поля манифеста: `id`, `name`, `version`, `type` (`extension` или `playback`), `entry`, `description`.

## 5. Подключение будущего Python-плагина воспроизведения
В текущей версии 0.52 `PlaybackPlugin API` реализован на C++20. Чтобы подключить будущий Python-провайдер воспроизведения (например, Claude-адаптер или новый сервис), используется мост `PyPlaybackPluginAdapter : public IPlaybackPlugin`, который вызывает методы Python-объекта в фоновом потоке под `py::gil_scoped_acquire` и транслирует обратные вызовы в `PlaybackManager` через `Qt::QueuedConnection`.

## 6. Проверка возможностей, обработка ошибок и асинхронность
- Матрица `PlaybackCapabilities` (`canPlay`, `canPause`, `canSeek`, `canSkipNext`, `canSkipPrevious`, `canReadPosition`, `canReadMetadata`, `canReadLibrary`) заполняется по реальному ответу системного API (`GlobalSystemMediaTransportControlsSessionPlaybackControls`).
- Все операции выполняются асинхронно с монотонным `requestId`; устаревшие запросы отменяются через `cancelRequest()`.
- При недоступности перемотки или отклонении позиции возвращается `playbackFailed("SEEK_UNSUPPORTED" / "SEEK_NOT_CONFIRMED", ...)` с восстановлением фактической позиции ползунка.

## 7. Архитектура Spotify Playback Plugin
1. **Единый процесс:** плагин работает внутри `Melodia.exe`, единственный дополнительный внешний музыкальный процесс — официальный `Spotify.exe`.
2. **Фоновый запуск:** при отсутствии процесса клиент запускается штатно с `--minimized` и `SW_SHOWMINNOACTIVE`; всплывающие окна сворачиваются без скрытия процесса от ОС.
3. **Запуск композиций:** трек открывается по официальному URI `spotify:track:<REAL_TRACK_ID>` через `ShellExecuteExW`, после чего плагин через **Windows SMTC** проверяет `PlaybackStatus == Playing` и совпадение метаданных целевого трека (отличая точный старт `playbackStarted`, рекламу `Advertisement` и запуск другого трека `playbackTrackMismatch` на Spotify Free).
4. **Разделение Library Manager и Playback Manager:** импорт ссылок и пагинация библиотеки вынесены в `python_services/spotify_library_manager.py` и не блокируют воспроизведение.
