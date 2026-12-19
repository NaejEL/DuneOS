#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../harness/psx.h"

#define PATH_CHARS 160
#define NAMES      4

static int make_file(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    ssize_t n = write(fd, text, strlen(text));
    close(fd);
    return n == (ssize_t)strlen(text) ? 0 : -1;
}

static int file_ops_under(const char *base, const char *leaf)
{
    char path[PATH_CHARS], renamed[PATH_CHARS], buf[32];
    struct stat st;
    psx_path(path, sizeof(path), base, leaf);
    psx_path(renamed, sizeof(renamed), base, "posixts_renamed");
    unlink(path);
    unlink(renamed);

    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    PSX_REQUIRE(fd >= 0);
    PSX_CHECK(write(fd, "hello world", 11) == 11);
    PSX_CHECK(lseek(fd, 0, SEEK_SET) == 0);
    memset(buf, 0, sizeof(buf));
    PSX_CHECK(read(fd, buf, 5) == 5 && memcmp(buf, "hello", 5) == 0);
    PSX_CHECK(lseek(fd, 1, SEEK_CUR) == 6);
    PSX_CHECK(read(fd, buf, sizeof(buf)) == 5 && memcmp(buf, "world", 5) == 0);
    PSX_CHECK(read(fd, buf, sizeof(buf)) == 0);
    PSX_CHECK(lseek(fd, -5, SEEK_END) == 6);
    PSX_CHECK(lseek(fd, 0, SEEK_END) == 11);
    PSX_CHECK(fstat(fd, &st) == 0 && st.st_size == 11 && S_ISREG(st.st_mode));
    PSX_CHECK(close(fd) == 0);
    PSX_CHECK(stat(path, &st) == 0 && st.st_size == 11 && S_ISREG(st.st_mode));

    PSX_CHECK(rename(path, renamed) == 0);
    errno = 0;
    PSX_CHECK(stat(path, &st) == -1 && errno == ENOENT);
    PSX_CHECK(stat(renamed, &st) == 0 && st.st_size == 11);
    PSX_CHECK(unlink(renamed) == 0);
    errno = 0;
    PSX_CHECK(stat(renamed, &st) == -1 && errno == ENOENT);
    errno = 0;
    PSX_CHECK(unlink(renamed) == -1 && errno == ENOENT);
    return PSX_PASS;
}

PSX_CASE(fs_tmp_file, "open,close,read,write,lseek,fstat,stat,rename,unlink")
{
    return file_ops_under(psx_tmp(), "posixts_file");
}

PSX_CASE(fs_sd_file, "open,close,read,write,lseek,fstat,stat,rename,unlink,mkdir")
{
    const char *sd = psx_sd();
    mkdir(sd, 0755);
    return file_ops_under(sd, "posixts_file");
}

PSX_CASE(fs_open_flags, "open,close,read,write,unlink,stat")
{
    char path[PATH_CHARS], buf[32];
    struct stat st;
    psx_path(path, sizeof(path), psx_tmp(), "posixts_flags");
    unlink(path);
    errno = 0;
    PSX_CHECK(open(path, O_RDONLY) == -1 && errno == ENOENT);
    PSX_REQUIRE(make_file(path, "abc") == 0);
    errno = 0;
    PSX_CHECK(open(path, O_WRONLY | O_CREAT | O_EXCL, 0644) == -1 && errno == EEXIST);

    int fd = open(path, O_WRONLY | O_APPEND);
    PSX_REQUIRE(fd >= 0);
    PSX_CHECK(write(fd, "def", 3) == 3);
    close(fd);
    PSX_CHECK(stat(path, &st) == 0 && st.st_size == 6);

    fd = open(path, O_RDONLY);
    PSX_REQUIRE(fd >= 0);
    memset(buf, 0, sizeof(buf));
    PSX_CHECK(read(fd, buf, sizeof(buf)) == 6 && memcmp(buf, "abcdef", 6) == 0);
    close(fd);

    fd = open(path, O_WRONLY | O_TRUNC);
    PSX_REQUIRE(fd >= 0);
    close(fd);
    PSX_CHECK(stat(path, &st) == 0 && st.st_size == 0);
    PSX_CHECK(unlink(path) == 0);
    errno = 0;
    PSX_CHECK(close(-1) == -1 && errno == EBADF);
    return PSX_PASS;
}

PSX_CASE(fs_rename_replace, "rename,open,read,unlink,stat")
{
    char a[PATH_CHARS], b[PATH_CHARS], buf[8];
    psx_path(a, sizeof(a), psx_tmp(), "posixts_ra");
    psx_path(b, sizeof(b), psx_tmp(), "posixts_rb");
    PSX_REQUIRE(make_file(a, "new") == 0);
    PSX_REQUIRE(make_file(b, "old!") == 0);
    PSX_CHECK(rename(a, b) == 0);
    int fd = open(b, O_RDONLY);
    PSX_REQUIRE(fd >= 0);
    memset(buf, 0, sizeof(buf));
    PSX_CHECK(read(fd, buf, sizeof(buf)) == 3 && memcmp(buf, "new", 3) == 0);
    close(fd);
    struct stat st;
    errno = 0;
    PSX_CHECK(stat(a, &st) == -1 && errno == ENOENT);
    errno = 0;
    PSX_CHECK(rename(a, b) == -1 && errno == ENOENT);
    unlink(b);
    return PSX_PASS;
}

PSX_CASE(fs_directory, "mkdir,opendir,readdir,closedir,rmdir,stat,open,unlink")
{
    char dir[PATH_CHARS], file[PATH_CHARS];
    static const char *const names[NAMES] = { "one", "two", "three", "four" };
    struct stat st;
    mkdir(psx_sd(), 0755);
    psx_path(dir, sizeof(dir), psx_sd(), "dir");
    rmdir(dir);
    PSX_CHECK(mkdir(dir, 0755) == 0);
    errno = 0;
    PSX_CHECK(mkdir(dir, 0755) == -1 && errno == EEXIST);
    PSX_CHECK(stat(dir, &st) == 0 && S_ISDIR(st.st_mode));

    for (int i = 0; i < NAMES; i++) {
        psx_path(file, sizeof(file), dir, names[i]);
        PSX_REQUIRE(make_file(file, "x") == 0);
    }
    DIR *d = opendir(dir);
    PSX_REQUIRE(d != NULL);
    int seen = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        for (int i = 0; i < NAMES; i++)
            if (strcasecmp(e->d_name, names[i]) == 0) seen |= 1 << i;
    }
    PSX_CHECK(closedir(d) == 0);
    PSX_CHECK(seen == (1 << NAMES) - 1);

    PSX_CHECK(rmdir(dir) == -1);
    for (int i = 0; i < NAMES; i++) {
        psx_path(file, sizeof(file), dir, names[i]);
        PSX_CHECK(unlink(file) == 0);
    }
    PSX_CHECK(rmdir(dir) == 0);
    errno = 0;
    PSX_CHECK(stat(dir, &st) == -1 && errno == ENOENT);
    errno = 0;
    PSX_CHECK(opendir(dir) == NULL && errno == ENOENT);
    return PSX_PASS;
}

PSX_CASE(fs_cleanup, "rmdir")
{
    char sd[PATH_CHARS];
    strncpy(sd, psx_sd(), sizeof(sd) - 1);
    sd[sizeof(sd) - 1] = '\0';
    rmdir(sd);
    struct stat st;
    PSX_CHECK(stat(sd, &st) == -1);
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_fs_tmp_file,       &psx_d_fs_sd_file,   &psx_d_fs_open_flags,
    &psx_d_fs_rename_replace, &psx_d_fs_directory, &psx_d_fs_cleanup,
};

PSX_MAIN("posixts_fs", s_cases)
