/* POSIX has the SEEK_ constants here too; PicoLibc keeps them in <stdio.h> and <unistd.h>. */
#include_next <fcntl.h>

#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif
