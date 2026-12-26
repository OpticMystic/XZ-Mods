/* SPDX-License-Identifier: MIT */
/* Two sticks open at once, each on its slot's own thread (shell_runtime.c opener_run): each library's playlists must
   have the track counts they have when it is opened alone. Usage: test-library-openers BIG.pdb SMALL.pdb */
#ifdef NDEBUG
#error requires assertions
#endif
#include "shell_library.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum { REFS = 1024 };
struct counts { int n; uint32_t id[REFS]; int tracks[REFS]; };
static void read_counts(const char *path, struct counts *c) {
 struct xz_shlib *lib = NULL; struct xz_shpl_set none; xz_shpl_init(&none);
 static _Thread_local struct xz_shlib_playlist_ref ref[REFS];
 assert(!xz_shlib_open(path, (size_t)3 << 20, &lib));
 memset(c, 0, sizeof *c); c->n = xz_shlib_playlist_refs(lib, &none, ref, REFS);
 for (int i = 0; i < c->n; i++) { c->id[i] = ref[i].id; c->tracks[i] = (int)ref[i].tracks; }
 xz_shlib_free(lib); xz_shpl_free(&none);
}
struct opener { const char *path; int rounds, wrong; struct counts alone; };
static void *open_again(void *arg) {
 struct opener *o = arg; struct counts *now = malloc(sizeof *now); assert(now);
 for (int i = 0; i < o->rounds; i++) { read_counts(o->path, now); o->wrong += memcmp(now, &o->alone, sizeof *now) != 0; }
 free(now); return NULL;
}
int main(int argc, char **argv) {
 assert(argc == 3);
 static struct opener o[2] = {{.rounds = 12}, {.rounds = 400}};
 for (int i = 0; i < 2; i++) { o[i].path = argv[i + 1]; read_counts(o[i].path, &o[i].alone); assert(o[i].alone.n > 0); }
 int total = 0; for (int i = 0; i < o[0].alone.n; i++) total += o[0].alone.tracks[i];
 assert(total > 0 && o[0].alone.n != o[1].alone.n);
 pthread_t t[2];
 for (int i = 0; i < 2; i++) assert(!pthread_create(&t[i], NULL, open_again, &o[i]));
 for (int i = 0; i < 2; i++) assert(!pthread_join(t[i], NULL));
 printf("%d and %d playlists; opened wrong: %d of %d, %d of %d\n", o[0].alone.n, o[1].alone.n, o[0].wrong, o[0].rounds, o[1].wrong, o[1].rounds);
 assert(!o[0].wrong && !o[1].wrong);
 puts("PASS two sticks opening at once each keep their own playlist counts");
 return 0;
}
