/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* anlz_stat.c: which of the player's stats are answered without the stick, and with what. Built by verify_anlz_stat.py.
   Usage: test-anlz-stat WORDS (lines of "address word", hexadecimal: the instructions the check asks for). */
#undef NDEBUG
#define XZ_ANLZ_STAT_NO_RUNTIME
#include "../anlz_stat.c"
#include <assert.h>
#include <stdlib.h>
void xz_log(const char *text) { (void)text; }
static struct { uint32_t address, word; } flash[32];
static unsigned words;
static int read_flash(void *context, uint32_t address, void *out, size_t n)
{
    (void)context;
    for (unsigned i = 0; i < words; i++) if (flash[i].address == address && n == 4) { memcpy(out, &flash[i].word, 4); return 0; }
    return -1;
}
/* A stick as the kernel shows it: the folders that are there, each with the mount's mode and cluster. */
static const char *there[8];
static uint32_t mode = 0040777u, cluster = 32768u;
static int fat = 1, fail_with;
static unsigned stats, fat_asked;
static char asked[4][160], fat_of[160];
static int kernel(void *context, const char *path, unsigned char out[XZ_ANLZ_STAT_BYTES])
{
    assert(context == (void *)asked && stats < 4);
    snprintf(asked[stats++], sizeof asked[0], "%s", path);
    for (unsigned i = 0; i < 8 && there[i]; i++)
        if (!strcmp(there[i], path)) {
            memset(out, 0xab, XZ_ANLZ_STAT_BYTES); /* device, owner, times: whatever the folder has */
            word_to(out, XZ_ANLZ_ST_INO, 4711); word_to(out, XZ_ANLZ_ST_MODE, mode); word_to(out, XZ_ANLZ_ST_NLINK, 101);
            word_to(out, XZ_ANLZ_ST_SIZE, 3 * cluster); word_to(out, XZ_ANLZ_ST_BLKSIZE, cluster); word_to(out, XZ_ANLZ_ST_BLOCKS, 3 * cluster / 512);
            return 0;
        }
    errno = fail_with ? fail_with : ENOENT;
    return -1;
}
static int is_fat(void *context, const char *mount, const unsigned char parent[XZ_ANLZ_STAT_BYTES])
{
    assert(context == (void *)asked && word_at(parent, XZ_ANLZ_ST_BLKSIZE) == cluster);
    fat_asked++;
    snprintf(fat_of, sizeof fat_of, "%s", mount);
    return fat;
}
static const struct xz_anlz_stat_host host = {kernel, is_fat, asked};
static unsigned char out[XZ_ANLZ_STAT_BYTES];
static int answer(const char *path)
{
    stats = fat_asked = 0;
    memset(out, 0x5a, sizeof out);
    errno = 77;
    const int kind = xz_anlz_stat_answer(&host, path, out);
    assert(errno == 77); /* as it was, answered or not */
    if (!kind) for (unsigned i = 0; i < sizeof out; i++) assert(out[i] == 0x5a); /* not ours: the caller's memory is not touched */
    return kind;
}
static int path(const char *p) { size_t m = 99, q = 99; return xz_anlz_stat_path(p, &m, &q); }
#define A "/media/usb2/sda1/PIONEER/USBANLZ"
int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *f = fopen(argv[1], "r");
    assert(f);
    while (words < 32 && fscanf(f, "%x %x", &flash[words].address, &flash[words].word) == 2) words++;
    fclose(f);
    /* Firmware 1.26 and nothing else: one other word anywhere, or one that cannot be read, and nothing is changed. */
    assert(words == 14 && !xz126_anlz_stat_check(read_flash, NULL));
    for (unsigned i = 0; i < words; i++) {
        flash[i].word ^= 0x100u; assert(xz126_anlz_stat_check(read_flash, NULL) == -1); flash[i].word ^= 0x100u;
        flash[i].address ^= 1u; assert(xz126_anlz_stat_check(read_flash, NULL) == -1); flash[i].address ^= 1u;
    }
    assert(XZ126_ANLZ_STAT_RETURN == 0x1486ecu);

    /* The paths: these two forms on a stick of a top port, and nothing more or less. */
    size_t m = 0, p = 0;
    assert(xz_anlz_stat_path(A "/P004/00024C72", &m, &p) == 2 && m == strlen("/media/usb2/sda1") && p == strlen(A "/P004"));
    assert(xz_anlz_stat_path(A "/P004", &m, &p) == 1 && m == strlen("/media/usb2/sda1") && p == strlen(A));
    assert(path("/media/usb1/sdb/PIONEER/USBANLZ/P0ff/0000abcd") == 2 && path("/media/usb1/sdc12/PIONEER/USBANLZ/PFFF") == 1);
    assert(xz_anlz_stat_path(A "/P004/00024C72", NULL, NULL) == 2);
    static const char *const no[] = {
        NULL, "", A, A "/", A "/P004/", A "/P004/00024C72/", A "/P004/00024C72/ANLZ0000.DAT", A "/P004/00024C7", A "/P004/00024C721",
        A "/P004/00024C7G", A "/P004/0002 C72", A "/P04/00024C72", A "/P0004/00024C72", A "/Q004/00024C72", A "/p004/00024C72",
        A "/P00G", A "/P004/.", A "/P004/..", A "/P004/ANLZ0000", A "/P004//0024C72", A "//P004/00024C72",
        "/media/usb2/sda1/PIONEER/usbanlz/P004/00024C72", "/media/usb2/sda1/pioneer/USBANLZ/P004/00024C72",
        "/media/usb2/sda1/x/PIONEER/USBANLZ/P004/00024C72", "/media/usb2/PIONEER/USBANLZ/P004/00024C72", "/media/usb2//PIONEER/USBANLZ/P004/00024C72",
        "/media/usbx/sda1/PIONEER/USBANLZ/P004/00024C72", "/media/usb12/sda1/PIONEER/USBANLZ/P004/00024C72", "/media/sd1/sda1/PIONEER/USBANLZ/P004/00024C72",
        "/media/usb2/../PIONEER/USBANLZ/P004/00024C72", "/mnt/usb2/sda1/PIONEER/USBANLZ/P004/00024C72", "media/usb2/sda1/PIONEER/USBANLZ/P004/00024C72",
        "/media/usb2/sda1/PIONEER/USBANLZ/P004/00024C72 ", "/media/usb2/sda1/PIONEER/rekordbox/export.pdb", "/media/usb2/sda1/Contents/P004/00024C72",
    };
    for (unsigned i = 0; i < sizeof no / sizeof no[0]; i++) assert(!path(no[i]));

    /* An analysis folder: the folder it is in is asked, never the name, and the answer is that folder's with one cluster. */
    there[0] = A "/P004"; there[1] = A;
    assert(answer(A "/P004/00024C72") == 2 && stats == 1 && !strcmp(asked[0], A "/P004") && fat_asked == 1 && !strcmp(fat_of, "/media/usb2/sda1"));
    assert(word_at(out, XZ_ANLZ_ST_MODE) == 0040777u && word_at(out, XZ_ANLZ_ST_SIZE) == 32768u && word_at(out, XZ_ANLZ_ST_BLOCKS) == 64u &&
           word_at(out, XZ_ANLZ_ST_BLKSIZE) == 32768u && word_at(out, XZ_ANLZ_ST_INO) == 0 && word_at(out, XZ_ANLZ_ST_NLINK) == 2);
    assert(out[0] == 0xab && out[24] == 0xab && out[56] == 0xab && out[87] == 0xab); /* device, owner, times: the folder's */
    /* What get_directory_entry makes of it (0x1486f4 to 0x14873c): a folder, 0x10, and 0x11 when nobody may write. */
    assert((word_at(out, XZ_ANLZ_ST_MODE) & 0xf000u) == 0x4000u && (word_at(out, XZ_ANLZ_ST_MODE) & 0x92u));
    mode = 0040555u; cluster = 4096u; /* another mount: read-only folders, 4 KiB clusters */
    assert(answer(A "/P004/00024C72") == 2 && word_at(out, XZ_ANLZ_ST_MODE) == 0040555u && !(word_at(out, XZ_ANLZ_ST_MODE) & 0x92u) &&
           word_at(out, XZ_ANLZ_ST_SIZE) == 4096u && word_at(out, XZ_ANLZ_ST_BLOCKS) == 8u);
    mode = 0040777u; cluster = 32768u;
    /* A P folder: USBANLZ is asked. */
    assert(answer(A "/P004") == 1 && stats == 1 && !strcmp(asked[0], A) && word_at(out, XZ_ANLZ_ST_SIZE) == 32768u);

    /* The kernel is asked, as before, whenever anything is not as expected. */
    assert(!answer(A "/P005/00024C72") && stats == 1 && !fat_asked);                 /* the folder it is in is not there */
    fail_with = EIO; assert(!answer(A "/P005/00024C72")); fail_with = 0;              /* or cannot be read: the stick went */
    fat = 0; assert(!answer(A "/P004/00024C72") && fat_asked == 1); fat = 1;          /* exFAT, HFS+ */
    fat = -1; assert(!answer(A "/P004/00024C72")); fat = 1;                           /* not known */
    mode = 0100644u; assert(!answer(A "/P004/00024C72") && !fat_asked); mode = 0040777u; /* a file where the folder should be */
    cluster = 0; assert(!answer(A "/P004/00024C72")); cluster = 3000u; assert(!answer(A "/P004/00024C72"));
    cluster = 256u; assert(!answer(A "/P004/00024C72")); cluster = 1u << 21; assert(!answer(A "/P004/00024C72")); cluster = 32768u;
    assert(!answer(A "/P004/00024C72/ANLZ0000.DAT") && !stats && !answer("/media/usb2/sda1/Contents/a.flac") && !stats); /* other paths: nothing is asked here */
    assert(answer(A "/P004/00024C72") == 2);
    uint32_t a = 9, g = 9;
    xz_anlz_stat_read(&a, &g);
    assert(!a && !g); /* counted by the import, which is not built here */
    puts("PASS the player's stat of an analysis folder is answered from the folder it is in, and only that");
    return 0;
}
