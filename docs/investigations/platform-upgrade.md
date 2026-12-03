# Android platform, NDK and AGP upgrade audit (T-058)

Prepared 2026-12-03 from official documentation and a reading of the code at `08e69c0`. **Nothing here was built or run.** No SDK, NDK, Gradle or AGP version was downloaded or tried. A "Proven" entry means the cited documentation and the cited lines agree. A "Device" entry needs a test on a phone before anyone relies on it.

SDK paths (`src/...`, `thirdparty/libadrenotools/...`) are inside `thirdparty/rexglue-sdk` with `thirdparty/rexglue-sdk-android.patch` applied. Their line numbers are counted from the new-file hunks in the patch at `08e69c0` and move when the patch changes. Every source is listed with its date in [Sources](#sources).

## Summary

| Area | What changes | Affects FableDroid? | Proof level |
|---|---|---|---|
| Large-screen orientation and resizability (targetSdk 36, opt-out removed at 37) | `screenOrientation`, `setRequestedOrientation()`, `resizeableActivity=false` and aspect-ratio limits are ignored on displays with smallest width ≥ 600dp | **Probably not**, because the app declares `android:appCategory="game"` and games are exempt. One official page says the exemption follows Google Play's category instead, and FableDroid is not on Play | Docs disagree. **Device** test on the Z Fold 8 Ultra inner display |
| Edge-to-edge (enforced since targetSdk 35, opt-out removed at 36) | System bars are transparent; `setStatusBarColor` has no effect; content draws behind bars and cutouts unless insets are applied | **Already in effect today.** The launcher screens apply no insets. Raising targetSdk to 36 changes nothing more, because the app never opted out | Proven that the code applies no insets. **Device** check of what is hidden |
| Predictive back (targetSdk 36) | `onBackPressed()` is not called and `KEYCODE_BACK` is not dispatched | **Yes, in `GameActivity`** through the SDL Java layer, which overrides `onBackPressed()` and treats `KEYCODE_BACK` as a gamepad button | Proven for `onBackPressed`. Whether gamepad `KEYCODE_BACK` is also dropped is unclear: **Device** |
| 16 KB pages | Play requires 16 KB support from 2027-02-01; Android 16 adds a compatibility mode | Covered by [T-055](16kb-pages.md). One new item: the `android:pageSizeCompat` property needs compileSdk 36 | See T-055 |
| Native code loading (targetSdk 37) | Files loaded with `System.load()` must be read-only | **Not the documented path.** App libraries use `System.loadLibrary`; drivers are loaded from app storage by libadrenotools through `android_dlopen_ext`, which the page does not mention | Unclear. **Device** test with a targetSdk 37 build |
| libadrenotools linker tricks | No official page documents a change in Android 16 or 17 | It depends on undocumented linker internals and RWX `mprotect` calls, which no official page promises to keep working | Not documented either way. **Device** on every new Android release |
| Local network (targetSdk 37) | LAN access is blocked without `ACCESS_LOCAL_NETWORK` | Only the debug-only remote-control server. The page does not say whether loopback (`adb forward`) counts | Unclear. **Device** |
| App memory limits (all apps on Android 17) | The system can kill apps above a RAM-based limit | Yes, regardless of targetSdk, once a bench phone runs Android 17 | Proven as a platform rule. Size of the limit: **Device** |
| NDK | r30 (`30.0.16248370`) is the 2026 LTS; the repo pins r29 | Compiler change for the whole SDK and `libmain.so` | Needs a build and a benchmark |
| AGP and Gradle | AGP 9.5 is the latest stable; AGP 9 removes `applicationVariants` by default and needs Gradle 9 | Yes: `android/app/build.gradle:56-58` | Proven from the release notes. Needs a build |

Recommended order, one PR each (details in [Upgrade sequence](#upgrade-sequence)): AGP 8.13 and Gradle 8.13+ → compileSdk 36 → launcher insets and back handling (still targeting 35) → targetSdk 36 → NDK r30 → AGP 9.5 and Gradle 9.6 → compileSdk 37 → targetSdk 37.

## Current versions

Read from the files on 2026-12-03. The plan's Context for T-058 lists the same values.

| Item | Value | Where |
|---|---|---|
| `compileSdk` / `targetSdk` / `minSdk` | 35 / 35 / 31 | `android/app/build.gradle:21`, `:26`, `:25` |
| ABI | arm64-v8a only | `android/app/build.gradle:29` |
| Android Gradle plugin | 8.7.3 | `android/build.gradle:1` |
| Gradle | 8.12 | `android/gradle/wrapper/gradle-wrapper.properties:3` |
| Java language level | 17 | `android/app/build.gradle:52-53` |
| JDK in CI | Temurin 21 | `.github/workflows/ci.yml:44-48` |
| SDK platform installed in CI | `platforms;android-35` | `.github/workflows/ci.yml:50-65` |
| NDK | 29.0.14206865 | `.github/workflows/sdk-android.yml:22`, `android/README.md:260` and `:279`, `README.md:215` |
| Native API level | `ANDROID_PLATFORM=android-31` | `.github/workflows/sdk-android.yml:90`, `android/README.md:288` and `:299` |
| Native library packaging | Compressed and extracted at install | `android/app/build.gradle:55`, `AndroidManifest.xml:8` (`extractNativeLibs="true"`) |
| App category | `game` | `AndroidManifest.xml:8` |
| Theme | `@android:style/Theme.Material.NoActionBar`, no `res/values` in the app | `AndroidManifest.xml:8`; `android/app/src/main/res/` has only `mipmap-*` and `xml/` |
| Distribution | APKs from GitHub releases, not Google Play | `README.md:122`, `android/README.md:98` |

The NDK is not set in Gradle. The app has no `externalNativeBuild`; native libraries are built with CMake outside Gradle and copied into `jniLibs` by `android/package_native.py`.

## Android 16 and 17 behaviour changes mapped to the code

Android 17 (API 37) is released; its pages list API 37.1 and 37.2 updates. Nothing below covers Android 18 or any preview.

### 1. Large-screen orientation and resizability

**What the documentation says.** For apps targeting API 36, orientation, resizability and aspect-ratio restrictions are ignored on displays whose smallest width is at least 600dp. An app-level or activity-level property `android.window.PROPERTY_COMPAT_ALLOW_RESTRICTED_RESIZABILITY` opts out temporarily [A16-T]. For apps targeting API 37 the opt-out is gone [A17-T], [A17-FF]. The ignored values include `landscape` and `sensorLandscape`, and `setRequestedOrientation()` is ignored too [A17-FF]. Three exceptions are listed: games, users who choose the app's default in the aspect-ratio settings, and screens below `sw600dp` [A16-T], [A17-FF].

**The exemption is described two ways.** The behaviour-change pages say games are recognised by the [`android:appCategory`](https://developer.android.com/guide/topics/manifest/application-element#appCategory) manifest flag [A16-T], [A17-FF]. The Android 17 launch blog post says games are recognised by their app category in Google Play [BLOG17]. FableDroid sets `android:appCategory="game"` (`AndroidManifest.xml:8`) but is not on Google Play. If the blog post is right, FableDroid is not exempt. This audit cannot settle it.

**What it affects.**

- `AndroidManifest.xml:10`, `:13`, `:14`, `:15`: `LauncherActivity`, `DriverActivity`, `RemapActivity` and `TouchLayoutActivity` are `sensorLandscape`.
- `AndroidManifest.xml:16`: `GameActivity` is `landscape`.
- `android/app/src/main/java/org/libsdl/app/SDLActivity.java:1134-1199`: SDL picks an orientation from its hint and the window size and calls `setRequestedOrientation()` at `:1199`. No code in `src/` or the SDK patch sets `SDL_HINT_ORIENTATIONS`, so the `!is_portrait_allowed && !is_landscape_allowed` branch runs.
- Only the Z Fold 8 Ultra inner display (`2504 × 2256`) is likely to be `sw600dp` or wider on the bench. The cover display and the three phones are not, so they keep today's behaviour. The real `smallestScreenWidthDp` values have not been read; T-011's report or `adb shell wm size`/`wm density` gives them.
- If the exemption does not apply, the game can run in a near-square portrait window on the inner display. The renderer must then letterbox correctly, which is T-035's job, and the rotation must not restart the activity, which is T-034's job (`GameActivity` `configChanges` has no `density`, `AndroidManifest.xml:16`).

**Device test (no targetSdk change needed).** On the Z Fold 8 Ultra inner display, run `adb shell am compat enable UNIVERSAL_RESIZABLE_BY_DEFAULT org.fable2.recomp`, which the Android 16 page names for testing this behaviour [A16-T]. Rotate the phone in the launcher and in gameplay, and check whether the request is honoured or ignored. Then disable the flag. With a targetSdk 36 build, repeat without the flag to see whether `appCategory="game"` exempts the app.

### 2. Edge-to-edge and insets

**What the documentation says.** For apps targeting API 35 on Android 15 and later, edge-to-edge is on by default. The status bar is transparent and `setStatusBarColor` has no effect; the gesture navigation bar is transparent and `setNavigationBarColor` does not affect it; non-floating windows draw into the display cutout; `Configuration` no longer excludes the system bars [A15-T]. Targeting API 36 disables the `windowOptOutEdgeToEdgeEnforcement` opt-out [A16-T].

**What it affects.** FableDroid already targets 35, so this applies now on any Android 15 or later phone. The app never opted out (there is no `res/values`, and the theme is a platform theme), so moving to 36 changes nothing more here.

- `LauncherActivity.java:38-39` sets status and navigation bar colours. On Android 15 and later with targetSdk 35, the first has no effect and the second does nothing with gesture navigation [A15-T].
- `LauncherActivity.java:62`, `RemapActivity.java:34` and `DriverActivity.java:18` use a fixed 20–24dp padding and register no inset listener. Content can sit under the status bar, the navigation bar or a camera cutout in landscape.
- `TouchLayoutActivity.java:102-107` hides the system bars but applies no cutout inset.
- `GameActivity` inherits SDL's handling. `SDLActivity.java:943-945` sets `LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS`; `SDLSurface.java:205-213` forwards the combined system-bar, gesture and cutout insets to native code. No code in `src/` or the SDK patch reads SDL's safe area, so the game image fills the whole surface, including under cutouts.
- `TouchControls.java:125-136` places controls as fractions of the full view size, so a control can sit under a cutout or in a gesture area. T-035 already covers the game screen and touch controls.

**Device test.** Take launcher, driver, remap and touch-layout screenshots on each bench phone, in both landscape directions, with gesture and 3-button navigation, and look for text or buttons under bars or cutouts.

### 3. Predictive back

**What the documentation says.** For apps targeting API 36 on Android 16 and later, predictive back animations are on, `onBackPressed()` is not called and `KeyEvent.KEYCODE_BACK` is not dispatched. Setting `android:enableOnBackInvokedCallback="false"` on `<application>` or `<activity>` opts out temporarily [A16-T], [PB], [ACT]. The guide says intercepting back through `KEYCODE_BACK` is no longer supported, although the key code is not deprecated [PB].

**What it affects.**

- The four launcher activities have no `onBackPressed()` override and no back key handling (checked with `grep` over `android/app/src/main/java/org/fable2/recomp/`). Default back will keep working, now with the system animation.
- `SDLActivity.java:724-740` overrides `onBackPressed()` and reads the `SDL_ANDROID_TRAP_BACK_BUTTON` hint at `:730`. Neither `src/` nor the SDK patch sets that hint, so today back finishes `GameActivity`. With targetSdk 36 the override is no longer called, so back still leaves the game, without SDL seeing it. SDL's own `manualBackButton()` path (`:781-799`) calls `super.onBackPressed()` and may then do nothing.
- `SDLControllerManager.java:447` counts `KEYCODE_BACK` as a gamepad button, and `SDLActivity.java:1491-1501` sends gamepad key codes to SDL before anything else. Some controllers send their View/Select button as `KEYCODE_BACK`. If Android 16 no longer delivers it, that button stops working in the game. `GameActivity.java:60-89` remaps buttons by key code, so a remap to or from `KEYCODE_BACK` is affected the same way.
- The documentation does not say whether `KEYCODE_BACK` from a gamepad is also withheld. This needs a test.

**Device test.** With a targetSdk 36 build on an Android 16 phone, connect a controller whose View/Select button sends `KEYCODE_BACK` (check with `adb shell getevent -l` or `dumpsys input`), press it in gameplay, and swipe back from the edge. Compare with `android:enableOnBackInvokedCallback="false"` on `GameActivity` only.

### 4. 16 KB pages

T-055 audited this; read [16kb-pages.md](16kb-pages.md) rather than a repeat here. Only these points are new or later than that audit:

- The [16 KB guide](https://developer.android.com/guide/practices/page-sizes) now says Google Play blocks updates without 16 KB support from **2027-02-01** for apps targeting API 35 or higher [PS]. FableDroid ships through GitHub, so this is not binding, but Android 16 shows a compatibility-mode dialog to users of 4 KB-aligned apps [A16-A].
- The `android:pageSizeCompat` manifest property, which hides that dialog, needs compileSdk 36 [A16-A]. FableDroid should not need it: every library T-055 checked is 16 KB aligned. `libmain.so` is still unchecked (proposed T-069).
- None of the upgrades below changes T-055's finding 1 (the 4 KB disagreement about the `0xE0000000` heap) or the `useLegacyPackaging` advice.

### 5. Loading drivers from app storage: linker namespaces and W^X

**What the documentation says.**

- Since targetSdk 29, apps cannot `execve()` files in their home directory. Code loaded with `dlopen()` cannot be changed in memory with the change written back to disk, and libraries with text relocations are affected. The page says apps "should load only the binary code that's embedded within an app's APK" [A10-T]. No `exec` call exists in the launcher or `src/` (checked with `grep`).
- Since targetSdk 34, dynamically loaded DEX, JAR and APK files must be read-only [A14-T].
- For targetSdk 37, native files loaded with `System.load()` must be read-only, or `UnsatisfiedLinkError` is thrown [A17-T].
- None of the Android 16 or 17 pages read for this audit mentions linker namespaces, `android_dlopen_ext`, `memfd` or `mprotect`. That is not a promise that they still work; it means no official change was found.

**How FableDroid loads code.**

- App libraries: `SDL.java:78` calls `System.loadLibrary` (after the optional ReLinker attempt, which fails because the app does not bundle ReLinker), which loads from the installed APK library folder. The read-only rule for `System.load()` does not apply to this path.
- Bundled driver: `Settings.java:200-219` copies `turnip27` from assets into `files/gpu_drivers/turnip27` with `FileOutputStream`. The files stay writable by the app.
- Downloaded drivers: `DriverStore.java:65-92` unpacks them into `files/gpu_drivers/download-<sha256>`, again writable. `DriverStore.java:94-105` checks only that the library is arm64 ELF.
- The SDK's `LoadAndroidCustomDriver` in `src/ui/vulkan/vulkan_instance.cpp` finds its own folder with `dladdr` and calls `adrenotools_open_libvulkan` with `ADRENOTOOLS_DRIVER_CUSTOM`. If that returns null it logs `adrenotools failed to load` and returns `false`.
- `thirdparty/libadrenotools/src/driver.cpp:25-27` uses `memfd` on API 29 and later for a renamed copy of `/system/lib64/libvulkan.so`; `:59-94` creates a linker namespace with the hook folder as its search path and loads the hooks and the Vulkan loader into it.
- `thirdparty/libadrenotools/src/hook/hook_impl.cpp:56-58` creates a second namespace whose search path is the driver folder in app storage; `:127-135` loads the driver with `android_dlopen_ext`. If that fails, `:130-132` falls back to the system driver.
- `thirdparty/libadrenotools/lib/linkernsbypass/android_linker_ns.cpp:129-192` finds the linker's private `__loader_dlopen` by walking the machine code of `dlopen`, makes those code pages read-write-execute with `mprotect` (`:152`, `:163`), and opens `ld-android.so` and `libdl_android.so` with a caller address that the linker treats as unrestricted (`:166`, `:178`). If any step fails, `lib_loaded` stays false and `driver.cpp:22-23` returns null, so the system driver is used.

**Assessment.**

- Proven: the targetSdk 37 read-only rule is written for `System.load()`, and FableDroid loads drivers another way. The pages do not say whether `android_dlopen_ext` from native code is covered.
- Proven: libadrenotools relies on private linker behaviour that no official page documents. Any Android update can break it. When it breaks, the code falls back to the system driver instead of crashing, by the lines above, so the visible symptom would be "custom driver ignored", reported only in the log.
- Not documented: whether SELinux on a given OEM build allows the RWX `mprotect` on `libdl.so` pages. It works on the devices upstream tested; it has to be checked on each new Android release.
- Low-cost hardening that matches the documented direction: make installed driver files read-only (`File.setReadOnly()` after writing, as [A14-T] shows for DEX files). This changes no behaviour today. It belongs with T-068, which already changes `DriverStore.java`.

**Device test.** With a targetSdk 37 build on an Android 17 phone, select the bundled Turnip and a downloaded driver, and confirm from `adb logcat` that `hook_android_dlopen_ext: loading custom driver` appears without `hook failed`. Also check the `VkPhysicalDeviceDriverProperties` driver name in T-011's report, because the `Loaded custom Vulkan driver` line does not prove which driver runs (T-055 finding 5). Repeat with the driver files read-only.

### 6. Other Android 17 changes that touch this code

- **App memory limits (all apps, any targetSdk)** [A17-A]. Android 17 can kill an app above a limit based on total RAM. The exit reason is `REASON_OTHER` with `MemoryLimiter:AnonSwap` in the description. This matters for the 8 GB Galaxy S21 floor once it runs Android 17, and T-012's `ApplicationExitInfo` capture should record that string. `adb shell am memory-limiter status` shows the limits on a device.
- **Local network permission (targetSdk 37)** [A17-T], [LNP]. LAN access is blocked unless the app holds `ACCESS_LOCAL_NETWORK`. The only listening socket is the remote-control server, compiled only into Debug builds (`CMakeLists.txt:154-162`) and bound at `src/input/remote_control_server.h:610-630`. The permission page does not say whether loopback or `adb forward` traffic counts. **Device** test with a targetSdk 37 debug build. Release builds open no socket.
- **Certificate transparency and ECH on by default (targetSdk 37)** [A17-T]. `DriverStore.fetch` (`DriverStore.java:21-48`) uses `HttpURLConnection` to GitHub hosts. No change is expected; a driver list download on a targetSdk 37 build confirms it.
- **Background audio hardening** [A17-T], [A17-A]. Audio calls from the background fail silently on Android 17, and targetSdk 37 tightens it further. T-034 already requires audio to pause in the background.
- **Static final fields** [A17-T]. Changing one through reflection or JNI fails for targetSdk 37. No `setAccessible`, `getDeclaredField` or `SetStatic*Field` use was found in the launcher Java or the SDK patch. `SDL.java:50-80` uses reflection only to call ReLinker's `loadLibrary`, and the app does not bundle ReLinker.

## NDK

| Release | Version | Status | Source |
|---|---|---|---|
| r28 | – | February 2025; 16 KB-aligned output by default from r28 | [NDK-RH], [PS] |
| r29 (pinned) | 29.0.14206865 | October 2025; LLVM clang-r563880c | [NDK-RH], [NDK-29] |
| r30 | 30.0.16248370 | **2026 LTS**, supported until r32; LLVM clang-r574158c; sysroot max API 37 | [NDK-WIKI], [NDK-30] |

The NDK revision history page lists r29 as the newest release and does not list r30 or its release date [NDK-RH]. The r30 facts come from the NDK project's own wiki on GitHub, which hosts the official changelogs and downloads [NDK-WIKI]. Whether r29 still receives fixes was not checked.

**What an NDK change affects.** The SDK build in `.github/workflows/sdk-android.yml:22-60`, the ccache key (`sdk-android.yml:74-82`, which includes the NDK version, so the first run after the change is cold), the developer instructions in `android/README.md:260-299` and `README.md:215`, and T-005's spec, which names r29. `libc++_shared.so` comes from the NDK and is packaged with the app (T-055 checked r29's copy). The compiler change touches every compiled file, including about 40,000 recompiled guest functions, so the Definition of done's benchmark comparison applies.

**Hosts.** r30 is published for Windows, macOS and Linux [NDK-WIKI]. `sdkmanager "ndk;30.0.16248370"` installs it on both Windows (Android Studio SDK) and Linux CI.

## Android Gradle plugin and Gradle

| AGP | Highest API | Minimum Gradle | JDK | Notes | Source |
|---|---|---|---|---|---|
| 8.7.3 (current) | 35 | 8.9 | – | – | [AGP-ABOUT] |
| 8.9.1 | 36 (minimum for API 36) | 8.11.1 | – | – | [AGP-ABOUT] |
| 8.13 | 36.1 (minimum for API 36.1) | 8.13 | – | Last 8.x line in the table | [AGP-ABOUT] |
| 9.0 | – | 9.1.0 | – | New DSL on by default; legacy variant API removed | [AGP-9.0], [AGP-ABOUT] |
| 9.1.1 | 37.0 (minimum for API 37) | 9.3.1 (for 9.1) | – | – | [AGP-ABOUT] |
| 9.4.0 | 37.2 (minimum for API 37.2) | 9.6.0 | 17 | – | [AGP-ABOUT] |
| 9.5 (latest stable, October 2026) | 37 | 9.6.0 | 17 | Build Tools 36.0.0; default NDK 28.2.13676358 | [AGP-9.5] |
| 9.6 | 37 | 9.8.2 | 17 | **Preview (alpha)** at the time of writing; Build Tools 37.0.0 | [AGP-9.6] |

Gradle 9.x runs on a JVM from 17 to 27 [GRADLE]. CI uses JDK 21, and T-005 asks for JDK 21 on Windows, so both work. The version of Android Studio's bundled JBR on the owner's PC was not checked.

**What AGP 9 breaks in this build.**

- `android/app/build.gradle:56-58` uses `applicationVariants.all { ... outputFileName = ... }`. AGP 9 sets `android.newDsl=true`, which removes `applicationVariants` [AGP-9.0]. `android.newDsl=false` keeps it for now, and AGP 9.4's notes say the new Variant API becomes mandatory in AGP 10 [AGP-9.4]. The APK name `Fable2-Android-<version>-<type>.apk` is used by release instructions, so the replacement must keep it or the docs must change.
- `android/app/build.gradle:193-198` hooks `mergeDebugJniLibFolders`, `packageRelease` and `packageReleaseBundle` by name. These are internal task names. `tasks.named` fails the build if one is renamed (comment at `:190-191`), so a rename is loud, not silent. The release-package check must still be proven to run after the upgrade, as T-021 did (a dummy `libVkLayer_*.so` in `src/release/jniLibs` must fail the build).
- AGP 9 changes defaults [AGP-9.0]. Those that touch this project: `targetSdk` now defaults to `compileSdk` (set explicitly at `:26`, so no change); unit tests are created only for the tested build type (CI runs `testDebugUnitTest`, so no change); built-in Kotlin is on (the app has no Kotlin, so the effect should be none; check the build log); `android.useAndroidX` defaults to `true` (already set in `android/gradle.properties:1`).
- AGP's default NDK (28.2.13676358 in 9.5) is used only for AGP's own steps, such as stripping `jniLibs`; the SDK and game are built with the NDK named in CMake. Whether AGP warns when that NDK is not installed should be read from the build log.
- `packaging { jniLibs { useLegacyPackaging = true } }` (`:55`) was not checked against the AGP 9 DSL reference; the build will show it.

## Upgrade sequence

One PR per step, in this order. Each step must pass the offline checks (`py -3 tools/generate_game_versions.py --check`, `py -3 -m unittest discover -s tests`, `tools/sdk_patch.py check`, `tests/run_native_tests.py`, `gradlew :app:testDebugUnitTest`) and both CI workflows. Steps 1, 2, 6 and 7 change only the build, so CI proves most of them. Steps 3, 4, 5 and 8 change what runs on the phone and need the device checks listed.

Do steps 1–3 on Windows first (the primary host) and let CI cover Linux. Each step that changes a pinned version also updates `android/README.md` and `README.md` where they name it.

| Step | Change | Files | Risk | How to verify |
|---|---|---|---|---|
| 1 | AGP 8.7.3 → 8.13.x and Gradle 8.12 → the newest 8.x the table allows | `android/build.gradle:1`, `android/gradle/wrapper/gradle-wrapper.properties:3` (regenerate with `gradlew wrapper`, keep `gradlew`/`gradlew.bat` in step) | Low: same major version, no DSL removal | CI green on Linux; `gradlew.bat :app:testDebugUnitTest :app:assembleDebug` on Windows; debug APK still contains `lib/arm64-v8a/libVkLayer_khronos_validation.so` (`ci.yml:72-76`); a dummy layer in `src/release/jniLibs` still fails `assembleRelease`; `zipalign -c -P 16 -v 4` on the APK |
| 2 | `compileSdk 36`, targetSdk stays 35 | `android/app/build.gradle:21`, `.github/workflows/ci.yml:50-65` (install `platforms;android-36`) | Low: no runtime behaviour changes with targetSdk unchanged | Same as step 1; no new `javac` warnings in touched files |
| 3 | Prepare for targetSdk 36 while still on 35: apply insets in the four launcher screens; give `GameActivity` an explicit back policy (`android:enableOnBackInvokedCallback="false"` on that activity, or an `OnBackInvokedCallback` registered on API 33+) | `LauncherActivity.java`, `DriverActivity.java`, `RemapActivity.java`, `TouchLayoutActivity.java`, `AndroidManifest.xml:16` or `GameActivity.java` | Medium: visible UI change on every phone | Screenshots per [section 2](#2-edge-to-edge-and-insets); back and controller View/Select test per [section 3](#3-predictive-back) on an Android 15 and an Android 16 phone; `android/CHANGELOG.md` entry |
| 4 | `targetSdk 36` | `android/app/build.gradle:26` | Medium: orientation on the Fold inner display, back handling, all Android 16 targetSdk changes at once | Z Fold 8 Ultra inner and cover displays per [section 1](#1-large-screen-orientation-and-resizability); predictive back test again; driver load test per [section 5](#5-loading-drivers-from-app-storage-linker-namespaces-and-wx); S24 Ultra benchmark against the T-014 baseline (`analyze.py compare`) |
| 5 | NDK r29 → r30 (`30.0.16248370`), keeping `ANDROID_PLATFORM=android-31` | `.github/workflows/sdk-android.yml:22`, `android/README.md:260` and `:279`, `README.md:215`, the T-005 spec in `MASTER_PLAN.md` (coordinator) | Medium: new compiler for the whole SDK and all guest code | `SDK Android build` passes, including the 16 KB check; a full game build on Windows; `check_elf_alignment.py` on `libmain.so` (T-069); benchmark and golden scenes on S24 Ultra, OnePlus 13 and Z Fold 8 Ultra against T-014 baselines |
| 6 | AGP 9.5.x and Gradle 9.6.x, migrating `applicationVariants` to `androidComponents` (no `android.newDsl=false` left behind) | `android/build.gradle:1`, wrapper, `android/app/build.gradle:56-58` and `:193-198` | Medium: Groovy build logic and internal task names | Same as step 1, plus: APK file name unchanged; validation-layer extraction runs on debug only; release rejection still proven; offline `--offline` build after one online build |
| 7 | `compileSdk 37` | `android/app/build.gradle:21`, `ci.yml` platform install | Low | Same as step 2 |
| 8 | `targetSdk 37` | `android/app/build.gradle:26`; possibly `AndroidManifest.xml` if the remote-control server needs `ACCESS_LOCAL_NETWORK` in debug | Medium–high: removes the orientation opt-out, adds native DCL, local network, CT/ECH and audio rules | Driver load test with read-only driver files ([section 5](#5-loading-drivers-from-app-storage-linker-namespaces-and-wx)); orientation on the Fold inner display without any compat flag; remote control through `adb forward` on a debug build; driver list download; T-034 lifecycle run |

Notes on the order:

- Step 1 before step 2, because AGP 8.7.3 supports only API 35 [AGP-ABOUT].
- Step 3 before step 4, so the targetSdk change carries no UI work and can be reverted alone.
- Step 5 is independent of steps 1–4 and can move, but not into the same PR as a renderer change: a benchmark change then has one cause.
- Step 6 after step 4, so a build-system failure is never confused with a behaviour change.
- Steps 3, 4 and 8 change what players see and need `android/CHANGELOG.md` entries.
- Steps that touch `MASTER_PLAN.md` (step 5's T-005 spec) go through the coordinator.

## Proven by documentation versus needs a device

Proven from documentation and code:

- The orientation, edge-to-edge, predictive back and native-DCL rules quoted above, and which files they touch.
- FableDroid declares `appCategory="game"`, never opted out of edge-to-edge, applies no insets in the launcher, overrides `onBackPressed()` in the SDL layer, and loads drivers with `android_dlopen_ext`, not `System.load()`.
- AGP 8.7.3 cannot compile against API 36; AGP 9 removes `applicationVariants` by default; Gradle 9 needs JVM 17 or later.

Needs a device:

- Whether `appCategory="game"` exempts a sideloaded app on the Z Fold 8 Ultra inner display, given the conflicting descriptions.
- What launcher content is hidden under bars and cutouts today.
- Whether Android 16 withholds `KEYCODE_BACK` coming from a gamepad.
- Whether libadrenotools still loads custom drivers on each new Android release and with targetSdk 37, and whether read-only driver files change that.
- Whether the debug remote-control server works through `adb forward` with targetSdk 37.
- The Android 17 memory limit on each phone, and whether the game stays under it.
- The performance effect of NDK r30.

## Proposed follow-up tasks

These are not in `MASTER_PLAN.md`. The coordinator should check the IDs are still free; T-065 to T-069 are already proposed by T-055.

- **T-070** · Steps 1 and 2: AGP 8.13, latest Gradle 8.x, compileSdk 36. `mode: agent`, `area: build`, P2.
- **T-071** · Step 3: launcher insets and `GameActivity` back policy. `mode: device`, `area: launcher`, P2. Depends on T-070.
- **T-072** · Step 4: targetSdk 36. `mode: device`, P2. Depends on T-071, T-034 and T-035.
- **T-073** · Step 5: NDK r30. `mode: device`, `area: build`, P2. Depends on T-005 and T-014.
- **T-074** · Steps 6 and 7: AGP 9.5, Gradle 9.6, compileSdk 37. `mode: agent`, `area: build`, P3. Depends on T-072.
- **T-075** · Step 8: targetSdk 37. `mode: device`, P3. Depends on T-074 and T-068 (read-only driver files).

## Sources

All pages were read on 2026-12-03. "Page shows" is the "Last updated" date printed on the page; "none shown" means the text I read had no date.

| Key | Source | Page shows |
|---|---|---|
| A10-T | [Behavior changes: apps targeting API 29+](https://developer.android.com/about/versions/10/behavior-changes-10) | none shown |
| A14-T | [Android 14 behavior changes: apps targeting 14+](https://developer.android.com/about/versions/14/behavior-changes-14) | none shown |
| A15-T | [Behavior changes: apps targeting Android 15 or higher](https://developer.android.com/about/versions/15/behavior-changes-15) | 2026-10-28 |
| A16-T | [Behavior changes: apps targeting Android 16 or higher](https://developer.android.com/about/versions/16/behavior-changes-16) | none shown |
| A16-A | [Android 16 behavior changes: all apps](https://developer.android.com/about/versions/16/behavior-changes-all) | none shown |
| A17-T | [Behavior changes: apps targeting Android 17 or higher](https://developer.android.com/about/versions/17/behavior-changes-17) | 2026-11-11 |
| A17-A | [Android 17 behavior changes: all apps](https://developer.android.com/about/versions/17/behavior-changes-all) | 2026-12-01 |
| A17-FF | [Ignore orientation, resizability, and aspect ratio restrictions](https://developer.android.com/about/versions/17/changes/ff-restrictions-ignored) | none shown |
| A17-SUM | [Android 17 features and changes list](https://developer.android.com/about/versions/17/summary) | 2026-11-09 |
| BLOG17 | [Android 17 is Here](https://developer.android.com/blog/posts/android-17-is-here) (Android Developers Blog) | none shown in the text read; the search index dates it 2026-06-16 |
| PB | [Add support for the predictive back gesture](https://developer.android.com/guide/navigation/custom-back/predictive-back-gesture) | none shown |
| ACT | [`<activity>` manifest element](https://developer.android.com/guide/topics/manifest/activity-element) | 2026-07-06 |
| PS | [Support 16 KB page sizes](https://developer.android.com/guide/practices/page-sizes) | 2026-11-30 |
| LNP | [Local network permission](https://developer.android.com/privacy-and-security/local-network-permission) | none shown |
| PLAY | [Meet Google Play's target API level requirement](https://developer.android.com/google/play/requirements/target-sdk) (new apps and updates must target API 36 from 2026-08-31; not binding for GitHub releases) | none shown |
| NDK-RH | [NDK revision history](https://developer.android.com/ndk/downloads/revision_history) | none shown |
| NDK-WIKI | [android/ndk wiki: releases](https://github.com/android/ndk/wiki) | none shown |
| NDK-29 | [NDK r29 changelog](https://github.com/android/ndk/wiki/Changelog-r29) | none shown |
| NDK-30 | [NDK r30 changelog](https://github.com/android/ndk/wiki/Changelog-r30) | none shown |
| AGP-ABOUT | [About Android Gradle plugin](https://developer.android.com/build/releases/about-agp) (Gradle table and minimum AGP per API level) | 2026-11-27 |
| AGP-9.0 | [Android Gradle plugin 9.0.0 release notes](https://developer.android.com/build/releases/agp-9-0-0-release-notes) | none shown |
| AGP-9.4 | [Android Gradle plugin 9.4.0 release notes](https://developer.android.com/build/releases/agp-9-4-0-release-notes) | none shown in the text read |
| AGP-9.5 | [Android Gradle plugin 9.5.0 release notes](https://developer.android.com/build/releases/agp-9-5-0-release-notes) | 2026-11-05 |
| AGP-9.6 | [Android Gradle plugin 9.6.0 release notes](https://developer.android.com/build/releases/agp-9-6-0-release-notes) (preview) | none shown |
| GRADLE | [Gradle compatibility matrix](https://docs.gradle.org/current/userguide/compatibility.html) (current Gradle docs) | none shown |

Not found or unclear in official sources:

- Whether the game exemption follows `android:appCategory` or the Google Play category ([A17-FF] and [BLOG17] disagree).
- Whether `KEYCODE_BACK` from a gamepad is withheld under targetSdk 36.
- Whether the targetSdk 37 read-only rule covers `dlopen`/`android_dlopen_ext` from native code.
- Whether local network protection covers loopback.
- The r30 release date (the NDK revision history page does not list r30).
- Any official statement on custom linker namespaces or private linker symbols in Android 16 or 17.
