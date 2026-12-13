REC bench
=========

Records clips in the current mode until mlv_lite stops by itself (buffer full) or a time cap,
and logs frames, length, frame size, write rate, buffer size and flush time per clip
(ML/LOGS/RBENCH.CSV and RBENCH.TXT). Uses only the core API and the mlv_rec callbacks,
so the same module runs on other 5D3 builds for A/B comparisons. Nothing is drawn or
written while recording.

:Author: MajiQu
:License: GPL
:Summary: REC benchmark for A/B comparisons between builds
