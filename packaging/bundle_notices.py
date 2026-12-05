"""Record and include notices from the dependencies used by a release build."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tomllib


def copy_notice(source: Path, target: Path) -> None:
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)
    target.chmod(0o644)


def rust_notices(project: Path, destination: Path) -> None:
    cargo = Path(os.environ.get("CARGO_HOME", Path.home() / ".cargo"))
    registry = cargo / "registry" / "src"
    lock = tomllib.loads((project / "rust_audio_engine" / "Cargo.lock").read_text(encoding="utf-8"))
    lines = ["name\tversion\tlicense\tsource"]
    for entry in lock["package"]:
        if entry.get("source") != "registry+https://github.com/rust-lang/crates.io-index":
            continue
        name, version = entry["name"], entry["version"]
        package = next(registry.glob(f"*/{name}-{version}/Cargo.toml"), None)
        license_id = "See crate source"
        if package:
            info = tomllib.loads(package.read_text(encoding="utf-8"))["package"]
            license_id = info.get("license") or info.get("license-file") or license_id
            for file in package.parent.iterdir():
                if file.is_file() and file.name.upper().startswith(("LICENSE", "COPYING", "NOTICE", "COPYRIGHT")):
                    installed = destination / f"{name}-{version}" / file.name
                    copy_notice(file, installed)
        lines.append(f"{name}\t{version}\t{license_id}\thttps://static.crates.io/crates/{name}/{name}-{version}.crate")
    destination.mkdir(parents=True, exist_ok=True)
    (destination / "sources.tsv").write_text("\n".join(lines) + "\n", encoding="utf-8")


def fedora_notices(app_dir: Path, destination: Path) -> None:
    relative_paths = {"lib": Path("/usr/lib64"), "plugins": Path("/usr/lib64/qt6/plugins")}
    paths = []
    for directory, host_directory in relative_paths.items():
        packaged = app_dir / "usr" / directory
        for file in packaged.rglob("*.so*"):
            if not file.is_file():
                continue
            host_file = host_directory / file.relative_to(packaged)
            if host_file.is_file():
                paths.append(str(host_file))

    owners = subprocess.run(
        ["rpm", "-qf", "--qf", "%{NAME}|%{LICENSE}|%{SOURCERPM}\n", *paths],
        capture_output=True, text=True, check=False,
    )
    lines = ["package\tlicense\tsource"]
    for row in sorted(set(owners.stdout.splitlines())):
        if row.count("|") != 2 or not row.endswith(".src.rpm"):
            continue
        name, license_id, source_rpm = row.split("|")
        source_name, version, release = source_rpm.removesuffix(".src.rpm").rsplit("-", 2)
        url = f"https://kojipkgs.fedoraproject.org/packages/{source_name}/{version}/{release}/src/{source_rpm}"
        lines.append(f"{name}\t{license_id}\t{url}")
        files = subprocess.check_output(["rpm", "-q", "--licensefiles", name], text=True)
        for file in map(Path, files.splitlines()):
            if file.is_file():
                target = destination / name / file.relative_to(file.anchor)
                copy_notice(file, target)
    if len(lines) == 1:
        raise ValueError("No Fedora runtime package notices were collected")
    (destination / "sources.tsv").write_text("\n".join(lines) + "\n", encoding="utf-8")


def windows_qt_notices(build_dir: Path, stage: Path, destination: Path) -> None:
    cache = (build_dir.parent / "CMakeCache.txt").read_text(encoding="utf-8")
    config = next(line.split("=", 1)[1] for line in cache.splitlines() if line.startswith("Qt6_DIR:PATH="))
    sdk = Path(config).parents[2]
    version = subprocess.check_output([sdk / "bin" / "qmake.exe", "-query", "QT_VERSION"], text=True).strip()
    inventory = "\n".join(sorted(file.name for file in stage.glob("Qt6*.dll")))
    minor = ".".join(version.split(".")[:2])
    url = f"https://download.qt.io/official_releases/qt/{minor}/{version}/submodules/"
    destination.mkdir(parents=True, exist_ok=True)
    (destination / "sources.txt").write_text(f"Qt {version} sources\n{url}\n\nPackaged libraries\n{inventory}\n", encoding="utf-8")
    if (sdk / "LICENSES").is_dir():
        shutil.copytree(sdk / "LICENSES", destination / "upstream", dirs_exist_ok=True)


if __name__ == "__main__":
    if len(sys.argv) != 4 or sys.argv[1] not in {"fedora", "windows"}:
        raise SystemExit("bundle_notices.py <fedora|windows> <package directory> <build directory>")
    project = Path(__file__).resolve().parents[1]
    package = Path(sys.argv[2]).resolve()
    build = Path(sys.argv[3]).resolve()
    if sys.argv[1] == "fedora":
        notices = package / "usr" / "bin" / "docs" / "licenses"
        fedora_notices(package, notices / "fedora")
    else:
        notices = package / "docs" / "licenses"
        windows_qt_notices(build, package, notices / "qt")
    rust_notices(project, notices / "rust")
