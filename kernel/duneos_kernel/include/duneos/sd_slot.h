#pragma once

/*
 * The board's SD slot, as vfs.c sees it: a medium of 512-byte sectors, whatever carries it. One
 * of two files answers, by the generated board configuration: sd_slot_spi.c (a card on an SPI
 * bus) or sd_slot_sdmmc.c (an SDMMC controller).
 *
 * Every command of a medium runs inside duneos_vfs_sd_enter()/leave() (vfs.h) and inside a
 * liveness section, so a caller only sees a bounded call. 0 or -errno.
 */

#include <stdbool.h>
#include <stdint.h>

typedef struct duneos_sd_medium duneos_sd_medium_t;

struct duneos_sd_medium {
    uint64_t sectors;
    uint32_t sector_size;
    uint32_t khz;
    uint8_t  lines;          /* data lines */
    uint8_t  write_protect;  /* SDCTL_HEALTH_WP_* */
    bool     read_only;      /* every write fails before it reaches the card */
    char     name[8];        /* the product name of the CID */
    int    (*read)  (duneos_sd_medium_t *m, void *buf, uint64_t lba, uint32_t count);
    int    (*write) (duneos_sd_medium_t *m, const void *buf, uint64_t lba, uint32_t count);
    int    (*status)(duneos_sd_medium_t *m);      /* 0: the card answers */
};

/* The bus or the controller. Up when it already was; down gives it back. */
int  duneos_sd_slot_bus_up(void);
void duneos_sd_slot_bus_down(void);

/* Brings the card up; the bus is up. powered_now: this boot is a power-on, the card may not drive
 * its line yet. -ETIMEDOUT when no card answers. */
int  duneos_sd_slot_open(bool powered_now, duneos_sd_medium_t **out);
void duneos_sd_slot_close(duneos_sd_medium_t *m);

/* The last open found an empty slot, on a board where that is no fault to report. */
bool duneos_sd_slot_empty(void);
