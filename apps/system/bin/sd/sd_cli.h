#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <duneos/sd_ioctl.h>

/*
 * SDTOOL-01: the part of `sd` that needs neither the kernel nor libdune, so the host
 * suite runs the shipped code (tests/host/test_sd_cli.c): argument parsing, the text
 * for every errno SDCTL can produce, and the rendering of an sdctl_info_t.
 */

#define SD_EXIT_OK     0
#define SD_EXIT_FAIL   1   /* the operation was refused or failed */
#define SD_EXIT_USAGE  1   /* bad arguments, or format without --yes; 1 like every command but grep and test */

typedef enum {
    SD_CMD_USAGE,        /* print the usage, exit 2                       */
    SD_CMD_INFO,
    SD_CMD_EJECT,
    SD_CMD_REMOUNT,
    SD_CMD_CHECK,
    SD_CMD_FORMAT,       /* confirmed: call SDCTL_FORMAT                  */
    SD_CMD_FORMAT_DRY,   /* no --yes: print the plan, exit 2              */
} sd_cmd_t;

typedef enum {
    SD_OP_OPEN,          /* open("/dev/sdctl")                            */
    SD_OP_INFO,
    SD_OP_EJECT,
    SD_OP_REMOUNT,
    SD_OP_FORMAT,
    SD_OP_CHECK,
} sd_op_t;

typedef struct {
    sd_cmd_t cmd;
    char     label[SDCTL_LABEL_MAX];
    bool     has_label;
} sd_args_t;

/* argv[0] is the command name. Returns SD_EXIT_OK when `out->cmd` is to be run, else
 * the exit status to stop with (SD_EXIT_USAGE), in which case out->cmd is
 * SD_CMD_USAGE or SD_CMD_FORMAT_DRY. */
int sd_cli_parse(int argc, char **argv, sd_args_t *out);

extern const char SD_CLI_USAGE[];

/* A sentence for `err` (a positive errno) from `op`. `info` is the last
 * SDCTL_GET_INFO answer, or NULL when there is none. Always returns `buf`. */
const char *sd_cli_message(sd_op_t op, int err, const sdctl_info_t *info,
                           char *buf, size_t cap);

const char *sd_cli_state_text(uint8_t state);

/* Multi-line text for `sd info`. Returns `buf`. */
const char *sd_cli_render_info(const sdctl_info_t *info, char *buf, size_t cap);

/* What `format` would erase, ending with the --yes line. Returns `buf`. */
const char *sd_cli_render_plan(const sdctl_info_t *info, const sd_args_t *args,
                               char *buf, size_t cap);
