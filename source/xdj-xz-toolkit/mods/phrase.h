/* SPDX-License-Identifier: MIT */
#ifndef XZ_PHRASE_H
#define XZ_PHRASE_H
/* A track's phrases (rekordbox phrase analysis, the PSSI tag of ANLZ0000.EXT): what kind of section starts at
   which beat. Beats count from 1 in the track's PQTZ beat grid, so the drawing code places a phrase with the
   deck's own grid. Read by shell_analysis.c for all four decks, drawn by shell/shell_phrase.h. */
#include <stdint.h>

/* The kinds rekordbox names, per mood of the track (HIGH, MID, LOW). */
enum xz_phrase_kind {
 XZ_PHRASE_UNKNOWN,
 XZ_PHRASE_LOW_INTRO, XZ_PHRASE_LOW_VERSE_1, XZ_PHRASE_LOW_VERSE_2, XZ_PHRASE_LOW_BRIDGE,
 XZ_PHRASE_LOW_CHORUS, XZ_PHRASE_LOW_OUTRO,
 XZ_PHRASE_MID_INTRO, XZ_PHRASE_MID_VERSE_1, XZ_PHRASE_MID_VERSE_2, XZ_PHRASE_MID_VERSE_3, XZ_PHRASE_MID_VERSE_4,
 XZ_PHRASE_MID_VERSE_5, XZ_PHRASE_MID_VERSE_6, XZ_PHRASE_MID_BRIDGE, XZ_PHRASE_MID_CHORUS, XZ_PHRASE_MID_OUTRO,
 XZ_PHRASE_HIGH_INTRO_1, XZ_PHRASE_HIGH_INTRO_2, XZ_PHRASE_HIGH_UP_1, XZ_PHRASE_HIGH_UP_2, XZ_PHRASE_HIGH_UP_3,
 XZ_PHRASE_HIGH_DOWN, XZ_PHRASE_HIGH_CHORUS_1, XZ_PHRASE_HIGH_CHORUS_2, XZ_PHRASE_HIGH_OUTRO_1, XZ_PHRASE_HIGH_OUTRO_2,
 XZ_PHRASE_KINDS
};
/* beat < end, both 1-based; the phrase holds the beats beat..end-1. end may lie past the grid's last beat. */
struct xz_phrase { uint16_t beat, end; uint8_t kind; };
/* The most phrases a deck keeps. The longest of 5,112 rekordbox tags read while this was written has 482. */
#define XZ_PHRASE_CAP 1024u
#endif
