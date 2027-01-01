/* SPDX-License-Identifier: MIT */
#ifndef XZ_SHELL_ANALYSIS_H
#define XZ_SHELL_ANALYSIS_H
/* Track -> rekordbox analysis folder for one USB, for the FLAGSHIP shell's waveforms.

   The index is built from the library's own analysis paths (xz_shana_build_paths), so mounting a stick
   opens no analysis file. It is built once per mounted USB on the shell worker and kept per USB; the
   runtime rebuilds it only when the stick's analysis signature (xz_shana_signature) changes. It stores
   the PPTH path hash and the folder name relative to PIONEER/USBANLZ, and a hit is confirmed by reading
   that folder's DAT PPTH.
   Worker thread only; no locking. */
#include <stddef.h>
#include <stdint.h>
#include "ui/layered_wave_source.h"
#include "shell/shell.h"
#include "phrase.h"

struct xz_shana;
/* root: the folder that holds PIONEER (e.g. /media/usb1/sda2). Returns 0 and *out (possibly with no
   entries when the stick has no USBANLZ). *files: DAT/EXT files read.
   Opens EVERY analysis file on the stick (13,000 tracks: minutes on the player). The runtime never calls it: it has
   the library, so it uses xz_shana_build_paths or xz_shana_locate. The tests use it as the reference. */
int xz_shana_build(const char *root, struct xz_shana **out, uint32_t *files);
struct xz_shana_path { const char *track, *analysis_file; };
/* Build from the export database without opening any waveform files. Lookups still verify PPTH. */
int xz_shana_build_paths(const char *root,const struct xz_shana_path *paths,size_t count,struct xz_shana **out);
/* One track's analysis folder straight from its library row, as xz_shana_find writes it: opens that one DAT to
   confirm its PPTH. 0 = found. Any thread. */
int xz_shana_locate(const char *root, const struct xz_shana_path *row, char *dir, size_t capacity);
void xz_shana_free(struct xz_shana *);
const char *xz_shana_root(const struct xz_shana *);
uint32_t xz_shana_count(const struct xz_shana *);
/* track: the path below root, starting "/Contents/". Writes the absolute analysis folder. 0 = found. */
int xz_shana_find(const struct xz_shana *, const char *track, char *dir, size_t capacity);
/* Reads PWV7 from dir/ANLZ0000.2EX, as xz_wave_load_three_band does after its lookup. */
int xz_shana_three_band(const char *dir, struct xz_wave_load *out);
/* Splits an absolute deck path at "/Contents/": root and track (pointing into source). */
int xz_shana_split(const char *source, char *root, size_t capacity, const char **track);

/* The stick's analysis signature: the USBANLZ folder's device and modification time, each group folder's
   modification time, and the stem index's time and size. A changed signature is the only reason to
   rebuild (a history write to export.pdb, or a lookup miss, is not). 0 when the stick has neither. */
uint64_t xz_shana_signature(const char *root);

/* Stem presence: catalogs parsed once per stick. This map advertises indexed bundles; it does not
   establish that their audio files can be used. Waveforms use xz_shana_stems_source below, which shares
   the audio loader's validation and selection, including fallback to a different format. */
struct xz_shana_stems;
int xz_shana_stems_build(const char *root, struct xz_shana_stems **out);
void xz_shana_stems_free(struct xz_shana_stems *);
uint32_t xz_shana_stems_count(const struct xz_shana_stems *);
int xz_shana_stems_find(const struct xz_shana_stems *, const char *track, char *folder, size_t capacity);
/* The three stem waveforms (drums, harmonics, vocal: each stem's three bands summed and capped, as
   xz_wave_load_stems does). Reads only each file's PWV7 section. read_ms: per stem file, or NULL. */
int xz_shana_stems_load(const char *folder, struct xz_wave_load *out, uint32_t read_ms[3]);
/* The actual selected audio set's layer, then the alternate usable set's if that layer is missing/broken.
   Worker only. 0 loaded, -1 none/cancelled, -2 audio resolver not linked (standalone host fixtures). */
int xz_shana_stems_source(const char *source,struct xz_wave_load *out,uint32_t read_ms[3],int (*cancelled)(void *),void *context);


/* The 3-band preview (PWV6, 1200 entries of LOW, MID, HIGH) from dir/ANLZ0000.2EX, read with seeks: only
   the section headers and that payload. *bands is malloc'd (count * 3 bytes). 0 = found. */
int xz_shana_preview(const char *dir, uint8_t **bands, uint32_t *count);

/* The track's phrases from the PSSI tag of dir/ANLZ0000.EXT (phrase.h), in track order, at most cap. A phrase ends
   where the next one starts, the last at the tag's end beat. Returns the count; 0 when the file has no PSSI tag or
   the tag does not read as one (sizes past the file, no mood 1..3 with or without the export mask). A phrase that
   starts before the one ahead of it is left out; of two on one beat the later one counts. The file loader reads the section headers and that tag only. */
int xz_shana_phrases_buf(const uint8_t *ext, size_t n, struct xz_phrase *out, uint32_t cap);
int xz_shana_phrases(const char *dir, struct xz_phrase *out, uint32_t cap);

/* The CUE/LOOP LIST of a track: its memory points with end times, colours and comments. Read from
   dir/ANLZ0000.EXT's extended memory list (PCO2 type 0, PCP2 entries: hot cue 0, type 1 cue / 2 loop, time
   and loop end ms, byte 0x1c color_id 1..8, comment as UTF-16BE, then trailing colour code and RGB), else
   from the DAT's PCOB memory list without comments or colours. Sorted by time; at most cap. Returns the
   count, or -1 when neither file has a list. */
#define XZ_SHANA_COMMENT 64
struct xz_shana_cue { int loop; int32_t ms, end_ms; uint32_t rgb; char comment[XZ_SHANA_COMMENT]; };
int xz_shana_cue_list(const char *dir, struct xz_shana_cue *out, int cap);

/* Memory cues and memory loops from dir/ANLZ0000.EXT (PCO2 type 0, PCP2 with colours and comments) with
   fallback to dir/ANLZ0000.DAT (PCOB type 0, PCPT without colours or comments). Sorted by time, at most
   XZ_SHELL_MEMORY_CUES. Returns the count, or -1 when neither file has a readable memory cue list. */
int xz_shana_memory_cues(const char *dir, struct xz_shell_cue out[XZ_SHELL_MEMORY_CUES]);
/* The state of dir's DAT and EXT files (inode, size, change and modify times): stock writes both when a memory
   point is stored or deleted (firmware 1.26 MAnlz_SaveCue / MAnlz_DeleteCue -> MAnlz_WriteMemoryCue_DatData and
   _ExtData). 0 when neither can be read. Two stat calls, no read. */
uint64_t xz_shana_cue_signature(const char *dir);
/* Active-loop flag from the DAT memory list; never inferred from an ordinary loop. */
int xz_shana_active_loop(const char *dir, struct xz_shana_cue *out);
/* Pure buffer parsers (no file I/O) matching the file loaders above, so callers that need multiple
   sections from ANLZ0000.DAT / ANLZ0000.EXT read each USB file only once. */
int xz_shana_active_loop_buf(const uint8_t *dat, size_t n, struct xz_shana_cue *out);
int xz_shana_memory_cues_buf(const uint8_t *dat, size_t n, struct xz_shell_cue out[XZ_SHELL_MEMORY_CUES]);
int xz_shana_cue_list_ext_buf(const uint8_t *ext, size_t n, struct xz_shana_cue *out, int cap);
int xz_shana_cue_list_dat_buf(const uint8_t *dat, size_t n, struct xz_shana_cue *out, int cap);
/* The names of hot cues A..H from ANLZ0000.EXT's extended hot cue list (PCO2 type 1, PCP2 entries: hot cue 1..8, time,
   comment as UTF-16BE). The DAT's PCOB list has no names, so a track with only that has none here. Always fills out (no
   text: no name). Returns how many cues have one, -1 when there is no such list. The file loader reads the section
   headers and the cue lists only; worker thread. */
int xz_shana_hot_names_buf(const uint8_t *ext, size_t n, struct xz_shell_hot_name out[XZ_SHELL_HOT_CUES]);
int xz_shana_hot_names(const char *dir, struct xz_shell_hot_name out[XZ_SHELL_HOT_CUES]);
#endif
