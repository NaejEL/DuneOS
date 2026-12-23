#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../harness/psx.h"

#define PATH_CHARS 160

PSX_CASE(fdio_dup, "dup,dup2,close,open,read,write,lseek")
{
    char path[PATH_CHARS], buf[8];
    psx_path(path, sizeof(path), psx_tmp(), "posixts_dup");
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    PSX_REQUIRE(fd >= 0);
    PSX_CHECK(write(fd, "abcdef", 6) == 6);
    PSX_CHECK(lseek(fd, 0, SEEK_SET) == 0);
    int copy = dup(fd);
    PSX_REQUIRE(copy >= 0 && copy != fd);
    PSX_CHECK(read(fd, buf, 2) == 2);
    memset(buf, 0, sizeof(buf));
    PSX_CHECK(read(copy, buf, 2) == 2 && memcmp(buf, "cd", 2) == 0);
    int moved = dup2(fd, copy);
    PSX_CHECK(moved == copy);
    PSX_CHECK(lseek(copy, 0, SEEK_CUR) == 4);
    PSX_CHECK(close(copy) == 0);
    PSX_CHECK(read(fd, buf, 2) == 2 && memcmp(buf, "ef", 2) == 0);
    PSX_CHECK(dup2(fd, fd) == fd);
    errno = 0;
    PSX_CHECK(dup(-1) == -1 && errno == EBADF);
    errno = 0;
    PSX_CHECK(dup2(-1, 9) == -1 && errno == EBADF);
    errno = 0;
    PSX_CHECK(dup2(-1, fd) == -1 && errno == EBADF);
    PSX_CHECK(lseek(fd, 0, SEEK_SET) == 0);
    PSX_CHECK(read(fd, buf, 2) == 2 && memcmp(buf, "ab", 2) == 0);
    close(fd);
    unlink(path);
    return PSX_PASS;
}

PSX_CASE(fdio_fcntl, "fcntl,open,close")
{
    int fd = open("/dev/null", O_RDWR);
    PSX_REQUIRE(fd >= 0);
    int fl = fcntl(fd, F_GETFD);
    PSX_CHECK(fl >= 0 && (fl & FD_CLOEXEC) == 0);
    PSX_CHECK(fcntl(fd, F_SETFD, FD_CLOEXEC) == 0);
    PSX_CHECK((fcntl(fd, F_GETFD) & FD_CLOEXEC) != 0);
    int status = fcntl(fd, F_GETFL);
    PSX_CHECK(status >= 0 && (status & O_ACCMODE) == O_RDWR);
    PSX_CHECK(fcntl(fd, F_SETFL, status | O_NONBLOCK) == 0);
    PSX_CHECK((fcntl(fd, F_GETFL) & O_NONBLOCK) != 0);
    int copy = fcntl(fd, F_DUPFD, 10);
    PSX_CHECK(copy >= 10);
    if (copy >= 0) close(copy);
    errno = 0;
    PSX_CHECK(fcntl(-1, F_GETFD) == -1 && errno == EBADF);
    close(fd);
    return PSX_PASS;
}

PSX_CASE(fdio_null_zero, "open,read,write,close")
{
    char buf[16];
    int fd = open("/dev/null", O_RDWR);
    PSX_REQUIRE(fd >= 0);
    PSX_CHECK(write(fd, "discarded", 9) == 9);
    PSX_CHECK(read(fd, buf, sizeof(buf)) == 0);
    close(fd);
    fd = open("/dev/zero", O_RDONLY);
    PSX_REQUIRE(fd >= 0);
    memset(buf, 0x5a, sizeof(buf));
    PSX_CHECK(read(fd, buf, sizeof(buf)) == (ssize_t)sizeof(buf));
    for (size_t i = 0; i < sizeof(buf); i++) PSX_CHECK(buf[i] == 0);
    close(fd);
    return PSX_PASS;
}

PSX_CASE(fdio_poll_dev, "poll,open,close")
{
    int out = open("/dev/null", O_WRONLY);
    int in = open("/dev/zero", O_RDONLY);
    PSX_REQUIRE(out >= 0 && in >= 0);
    struct pollfd p[2] = { { .fd = out, .events = POLLOUT }, { .fd = in, .events = POLLIN } };
    PSX_CHECK(poll(p, 2, 1000) == 2);
    PSX_CHECK((p[0].revents & POLLOUT) && (p[1].revents & POLLIN));
    long t0 = psx_now_ms();
    PSX_CHECK(poll(NULL, 0, 80) == 0);
    long took = psx_now_ms() - t0;
    PSX_CHECK(took >= 60 && took < 1500);
    close(out);
    close(in);
    return PSX_PASS;
}

PSX_CASE(fdio_select_dev, "select,open,close")
{
    int out = open("/dev/null", O_WRONLY);
    int in = open("/dev/zero", O_RDONLY);
    PSX_REQUIRE(out >= 0 && in >= 0);
    fd_set rs, ws;
    FD_ZERO(&rs);
    FD_ZERO(&ws);
    FD_SET(in, &rs);
    FD_SET(out, &ws);
    int top = (in > out ? in : out) + 1;
    struct timeval tv = { 1, 0 };
    PSX_CHECK(select(top, &rs, &ws, NULL, &tv) == 2);
    PSX_CHECK(FD_ISSET(in, &rs) && FD_ISSET(out, &ws));
    struct timeval wait = { 0, 80000 };
    long t0 = psx_now_ms();
    PSX_CHECK(select(0, NULL, NULL, NULL, &wait) == 0);
    long took = psx_now_ms() - t0;
    PSX_CHECK(took >= 60 && took < 1500);
    close(out);
    close(in);
    return PSX_PASS;
}

PSX_CASE(fdio_poll_tmp, "poll,select,open,write,close,unlink")
{
    char path[PATH_CHARS];
    psx_path(path, sizeof(path), psx_tmp(), "posixts_poll");
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    PSX_REQUIRE(fd >= 0);
    PSX_CHECK(write(fd, "x", 1) == 1);
    PSX_CHECK(lseek(fd, 0, SEEK_SET) == 0);
    struct pollfd p = { .fd = fd, .events = POLLIN | POLLOUT };
    PSX_CHECK(poll(&p, 1, 1000) == 1);
    PSX_CHECK((p.revents & POLLIN) && (p.revents & POLLOUT));
    fd_set rs;
    FD_ZERO(&rs);
    FD_SET(fd, &rs);
    struct timeval tv = { 1, 0 };
    PSX_CHECK(select(fd + 1, &rs, NULL, NULL, &tv) == 1 && FD_ISSET(fd, &rs));
    close(fd);
    unlink(path);
    return PSX_PASS;
}

PSX_CASE(fdio_bad_fd, "read,write,close,lseek,poll")
{
    char c = 0;
    errno = 0;
    PSX_CHECK(read(-1, &c, 1) == -1 && errno == EBADF);
    errno = 0;
    PSX_CHECK(write(-1, &c, 1) == -1 && errno == EBADF);
    errno = 0;
    PSX_CHECK(lseek(-1, 0, SEEK_SET) == -1 && errno == EBADF);
    struct pollfd p = { .fd = -1, .events = POLLIN };
    PSX_CHECK(poll(&p, 1, 0) == 0);
    PSX_CHECK(p.revents == 0);
    int fd = open("/dev/null", O_RDONLY);
    PSX_REQUIRE(fd >= 0);
    PSX_CHECK(close(fd) == 0);
    errno = 0;
    PSX_CHECK(close(fd) == -1 && errno == EBADF);
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_fdio_dup,       &psx_d_fdio_fcntl,       &psx_d_fdio_null_zero,
    &psx_d_fdio_poll_dev,  &psx_d_fdio_select_dev,  &psx_d_fdio_poll_tmp,
    &psx_d_fdio_bad_fd,
};

PSX_MAIN("posixts_fdio", s_cases)
