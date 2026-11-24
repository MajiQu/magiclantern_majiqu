lvfix
=====

:Author: MajiQu & Claude Opus
:License: GPL
:Summary: Crop mood live view: full-scene 1x3 anamorphic preview (desqueezed), covers, REC support.

Live view engine of THE KING IS BACK for the 5D Mark III 1.2.3: full-scene 1x3 anamorphic preview (desqueezed),
live view for the Crop mood presets, transition covers and the REC/playback support used by mlv_lite and lvplay.
Settings are in Movie -> Crop mood. Logs on the card only with the debug kit (lvdbg); the release writes nothing.

For developers
--------------

- lvfix drives the preview path of the camera (memory source -> Shrek -> SSLT -> develop -> LCD) for the
  modes that Canon's own preview cannot show, and provides the hardware LJ92 decoder path for the player.
- Interfaces: ``lvfix_api.h`` (used by lvplay; lvfix exports only ``lvfix_get_api()``, the player links it
  weakly and does not start without lvfix) and ``lvfix_diag.h`` (read-only state and event taps for the
  debug kit lvdbg / lvtest; without the kit all taps are 0 and lvfix does nothing extra).
- All ML modules share one TCC link state, so no global symbol other than the exported API may appear in
  two modules.
