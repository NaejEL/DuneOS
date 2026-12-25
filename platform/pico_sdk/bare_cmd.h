#pragma once
#include <stddef.h>

#define BARE_CMD_LINE_MAX 48

typedef enum {
    BARE_CMD_NONE,
    BARE_CMD_LOG,
    BARE_CMD_BOOTSEL,
    BARE_CMD_FAULT_BAD_ADDRESS,
    BARE_CMD_FAULT_ILLEGAL,
    BARE_CMD_FAULT_HANG,
    BARE_CMD_FAULT_IRQSTACK,
    BARE_CMD_HELP,
    BARE_CMD_UNKNOWN,
} bare_cmd_t;

typedef struct {
    char line[BARE_CMD_LINE_MAX];
    size_t len;
    int overflow;
} bare_cmd_state_t;

/* Feeds one received byte; returns the command when a line ends, BARE_CMD_NONE until then. */
bare_cmd_t bare_cmd_feed(bare_cmd_state_t *st, char c);
const char *bare_cmd_help(void);
