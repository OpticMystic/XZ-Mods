/* SPDX-License-Identifier: MIT */
/* Shared memory between the player (rbp mod, or a test stand-in) and the xz-livestems helper.

   One file, normally /dev/shm/xz-livestems/bus, created and sized by the player. The player writes the
   header last, so a helper that sees the right magic, version and size sees a complete layout.

   Sections and their single writers:
     wish[2]     player -> helper   sequence lock: what each stock deck has loaded and wants
     helper      helper -> player   sequence lock: the helper, the unit, the provider
     session[2]  helper -> player   sequence lock: what the provider offers for the deck's track
     pages[2]    helper -> player   atomics: which pages of each stem file are published (bits only rise
                                    within one generation)
     page[2]     both               one stem page in flight: the player raises want_seq, the helper answers
                                    and sets done_seq

   Fixed-width fields only and no pointers: the helper is a 32-bit ARM musl binary on the unit and x86_64
   glibc in host tests, the player is 32-bit ARM glibc. The asserts pin the layout. */
#ifndef XZ_LS_BUS_H
#define XZ_LS_BUS_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define LS_BUS_MAGIC 0x5354534cu /* "LSTS" little-endian */
#define LS_BUS_VERSION 1u
#define LS_DECKS 2
#define LS_FILES 4 /* 0 drums, 1 harmonics, 2 vocal, 3 full mix */
#define LS_MAX_PAGES 4096u
#define LS_PAGE_BYTES 131072u
#define LS_PAGE_DATA_MAX 262144u
#define LS_BITMAP_WORDS (LS_MAX_PAGES / 32u)
#define LS_NO_PAGE 0xffffffffu

/* Session states. The player adds OFF and UNSUPPORTED on top for the status it shows. */
enum ls_state {
 LS_OFF = 0,
 LS_NO_PROVIDER = 1,
 LS_IDLE = 2,
 LS_UNSUPPORTED = 3,
 LS_ASKED = 4,
 LS_LISTED = 5,
 LS_RECEIVING = 6,
 LS_COMPLETE = 7,
 LS_REFUSED = 8,
 LS_LOST = 9,
 LS_ERROR = 10,
};

/* ls_bus_session.detail: bits 0-3 the phase, bits 4-7 the deck (1-based) whose turn this deck waits for, bits
   8-15 the provider's own progress in percent plus one (0: not given; from its queue entry's published/total). */
enum { LS_DETAIL_NONE = 0, LS_DETAIL_WAITING_TURN = 1, LS_DETAIL_QUEUED = 2, LS_DETAIL_PROCESSING = 3 };
#define LS_DETAIL(phase, turn_deck, percent_plus_one)  ((uint32_t)(phase) | (uint32_t)(turn_deck) << 4 | (uint32_t)(percent_plus_one) << 8)

/* ls_bus_helper.provider_flags. A provider is heard when its announcements reach the unit; it has answered once it
   polled the unit or listed a track the unit asked for. A file service reply is no answer: OverCue's file service
   has ports of its own and replies while its control port is taken by another program. Heard but never answering: the unit's packets do not
   reach it (another program on that computer holding the Pro DJ Link ports takes them). A player that finds VALID
   clear (an older helper) treats heard as connected, as before the field. */
#define LS_HELPER_VALID 0x80u         /* this helper fills the bits below */
#define LS_HELPER_ANSWERED 0x01u      /* the provider in use has answered this unit since it was first heard */
#define LS_HELPER_NOT_ANSWERING 0x02u /* heard for LS_NOT_ANSWERING_MS without an answer */
#define LS_HELPER_BROADCAST 0x04u     /* what it must receive on its control port is also sent to the broadcast address */
#define LS_HELPER_SEVERAL 0x08u       /* another OverCue-type server is heard too: no broadcast */
#define LS_NOT_ANSWERING_MS 5000u

struct ls_bus_header {
 uint32_t magic, version, size, reserved;
};

/* Player -> helper, one per stock deck. */
struct ls_bus_wish {
 uint32_t seq;        /* odd while the player is writing */
 uint32_t generation; /* the stem engine's generation of the loaded track; 0: none */
 uint8_t loaded;      /* a track with a library number is loaded */
 uint8_t source;      /* Link track reference: source player, */
 uint8_t slot;        /*   slot (2 or 3 on the unit), */
 uint8_t kind;        /*   track kind (1: rekordbox library) */
 uint32_t key;        /* library track number */
 uint32_t ask;        /* 0: live stems are not wanted for this track; else the number of the try */
 uint32_t waves;      /* this generation when its own live stem waveform is on a screen's model (WAVEFORMS_READY); 0 */
 uint32_t want_page;  /* stem page under the playhead, LS_NO_PAGE when unknown */
 uint32_t bound;      /* a live stream is open for this generation */
 uint32_t required;   /* stem pages the store needs, and */
 uint32_t resident;   /*   stem pages whose audio is in RAM, for the confirmation */
 uint32_t stick_busy; /* 1 while a track loads on any deck of the unit (ram/budget.h load window), the same in every
                         deck's wish: the helper sends no first ask while it stands (round 6). 0 from older players */
 uint32_t reserved[4];
};

/* Helper -> player. */
struct ls_bus_helper {
 uint32_t seq;
 int32_t pid;
 uint64_t heartbeat_us; /* CLOCK_MONOTONIC, refreshed every pass */
 uint8_t unit_ip[4];
 uint8_t unit_ok;
 uint8_t provider_present;
 uint8_t provider_device; /* Link device number from its keep-alive, 0 when none was heard */
 uint8_t provider_flags;  /* LS_HELPER_*: has the provider answered this unit. 0 from a helper older than the field */
 uint8_t provider_ip[4];
 char provider_name[20]; /* NUL padded */
 uint64_t provider_heard_us;
 uint32_t rx_control, tx_control, probes, confirmations;
 uint32_t rpc_calls, rpc_retries, rpc_timeouts;
 /* Bit d (0-based deck): the provider in use is reading deck d's track from this unit's Link file service now (its
    ask is out and not held, or listed without a page yet: OverCue reads the whole track first). The player's other
    decks then build only what keeps their playhead covered (round 6). 0 from a helper older than the field. */
 uint32_t fetch_decks;
 uint64_t rpc_bytes;
};

struct ls_bus_session {
 uint32_t seq;
 uint32_t generation; /* the wish this describes */
 uint32_t state;      /* enum ls_state */
 uint32_t key;
 char bundle[20];     /* 16 lowercase hex characters, NUL */
 uint32_t sample_rate, page_count, codec; /* codec: 1 zlib pages, 3 and 4 FLAC pages */
 uint64_t frames;
 uint32_t published[LS_FILES]; /* pages published per file */
 uint32_t asks_sent, table_reads, pages_served;
 uint32_t detail;     /* LS_DETAIL_*: what an OverCue-type provider is doing for this deck, for the PLAY screen */
 char error[64];
};

struct ls_bus_pages {
 uint32_t generation;
 uint32_t reserved;
 uint32_t bitmap[LS_FILES][LS_BITMAP_WORDS];
};

struct ls_bus_page {
 uint32_t want_seq; /* player: raised after the wish fields are written */
 uint32_t done_seq; /* helper: set to the wish it answered, after the answer fields */
 uint32_t generation, file, page;
 int32_t status;    /* 0 the page follows; 1 not published yet; -1 the session is over */
 uint64_t offset;
 uint32_t compressed, bytes;
 uint8_t sha[32];
 uint8_t data[LS_PAGE_DATA_MAX];
};

struct ls_bus {
 struct ls_bus_header header;
 struct ls_bus_wish wish[LS_DECKS];
 struct ls_bus_helper helper;
 struct ls_bus_session session[LS_DECKS];
 struct ls_bus_pages pages[LS_DECKS];
 struct ls_bus_page page[LS_DECKS];
};

_Static_assert(sizeof(struct ls_bus_header) == 16, "header");
_Static_assert(sizeof(struct ls_bus_wish) == 60, "wish");
_Static_assert(sizeof(struct ls_bus_helper) == 96, "helper");
_Static_assert(sizeof(struct ls_bus_session) == 152, "session");
_Static_assert(sizeof(struct ls_bus_pages) == 8 + LS_FILES * LS_BITMAP_WORDS * 4, "pages");
_Static_assert(offsetof(struct ls_bus_page, data) == 72, "page slot");
_Static_assert(offsetof(struct ls_bus, wish) == 16, "wish offset");
_Static_assert(offsetof(struct ls_bus, helper) == 136, "helper offset");
_Static_assert(offsetof(struct ls_bus, session) == 232, "session offset");
_Static_assert(offsetof(struct ls_bus, pages) == 536, "pages offset");
_Static_assert(offsetof(struct ls_bus, page) == 4648, "page offset");
_Static_assert(sizeof(struct ls_bus) == 4648 + 2 * (72 + LS_PAGE_DATA_MAX), "bus size");

/* ---- sequence lock: one writer per section ----------------------------------------------------

   The counter is odd while the writer is inside. Two things follow from who the writers are:
   - The helper is a process the player ends whenever it likes, so a writer can die inside. The next writer
     therefore does not trust the parity it finds: begin always leaves the counter odd, end always leaves it even
     and changed.
   - The helper runs at nice 10 and can be descheduled inside for many milliseconds. A reader that finds the
     counter odd on every try answers 0, "no consistent copy now". That is never news about the writer: a caller
     keeps what it read last and asks again. */

static inline void ls_seq_write_begin(uint32_t *seq)
{
 __atomic_store_n(seq, __atomic_load_n(seq, __ATOMIC_RELAXED) | 1u, __ATOMIC_SEQ_CST);
}

static inline void ls_seq_write_end(uint32_t *seq)
{
 __atomic_store_n(seq, (__atomic_load_n(seq, __ATOMIC_RELAXED) | 1u) + 1u, __ATOMIC_SEQ_CST);
}

/* Replaces a whole section (everything after its counter) from a prepared copy, so the counter is odd for the
   length of one copy and no system call or other work happens inside. */
static inline void ls_seq_write(void *section, const void *copy, size_t size)
{
 ls_seq_write_begin((uint32_t *)section);
 memcpy((char *)section + sizeof(uint32_t), (const char *)copy + sizeof(uint32_t), size - sizeof(uint32_t));
 ls_seq_write_end((uint32_t *)section);
}

/* Copies a section. 1 with a consistent copy, 0 when the writer was busy on every try. */
static inline int ls_seq_read(const void *section, size_t size, void *out)
{
 const uint32_t *seq = section;
 for (int attempt = 0; attempt < 8; attempt++) {
  uint32_t before = __atomic_load_n(seq, __ATOMIC_SEQ_CST);
  if (before & 1u) continue;
  memcpy(out, section, size);
  if (__atomic_load_n(seq, __ATOMIC_SEQ_CST) == before) return 1;
 }
 return 0;
}

static inline int ls_bus_header_ok(const struct ls_bus *bus)
{
 return bus && __atomic_load_n(&bus->header.magic, __ATOMIC_ACQUIRE) == LS_BUS_MAGIC &&
        bus->header.version == LS_BUS_VERSION && bus->header.size == sizeof(struct ls_bus);
}

static inline int ls_page_published(const struct ls_bus_pages *p, unsigned file, uint32_t page)
{
 if (file >= LS_FILES || page >= LS_MAX_PAGES) return 0;
 return (__atomic_load_n(&p->bitmap[file][page / 32u], __ATOMIC_ACQUIRE) >> (page % 32u)) & 1u;
}
#endif
