# 16 KB memory page audit (T-055)

Prepared 2026-11-30 by reading the code. **Nothing here has been run on a device with 16 KB pages.** Statements about what the code does come from the lines cited. Statements about what players would see are predictions, listed under [Needs a 16 KB device](#needs-a-16-kb-device).

SDK paths are relative to `thirdparty/rexglue-sdk` at `cc5f03d` with `thirdparty/rexglue-sdk-android.patch` applied. Line numbers move when the patch changes. "Host page" means a page of device memory. "Guest page" means a page of emulated Xbox 360 memory.

## Summary

Every native library checked so far has 16 KB `PT_LOAD` alignment. `libmain.so` has not been checked. The memory code is not ready: **do not support 16 KB devices until finding 1 is fixed.**

| # | Finding | Severity on a 16 KB device | Follow-up |
|---|---|---|---|
| 1 | Compiled game code and the runtime disagree by 4 KB about where `0xE0000000` memory is | **Blocker** | T-065, and the T-024 start-up check until then |
| 2 | Write-watches look at only the first of the four guest pages in a host page | High: missed GPU updates | T-066 |
| 3 | A CPU write near GPU-written data can throw that GPU data away | High if the game's layout triggers it | T-067 |
| 4 | Scaled resolves mark data that was never uploaded as valid | Medium: only above 1x resolution | T-067 |
| 5 | Downloaded drivers are not checked for 16 KB alignment | Medium: the system driver may load instead | T-068 |
| 6 | Linux `AllocFixed` and `Protect` do not reject partial host pages | Low: no reachable caller found | Note in T-066 |
| 7 | 4 KB guest page protection is looser | Low | None |

Much of the SDK already handles 16 KB pages, because the same code runs on Apple Silicon. The blocker is in the parts that assume all Linux devices use 4 KB pages.

## Native library results

`tools/android/check_elf_alignment.py` checks that every `PT_LOAD` segment of every arm64 library has `p_align >= 16384`. The `SDK Android build` workflow runs it.

| Library | Source | Result |
|---|---|---|
| `librexruntime.so`, `librexgpu-xenos.so`, `libSDL3.so`, `libhook_impl.so` | Built in CI ([run 46481565783](https://github.com/kurtisyana-slowzone-avit/FableDroid/actions/runs/46481565783), NDK 29.0.14206865) | Pass: 16384 on all four segments of each |
| `libmain_hook.so`, `libfile_redirect_hook.so`, `libgsl_alloc_hook.so` | Same run | Pass: 16384 on all three segments of each |
| `libc++_shared.so` | NDK 29.0.14206865, same run | Pass: 16384 on all three segments |
| `libvulkan_freedreno.so` (bundled `turnip27`) | In the repository, SHA-256 `6a74ce51...3d529` | Pass: 16384 on all four segments. `llvm-readelf` from NDK 30 agrees |
| `libVkLayer_khronos_validation.so` (debug builds only) | Pinned archive 1.4.363.1, checked locally | Pass: 16384 on all three segments |

**The default SDK build left out the libadrenotools hooks.** The first run on this branch ([46480481123](https://github.com/kurtisyana-slowzone-avit/FableDroid/actions/runs/46480481123)) passed, but its log shows that none of the four hooks was built or checked. `thirdparty/CMakeLists.txt:320` adds libadrenotools with `EXCLUDE_FROM_ALL`, and the `add_dependencies` call in `src/ui/CMakeLists.txt:158` was not enough to build them. The workflow now builds them by name, and fails if any SDK library in `android/package_native.py:23-26` is missing. `android/README.md` uses the same default build command. On a clean build that also leaves out the hooks, `package_native.py` stops before copying anything, because it opens every library first. T-005 should build the hooks by name.

What this does not cover:

- **`libmain.so` is not checked.** It is compiled from the game, so CI cannot build it. Android says NDK r28 and later align to 16 KB by default, and the project uses NDK 29. Its real alignment needs to be checked on a game build. T-005 has not landed, so there is no `tools/android/build.py` to add the check to. T-069 covers this.
- **Where uncompressed libraries sit inside an APK** is not checked. It does not matter with the current packaging (see below).
- **The end of the `GNU_RELRO` region** is not checked. Android says it must also be 16 KB aligned when writable data follows it in the same segment. It is in bundled Turnip: it ends at `0xcec000`.

Platform requirements come from the Android [16 KB page size guide](https://developer.android.com/guide/practices/page-sizes), read 2026-11-30.

## APK packaging and libadrenotools

**Keep `useLegacyPackaging = true` for now.** It does not prevent 16 KB support.

- `android/app/build.gradle:55` sets `useLegacyPackaging = true`, and `AndroidManifest.xml:8` sets `extractNativeLibs="true"`. Libraries are compressed in the APK and extracted when it is installed, so their position inside the APK does not matter. Their ELF alignment still does. Android recommends uncompressed libraries, which AGP 8.5.1 and later place on 16 KB boundaries. This project uses 8.7.3 (`android/build.gradle:1`).
- The hooks are found through the filesystem. `src/ui/vulkan/vulkan_instance.cpp:117-128` takes the folder of the SDK library from `dladdr` and passes it as `hook_dir`. `thirdparty/libadrenotools/src/driver.cpp:59-90` uses it as the linker search path for `libhook_impl.so` and `libmain_hook.so`, and `src/hook/hook_impl.cpp:56-69` uses it again. With uncompressed libraries, that folder would be inside the APK. Whether these custom linker namespaces accept such a path has not been tested, so changing the packaging needs a device test with a custom driver.
- Custom drivers do not depend on APK packaging. `Settings.java:200-219` copies the bundled driver to app storage, and `DriverStore.java:69-92` extracts downloaded ones there. The linker loads them from that folder (`hook_impl.cpp:127-135`).
- libadrenotools uses the real page size. `lib/linkernsbypass/android_linker_ns.cpp:124-163` uses `getpagesize()` to align and size its `mprotect` calls. `src/bcenabler.cpp` does too, but the app never calls it: `vulkan_instance.cpp:126` is the only libadrenotools call. `elf_soname_patcher.cpp` copies the system Vulkan loader and changes only its name, so its alignment stays the same.

**Finding 5: downloaded drivers.** `DriverStore.java:94-105` only checks that a driver is an arm64 ELF file. If the linker rejects a driver, `hook_impl.cpp:129-132` falls back to the system driver. `adrenotools_open_libvulkan` may already have returned a working handle by then, because `driver.cpp:89-93` loads the Vulkan loader and not the driver itself. `vulkan_instance.cpp:134-137` would then log `Loaded custom Vulkan driver`, so that line does not prove which driver is running.

## Guest memory findings

### 1. The 0xE0000000 heap is 4 KB out of step (blocker)

The Xbox 360 maps `0xE0000000` to physical memory **plus 4 KB**: `map_info` gives it the file offset `0x100001000` (`src/system/xmemory.cpp:302-307`). A 16 KB kernel cannot map a file at that offset, so the runtime makes up for it:

- `Memory::MapViews` rounds the offset down to `0x100000000` (`xmemory.cpp:363-370`).
- `PhysicalHeap::Initialize` then sets `host_address_offset` to `0x1000`, because the allocation granularity is above 4 KB (`xmemory.cpp:1888-1889`). On Linux and Android, that granularity is `getpagesize()` (`src/core/memory_posix.cpp:115-120`).
- `TranslateVirtual` and `HostToGuestVirtual` apply that offset (`include/rex/system/xmemory.h:387-394`, `xmemory.cpp:441-451`).

Compiled game code has to add the same `0x1000`, but it decides when it is compiled, and only Windows and arm64 macOS add it. Everything else, including Android, adds 0:

- `REX_PHYS_HOST_OFFSET`, used by the guest load and store macros (`resources/templates/codegen/pch_h.inja:127-145`).
- `rex::memory::detail::PhysicalHostOffset`, used by `GuestPtr` in kernel calls and hooks (`include/rex/system/xmemory.h:41-59`). Its comment says "Linux (any): 4KB granularity", which is not true on a 16 KB Android kernel.
- Fourteen files under `src/` use `REX_PHYS_HOST_OFFSET`, including the hotfunc overrides. They use the value from the generated header, so it has to change at the source.

**Effect.** With host base `B`, a compiled access to guest `0xE0000000 + x` uses `B + 0xE0000000 + x`, which is physical `x`. The runtime, the kernel and the GPU expect physical `x + 0x1000`. Game code and the GPU would use memory 4 KB apart, with no fault to stop it. The write-fault handler also translates addresses with `HostToGuestVirtual` (`xmemory.cpp:543`), so it blames the wrong guest address.

**This heap is normally used.** `MmAllocatePhysicalMemoryEx` uses 4 KB pages unless large pages are requested (`src/kernel/xboxkrnl/xboxkrnl_memory.cpp:367-386`), and 4 KB physical pages come from this heap (`xmemory.cpp:419-423`). Physical system allocations always use it (`xmemory.cpp:693-699`), including kernel video values (`src/kernel/xboxkrnl/xboxkrnl_video.cpp:538-556`) and XMA audio data (`src/audio/xma_decoder.cpp:109`). How much Fable II allocates there needs a game run to find out.

**4 KB devices are unaffected.** There, the offset is kept and both sides add 0.

T-024 already has to stop start-up cleanly if T-055 finds a hard blocker. This is one: until T-065 lands, Android should stop with a clear message when `sysconf(_SC_PAGESIZE)` is above 4096.

### 2. Write-watches check only one of four guest pages (high)

The runtime makes memory read-only so it can see when the CPU changes data the GPU has already copied. In the `0xE0000000` heap, a 16 KB host page covers four 4 KB guest pages. `PhysicalHeap::EnableAccessCallbacks` looks only at the first (`xmemory.cpp:2140-2167`). If that page is free, reserved with no access, or read-only, the host page is not watched, **even if the other three are writable**. `ToPageAccess(0)`, the value for a free page, is `kNoAccess` (`xmemory.cpp:872-883`).

`SharedMemory::MakeRangeValid` has already marked the range valid before it asks for the watch (`src/graphics/shared_memory.cpp:296-317`). Later CPU writes are then missed, and the GPU keeps using old vertex or texture data. The `0x1000` offset makes this easier to hit: even an allocation aligned to 16 KB starts partway through a host page. If guest page 3 is free, pages 4 to 6 are not watched.

`TriggerCallbacks` has the same problem in reverse (`xmemory.cpp:2297-2308`). If the first guest page is not writable, it clears the watch but leaves the host page read-only. The write faults again, and the recovery path in `AccessViolationCallback` unlocks it and logs `Recovered stale physical page protection` (`xmemory.cpp:564-617`). That costs an extra fault and a warning, but the write goes through.

The 64 KB and 16 MB heaps are not affected, because each of their guest pages covers whole host pages.

### 3. A CPU write can discard nearby GPU data (high, depends on the game)

`SharedMemory` tracks data per host page (`shared_memory.cpp:25-27`). On a 16 KB device, a CPU write to one 4 KB guest page marks all 16 KB as changed and no longer GPU-written. This happens even when only the exact range is requested, because the range has already been rounded to a host page (`xmemory.cpp:2245-2259`, `shared_memory.cpp:484-537`). The next use uploads all 16 KB from guest memory (`RequestRanges`, `shared_memory.cpp:394-466`). If the GPU had written elsewhere in those 16 KB, such as with a resolve or memexport, and that data was never copied back, it is replaced with old CPU data.

4 KB devices have the same problem, but only within one 4 KB page. Separate 4 KB-aligned buffers cannot collide there, but on a 16 KB device they can. Simply tracking 4 KB pieces is not enough: after the first write fault, the whole host page is writable, so later writes to it are not seen.

This also affects performance. Nearby writes cause more uploads and texture reloads, and an invalidation that does not need an exact range can grow to 64-page blocks: 1 MB each instead of 256 KB (`shared_memory.cpp:499-519`).

### 4. Scaled resolves mark data that was never uploaded as valid (medium)

At 1x, a resolve calls `RequestRange` first, so the rest of its host pages is uploaded before being marked valid. Memexport does the same. Above 1x, a resolve only calls `CommitScaledResolveRange` (`src/graphics/vulkan/render_target_cache.cpp:1255-1263`). `MarkRangeAsResolved` then calls `RangeWrittenByGpu` (`src/graphics/pipeline/texture/cache.cpp:344-373`), which marks every host page it touches as valid (`shared_memory.cpp:257-275`, `285-311`). Neighbouring data in the first and last pages may never have been uploaded, so later draws can read whatever was in the GPU buffer. With 16 KB pages, that can include whole neighbouring 4 KB guest pages.

### 5. Downloaded drivers are not checked

See [APK packaging and libadrenotools](#apk-packaging-and-libadrenotools).

### 6. Linux memory calls do not reject partial host pages (low)

On macOS, `AllocFixed` rejects a commit that does not cover whole host pages (`memory_posix.cpp:262-278`). The Linux path and `Protect` have no such check (`memory_posix.cpp:298-315`, `342-375`). An unaligned start fails with `EINVAL`. With an aligned start, the kernel rounds the length up, which could change the protection of neighbouring guest pages.

No reachable caller was found. A search found no calls to these functions outside `xmemory.cpp` and the memory backends, leaving out Direct3D 12 code. In `xmemory.cpp`:

| Code | Result |
|---|---|
| `BaseHeap` allocate, commit and protect (`1358`, `1521`, `1715`) | Safe. Direct host calls need guest pages at least as large as host pages. Smaller guest pages go through `SyncHostPageAccess` |
| `AddVirtualMappedRange` (`503-528`) | Safe. It rounds to whole host pages. Both users, GPU registers (`graphics_system.cpp:148`) and XMA (`xma_decoder.cpp:95`), are 64 KB windows |
| Write-fault recovery (`607-611`) | Uses the real page size |
| `BaseHeap::Restore` (`1166-1241`) | Handles small guest pages, but nothing calls `Memory::Restore` |
| `BaseHeap::Save` (`1151-1160`) | **Not safe.** It calls `Protect` on single 4 KB pages. Nothing calls `Memory::Save`, so it must be fixed before it is used |
| `BaseHeap::Release` (`1629-1642`) | **Not safe for `0xE0000000`.** Its alignment check leaves out `host_address_offset`. It only runs with `protect_on_release`, which is off by default |

### 7. Guest page protection is looser (low)

When guest pages share a host page, `SyncHostPageAccess` gives the host page the most access any committed guest page needs, and keeps watched pages read-only (`xmemory.cpp:927-990`). A read-only or no-access 4 KB page next to a writable one is therefore not enforced, so some bad guest writes will no longer fault. Guest thread stack guards still work: stacks are at `0x70000000`, in the 64 KB heap, so each guard is 64 KB (`include/rex/system/xthread.h:296`, `src/system/xthread.cpp:286-312`). The protected first 64 KB at address 0 also covers whole host pages (`xmemory.cpp:205-209`).

## Checked with no new problem

| Code | Why |
|---|---|
| `memory_posix.cpp` page size and file mappings | Uses `getpagesize()`. `MapFileView` rejects offsets that are not host-page aligned (`499-505`), and `MapViews` aligns them first |
| `mmio_handler.cpp` fault handling (`385-444`) | Uses `page_size()` (`415`) and compares guest addresses, not pages. It relies on `HostToGuestVirtual`, so finding 1 affects it |
| `src/graphics/vulkan/shared_memory.cpp` | Page arrays, upload sizes and sub-page tracking all use `page_size_log2()` (`210-222`, `287-323`, `408-581`). Sub-page pieces grow from 64 to 256 bytes, so tracking is less precise. It is off by default (`34`) |
| Texture addresses shifted by 12 bits (`texture/cache.cpp`) | These are fixed Xbox 360 4 KB units, not host pages |
| `src/core/fiber_android.cpp:96-102` | Fiber stacks are ordinary memory with no guard pages |
| `src/core/mapped_memory_posix.cpp:77` | `mmap` needs a page-aligned offset. Every `MappedMemory::Open` call found maps from 0: `disc_image_device.cpp:33` and `stfs_container_device.cpp:791` directly, and `host_path_entry.cpp:71` through callers that use the default offset (`vfs_dump.cpp:84`, `user_module.cpp:68`) |
| `src/core/fable_2_app.h:243-334` (`alloc-watch`) | Has no page size. It compares addresses with `/proc/self/maps` ranges (`259-285`). The addresses it watches are fixed, but all are in 64 KB heaps. Its arena base, `0x100000000` (`alloc_watch.h:21`), is the first address `Memory::Initialize` tries (`xmemory.cpp:163-170`). T-063 covers the cost of this thread |
| `src/core/fable2_patches.cpp:102-151`, `fable2_address_scan.cpp:55-120` | Both use the heap's guest page size, and the patches change protection through `BaseHeap::Protect` |
| Diagnostics with `0x1000` or 4 KB steps (`src/diagnostics`) | `src/main.cpp` includes these headers only on Windows (`5-24`) |
| Other app code | A search of `src/core/hotfunc` found no `mmap`, `mprotect`, `getpagesize` or `PAGE_SIZE` |

Third-party libraries other than libadrenotools, such as SDL3 and FFmpeg, were not audited. Nor was code generated from the game, apart from the template that creates it.

## Needs a 16 KB device

None of these has been tested:

- What finding 1 looks like in the game, and how early.
- How often Fable II uses the `0xE0000000` heap, and whether its buffers trigger findings 2 to 4.
- Whether bundled Turnip and the system driver load and render correctly. The alignment check only covers how the library is built.
- Whether libadrenotools' linker changes work, and what happens with a 4 KB-aligned downloaded driver. Android's compatibility mode applies to the APK's own libraries. The guide does not say whether it covers drivers loaded from app storage.
- Whether any of the plan's phones can run a 16 KB kernel. T-011 will record each phone's page size.
- The performance cost of T-065 on 4 KB devices. This needs a benchmark on a 4 KB device.

## Proposed follow-up tasks

The IDs follow T-064, the highest in `MASTER_PLAN.md` on 2026-11-30. The coordinator should check they are still free before copying these entries. Until T-004 lands, only one task may change the SDK patch at a time.

### T-065 · Use one 0xE0000000 memory layout on 4 KB and 16 KB Android kernels
- status: todo
- priority: P1
- depends_on: T-003, T-014, T-055
- size: M
- area: sdk
- mode: device

**Acceptance criteria**
- [ ] On Android, the file offset rounding, `host_address_offset`, `PhysicalHostOffset` and `REX_PHYS_HOST_OFFSET` all use the same layout, whatever the page size. Other platforms behave as before
- [ ] A test proves that the compiled offset and `TranslateVirtual` agree at `0xDFFFFFFF`, `0xE0000000`, `0xE0000FFF`, `0xE0001000` and the end of the `0xE0000000` heap, for 4 KB and 16 KB pages
- [ ] The game library is regenerated and rebuilt, and an old game library cannot run with the new runtime
- [ ] The S24 Ultra, OnePlus 13 and Z Fold 8 Ultra pass `tools/bench/analyze.py compare` against their T-014 baselines on 4 KB pages, and the S24 Ultra golden scenes match
- [ ] The game is tested on a 16 KB device, or the PR says that no such device was available and the T-024 check stays in place

~~~task-prompt
## Context
`docs/investigations/16kb-pages.md` finding 1: on a 16 KB kernel the runtime adds `0x1000` to `0xE0000000` addresses, but compiled Android code adds 0. Game code and the GPU then use memory 4 KB apart. Windows already uses one fixed layout. Read `MASTER_PLAN.md` sections "Architecture principles" (1, 5, 6 and 10), "Guardrails for every task" and "Definition of done".

## Task
1. Run `py -3 tools/sdk_patch.py apply`. On Android, always round view file offsets down to at least 16 KB, and always use a `0x1000` offset for addresses from `0xE0000000`. Use one shared constant for the runtime and `PhysicalHostOffset`, and make the code generation templates match. This layout also works on 4 KB kernels, because `0x100000000` is 4 KB aligned.
2. Update both templates that define `REX_PHYS_HOST_OFFSET`. Regenerate the game code locally, and never commit it. Add a check that stops an old game library running with a new runtime.
3. Add the tests, then run `py -3 tools/sdk_patch.py export` and `check`.
4. Benchmark before and after on 4 KB devices. Every compiled guest memory access gains an address check, so the cost must be measured. If the benchmark shows a regression, stop and report the numbers.

## Constraints
- Stay inside `include/rex/system/xmemory.h`, `src/system/xmemory.cpp`, `resources/templates/codegen/pch_h.inja`, `resources/templates/test/ppc_config_h.inja` and the smallest version check needed, all in the SDK and exported to `thirdparty/rexglue-sdk-android.patch`, plus one test, `tests/run_native_tests.py` and `docs/perf/`.
- Don't change how Windows, macOS or desktop Linux behaves. Never commit generated code.
- Keep the T-024 start-up check until a 16 KB device passes.

## Verify
- `py -3 tools/sdk_patch.py check`, `py -3 tests/run_native_tests.py`, the `SDK Android build` run, a Windows desktop build with `build.cmd`, and the `docs/perf/` comparisons.
~~~

### T-066 · Make write-watches check every guest page in a host page
- status: todo
- priority: P1
- depends_on: T-065
- size: M
- area: sdk
- mode: device

**Acceptance criteria**
- [ ] A host page is watched if any of its committed guest pages is writable, and clearing the watch makes it writable if any of those pages is
- [ ] Tests cover four guest pages per host page with free, no-access, read-only and writable pages in different positions, including the `0x1000` offset and the first and last host pages
- [ ] The tests show that 4 KB devices behave as before
- [ ] On Linux, `AllocFixed` and `Protect` reject ranges that don't cover whole host pages, and no caller relied on the old rounding
- [ ] Benchmarks on 4 KB devices show no regression. The game is tested on a 16 KB device, or the PR says none was available

~~~task-prompt
## Context
`docs/investigations/16kb-pages.md` findings 2 and 6: `PhysicalHeap::EnableAccessCallbacks` and `TriggerCallbacks` look only at the first guest page in a host page, so CPU writes to the others can be missed. `BaseHeap::SyncHostPageAccess` already combines all the guest pages. Read `MASTER_PLAN.md` sections "Architecture principles" (1, 5 and 6), "Guardrails for every task" and "Definition of done".

## Task
1. Run `py -3 tools/sdk_patch.py apply`. Move the part of `SyncHostPageAccess` that combines guest pages into a shared function, without its watch check. Use it in `EnableAccessCallbacks` and `TriggerCallbacks`, and keep the existing lock order.
2. Write the tests first. Put the decision in a small function that can be tested without changing real memory protection.
3. Make Linux `AllocFixed` and `Protect` reject partial host pages. Check every caller first, including `BaseHeap::Save` and `BaseHeap::Release`, and fix any that would now fail.
4. Run `py -3 tools/sdk_patch.py export` and `check`, then run the benchmarks.

## Constraints
- Stay inside the SDK's `src/system/xmemory.cpp`, `include/rex/system/xmemory.h` and `src/core/memory_posix.cpp`, the exported patch, one new native test and `tests/run_native_tests.py`, plus `docs/perf/`.
- Don't skip write-watches to avoid the problem. That would hide real CPU changes.

## Verify
- `py -3 tools/sdk_patch.py check`, `py -3 tests/run_native_tests.py`, the `SDK Android build` run and the `docs/perf/` comparisons.
~~~

### T-067 · Stop 16 KB pages losing or exposing GPU data
- status: todo
- priority: P1
- depends_on: T-014, T-065, T-066
- size: L
- area: renderer
- mode: device

**Acceptance criteria**
- [ ] Off-by-default counters record invalidations that discard GPU-written data in a different 4 KB guest page from the CPU write, and scaled resolves that mark unrequested data valid. Results for the benchmark route are in `docs/perf/`, and the PR says which page size they used
- [ ] A CPU write no longer discards GPU data in another 4 KB guest page, including when there are more CPU writes to the same host page after the first fault
- [ ] Scaled resolves no longer mark neighbouring data as valid unless it was uploaded
- [ ] Tests cover both cases with 4 KB and 16 KB pages. Device benchmarks and golden scenes show no regression, including at 2x resolution
- [ ] The game is tested on a 16 KB device, or the PR says none was available and the change stays off by default

~~~task-prompt
## Context
`docs/investigations/16kb-pages.md` findings 3 and 4: `SharedMemory` tracks data per host page. On a 16 KB device, a CPU write can discard GPU data in another 4 KB page. Above 1x resolution, resolves can also mark neighbouring data that was never uploaded as valid. Smaller tracking units alone are not enough, because after the first fault the whole host page is writable and later writes are not seen. Read `MASTER_PLAN.md` sections "Architecture principles" (1, 3, 5, 6 and 8), "Guardrails for every task" and "Definition of done".

## Task
1. Run `py -3 tools/sdk_patch.py apply`, and add the counters behind a cvar that is off by default. Measure before changing behaviour. If no device can run a 16 KB kernel, simulate 16 KB tracking in a test and say that it is a simulation.
2. Compare at least two fixes for the CPU write problem, such as copying GPU data back before discarding it, or comparing each 4 KB piece with a saved copy before uploading. Record the correctness, memory and speed trade-offs, and get the owner's choice before writing the fix.
3. For scaled resolves, request the partly covered first and last host pages before marking them valid, and check the order against the GPU write.
4. Put the new behaviour behind a cvar that is off by default, document it, then run `py -3 tools/sdk_patch.py export` and `check`.

## Constraints
- Stay inside the SDK's `src/graphics/shared_memory.cpp`, `include/rex/graphics/shared_memory.h`, `src/graphics/vulkan/shared_memory.cpp`, `include/rex/graphics/vulkan/shared_memory.h`, `src/graphics/vulkan/render_target_cache.cpp` and `src/graphics/pipeline/texture/cache.cpp`, the exported patch, one native test and `tests/run_native_tests.py`, plus `docs/RENDERER_OPTIONS.md` and `docs/perf/`.
- The default on 4 KB devices must not change.

## Verify
- `py -3 tools/sdk_patch.py check`, `py -3 tests/run_native_tests.py`, the `SDK Android build` run, and benchmark and golden-scene comparisons at 1x and 2x.
~~~

### T-068 · Reject drivers that cannot load on 16 KB devices
- status: todo
- priority: P2
- depends_on: T-055
- size: S
- area: launcher
- mode: agent

**Acceptance criteria**
- [ ] When the page size is above 4096, the launcher rejects a driver if any `PT_LOAD` segment's `p_align` is below that page size, and shows a clear error. 4 KB devices accept the same drivers as before
- [ ] Malformed, truncated or segment-free drivers are rejected on 16 KB devices, with no unbounded reads
- [ ] Unit tests cover 4 KB and 16 KB pages, good and bad drivers, and malformed files

~~~task-prompt
## Context
`docs/investigations/16kb-pages.md` finding 5: `DriverStore.validate` only checks that a driver is an arm64 ELF file. If a driver cannot load, libadrenotools can use the system driver while the log says the custom driver loaded. Read `MASTER_PLAN.md` sections "Guardrails for every task" and "Definition of done".

## Task
1. Write the unit tests first, using small generated ELF64 files. `tools/android/check_elf_alignment.py` shows the checks and malformed cases to cover.
2. Read the page size with `Os.sysconf(OsConstants._SC_PAGESIZE)`. Pass it into the validation code, so the unit tests don't need a device. Keep every read bounded.
3. Show the error through the existing driver install error path, and add an `android/CHANGELOG.md` entry.

## Constraints
- Stay inside `android/app/src/main/java/org/fable2/recomp/DriverStore.java`, `android/app/src/test/java/org/fable2/recomp/DriverStoreTest.java` and `android/CHANGELOG.md`. No new dependencies.
- Don't change which drivers work on 4 KB devices.

## Verify
- `cd android && gradlew.bat :app:testDebugUnitTest` (`./gradlew` on Linux/macOS).
~~~

### T-069 · Check the finished APK for 16 KB alignment
- status: todo
- priority: P1
- depends_on: T-005, T-055
- size: S
- area: build
- mode: device

**Acceptance criteria**
- [ ] `tools/android/build.py` runs `check_elf_alignment.py` on the finished APK, including `libmain.so`, and fails if the check fails
- [ ] Tests prove that the build fails when the check fails and passes when it passes. The PR records the result for each library in a real debug and release APK, without sharing an APK or library

~~~task-prompt
## Context
T-055 added the alignment check to CI, but CI cannot build `libmain.so` without game files, and `tools/android/build.py` did not exist yet. Read `MASTER_PLAN.md` sections "Guardrails for every task" and "Definition of done".

## Task
1. Write the test first. After Gradle finishes, have `tools/android/build.py` run the checker on the APK it just built. Use the exact path, so an old APK cannot pass by mistake.
2. Run it on a real debug and release build on the owner's PC.

## Constraints
- Stay inside `tools/android/build.py` and its existing test file. Never upload or commit an APK, `libmain.so` or any other file built from the game.

## Verify
- `py -3 -m unittest discover -s tests -p "test_*.py"` and the build output for both APKs.
~~~
