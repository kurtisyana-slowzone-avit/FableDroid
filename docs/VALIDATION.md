# Vulkan validation layers

Debug APKs include the Khronos validation layer, which reports invalid Vulkan usage by the renderer. It is off by default, and release APKs never contain it.

**This has not been tried on a phone yet.** The build checks prove that the layer is in the debug APK, not that Android loads it. The behaviour below was read from the SDK source at commit `cc5f03d` with the Android patch.

## Turn validation on

1. Install a debug APK. From `android/`, `.\gradlew.bat :app:assembleDebug` builds one (`./gradlew` on Linux and macOS). To run the game, the APK also needs the native game libraries; see [Building from source](../android/README.md#building-from-source).
2. Add this line to `fable_2.overrides.toml`:

   ```toml
   vulkan_validation_enabled = true
   ```

3. If the file is on your PC, copy it to the phone:

   ```powershell
   adb push fable_2.overrides.toml /sdcard/Android/data/org.fable2.recomp/files/
   ```

4. Close the game completely, open the launcher, and check that the Graphics card shows the override with no rejected lines. Then tap **Play**.
5. [Check that the layer loaded](#check-that-the-layer-loaded). If it didn't, the game still runs without validation and logs no error.

The setting is read once, when the game creates its Vulkan instance, so a change needs a full restart. [Tester overrides](../android/README.md#tester-overrides) covers the rest of the file format.

### Play applies overrides; the benchmark launch does not

- **Play** applies `fable_2.overrides.toml` by writing its values into `fable_2.toml`.
- **The debug benchmark launch** (`--ez benchmark true`) does not apply it. It uses `fable_2.toml` as the last **Play** left it, so it can still have validation on from an earlier run, or off even though the overrides file says `true`. Tap **Play** once after changing overrides and before using the benchmark launch.

### Turn it off

Remove the line from `fable_2.overrides.toml`, or tap **Clear overrides** to delete the whole file. Then close the game and tap **Play** once, which restores the earlier setting. Until then, `fable_2.toml` still has validation on, and so does the benchmark launch.

## Where messages appear

Messages go to the game's log file, not to logcat:

```text
/sdcard/Android/data/org.fable2.recomp/files/logs/fable_2_NNN.log
```

Each run creates a new file, and the highest number is the latest. The `log_file` cvar can send the log somewhere else. To copy all the logs to your PC:

```powershell
adb pull /sdcard/Android/data/org.fable2.recomp/files/logs
```

### Check that the layer loaded

Near the start of the log, find `Vulkan instance API version`. The lines after it list the enabled layers and extensions. Both of these must be there:

```text
* VK_LAYER_KHRONOS_validation
* VK_EXT_debug_utils
```

- **No `VK_LAYER_KHRONOS_validation`:** validation is off. Check that the APK is a debug build, that `fable_2.toml` contains `vulkan_validation_enabled = true`, and that you restarted the game.
- **No `VK_EXT_debug_utils`:** the SDK cannot receive the layer's messages, so none reach this log.

A log with no validation errors proves nothing unless both lines are present.

Check this for each driver you test. Custom drivers, including the bundled Turnip driver, load Vulkan through libadrenotools instead of the normal Android path. Whether the layer loads has not been confirmed on either path.

### Read the messages

Messages are in the `gpu` log category, in this form:

```text
[<time>] [<level>] [gpu] [t<thread>] Vulkan <severity> (<type>, ID <number>: <message name>): <message>
```

- **Errors to fix:** for validation errors, the message name is usually the rule's VUID, such as `VUID-vkCmdDraw-...`. Search the log for `VUID-`.
- **Other sources:** the driver and the Vulkan loader can also send messages here, so not every `Vulkan ...` line comes from validation.
- **Repeats:** the SDK passes no settings to the layer, so the layer's defaults apply, including any limit on repeated messages. Do not treat the number of lines as how often an error happened.

These cvars control what is logged. You can set them in `fable_2.overrides.toml`:

| Cvar | Default | Effect |
|---|---|---|
| `vulkan_validation_enabled` | `false` | Requests `VK_LAYER_KHRONOS_validation`. |
| `vulkan_log_debug_messages` | `true` | Sends Vulkan messages to the log. Keep it `true`: if it is `false`, validation can run without its messages reaching the log. |
| `log_level` | `"info"` | Sets which messages are requested: `"info"` gives info, warnings and errors; `"warn"` gives warnings and errors; `"error"` gives errors only. `"debug"` also requests verbose messages, which can be a lot. `"critical"` and `"off"` request none. |

The requested severities are also fixed at startup, so restart the game after changing `log_level`.

## Expected slowdown

Expect the game to run much slower, with longer stutters when shaders and pipelines are created, and to use more memory. The layer checks Vulkan calls on the CPU and tracks the state of Vulkan objects. Frequent messages slow it down further, because the log is flushed to storage after every message at `info` level or above.

**The slowdown has not been measured on any device**, so there are no figures to compare against.

- Use validation to find incorrect Vulkan usage. Never use a run with validation on for performance results, baselines or frame-pacing checks.
- It changes timing, so a timing bug can appear or disappear with it on. Check fixes with validation off as well.
- With validation off, the SDK does not request the layer. Whether having the layer in a debug APK affects Vulkan startup has not been measured either.

## How the layer is packaged

| | |
|---|---|
| Source | [`KhronosGroup/Vulkan-ValidationLayers`, release `vulkan-sdk-1.4.363.1`](https://github.com/KhronosGroup/Vulkan-ValidationLayers/releases/tag/vulkan-sdk-1.4.363.1) |
| File | `android-binaries-1.4.363.1.zip` |
| SHA-256 | `2c17b00a95b18fd63244b27332ef86f45c9269769f798a6261ce80b869c41af4` |
| Path in the APK | `lib/arm64-v8a/libVkLayer_khronos_validation.so` |

The rules are in [`android/app/build.gradle`](../android/app/build.gradle).

### Debug builds

- `extractValidationLayer` runs before the debug native libraries are merged. Unit tests and release builds do not run it.
- **Cache:** the archive is kept in `caches/fable2-vulkan-validation-layers/` in the Gradle user home (usually `~/.gradle`), so `clean` does not remove it. Use `-PvalidationLayerCacheDir=<dir>` to choose another folder.
- **Verification:** the SHA-256 is checked on every debug build, including when the archive comes from the cache. A download is checked before it is cached, so a partial or wrong one is never reused.
- **Extraction:** only the arm64-v8a layer is extracted, to `android/app/src/debug/jniLibs/`. Git ignores that folder; never commit the archive or the `.so`.

| Build error | What to do |
|---|---|
| `... is not cached at ... and Gradle is offline` | Run a debug build once without `--offline`. |
| `Could not download ...` | Check the network connection and build again. Nothing was cached. |
| `SHA-256 mismatch ... cached archive` | Delete the file named in the error and build again. |
| `SHA-256 mismatch ... download` | Nothing was cached. Try once more. If it fails again, stop and find out why the file changed. Never change the hash just to make the build pass. |

### Release builds

After building a release APK or app bundle (AAB), Gradle looks inside it for any `libVkLayer_*.so`. It checks the finished package, so it doesn't matter which source folder, dependency or asset the file came from. If it finds one, the build fails, names the file and deletes the package. Remove the layer from where it was added, then build again.

### Update the layer

1. Choose an official Khronos release. Compare the SHA-256 of the downloaded `android-binaries-<version>.zip` with the one GitHub shows for that file.
2. Check that the archive contains `android-binaries-<version>/arm64-v8a/libVkLayer_khronos_validation.so`. If the folder layout changed, update `layerEntry` too.
3. Change the version and SHA-256 together in `android/app/build.gradle`, and update the table above.
4. Build the debug APK and check that it contains the layer. Then build the release APK and check that it doesn't.
