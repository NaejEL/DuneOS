/*
 * system.c — what PicoLibc and the chip's ROM take from the system: errno per task, the allocator, the file calls, the
 * three console streams, random bytes. ESP-IDF starts it with the three functions at the end, in their order.
 */
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio-bufio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_libc_start.h"
#include "esp_private/startup_internal.h"
#include "esp_random.h"
#include "rom/libc_stubs.h"
#include "sdkconfig.h"

/* One per task: the scheduler gives each a copy of the image's thread variables. ESP-IDF's linker script wants this
 * one first, in a section of this name. */
static __thread int s_errno __attribute__((section(".tdata.errno"))) = 0;

int *__errno(void) { return &s_errno; }

/* ----- the allocator: DMA and PSRAM thresholds are the heap's business ----- */

void *heap_caps_malloc_default(size_t size);
void *heap_caps_realloc_default(void *p, size_t size);
void *heap_caps_aligned_alloc_default(size_t align, size_t size);
void  heap_caps_free(void *p);

void *malloc(size_t n)              { return heap_caps_malloc_default(n); }
void *realloc(void *p, size_t n)    { return heap_caps_realloc_default(p, n); }
void  free(void *p)                 { heap_caps_free(p); }
void *memalign(size_t align, size_t n)      { return heap_caps_aligned_alloc_default(align, n); }
void *aligned_alloc(size_t align, size_t n) { return heap_caps_aligned_alloc_default(align, n); }

__attribute__((optimize("no-tree-loop-distribute-patterns"))) void *calloc(size_t count, size_t size)
{
    size_t n;
    if (__builtin_mul_overflow(count, size, &n)) return NULL;
    void *p = heap_caps_malloc_default(n);
    if (p) memset(p, 0, n);
    return p;
}

int posix_memalign(void **out, size_t align, size_t n)
{
    void *p = n ? heap_caps_aligned_alloc_default(align, n) : NULL;
    if (n && !p) return ENOMEM;
    *out = p;
    return 0;
}

/* ----- files: the names the kernel's file system takes over at the link (vfs_posix.c) ----- */

struct _reent;
int     _open_r(struct _reent *r, const char *path, int flags, int mode);
int     _close_r(struct _reent *r, int fd);
ssize_t _read_r(struct _reent *r, int fd, void *buf, size_t n);
ssize_t _write_r(struct _reent *r, int fd, const void *buf, size_t n);
off_t   _lseek_r(struct _reent *r, int fd, off_t off, int whence);
int     _fstat_r(struct _reent *r, int fd, struct stat *st);
int     _stat_r(struct _reent *r, const char *path, struct stat *st);
int     _fcntl_r(struct _reent *r, int fd, int cmd, int arg);
int     _unlink_r(struct _reent *r, const char *path);
int     _rename_r(struct _reent *r, const char *from, const char *to);

int open(const char *path, int flags, ...)
{
    va_list ap;
    va_start(ap, flags);
    int mode = flags & O_CREAT ? va_arg(ap, int) : 0;
    va_end(ap);
    return _open_r(NULL, path, flags, mode);
}

int fcntl(int fd, int cmd, ...)
{
    va_list ap;
    va_start(ap, cmd);
    int arg = va_arg(ap, int);
    va_end(ap);
    return _fcntl_r(NULL, fd, cmd, arg);
}

int     close(int fd)                             { return _close_r(NULL, fd); }
ssize_t read(int fd, void *buf, size_t n)         { return _read_r(NULL, fd, buf, n); }
ssize_t write(int fd, const void *buf, size_t n)  { return _write_r(NULL, fd, buf, n); }
off_t   lseek(int fd, off_t off, int whence)      { return _lseek_r(NULL, fd, off, whence); }
int     fstat(int fd, struct stat *st)            { return _fstat_r(NULL, fd, st); }
int     stat(const char *restrict path, struct stat *restrict st) { return _stat_r(NULL, path, st); }
int     unlink(const char *path)                  { return _unlink_r(NULL, path); }
int     rename(const char *from, const char *to)  { return _rename_r(NULL, from, to); }

int isatty(int fd)
{
    struct stat st;
    return _fstat_r(NULL, fd, &st) == 0 && S_ISCHR(st.st_mode);
}

void _exit(int status)
{
    (void)status;
    abort();
}

/* ----- random bytes ----- */

ssize_t getrandom(void *buf, size_t n, unsigned int flags)
{
    (void)flags;
    if (!buf) {
        errno = EFAULT;
        return -1;
    }
    esp_fill_random(buf, n);
    return (ssize_t)n;
}

int getentropy(void *buf, size_t n)
{
    if (n > 256) {
        errno = EIO;
        return -1;
    }
    return getrandom(buf, n, 0) < 0 ? -1 : 0;
}

/* ----- stdin, stdout, stderr: the console. A line at a time; the two outputs are one stream ----- */

static char                s_in_buf[1], s_out_buf[BUFSIZ];
static struct __file_bufio s_in  = FDEV_SETUP_BUFIO(0, s_in_buf, sizeof(s_in_buf), read, write, lseek, close, __SRD, 0);
static struct __file_bufio s_out = FDEV_SETUP_BUFIO(1, s_out_buf, sizeof(s_out_buf), read, write, lseek, close, __SWR,
                                                    __BLBF);

FILE *stdin  = &s_in.xfile.cfile.file;
FILE *stdout = &s_out.xfile.cfile.file;
FILE *stderr = &s_out.xfile.cfile.file;

/* ----- the start ----- */

/* The ROM's own C functions call the system through a table of pointers. The images use none that does: a call through
 * it is a mistake and stops the chip, except a failed assert of the ROM's code, which says where. */
void esp_libc_init(void)
{
    static struct syscall_stub_table s_rom;
    void (**call)(void) = (void (**)(void))&s_rom;
    for (size_t i = 0; i < sizeof(s_rom) / sizeof(*call); i++) call[i] = abort;
#if !CONFIG_IDF_TARGET_ESP32
    s_rom.__assert_func = __assert_func;
#endif
    s_rom._printf_float = NULL;
    s_rom._scanf_float  = NULL;
#if CONFIG_IDF_TARGET_ESP32
    syscall_table_ptr_pro = syscall_table_ptr_app = &s_rom;
#else
    syscall_table_ptr = &s_rom;
#endif
}

/* Descriptors 0, 1 and 2, so that no file opened later is one of them. */
void esp_libc_init_global_stdio(void)
{
    static const char device[] = "/dev/console";
    if (open(device, O_RDONLY) != 0 || open(device, O_WRONLY) != 1 || open(device, O_WRONLY) != 2) abort();
}

ESP_SYSTEM_INIT_FN(init_libc, CORE, BIT(0), 102)
{
    esp_libc_init();
    return ESP_OK;
}

ESP_SYSTEM_INIT_FN(init_libc_time, CORE, BIT(0), 106)
{
    esp_libc_time_init();
    return ESP_OK;
}

ESP_SYSTEM_INIT_FN(init_libc_stdio, CORE, BIT(0), 120)
{
    esp_libc_init_global_stdio();
    return ESP_OK;
}

/* The link names it, so that this file and the three above are in the image. */
void esp_libc_start_included(void) {}
