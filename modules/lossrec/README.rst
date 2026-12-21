Loss recorder
=============

Recon module: during a long LiveView in the 5.7K 2.46 reading with the 1x3 Full preview from RAM, records every
capture loss (the RAW capture of a frame still running at the next frame start = one pink / mosaic preview frame)
with the frame timeline from lvfix, the exposure of the frame, the sensor temperature and magenta points on the LCD.
Read only while sampling; blocks are appended to ML/LOGS/LOSSREC.TXT: a summary 2 minutes after the start and then
every 5 minutes, and a loss block a few seconds after each loss (60 blocks at most), so the camera can be switched off
at any time. Nothing is written during REC or after a power-switch event.

:Author: MajiQu
:License: GPL
:Summary: Loss recorder (recon) for the preview from RAM
