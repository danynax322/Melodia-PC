# Packaged dependencies

Melodia dynamically links Qt. Qt is provided under LGPL 3 in these builds. See the accompanying GPL 3 and LGPL 3 license texts and the platform source inventory. The license permits debugging modifications to Qt and replacing the Qt libraries.

- Linux. Extract the AppImage with `--appimage-extract`. Its dynamic libraries and plugins are in `squashfs-root/usr/lib` and `squashfs-root/usr/plugins`. Replace the relevant Qt files with ABI-compatible builds, then run `squashfs-root/AppRun`. The Fedora inventory identifies the source RPMs and includes the notices present in the installed RPMs.
- Windows. Install Melodia, close its processes, then replace the Qt DLLs or plugins in the installation directory with ABI-compatible builds. Launch `Melodia.exe` from that directory. The Qt inventory identifies the Qt SDK version and source archives.
- Rust. The source inventory records the locked crate versions and their source archives. License files from the build registry are included alongside the inventory. Symphonia crates are provided under MPL 2.0 and their source archives are listed individually.
- Python. The CPython license and installed wheel notices accompany the embedded runtime. The Yandex Music library is available under LGPL 3. Its Python sources are included in the installed dependency directory, and users can replace that library there. [Yandex Music library license](https://github.com/MarshalX/yandex-music-api/blob/main/LICENSE)
- Fonts. See `assets/fonts/OFL-1.1.txt` for the bundled Lato and Noto notices.

Spotify Soloist is obtained separately from Spotify’s official server. [Spotify Soloist downloads](https://developer.spotify.com/documentation/soloist/reference/downloads-and-updates)
