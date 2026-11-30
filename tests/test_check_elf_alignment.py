"""Unit tests for tools/android/check_elf_alignment.py using synthetic ELF64 files."""

from __future__ import annotations

from contextlib import redirect_stderr, redirect_stdout
import io
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOL = REPO_ROOT / "tools" / "android" / "check_elf_alignment.py"
sys.path.insert(0, str(TOOL.parent))

import check_elf_alignment  # noqa: E402

PT_LOAD = 1
PT_DYNAMIC = 2
EM_ARM = 40
EM_X86_64 = 62
EM_AARCH64 = 183
EHDR = 64
PHDR = 56


def make_elf(
    aligns=(0x4000, 0x4000),
    *,
    machine=EM_AARCH64,
    elf_class=2,
    data=1,
    segment_type=PT_LOAD,
    phentsize=PHDR,
    phnum=None,
    phoff=EHDR,
    vaddr_skew=0,
    filesz=None,
    memsz=0x100,
    shoff=0,
    shnum=0,
) -> bytes:
    """Build a little-endian ELF64 shared library with one segment per alignment."""
    body_offset = EHDR + PHDR * len(aligns)
    segment_size = 0x100
    ident = b"\x7fELF" + bytes([elf_class, data, 1]) + bytes(9)
    header = ident + struct.pack(
        "<HHIQQQIHHHHHH",
        3,  # ET_DYN
        machine,
        1,
        0,
        phoff,
        shoff,
        0,
        EHDR,
        phentsize,
        len(aligns) if phnum is None else phnum,
        64,
        shnum,
        0,
    )
    table = b""
    for index, align in enumerate(aligns):
        offset = body_offset + index * segment_size
        # Address and file offset must match modulo p_align, as a real linker lays them out.
        vaddr = offset + index * max(align, 1) + vaddr_skew
        table += struct.pack(
            "<IIQQQQQQ",
            segment_type,
            5,
            offset,
            vaddr,
            vaddr,
            segment_size if filesz is None else filesz,
            memsz,
            align,
        )
    return header + table + bytes(segment_size * len(aligns))


class CheckElfAlignmentTest(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory(prefix="test_check_elf_alignment_")
        self.addCleanup(temp.cleanup)
        self.tmp = Path(temp.name)

    def write(self, name: str, data: bytes) -> Path:
        path = self.tmp / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path

    def archive(self, name: str, entries, compression=zipfile.ZIP_DEFLATED) -> Path:
        path = self.tmp / name
        with zipfile.ZipFile(path, "w", compression) as stream:
            for entry, data in entries:
                stream.writestr(entry, data)
        return path

    def run_tool(self, *paths) -> tuple[int, str]:
        output = io.StringIO()
        with redirect_stdout(output), redirect_stderr(output):
            code = check_elf_alignment.main([str(path) for path in paths])
        return code, output.getvalue()

    def assert_passes(self, *paths) -> str:
        code, output = self.run_tool(*paths)
        self.assertEqual(code, 0, output)
        return output

    def assert_fails(self, message: str, *paths) -> str:
        code, output = self.run_tool(*paths)
        self.assertEqual(code, 1, output)
        self.assertIn(message, output)
        return output

    # Alignment values

    def test_accepts_exactly_16_kb(self) -> None:
        output = self.assert_passes(self.write("liba.so", make_elf((0x4000,))))
        self.assertIn("liba.so", output)
        self.assertIn("16384", output)

    def test_accepts_more_than_16_kb(self) -> None:
        self.assert_passes(self.write("liba.so", make_elf((0x10000, 0x10000))))

    def test_rejects_4_kb_and_names_the_library_and_alignment(self) -> None:
        output = self.assert_fails("4096", self.write("libold.so", make_elf((0x1000,))))
        self.assertIn("libold.so", output)

    def test_rejects_8_kb(self) -> None:
        self.assert_fails("8192", self.write("liba.so", make_elf((0x2000,))))

    def test_one_small_segment_after_good_ones_fails(self) -> None:
        self.assert_fails("4096", self.write("liba.so", make_elf((0x4000, 0x4000, 0x1000))))

    def test_small_alignment_on_other_segment_types_is_ignored(self) -> None:
        data = bytearray(make_elf((0x4000, 0x4000)))
        second = EHDR + PHDR
        struct.pack_into("<I", data, second, PT_DYNAMIC)
        struct.pack_into("<Q", data, second + 48, 8)
        self.assert_passes(self.write("liba.so", bytes(data)))

    def test_rejects_zero_and_one_alignment(self) -> None:
        for align in (0, 1):
            with self.subTest(align=align):
                self.assert_fails(f"{align}", self.write("liba.so", make_elf((align,))))

    def test_rejects_alignment_that_is_not_a_power_of_two(self) -> None:
        self.assert_fails("power of two", self.write("liba.so", make_elf((0x5000,))))

    def test_rejects_address_and_offset_that_disagree(self) -> None:
        self.assert_fails("p_offset", self.write("liba.so", make_elf(vaddr_skew=0x1000)))

    # Malformed and truncated files

    def test_rejects_empty_and_non_elf_files(self) -> None:
        for data in (b"", b"not an elf file" * 20):
            with self.subTest(size=len(data)):
                self.assert_fails("not an ELF", self.write("liba.so", data))

    def test_rejects_every_truncation_of_a_good_library(self) -> None:
        good = make_elf((0x4000, 0x4000))
        for size in (4, 16, 20, 63, 64, 100, EHDR + 2 * PHDR - 1, EHDR + 2 * PHDR, len(good) - 1):
            with self.subTest(size=size):
                self.assert_fails("liba.so", self.write("liba.so", good[:size]))

    def test_rejects_a_truncated_section_table(self) -> None:
        self.assert_fails(
            "section header table", self.write("liba.so", make_elf(shoff=0x100000, shnum=4))
        )

    def test_rejects_a_library_with_no_program_headers(self) -> None:
        self.assert_fails("no PT_LOAD", self.write("liba.so", make_elf(phnum=0)))

    def test_rejects_a_library_with_no_load_segment(self) -> None:
        self.assert_fails(
            "no PT_LOAD", self.write("liba.so", make_elf(segment_type=PT_DYNAMIC))
        )

    def test_rejects_program_headers_outside_the_file(self) -> None:
        self.assert_fails("program header", self.write("liba.so", make_elf(phoff=0x100000)))
        self.assert_fails("program header", self.write("liba.so", make_elf(phnum=0xFFFE)))

    def test_rejects_an_unexpected_program_header_size(self) -> None:
        self.assert_fails("e_phentsize", self.write("liba.so", make_elf(phentsize=32)))

    def test_rejects_extended_program_header_numbering(self) -> None:
        self.assert_fails("program header", self.write("liba.so", make_elf(phnum=0xFFFF)))

    def test_rejects_a_segment_that_runs_past_the_end_of_the_file(self) -> None:
        self.assert_fails(
            "end of the file",
            self.write("liba.so", make_elf(filesz=0x100000, memsz=0x100000)),
        )

    def test_rejects_a_segment_larger_in_the_file_than_in_memory(self) -> None:
        self.assert_fails("p_memsz", self.write("liba.so", make_elf(memsz=0x10)))

    def test_rejects_arm64_files_that_are_not_little_endian_elf64(self) -> None:
        self.assert_fails("ELF64", self.write("liba.so", make_elf(elf_class=1)))
        self.assert_fails("little-endian", self.write("liba.so", make_elf(data=2)))

    # Which libraries count

    def test_other_architectures_are_skipped_and_reported(self) -> None:
        self.write("x86_64/liba.so", make_elf((0x1000,), machine=EM_X86_64))
        self.write("armeabi-v7a/liba.so", make_elf((0x1000,), machine=EM_ARM, elf_class=1))
        self.write("arm64-v8a/liba.so", make_elf())
        output = self.assert_passes(self.tmp)
        self.assertEqual(output.count("SKIP"), 2, output)

    def test_only_other_architectures_is_not_a_pass(self) -> None:
        self.assert_fails(
            "no arm64", self.write("liba.so", make_elf(machine=EM_X86_64))
        )

    def test_other_architecture_in_an_arm64_folder_fails(self) -> None:
        self.write("arm64-v8a/liba.so", make_elf())
        self.write("arm64-v8a/libb.so", make_elf(machine=EM_X86_64))
        self.assert_fails("libb.so", self.tmp)

    # Directories

    def test_directory_is_searched_recursively(self) -> None:
        self.write("liba.so", make_elf())
        self.write("deep/er/libbad.so", make_elf((0x1000,)))
        self.assert_fails("libbad.so", self.tmp)

    def test_directory_reports_every_bad_library(self) -> None:
        self.write("libone.so", make_elf((0x1000,)))
        self.write("libtwo.so", b"junk")
        output = self.assert_fails("libone.so", self.tmp)
        self.assertIn("libtwo.so", output)

    def test_directory_ignores_files_that_are_not_libraries(self) -> None:
        self.write("liba.so", make_elf())
        self.write("notes.txt", b"junk")
        self.assert_passes(self.tmp)

    def test_library_extension_is_not_case_sensitive(self) -> None:
        self.write("liba.so", make_elf())
        self.write("LIBB.SO", make_elf((0x1000,)))
        self.assert_fails("LIBB.SO", self.tmp)

    def test_empty_directory_fails(self) -> None:
        self.assert_fails("no arm64", self.tmp)

    # APKs and driver ZIPs

    def test_apk_with_stored_and_compressed_libraries(self) -> None:
        for compression in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            with self.subTest(compression=compression):
                entries = [("classes.dex", b"dex"), ("lib/arm64-v8a/liba.so", make_elf())]
                self.assert_passes(self.archive("app.apk", entries, compression))
                entries.append(
                    ("assets/gpu_drivers/x/libbad.so", make_elf((0x1000,)))
                )
                output = self.assert_fails(
                    "4096", self.archive("app.apk", entries, compression)
                )
                self.assertIn("assets/gpu_drivers/x/libbad.so", output)

    def test_driver_zip(self) -> None:
        good = [("meta.json", b"{}"), ("vulkan.test.so", make_elf())]
        self.assert_passes(self.archive("driver.zip", good))
        bad = [("meta.json", b"{}"), ("vulkan.test.so", make_elf((0x1000,)))]
        self.assert_fails("vulkan.test.so", self.archive("driver.zip", bad))

    def test_archive_without_libraries_fails(self) -> None:
        self.assert_fails("no arm64", self.archive("app.apk", [("classes.dex", b"dex")]))

    def test_malformed_library_inside_an_archive_fails(self) -> None:
        entries = [("liba.so", make_elf()), ("libbad.so", make_elf()[:100])]
        self.assert_fails("libbad.so", self.archive("driver.zip", entries))

    def test_file_that_is_not_a_zip_fails(self) -> None:
        for name in ("app.apk", "driver.zip"):
            with self.subTest(name=name):
                self.assert_fails(name, self.write(name, b"not a zip"))

    def test_truncated_archive_fails(self) -> None:
        path = self.archive("driver.zip", [("liba.so", make_elf())])
        path.write_bytes(path.read_bytes()[:-30])
        self.assert_fails("driver.zip", path)

    def test_corrupt_archive_data_fails(self) -> None:
        # The damaged byte is in the segment body, so only the ZIP checksum can notice it.
        path = self.archive("driver.zip", [("liba.so", make_elf())], zipfile.ZIP_STORED)
        data = bytearray(path.read_bytes())
        start = data.index(b"\x7fELF")
        data[start + len(make_elf()) - 1] ^= 0xFF
        path.write_bytes(bytes(data))
        self.assert_fails("liba.so", path)

    def test_corrupt_compressed_data_fails(self) -> None:
        path = self.archive("driver.zip", [("liba.so", make_elf())])
        data = bytearray(path.read_bytes())
        start = 30 + len("liba.so")
        data[start : start + 8] = b"\xff" * 8
        path.write_bytes(bytes(data))
        self.assert_fails("liba.so", path)

    def test_encrypted_library_fails(self) -> None:
        path = self.archive("driver.zip", [("liba.so", make_elf())], zipfile.ZIP_STORED)
        data = bytearray(path.read_bytes())
        data[6] |= 1  # Local header flags
        data[data.index(b"PK\x01\x02") + 8] |= 1  # Central directory flags
        path.write_bytes(bytes(data))
        self.assert_fails("liba.so", path)

    # Command line

    def test_missing_path_fails(self) -> None:
        self.assert_fails("missing", self.tmp / "missing")

    def test_unsupported_file_type_fails(self) -> None:
        self.assert_fails("notes.txt", self.write("notes.txt", b"junk"))

    def test_every_input_needs_a_library(self) -> None:
        good = self.write("good/liba.so", make_elf())
        empty = self.tmp / "empty"
        empty.mkdir()
        output = self.assert_fails("no arm64", good, empty)
        self.assertIn("empty", output)

    def test_a_bad_first_input_is_not_hidden_by_a_good_second_one(self) -> None:
        bad = self.write("bad/liba.so", make_elf((0x1000,)))
        good = self.write("good/liba.so", make_elf())
        self.assert_fails("4096", bad, good)

    def test_process_exit_codes(self) -> None:
        good = self.write("good.so", make_elf())
        bad = self.write("bad.so", make_elf((0x1000,)))
        for arguments, expected in (([good], 0), ([bad], 1), ([], 2)):
            with self.subTest(expected=expected):
                result = subprocess.run(
                    [sys.executable, str(TOOL), *map(str, arguments)],
                    stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT,
                )
                self.assertEqual(result.returncode, expected, result.stdout)


if __name__ == "__main__":
    unittest.main()
