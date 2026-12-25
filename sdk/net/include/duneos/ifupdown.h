#pragma once

/*
 * The subset of Debian ifupdown that DuneOS reads: /etc/network/interfaces (overridden
 * by /data/network/interfaces), and the apply step behind the ifup, ifdown and networking
 * programs. The parser and the apply logic are pure: every file and every ioctl goes
 * through the ifu_io_t / ifu_ops_t the caller supplies, so the host suite runs them over
 * fakes (tests/host/test_ifupdown.c).
 *
 * Addresses are held as the kernel stores them: the first octet in the low byte
 * (what inet_addr returns).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IFU_MAX_IFACES   8
#define IFU_NAME_MAX     16
#define IFU_FILE_MAX     1536    /* bytes read from one interfaces file */
#define IFU_DATA_PATH    "/data/network/interfaces"
#define IFU_ETC_PATH     "/etc/network/interfaces"
#define IFU_STATE_PATH   "/run/network/ifstate"

typedef enum { IFU_STATIC = 0, IFU_DHCP, IFU_MANUAL, IFU_LOOPBACK } ifu_method_t;

typedef struct {
    char         name[IFU_NAME_MAX];
    ifu_method_t method;
    bool         autoup;
    bool         hotplug;
    bool         has_addr;
    bool         has_gw;
    bool         has_metric;
    uint32_t     addr;
    uint32_t     mask;
    uint32_t     gw;
    uint32_t     metric;
    int          line;            /* of the iface line */

    bool         declared;        /* an iface line was read (internal to the parser) */
    int          prefix;          /* -1 when the address carried none */
    bool         has_netmask;
    uint32_t     netmask;
    int          line_addr, line_netmask;
} ifu_iface_t;

typedef struct {
    ifu_iface_t iface[IFU_MAX_IFACES];
    int         count;
} ifu_config_t;

/* What the parser needs from its caller. read() returns the length read (the file is
 * NUL-terminated by the caller's buffer) or -errno; say() takes one message line with no
 * newline; prog names the program in each message ("ifup"). */
typedef struct {
    void       *ctx;
    int       (*read)(void *ctx, const char *path, char *buf, size_t cap);
    void      (*say)(void *ctx, const char *text);
    const char *prog;
} ifu_io_t;

/* Strict dotted quad into *out. 0, or -EINVAL. */
int ifu_parse_ip(const char *s, uint32_t *out);

/* The mask of a /prefix (0-32). */
uint32_t ifu_prefix_mask(int prefix);

/* Parses text (one file, a `source` of it read through io->read) into *cfg. Returns the
 * number of refused lines or stanzas, each reported through io->say as
 * "<prog>: unsupported option '<word>' (line <n>)" or "<prog>: invalid value for
 * '<word>' (line <n>)"; the other stanzas still apply. */
int ifu_parse(const char *text, ifu_config_t *cfg, const ifu_io_t *io);

/* Reads the file `path_arg` (or IFU_DATA_PATH, else IFU_ETC_PATH when it is NULL) into
 * *cfg. 0 with the stanzas that parsed, -ENOENT when there is no file, -errno otherwise.
 * *refused gets ifu_parse()'s count. */
int ifu_load(const char *path_arg, ifu_config_t *cfg, const ifu_io_t *io, int *refused);

const ifu_iface_t *ifu_find(const ifu_config_t *cfg, const char *name);

/* ---- apply ---------------------------------------------------------------- */

typedef struct {
    void *ctx;
    /* 1 when the interface is registered, 0 when not. */
    int  (*exists)(void *ctx, const char *name);
    int  (*set_flags)(void *ctx, const char *name, bool up);
    int  (*set_addr)(void *ctx, const char *name, uint32_t addr);
    int  (*set_netmask)(void *ctx, const char *name, uint32_t mask);
    int  (*set_method_dhcp)(void *ctx, const char *name);
    int  (*set_method_static)(void *ctx, const char *name);
    int  (*set_metric)(void *ctx, const char *name, uint32_t metric);
    int  (*add_gateway)(void *ctx, const char *name, uint32_t gw);
    /* Stops a DHCP server on the interface before its address changes under it. */
    int  (*dhcp_stop)(void *ctx, const char *name);
    /* The interface state: Debian's "<if>=<if>" lines. read returns the length or
     * -errno; write replaces the whole file. */
    int  (*state_read)(void *ctx, char *buf, size_t cap);
    int  (*state_write)(void *ctx, const char *buf, size_t len);
    void (*say)(void *ctx, const char *text);   /* diagnostics: stderr */
    void (*out)(void *ctx, const char *text);   /* the -n/-v action lines: stdout */
} ifu_ops_t;

typedef struct {
    bool        dry;       /* -n: print the actions, issue nothing */
    bool        verbose;   /* -v: print each action */
    bool        force;     /* -f: act whatever the state file says */
    const char *prog;      /* "ifup", "ifdown" */
} ifu_opts_t;

/* Configure / deconfigure one interface from its stanza. 0 on success (or nothing to
 * do), 1 when it failed or the interface is not registered; the reason is said. */
int ifu_up(const ifu_iface_t *f, const ifu_ops_t *ops, const ifu_opts_t *o);
int ifu_down(const ifu_iface_t *f, const ifu_ops_t *ops, const ifu_opts_t *o);

/* Whether the state file lists the interface. */
bool ifu_state_has(const ifu_ops_t *ops, const char *name);

/* The same stanza, as far as applying it is concerned. */
bool ifu_same(const ifu_iface_t *a, const ifu_iface_t *b);

/* ---- ifup / ifdown ---------------------------------------------------------- */

/* The whole of ifup (down == false) and ifdown (down == true): flags, file, one
 * ifu_up()/ifu_down() per interface. Returns the exit status: 0, or 1 when anything
 * failed or was refused, a usage error included. */
int ifu_cli(bool down, int argc, char **argv, const ifu_io_t *io, const ifu_ops_t *ops);

/* ---- the networking service ----------------------------------------------------- */

#define IFU_NET_POLL_MS 2000

typedef struct {
    ifu_config_t cfg;
    bool         pending[IFU_MAX_IFACES];
    bool         force[IFU_MAX_IFACES];
    int64_t      last_ms;
    bool         polled;
} ifu_net_t;

/* Every auto or allow-hotplug interface of cfg (loopback excepted) becomes pending. */
void ifu_net_init(ifu_net_t *n, const ifu_config_t *cfg);

/* Applies each pending interface that is registered, at most once per IFU_NET_POLL_MS
 * (the first call always runs). Returns how many are still pending: 0 means the
 * service is done. */
int ifu_net_poll(ifu_net_t *n, int64_t now_ms, const ifu_ops_t *ops, const ifu_opts_t *o);

/* Takes a re-read file: a stanza that is new or differs from the one applied is pending
 * again (and applied over the state file); an unchanged one keeps its status. */
void ifu_net_reload(ifu_net_t *n, const ifu_config_t *cfg);
