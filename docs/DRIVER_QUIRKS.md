# Vulkan Driver Quirk Registry

Renderer C++ code branches on Vulkan capabilities or named driver quirks rather than GPU names, driver strings, or PCI vendor IDs. All driver-specific matching lives in one table in the patched SDK (`thirdparty/rexglue-sdk/include/rex/ui/vulkan/driver_quirks.h` and `thirdparty/rexglue-sdk/src/ui/vulkan/driver_quirks.cpp`).

## Current production registry

| Quirk | Driver ID | Vendor ID | Device ID range | Driver version range | Symptom | Investigation | Date |
|---|---|---|---|---|---|---|---|
| *(empty)* | — | — | — | — | — | — | — |

The production table intentionally ships empty until on-device investigations (such as `T-022` for Qualcomm Adreno 8xx system drivers or `T-023` for Adreno Gen8 Turnip) prove a driver bug cannot be expressed as a Vulkan capability check. Never add speculative entries "just in case".

## How renderer code queries quirks

During `VulkanDevice::CreateIfSupported`, the SDK resolves `driver_quirks::DriverIdentity` (`driverID` from `VK_KHR_driver_properties` when available, `vendorID`, `deviceID`, and `driverVersion`) once and stores the resulting bitmask on `VulkanDevice`.

Renderer code checks quirks strictly through:

```cpp
if (vulkan_device->HasQuirk(rex::ui::vulkan::driver_quirks::Quirk::kExample)) {
  ...
}
```

## Diagnostics and overrides

- **Report output:** `gpu_report.json` always records the resolved quirk names under `vulkan.device.active_quirks` (an empty array `[]` when no quirks are active).
- **Forcing quirks on or off:** Any registered quirk can be toggled without rebuilding via `fable_2.overrides.toml`:

```toml
vulkan_quirks_force_on = "quirk_name_a,quirk_name_b"
vulkan_quirks_force_off = "quirk_name_c"
```

Precedence is: matched table rules → `vulkan_quirks_force_on` → `vulkan_quirks_force_off` (so `force_off` can always disable a matched or forced-on quirk). Unknown quirk names are ignored and logged as warnings.

## Requirements for adding a quirk entry

Every entry added to `driver_quirks.h` and `driver_quirks.cpp` must satisfy all of the following (enforced by `tests/native/test_driver_quirks.cpp`):

1. **Enumerated quirk + descriptor:** Add a named enumerator in `rex::ui::vulkan::driver_quirks::Quirk` and a matching `QuirkDescriptor` with a stable lowercase snake_case name.
2. **Evidence citation:** Populate `symptom`, `investigation_doc` (a committed `docs/investigations/*.md` file), and `date` (`YYYY-MM-DD`).
3. **Tight bounds:** Narrow `driver_id`, `vendor_id`, `min_device_id`/`max_device_id`, and `min_driver_version`/`max_driver_version` as tightly as the evidence supports so unaffected drivers or future fixed driver versions are not penalized.
4. **No leaked driver checks:** Verify that `grep -rniE 'adreno|turnip|qualcomm|0x5143' thirdparty/rexglue-sdk/src/graphics/vulkan thirdparty/rexglue-sdk/src/ui/vulkan` matches no renderer logic outside `driver_quirks.*` (ignoring `libadrenotools` custom-driver loading in `vulkan_instance.cpp` and code comments).
5. **Update this table** in the same pull request.
