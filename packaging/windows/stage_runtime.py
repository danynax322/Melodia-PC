"""Stage the runtime needed by the per-user Windows installer."""

from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile


def stage(build: Path, destination: Path, root: Path) -> None:
    if sys.platform != "win32" or struct.calcsize("P") != 8:
        raise SystemExit("Use the same Windows x64 Python interpreter that built Melodia.")
    if destination.exists():
        raise SystemExit("The installer staging directory must be new.")
    if not (build / "Melodia.exe").is_file() or not (build / "platforms" / "qwindows.dll").is_file():
        raise SystemExit("Run build_win11_x64.bat before building the installer.")

    destination.mkdir(parents=True)
    for dll in build.glob("*.dll"):
        shutil.copy2(dll, destination)
    shutil.copy2(build / "Melodia.exe", destination)
    for name in ("platforms", "imageformats", "iconengines", "styles", "tls", "networkinformation",
                 "generic", "platforminputcontexts", "platformthemes"):
        if (build / name).is_dir():
            shutil.copytree(build / name, destination / name)

    ignored = shutil.ignore_patterns("__pycache__", "*.pyc", ".git", "*.log")
    for name in ("themes", "docs", "plugins", "python_services"):
        shutil.copytree(root / name, destination / name, ignore=ignored)
    shutil.copytree(root / "assets", destination / "assets", ignore=shutil.ignore_patterns("covers", "__pycache__", "*.log"))
    (destination / "config").mkdir()
    shutil.copy2(root / "config" / "settings.default.json", destination / "config")

    base = Path(sys.base_prefix)
    home = destination / "python"
    shutil.copytree(base / "Lib", home / "Lib",
                    ignore=shutil.ignore_patterns("site-packages", "__pycache__", "test", "tests", "idlelib", "tkinter"))
    shutil.copytree(base / "DLLs", home / "DLLs")
    required = base / f"python{sys.version_info.major}{sys.version_info.minor}.dll"
    if not required.is_file():
        raise SystemExit("The build interpreter does not have a redistributable Python DLL.")
    for dll in [*base.glob("python3*.dll"), *base.glob("vcruntime*.dll")]:
        shutil.copy2(dll, destination)
    if (base / "LICENSE.txt").is_file():
        shutil.copy2(base / "LICENSE.txt", home)
    with tempfile.TemporaryDirectory(prefix="melodia-windows-wheels-") as target:
        subprocess.run([sys.executable, "-m", "pip", "install", "--no-compile", "--ignore-installed",
                        "--target", target, "-r", str(root / "python_services" / "requirements.txt")], check=True)
        shutil.copytree(target, home / "Lib" / "site-packages",
                        ignore=lambda folder, _entries: {"Scripts", "bin"} if Path(folder) == Path(target) else set())


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("stage_runtime.py <Release directory> <new installer staging directory>")
    stage(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(__file__).resolve().parents[2])
