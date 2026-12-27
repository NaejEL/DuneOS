/*
 * ffconf.h — FatFs as DuneOS builds it (third_party/fatfs, unmodified). The names a card carries
 * and the volumes that mount are what ESP-IDF's copy gave: long names, code page 437, no exFAT.
 */
#pragma once

#define FFCONF_DEF       80386   /* the ff.h this was written for */

#define FF_FS_READONLY   0
#define FF_FS_MINIMIZE   0
#define FF_USE_FIND      0
#define FF_USE_MKFS      1
#define FF_USE_FASTSEEK  0
#define FF_USE_EXPAND    0
#define FF_USE_CHMOD     0
#define FF_USE_LABEL     0
#define FF_USE_FORWARD   0
#define FF_USE_STRFUNC   0
#define FF_PRINT_LLI     0
#define FF_PRINT_FLOAT   0
#define FF_STRF_ENCODE   3

#define FF_CODE_PAGE     437
#define FF_USE_LFN       3       /* working buffer from ff_memalloc() */
#define FF_MAX_LFN       255
#define FF_LFN_UNICODE   0       /* paths are in the code page */
#define FF_LFN_BUF       255
#define FF_SFN_BUF       12
#define FF_FS_RPATH      0
#define FF_PATH_DEPTH    10

#define FF_VOLUMES       2       /* the mounted card, and one being formatted */
#define FF_STR_VOLUME_ID 0
#define FF_MULTI_PARTITION 0     /* a drive is its card's first FAT volume */
#define FF_MIN_SS        512
#define FF_MAX_SS        512     /* what a card's sector is, whatever its medium (sd_slot.h) */
#define FF_LBA64         0
#define FF_MIN_GPT       0x10000000
#define FF_USE_TRIM      0       /* a medium has no erase */

#define FF_FS_TINY       0       /* a sector buffer in every open file */
#define FF_FS_EXFAT      0
#define FF_FS_NORTC      0
#define FF_NORTC_MON     1
#define FF_NORTC_MDAY    1
#define FF_NORTC_YEAR    2025
#define FF_FS_CRTIME     0
#define FF_FS_NOFSINFO   0
#define FF_FS_LOCK       0
#define FF_FS_REENTRANT  1
#define FF_FS_TIMEOUT    10000   /* ms, fat_port.c */
