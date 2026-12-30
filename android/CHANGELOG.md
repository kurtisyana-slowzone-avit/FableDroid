# Android changelog

## Unreleased

### Added
- "Graphics profile" setting: Auto (tuned for your GPU and driver) or Compatibility (reference renderer values, to help track down graphics glitches). The profile in use is shown underneath.
- Tester overrides: a `fable_2.overrides.toml` file in the app's files folder can pin any engine setting in `fable_2.toml` and, under `[fable2_config]`, change matching keys in `fable2_config.toml`. The launcher shows how many are active and any rejected lines, and **Clear overrides** puts the original values back on the next Play. Without the file, nothing changes.
- Launcher GPU diagnostics: **GPU drivers / downloads** now displays the last `gpu_report.json` summary (device, Vulkan driver/version, present mode, and host page size), the status card surfaces Vulkan start-up failures and abnormal Android 12+ process exits (native crashes, ANRs, low-memory kills) with recovery hints, and **Share diagnostics** exports `gpu_report.json`, `last_exit_info.txt`, the newest log, and config files to a ZIP without saves or game data.

### Changed
- The app now opts out of Android Game Mode resolution downscaling and frame-rate overrides (and the ANGLE driver), so phone game boosters such as Samsung Game Booster / GOS and OnePlus Games no longer silently lower the resolution or change the frame rate.
- Every graphics profile, Compatibility included, now turns off the two Vulkan present modes that can tear (IMMEDIATE and FIFO_RELAXED), so the game only presents with MAILBOX or FIFO. Android phones normally offer only those two, so on most devices nothing changes.

### Fixed
- Jagged black slabs on the ground on Adreno 8xx phones (e.g. OnePlus 13). The Auto profile no longer limits ground detail on these GPUs.
- Random pause on a white or frozen screen around the Microsoft and Lionhead logos, which could last over 40 seconds.

## 0.6.3 beta — 2026-11-02

### Fixed
- On-screen touch controls did nothing on some phones (e.g. Poco F7 / HyperOS, Snapdragon 8s Gen 4), so the game stayed on "Press A to start" (#3). A built-in key device that reports a d-pad was being treated as a gamepad and received the touch presses. Only real gamepads (analog sticks, or gamepad buttons with A) now count as controllers.

### Changed
- "Unrecognised game executable" now shows a short ID of the file, to include when reporting (#4).
- Device test checking that only real gamepads are treated as controllers.

## 0.6.2 beta — 2026-10-29

### Added
- Launcher GPU driver downloads, SHA-256 verification, bounded installation, installed-driver selection, and system/bundled fallback choices.
- GPU detection chooses the default driver automatically: bundled Turnip for Adreno 7xx, System for Adreno 8xx and other/unknown GPUs. Manual choices are preserved.
- Recommended section in GPU drivers/downloads showing the detected GPU and a matching download; Mali, Immortalis, PowerVR, Xclipse and unknown GPUs get a System recommendation marked experimental.
- A debug-only benchmark launch path that preserves test configuration and enables test touch controls without changing preferences.
- Device test exercising GPU detection, the live driver catalog, download and checksum verification on real hardware.

### Changed
- Corrected triple-buffering wording: input-to-display latency has not been measured.

## 0.6.0 beta — 2026-10-29

First public Android release (beta). Published briefly as 1.0.0 on 2026-10-28, then relabelled.

### Added
- New launcher with a two-pane layout, game status card and gamepad navigation.
- Install directly from an Xbox 360 ISO (XDVDFS reader, no PC extraction needed),
  with a free-space check, progress, cancel, and atomic file replacement.
- Game version detection from `default.xex`, generated from `constants/game_versions.json`.
- Graphics settings: resolution scale (1x/2x/3x), MSAA, triple buffering, bundled
  Turnip driver toggle.
- Controller button remapping with automatic swapping.
- Touch controls: Auto/On/Off mode with live gamepad detection, opacity, size and
  vibration settings.
- Touch layout editor: move, resize and hide each control.
- Save backup to a ZIP file through Android's file picker.
- Bundled Mesa Turnip v27 driver for Adreno 6xx/7xx, loaded through libadrenotools.
- App icon, release signing support and versioned APK names.

### Performance (AYN Thor, native 720p)
- About 29 FPS while moving with a warm shader cache, up from about 10 FPS at the
  first playable build. See `docs/ANDROID_PERFORMANCE.md`.
- Fixed the persistent pipeline cache, which was being wiped every launch.
- MSAA is off by default (largest single cost).

### Fixed
- Cyan sky and missing world geometry (depth format round-trip drift).
- Development-only keys are removed from `fable_2.toml` on launch.

### Changed
- ZIP import only accepts `default.xex`, `data/` and `nxeart/`; `$SystemUpdate/` is skipped.
