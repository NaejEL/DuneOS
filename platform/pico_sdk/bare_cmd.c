#include "bare_cmd.h"

static int same(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static bare_cmd_t parse(char *line)
{
    char *p = line;
    while (*p == ' ')
        p++;
    char *end = p;
    while (*end)
        end++;
    while (end > p && end[-1] == ' ')
        *--end = '\0';
    if (!*p)
        return BARE_CMD_NONE;
    if (same(p, "log"))
        return BARE_CMD_LOG;
    if (same(p, "bootsel"))
        return BARE_CMD_BOOTSEL;
    if (same(p, "help") || same(p, "?"))
        return BARE_CMD_HELP;
    if (same(p, "fault") || same(p, "fault bad"))
        return BARE_CMD_FAULT_BAD_ADDRESS;
    if (same(p, "fault illegal"))
        return BARE_CMD_FAULT_ILLEGAL;
    if (same(p, "fault hang"))
        return BARE_CMD_FAULT_HANG;
    if (same(p, "fault irqstack"))
        return BARE_CMD_FAULT_IRQSTACK;
    return BARE_CMD_UNKNOWN;
}

bare_cmd_t bare_cmd_feed(bare_cmd_state_t *st, char c)
{
    if (c == '\r' || c == '\n') {
        bare_cmd_t result = BARE_CMD_NONE;
        if (st->overflow)
            result = BARE_CMD_UNKNOWN;
        else if (st->len) {
            st->line[st->len] = '\0';
            result = parse(st->line);
        }
        st->len = 0;
        st->overflow = 0;
        return result;
    }
    if (c == 0x7f || c == '\b') {
        if (st->len)
            st->len--;
        return BARE_CMD_NONE;
    }
    if (st->len + 1 < BARE_CMD_LINE_MAX)
        st->line[st->len++] = c;
    else
        st->overflow = 1;
    return BARE_CMD_NONE;
}

const char *bare_cmd_help(void)
{
    return "commands: log | bootsel | fault [bad|illegal|hang|irqstack] | help\r\n";
}
