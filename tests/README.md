# Source-only tests

From the repository root:

```cmd
python tools/generate_game_versions.py --check
python -m unittest discover -s tests -p test_*.py
dotnet run --project tests/Fable2.Launcher.ConfigTests -c Release
python tests/run_native_tests.py
```

Python tests also cover Debug/Release SDK staging with synthetic
files, including failure when Debug DLLs or import libraries are missing.
The native runner supports Windows, Linux and macOS, but hasn't been run on
macOS yet. It needs `clang++` with C++23 support, the patched SDK source and
three of the SDK's nested submodules, which the keyboard map test uses:

```sh
git submodule update --init thirdparty/rexglue-sdk
python tools/sdk_patch.py apply
git -C thirdparty/rexglue-sdk submodule update --init thirdparty/fmt thirdparty/simde thirdparty/spdlog
```

Windows also needs the MSVC build tools and the Windows SDK. If `clang++` is not
on `PATH`, the runner tries `C:\Program Files\LLVM\bin`. On Windows,
`tests\run_native_tests.cmd` runs the same script.

An optional first argument selects another SDK source tree. The runner stops at
the first failure and names the test. It checks
audio pacing, host FPS limiting (including 144), FPS metering and the version
catalogue/content guards in compatible and both single-edition configurations.
Test executables go under `out/tests`; no game files or audio/GPU device are
needed. Original XEX paths can optionally be passed to the native verifier,
and a dump path to the launcher tests, for local checks. Never commit these inputs.
