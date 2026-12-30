#!/usr/bin/env python3
"""Build and run the standalone native tests (no game files, GPU, SDL or audio device needed)."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys


ROOT = Path(__file__).resolve().parent.parent
NATIVE = ROOT / "tests" / "native"
OUT = ROOT / "out" / "tests" / "runtime-unit-tests"
DEFAULT_SDK = ROOT / "thirdparty" / "rexglue-sdk"
WINDOWS_CLANG = Path(r"C:\Program Files\LLVM\bin\clang++.exe")
XEX_PROFILES = ("goty-compatible", "goty-us-eu", "goty-german")


def find_clang() -> str | None:
    """Find clang++ on PATH or, on Windows, in LLVM's default folder (as build.cmd does)."""
    found = shutil.which("clang++")
    if found is None and os.name == "nt" and WINDOWS_CLANG.is_file():
        found = str(WINDOWS_CLANG)
    return found


def native_tests(sdk: Path) -> list[tuple[str, list[str]]]:
    """Return each test's name and its compiler arguments, without the compiler and output."""
    sdk_include = f"-I{sdk / 'include'}"
    tests = [
        ("audio", [sdk_include, str(NATIVE / "test_clocked_audio_sink.cpp")]),
        (
            "limiter",
            [
                sdk_include,
                str(NATIVE / "test_frame_limiter.cpp"),
                str(sdk / "src" / "graphics" / "frame_limiter.cpp"),
            ],
        ),
        ("meter", [sdk_include, str(NATIVE / "test_guest_frame_meter.cpp")]),
        # The GPU report's JSON encoder and file writer, without Vulkan or a GPU.
        (
            "gpu-report",
            [
                sdk_include,
                str(NATIVE / "test_gpu_report.cpp"),
                str(sdk / "src" / "ui" / "vulkan" / "gpu_report.cpp"),
            ],
        ),
        # The persistent VkPipelineCache file format, without Vulkan or a GPU.
        (
            "pipeline-cache-file",
            [
                sdk_include,
                str(NATIVE / "test_pipeline_cache_file.cpp"),
                str(sdk / "src" / "graphics" / "vulkan" / "pipeline_cache_store.cpp"),
            ],
        ),
        # Table-driven Vulkan startup requirements check, without Vulkan or a GPU.
        (
            "vulkan-requirements",
            [
                sdk_include,
                str(NATIVE / "test_vulkan_requirements.cpp"),
                str(sdk / "src" / "ui" / "vulkan" / "requirements.cpp"),
            ],
        ),
        # Downlevel Vulkan capability masking, without Vulkan or a GPU.
        (
            "vulkan-capability-mask",
            [
                sdk_include,
                str(NATIVE / "test_vulkan_capability_mask.cpp"),
                str(sdk / "src" / "ui" / "vulkan" / "capability_mask.cpp"),
            ],
        ),
        # Vulkan driver quirk registry matching and cvar overrides, without Vulkan or a GPU.
        (
            "driver-quirks",
            [
                sdk_include,
                str(NATIVE / "test_driver_quirks.cpp"),
                str(sdk / "src" / "ui" / "vulkan" / "driver_quirks.cpp"),
            ],
        ),
        # Links the SDK's real keybinds.cpp. The extra SDK include paths are its own
        # thirdparty headers, used by its cvar and ppc/context headers. As in the
        # CMake builds, src/core holds fable2_config.h, and the SDK's logging
        # headers need the compiled fmt library.
        (
            "map",
            [
                sdk_include,
                f"-I{sdk / 'thirdparty' / 'fmt' / 'include'}",
                f"-I{sdk / 'thirdparty' / 'simde'}",
                f"-I{sdk / 'thirdparty' / 'spdlog' / 'include'}",
                f"-I{ROOT}",
                f"-I{ROOT / 'src' / 'core'}",
                str(NATIVE / "test_keyboard_gamepad_map.cpp"),
                str(sdk / "src" / "ui" / "keybinds.cpp"),
                str(sdk / "thirdparty" / "fmt" / "src" / "format.cc"),
            ],
        ),
    ]
    if os.name != "nt":
        # Links the SDK's real threading_posix.cpp, which Windows builds do not use.
        core = sdk / "src" / "core"
        tests.append(
            (
                "event-handoff",
                [
                    sdk_include,
                    f"-I{sdk / 'thirdparty' / 'cli11' / 'include'}",
                    f"-I{sdk / 'thirdparty' / 'disruptorplus' / 'include'}",
                    f"-I{sdk / 'thirdparty' / 'fmt' / 'include'}",
                    f"-I{sdk / 'thirdparty' / 'simde'}",
                    f"-I{sdk / 'thirdparty' / 'spdlog' / 'include'}",
                    f"-I{sdk / 'thirdparty' / 'tomlplusplus' / 'include'}",
                    str(NATIVE / "test_event_handoff.cpp"),
                    str(core / "threading_posix.cpp"),
                    str(core / "threading.cpp"),
                    str(core / "timer_queue.cpp"),
                    str(core / "clock.cpp"),
                    str(core / "clock_posix.cpp"),
                    str(core / "cvar.cpp"),
                    str(core / "logging.cpp"),
                    str(core / "platform" / "env_posix.cpp"),
                    str(sdk / "thirdparty" / "fmt" / "src" / "format.cc"),
                    "-pthread",
                    "-ldl",
                ],
            )
        )
    for profile in XEX_PROFILES:
        # The quotes are part of the macro's value. There is no shell to remove them.
        tests.append(
            (
                f"xex-{profile}",
                [f'-DFABLE2_BUILD_PROFILE="{profile}"', str(NATIVE / "test_xex_verify.cpp")],
            )
        )
    remote_args = [
        f"-I{NATIVE / 'remote_control_stubs'}",
        f"-I{ROOT / 'src' / 'diagnostics'}",
        f"-I{ROOT / 'src' / 'input'}",
        str(NATIVE / "test_remote_control_server.cpp"),
    ]
    if os.name != "nt":
        remote_args.append("-pthread")
    tests.append(("remote-control-server", remote_args))
    return tests


def run_step(name: str, step: str, command: list[str]) -> bool:
    """Run one command and report a failure by test name."""
    print(f"[{name}] {step}", flush=True)
    code = subprocess.run(command).returncode
    if code != 0:
        print(f"FAILED: {name} ({step}, exit code {code})", file=sys.stderr, flush=True)
    return code == 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "sdk",
        nargs="?",
        type=Path,
        default=DEFAULT_SDK,
        help="patched SDK source tree (default: thirdparty/rexglue-sdk)",
    )
    sdk = parser.parse_args(argv).sdk.resolve()

    version_check = [sys.executable, str(ROOT / "tools" / "generate_game_versions.py"), "--check"]
    if not run_step("version-table", "check", version_check):
        return 1

    clang = find_clang()
    if clang is None:
        print("FAILED: clang++ not found; install LLVM or add clang++ to PATH", file=sys.stderr)
        return 1

    OUT.mkdir(parents=True, exist_ok=True)
    suffix = ".exe" if os.name == "nt" else ""
    tests = native_tests(sdk)
    for name, arguments in tests:
        binary = OUT / f"{name}{suffix}"
        build = [clang, "-std=c++23", *arguments, "-o", str(binary)]
        if not run_step(name, "build", build) or not run_step(name, "run", [str(binary)]):
            return 1

    print(f"All {len(tests)} native tests passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
