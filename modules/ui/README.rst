ui
==

:Author: MajiQu & Claude Opus
:License: GPL
:Summary: LiveView UI tweaks: Canon bars, REC brightness, button shortcuts, RATE quick menu.

User interface tweaks for live view on the 5D Mark III 1.2.3. The module is independent of lvfix and
lvplay; it patches a few Canon GUI routines (only on 5D3 1.2.3) and adds menu items:

- Overlay -> Canon 16:9 bars (Show / Hide): hides the black 16:9 frame and the grey lines that Canon
  draws in movie live view (Global Draw ON and OFF). After switching back to Show, Canon draws them
  again at the next live view layout change (LV start, DISP, zoom).
- Overlay -> Canon bottom bar (Canon / On change / Never): in the clean display (INFO) the Canon bottom
  bar appears only after a wheel or setting change, or never. Focus box, Q and INFO stay as usual.
- Display -> REC brightness (OFF / +1 / +2 / Max): brighter LCD during recording; your level returns
  1 s after recording stops (Canon LCD brightness must be Manual).
- Prefs -> Button shortcuts: Q, Creative photo and M-Fn / LIGHT (double press) can toggle an ML overlay
  (false color, zebras, focus peaking, ...); RATE in LiveView opens the quick menu (qmenu.c: Mode,
  Resolution, Aspect, exposure, WB, Dual ISO, bit depth). Joystick up / down = item, left / right =
  value, SET applies, RATE or MENU closes.

Logs (ML/LOGS/UI.TXT) are written only with the debug kit (lvdbg) loaded.
