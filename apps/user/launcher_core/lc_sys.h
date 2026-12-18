#pragma once

/*
 * The system calls the core makes, under one name each so the host test can
 * stand in for the card, the manifest reader and tmpfs: lc_doubles.h is the
 * test's, on its own include path. Everything else the core calls (dlog and the
 * supervisor) is a plain function the test defines.
 */

#ifdef LC_HOST_DOUBLES
#include "lc_doubles.h"
#else
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

#include "duneos/appmeta.h"

#define lc_open         open
#define lc_read         read
#define lc_write        write
#define lc_close        close
#define lc_opendir      opendir
#define lc_readdir      readdir
#define lc_closedir     closedir
#define lc_appmeta_read appmeta_read
#endif

#include "duneos/dlog.h"
#include "duneos/libdune.h"
