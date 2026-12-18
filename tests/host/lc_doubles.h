#pragma once

/*
 * The system calls apps/user/launcher_core makes (lc_sys.h), standing in for the
 * card, the manifest reader and tmpfs when the core is built for the host with
 * -DLC_HOST_DOUBLES. test_launcher_core.c defines them.
 */

#include <dirent.h>
#include <fcntl.h>
#include <stddef.h>

#include "duneos/appmeta.h"

int            lcd_open(const char *path, int flags, ...);
long           lcd_read(int fd, void *buf, size_t n);
long           lcd_write(int fd, const void *buf, size_t n);
int            lcd_close(int fd);
DIR           *lcd_opendir(const char *path);
struct dirent *lcd_readdir(DIR *d);
int            lcd_closedir(DIR *d);
int            lcd_appmeta_read(const char *path, appmeta_t *out);

#define lc_open         lcd_open
#define lc_read         lcd_read
#define lc_write        lcd_write
#define lc_close        lcd_close
#define lc_opendir      lcd_opendir
#define lc_readdir      lcd_readdir
#define lc_closedir     lcd_closedir
#define lc_appmeta_read lcd_appmeta_read
