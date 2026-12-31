# Guide

Detailed reference for THE KING IS BACK v1.0 (Canon 5D Mark III, firmware 1.2.3). Overview and installation: [README](../README.md). "Base build" is the 5D Mark III build by Arnaud Sintes (asintes), commit `bdc4796a`, 27 March 2024.

Contents: [Modes](#1-recording-modes) · [Preview](#2-live-preview) · [HDMI](#3-hdmi-monitor) · [Menus](#4-menus-and-settings) · [Player](#5-player-and-gallery) · [Compared with the base build](#6-compared-with-the-base-build) · [Fixes](#7-fixes) · [Limitations](#8-known-limitations)

---

## Canon settings

Starting from Canon's default settings, change this in the Canon menu:

| Canon menu item | Set to | Needed for |
|---|---|---|
| Image quality | **RAW** | Photo features that work on RAW files, such as Dual ISO photos |

The movie recording size does not have to be set by hand, see [Canon movie size](#canon-movie-size).

## 1. Recording modes

All modes are in **Movie > Crop mood** and record MLV RAW. The high frame rates (45 to 59.94) run in Canon 1280x720, all other modes in Canon 1920x1080. The camera sets the size that the chosen mode needs. The name Crop mood comes from Bilal Fakhouri's EOS M builds.

### 1x3 anamorphic (full sensor width, desqueeze 3x in post)

| Mode | Recorded | After desqueeze | fps | Default preview on the camera screen |
|---|---|---|---|---|
| 5.7K 2.46 | 1920x2340 | 5760x2340 | 23.976 | Full |
| 5.4K 2.39 | 1808x2268 | 5424x2268 | 23.976 | Full |
| 5.4K 2.35 | 1808x2300 | 5424x2300 | 23.976 | Full |
| 5.1K 2.20 | 1712x2334 | 5136x2334 | 23.976 | Full |
| 4.7K 2:1 | 1552x2328 | 4656x2328 | 23.976 | Full |
| 4.1K 16:9 | 1360x2296 | 4080x2296 | 23.976 | Full |
| UHD 16:9 | 1280x2160 | 3840x2160 | 23.976 | Full |
| 5.7K 1.53 (full sensor height) | 1920x3760 | 5760x3760 | 15 | Full |

### 1x1 (1:1 pixels, no binning)

| Resolution | Aspect ratio: recorded size | fps | Preview choices |
|---|---|---|---|
| 5.8K (full sensor) | 3:2: 5784x3856 | 5 / 6 / 7.4 | Full, Centre |
| 4K | 2.71: 4096x1510 | 23.976 | Full, Centre |
| UHD | 2.50: 3840x1536 | 23.976 | Full, Centre |
| 3.5K | 2.39: 3520x1472 · 2.35: 3520x1498 · 2.20: 3520x1600 | 23.976 | Full, Centre |
| 3.3K | 16:9: 3264x1836 | 23.976 | Full, Centre |
| 3.3K | 2.39: 3264x1366 · 2.35: 3264x1388 | 23.976 | Full, Centre |
| 3K | 1.60: 3072x1920 | 23.976 | Full, Centre |
| 3K | 16:9: 3072x1728 · 2.39: 3072x1286 · 2.35: 3072x1308 | 23.976 | Full, Centre |
| 2.8K | 16:9: 2880x1620 · 2.39: 2880x1206 · 2.35: 2880x1226 | 23.976 | Full, Centre |
| 2.5K | 16:9: 2560x1440 · 2.39: 2560x1072 · 2.35: 2560x1090 | 23.976 | Full, Centre |
| 2K | 16:9: 1920x1080 | 23.976 | Full, 1:1 |
| 2K | 3:2: 1920x1280 | 23.976 | Full |

### 3x3 (full sensor width, Canon binning)

| Mode | Recorded | fps | Canon movie size (set by the camera) |
|---|---|---|---|
| 1080p 3:2 | 1920x1280 | 23.976 / 25 / 39 | 1920x1080 23.976 |
| 1080p 16:9 | 1920x1080 | 23.976 / 25 / 39 | 1920x1080 23.976 |
| 1080p 16:9 | 1920x1080 | 45 | 1280x720 50/60 |
| 1050p 1.83 | 1920x1050 | 48 | 1280x720 50/60 |
| 960p 2:1 | 1920x960 | 50 | 1280x720 50/60 |
| 804p 2.39 | 1920x804 | 59.94 | 1280x720 50/60 |

"39" is exactly 38.977 fps.

### Bit depth

| Setting | Use |
|---|---|
| 14 bit | Default, best quality |
| 12 bit, 10 bit | Smaller files, longer clips |
| 9 bit | Smaller still; colour steps can show at low ISO |
| 8 bit | Smallest files, **lowest quality**: banding and colour steps in shadows |

- 45 to 59.94 fps always record 14 bit.
- 5.8K and 5.7K 1.53 always record 14 bit.

### Custom modes (Movie > Custom modes)

Eight empty slots, CM1 to CM8, for your own complete setups. The camera creates them at the first start.

1. Choose a slot in Movie > Custom modes and restart the camera. An empty slot starts with the default settings.
2. Set everything as you want it. It is saved in that slot.
3. OFF returns to the main settings. Every change takes effect after a restart.

---

## 2. Live preview

| Preview | What you see | Where |
|---|---|---|
| **Full** | The whole recorded frame | All modes. In 1x3 it is built from RAM, one frame later |
| **Full LL** | Desqueezed live preview with the lowest latency; 97 to 100 % of the frame height | 1x3 |
| **Centre** | The centre at 1:1, for checking focus; gives the longest clips | 1x1 except 2K |
| **1:1** | Every sensor row, sharper | 2K 16:9 |

- The preview stays on while recording. Exception: 5.8K at 7.4 fps shows Centre during recording, whichever preview is selected.
- If Full cannot run in 1x3, Full LL runs instead and the menu says why. This happens on HDMI, with uncompressed 12/10 bit, or with RAW video OFF.
- At 45 to 59.94 fps the preview shows roughly the top 80 to 94 % of the frame. The recording has the full height.
- At 48 fps the preview skips about 2 % of the frames while recording. The recording is complete.
- A mode change, zoom or return from the player shows a black "Loading ..." screen instead of a squeezed or broken picture.
- Hold the half-shutter (lens on MF) to zoom 5x or 10x in any mode; release it to go back.

---

## 3. HDMI monitor

The base build had no HDMI code for its crop modes, so 1x3 was squeezed on the monitor. This version shows on a monitor with a 1080 input what you would see on the camera screen: the live picture, recording status, ML menu, RATE menu, gallery and player.

**Display > External monitor > HDMI preview**

| Choice | Result |
|---|---|
| **Fill width** (default) | 1x3 desqueezed, 2.46 edge to edge; cropped ratios up to about 1770 px wide |
| **Same as LCD** | 1x3 desqueezed, same framing as the camera screen |
| **Native** | Canon's own picture (1x3 stays squeezed) |

| On the monitor | What works |
|---|---|
| 1x3 | Desqueezed preview (Full LL), also while recording |
| 1x1 | Full and Centre; the picture is about 1080 to 1920 px wide depending on the mode |
| 3.3K 16:9 Full | Can be shown with fewer rows, so it looks softer |
| 2K 1:1 | Shown as 2K Full |
| 3x3 | 1080p 3:2 and 16:9, and 45 to 59.94 fps in the correct proportions |
| 5.8K and 5.7K 1.53 | Preview from RAM |
| ML menu, info bars, overlays, RATE menu | Scaled and placed for the 1080 picture |
| Player and gallery | Work on the monitor, including the high frame rates |

Connect the cable while the camera is off. 480p, mirroring and AV out show Canon's preview. Only one monitor has been tested thoroughly.

---

## 4. Menus and settings

### Three menu styles (Prefs > Movie menu)

| Style | How you choose a mode |
|---|---|
| **Crop mood** (default) | Mode (1x1 / 1x3 / 3x3), then Resolution, Aspect ratio and Frame rate |
| **Crop presets** | Category (Anamorphic / 16:9 / 3:2 / HFR), then one finished preset, e.g. "1x3 5.7K 2.46 24" |
| **Original** | The old Presets, Bitdepth and Ratio menus of the base build |

Crop mood and Crop presets are two views of the same settings, so switching between them never changes the active mode. Each category remembers its last preset. Original turns Crop mood off; switching back restores your mode.

A new mode is applied on SET, with the ML menu still open, or from the RATE menu in live view. Live view restarts behind a loading screen and returns when the new picture is ready, usually within 1 to 4 seconds (1x3 Full from RAM about 2 to 4 seconds).

### Canon movie size

The high frame rates (45, 48, 50 and 59.94 fps) run in Canon 1280x720, all other modes in Canon 1920x1080 at 23.976 fps. The camera sets the size by itself:

- **ML menu:** SET applies the mode together with the Canon size, and the menu stays available. Closing the menu applies a new choice too.
- **RATE menu:** the same, straight from live view.
- **Player and gallery:** a clip that needs the other size switches the camera, and your size and mode come back after playback.
- **Crop mood OFF** brings back the size that was set before Crop mood changed it.

If you change the movie size in the Canon menu later, your setting is kept. The camera then records Canon's native size, the menu says so, and SET on the Crop mood choice switches back.

In the autotest of 31 December 2026, SET brought the menu back with the new mode after 1.9 to 3.8 seconds (10 changes). 20 changes of the Canon size in a row took 0.9 to 1.8 seconds each. In one other change live view started only at the second attempt, after 9 seconds.

### Movie > Crop mood

| Item | Choices |
|---|---|
| Resolution, Aspect ratio, Frame rate | Only what works in the selected mode (Crop presets shows one **Preset** item instead) |
| Bit depth | 14 / 12 / 10 / 9 / 8 bit |
| Dual ISO | OFF / **Clean preview** (dual only while recording) / Always dual |
| Preview | See [Live preview](#2-live-preview) |
| Sound | ON / OFF |
| Hacks > Small hacks | OFF / AF off / AF on |
| Hacks > More hacks | OFF / lvface / lvface + aewb (default; locks exposure and white balance while recording) |
| Recorded, Crop factor | Shows the recorded size and sensor area |

### Other settings added in this version

| Where | Setting | Choices |
|---|---|---|
| Movie > RAW video | **Smaller files** | ON (default) / OFF. Lossless, same pixels: 12 bit up to about 25 % smaller, 10 / 9 / 8 bit up to about 50 % |
| Movie > RAW video | **Require SD card** | OFF (default) / ON. With card spanning, REC starts only when the SD card is ready |
| Movie > Shutter Lock | **Lock** | OFF (default) / Custom / 180°. Holds the shutter speed in movie mode with the mode dial on M; a turned dial is set back. 180° follows the frame rate: 1/50 at 23.976, 1/100 at 50, 1/125 at 59.94 fps |
| Movie > Shutter Lock | **Custom shutter** | The value held by Custom. Choosing one turns Custom on; a shutter set in the RATE menu while Custom is on becomes the new value |
| Expo > Dual ISO | **3x3 modes** | Enhanced (default; clean preview, aligned rows) / Standard |
| Display > External monitor | **HDMI preview** | Fill width / Same as LCD / Native |
| Display | **REC brightness** | OFF / +1 / +2 / Max, only while recording |
| Display > Canon screen | **16:9 bars** | Show / Hide (default) |
| Display > Canon screen | **Bottom bar** | Canon / On change / Never (default) |
| Prefs > Button shortcuts | **Q**, **Creative photo**, **M-Fn / LIGHT x2** | Canon, False color, Global Draw, Zebras, Focus peaking, Cropmarks, Spotmeter, Waveform, Vectorscope, Level, Ghost image, Dual ISO, Shutter lock |
| Prefs > Button shortcuts | **RATE** | Quick menu (default) / Canon |
| Prefs > Button shortcuts | **Half-shutter** | Zoom 5x / Zoom 10x (default) / Canon |
| False color | **ARRI**, **ARRI overlay** | Two new palettes next to the six existing ones |
| False color | **Refresh** | 1/4 / 1/2 / Every frame |
| Cropmarks | **Outside frame**, **Record frame** | Black (default) or Clear outside the recorded area; thin frame around it |
| Modules | **Pinned module memory** | ON (default) / OFF. Modules load at the same address at every start |

### Button shortcuts (Prefs > Button shortcuts)

- **Q**, **Creative photo** and **M-Fn / LIGHT x2** keep their Canon function until you choose another one. One press switches the function on, the next one off, and a short message confirms it.
- **M-Fn / LIGHT x2:** press M-Fn or LIGHT twice quickly.
- **Shutter lock** on a button always sets and locks 180°, whatever was chosen in the menu. The next press unlocks the shutter.
- With Global Draw off, a shortcut to an overlay turns it on too, and off again together with the overlay.
- The shortcuts work in live view only, not in menus and not while recording.

### RATE quick menu (in live view)

Change everything without opening the ML menu: Mode, Resolution, Aspect, Frame rate, Aperture, Shutter, ISO, Recovery ISO, WB, Dual ISO, Bit depth, Global Draw, Zebras, Focus peaking, False color, Histogram, Cropmarks.

- Joystick up/down selects an item, left/right changes it, RATE or MENU closes.
- A new mode, resolution, aspect ratio or frame rate is shown in yellow until SET applies it. Closing the menu without SET keeps the current mode.
- **Recovery ISO** is set as a distance of -6 to +6 EV from the Canon ISO and follows it.
- **Dual ISO setup** (Q on the Dual ISO item): pick the ISO for the highlights, then for the shadows, live on screen.

---

## 5. Player and gallery

The base build includes the software player `mlv_play`. This version replaces it with a player that uses Canon's hardware decoder and the live view picture path, so clips are desqueezed and developed like the preview.

| Button | During playback | In the gallery |
|---|---|---|
| PLAY / MENU | Exit | Exit |
| SET | Pause / play | Play clip |
| Joystick | Step by frame (hold = fast) | Move |
| Top dial | Previous / next clip | |
| Rear dial | -5 s / +5 s | |
| INFO | On-screen info | Legend |
| Zoom | Open the gallery | Play clip |
| Trash | Delete clip | Delete clip(s) |
| RATE | | Select several clips |
| Q | | Small / large previews |
| Creative photo | Sound on / off; real time / slow motion in high frame rate clips | |

- Plays compressed clips recorded by this build in 1x3, 1x1, 3x3 and the high frame rates, with sound.
- Plays clips split across the CF and SD cards.
- Switches the camera to the clip's mode and back again.
- From Canon 1280x720, high frame rate clips play in the running live view, centred on black; a clip taller than the picture is cut equally at the top and bottom. For the gallery and for all other clips the camera switches to Canon 1920x1080 and returns to your size and mode afterwards.
- High frame rate clips play in real time with sound, or as slow motion (23.976 fps) without sound.

---

## 6. Compared with the base build

Text in quotation marks is from the menu help of the base build.

| | Base build (asintes, 27 March 2024) | This version |
|---|---|---|
| 5.7K anamorphic | Records; preview shows only the top half of the frame, squeezed | Whole desqueezed preview, also while recording |
| 3K 1:1 | "preview broken" | Full / Centre |
| UHD 1:1 | "preview broken" | Full / Centre |
| 4K 1:1 | 4096x3072 at 12.5 fps, "preview broken" | New 4096x1510 at 23.976 fps with four previews. The 12.5 fps preset is still in the Original menu |
| Full resolution (5.8K) | 7.4 fps, "preview broken" | 5 / 6 / 7.4 fps with Full and Centre preview |
| Anamorphic full height | Records | 15 fps with preview from RAM |
| 3.3K and 3.5K 1:1 | "cropped preview" | Whole frame |
| Anamorphic ratios | Max height, 2.39, 2.35, 16:9 | Also 2.20, 2:1, UHD 16:9 |
| "40 fps" | Late sensor start caused read errors and skipped frames | 38.977 fps without those errors |
| 45 / 48 / 50 / 60 fps | Presets | Also a corrected preview on the camera screen and HDMI, and playback |
| Choosing a mode | List of 14 presets, plus separate Bitdepth and Ratio menus | Crop mood or Crop presets; the old menu is still available |
| Changing the mode | Applied after the ML menu is closed, by a visible zoom in and out | Applied on SET or from the RATE menu, behind a loading screen |
| Canon movie size | Set by hand in the Canon menu | Set by the camera when a mode or a clip needs it |
| HDMI | No handling for crop modes | Own preview, menu, overlays and playback |
| Playback | Software player | Hardware player with gallery |
| Dual ISO preview | Striped | Clean preview |
| Compressed file size | Canon's compression table | Table fitted to the recorded frames |
| Clip names | Two digits, 00 to 99 per hour | Two letters follow when the numbers are used up; clips are never overwritten |
| Fatal errors | | Readable error screen with build and log name |

**Taken over from the base build:** card spanning, SD overclock, Small and More hacks, Dual ISO itself, 8 to 12 bit recording, six false color palettes, focus_sq and all standard Magic Lantern features.

**Not offered in Crop mood:** 25 fps for 1x3 and 1x1.

---

## 7. Fixes

Problems of the base build that this version fixes.

### Recording and cards

| Problem | Cause | Fix |
|---|---|---|
| "Busy" after recording to both cards: REC could not be stopped, the camera could not be turned off | The SD writer locked the state again after the clip had ended | Correct end of recording with card spanning |
| "File create error", "Card full?", empty .M00 files, zeros in files with SD overclock at 160 MHz | One read error at the overclocked speed locked Canon's SD driver until restart | Overclocked presets read at 96 MHz and write at full speed |
| Recording stopped by itself although the cards were idle, mostly in 8 bit | Small frames lost pieces of buffer memory until none was left | The whole block is returned after writing |
| Short 5.8K clips | A compression test in the menu kept one of the few frame buffers occupied | The buffer is released |
| Assert when a compressed frame was larger than an uncompressed one (noisy scenes, high ISO) | No room for such frames | 15 % reserve in 14 bit; after 3 bad frames REC stops with a clear message |

### Preview picture

| Problem | Cause | Fix |
|---|---|---|
| **Vertical stripes in the 10 and 12 bit preview** while recording (greenish left, purple right) | Canon's column correction was amplified together with the brightness boost needed at low bit depth | Flat correction table and a small, even black lift. Measured stripes are close to the 14 bit level |
| Horizontal lines in the 8 bit Centre preview | A block of the picture path was set to a different line width than the sensor readout | Width set to match |
| Red veil over the 1x3 preview at 12 bit while recording | The black level was shifted by 10 units and then amplified | Canon's native value; a faint trace can remain |
| Green or other colour cast in the 8, 9 and 10 bit preview | Black level rounding, different in each preview path | Black level calibrated for each path |
| Purple cast and a jump in black level with Dual ISO after a cold start | The sensor was woken up too late before readout | Canon's own wake-up timing |

The stripes, lines, veil and colour casts at low bit depth were in the preview only; the recorded RAW was clean. The Dual ISO jump came from the sensor readout itself.

### Operation

- The ML menu can no longer be opened while a clip is being recorded or closed.
- Zebras, false color and cropmarks are drawn only inside the recorded area.

---

## 8. Known limitations

- Only for the 5D Mark III with firmware 1.2.3.
- 8 bit has visible banding in shadows. At 8 to 10 bit the preview colours can differ slightly from 14 bit; the recording is not affected.
- 5.8K and 5.7K 1.53 record to the CF card only. 5.8K records no sound.
- 5.8K at 14 bit: 6 and 7.4 fps can exceed the card speed, so recording may stop. 5 fps gives the longest clips.
- Clip length depends on card speed. Full preview, an HDMI monitor and More hacks OFF shorten it.
- 1x3 Full from RAM needs about 2 to 4 s of black screen after a mode change or zoom.
- 1x3 Full from RAM is not yet available on HDMI at 23.976 fps. Full LL runs there and recording times can be shorter. Moving HDMI to the preview from RAM is planned for a future release.
- 3x3 1050p at 48 fps: while recording, the preview skips about 2 % of the frames. The recorded clip is complete.
- After a change of the Canon movie size, live view can rarely need a second start; the loading screen then stays for about 9 seconds.
- 1x3 clips open in the player through the Full LL preview, so opening and closing them takes a while.
- Global Draw ON: Magic Zoom does not work and the histogram may freeze the picture.
- In the high frame rate modes (Canon 1280x720) the text of the ML menu can occasionally stay on the live view after closing the menu. Open and close the menu again to clear it. The recording is not affected.
- With Crop mood OFF in Canon 1280x720, high frame rate clips look stretched vertically; native 1280x720 clips look squeezed in the high frame rate modes. The files are not affected.
- Canon Auto power off does not work while the gallery or player is open.
- The gallery deletes a clip with up to 10 continuation files (.M00 to .M09).
- 5.8K clips at very high ISO (frames over about 31 MB) do not open in the player.

Test coverage: [TESTING](TESTING.txt).
