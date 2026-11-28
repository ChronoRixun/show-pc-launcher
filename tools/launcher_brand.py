"""Product names for the scripts, read from src/common/brand.hpp so they follow the brand table."""
from pathlib import Path
import re

HEADER = Path(__file__).resolve().parents[1] / "src/common/brand.hpp"
DEFINES = dict(re.findall(r'^#define LAUNCHER_BRAND_(\w+) "([^"]*)"$',
                          HEADER.read_text(encoding="utf-8"), re.MULTILINE))

ROOT = DEFINES["ROOT"]                       # portable data folder and archive stem
NAME = DEFINES["NAME"]
ENTRY = DEFINES["ENTRY_EXE"]                 # top-level bootstrap in a portable tree
BOOTSTRAP_BUILD = DEFINES["BOOTSTRAP_BUILD_EXE"]
SLOT = DEFINES["SLOT_EXE"]                   # launcher inside versions/<version>/
RECORD = DEFINES["RECORD_PREFIX"]            # first word of every version record header
REPOSITORY = DEFINES["REPOSITORY"]
UI_HOST = DEFINES["UI_HOST"]
PROP = DEFINES["WINDOW_PROP_PREFIX"]
LOG = DEFINES["LOG_FILE"]                    # launcher log, relative to the data folder
ARCHIVE_SUFFIX = DEFINES["ARCHIVE_SUFFIX"]


def archive_stem(version):
    return f"{ROOT}-{version}{ARCHIVE_SUFFIX}"
