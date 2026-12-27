# FAAD3, the AAC-LC decoder of decks 3 and 4

- Source: https://github.com/FreewareAdvancedAudio/faac, tag `faac-3.1.2`, commit
  `fdfc7da3486674b26309b20e7726d945bff96468`, vendored 2026-12-26.
- Licence: LGPL-2.1-or-later, Copyright (C) 2026 Nils Schimmelmann; `fft.c` Copyright (C) 2002 Krzysztof Nikiel.
  Full text in `COPYING`. LGPL-2.1 (section 3) and "or later" both allow use with the GPL-2.0-only player code it is
  linked with. `audio/aac_reader.h` and `audio/faad3_lc.h` are XZ Mods' own (MIT).
- Every file here is upstream's, unmodified: `COPYING`, `include/faad3.h`, from `libfaad/` the core decoder, and from
  `common/` its helpers. SBR, parametric stereo, coupling and the ADTS/MP4 tools (`sbr.c`, `ps.c`, `coupling.c`,
  `sbr_dec_tables.c`, `libfaam`) are not vendored; `../../faad3_lc.h` builds AAC-LC, one or two channels, 1024-sample
  frames only.
- To update: copy the same files from a newer tag, then run `audio/tests/verify_aac.py` with the address and thread
  sanitizers, and with `--arm` and `--rbp`.

## Why not the decoder already in the player

The player's rbp 1.26 holds a static AAC decoder (`TMC_AACDec_Init` 0x3b03b4, `TMC_AACDec_Decode` 0x3b04b8). It needs no
heap, lock or global, but on a damaged frame its TNS filter can start from a negative line count and rewrite memory until
an unmapped page stops it: 1,597 times in 240 million random frames.

`PROT_NONE` guards around its workspace with SIGSEGV recovery caught every one of those (0 landed outside the guards), so
the damage can be contained. The recovery cannot be relied on inside the player. SIGSEGV has one handler per process, and
the player installs its own around each library lookup (`exception_initialize` 0x12b108, called from
`DsqlContent_GetSongInf`, `DsqlContent_GetFilePath`, `djepl_getPlaylistTracks` and six more). That handler
(0x12af38) returns on every thread but the one that registered. A bad frame on a deck's real-time thread while the DJ
browses or loads would fault on the same instruction for ever and take the core with it. `tests/aac_stock.c` (`guard` and
`swapped`, run by `verify_aac.py --rbp`) reproduces both results.

FAAD3 bounds every read and write instead, allocates only when a track opens, and holds no lock while decoding. Its
output is the stock decoder's to within 1 LSB on ordinary files, with no offset. Two differences are known: in a few
64 kbit/s TNS frames the stock filter departs from the standard (FAAD3 and FFmpeg agree there; 55 dB down or lower), and
noise substitution (PNS) is random by design, so its noise differs on every decoder.
