# libffmpegFLAC (third-party)

The FLAC decoder in this directory is Rockbox's `lib/rbcodec/codecs/libffmpegFLAC`
(taken at Rockbox commit a13aaaf5f1), itself derived from the FFmpeg FLAC
decoder:

- `decoder.c`, `golomb.h`, `ffmpeg_get_bits.h`, `ffmpeg_intreadwrite.h`,
  `bitstream.h`, `decoder.h` — FFmpeg / Rockbox (Copyright (c) 2003 Alex
  Beregszaszi, (c) 2003-2004 Michael Niedermayer), LGPL-2.1-or-later; the
  licence text is in `COPYING`.
- `arm.S`, `arm.h` — Rockbox's ARM routines (Copyright (C) 2006 Thom
  Johansen), GPL-2.0-or-later.

Local changes for bluewheel (GPL-3.0-or-later, like the rest of the project):
`codeclib.h`, `codecs.h`, `config.h`, `inttypes.h` and `platform.h` are
stand-ins for the Rockbox headers the decoder includes, so it builds
freestanding.

Upstream: https://www.rockbox.org/ (git: https://github.com/Rockbox/rockbox),
https://ffmpeg.org/
