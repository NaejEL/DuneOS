#pragma once

/*
 * The subset of dnsmasq.conf that DuneOS reads, and the apply step of the dnsmasq
 * daemon. Both are pure: every file, ioctl and clock goes through dm_env_t, so the host
 * suite (tests/host/test_dnsmasq.c) runs them over fakes. Addresses are kept as the
 * kernel stores them (first octet in the low byte).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DM_IFNAME_MAX   16
#define DM_FILE_MAX     1024
#define DM_PATH_DATA    "/data/dnsmasq/dnsmasq.conf"
#define DM_PATH_ETC     "/etc/dnsmasq.conf"
#define DM_STATE_PATH   "/run/dnsmasq"

typedef struct {
    char     iface[DM_IFNAME_MAX];
    bool     has_listen;
    uint32_t listen;
    bool     has_range;
    uint32_t first, last;
    bool     has_netmask;
    uint32_t netmask;
    bool     router;          /* offer the interface as the default router */
    bool     router_addr_set;
    uint32_t router_addr;
} dm_conf_t;

typedef struct {
    int      method;          /* DUNEOS_IF_METHOD_* */
    uint32_t addr, mask;      /* 0 when unset */
} dm_iface_t;

typedef struct {
    void *ctx;
    /* 0 and *out filled when the interface is registered, -ENODEV when not. */
    int  (*iface)(void *ctx, const char *name, dm_iface_t *out);
    /* 1 when ifupdown applied the interface (it is in /run/network/ifstate), 0 when not: the
     * kernel's built-in access-point addressing is a static address as well. */
    int  (*configured)(void *ctx, const char *name);
    int  (*dhcp_start)(void *ctx, const char *name, uint32_t first, uint32_t last, bool router);
    int  (*dhcp_stop)(void *ctx, const char *name);
    /* Length read (buf is NUL-terminated by the callee) or -errno. */
    int  (*read_file)(void *ctx, const char *path, char *buf, size_t cap);
    /* Replaces the state file's content. */
    void (*publish)(void *ctx, const char *text, size_t len);
    void (*say)(void *ctx, const char *line);
} dm_env_t;

/* 0, -EINVAL for a bad dotted quad. */
int dm_parse_ip(const char *s, uint32_t *out);

/* Parses a whole file into *c. Each refusal is said as "dnsmasq: unsupported option
 * '<key>' (line <n>)", "dnsmasq: invalid value for '<key>' (line <n>)" or, for the
 * required interface, "dnsmasq: missing option 'interface'". Returns the number of
 * refusals; the file applies only when it is 0. */
int dm_parse(const char *text, dm_conf_t *c, const dm_env_t *env);

typedef enum { DM_WAITING = 0, DM_APPLIED, DM_ERROR } dm_state_t;

typedef struct {
    dm_conf_t   conf;
    bool        loaded;
    bool        running;
    uint32_t    run_addr, run_mask;
    dm_state_t  state;
    int         err;
    char        path[64];     /* -C argument, or "" */
    char        last[256];
    size_t      last_len;
} dm_t;

void dm_init(dm_t *d, const char *path_arg);

/* Reads the file (the argument, else /data, else /etc). 0 with the configuration kept,
 * -errno otherwise: state=error, and a running server stays as it was. */
int dm_load(dm_t *d, const dm_env_t *env);

/* One evaluation of the interface: starts the server when it has a static address,
 * stops it when the address moved. Issues nothing when nothing changed. */
void dm_poll(dm_t *d, const dm_env_t *env);

/* Re-reads the file; a changed configuration stops a running server, then polls. */
void dm_reload(dm_t *d, const dm_env_t *env);

/* Republishes the state file (STATUS), even when unchanged if force. */
void dm_publish(dm_t *d, const dm_env_t *env, bool force);

/* One turn of the daemon: a request ("RELOAD", "STATUS") or NULL when none came. Every turn
 * evaluates the interface, so requests never hold that off. */
void dm_turn(dm_t *d, const dm_env_t *env, const char *request);

/* --test: 0 with "dnsmasq: syntax check OK." said, or 1 with the error said. No ioctl. */
int dm_check(dm_t *d, const dm_env_t *env);
