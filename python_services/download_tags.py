"""Write the Melodia fields into ordinary ID3v2.3 and ID3v2.4 downloads."""

import os
from pathlib import Path
import re
import shutil
import tempfile


def _decode_size(data: bytes, syncsafe: bool) -> int:
    if not syncsafe:
        return int.from_bytes(data, "big")
    size = 0
    for byte in data:
        if byte & 128:
            raise ValueError("Invalid ID3 size")
        size = (size << 7) | byte
    return size


def _encode_size(size: int, syncsafe: bool) -> bytes:
    if not syncsafe:
        return size.to_bytes(4, "big")
    if size >= 1 << 28:
        raise ValueError("ID3 tag is too large")
    return bytes((size >> shift) & 127 for shift in (21, 14, 7, 0))


def _preserved_frames(tag: bytes, replaced: set[bytes], syncsafe: bool) -> bytes:
    frames = bytearray()
    position = 0
    while position < len(tag) and tag[position] != 0:
        identifier = tag[position:position + 4]
        if position + 10 > len(tag) or not re.fullmatch(rb"[A-Z0-9]{4}", identifier):
            raise ValueError("Invalid ID3 frame")
        size = _decode_size(tag[position + 4:position + 8], syncsafe)
        end = position + 10 + size
        if not size or end > len(tag):
            raise ValueError("Invalid ID3 frame size")
        if identifier not in replaced:
            frames.extend(tag[position:end])
        position = end
    return bytes(frames)


def write_download_tags(path: str, title: str, artist: str, album: str, picture: str = "") -> bool:
    source = Path(path)
    fields = {
        b"TIT2": b"\x01" + title.encode("utf-16"),
        b"TPE1": b"\x01" + artist.encode("utf-16"),
        b"TALB": b"\x01" + album.encode("utf-16"),
    }
    if picture:
        with open(picture, "rb") as cover:
            image = cover.read(8 * 1024 * 1024 + 1)
        if image.startswith(b"\xff\xd8") and len(image) <= 8 * 1024 * 1024:
            fields[b"APIC"] = b"\x00image/jpeg\x00\x03Cover\x00" + image
        elif image.startswith(b"\x89PNG\r\n\x1a\n") and len(image) <= 8 * 1024 * 1024:
            fields[b"APIC"] = b"\x00image/png\x00\x03Cover\x00" + image

    pending = None
    try:
        with source.open("rb") as audio:
            header = audio.read(10)
            version = 3
            existing = b""
            if header.startswith(b"ID3"):
                if len(header) != 10 or header[3] not in (3, 4) or header[4:6] != b"\0\0":
                    return False
                version = header[3]
                size = _decode_size(header[6:], True)
                if size > 16 * 1024 * 1024:
                    return False
                tag = audio.read(size)
                if len(tag) != size:
                    return False
                existing = _preserved_frames(tag, set(fields), version == 4)
            else:
                if len(header) < 2 or header[0] != 255 or header[1] & 224 != 224:
                    return False
                audio.seek(0)
            frames = existing + b"".join(
                key + _encode_size(len(value), version == 4) + b"\0\0" + value
                for key, value in fields.items()
            )
            with tempfile.NamedTemporaryFile(dir=source.parent, delete=False) as tagged:
                pending = Path(tagged.name)
                tagged.write(b"ID3" + bytes((version, 0, 0)) + _encode_size(len(frames), True))
                tagged.write(frames)
                shutil.copyfileobj(audio, tagged)
        os.replace(pending, source)
        return True
    except ValueError:
        return False
    finally:
        if pending is not None:
            pending.unlink(missing_ok=True)
