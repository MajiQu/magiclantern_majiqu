Boot recorder
=============

Recon module: samples what the LCD shows during the first seconds after power-on (displayed buffer,
magenta points of a 12 x 16 grid, screen owner and preview state from lvfix) until 8 s after the
intro screen ends, then appends one block to ML/LOGS/BOOTREC.TXT. Read only while sampling; nothing
is written after a power-switch event.

:Author: MajiQu
:License: GPL
:Summary: Boot recorder (recon) for the start-up transition
