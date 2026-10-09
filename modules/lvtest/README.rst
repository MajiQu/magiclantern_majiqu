LV autotest
===========

:Author: 5D3 1x3 preview project
:License: GPL
:Summary: Automatic tests of the 1x3 MLV player (T0) for 5D3.123

Debug > LV autotest > Run T0 plays every clip type on the card (5.7K CF, 5.7K+SD, 4.1K, 1080p), twice,
with clip switches, and judges each part from measured values (decodes, decoded RAW, LCD picture,
LiveView back after the end). Log ML/LOGS/T0SUM.TXT, LCD snapshots ML/LOGS/T0R*S*.YUV.
Needs lvplay and lvfix. Opening the menu aborts the test.
