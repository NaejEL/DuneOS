#pragma once

/*
 * lsblk's pure half: the options, what it reads and the table, so the host suite runs the shipped
 * code (tests/host/test_lsblk_cli.c). Names, columns and layout are util-linux's.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LSBLK_USAGE     "usage: lsblk [-bfn] [-o COLUMN[,COLUMN...]] [DEVICE]"
#define LSBLK_EXIT_FAIL  1
#define LSBLK_EXIT_NODEV 32

typedef struct {
    /* The text of a small file into buf, NUL-terminated: its length, or -1. */
    int  (*read)(void *ctx, const char *path, char *buf, size_t n);
    /* The idx-th name in a directory: 1, or 0 past the last one. */
    int  (*entry)(void *ctx, const char *dir, int idx, char *name, size_t n);
    /* Bytes of the file system mounted at `dir`: 0, or -1. */
    int  (*space)(void *ctx, const char *dir, uint64_t *total, uint64_t *freeb);
    /* The FAT type (0 when unknown) and label of the card. */
    void (*card)(void *ctx, unsigned *fat, char *label, size_t n);
    void (*out)(void *ctx, const char *text);
    void (*err)(void *ctx, const char *msg);
    void *ctx;
} lsblk_env_t;

/* The exit status. */
int lsblk_run(const lsblk_env_t *e, int argc, char **argv);
