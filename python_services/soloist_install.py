"""Extract the executable from Spotify's platform archive without unpacking paths."""

import io
import shutil
import tarfile
import zipfile
from pathlib import Path


def extract_executable(archive: bytes, destination: str, windows: bool) -> None:
    name = "soloist.exe" if windows else "soloist"
    limit = 100 * 1024 * 1024
    if windows:
        with zipfile.ZipFile(io.BytesIO(archive)) as release:
            entries = [item for item in release.infolist()
                       if not item.is_dir() and item.filename.rsplit("/", 1)[-1] == name]
            if len(entries) != 1 or not 0 < entries[0].file_size <= limit:
                raise ValueError("Invalid Soloist archive")
            with release.open(entries[0]) as source, Path(destination).open("xb") as target:
                shutil.copyfileobj(source, target)
    else:
        with tarfile.open(fileobj=io.BytesIO(archive), mode="r:gz") as release:
            entries = [item for item in release if item.isfile()
                       and item.name.rsplit("/", 1)[-1] == name]
            if len(entries) != 1 or not 0 < entries[0].size <= limit:
                raise ValueError("Invalid Soloist archive")
            with release.extractfile(entries[0]) as source, Path(destination).open("xb") as target:
                shutil.copyfileobj(source, target)
        Path(destination).chmod(0o700)
