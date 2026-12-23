#pragma once

/*
 * reboot's pure half: its arguments, so the host suite runs the shipped code
 * (tests/host/test_reboot_cli.c).
 *
 * `-d N` waits N seconds first and `-f` is accepted (a reboot here never waits on a
 * service). `download` has no Linux counterpart and stays, for the reason in ADR 083:
 * esptool needs the ROM download mode and a native-USB board has no button for it.
 */

#define REBOOT_EXIT_OK     0
#define REBOOT_EXIT_USAGE  1

#define REBOOT_USAGE "usage: reboot [-d SECONDS] [-f] [download]"

#define REBOOT_DELAY_MAX 3600

typedef struct {
    int download;
    int delay_s;
} reboot_args_t;

/* argv[0] is "reboot". Returns 0, or the offending flag character; `*bad_arg` is the text to
 * quote for a bad delay or operand, NULL for a bad flag. */
int reboot_parse(int argc, char **argv, reboot_args_t *a, const char **bad_arg);
