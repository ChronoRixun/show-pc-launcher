"""Keep feature-check run folders small: prune old runs, keep only evidence, check free space.

Deletion uses extended-length paths and never follows a junction or symbolic link: a link inside a
run folder is removed as a link, and whatever it points to is left alone.
"""

import os
from pathlib import Path
import re
import shutil
import stat

RUN_NAME = re.compile(r"run-[0-9a-f]{12}")
KEEP_RUNS = 2
MIN_FREE_BYTES = 20 * 1024 ** 3
EVIDENCE = {".json", ".log", ".png", ".txt"}
# A failed run also keeps small evidence files deeper in its folders, but never these copies.
BULK_FOLDERS = {"cef", "cef-data", "launcher-ui"}
SMALL_FILE = 1024 * 1024


def extended(path):
    text = os.path.abspath(path)
    if text.startswith("\\\\?\\"):
        return text
    if text.startswith("\\\\"):
        return "\\\\?\\UNC\\" + text[2:]
    return "\\\\?\\" + text


def is_link(entry):
    """True for a symbolic link, junction or any other reparse point (never descended)."""
    info = entry.stat(follow_symlinks=False)
    return entry.is_symlink() or bool(getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT)


def _remove_link(entry, errors):
    # rmdir removes a directory junction or link itself and leaves its target untouched.
    attributes = getattr(entry.stat(follow_symlinks=False), "st_file_attributes", 0)
    try:
        (os.rmdir if attributes & stat.FILE_ATTRIBUTE_DIRECTORY else os.unlink)(entry.path)
    except OSError as error:
        errors.append((entry.path, str(error)))


def _remove_file(path, errors):
    try:
        os.unlink(path)
    except PermissionError:
        try:
            os.chmod(path, stat.S_IWRITE)
            os.unlink(path)
        except OSError as error:
            errors.append((path, str(error)))
    except OSError as error:
        errors.append((path, str(error)))


def _sweep(folder, relative, keep, errors):
    """Delete what keep() rejects below folder. Returns True when folder still holds something."""
    kept = False
    try:
        entries = list(os.scandir(folder))
    except OSError as error:
        errors.append((folder, str(error)))
        return True
    for entry in entries:
        inner = relative + (entry.name,)
        if is_link(entry):
            _remove_link(entry, errors)
        elif entry.is_dir(follow_symlinks=False):
            if _sweep(entry.path, inner, keep, errors):
                kept = True
            else:
                try:
                    os.rmdir(entry.path)
                except OSError as error:
                    errors.append((entry.path, str(error)))
                    kept = True
        elif keep(inner, entry.stat(follow_symlinks=False).st_size):
            kept = True
        else:
            _remove_file(entry.path, errors)
    return kept


def remove_tree(folder):
    """Delete folder and everything in it without following links. Returns the paths it could not remove."""
    errors = []
    path = extended(folder)
    if not os.path.lexists(path):
        return errors
    attributes = getattr(os.lstat(path), "st_file_attributes", 0)
    if attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        try:
            (os.rmdir if attributes & stat.FILE_ATTRIBUTE_DIRECTORY else os.unlink)(path)
        except OSError as error:
            errors.append((path, str(error)))
        return errors
    _sweep(path, (), lambda *_: False, errors)
    try:
        os.rmdir(path)
    except OSError as error:
        errors.append((path, str(error)))
    return errors


def passing_evidence(parts, size):
    """Per-line JSON, screenshots and notes at the top, the launcher console logs and each instance's own log."""
    suffix = Path(parts[-1]).suffix.lower()
    if suffix not in EVIDENCE:
        return False
    if len(parts) == 1:
        return True
    if len(parts) == 2 and parts[0] == "launcher":
        return suffix == ".log"
    return (len(parts) == 5 and parts[0] == "launcher" and parts[2:4] == ("data", "logs") and suffix == ".log")


def failing_evidence(parts, size):
    """Everything a passing run keeps, plus small evidence files anywhere outside the bulky copies."""
    if passing_evidence(parts, size):
        return True
    return (Path(parts[-1]).suffix.lower() in EVIDENCE and size <= SMALL_FILE and
            not any(part.lower() in BULK_FOLDERS for part in parts[:-1]))


def keep_evidence(run, passed):
    """Remove a finished run's launcher copies, installs and caches. Returns the paths it could not remove."""
    errors = []
    _sweep(extended(run), (), passing_evidence if passed else failing_evidence, errors)
    return errors


def prune_runs(out, keep=KEEP_RUNS):
    """Delete all but the newest keep run-* folders in out, oldest first. Returns (removed, errors)."""
    runs = []
    for entry in os.scandir(extended(out)):
        if RUN_NAME.fullmatch(entry.name) and not is_link(entry) and entry.is_dir(follow_symlinks=False):
            runs.append((entry.stat(follow_symlinks=False).st_mtime, entry.name))
    runs.sort()
    removed, errors = [], []
    for _, name in runs[:max(len(runs) - keep, 0)]:
        errors += remove_tree(Path(out) / name)
        removed.append(name)
    return removed, errors


def free_space_problem(out, minimum=MIN_FREE_BYTES):
    """A message when the drive holding out has less than minimum bytes free, else None."""
    free = shutil.disk_usage(out).free
    if free >= minimum:
        return None
    return (f"Only {free / 1024 ** 3:.1f} GB is free on the drive of {out}; a full feature run needs about "
            f"{minimum / 1024 ** 3:.0f} GB. Free some space (old run-* folders under {out} can go) and try again.")


def report_errors(errors):
    if errors:
        print(f"Could not remove {len(errors)} item(s); the first was {errors[0][0]}: {errors[0][1]}")
