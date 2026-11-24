Raw video v1.1 (MLV Lite)
=========================

Records 14-bit RAW video.

This is the original RAW recording module updated to MLV file format
(credits: dmilligan), but without the extra features from mlv_rec.
The performance should be identical to the old raw_rec v1.0.

You may want to load mlv_play for reviewing clips.

For details, please see the "Raw Video" section on the Magic Lantern forum.

5D Mark III 1.2.3 (this tree): mlv_lite records the Crop mood modes of crop_rec, with the live view of
the lvfix module. The RAW video menu shows the record size of the selected Crop mood mode, More hacks
are on by default (face detection and AEWB paused during REC), and with Card Spanning the option Require
SD card starts a recording only when the SD card is ready too. Diagnostic counters are exported to the
debug kit through ``mlvl_get_diag()`` (mlvl_diag.h); the release writes no extra logs.

:Authors: g3gg0, a1ex, dmilligan
:License: GPL
:Summary: Records 14-bit RAW video
:Forum: http://www.magiclantern.fm/forum/index.php?topic=16650.0

