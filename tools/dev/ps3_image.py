"""Writes a plain disc image with the structure of a PS3 disc from a folder: short and long names, large files in parts.

Only for tests: made-up folders, or a private copy that never leaves the PC it is made on. The folder is only read.
"""

from pathlib import Path

SECTOR = 2048
LONGEST = 0xFFFFF800  # a single part stays below 4 GiB and ends with a full sector


def both(value, width):
    return value.to_bytes(width, "little") + value.to_bytes(width, "big")


def record(name, at, size, flags=0):
    text = b"\0" + both(at, 4) + both(size, 4) + bytes(7) + bytes([flags]) + b"\0\0" + both(1, 2) + bytes([len(name)]) + name
    text += b"" if len(text) % 2 else b"\0"
    return bytes([len(text) + 1]) + text


def listing(records):
    """A record never crosses the end of a sector."""
    text = b""
    for entry in records:
        room = SECTOR - len(text) % SECTOR
        text += (bytes(room) if len(entry) > room else b"") + entry
    return text + bytes(-len(text) % SECTOR)


def write_image(folder, target):
    folder, target = Path(folder), Path(target)
    if target.exists() or folder in target.resolve().parents:
        raise ValueError("the image must be a new file outside the folder")
    folders = [folder] + sorted(path for path in folder.rglob("*") if path.is_dir())
    children = {path: sorted(path.iterdir()) for path in folders}
    files = [path for path in sorted(folder.rglob("*")) if path.is_file()]
    sizes = {path: path.stat().st_size for path in files}
    names = {wide: {path: (path.name.encode("utf-16-be" if wide else "ascii") + (";1".encode("utf-16-be" if wide else "ascii")
                    if path in sizes else b"")) for path in files + folders} for wide in (False, True)}
    where, at = {}, 20

    def parts(path):
        first, size = where[path], sizes[path]
        while size > LONGEST:
            yield first, LONGEST, 0x80
            first, size = first + LONGEST // SECTOR, size - LONGEST
        yield first, size, 0

    def content(path, wide, place):
        rows = [record(b"\0", *place(path), 2), record(b"\1", *place(path if path == folder else path.parent), 2)]
        for child in children[path]:
            rows += [record(names[wide][child], *place(child), 2)] if child not in sizes else [
                record(names[wide][child], *part) for part in parts(child)]
        return listing(rows)

    # First the sizes of the folders, then their places, then everything for real.
    where.update(dict.fromkeys(files, 0))
    lengths = {(path, wide): len(content(path, wide, lambda _: (0, 0))) for wide in (False, True) for path in folders}
    places = {}
    for key, length in lengths.items():
        places[key] = at, length
        at += length // SECTOR
    for path in files:
        where[path] = at
        at += -(-sizes[path] // SECTOR)

    def volume(kind, wide):
        text = bytes([kind]) + b"CD001\1" + bytes(73) + both(at, 4)
        text = text.ljust(88, b"\0") + (b"%/E" if wide else b"")
        text = text.ljust(120, b"\0") + both(1, 2) + both(1, 2) + both(SECTOR, 2)
        text = (text.ljust(156, b"\0") + record(b"\0", *places[folder, wide], 2)).ljust(881, b"\0") + b"\1"
        return text.ljust(SECTOR, b"\0")

    with target.open("xb") as out:
        out.write(bytes(16 * SECTOR) + volume(1, False) + volume(2, True) + b"\xffCD001\1".ljust(SECTOR, b"\0") + bytes(SECTOR))
        for (path, wide) in lengths:
            assert out.tell() == places[path, wide][0] * SECTOR
            out.write(content(path, wide, lambda other, wide=wide: places[other, wide]))
        for path in files:
            assert out.tell() == where[path] * SECTOR
            with path.open("rb") as source:
                while block := source.read(16 * 1024 * 1024):
                    out.write(block)
            out.write(bytes(-out.tell() % SECTOR))
        assert out.tell() == at * SECTOR
    return at * SECTOR
