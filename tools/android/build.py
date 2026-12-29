#!/usr/bin/env python3
"""Build the Android APK from a clone with a supported default.xex in the repo root.

Works on Windows, Linux and macOS and needs the Android SDK with NDK 29.0.14206865,
CMake 3.25+, Ninja and JDK 21. Everything is found automatically.

The game code is generated from default.xex by the `rexglue` tool. It has to be built from
the patched SDK in this repo: the official rexglue release does not emit the memory barriers
that ARM needs. The tool is built for this computer when a C++ compiler is available.
Otherwise the Android copy, which the SDK build produces anyway, runs on a connected arm64
device over adb. Its working folder on the device, including default.xex, is deleted afterwards.
"""

from __future__ import annotations

import argparse
import filecmp
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
SDK_SOURCE = ROOT / "thirdparty/rexglue-sdk"
RUNTIME = SDK_SOURCE / "out/linux-arm64"
BUILD_DIR = ROOT / "out/android-arm64"
GENERATED = ROOT / "generated/default"
JNI_LIBS = ROOT / "android/app/src/main/jniLibs/arm64-v8a"

NDK_VERSION = "29.0.14206865"
MIN_CMAKE = (3, 25)
JDK_MAJOR = 21
API_LEVEL = 31
# Everything package_native.py ships next to the game library, plus the code generator.
RUNTIME_TARGETS = ("rexruntime", "rexgpu-xenos", "SDL3-shared", "main_hook", "hook_impl",
                   "file_redirect_hook", "gsl_alloc_hook", "rexglue")
WINDOWS = os.name == "nt"
EXE = ".exe" if WINDOWS else ""

DEVICE_DIR = "/data/local/tmp/fable2-codegen"
# The command-line tool never calls these, but the runtime cannot reserve guest memory on
# Android without them. (The app calls them from its SDL entry point.)
DEVICE_INIT_SOURCE = """
namespace rex { namespace memory { void AndroidInitialize(); }
                namespace thread { void AndroidInitialize(); } }
__attribute__((constructor)) static void init() {
  rex::memory::AndroidInitialize();
  rex::thread::AndroidInitialize();
}
"""


class BuildError(RuntimeError):
    """A problem the person running the build can act on. Shown as one line."""


# --- Finding tools ------------------------------------------------------------------------

def version_tuple(text: str) -> tuple[int, ...]:
    match = re.search(r"\d+(?:\.\d+)+", text)
    return tuple(int(part) for part in match.group().split(".")) if match else ()


def find_android_sdk(env=os.environ, home: Path | None = None) -> Path:
    home = home or Path.home()
    candidates = [Path(env[name]) for name in ("ANDROID_HOME", "ANDROID_SDK_ROOT") if env.get(name)]
    if env.get("LOCALAPPDATA"):
        candidates.append(Path(env["LOCALAPPDATA"]) / "Android/Sdk")
    candidates += [home / "Library/Android/sdk", home / "Android/Sdk"]
    for path in candidates:
        if path.is_dir():
            return path
    raise BuildError("Android SDK not found: install it with Android Studio or set ANDROID_HOME")


def find_ndk(sdk: Path) -> Path:
    ndk = sdk / "ndk" / NDK_VERSION
    if not (ndk / "build/cmake/android.toolchain.cmake").is_file():
        raise BuildError(f"NDK {NDK_VERSION} not found in {sdk / 'ndk'}: install that exact version "
                         "with Android Studio's SDK Manager")
    return ndk


def sdk_cmake_dirs(sdk: Path) -> list[Path]:
    found = [path for path in (sdk / "cmake").glob("*/bin") if version_tuple(path.parent.name)]
    return sorted(found, key=lambda path: version_tuple(path.parent.name), reverse=True)


def find_cmake(sdk: Path) -> Path:
    on_path = shutil.which("cmake")
    candidates = ([Path(on_path)] if on_path else []) + [d / f"cmake{EXE}" for d in sdk_cmake_dirs(sdk)]
    for cmake in candidates:
        if cmake.is_file() and version_tuple(capture([cmake, "--version"])) >= MIN_CMAKE:
            return cmake
    raise BuildError("CMake 3.25 or newer not found: install it with Android Studio's SDK Manager "
                     "or put it on PATH")


def find_ninja(sdk: Path) -> Path:
    on_path = shutil.which("ninja")
    for ninja in ([Path(on_path)] if on_path else []) + [d / f"ninja{EXE}" for d in sdk_cmake_dirs(sdk)]:
        if ninja.is_file():
            return ninja
    raise BuildError("Ninja not found: install CMake with Android Studio's SDK Manager or put ninja on PATH")


def jdk_major(home: Path) -> int | None:
    try:
        match = re.search(r'^JAVA_VERSION="(\d+)', (home / "release").read_text(errors="replace"), re.M)
    except OSError:
        return None
    return int(match.group(1)) if match and (home / f"bin/java{EXE}").is_file() else None


def find_jdk(env=os.environ) -> Path:
    candidates = [Path(env["JAVA_HOME"])] if env.get("JAVA_HOME") else []
    if WINDOWS:
        programs = Path(env.get("ProgramFiles", r"C:\Program Files"))
        candidates.append(programs / "Android/Android Studio/jbr")
        candidates += sorted(programs.glob("*/jdk-21*"))
    else:
        candidates += [Path("/Applications/Android Studio.app/Contents/jbr/Contents/Home"),
                       Path("/opt/android-studio/jbr"), Path.home() / "android-studio/jbr"]
        candidates += sorted(Path("/usr/lib/jvm").glob("*21*"))
        candidates += sorted(Path("/Library/Java/JavaVirtualMachines").glob("*21*/Contents/Home"))
    for home in candidates:
        if jdk_major(home) == JDK_MAJOR:
            return home
    raise BuildError(f"JDK {JDK_MAJOR} not found: set JAVA_HOME to one or install Android Studio")


def check_xex(path: Path, catalog: Path) -> str:
    """Return the name of the supported game version, or explain why it cannot be used."""
    if not path.is_file():
        raise BuildError(f"default.xex not found: copy it from your own game to {path}")
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    versions = json.loads(catalog.read_text(encoding="utf-8"))["versions"]
    for version in versions:
        if version["hash"].lower() == digest.hexdigest():
            if version["compatible"]:
                return version["name"]
            raise BuildError(f"default.xex is not supported ({version['name']}): {version['reason']}")
    raise BuildError(f"default.xex is not a supported game version (SHA-256 {digest.hexdigest()})")


# --- Running commands ---------------------------------------------------------------------

def capture(command: list, check: bool = True) -> str:
    result = subprocess.run([str(part) for part in command], stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
    output = result.stdout.decode("utf-8", errors="replace").strip()
    if check and result.returncode:
        last = output.splitlines()[-1] if output else f"exit code {result.returncode}"
        raise BuildError(f"{Path(str(command[0])).name} failed: {last}")
    return output


def run(what: str, command: list, cwd: Path = ROOT, env: dict | None = None) -> None:
    sys.stdout.flush()
    code = subprocess.run([str(part) for part in command], cwd=cwd, env=env).returncode
    if code:
        raise BuildError(f"{what} failed (exit code {code}), see the output above")


def remove_tree(path: Path) -> None:
    def make_writable(function, name, _error):
        os.chmod(name, stat.S_IWRITE)
        function(name)

    if path.exists():
        shutil.rmtree(path, onerror=make_writable)


def clear_read_only_folders(root: Path) -> None:
    """Gradle cannot replace folders that Windows (or a sync tool) has marked read-only."""
    if WINDOWS:
        for folder, _, _ in os.walk(root):
            os.chmod(folder, stat.S_IREAD | stat.S_IWRITE)


# --- Code generation ----------------------------------------------------------------------

def host_preset() -> str:
    system = {"Windows": "win", "Darwin": "mac", "Linux": "linux"}.get(platform.system())
    if not system:
        raise BuildError(f"unsupported build computer: {platform.system()}")
    arm = platform.machine().lower() in ("arm64", "aarch64")
    return f"{system}-{'arm64' if arm else 'amd64'}"


def host_compiler_problem() -> str | None:
    """Why the code generator cannot be compiled for this computer, or None if it can."""
    if not shutil.which("clang++"):
        return "clang++ is not on PATH"
    if WINDOWS:
        kits = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Windows Kits/10/Include"
        if not any(kits.glob("*/ucrt/crtdbg.h")):
            return "the Windows SDK is not installed"
    return None


def find_adb(sdk: Path) -> Path:
    adb = sdk / f"platform-tools/adb{EXE}"
    if not adb.is_file():
        raise BuildError("adb not found: install Android SDK Platform-Tools with the SDK Manager")
    return adb


def find_device(adb: Path) -> str:
    """Return the serial of the arm64 device to use. ANDROID_SERIAL picks one of several."""
    lines = [line.split() for line in capture([adb, "devices"]).splitlines()]
    ready = [parts[0] for parts in lines if len(parts) == 2 and parts[1] == "device"]
    wanted = os.environ.get("ANDROID_SERIAL")
    for serial in [wanted] if wanted in ready else [] if wanted else ready:
        if "arm64-v8a" in capture([adb, "-s", serial, "shell", "getprop", "ro.product.cpu.abilist64"]):
            return serial
    raise BuildError("no arm64 Android device is connected with USB debugging allowed")


def sync_generated(source: Path, target: Path) -> int:
    """Copy new and changed files only, so unchanged code is not compiled again."""
    target.mkdir(parents=True, exist_ok=True)
    names = {path.name for path in source.iterdir()}
    for old in target.glob("fable_2_*"):
        if old.name not in names:
            old.unlink()
    changed = 0
    for path in source.iterdir():
        if not (target / path.name).is_file() or not filecmp.cmp(path, target / path.name, shallow=False):
            shutil.copyfile(path, target / path.name)
            changed += 1
    return changed


def generate_on_device() -> None:
    sdk = find_android_sdk()
    adb = [find_adb(sdk), "-s", find_device(find_adb(sdk))]
    toolchain = next((find_ndk(sdk) / "toolchains/llvm/prebuilt").iterdir())
    needed = [RUNTIME / "rexglue", RUNTIME / "librexruntime.so", RUNTIME / "libSDL3.so",
              toolchain / "sysroot/usr/lib/aarch64-linux-android/libc++_shared.so",
              ROOT / "default.xex", *sorted(ROOT.glob("fable*.toml"))]
    for path in needed:
        if not path.is_file():
            raise BuildError(f"{path} is missing: run the build without --skip-sdk")
    print("Generating the game code on the connected device", flush=True)
    with tempfile.TemporaryDirectory(prefix="fable2-codegen-") as temp_name:
        temp = Path(temp_name)
        (temp / "init.cpp").write_text(DEVICE_INIT_SOURCE)
        capture([toolchain / f"bin/clang++{EXE}", f"--target=aarch64-linux-android{API_LEVEL}", "-shared",
                 "-fPIC", temp / "init.cpp", "-o", temp / "libinit.so", f"-L{RUNTIME}", "-lrexruntime"])
        try:
            capture([*adb, "shell", f"rm -rf {DEVICE_DIR} && mkdir -p {DEVICE_DIR}/generated/default"])
            capture([*adb, "push", *needed, temp / "libinit.so", f"{DEVICE_DIR}/"])
            capture([*adb, "shell", f"cd {DEVICE_DIR} && chmod 755 rexglue && LD_LIBRARY_PATH={DEVICE_DIR} "
                     f"LD_PRELOAD={DEVICE_DIR}/libinit.so ./rexglue codegen {DEVICE_DIR}/fable_2_manifest.toml"])
            capture([*adb, "pull", f"{DEVICE_DIR}/generated/default", temp / "default"])
        finally:
            # Never leave a copy of the game behind.
            capture([*adb, "shell", f"rm -rf {DEVICE_DIR}"])
        depfile = temp / "default/codegen.d"
        if not depfile.is_file() or not (temp / "default/sources.cmake").is_file():
            raise BuildError("the code generator did not produce the expected files")
        depfile.write_text(depfile.read_text().replace(DEVICE_DIR, ROOT.as_posix()))
        changed = sync_generated(temp / "default", GENERATED)
    (GENERATED / "codegen.build.stamp").touch()
    print(f"Generated code: {changed} new or changed files")


def device_tool() -> Path:
    """A launcher that CMake can call like the host tool, so Ninja decides when to generate."""
    tool = ROOT / "out/tooling" / ("device-codegen.cmd" if WINDOWS else "device-codegen")
    command = f'"{sys.executable}" "{Path(__file__).resolve()}" --generate-on-device'
    text = f"@{command}\r\n" if WINDOWS else f"#!/bin/sh\nexec {command}\n"
    if not tool.is_file() or tool.read_bytes() != text.encode():
        tool.parent.mkdir(parents=True, exist_ok=True)
        tool.write_bytes(text.encode())
        tool.chmod(0o755)
    return tool


def choose_codegen(mode: str, sdk: Path, clean: bool = False) -> str:
    """Decide between "host" and "device" before anything slow runs."""
    if mode in ("auto", "host"):
        problem = host_compiler_problem()
        if problem is None:
            return "host"
        if mode == "host":
            raise BuildError(f"cannot build the code generator for this computer: {problem}")
    if not clean and (GENERATED / "codegen.build.stamp").is_file():
        return "device"  # Only needed again if an input changed, and checked then.
    try:
        find_device(find_adb(sdk))
    except BuildError as error:
        reason = f"{problem}, and " if mode == "auto" else ""
        raise BuildError(f"cannot generate the game code: {reason}{error}") from None
    return "device"


# --- Build --------------------------------------------------------------------------------

def android_cmake_args(ndk: Path, ninja: Path) -> list[str]:
    return ["-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={ninja.as_posix()}",
            f"-DCMAKE_TOOLCHAIN_FILE={(ndk / 'build/cmake/android.toolchain.cmake').as_posix()}",
            "-DANDROID_ABI=arm64-v8a", f"-DANDROID_PLATFORM=android-{API_LEVEL}", "-DANDROID_STL=c++_shared",
            "-DCMAKE_BUILD_TYPE=Release", "-DREXGLUE_USE_VULKAN=ON", "-DREXGLUE_ENABLE_FIDELITYFX=OFF",
            "-DREXGLUE_ENABLE_TRACY=OFF"]


def configure_if_needed(command: list, build_dir: Path, run_command, force: bool = False) -> None:
    """Run CMake only for new settings: each run stamps the time into a header and recompiles its users.

    Ninja runs CMake again by itself when a CMake file changes.
    """
    record = build_dir / "configure-command.txt"
    wanted = "\n".join(str(part) for part in command)
    if not force and (build_dir / "build.ninja").is_file() and record.is_file() \
            and record.read_text(encoding="utf-8") == wanted:
        print("Already set up")
        return
    record.unlink(missing_ok=True)
    run_command(command)
    record.write_text(wanted, encoding="utf-8")


class Timer:
    def __init__(self) -> None:
        self.stages: list[tuple[str, float]] = []

    def stage(self, name: str, action) -> None:
        print(f"\n=== {name}", flush=True)
        start = time.monotonic()
        action()
        self.stages.append((name, time.monotonic() - start))

    def report(self) -> str:
        rows = [*self.stages, ("Total", sum(seconds for _, seconds in self.stages))]
        return "\n".join(f"  {name:<18}{int(seconds) // 60:>4} min {int(seconds) % 60:02d} s"
                         for name, seconds in rows)


def built_apk(kind: str) -> Path:
    folder = ROOT / "android/app/build/outputs/apk" / kind
    metadata = json.loads((folder / "output-metadata.json").read_text(encoding="utf-8"))
    return folder / metadata["elements"][0]["outputFile"]


def build(args: argparse.Namespace) -> None:
    sdk = find_android_sdk()
    ndk = find_ndk(sdk)
    cmake = find_cmake(sdk)
    ninja = find_ninja(sdk)
    jdk = find_jdk()
    game = check_xex(ROOT / "default.xex", ROOT / "constants/game_versions.json")
    codegen = choose_codegen(args.codegen, sdk, args.clean)
    if args.clean:
        for path in (BUILD_DIR, RUNTIME, GENERATED, JNI_LIBS):
            remove_tree(path)
    print(f"Game:    {game}\nNDK:     {ndk}\nCMake:   {cmake}\nNinja:   {ninja}\nJDK:     {jdk}\n"
          f"Codegen: {'this computer' if codegen == 'host' else 'connected Android device'}")

    jobs = ["--parallel", str(args.jobs)] if args.jobs else []
    env = {**os.environ, "ANDROID_HOME": str(sdk), "JAVA_HOME": str(jdk)}
    env["PATH"] = os.pathsep.join([str(ninja.parent), env.get("PATH", "")])
    preset = host_preset()
    host_tool = SDK_SOURCE / f"out/{preset}/Release/rexglue{EXE}"
    timer = Timer()

    def sources() -> None:
        run("submodule update", ["git", "submodule", "update", "--init", "--recursive"])
        run("SDK patch", [sys.executable, ROOT / "tools/sdk_patch.py", "apply"])

    def host_codegen() -> None:
        run("code generator setup", [cmake, "--preset", preset], SDK_SOURCE, env)
        run("code generator build", [cmake, "--build", f"out/build/{preset}", "--config", "Release",
                                     "--target", "rexglue", *jobs], SDK_SOURCE, env)

    def configure(force: bool = False) -> None:
        tool = host_tool if codegen == "host" else device_tool()
        if not tool.is_file():
            raise BuildError(f"{tool} is missing: run the build without --skip-sdk")
        command = [cmake, "-S", ".", "-B", BUILD_DIR, *android_cmake_args(ndk, ninja),
                   "-DREXGLUE_BUILD_TESTS=OFF", f"-DREXSDK_DIR={SDK_SOURCE.as_posix()}",
                   f"-DFABLE2_CODEGEN_TOOL={tool.as_posix()}"]
        configure_if_needed(command, BUILD_DIR, lambda cmd: run("build setup", cmd, env=env), force)

    def compile_targets(what: str, *targets: str) -> None:
        run(what, [cmake, "--build", BUILD_DIR, "--target", *targets, *jobs], env=env)

    def game_library() -> None:
        # On its own, so that nothing relinks the runtime while the generator uses it.
        first_time = not (GENERATED / "sources.cmake").is_file()
        compile_targets("code generation", "fable_2_codegen")
        if first_time:
            configure(force=True)  # CMake only learns the list of generated files once they exist.
        compile_targets("game library build", "fable_2")

    kind = "release" if args.release else "debug"

    def apk() -> None:
        run("packaging", [sys.executable, ROOT / "android/package_native.py"])
        run("version table", [sys.executable, ROOT / "android/generate_versions.py"])
        clear_read_only_folders(ROOT / "android/app/build")
        gradlew = ROOT / "android" / ("gradlew.bat" if WINDOWS else "gradlew")
        # Gradle's default of 512 MB is not enough to package the game libraries from scratch.
        run("Gradle", [gradlew, "-Dorg.gradle.jvmargs=-Xmx2g", f":app:assemble{kind.capitalize()}"], ROOT / "android", env)

    if not args.skip_sdk:
        timer.stage("Sources and patch", sources)
        if codegen == "host":
            timer.stage("Code generator", host_codegen)
    timer.stage("Build setup", configure)
    if not args.skip_sdk:
        timer.stage("Android runtime", lambda: compile_targets("Android runtime build", *RUNTIME_TARGETS))
    timer.stage("Game library", game_library)
    timer.stage("APK", apk)
    print(f"\n{timer.report()}\n\nAPK: {built_apk(kind)}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--release", action="store_true", help="build the release APK instead of the debug one")
    parser.add_argument("--clean", action="store_true", help="delete earlier Android build output first")
    parser.add_argument("--skip-sdk", action="store_true",
                        help="reuse the SDK runtime from the last build (and do not touch the submodule)")
    parser.add_argument("--jobs", type=int, metavar="N",
                        help="compile N files at a time (use a lower number if memory runs out)")
    parser.add_argument("--codegen", choices=("auto", "host", "device"), default="auto",
                        help="where to generate the game code (default: this computer if possible)")
    parser.add_argument("--generate-on-device", action="store_true", help=argparse.SUPPRESS)
    # CMake passes the host tool's own arguments along in that mode.
    args, extra = parser.parse_known_args(argv)
    if extra and not args.generate_on_device:
        parser.error(f"unrecognized arguments: {' '.join(extra)}")
    if args.clean and args.skip_sdk:
        parser.error("--clean also deletes the SDK runtime, so it cannot be used with --skip-sdk")
    try:
        if args.generate_on_device:
            generate_on_device()
        else:
            build(args)
    except (BuildError, OSError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
