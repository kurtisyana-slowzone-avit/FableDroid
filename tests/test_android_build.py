"""Offline tests for tools/android/build.py. They need no Android SDK, device or game files."""
import contextlib
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest import mock

SCRIPT = Path(__file__).resolve().parent.parent / "tools/android/build.py"
spec = importlib.util.spec_from_file_location("android_build", SCRIPT)
build = importlib.util.module_from_spec(spec)
spec.loader.exec_module(build)


class TempCase(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.dir = Path(temp.name)

    def write(self, name, data=b""):
        path = self.dir / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path


class FindToolsTest(TempCase):
    def test_sdk_locations_are_tried_in_order(self):
        for name in ("first", "second", "local/Android/Sdk", "home/Android/Sdk"):
            (self.dir / name).mkdir(parents=True)
        env = {"ANDROID_HOME": str(self.dir / "first"), "ANDROID_SDK_ROOT": str(self.dir / "second"),
               "LOCALAPPDATA": str(self.dir / "local")}
        home = self.dir / "home"
        self.assertEqual(build.find_android_sdk(env, home), self.dir / "first")
        env["ANDROID_HOME"] = str(self.dir / "missing")
        self.assertEqual(build.find_android_sdk(env, home), self.dir / "second")
        del env["ANDROID_SDK_ROOT"]
        self.assertEqual(build.find_android_sdk(env, home), self.dir / "local/Android/Sdk")
        self.assertEqual(build.find_android_sdk({}, home), self.dir / "home/Android/Sdk")
        with self.assertRaisesRegex(build.BuildError, "Android SDK not found"):
            build.find_android_sdk({}, self.dir)

    def test_only_the_pinned_ndk_is_accepted(self):
        self.write("ndk/30.0.1/build/cmake/android.toolchain.cmake")
        with self.assertRaisesRegex(build.BuildError, build.NDK_VERSION):
            build.find_ndk(self.dir)
        self.write(f"ndk/{build.NDK_VERSION}/build/cmake/android.toolchain.cmake")
        self.assertEqual(build.find_ndk(self.dir).name, build.NDK_VERSION)

    def test_cmake_falls_back_to_the_newest_one_in_the_sdk(self):
        for version in ("3.22.1", "4.1.2", "4.1.10"):
            self.write(f"cmake/{version}/bin/cmake{build.EXE}")
            self.write(f"cmake/{version}/bin/ninja{build.EXE}")
        old_on_path = self.write(f"path/cmake{build.EXE}")

        def version(command, check=True):
            folder = Path(command[0]).parent
            return f"cmake version {'3.24.0' if folder.name == 'path' else folder.parent.name}"

        with mock.patch.object(build, "capture", version):
            with mock.patch.object(build.shutil, "which", return_value=str(old_on_path)):
                self.assertEqual(build.find_cmake(self.dir).parent.parent.name, "4.1.10")
        with mock.patch.object(build.shutil, "which", return_value=None):
            self.assertEqual(build.find_ninja(self.dir).parent.parent.name, "4.1.10")
            with self.assertRaisesRegex(build.BuildError, "CMake 3.25"):
                build.find_cmake(self.dir / "empty")

    def test_jdk_version_comes_from_its_release_file(self):
        self.write(f"jdk/bin/java{build.EXE}")
        self.assertIsNone(build.jdk_major(self.dir / "jdk"))
        self.write("jdk/release", b'IMPLEMENTOR="x"\nJAVA_VERSION="21.0.12"\n')
        self.assertEqual(build.jdk_major(self.dir / "jdk"), 21)
        self.assertEqual(build.find_jdk({"JAVA_HOME": str(self.dir / "jdk")}), self.dir / "jdk")
        self.write("jdk/release", b'JAVA_VERSION="17.0.1"\n')
        self.assertEqual(build.jdk_major(self.dir / "jdk"), 17)


class FoldersTest(TempCase):
    @unittest.skipUnless(build.WINDOWS, "read-only folders only matter on Windows")
    def test_read_only_folders_can_be_deleted_afterwards(self):
        folder = self.dir / "out/lib"
        folder.mkdir(parents=True)
        build.os.chmod(folder, build.stat.S_IREAD)
        self.assertTrue(folder.stat().st_file_attributes & build.stat.FILE_ATTRIBUTE_READONLY)
        build.clear_read_only_folders(self.dir)
        self.assertFalse(folder.stat().st_file_attributes & build.stat.FILE_ATTRIBUTE_READONLY)


class ConfigureTest(TempCase):
    def configure(self, *command, force=False):
        ran = []

        def run_command(cmd):
            ran.append(cmd)
            self.write("build.ninja")

        with contextlib.redirect_stdout(io.StringIO()):
            build.configure_if_needed(list(command), self.dir, run_command, force)
        return bool(ran)

    def test_runs_only_for_new_settings_or_when_forced(self):
        self.assertTrue(self.configure("cmake", "-DA=1"))
        self.assertFalse(self.configure("cmake", "-DA=1"))
        self.assertTrue(self.configure("cmake", "-DA=1", force=True))
        self.assertTrue(self.configure("cmake", "-DA=2"))
        (self.dir / "build.ninja").unlink()
        self.assertTrue(self.configure("cmake", "-DA=2"))

    def test_a_failed_setup_is_not_remembered(self):
        self.configure("cmake", "-DA=1")
        with self.assertRaises(build.BuildError):
            build.configure_if_needed(["cmake", "-DA=2"], self.dir,
                                      mock.Mock(side_effect=build.BuildError("failed")))
        self.assertTrue(self.configure("cmake", "-DA=1"))


class GameFileTest(TempCase):
    def check(self, data, compatible=True):
        catalog = self.write("versions.json", json.dumps({"versions": [{
            "hash": hashlib.sha256(b"game").hexdigest().upper(), "name": "Edition",
            "compatible": compatible, "reason": "Wrong disc."}]}).encode())
        return build.check_xex(self.write("default.xex", data), catalog)

    def test_supported(self):
        self.assertEqual(self.check(b"game"), "Edition")

    def test_unsupported_and_unknown(self):
        with self.assertRaisesRegex(build.BuildError, r"not supported \(Edition\): Wrong disc"):
            self.check(b"game", compatible=False)
        with self.assertRaisesRegex(build.BuildError, "not a supported game version"):
            self.check(b"other")

    def test_missing_file_stops_the_build_with_one_line(self):
        error = io.StringIO()
        with mock.patch.multiple(build, find_android_sdk=mock.DEFAULT, find_ndk=mock.DEFAULT,
                                 find_cmake=mock.DEFAULT, find_ninja=mock.DEFAULT, find_jdk=mock.DEFAULT,
                                 ROOT=self.dir), contextlib.redirect_stderr(error):
            self.assertEqual(build.main([]), 1)
        self.assertRegex(error.getvalue(), r"\Aerror: default\.xex not found: .*\n\Z")


class CodegenTest(TempCase):
    def test_sync_leaves_unchanged_files_alone(self):
        self.write("new/fable_2_a.cpp", b"same")
        self.write("new/fable_2_b.cpp", b"new")
        self.write("new/sources.cmake", b"list")
        same = self.write("old/fable_2_a.cpp", b"same")
        self.write("old/fable_2_b.cpp", b"old")
        self.write("old/fable_2_gone.cpp")
        self.write("old/recomp_patches.stamp")
        before = same.stat().st_mtime_ns
        self.assertEqual(build.sync_generated(self.dir / "new", self.dir / "old"), 2)
        self.assertEqual(same.stat().st_mtime_ns, before)
        self.assertEqual(sorted(p.name for p in (self.dir / "old").iterdir()),
                         ["fable_2_a.cpp", "fable_2_b.cpp", "recomp_patches.stamp", "sources.cmake"])

    def device(self, listing, abis="arm64-v8a", serial=None):
        def capture(command, check=True):
            return listing if command[-1] == "devices" else abis

        env = {"ANDROID_SERIAL": serial} if serial else {}
        with mock.patch.object(build, "capture", capture), mock.patch.dict(build.os.environ, env):
            if not serial:
                build.os.environ.pop("ANDROID_SERIAL", None)
            return build.find_device(Path("adb"))

    def test_device_choice(self):
        listing = "List of devices attached\nAAA\tunauthorized\nBBB\tdevice\nCCC\tdevice\n"
        self.assertEqual(self.device(listing), "BBB")
        self.assertEqual(self.device(listing, serial="CCC"), "CCC")
        for bad in ({"serial": "AAA"}, {"serial": "ZZZ"}, {"abis": "x86_64"}):
            with self.assertRaisesRegex(build.BuildError, "no arm64 Android device"):
                self.device(listing, **bad)

    def test_no_compiler_and_no_device_is_reported_together(self):
        with mock.patch.multiple(build, host_compiler_problem=lambda: "clang++ is not on PATH",
                                 GENERATED=self.dir, find_adb=mock.DEFAULT,
                                 find_device=mock.Mock(side_effect=build.BuildError("no device"))):
            with self.assertRaisesRegex(build.BuildError, r"clang\+\+ is not on PATH, and no device"):
                build.choose_codegen("auto", self.dir)
            with self.assertRaisesRegex(build.BuildError, "for this computer: clang"):
                build.choose_codegen("host", self.dir)

    def test_device_folder_is_deleted_when_generation_fails(self):
        for name in ("rexglue", "librexruntime.so", "libSDL3.so"):
            self.write(f"runtime/{name}")
        self.write("default.xex")
        lib = "toolchains/llvm/prebuilt/host/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so"
        self.write(f"ndk/{lib}")
        commands = []

        def capture(command, check=True):
            commands.append(" ".join(map(str, command)))
            if "./rexglue" in commands[-1]:
                raise build.BuildError("adb failed: bad manifest")
            return ""

        with mock.patch.multiple(build, ROOT=self.dir, RUNTIME=self.dir / "runtime", capture=capture,
                                 find_android_sdk=mock.DEFAULT, find_adb=lambda sdk: Path("adb"),
                                 find_device=lambda adb: "AAA", find_ndk=lambda sdk: self.dir / "ndk"):
            with contextlib.redirect_stdout(io.StringIO()):
                with self.assertRaisesRegex(build.BuildError, "bad manifest"):
                    build.generate_on_device()
        self.assertTrue(commands[-1].endswith(f"shell rm -rf {build.DEVICE_DIR}"), commands[-1])


if __name__ == "__main__":
    unittest.main()
