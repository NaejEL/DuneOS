#pragma once

#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* read() for a followed file: one that got shorter than what was already read is read again from the top. */
static inline ssize_t tail_follow_read(int fd, char *buf, size_t n)
{
    ssize_t r = read(fd, buf, n);
    if (r > 0) return r;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size >= lseek(fd, 0, SEEK_CUR)) return r;
    if (lseek(fd, 0, SEEK_SET) < 0) return -1;
    return read(fd, buf, n);
}
