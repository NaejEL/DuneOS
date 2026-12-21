#include "free_netmem.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

static const char *const k_step_names[NETMEM_STEP_COUNT] = {
    [NETMEM_STEP_DRIVER_INIT]      = "driver init",
    [NETMEM_STEP_LWIP_START]       = "lwip start",
    [NETMEM_STEP_STA_ATTACH]       = "attach",
    [NETMEM_STEP_STA_ASSOCIATED]   = "associated",
    [NETMEM_STEP_AP_LINK_UP]       = "link up",
    [NETMEM_STEP_AP_ADDRESSED]     = "addressed",
    [NETMEM_STEP_AP_DOWN]          = "down",
    [NETMEM_STEP_STA_DISCONNECTED] = "disconnected",
    [NETMEM_STEP_DRIVER_DEINIT]    = "driver deinit",
    [NETMEM_STEP_STA_DETACH]       = "detach",
};

const char *free_netmem_step_name(unsigned step)
{
    return step < NETMEM_STEP_COUNT ? k_step_names[step] : "?";
}

int free_netmem_load(const char *path, netmem_record_t *rec)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    int n = (int)read(fd, rec, sizeof(*rec));
    close(fd);
    return n == (int)sizeof(*rec) && free_netmem_valid(rec);
}

int free_netmem_valid(const netmem_record_t *r)
{
    return r->magic == NETMEM_MAGIC && r->count <= NETMEM_ENTRIES;
}

int free_netmem_line(char *out, size_t n, const netmem_entry_t *e)
{
    char ifname[NETMEM_IFNAME_MAX + 1];
    unsigned i = 0;
    for (; i < NETMEM_IFNAME_MAX && e->ifname[i]; i++) ifname[i] = e->ifname[i];
    ifname[i] = '\0';

    long delta = (long)((int64_t)e->free_after - (int64_t)e->free_before);
    return snprintf(out, n, "  %-6s %-13s free %6u -> %6u  (%+ld)  largest %6u\r\n",
                    ifname[0] ? ifname : "-", free_netmem_step_name(e->step),
                    (unsigned)e->free_before, (unsigned)e->free_after, delta,
                    (unsigned)e->largest_after);
}

int free_netmem_sockets_line(char *out, size_t n, const netmem_record_t *r)
{
    return snprintf(out, n, "sockets open %u peak %u\r\n",
                    (unsigned)r->sockets_open, (unsigned)r->sockets_peak);
}
