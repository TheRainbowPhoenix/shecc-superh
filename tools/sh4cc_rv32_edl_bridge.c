/*
 * EXPERIMENTAL: Run the real shecc C frontend, VIR optimizer and RV32 backend
 * inside RuK's SH4 Toybox EDL. This proof-of-concept assumes a fixed 0x8c800000
 * arena, only bounded input files and no real EDL relocation.
 *
 * Build src/main.c as SH4 with -Dmain=shecc_rv32_main and
 * -DSH4CC_EDL_SMALL_ARENAS; this file supplies the Toybox SHL1 host adapter.
 * Not a hardware-safe release EDL. Requires a real relocation-capable loader
 * and a production allocator before deployment to an EX-word device.
 */
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

int shecc_rv32_main(int argc, char **argv);
static const uint32_t *shl;
#define API_FN(i, type) ((type) (uintptr_t) shl[(i)])
#define SH_SIZE 31
#define MAX_OPEN 12
static struct {
    char path[256];
    unsigned position;
    int size;
    int flags;
    int used;
} fd[MAX_OPEN];

/* Fixed-capacity, reclaiming malloc. All state lives inside the compiled ELF.
 * Intended only for RuK's pinned 0xF0000-byte program arena.
 */
static unsigned char heapspace[380000] __attribute__((aligned(8)));
static unsigned heapused;
typedef struct HeapBlock {
    unsigned size, free;
    struct HeapBlock *next;
} HeapBlock;
static HeapBlock *heaphead;
static void *rv_malloc(size_t n)
{
    if (!n || n > 393216u)
        return 0;
    n = (n + 7u) & ~7u;
    for (HeapBlock *b = heaphead; b; b = b->next)
        if (b->free && b->size >= n) {
            if (b->size > n + sizeof(HeapBlock) + 16) {
                HeapBlock *c = (HeapBlock *) ((unsigned char *) (b + 1) + n);
                c->size = b->size - n - sizeof(HeapBlock);
                c->free = 1;
                c->next = b->next;
                b->next = c;
                b->size = n;
            }
            b->free = 0;
            return b + 1;
        }
    if (heapused + n + sizeof(HeapBlock) > sizeof heapspace)
        return 0;
    HeapBlock *b = (HeapBlock *) (heapspace + heapused);
    b->size = n;
    b->free = 0;
    b->next = 0;
    if (!heaphead)
        heaphead = b;
    else {
        HeapBlock *t = heaphead;
        while (t->next)
            t = t->next;
        t->next = b;
    }
    heapused += n + sizeof(HeapBlock);
    return b + 1;
}
void *malloc(size_t n)
{
    return rv_malloc(n);
}
void free(void *p)
{
    if (!p)
        return;
    HeapBlock *b = (HeapBlock *) p - 1;
    b->free = 1;
    for (HeapBlock *t = heaphead; t && t->next;) {
        if (t->free && t->next->free &&
            (unsigned char *) (t + 1) + t->size == (unsigned char *) t->next) {
            t->size += sizeof(HeapBlock) + t->next->size;
            t->next = t->next->next;
        } else
            t = t->next;
    }
}
void *calloc(size_t n, size_t sz)
{
    if (sz && n > (size_t) -1 / sz)
        return 0;
    size_t m = n * sz;
    void *p = malloc(m);
    if (p)
        memset(p, 0, m);
    return p;
}
void *realloc(void *p, size_t n)
{
    if (!p)
        return malloc(n);
    if (!n) {
        free(p);
        return 0;
    }
    HeapBlock *b = (HeapBlock *) p - 1;
    if (n <= b->size)
        return p;
    void *q = malloc(n);
    if (!q)
        return 0;
    memcpy(q, p, b->size);
    free(p);
    return q;
}
static void *sh4cc_jump[5];
static int sh4cc_exit_code;
void exit(int code)
{
    sh4cc_exit_code = code;
    __builtin_longjmp(sh4cc_jump, 1);
}

/* Unsupported lowering is a compiler failure, not an infinite emulator
 * loop. Capture newlib abort into the resident EDL return code. */
void abort(void)
{
    sh4cc_exit_code = 134;
    __builtin_longjmp(sh4cc_jump, 1);
}

static int shim_resolve(const char *name, char *out)
{
    typedef int (*fnt)(const char *, char *);
    return API_FN(SH_SIZE, fnt)(name, out);
}
static int shim_file_size(const char *name)
{
    typedef int (*fnt)(const char *);
    return API_FN(SH_SIZE + 1, fnt)(name);
}
void *_sbrk(ptrdiff_t increment)
{
    if (increment < 0 || heapused + (size_t) increment > sizeof heapspace) {
        errno = ENOMEM;
        return (void *) -1;
    }
    void *p = heapspace + heapused;
    heapused = (heapused + (size_t) increment + 7u) & ~7u;
    return p;
}
int _open(const char *path, int flags, int mode)
{
    (void) mode;
    for (int i = 0; i < MAX_OPEN; i++)
        if (!fd[i].used) {
            if (shim_resolve(path, fd[i].path) < 0) {
                errno = ENOENT;
                return -1;
            }
            int sz = shim_file_size(fd[i].path);
            if (sz < 0 && !(flags & O_CREAT)) {
                errno = ENOENT;
                return -1;
            }
            fd[i].size = sz < 0 ? 0 : sz;
            fd[i].position = 0;
            fd[i].flags = flags;
            fd[i].used = 1;
            return i + 3;
        }
    errno = EMFILE;
    return -1;
}
int _close(int fileno)
{
    if (fileno < 3 || fileno >= 3 + MAX_OPEN || !fd[fileno - 3].used) {
        errno = EBADF;
        return -1;
    }
    fd[fileno - 3].used = 0;
    return 0;
}
int _read(int fileno, void *buf, size_t length)
{
    if (fileno < 3 || fileno >= 3 + MAX_OPEN || !fd[fileno - 3].used) {
        errno = EBADF;
        return -1;
    }
    int i = fileno - 3;
    if (fd[i].position >= (unsigned) fd[i].size)
        return 0;
    if (length > (unsigned) fd[i].size - fd[i].position)
        length = (unsigned) fd[i].size - fd[i].position;
    typedef int (*rd)(const char *, unsigned, void *, unsigned);
    int got =
        API_FN(14, rd)(fd[i].path, fd[i].position, buf, (unsigned) length);
    if (got < 0) {
        errno = EIO;
        return -1;
    }
    fd[i].position += (unsigned) got;
    return got;
}
int _write(int fileno, const void *buf, size_t length)
{
    if (fileno <= 2) {
        typedef int (*wr)(const void *, unsigned);
        return API_FN(29, wr)(buf, (unsigned) length);
    }
    if (fileno < 3 || fileno >= 3 + MAX_OPEN || !fd[fileno - 3].used) {
        errno = EBADF;
        return -1;
    }
    int i = fileno - 3;
    typedef int (*wr)(const char *, unsigned, const void *, unsigned, unsigned);
    unsigned flags =
        (fd[i].flags & O_CREAT ? 1u : 0u) | (fd[i].flags & O_TRUNC ? 2u : 0u);
    int got = API_FN(34, wr)(fd[i].path, fd[i].position, buf, (unsigned) length,
                             flags);
    if (got < 0) {
        errno = EIO;
        return -1;
    }
    fd[i].position += (unsigned) got;
    fd[i].flags &= ~(O_TRUNC | O_CREAT);
    if (fd[i].position > (unsigned) fd[i].size)
        fd[i].size = fd[i].position;
    return got;
}
off_t _lseek(int fileno, off_t pos, int how)
{
    if (fileno < 3 || fileno >= 3 + MAX_OPEN || !fd[fileno - 3].used) {
        errno = EBADF;
        return -1;
    }
    int i = fileno - 3;
    long next = (how == SEEK_SET   ? 0
                 : how == SEEK_CUR ? (long) fd[i].position
                                   : (long) fd[i].size) +
                (long) pos;
    if (next < 0) {
        errno = EINVAL;
        return -1;
    }
    fd[i].position = (unsigned) next;
    return (off_t) next;
}
int _fstat(int fileno, struct stat *st)
{
    if (!st)
        return -1;
    memset(st, 0, sizeof *st);
    st->st_mode = S_IFCHR;
    if (fileno >= 3 && fileno < 3 + MAX_OPEN && fd[fileno - 3].used) {
        st->st_mode = S_IFREG;
        st->st_size = fd[fileno - 3].size;
    }
    return 0;
}
int _isatty(int fd)
{
    return fd >= 0 && fd <= 2;
}
int _getpid(void)
{
    return 1;
}
int _kill(int pid, int sig)
{
    (void) pid;
    (void) sig;
    errno = EINVAL;
    return -1;
}
void _exit(int status)
{
    sh4cc_exit_code = status;
    __builtin_longjmp(sh4cc_jump, 1);
}
int _stat(const char *p, struct stat *st)
{
    char name[256];
    if (shim_resolve(p, name) < 0)
        return -1;
    int size = shim_file_size(name);
    if (size < 0)
        return -1;
    memset(st, 0, sizeof *st);
    st->st_mode = S_IFREG;
    st->st_size = size;
    return 0;
}
int _unlink(const char *p)
{
    (void) p;
    errno = ENOSYS;
    return -1;
}
int edl_main(const uint32_t *api)
{
    shl = api;
    if (api[23] != 0x53484c31u)
        return 2;
    if (__builtin_setjmp(sh4cc_jump))
        return sh4cc_exit_code;
    /* Real SHL1 argv: argv[0] is Toybox, argv[1] this command. */
    int n = (int) api[26];
    char **source_argv = (char **) (uintptr_t) api[27];
    if (n < 4 || n > 6 || !source_argv)
        return 2;
    int flag = 0, sh4_output = 0, from = 2;
    for (; from < n - 2; from++) {
        if (!strcmp(source_argv[from], "-O0"))
            flag = 1;
        else if (!strcmp(source_argv[from], "--sh4-out"))
            sh4_output = 1;
        else
            return 2;
    }
    if (!source_argv[from] || !source_argv[from + 1])
        return 2;
    static char program[] = "shecc-rv";
    static char libcflag[] = "--no-libc";
    static char noopt[] = "--no-opt";
    static char sh4flag[] = "--sh4-out";
    static char outputflag[] = "-o";
    char *a[8];
    int k = 0;
    a[k++] = program;
    a[k++] = libcflag;
    if (flag)
        a[k++] = noopt;
    if (sh4_output)
        a[k++] = sh4flag;
    a[k++] = outputflag;
    a[k++] = source_argv[from + 1];
    a[k++] = source_argv[from];
    a[k] = 0;
    return shecc_rv32_main(k, a);
}
int _chmod(const char *path, mode_t mode)
{
    (void) path;
    (void) mode;
    return 0;
}
void __fini(void) {}
int chmod(const char *p, mode_t mode)
{
    (void) p;
    (void) mode;
    return 0;
}
void _fini(void) {}
