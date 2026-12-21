#pragma once

/*
 * One poll of a followed file. `*pos` is how much of it has been shown. A writer that drops the
 * oldest part by truncating and starting over leaves the file shorter than `*pos`: the next poll
 * then reads from the start, which is the newest data.
 */

#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* Bytes read into buf (0 when nothing is new), or -1. */
static inline ssize_t tail_follow_step(int fd, off_t *pos, char *buf, size_t n)
{
    struct stat st;
    if (fstat(fd, &st) < 0) return -1;
    if (st.st_size < *pos) *pos = 0;
    if (st.st_size == *pos) return 0;
    if (lseek(fd, *pos, SEEK_SET) < 0) return -1;
    ssize_t r = read(fd, buf, n);
    if (r > 0) *pos += r;
    return r < 0 ? -1 : r;
}
