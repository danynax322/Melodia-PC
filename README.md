# Melodia 1.0.0

Десктопный аудиоплеер для Linux и Windows x64. Интерфейс работает на Qt 6, локальное аудио и Яндекс Музыку обрабатывает Rust, поиск и медиатеку обслуживает Python. Автор проекта — **.danynax**.

На Fedora KDE доступны нативная сборка и AppImage. Для Windows предусмотрены Visual Studio 2022, нативный CMake-билдер и сборщик установщика Inno Setup. Команды, зависимости и результаты проверок описаны в документации. [Сборка](BUILD_STATUS.md) · [Проверки](TEST_STATUS.md)

Воспроизведение Spotify настраивается в «Источники → Spotify». Melodia предлагает загрузить Soloist с официального сервера Spotify. После ввода персонального ключа первоначальное сопряжение выполняется через Spotify Connect. Отдельная авторизация Web API открывает каталог и синхронизацию медиатеки. [Настройка Spotify](SPOTIFY_INTEGRATION.md)

Главная открывается по логотипу Melodia. На ней видны недавние треки и альбомы из локальной истории. Контекстное меню каждой плитки сервиса меняет фон, кадрирование и возвращает стандартное оформление.

«Моя волна» показывает существующую очередь. «Новая волна» предлагает общий поток или рекомендации одного сервиса.

При первом запуске Melodia предлагает выбрать язык, создать профиль или восстановить его из GitHub Cloud и подключить музыкальные сервисы. В мастере язык меняется сразу. В основном интерфейсе выбор применяется при следующем запуске. Стандартную палитру «Монохром» и уменьшение анимации можно выбрать в разделе оформления. [Дорожная карта 1.0.0](ROADMAP.md)

![Медиатека Melodia с демонстрационными треками](screenshots/library-1.0.0.png)

## Сервисы и подписки

Для настройки Spotify Soloist нужен персональный ключ и действующий Spotify Premium. Для каталога, личных коллекций и синхронизации отдельно используется Spotify Web API. API выдаёт содержимое плейлистов владельцу и участникам совместного редактирования. [Настройка Spotify](SPOTIFY_INTEGRATION.md) · [Загрузки Soloist](https://developer.spotify.com/documentation/soloist/reference/downloads-and-updates) · [Доступ к плейлистам Spotify](https://developer.spotify.com/documentation/web-api/reference/get-playlists-items)

Яндекс Музыка подключается пользовательским токеном в «Настройки → Источники». Для полного доступа нужен Яндекс Плюс. Интеграция использует библиотеку `yandex-music` и пользовательскую авторизацию. Spotify и Яндекс Музыка применяют ограничения подписок и доступа на стороне сервиса.

GitHub Cloud сохраняет профиль и медиатеку в отдельном Gist по явной команде. Для восстановления нужны токен с доступом к Gist и идентификатор копии. Ключи и токены музыкальных сервисов вводятся отдельно. [Состояние GitHub Cloud](ROADMAP.md)

## Загрузка Melodia v1.0.0

- [Linux x86_64 AppImage](https://github.com/danynax322/Melodia-PC/releases/download/v1.0.0/Melodia-1.0.0-Linux-x86_64.AppImage)
- [Windows x64 Setup.exe](https://github.com/danynax322/Melodia-PC/releases/download/v1.0.0/Melodia-1.0.0-Windows-x64-Setup.exe)
- [Контрольные суммы SHA-256](https://github.com/danynax322/Melodia-PC/releases/download/v1.0.0/SHA256SUMS.txt)

[Описание выпуска](https://github.com/danynax322/Melodia-PC/releases/tag/v1.0.0)

## Установка

На Fedora разрешите запуск AppImage и откройте файл.

```bash
chmod +x Melodia-1.0.0-Linux-x86_64.AppImage
./Melodia-1.0.0-Linux-x86_64.AppImage
```

На Windows x64 откройте `Melodia-1.0.0-Windows-x64-Setup.exe`. Установка выполняется для текущего пользователя. Сверьте SHA-256 скачанного файла с `SHA256SUMS.txt`. На Fedora хеш показывает `sha256sum`, в PowerShell — `Get-FileHash`.

## Предпросмотр первоначальной настройки

Запустите собранный пакет из любого каталога, указав путь к файлу.

```bash
APPIMAGE_EXTRACT_AND_RUN=1 ./Melodia-1.0.0-Linux-x86_64.AppImage --preview-onboarding
```

Мастер открывается с временными настройками, кешами, историей и авторизацией. GitHub Cloud доступен для восстановления по явной команде. Удалённая запись из предпросмотра отключена. Способ запуска через извлечение проверен на Fedora KDE Wayland и XWayland. [Сборка и запуск](BUILD_STATUS.md)

## Статус распространения

На Windows Server 2022 подтвердились установка и запуск Melodia. Воспроизведение Spotify и восстановление сессии Spotify Connect на Windows требуют дополнительной пользовательской проверки. Уведомления о лицензиях и ссылки на исходники зависимостей включаются в пакеты. Spotify предоставляет Soloist отдельной загрузкой со своего сервера. [Дорожная карта](ROADMAP.md) · [Лицензии зависимостей](docs/licenses/README.md) · [Загрузки Soloist](https://developer.spotify.com/documentation/soloist/reference/downloads-and-updates)
