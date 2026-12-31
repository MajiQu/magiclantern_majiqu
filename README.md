# THE KING IS BACK

**Magic Lantern for the Canon EOS 5D Mark III, firmware 1.2.3** · Version 1.0

RAW video up to 5.8K with a live preview of the frame being recorded, on the camera screen and on an HDMI monitor, and playback of the clips in the camera.

**[Project page and card installer](https://majiqu.github.io/magiclantern_majiqu/)** · [Download](../../releases) · [Guide](doc/GUIDE.md)

Based on the [5D Mark III build by Arnaud Sintes (asintes)](https://github.com/arnaud-sintes/magiclantern_asintes), version of 27 March 2024.

## Highlights

- **Full-frame live preview.** The whole recorded frame is visible before and during recording. Anamorphic modes are shown desqueezed.
- **New HDMI output.** A monitor shows what the camera screen shows: the correctly proportioned picture, recording status, ML menu, RATE menu, gallery and player.
- **In-camera MLV player.** Gallery and playback with sound on the PLAY button.
- **Crop mood menu.** Mode, resolution, aspect ratio and frame rate in one place, limited to combinations that work. The camera sets the matching Canon movie size by itself. The name comes from Bilal Fakhouri's EOS M builds.
- **Smaller files.** Improved lossless compression with identical image data.
- **More reliable recording.** Fixes for card spanning, SD overclocking and buffer handling.

## Recording modes

| Mode | Resolutions | Aspect ratios | Frame rates |
|---|---|---|---|
| **1x3 anamorphic**, full sensor width | 5.7K, 5.4K, 5.1K, 4.7K, 4.1K, UHD | 2.46, 2.39, 2.35, 2.20, 2:1, 16:9 | 23.976 |
| **1x3 anamorphic**, full sensor height | 5.7K | 1.53 | 15 |
| **1x1 crop**, 1:1 pixels | 4K, UHD, 3.5K, 3.3K, 3K, 2.8K, 2.5K, 2K | 2.71 to 3:2, depending on resolution | 23.976 |
| **1x1 full sensor** | 5.8K (5784x3856) | 3:2 | 5, 6, 7.4 |
| **3x3**, full sensor width | 1080p | 3:2, 16:9 | 23.976, 25, 39 |
| **3x3 high frame rate** | 1080p, 1050p, 960p, 804p | 16:9, 1.83, 2:1, 2.39 | 45, 48, 50, 59.94 |

Bit depth: 14, 12, 10, 9 or 8 bit. High frame rate and full sensor modes record 14 bit. 8 bit gives the smallest files at the lowest quality.

Exact recorded sizes and preview options of every mode: [Guide](doc/GUIDE.md).

## Live preview

| Preview | Shows |
|---|---|
| **Full** | The whole recorded frame |
| **Full LL** | Anamorphic live preview with the lowest latency |
| **Centre** | The centre at 1:1, for focusing and the longest clips |

The choices depend on the mode. Holding the half-shutter zooms 5x or 10x with the lens set to manual focus.

## HDMI

| Setting | Picture on the monitor |
|---|---|
| **Fill width** (default) | Desqueezed, using as much of the screen width as possible |
| **Same as LCD** | Desqueezed, framed like the camera screen |
| **Native** | Canon's original output |

The preview, recording, menu, overlays, gallery and player all work on a monitor with a 1080 input, including the high frame rate modes.

## Menu

The way modes are selected can be changed in **Prefs > Movie menu**:

| Style | Selection |
|---|---|
| **Crop mood** (default) | Mode, then resolution, aspect ratio and frame rate |
| **Crop presets** | Category (Anamorphic, 16:9, 3:2, HFR), then a finished preset |
| **Original** | The preset list of the base build |

Further additions:

- **Mode switching:** a mode is applied on SET or from the RATE menu. Live view restarts behind a loading screen, usually within 1 to 4 seconds; the ML menu does not have to be closed first.
- **Canon movie size:** set by the camera. The high frame rates run in Canon 1280x720, all other modes in 1920x1080; choosing a mode or playing a clip changes the size when needed, without a visit to the Canon menu.
- **RATE quick menu:** mode, exposure, white balance, Dual ISO, bit depth and overlays, directly in live view.
- **Button shortcuts:** Q, Creative photo and a double press of M-Fn or LIGHT can each toggle a chosen function, such as False color, Zebras, Global Draw or Shutter lock.
- **Shutter Lock:** holds the shutter speed in movie mode, at your own value or at 180°, which follows the frame rate.
- **Dual ISO:** clean preview, with dual ISO active only while recording, and a guided setup for highlights and shadows.
- **False color:** ARRI palettes and a selectable refresh rate.
- **Screen:** brighter display while recording, and hiding of Canon's bars.
- **Custom modes:** eight empty slots, CM1 to CM8, for your own complete setups.

## Player

- Plays compressed clips recorded by this build in all Crop mood modes, including clips split across both cards.
- Pause, frame stepping, 5-second jumps and clip switching. High frame rate clips also play in slow motion.
- Gallery with thumbnails, multiple selection and delete.
- Also opens from Canon 1280x720: high frame rate clips play in the running mode; for the gallery and all other clips the camera switches to 1920x1080 and back again afterwards.

## Changes from the base build

| Area | Base build | This version |
|---|---|---|
| 5.7K anamorphic preview | Top half of the frame only, squeezed | Whole frame, desqueezed |
| 3K, UHD, 4K and full sensor preview | Marked "preview broken" | Working preview |
| 3.3K and 3.5K preview | Centre of the frame | Whole frame or centre |
| 4K | 12.5 fps | Also 4096x1510 at 23.976 fps |
| HDMI in crop modes | Canon's output, not adapted | Dedicated picture and overlays |
| Playback | Software player | Hardware-decoded player with gallery |
| Mode selection | Preset list with separate bit depth and ratio menus | Crop mood or Crop presets; original list kept |
| Changing the mode | Applied after the menu is closed, by a visible zoom in and out | Applied on SET or from the RATE menu, behind a loading screen |
| Canon movie size | Set by hand in the Canon menu | Set by the camera when a mode or a clip needs it |

### Fixed issues

- Vertical stripes in the 10 and 12 bit preview while recording
- Horizontal lines in the 8 bit Centre preview
- Red veil and colour casts in the preview at reduced bit depth
- Colour shift with Dual ISO after a cold start
- Camera stuck on "Busy" after recording to both cards
- Card errors and damaged files with the 160 MHz SD overclock
- Recording that stopped by itself at low bit depth
- Short clips in full sensor modes caused by a blocked frame buffer
- Read errors and skipped frames in the former 40 fps mode, now 38.977 fps

Causes and solutions are described in the [Guide](doc/GUIDE.md).

## Installation

The [project page](https://majiqu.github.io/magiclantern_majiqu/) installs and updates the card in Chrome or Edge on a computer (section Install). To install by hand:

1. Check that the camera runs Canon firmware **1.2.3**.
2. Copy `autoexec.bin` and the `ML` folder to the root of the card. For a first installation, and after every format of the card, copy `ML-SETUP.FIR` as well and run Canon's firmware update. When it asks for a restart, restart the camera within a minute; waiting longer uninstalls Magic Lantern again.
3. When switching from another build, back up the card, format it in the camera and install as for the first time, including the firmware update. Uninstalling from the camera is not needed.
4. In the Canon menu, set the image quality to **RAW**. Other Canon settings can stay at their defaults.
5. Switch to movie mode, open the Magic Lantern menu and choose a mode in **Movie > Crop mood**. The camera sets the Canon movie size for it.

For longer clips, turn on Card Spanning and SD Overclock in the Movie menu.

## Known limitations

- 5D Mark III with firmware 1.2.3 only.
- Clip length depends on card speed, bit depth and the selected preview.
- 5.8K and 5.7K 1.53 record to the CF card only; 5.8K records without sound.
- On HDMI, all 1x3 modes at 23.976 fps use the Full LL preview. Recording times can be shorter than with the Full preview, which is built from RAM. Full preview on HDMI is planned for a future release.
- In the high frame rate modes the preview shows about the top 80 to 94 % of the frame. The recording is complete.
- 3x3 1050p at 48 fps: while recording, the preview skips about 2 % of the frames. The recorded clip is complete.
- Canon's Auto power off is suspended while the gallery or player is open.

See the [Guide](doc/GUIDE.md) for the remaining limitations and [TESTING](doc/TESTING.txt) for test coverage.

## Credits

- **Magic Lantern:** a1ex, g3gg0, dmilligan and the Magic Lantern community
- **Arnaud Sintes (asintes):** the 5D Mark III build this project is based on
- **Danne:** 5D Mark III crop_rec and the 1x3 presets
- **Bilal Fakhouri:** the Crop mood method on the EOS M, which this work builds on, and the SD overclock presets. The menu keeps his name for it as a thank-you.
- **Ozcan Celik (Crop Mor3):** showed that a custom compression table works on the 5D Mark III

Directed and tested by **MajiQu**. All code changes from the base build were written by **Claude** (Anthropic).

## License

GNU General Public License v2. Provided without warranty; use at your own risk. All modified files are listed in [NOTICE](NOTICE).
