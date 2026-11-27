ui
==

:Author: MajiQu & Claude Opus
:License: GPL
:Summary: LiveView UI tweaks: Canon bars, REC brightness, button shortcuts, RATE quick menu.

User interface tweaks for live view on the 5D Mark III 1.2.3. The module is independent of lvfix and
lvplay; it patches a few Canon GUI routines (only on 5D3 1.2.3) and adds menu items:

- Display -> Canon screen -> 16:9 bars (Show / Hide): hides the black 16:9 frame and the grey lines that Canon
  draws in movie live view (Global Draw ON and OFF). After switching back to Show, Canon draws them
  again at the next live view layout change (LV start, DISP, zoom).
- Display -> Canon screen -> Bottom bar (Canon / On change / Never, default Never): in the clean display (INFO) the Canon bottom
  bar appears only after a wheel or setting change, or never. Focus box, Q and INFO stay as usual.
- Display -> REC brightness (OFF / +1 / +2 / Max): brighter LCD during recording; your level returns
  1 s after recording stops (Canon LCD brightness must be Manual).
- Prefs -> Button shortcuts: Q, Creative photo and M-Fn / LIGHT (double press) can toggle an ML overlay
  (false color, zebras, focus peaking, ...); RATE in LiveView opens the quick menu (qmenu.c: Mode,
  Resolution, Aspect, exposure, WB, Dual ISO, bit depth). Joystick up / down = item, left / right =
  value, SET applies, RATE or MENU closes.
- RATE -> Recovery ISO (shown only while Dual ISO is on, right below ISO): the second Dual ISO value as a gap of
  -6 ... +6 EV to the Canon ISO (= Expo -> Dual ISO -> Recovery ISO, relative); it follows every Canon ISO change, so
  Dual ISO works at any ISO and both ISOs are never the same (0 EV is skipped). With Canon Auto ISO: full stops
  100 ... 6400. An absolute Recovery ISO set in the ML menu: RATE skips the ISO equal to it (hint "Same ISO: Q setup").
- RATE -> Dual ISO: LEFT/RIGHT sets OFF / Clean preview / Always dual right away; SET there does nothing.
- RATE -> Dual ISO -> Q (Dual ISO on) = Dual ISO setup: 1/2 choose the ISO for the highlights live, SET; 2/2 the ISO
  for the shadows, SET. The lower one becomes the Canon ISO, the higher one the Recovery ISO (as +n EV); the Dual ISO
  mode stays. RATE or MENU before the 2nd SET cancels (ISO as before). Elsewhere Q closes the menu as before.

Logs (ML/LOGS/UI.TXT) are written only with the debug kit (lvdbg) loaded.
