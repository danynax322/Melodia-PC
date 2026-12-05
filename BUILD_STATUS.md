# Сборка

Fedora 45 KDE, GCC 16.2.1, CMake 4.3.0, Qt 6.11.2, Python 3.15.2, Cargo 1.100.0. Исходный CMake-кэш был перенесён из другого каталога. При чистой исходной сборке Cargo записал статическую библиотеку по пути с буквальными кавычками, и линковка не прошла. После исправления выявились экранирование путей в копировании ресурсов и отсутствующая явная линковка OpenSSL.

```bash
CMAKE_BUILD_PARALLEL_LEVEL=2 bash build_linux_fedora.sh
```

Сборщик выводит фактический каталог сборки. Его можно задать переменной `MELODIA_BUILD_DIR`. Используются Qt Core, Gui, Widgets, Network и Svg.

Для локального запуска с Python-зависимостями можно использовать созданное в `build` окружение.

```bash
python3 -m venv --system-site-packages build/melodia-python
build/melodia-python/bin/python -m pip install -r python_services/requirements.txt
export PYTHONPATH="$(build/melodia-python/bin/python -c 'import os, sysconfig; print(os.pathsep.join(dict.fromkeys(sysconfig.get_path(k) for k in ("purelib", "platlib"))))')"
```

## AppImage

```bash
./build_appimage_fedora.sh <каталог-сборки>
```

Для сборки нужны linuxdeploy с плагинами Qt и AppImage, `qmake6` и Python той же версии, к которой слинкован Melodia. Скрипт упаковывает Qt, CPython, расширения Python и библиотеки из requirements. Он выводит путь к новому AppImage. Готовый пакет появляется в отдельном каталоге `build/appimage.*`. Текущий проверенный пакет занимает 92 019 192 байта. Упаковщик проверяет, не остались ли в ELF пути к исходникам и кэшу Cargo. Для linuxdeploy устанавливается `NO_STRIP=1`, поскольку его strip не распознаёт `.relr.dyn` библиотек Fedora. [Документация linuxdeploy](https://github.com/linuxdeploy/linuxdeploy/blob/master/README.md)

Данные AppImage хранятся в `${XDG_CONFIG_HOME:-$HOME/.config}/melodia`, обложки — в `${XDG_CACHE_HOME:-$HOME/.cache}/melodia/covers`. Проверены запуск копии из `/tmp` без внешнего Python-окружения, Wayland и XWayland. В проверочном процессе установлен `NoNewPrivs`, поэтому прямой запуск FUSE завершился отказом `fusermount`. Для проверенного запуска через извлечение задайте `APPIMAGE_EXTRACT_AND_RUN=1`.

AppImage загружает Spotify Soloist после согласия пользователя. Исполняемый файл находится в постоянном каталоге пользователя. Общие динамические библиотеки AppImage используются приложением, а Soloist запускается с путями поиска библиотек хоста. [Soloist Downloads and Updates](https://developer.spotify.com/documentation/soloist/reference/downloads-and-updates)

Перед публикацией нужно завершить аудит лицензий. AppImage содержит Qt, CPython и Python-зависимости, среди которых yandex-music имеет LGPL-3.0-only, а Mutagen — GPL-2.0-or-later. Бинарник Spotify Soloist распространяется Spotify отдельно. Исторический Google Sans содержит запрет на использование на открытых условиях и исключён из текущего дерева. История сохранена для локальной разработки. [Qt Licensing](https://doc.qt.io/qt-6/licensing.html) · [Python License](https://docs.python.org/3/license.html)

## Windows

Проведён статический аудит `build_win11_x64.bat` и `tests/run_mock_test.bat`. Основной скрипт собирает в `build/windows-msvc`, использует один Python для pip и CMake и проверяет результат windeployqt и CTest. Qt SDK и Rust toolchain сохраняются при повторной сборке. Windows использует приложение x64, системный трей и пользовательский автозапуск HKCU Run. В Fedora отсутствовали Windows Qt SDK, Inno Setup и кросс-компилятор. Windows-сборку и запуск нужно подтвердить отдельно.

### Установщик

На Windows x64 с Visual Studio 2022, Python x64, CMake и Rustup добавьте `ISCC.exe` из Inno Setup 6 в PATH. Запустите из корня проекта.

```bat
build_windows_installer.bat
```

Скрипт собирает Release, запускает CTest, копирует развёрнутые библиотеки Qt, стандартную библиотеку и зависимости Python в новый каталог. Установщик направляется в `build/windows-msvc`. По умолчанию сохраняется версия `1.0.0`. Переменная `MELODIA_INSTALLER_VERSION` задаёт версию при подтверждении релиза. Установщик предусматривает установку текущему пользователю, сохранение данных при обновлении и отдельное подтверждение удаления локальных данных. Spotify Soloist скачивается из официального источника с согласия в интерфейсе Melodia. [Форматы Soloist](https://developer.spotify.com/documentation/soloist/reference/downloads-and-updates)

## Сборка для проверки 1.0.0 от 3 декабря 2026

Нативная сборка Fedora использует C++20, Qt Widgets и Qt Concurrent, Rust и Python. Размер Release ELF — 20 835 168 байт. AppImage из этого прохода занимает 91 990 520 байт (87,7 МиБ). SHA-256 пакета — `99e1d1b21acecc59321d7e14dd5cf2407a1be0d8a00f13d968a93a1e2b4b302e`. [Результаты проверок](TEST_STATUS.md)

```bash
./build_linux_fedora.sh
./build_appimage_fedora.sh <каталог-сборки-из-вывода>
APPIMAGE_EXTRACT_AND_RUN=1 ./Melodia-x86_64.AppImage --preview-onboarding
```

Команда предпросмотра проверена из внешнего каталога на Wayland и XWayland. В этой среде прямое монтирование FUSE завершилось с `Operation not permitted`. Запуск через извлечение успешно прошёл.

Для Windows x64 используются `build_win11_x64.bat`, затем `build_windows_installer.bat` и Inno Setup. Скрипт staging проверен синтаксически, дерево Cargo для MSVC x64 разрешилось. Нативное тестирование и выпуск `Setup.exe` требуют Windows. Spotify публикует отдельный ZIP для Windows и отдельный tar.gz для Linux. Официальная страница перечисляет проверку версии и дату сборки без отдельной контрольной суммы архива. [Загрузки и обновления Soloist](https://developer.spotify.com/documentation/soloist/reference/downloads-and-updates)

Qt Base, SVG и Wayland в Fedora заявлены под LGPL-3.0 или GPL-3.0 с Qt GPL exception. CPython из RPM заявлен под Python-2.0.1. В текущем дереве определены шрифты Lato и Noto. Google Sans встречается в старой истории. До публичного распространения требуется свести уведомления и проверить права на точные версии всех файлов, поставляемых в пакетах, включая шрифты и графику.

## Сборка после полировки 4 декабря 2026

Нативный Release ELF занимает 20 870 776 байт. AppImage Fedora x86_64 находится в `build/appimage.anf3uY9k/Melodia-x86_64.AppImage`, занимает 92 019 192 байта и имеет SHA-256 `6aa67314d0913e463f88d3a29082e91a59dd155bff5e6ddb1df6e66ec82280fb`. Запуск из внешней папки проверен с `APPIMAGE_EXTRACT_AND_RUN=1` на Wayland и XWayland. Сборщик Windows и конфигурация Inno Setup находятся в репозитории. Для сборки `Setup.exe` нужна Windows с Inno Setup.

## Проверка распространения пакета 1.0.0

- Первый кандидат Linux включал Qt Virtual Keyboard, который автоматически добавил linuxdeploy. Сценарий упаковки исключает модуль из обновлённого AppImage. Содержимое итогового архива проверено. Для оставшихся модулей Qt нужно приложить уведомления, указать точные исходные пакеты и проверить замену динамических библиотек в распакованном AppImage. [Условия использования LGPL и GPL для Qt](https://www.qt.io/development/open-source-lgpl-obligations)
- В пакете есть текст лицензии Python и уведомления Python-зависимостей. Mutagen заявляет GPL-2.0-or-later и импортируется для тегов аудио. Применимые условия для комплекта и лицензия самого проекта остаются открытыми. Для Lato и Noto нужно приложить уведомления SIL OFL с указанием правообладателей.
- Старая версия Google Sans 2.003 присутствует в истории. Сам файл содержит уведомление об ограничении распространения. В текущем дереве и AppImage этого шрифта нет. Исходный пакет релиза должен использовать проверенный снимок дерева без повторной публикации локальной истории с этим ресурсом.
- Проверены 1 305 текстовых файлов распакованного AppImage по шаблонам известных токенов. Совпадений нет. Из файлов настроек включён только шаблон. В пакете отсутствуют пользовательские обложки, аватар, история и Spotify Soloist. [Условия распространения Spotify Soloist](https://developer.spotify.com/documentation/soloist/reference/downloads-and-updates)

## Состав обновлённых пакетов 1.0.0

- Lato и Noto сопровождаются полным текстом SIL OFL и уведомлениями из исходных шрифтов. GPL3 и LGPL3 приложены к динамическому Qt. Пакеты содержат платформенные перечни исходников Qt и уведомления Rust-крейтов. [Уведомления зависимостей](docs/licenses/README.md)
- TinyTag под MIT читает локальные теги. Запись названия, исполнителя, альбома и обложки скачанного MP3 выполняется собственным обработчиком. В корректных ID3v2.3 и ID3v2.4 сохраняются поля, которые Melodia не меняет. Неизвестные варианты заголовка остаются в исходном виде. Mutagen в новом пакете отсутствует.
- Список файлов AppImage проверен после извлечения. В архиве отсутствуют Qt Virtual Keyboard, Qt PDF, Google Sans, файлы личного профиля и Spotify Soloist. Проверены 1 317 текстовых файлов по шаблонам известных секретов, без совпадений.
- Inno Setup используется без изменений его исходников и встроенных уведомлений. [Лицензия Inno Setup](https://jrsoftware.org/files/is/license.txt)

## Проверка готовых пакетов 1.0.0

- AppImage x86_64 занимает 82 106 872 байта. SHA-256 пакета — `e72639e72b99da66a02e523ec6ee3a915da3771ff94b08a036dd04a54cd2fe8f`. На Fedora проверено открытие мастера после замены Qt SVG на ABI-совместимую версию в распакованном AppImage.
- При проверке истории Git и рабочего дерева по шаблонам известных ключей и токенов совпадений не найдено. Google Sans 2.003 встречается в старой истории репозитория. Снимок кандидата и оба установочных файла этого шрифта не содержат.
- Подготовка Windows использует Inno Setup и собранное окружение Qt и Python. Сверены входные файлы упаковки и контрольная сумма полученного Setup.exe. Пакет содержит уведомления Qt, Python, Rust и шрифтов. Spotify предоставляет Soloist отдельной загрузкой. [Проверки](TEST_STATUS.md) · [Уведомления зависимостей](docs/licenses/README.md)
- Проверенный `Melodia-1.0.0-Windows-x64-Setup.exe` занимает 30 524 623 байта. SHA-256 — `46a8b8f7c5845849075139f6ee28e599e044e9a5469ae6db730ed34cd40525e8`. По журналу Inno Setup сверены 1 726 файлов  включая шаблон конфигурации и уведомления. [Сборка Windows](https://github.com/danynax322/Melodia-PC/actions/runs/47502151962)
