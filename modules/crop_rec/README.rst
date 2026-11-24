Crop mode recording
===================

This alters the 1080p and 720p video modes, transforming them
into 3x (1:1) crop modes, by tweaking the sensor registers.

All other behaviors are the same as with Canon's 1080p/720p
implementation: resolution, H.264, RAW, audio, HDMI, preview,
overlays and so on.

5D Mark III 1.2.3: Crop mood
----------------------------

On the 5D Mark III 1.2.3 this tree adds the Crop mood menu at the top of the Movie menu. It builds on
the crop_rec presets above and sets up recording, live view (with the lvfix module) and the RAW video
settings for one mode at a time:

- Crop mood: OFF, 1x1 (crop modes from the 3.3K readout and own readouts), 1x3 (anamorphic, desqueezed
  preview) or 3x3 (full sensor, Canon binning).
- Resolution, Aspect ratio, Frame rate: only the combinations available for the selected mode.
- Bit depth (14 to 8 bit, applied while recording), Dual ISO, Preview (Full or Centre where the mode
  offers both), Sound, Hacks (Small hacks / More hacks during REC).
- Recorded and Crop factor show the resulting RAW size and the sensor area (read only).
- Prefs -> Movie menu switches between Crop mood and the original crop_rec menu (Presets etc.).
- Display -> External monitor sets the HDMI preview (Native, Same as LCD, Fill width).

:Author: a1ex
:License: GPL
:Summary: Turn the 1080p and 720p video modes into 1:1 sensor crop modes


