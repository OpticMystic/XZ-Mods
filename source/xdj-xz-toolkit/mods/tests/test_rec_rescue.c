/* SPDX-License-Identifier: MIT */
/* rec_rescue.c: a leftover RECTMP.WAV with audio gets a right header and a free name; nothing else is touched. Built by verify_rec_rescue.py. */
#undef NDEBUG
#define _GNU_SOURCE
#include "../rec_rescue.c"
#include <assert.h>
static char folder[400];
static const char *in(const char *name) { static char p[4][512]; static int k; k = (k + 1) % 4; snprintf(p[k], 512, "%s/%s", folder, name); return p[k]; }
static uint32_t word(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
/* A recording as stock leaves it: 116 bytes of header that say `said` bytes of audio, then `audio` bytes. */
static void leave(const char *name, uint32_t said, uint32_t audio, unsigned char fill)
{
    unsigned char header[116];
    memset(header, 0x20, sizeof header);
    memcpy(header, "RIFF", 4); put32(header + 4, said + 108); memcpy(header + 8, "WAVEfmt ", 8); memcpy(header + 108, "data", 4); put32(header + 112, said);
    FILE *f = fopen(in(name), "wb");
    assert(f && fwrite(header, 1, sizeof header, f) == sizeof header);
    for (uint32_t i = 0; i < audio; i++) fputc((unsigned char)(fill + i), f);
    fclose(f);
}
static long size_of(const char *name) { struct stat s; return lstat(in(name), &s) ? -1 : (long)s.st_size; }
static void look(const char *name, uint32_t audio, unsigned char fill, uint32_t says)
{
    unsigned char header[116];
    FILE *f = fopen(in(name), "rb");
    assert(f && fread(header, 1, sizeof header, f) == sizeof header);
    assert(word(header + 112) == says && word(header + 4) == says + 108 && !memcmp(header, "RIFF", 4) && !memcmp(header + 8, "WAVEfmt ", 8) && header[20] == 0x20);
    for (uint32_t i = 0; i < audio; i++) assert(fgetc(f) == (unsigned char)(fill + i));
    assert(fgetc(f) == EOF);
    fclose(f);
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    snprintf(folder, sizeof folder, "%s", argv[1]);
    char name[32] = "x";
    assert(xz_rec_rescue(in("RECTMP.WAV"), name) == 0 && !name[0]);           /* nothing left */
    leave("RECTMP.WAV", 0, 0, 0);
    assert(xz_rec_rescue(in("RECTMP.WAV"), name) == 0 && size_of("RECTMP.WAV") == 116); /* a header alone: no audio, the player's to empty */
    leave("RECTMP.WAV", 4000, 4000, 7);                                         /* as a kill leaves it */
    assert(xz_rec_rescue(in("RECTMP.WAV"), name) == 1 && !strcmp(name, "RECOVERED01.WAV") && size_of("RECTMP.WAV") == -1);
    look("RECOVERED01.WAV", 4000, 7, 4000);
    leave("RECTMP.WAV", 8192, 8192 + 2000, 9);                                  /* bytes past what the header counts: they are audio too */
    assert(xz_rec_rescue(in("RECTMP.WAV"), name) == 1 && !strcmp(name, "RECOVERED02.WAV"));
    look("RECOVERED02.WAV", 10192, 9, 10192);
    look("RECOVERED01.WAV", 4000, 7, 4000);                                     /* never over a file that is there */
    leave("RECTMP.WAV", 40000, 1003, 3);                                        /* cut short of what the header says, and in the middle of a frame */
    assert(xz_rec_rescue(in("RECTMP.WAV"), name) == 1 && !strcmp(name, "RECOVERED03.WAV"));
    look("RECOVERED03.WAV", 1003, 3, 1000);
    /* Something else of that name: not the player's recording, left alone. */
    FILE *f = fopen(in("RECTMP.WAV"), "wb");
    for (int i = 0; i < 500; i++) fputc('n', f);
    fclose(f);
    assert(xz_rec_rescue(in("RECTMP.WAV"), name) == 0 && size_of("RECTMP.WAV") == 500 && size_of("RECOVERED04.WAV") == -1);
    unlink(in("RECTMP.WAV"));
    leave("REAL.WAV", 400, 400, 1);
    assert(!symlink(in("REAL.WAV"), in("RECTMP.WAV")));
    assert(xz_rec_rescue(in("RECTMP.WAV"), name) == 0 && size_of("REAL.WAV") == 516); /* a link is not followed */
    unlink(in("RECTMP.WAV"));
    /* A name that is a folder is passed over; when all 99 are taken the leftover stays as it is and the caller is told. */
    assert(!mkdir(in("RECOVERED04.WAV"), 0777));
    leave("RECTMP.WAV", 800, 800, 5);
    assert(xz_rec_rescue(in("RECTMP.WAV"), name) == 1 && !strcmp(name, "RECOVERED05.WAV"));
    for (unsigned n = 6; n <= 99; n++) { char each[32]; snprintf(each, sizeof each, "RECOVERED%02u.WAV", n); leave(each, 4, 4, (unsigned char)n); }
    leave("RECTMP.WAV", 1200, 1200, 6);
    errno = 0;
    assert(xz_rec_rescue(in("RECTMP.WAV"), name) == -1 && !name[0] && errno == ENOSPC);
    look("RECTMP.WAV", 1200, 6, 1200);
    look("RECOVERED99.WAV", 4, 99, 4);
    assert(xz_rec_rescue("RECTMP.WAV", name) == 0 && xz_rec_rescue(NULL, name) == 0); /* no folder in the path */
    puts("PASS a leftover recording with audio gets a header that matches its length and the first free RECOVEREDnn.WAV; nothing is written over");
    return 0;
}
