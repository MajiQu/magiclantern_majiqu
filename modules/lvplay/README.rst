lvplay
======

:Author: MajiQu & Claude Opus
:License: GPL
:Summary: In-camera MLV player (PLAY button): 1x3 anamorphic and 1080p clips.

In-camera player for the MLV clips recorded by this build on the 5D Mark III 1.2.3.
It plays 1x3 anamorphic, 1x1 crop and native 1080p clips (LJ92 compressed) from the CF card,
including the .M00 part of a clip spanned to the SD card, with sound (MLV audio track).

Frames are decoded by Canon's hardware JPEG/LJ92 decoder and pushed through the normal live view
path, so the preview pipeline of the camera develops and desqueezes them. The player therefore needs
the lvfix module (hardware path, decoder, covers); without lvfix it does not start.

Usage
-----

- Press PLAY in movie live view (Crop mood): the newest clip starts. If live view runs in another
  mode than the clip, the player switches the mode for the playback and restores it on exit.
- During playback: SET = pause / play, joystick = frame step (hold = fast), top dial = previous / next
  clip, rear dial = -5 s / +5 s, INFO = OSD (basic, with help, auto hide), zoom = gallery,
  trash = delete clip, MENU or PLAY = exit.
- Gallery: thumbnails of all clips; SET or zoom = play, Q = small / large previews, RATE = select
  clips, trash = delete, INFO = legend, MENU or PLAY = exit.

Limits
------

- The player runs on the camera LCD; on HDMI / AV output PLAY opens Canon's playback instead.
- Thumbnails and the frame index are cached in ML/DATA (.IDX, .THM); deleting a clip in the player
  removes the clip files on both cards and its cache files.
- Logs are written only with the debug kit (lvdbg) loaded.
