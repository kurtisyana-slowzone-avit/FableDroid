#!/usr/bin/env python3
"""Check that arm64 libraries can be loaded on Android devices with 16 KB memory pages.

Each path can be a .so file, a directory (searched recursively), an APK, or a driver ZIP.
Every PT_LOAD segment of every arm64 .so must have p_align >= 16384. Libraries for other
architectures are listed as skipped, unless they are in an arm64-v8a folder. Anything that
cannot be checked fails, including a path with no arm64 library in it.

This does not check where uncompressed libraries sit inside an APK. That only matters when
Android loads them straight from the APK. Use `zipalign -c -P 16 4 <apk>` for that.
"""

from __future__ import annotations

import argparse
import lzma
import os
from pathlib import Path, PurePosixPath
import struct
import sys
import zipfile
import zlib
from collections.abc import Iterator

REQUIRED_ALIGNMENT = 16384

EM_AARCH64 = 183
PT_LOAD = 1
ELF_HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
PROGRAM_HEADER = struct.Struct("<IIQQQQQQ")
ARCHIVE_SUFFIXES = (".apk", ".zip")
# Everything zipfile raises for damaged, encrypted or unsupported entries.
ARCHIVE_ERRORS = (OSError, EOFError, RuntimeError, ValueError, zipfile.BadZipFile, zlib.error,
                  lzma.LZMAError)


class CheckError(Exception):
    """A library or input that cannot be checked."""


def load_alignments(data: bytes) -> list[int] | None:
    """Return p_align of every PT_LOAD segment, or None if the library is not arm64."""
    if data[:4] != b"\x7fELF":
        raise CheckError("not an ELF file")
    if len(data) < 20:
        raise CheckError("truncated ELF header")
    if data[5] != 1:
        raise CheckError("not a little-endian ELF file")
    if struct.unpack_from("<H", data, 18)[0] != EM_AARCH64:
        return None
    if data[4] != 2:
        raise CheckError("arm64 library is not ELF64")
    if len(data) < ELF_HEADER.size:
        raise CheckError("truncated ELF header")

    header = ELF_HEADER.unpack_from(data)
    phoff, shoff = header[5:7]
    phentsize, phnum, shentsize, shnum = header[9:13]
    if shoff + shentsize * shnum > len(data):
        raise CheckError("section header table runs past the end of the file")
    if phnum == 0:
        raise CheckError("no PT_LOAD segments")
    if phentsize != PROGRAM_HEADER.size:
        raise CheckError(f"e_phentsize is {phentsize}, expected {PROGRAM_HEADER.size}")
    # 0xffff (PN_XNUM) means the real count is stored elsewhere. Android does not support it.
    if phnum == 0xFFFF or phoff + phentsize * phnum > len(data):
        raise CheckError("program header table is invalid or runs past the end of the file")

    alignments = []
    for index in range(phnum):
        kind, _, offset, vaddr, _, filesz, memsz, align = PROGRAM_HEADER.unpack_from(
            data, phoff + index * phentsize
        )
        if kind != PT_LOAD:
            continue
        if offset + filesz > len(data):
            raise CheckError(f"PT_LOAD segment {index} runs past the end of the file")
        if filesz > memsz:
            raise CheckError(f"PT_LOAD segment {index} has p_filesz larger than p_memsz")
        if align & (align - 1):
            raise CheckError(f"PT_LOAD segment {index} p_align {align} is not a power of two")
        if align and (vaddr - offset) % align:
            raise CheckError(
                f"PT_LOAD segment {index} p_vaddr and p_offset do not match modulo "
                f"p_align {align}"
            )
        alignments.append(align)
    if not alignments:
        raise CheckError("no PT_LOAD segments")
    return alignments


def is_library(name: str) -> bool:
    return name.lower().endswith(".so")


def _raise(error: OSError) -> None:
    raise error


def read_libraries(path: Path) -> Iterator[tuple[str, bytes | CheckError]]:
    """Yield the name and contents of each .so, or the error that stopped it being read."""
    if path.is_dir():
        # os.walk skips folders it cannot read unless onerror raises.
        for folder, folders, names in os.walk(path, onerror=_raise):
            folders.sort()
            for name in sorted(filter(is_library, names)):
                library = Path(folder) / name
                try:
                    yield library.as_posix(), library.read_bytes()
                except OSError as error:
                    yield library.as_posix(), CheckError(f"cannot read file: {error}")
    elif is_library(path.name):
        yield path.as_posix(), path.read_bytes()
    elif path.suffix.lower() in ARCHIVE_SUFFIXES:
        with zipfile.ZipFile(path) as archive:
            for entry in archive.infolist():
                if not is_library(entry.filename):
                    continue
                name = f"{path.as_posix()}!/{entry.filename}"
                try:
                    yield name, archive.read(entry)
                except ARCHIVE_ERRORS as error:
                    yield name, CheckError(f"cannot read archive entry: {error}")
    else:
        raise CheckError("not a directory, .so, .apk or .zip")


def check_path(path: Path) -> bool:
    """Check one command-line path, print a line per library, and return True if it passes."""
    passed = True
    checked = 0
    try:
        for name, data in read_libraries(path):
            try:
                if isinstance(data, CheckError):
                    raise data
                alignments = load_alignments(data)
                if alignments is None:
                    if "arm64-v8a" in PurePosixPath(name).parts:
                        raise CheckError("not an arm64 library, but in an arm64-v8a folder")
                    print(f"SKIP {name}: not an arm64 library")
                    continue
            except CheckError as error:
                print(f"FAIL {name}: {error}")
                passed = False
                continue
            checked += 1
            values = ", ".join(map(str, alignments))
            if min(alignments) < REQUIRED_ALIGNMENT:
                print(f"FAIL {name}: PT_LOAD p_align {values} (need >= {REQUIRED_ALIGNMENT})")
                passed = False
            else:
                print(f"OK   {name}: PT_LOAD p_align {values}")
    except (CheckError, *ARCHIVE_ERRORS) as error:
        print(f"FAIL {path.as_posix()}: {error}")
        return False
    if not checked:
        print(f"FAIL {path.as_posix()}: no arm64 libraries could be checked")
        return False
    return passed


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Check that arm64 libraries support 16 KB memory pages."
    )
    parser.add_argument(
        "paths",
        nargs="+",
        type=Path,
        metavar="path",
        help="a .so file, directory, APK or driver ZIP",
    )
    args = parser.parse_args(argv)
    # Check every path, so one run lists every problem.
    results = [check_path(path) for path in args.paths]
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
