/* SPDX-License-Identifier: MIT */
/* Opens XZ Mods inside an XDJ-XZ player that is already running, without stopping it (docs/live-attach.md).
 *
 *     xz-attach --pid N --receiver LIB --mods LIB --config FILE [--dry-run]
 *
 * One thread of the player, asleep in a plain wait, is borrowed for one pthread_create and put back in its wait.
 * All other threads run on the whole time. Everything the borrowed thread needs is written beforehand into bytes
 * nobody uses (the ends of libpthread's last code page and last data page), so the thread itself is only stopped
 * for two register transfers and a few checks. On any doubt nothing is done and the reason is printed.
 *
 * Exit: 0 attached; 2 refused, nothing was changed; 3 the library refused or could not be opened, the player's own
 * code is unchanged; 4 no answer in time. */
#define _GNU_SOURCE
#include "bootstrap.h"
#include "../xz_md5.h"
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern const unsigned char xz_boot_code[], xz_boot_enter[], xz_boot_worker[], xz_boot_code_end[];

#define PAGE 4096u
#define STOP_LIMIT_MS 100       /* a thread that has not stopped by then is let go */
#define SEARCH_LIMIT_MS 3000    /* rbp has only a few ordinary threads: one that just woke up is asked again */
#define CANDIDATES 12
#ifndef ANSWER_LIMIT_S
#define ANSWER_LIMIT_S 60
#endif

/* Tests build with these replaced: another program stands in for the player, and steps can be made to fail. */
#ifndef XZ_ATTACH_PLAYERS
#define XZ_ATTACH_PLAYERS "627f39fbabb0b47f2d45f4aeac7e5899", "6a7ccb454e52afa26a73f3380706c9ca" /* stock 1.26, and as the loader starts it */
#endif
#ifndef XZ_ATTACH_EXE
#define XZ_ATTACH_EXE "/root/pdj/rbp"
#endif
#ifdef XZ_ATTACH_FAULTS
static int fault(const char *name) { const char *f = getenv("XZ_ATTACH_FAULT"); return f && !strcmp(f, name); }
#else
#define fault(name) 0
#endif
#define fault_ends(name) do { \
        if (fault("die-" name)) _exit(99); \
        if (fault("kill-" name)) { kill(getppid(), SIGKILL); _exit(99); } /* both processes */ \
    } while (0)

static pid_t player;
static int memory = -1;

__attribute__((format(printf, 1, 2))) static void say(const char *format, ...)
{
    char line[400];
    va_list list;
    va_start(list, format);
    int n = vsnprintf(line, sizeof line - 1, format, list);
    va_end(list);
    if (n < 0) return;
    if (n > (int)sizeof line - 2) n = sizeof line - 2;
    line[n++] = '\n';
    if (write(1, line, (size_t)n) < 0) return;
}

static uint32_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)t.tv_sec * 1000000u + (uint32_t)(t.tv_nsec / 1000);
}

static int get(uint32_t at, void *out, size_t n)
{
    return pread(memory, out, n, (off_t)at) == (ssize_t)n ? 0 : -1;
}

static int put(uint32_t at, const void *data, size_t n)
{
    return pwrite(memory, data, n, (off_t)at) == (ssize_t)n ? 0 : -1;
}

static int read_text(const char *path, char *out, size_t size)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t used = 0;
    ssize_t n;
    while (used + 1 < size && (n = read(fd, out + used, size - 1 - used)) > 0) used += (size_t)n;
    close(fd);
    out[used] = 0;
    return (int)used;
}

/* ---- the player's memory map ---- */

struct region { uint32_t start, end; char perms[5]; char path[128]; };
static struct region regions[1024];
static unsigned region_count;

static int read_map(void)
{
    char path[64], line[512];
    snprintf(path, sizeof path, "/proc/%d/maps", (int)player);
    FILE *file = fopen(path, "r");
    if (!file) return -1;
    region_count = 0;
    while (fgets(line, sizeof line, file)) {
        struct region *r = &regions[region_count];
        unsigned long start, end;
        int name = 0;
        if (sscanf(line, "%lx-%lx %4s %*s %*s %*s %n", &start, &end, r->perms, &name) < 3) continue;
        r->start = (uint32_t)start; r->end = (uint32_t)end; r->path[0] = 0;
        if (name) snprintf(r->path, sizeof r->path, "%.*s", (int)strcspn(line + name, "\n"), line + name);
        if (++region_count == sizeof regions / sizeof regions[0]) { fclose(file); return -1; }
    }
    fclose(file);
    return region_count ? 0 : -1;
}

static int is_free(uint32_t start, uint32_t end)
{
    for (unsigned i = 0; i < region_count; i++) if (regions[i].start < end && regions[i].end > start) return 0;
    return 1;
}

static const struct region *region_at(uint32_t address)
{
    for (unsigned i = 0; i < region_count; i++)
        if (regions[i].start <= address && address < regions[i].end) return &regions[i];
    return NULL;
}

/* First mapping of a library by the start of its file name ("libpthread-", "libpthread.so"). */
static uint32_t library_base(const char *name)
{
    for (unsigned i = 0; i < region_count; i++) {
        const char *file = strrchr(regions[i].path, '/');
        if (file && !strncmp(file + 1, name, strlen(name))) return regions[i].start;
    }
    return 0;
}

/* ---- symbols and unused bytes of a library that is loaded in the player ---- */

struct image { uint32_t base, symbols, strings, versions; uint32_t text_end, data_end; };

static int read_image(uint32_t base, struct image *image)
{
    Elf32_Ehdr head;
    Elf32_Phdr segment;
    Elf32_Dyn entry;
    uint32_t dynamic = 0;
    memset(image, 0, sizeof *image);
    image->base = base;
    if (!base || get(base, &head, sizeof head) || memcmp(head.e_ident, ELFMAG, SELFMAG) ||
        head.e_machine != EM_ARM || head.e_phentsize != sizeof segment || head.e_phnum > 32) return -1;
    for (unsigned i = 0; i < head.e_phnum; i++) {
        if (get(base + head.e_phoff + i * sizeof segment, &segment, sizeof segment)) return -1;
        if (segment.p_type == PT_DYNAMIC) dynamic = base + segment.p_vaddr;
        if (segment.p_type != PT_LOAD) continue;
        if (segment.p_flags & PF_X) image->text_end = base + segment.p_vaddr + segment.p_filesz;
        if (segment.p_flags & PF_W) image->data_end = base + segment.p_vaddr + segment.p_memsz;
    }
    for (unsigned i = 0; dynamic && i < 128; i++) {
        if (get(dynamic + i * sizeof entry, &entry, sizeof entry)) return -1;
        /* The loader has made these absolute in place; a library it has not touched would hold offsets. */
        uint32_t value = entry.d_un.d_ptr < base ? entry.d_un.d_ptr + base : entry.d_un.d_ptr;
        if (entry.d_tag == DT_NULL) break;
        if (entry.d_tag == DT_SYMTAB) image->symbols = value;
        if (entry.d_tag == DT_STRTAB) image->strings = value;
        if (entry.d_tag == DT_VERSYM) image->versions = value;
    }
    return image->symbols && image->strings > image->symbols ? 0 : -1;
}

static uint32_t symbol(const struct image *image, const char *name)
{
    unsigned count = (image->strings - image->symbols) / sizeof(Elf32_Sym); /* the string table follows directly */
    char text[40];
    for (unsigned i = 1; i < count && i < 8192; i++) {
        Elf32_Sym s;
        uint16_t version = 0;
        if (get(image->symbols + i * sizeof s, &s, sizeof s)) return 0;
        if (!s.st_value || s.st_shndx == SHN_UNDEF || ELF32_ST_TYPE(s.st_info) != STT_FUNC) continue;
        if (get(image->strings + s.st_name, text, strlen(name) + 1) || memcmp(text, name, strlen(name) + 1)) continue;
        if (image->versions && (get(image->versions + i * 2, &version, 2) || (version & 0x8000))) continue;
        return image->base + s.st_value;
    }
    return 0;
}

/* n unused bytes after the end of a segment, in its last page: a code segment (never writable) or a data segment.
 * rbp asks for an executable stack, and for such a program the player's kernel maps every readable page
 * executable: its data is "rwx" there, "rw-" on a newer kernel. */
static uint32_t slack(uint32_t end, size_t n, int code)
{
    uint32_t at = (end + 15) & ~15u;
    const struct region *r = region_at(end - 1);
    int right = r && r->perms[0] == 'r' && (code ? r->perms[1] == '-' && r->perms[2] == 'x' : r->perms[1] == 'w');
    return right && at + n <= ((end + PAGE - 1) & ~(PAGE - 1)) && at + n <= r->end ? at : 0;
}

/* ---- preparing ---- */

struct plan {
    uint32_t code, data;            /* where the code and struct xz_boot go */
    uint32_t enter;
    unsigned char code_was[512];
    struct xz_boot boot, boot_was;
};

static int known_player(void)
{
    static const char *const known[] = {XZ_ATTACH_PLAYERS};
    char path[64], target[256], digest[33];
    snprintf(path, sizeof path, "/proc/%d/exe", (int)player);
    ssize_t n = readlink(path, target, sizeof target - 1);
    if (n < 0) return 0;
    target[n] = 0;
    if (strcmp(target, XZ_ATTACH_EXE) || !xz_md5_file(path, digest)) return 0;
    for (unsigned i = 0; i < sizeof known / sizeof known[0]; i++) if (!strcmp(digest, known[i])) return 1;
    say("ATTACH: unknown player %s", digest);
    return 0;
}

static const char *add_text(struct plan *p, uint32_t *word, unsigned *used, const char *text)
{
    size_t n = strlen(text) + 1;
    if (*used + n > sizeof p->boot.text) return "a path is too long";
    memcpy(p->boot.text + *used, text, n);
    *word = p->data + (uint32_t)offsetof(struct xz_boot, text) + *used;
    *used += (unsigned)n;
    return NULL;
}

static const char *prepare(struct plan *p, const char *receiver, const char *mods, const char *config)
{
    struct image threads, loader;
    size_t code_size = (size_t)(xz_boot_code_end - xz_boot_code);
    unsigned used = 0;
    const char *why;
    if (!known_player()) return "not a verified rbp 1.26";
    if (read_map()) return "its memory map cannot be read";
    for (unsigned i = 0; i < region_count; i++)
        if (strstr(regions[i].path, "libxz-")) return "XZ Mods is already loaded in this player";
    if (!is_free(0x26000000, 0x2a000000)) return "the runtime's address range is in use";
    if (!is_free(0x4ad000, 0x4ae000) && !is_free(0x4ae000, 0x4af000) && !is_free(0x4b4000, 0x4b5000))
        return "no free page near the player's code";
    if (read_image(library_base("libpthread"), &threads) || read_image(library_base("libdl"), &loader))
        return "libpthread or libdl not found in it";
    struct xz_boot *b = &p->boot;
    b->magic = XZ_BOOT_MAGIC;
    b->cores = 7;
    if (!(b->pthread_create = symbol(&threads, "pthread_create")) ||
        !(b->attr_init = symbol(&threads, "pthread_attr_init")) ||
        !(b->attr_stack = symbol(&threads, "pthread_attr_setstacksize")) ||
        !(b->attr_detach = symbol(&threads, "pthread_attr_setdetachstate")) ||
        !(b->attr_inherit = symbol(&threads, "pthread_attr_setinheritsched")) ||
        !(b->dlopen = symbol(&loader, "dlopen")) || !(b->dlsym = symbol(&loader, "dlsym")) ||
        !(b->dlerror = symbol(&loader, "dlerror"))) return "a C library function was not found";
    p->code = slack(threads.text_end, code_size, 1);
    p->data = slack(threads.data_end, sizeof *b, 0);
    if (code_size > sizeof p->code_was || !p->code || !p->data) return "no unused bytes in libpthread's pages";
    p->enter = p->code + (uint32_t)(xz_boot_enter - xz_boot_code);
    b->worker = p->code + (uint32_t)(xz_boot_worker - xz_boot_code);
    if ((why = add_text(p, &b->receiver, &used, receiver)) || (why = add_text(p, &b->mods, &used, mods)) ||
        (why = add_text(p, &b->symbol, &used, "xz_mods_attach_v1")) || (why = add_text(p, &b->config, &used, config)))
        return why;
    if (get(p->code, p->code_was, code_size) || get(p->data, &p->boot_was, sizeof *b)) return "libpthread cannot be read";
    for (size_t i = 0; i < sizeof *b; i++) if (((unsigned char *)&p->boot_was)[i]) return "libpthread's data page is not empty at its end";
    return NULL;
}

static int unwrite(const struct plan *p)
{
    int bad = put(p->data, &p->boot_was, sizeof p->boot_was);
    return put(p->code, p->code_was, (size_t)(xz_boot_code_end - xz_boot_code)) || bad;
}

/* ---- the one stop ---- */

enum { STOP_DONE = 0, STOP_UNSUITABLE = 10, STOP_FAILED = 11 };
struct registers { uint32_t r[18]; }; /* r0-r15, cpsr, orig_r0 */

/* Waits in which a thread cannot hold a lock of the C library. Futex waits are left out: one may be such a lock. */
static int plain_wait(uint32_t call)
{
    return call == 162 /* nanosleep */ || call == 265 /* clock_nanosleep */ || call == 168 /* poll */ ||
           call == 142 /* _newselect */ || call == 335 /* pselect6 */ || call == 336 /* ppoll */ ||
           call == 285 /* accept */ || call == 291 /* recv */ || call == 292 /* recvfrom */ || call == 297 /* recvmsg */;
}

/* The registers with which the thread goes back into its wait, or -1 when it is not in one. The kernel (3.0,
 * arch/arm/kernel/signal.c) shows a stopped wait in one of two ways. */
static int back_to_wait(const struct registers *now, struct registers *back)
{
    uint32_t before, at;
    *back = *now;
    if ((now->r[16] & 0x3f) != 0x10 || (now->r[15] & 3) || (now->r[13] & 3)) return -1; /* ARM state, user mode */
    if (!get(now->r[15], &at, 4) && at == 0xef000000 && plain_wait(now->r[7])) return 0; /* the call starts again */
    if (!get(now->r[15] - 4, &before, 4) && before == 0xef000000 && now->r[0] == (uint32_t)-EINTR &&
        (now->r[7] == 162 || now->r[7] == 265 || now->r[7] == 168)) {
        back->r[15] = now->r[15] - 4;   /* restart_syscall: the rest of the same wait */
        back->r[7] = 0;
        return 0;
    }
    return -1;
}

/* A signal handler's frame on the stack: the thread may have been interrupted anywhere, also inside malloc. */
static int in_handler(uint32_t sp)
{
    uint32_t words[1024];
    const struct region *r = region_at(sp);
    size_t n = r && r->end - sp < sizeof words ? r->end - sp : sizeof words;
    if (get(sp, words, n)) return 1;
    for (size_t i = 0; i < n / 4; i++) if (words[i] == 0xe3a07077 || words[i] == 0xe3a070ad) return 1; /* mov r7,#sigreturn */
    return 0;
}

/* Gives up a thread that has not stopped for us. Without a tracer our SIGSTOP would stop the whole player, the sound
 * too, until the caller takes it back: so it is taken back first, while this process still traces. */
static void let_go(pid_t thread)
{
    int status;
    kill(player, SIGCONT);
    for (int look = 0; look < 20; look++, usleep(50)) {
        if (waitpid(thread, &status, __WALL | WNOHANG) != thread) continue;
        if (!WIFSTOPPED(status)) return;
        int own = WSTOPSIG(status) == SIGSTOP || WSTOPSIG(status) == SIGCONT;
        ptrace(PTRACE_DETACH, thread, 0, own ? 0 : WSTOPSIG(status));
        return;
    }
}

/* In a process of its own, so that a failure here ends it and the kernel lets the thread go. */
static int borrow(pid_t thread, const struct plan *p, int dry_run)
{
    struct registers now, back;
    uint32_t frame[16], start, held;
    int status = 0, stopped = 0, result = STOP_UNSUITABLE;
    struct sched_param first = {.sched_priority = 60};
    cpu_set_t cores;
    CPU_ZERO(&cores); CPU_SET(0, &cores); CPU_SET(1, &cores); CPU_SET(2, &cores);
    syscall(SYS_sched_setaffinity, 0, sizeof cores, &cores);
    syscall(SYS_sched_setscheduler, 0, SCHED_FIFO, &first); /* musl's own wrapper refuses */
    start = now_us();
    if (ptrace(PTRACE_ATTACH, thread, 0, 0)) {
        say("ATTACH: thread %d cannot be traced (%d)", (int)thread, errno);
        return STOP_UNSUITABLE;
    }
    fault_ends("attached");
    if (fault("signal-first") && waitpid(thread, &status, __WALL) == thread) { /* two signals wait: the lower number comes first */
        syscall(SYS_tgkill, player, thread, SIGCHLD);
        syscall(SYS_tgkill, player, thread, SIGSTOP);
        ptrace(PTRACE_CONT, thread, 0, 0);
    }
    while (now_us() - start < STOP_LIMIT_MS * 1000u) {
        pid_t got = waitpid(thread, &status, __WALL | WNOHANG);
        if (got == thread) {
            if (!WIFSTOPPED(status)) return STOP_FAILED;
            stopped = WSTOPSIG(status) == SIGSTOP;
            /* A signal of the player's own arrived first: the thread gets it, and our stop comes next. */
            if (stopped || ptrace(PTRACE_CONT, thread, 0, WSTOPSIG(status))) break;
            continue;
        }
        if (got < 0 && errno != EINTR) return STOP_FAILED;
        usleep(50);
    }
    if (!stopped || fault("no-stop")) {
        say("ATTACH: thread %d did not stop in %u us", (int)thread, (unsigned)(now_us() - start));
        let_go(thread);
        return STOP_FAILED;
    }
    fault_ends("stopped");
    if (!ptrace(PTRACE_GETREGS, thread, 0, &now) && !back_to_wait(&now, &back)) {
        const struct region *stack = region_at(now.r[13]);
        uint32_t below = now.r[13] - sizeof frame;
        frame[0] = back.r[16];
        memcpy(frame + 1, back.r, 13 * 4);
        frame[14] = back.r[14];
        frame[15] = back.r[15];
        if (stack && stack->perms[1] == 'w' && now.r[13] - stack->start > 32768 && !in_handler(now.r[13]) && !dry_run &&
            !fault("bad-stack") && !put(below, frame, sizeof frame)) {
            struct registers go = now;
            go.r[0] = p->data;
            go.r[13] = below;
            go.r[15] = p->enter;
            fault_ends("framed");
            /* Said first: from here on the code and the block stay, whatever happens to this process. */
            const uint32_t sent = XZ_BOOT_SENT, idle = XZ_BOOT_IDLE;
            if (!put(p->data + offsetof(struct xz_boot, state), &sent, 4)) {
                if (!ptrace(PTRACE_SETREGS, thread, 0, &go)) result = STOP_DONE;
                else put(p->data + offsetof(struct xz_boot, state), &idle, 4);
            }
            if (fault("die-sent")) _exit(99);
        } else if (dry_run && stack) result = STOP_DONE;
    }
    if (ptrace(PTRACE_DETACH, thread, 0, 0)) result = result == STOP_DONE ? STOP_DONE : STOP_FAILED;
    held = now_us() - start;
    say("ATTACH: thread %d %s, stopped for at most %u us (wait %u, pc %08x)", (int)thread,
        result == STOP_DONE ? "borrowed" : "not suitable", (unsigned)held, (unsigned)now.r[7], (unsigned)now.r[15]);
    return result;
}

struct candidate { pid_t thread; int score; };

/* Sleeping, of normal priority, and not one of the audio core's own threads. A real-time thread is never stopped:
 * without another one the attach is refused. */
static unsigned find_candidates(struct candidate *list, unsigned most)
{
    char path[96], text[1024];
    unsigned count = 0;
    snprintf(path, sizeof path, "/proc/%d/task", (int)player);
    DIR *tasks = opendir(path);
    struct dirent *entry;
    while (tasks && (entry = readdir(tasks))) {
        int thread = atoi(entry->d_name), score = 0;
        unsigned long cores = 0;
        unsigned policy = SCHED_FIFO;
        if (thread <= 0) continue;
        snprintf(path, sizeof path, "/proc/%d/task/%d/stat", (int)player, thread);
        if (read_text(path, text, sizeof text) <= 0) continue;
        char *field = strrchr(text, ')');
        if (!field || field[1] != ' ' || field[2] != 'S') continue;
        field += 2;
        for (int number = 3; number < 41 && field; number++) {
            field = strchr(field, ' ');
            if (field) field++;
            if (number + 1 == 41 && field) policy = (unsigned)strtoul(field, NULL, 10);
        }
        if (policy != SCHED_OTHER) continue;
        snprintf(path, sizeof path, "/proc/%d/task/%d/status", (int)player, thread);
        if (read_text(path, text, sizeof text) <= 0) continue;
        char *allowed = strstr(text, "Cpus_allowed:");
        if (allowed) cores = strtoul(allowed + 13, NULL, 16);
        if (cores == 8) continue;
        snprintf(path, sizeof path, "/proc/%d/task/%d/wchan", (int)player, thread);
        if (read_text(path, text, sizeof text) > 0) {
            if (strstr(text, "futex")) continue;
            if (strstr(text, "nanosleep") || strstr(text, "poll") || strstr(text, "select")) score += 50;
        }
        unsigned at = count < most ? count++ : most;
        while (at && list[at - 1].score < score) { if (at < most) list[at] = list[at - 1]; at--; }
        if (at < most) list[at] = (struct candidate){thread, score};
    }
    if (tasks) closedir(tasks);
    return count;
}

/* Runs borrow() and cleans up after it, whatever happened to it. */
static int borrow_safely(pid_t thread, const struct plan *p, int dry_run)
{
    int status = 0;
    pid_t child = fork();
    if (child < 0) return STOP_FAILED;
    if (!child) _exit(borrow(thread, p, dry_run));
    uint32_t start = now_us();
    pid_t got;
    while ((got = waitpid(child, &status, WNOHANG)) == 0 && now_us() - start < 1000000u) usleep(1000);
    if (got == 0) { kill(child, SIGKILL); waitpid(child, &status, 0); }
    int result = got == child && WIFEXITED(status) ? WEXITSTATUS(status) : STOP_FAILED;
    if (result != STOP_DONE && result != STOP_UNSUITABLE) {
        /* Our own SIGSTOP may still be on its way to a thread nobody traces now, and it would stop the whole player.
         * SIGCONT takes it back; the player ignores it otherwise. */
        kill(player, SIGCONT);
        result = STOP_FAILED;
    }
    return result;
}

/* A stop asked for just before both processes are killed would hold the whole player for good: nobody is left to
 * take it back. A third process waits for that, in a session of its own. It ends without a word when the search
 * is over. Returns the end of the pipe that this process and its helpers hold, or -1. */
static int guard_player(pid_t *guard)
{
    int ends[2];
    char over;
    if (pipe(ends)) return -1;
    *guard = fork();
    if (*guard < 0) { close(ends[0]); close(ends[1]); return -1; }
    if (!*guard) {
        ssize_t n;
        close(ends[1]);
        setsid();
        while ((n = read(ends[0], &over, 1)) < 0 && errno == EINTR) {}
        if (n <= 0) kill(player, SIGCONT);
        _exit(0);
    }
    close(ends[0]);
    return ends[1];
}

static void end_guard(int held, pid_t guard)
{
    signal(SIGPIPE, SIG_IGN); /* the guard may be gone already */
    if (write(held, "", 1) != 1) kill(guard, SIGKILL);
    close(held);
    waitpid(guard, NULL, 0);
}

/* ---- the answer ---- */

static int wait_for_answer(const struct plan *p)
{
    static const char *const answers[] = {"attached", "XZ Mods already runs in this player", "bad settings file",
        "not a verified player", "no page for the hooks", "a check of the player's code failed", "no display to use",
        "the player has too many thread keys"};
    struct xz_boot b;
    uint32_t last = ~0u;
    int lost = 0;
    for (int tick = 0; tick < ANSWER_LIMIT_S * 50; tick++) {
        /* A dead player stays a zombie until its parent looks: it can still be signalled, but has no memory. */
        if (kill(player, 0) || lost == 50) { say("ATTACH: FAILED, the player ended"); return 3; }
        if (get(p->data, &b, sizeof b)) { lost++; usleep(20000); continue; }
        lost = 0;
        if (b.state != last) say("ATTACH: step %u after %d ms", (unsigned)(last = b.state), tick * 20);
        if (b.state == XZ_BOOT_ANSWERED) {
            say("ATTACH: %s (%u)", b.answer < sizeof answers / sizeof answers[0] ? answers[b.answer] : "unknown answer", (unsigned)b.answer);
            return b.answer ? 3 : 0;
        }
        if (b.state == XZ_BOOT_NO_THREAD) { say("ATTACH: REFUSED, the player cannot start a thread (%u)", (unsigned)b.answer); return 3; }
        if (b.state == XZ_BOOT_NO_LIBRARY) {
            b.said[sizeof b.said - 1] = 0;
            say("ATTACH: REFUSED, a library did not open: %s", b.said);
            return 3;
        }
        usleep(20000);
    }
    say("ATTACH: no answer in %d s, last step %u", ANSWER_LIMIT_S, (unsigned)last);
    return 4;
}

int main(int argc, char **argv)
{
    static struct plan plan;
    struct candidate list[CANDIDATES];
    const char *receiver = NULL, *mods = NULL, *config = NULL, *why;
    char path[64];
    int dry_run = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dry-run")) dry_run = 1;
        else if (i + 1 < argc && !strcmp(argv[i], "--pid")) player = atoi(argv[++i]);
        else if (i + 1 < argc && !strcmp(argv[i], "--receiver")) receiver = argv[++i];
        else if (i + 1 < argc && !strcmp(argv[i], "--mods")) mods = argv[++i];
        else if (i + 1 < argc && !strcmp(argv[i], "--config")) config = argv[++i];
        else player = 0, i = argc;
    }
    if (player <= 1 || !receiver || !mods || !config) {
        say("usage: xz-attach --pid N --receiver LIB --mods LIB --config FILE [--dry-run]");
        return 2;
    }
    if (access(receiver, R_OK) || access(mods, R_OK) || access(config, R_OK)) { say("ATTACH: REFUSED, a file is missing"); return 2; }
    snprintf(path, sizeof path, "/proc/%d/mem", (int)player);
    memory = open(path, O_RDWR | O_CLOEXEC);
    if (memory < 0) { say("ATTACH: REFUSED, no access to process %d", (int)player); return 2; }
    if ((why = prepare(&plan, receiver, mods, config))) { say("ATTACH: REFUSED, %s", why); return 2; }
    if (!dry_run && (put(plan.data, &plan.boot, sizeof plan.boot) ||
                     put(plan.code, xz_boot_code, (size_t)(xz_boot_code_end - xz_boot_code)) || fault("write"))) {
        say("ATTACH: REFUSED, libpthread's unused bytes cannot be written");
        unwrite(&plan);
        return 2;
    }
    pid_t guard = 0;
    int result = STOP_UNSUITABLE, held = guard_player(&guard);
    unsigned asked = 0, start = now_us();
    if (held < 0) {
        if (!dry_run) unwrite(&plan);
        say("ATTACH: REFUSED, no process to guard the player");
        return 2;
    }
    for (unsigned look = 0; result != STOP_DONE && (!look || now_us() - start < SEARCH_LIMIT_MS * 1000u); look++) {
        if (look) usleep(50000);
        unsigned count = fault("busy") && look < 3 ? 0 : find_candidates(list, CANDIDATES);
        for (unsigned i = 0; i < count && result != STOP_DONE; i++, asked++) {
            result = borrow_safely(list[i].thread, &plan, dry_run);
            if (result == STOP_FAILED) {
                /* Did the thread leave with our registers before the failure? Then the answer is what counts. */
                struct xz_boot b;
                if (!get(plan.data, &b, 16) && b.state != XZ_BOOT_IDLE) result = STOP_DONE;
            }
        }
    }
    if (fault("guard-gone")) { kill(guard, SIGKILL); usleep(50000); }
    end_guard(held, guard);
    if (result != STOP_DONE) {
        if (!dry_run) unwrite(&plan);
        say("ATTACH: REFUSED, no sleeping thread could be borrowed in %u attempts", asked);
        return 2;
    }
    if (dry_run) { say("ATTACH: dry run, nothing written"); return 0; }
    return wait_for_answer(&plan);
}
