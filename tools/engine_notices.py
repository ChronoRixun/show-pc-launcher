"""Licence notices required in standalone engine packages."""
from pathlib import PurePosixPath


UTF8_VALIDITY_DLL = "libutf8_validity.dll"


def check_utf8_range_notice(files):
    """Return the notice path for utf8_range if the engine ships its DLL."""
    if not any(PurePosixPath(name).name.casefold() == UTF8_VALIDITY_DLL for name in files):
        return None
    for name, path in files.items():
        relative = PurePosixPath(name.casefold())
        if relative.parts[0] == "licenses" and "utf8_range" in relative.name and path.stat().st_size > 0:
            return name
    raise ValueError(f"{UTF8_VALIDITY_DLL} requires its MIT licence. "
                     "Add a non-empty licenses/msys2-protobuf-utf8_range-LICENSE.txt to the engine.")
