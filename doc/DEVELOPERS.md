# THE KING IS BACK - developer notes (Canon 5D Mark III, firmware 1.2.3)

This file is for people who want to build, change or review this fork of Magic Lantern.
User documentation is in `doc/README.user` and in the release README; the list of files changed
against upstream, the license notice and the credits are in `NOTICE`.

Sections marked `TODO(F)` describe interfaces that are still being reduced before v1.0 and will be
rewritten when that work is finished.

## 1. Architecture: one source, two outputs

The same source tree produces two things:

* **The product (release package)** - the ML core (`autoexec.bin` + `ML/modules/5D3_123.sym`), our six modules
  `lvfix`, `crop_rec`, `mlv_lite`, `lvplay`, `ui`, `sd_uhs` and seven upstream modules `mlv_snd`, `lua`, `file_man`,
  `dual_iso`, `silent`, `ettr`, `focus_sq`, all compiled from this tree by `make release` (section 5).
  The product writes nothing to the card except recordings, settings and the files the user asks for.
* **A development kit** - separate modules used only while developing (measurements, logs, automated camera tests).
  They are not published with this source and are never part of the release package. The product does not depend on them:
  it only offers narrow, versioned, read-mostly interfaces (section 3) that a kit module looks up through a weak symbol.
  Without the kit every such pointer is 0 and the product does exactly the same work as with the kit loaded.

Rule of thumb: product code measures only what it needs for its own decisions. Anything that exists only to observe
(logs, counters without a reader, probes, test provocations) belongs in the kit, behind the diag interface.

Module loading (`src/module.c`): all modules are linked together in **one TCC state** at boot. `core_modules[]`
lists the modules that always load (mlv_lite, crop_rec, mlv_snd, sd_uhs, file_man, dual_iso, silent, ettr, focus_sq,
lvfix, lvplay, ui); every other module (here: lua) loads only with `ML/SETTINGS/<NAME>.EN`.
Consequences:

* a global symbol defined in two modules is reported as "defined twice" and the first loaded definition wins -
  keep module globals `static` and export only what an interface needs (some upstream code, e.g.
  `silent/lossless.c`, is linked into two modules on purpose and is identical in both);
* the code + data + bss of all loaded modules is one contiguous allocation made at boot. If it does not fit in the
  largest free block of the normal heap, ML falls back to shooting memory, Canon live view then lacks its JPEG
  memory suite and the camera stops with ERR70 right after start. Keep an eye on module size (no large static
  buffers, see section 4).

## 2. Module map and layers

| Module | Layer | What it does |
|---|---|---|
| `lvfix` (new) | image hardware path | Live view for the Crop mood presets: full-scene 1x3 anamorphic preview, desqueezed, also during REC; geometry of the preview path per mode; transition covers; the playback hardware path and the LJ92 hardware decoder used by lvplay; REC support for mlv_lite. Includes `lvfix_tab.bin`, a binary table linked into the module. |
| `crop_rec` (modified) | sensor / timing | The Crop mood menu and presets (1x3 5.7K / 4.1K, 1x1 3.3K and others, 3x3 1080p 23.976 / 25 / 39 fps), sensor and timing register sets, HDMI geometry. Exports read-only preset state used by lvfix, mlv_lite and lvplay. |
| `mlv_lite` (modified) | recording | RAW/MLV recording for the presets, REC preview brightness, AE/WB handling during REC, lossless compression (`silent/lossless.c`). |
| `lvplay` (new) | player | In-camera MLV player started with PLAY: gallery, playback, delete, `.M00` spanning; uses lvfix for the hardware path. |
| `ui` (new) | user interface | Q menu, Canon bars handling, button assignments in live view. |
| `sd_uhs` (modified) | SD card | SD overclock presets; overclocked presets read at 96 MHz and write at the preset clock (a read error at a high clock locks the Canon SD driver until restart). |
| upstream modules | - | mlv_snd, lua, file_man, dual_iso, silent, ettr, focus_sq: unchanged sources (silent links the modified `lossless.c`). |

Changes in the ML core (`src/`) are listed per file in `NOTICE`. The main ones: boot screen, solid black outside the
recorded frame (never simulated bars), overlays and menu on the HDMI 1080 canvas, false color inside the recorded
frame, fatal message overlay, `core_modules[]`.

## 3. Interfaces between modules

All interfaces follow the same pattern: the providing module exports **one** function `x_get_*(int ver)` that returns
a pointer to a constant structure when `ver` matches its own version, otherwise 0. Clients declare it
`__attribute__((weak))`, call it only if it is non-zero, and treat a 0 result as "feature not available".
Structures only grow at the end. The direction of dependencies never reverses.

* **`lvfix_api.h`** - `lvfix_get_api(LVFIX_API_VER)`: lvfix -> lvplay. Hardware path control for playback (source
  from memory, decoder, geometry, mode switch), client registration (`set_client`) for the tick, GUI release,
  shutdown and power callbacks. lvplay does not start without it.
* **`lvfix_diag.h`** - `lvfix_get_diag(LVFIX_DIAG_VER)`: lvfix -> development kit. Two slots; taps on existing hooks
  (tick, engio, register lists, STOP/START lists, log events), read-only state table, configuration list,
  `fio_ok()` as the only card-write gate, an optional memory pool that exists only when a kit asks for it.
  Callback rules are in the header: no MMIO and no waiting in the engio tap, never called after the power switch.
  Version 3 (`LVFIX_DIAG_VER 3`) contains:
  * hooks a client attaches with `attach(slot, hooks)` (slot 0 = lvdbg, slot 1 = lvtest): `tick` (rl_task, ~10/s),
    `engio` / `edo` / `rov` (register writes outside REC, RAM only), `init` (diag pool request, slot 0), `ev`
    (log events `LVFIX_EV_*`), `stop` / `win` / `start` (STOP and START lists, hot path, RAM only), `ev2` (event with an
    argument, RAM only) and `log` (one log line from a product function: `kind` + 3 arguments, the kit formats the text);
  * read-only data: `build_id`, event counters `tev` (`LT_*`), hook call counts `hk`, the per-second live view record
    `lv_sec` (last 30 s), the configuration list `cfg`, the generated state table `dst` with its hash, and `tel`
    (counters used by the test module);
  * actions: `fio_ok()` (the only card-write gate), `mem()` (diag pool, exists only when a kit asks for it) and
    `inject(kind, ms)` (test intervention, only from the `tick` hook; `LVFIX_INJ_D1` = preview watchdog sees a stalled
    develop for `ms`).
  In lvfix every tap is a macro (`DIAG_EV`, `DIAG_STOP`, `DIAG_WIN`, `DIAG_START`, `DIAG_EV2`, `DIAG_LOG`) that loads one
  pointer and calls it only when a kit is attached; the tap itself formats nothing and reads no MMIO or clock.
  `DIAG_LOG` kinds carry a sub-kind in bits 8..15 (`LVFIX_LOG_x | k << 8`); the kit dispatches on `kind & 0xFF`.
  Without a kit no tap is called, nothing is allocated, no file is written and no menu item exists.
* **`lvplay_tapi.h`** - `lvplay_get_tapi(LVPLAY_TAPI_VER)`: lvplay -> test module. Actions are exactly the user's
  actions (play the selected clip, next clip, exit), state is read-only. Without a test module nothing is called.
* **crop_rec / mlv_lite exports** - a few read-only globals (current preset, record size, bit depth) declared weak by
  their readers. `TODO(F)`: list them here once the F cleanup has settled the set.
* **Generated state table** (`lvfix_dst.*`) - the table of lvfix state that the kit may read is generated from the
  lvfix source together with a hash; product and kit must come from the same source, so deploy and test always the
  whole module set, never a single module. The generator is `modules/lvdbg/kitgen/kitgen.py` (see its README):
  `gen` rebuilds the table, the kit declarations and the inline copies from the lvfix source (run after every lvfix
  change that touches declarations; running it twice must give no change), `prune` drops names the kit no longer
  reads, and `move F1,F2` moves diagnostic functions with their closure (functions and data used only by them) from
  lvfix into `lvdbg_lvfix.c`, replacing the call in lvfix by a tap. A move is checked with `--dry` first: it lists
  data the moved code writes that lvfix keeps (must be read only by the kit) and callers outside the moved set.

## 4. Safety rules

These rules come from real failures on the camera (frozen camera with the LED on, a corrupted exFAT card,
ERR70, hangs). Breaking one needs a written reason why it does not apply.

**Power switch and the card**
1. After the first power-switch event (GUI events 95 / 91 / 89, shutdown request) do **nothing**: no timers, hooks,
   patches, file I/O, reads or polling. Canon is shutting down; anything else can freeze it with the LED on.
2. No card writes after that event. Every write goes through the single gate (`fio_ok()` / the module's append
   helper), never directly through FIO, so the gate can refuse it during REC and shutdown.
3. The SD card has priority: after the first write error stop writing; automated tests run on CF; modules do not read
   the SD card outside the player.

**Canon tasks and hooks**
4. In a hook running in a Canon GUI or property task: never sleep, wait or touch heavy hardware - set a flag and
   return; do the work in your own task.
5. The engio hook (ARM register writes, thousands of calls per second) only records into RAM: no MMIO, no waiting.
6. MMIO of blocks protected by a hardware lock (e.g. `C0F13xxx`, `C0E2xxxx`, `C0E0xxxx`) is read only through
   `shamem_read`, never with a direct load; writes only while holding the lock.
7. Registers the image hardware reads live are written **synchronously** in the reconfigure / engio hook. From a tick
   or poll, only request a live view bounce; do not push MMIO from there.
8. Do not force outputs that Canon derives (derived scaler / compositor registers, derived config values, YUV).
   Change the inputs of the derivation instead (readout, descriptors, develop buffers), always as a coherent set taken
   from the 5D3 ROM; a single-register change of a derived value freezes the pipeline.

**Memory, tasks, patches**
9. `shoot_malloc_suite(0)` never while live view may run (also not in init) - it takes Canon's JPEG memory suite
   (ERR70). Large buffers are allocated once at module load.
10. No new permanent tasks (the task table is full: 101 / 104) and no large `.bss` (100 kB+). ML tasks have small
    stacks (~2 kB): small buffers `static`, large ones allocated when used. Patch slots are full (32 / 32): adding one
    means removing one.
11. Hooks on ML core functions only through `&symbol` with a check of the expected instruction, never a fixed address.
    `patch_hook_function` only on ARM code; ROM code is patched with `patch_instruction`, not `patch_memory`.
12. Outside the mode a fix is for, apply nothing; every lasting RAM change has a way back.

**Code**
13. ML / DryOS `snprintf`: no `%%`, `%u`, `%-Ns`, `%c`; the number of conversions equals the number of arguments.
14. Diagnostics live behind a switch or in the kit; the default state in the code is the safe one (levers 0).
15. The first log line of a diagnostic run states the build id and the effective configuration.

## 5. Build, install, release

**Toolchain.** Core and modules are built with **arm-none-eabi-gcc 8.3.1** (Debian/Ubuntu package
`gcc-arm-none-eabi` 15:8-2019-q3). A core built with gcc 12 does **not** start on the camera. Check every output:

```
arm-none-eabi-readelf -p .comment platform/5D3.123/magiclantern   # 8.3.1 (+ 4.6.2 from the prebuilt newlib)
arm-none-eabi-readelf -p .comment modules/lvfix/lvfix.mo           # 8.3.1 only
```

If another compiler is first in `PATH`, put the right one first (e.g. `PATH=/usr/bin:$PATH`).

**Core.** `make -C tcc clean && make -C platform/5D3.123 clean && make -C platform/5D3.123`
(`make clean` in the platform directory does not clean `tcc/`; stale TCC objects from another compiler end up in
the core). Output: `platform/5D3.123/autoexec.bin` and `5D3_123.sym`.

**One module.** `make -C modules/lvfix`. The final `.dep` step runs `checkdep.py` with python2; without python2 it
fails with "Error 127" after the module is already built - harmless. `make -C modules/lvfix nodep` skips it.
`mlv_lite` and `silent` share `modules/silent/lossless.o`: build mlv_lite first (as the upstream module list does).

**Release.** `make release` (top level) or `make -C platform/5D3.123 release`, options `RELEASE_VERSION=1.0`
and `RELEASE_OUT=<dir>` (default `release/`). `tools/release/build_release.sh`:

1. refuses a dirty tree (the build id comes from `git describe`);
2. cleans and builds the core and the 13 modules in a fixed order;
3. `tools/release/check_release.py` checks the compiler of every object, the module set (no development module),
   that every undefined symbol of every module is exported by the core or another packaged module, then writes
   `MANIFEST.txt` and a reproducible ZIP (sorted entries, timestamp of the source commit);
4. keeps the binaries next to the package (`<name>_bin/`, including the core ELF and `BUILD_ID.txt`).

`build_release.sh --prebuilt DIR` packages already tested binaries without compiling - the release ZIP must contain
exactly the binaries that passed the camera test gate. Modules are byte-for-byte reproducible with the same compiler
and commit; `autoexec.bin` differs only in the build date.

Before a release also run `tools/release/notice_check.sh` (every file changed against the upstream base is named in
`NOTICE`).

**Install.** Camera firmware 1.2.3. Copy `autoexec.bin` and the `ML` folder to the root of the CF card;
`ML-SETUP.FIR` is only for a first install (sets the boot flag). Lua loads only when enabled in the ML menu
(Modules) and needs about 220 kB of the module memory block.

## 6. Testing

The user-facing description of the release gate (method, criteria, parts, what is not covered, results) is
`doc/TESTING.txt`; it ships as `ML/doc/TESTING.txt`.

* Every change is tested on the camera with a prediction written down before the run (which number changes and to
  what). One variable per variant; an experimental lever is a runtime variable in `.data`, default off, with a
  counter in the log that proves it was used.
* A release candidate goes through a camera test gate: automated passes over all Crop mood presets x bit depths
  (live view, REC, playback, HDMI where relevant) using the development kit, then a run of the exact release package
  on a clean card without the kit (fresh `ML/SETTINGS`).
* Gate criteria used for a release: the full automated pass (every Crop mood preset x bit depth: live view, REC with a
  check of the recorded clip, playback, Dual ISO, HDMI matrix) with no error except documented false alarms and no
  crash or assert; targeted parts for the zoom bounce, X0 on HDMI, the release extras and the 720p high frame rates;
  then the release package alone on a clean card (no new files in `ML/LOGS`, REC, player via PLAY, power switch in
  live view and during playback with the card LED going off), five starts with power off. The development kit that
  runs the automated parts is not part of the release package.

## 7. Proving "no change"

Refactoring and cleanup must not change behaviour, and that is shown, not assumed:

* gcc 8.3.1 builds are reproducible: the same commit gives byte-identical `.mo` files, so a cleanup that should not
  change code is checked by comparing the objects before and after (symbols with `nm`, code and data sections);
* a comment-only change is checked by stripping comments and whitespace from both versions and comparing, and by
  comparing the objects built with `__LINE__` fixed to 0 (assert messages contain line numbers);
* differences that are expected (build id strings, line numbers) are listed explicitly; anything else is a change.

`TODO(F)`: the comparison scripts (semantic object compare, comment compare, core object compare) move into `tools/`
in this repository.

## 8. Telemetry kept in the product

Rule: a counter or state variable stays in a product module only if the product itself reads it, or if the test
module, a log checker or the release gate needs it and it cannot be produced in the kit from the taps. Everything
else is either in the kit or deleted (a variable that is only written is deleted, not kept "for later").

**lvfix exports read by other product modules** (weak on the reader side, the product works without them):

| export | reader | purpose |
|---|---|---|
| `lvfix_pwr_ev` | crop_rec, mlv_lite, ui, lvtest | mirror of the first power-switch event: no card write, no hook work after it |
| `lvfix_ext`, `lvfix_h2`, `lvfix_out_lcd` | crop_rec, lvplay, ui | external output state (HDMI / AV / hot plug), HDMI with the 1x3 preview |
| `lvfix_c169`, `lvfix_c169_ok`, `lvfix_c169h` | crop_rec, lvplay | 16:9 LCD / HDMI preview window prepared and allowed |
| `lvfix_te2m`, `lvfix_te2w`, `lvfix_te2rec`, `lvfix_ctl_n` | crop_rec | handshakes before a live view restart (preview tables ready, control loop ran) |
| `lvfix_x5h`, `lvfix_x5h_ok` | lvplay, crop_rec | 1x1 preview / player allowed on HDMI for the running preset |
| `lvfix_zb_ph`, `lvfix_zb_wait_x1` | crop_rec | zoom bounce phases and the x1 wait gate |
| `lvfix_a1_active`, `lvfix_ld_ok`, `lvfix_og_rdspan`, `lvfix_raw_partial`, `lvfix_native_preview`, `lvfix_gd_rect` | mlv_lite | recording must not overlap the 1x1 preview read; full prepro set; preview geometry |
| `lvfix_ttl_wait`, `lvfix_ttl_prio`, `lvfix_ttl_keep`, `lvfix_ttlm_pre`, `lvfix_ttlm_post` | mlv_lite | compression task scheduling around the preview read (`ttlm_*` are pure taps) |
| `lvfix_a1cover`, `lvfix_raw_hold`, `lvfix_nobnc`, `lvfix_fire_run_ok`, `overlay_*` | lvplay, ui | covers and key lock, RAW hold while the player owns the REC key, skip of a redundant bounce |
| `lvfix_dbgkit` | crop_rec, lvdbg, lvtest | 1 while the development kit is attached (Preview guard Auto = Log only with the kit) |

**Read by the test module** (lvtest, through the diag interface): `tel` (`rrs` lock after REC, `hz` freeze probe hooks,
`k4`/`k4h`/`k4r` channel 4 guard, `e40` clip counters, `hs_blk` swallowed half-shutter, `hflat_sub()`), `tev`
(`LT_*` event counters), `lv_sec` (per-second ring: STOP lists, full frames, pyramid repeats, freeze flags, mode;
1/s in ctl_task, also used by the product for the pyramid health criterion `pyr_rep_s`).

**Read by the kit through the state table** (`lvfix_dst.names`, generated): state the product keeps for its own
logic plus the counters the kit formats into the BOOTFIX / LVR / summary lines that the log checkers parse.
The product never reads the kit; the kit reads this table only.

Still plain exports in v1.0, read only by the kit or the test module (candidates for `tel` / the state table later):
`lvfix_cr86`, `lvfix_pz7` (player summary lines, kit only), `lvfix_x5cp_tfail`, `lvfix_zb`, `lvfix_zb_gate`,
`lvfix_lvg_stress`, `lvfix_zbs_bounce` (zoom bounce test). State-table counters that feed no checked log line are
deleted, not moved.
