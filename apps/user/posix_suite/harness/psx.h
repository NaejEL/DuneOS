#pragma once

/*
 * The conformance suite's harness. An area app is a table of cases and one
 * PSX_MAIN; the same sources build for a board (a .dap) and for the host
 * (-DPSX_HOST, an oracle that the cases assert POSIX behaviour).
 *
 * Output, one line per case and one per app:
 *   POSIXTS <app> <case> <PASS|FAIL|UNRESOLVED|UNSUPPORTED> <ifaces> [detail]
 *   POSIXTS-END <app> <cases run> <cases not PASS>
 * Run with a case id as the only argument, an app runs that case alone.
 */

#include <locale.h>
#include <stddef.h>
#include <string.h>

enum { PSX_PASS, PSX_FAIL, PSX_UNRESOLVED, PSX_UNSUPPORTED };

typedef int (*psx_fn)(void);

typedef struct {
    const char *id;
    const char *ifaces;
    psx_fn      fn;
    const char *board_only;
} psx_case_t;

#define PSX_CASE(name, ifaces)                                              \
    static int psx_c_##name(void);                                          \
    static const psx_case_t psx_d_##name = { #name, ifaces, psx_c_##name, NULL }; \
    static int psx_c_##name(void)

#define PSX_CASE_BOARD(name, ifaces, why)                                   \
    static int psx_c_##name(void);                                          \
    static const psx_case_t psx_d_##name = { #name, ifaces, psx_c_##name, why }; \
    static int psx_c_##name(void)

#define PSX_CHECK(cond)   do { if (!(cond)) return psx_fail_at(__LINE__, #cond); } while (0)
#define PSX_REQUIRE(cond) do { if (!(cond)) return psx_unresolved_at(__LINE__, #cond); } while (0)
#define PSX_NOSYS(rc)     do { if (psx_nosys((long)(rc))) return psx_unsupported_at("ENOSYS"); } while (0)

int  psx_fail_at(int line, const char *expr);
int  psx_unresolved_at(int line, const char *expr);
int  psx_unsupported_at(const char *why);
int  psx_nosys(long rc);

/* The scratch areas: RAM (/tmp) and the card. */
const char *psx_tmp(void);
const char *psx_sd(void);
void        psx_path(char *out, size_t n, const char *base, const char *name);

void psx_sleep_ms(long ms);
long psx_now_ms(void);
int  psx_wait_flag(volatile int *flag, int want, long limit_ms);
void psx_net_up(void);
void psx_thread_block_signals(void);
locale_t psx_locale(void);
/* Whether the app may set the wall clock; a host user usually may not. */
int psx_clock_settable(void);

/* The child entry of an app that has no child mode. */
static inline int psx_no_child(const char *mode) { (void)mode; return 2; }

int psx_run(const char *app, const psx_case_t *const *cases, int n, int argc, char **argv);

#ifdef PSX_HOST
#define PSX_MAIN(app, table) PSX_MAIN_CHILD(app, table, psx_no_child)
#define PSX_MAIN_CHILD(app, table, child)                                   \
    int psx_area_main(int argc, char **argv)                                \
    {                                                                       \
        if (argc >= 3 && strcmp(argv[1], "child") == 0) return child(argv[2]); \
        return psx_run(app, table, (int)(sizeof(table) / sizeof((table)[0])), argc, argv); \
    }
#else
#include <stdio.h>
#include <duneos/bin_args.h>
extern void duneos_exit(int code) __attribute__((noreturn));
#define PSX_ARGV_MAX 4
#define PSX_MAIN(app, table) PSX_MAIN_CHILD(app, table, psx_no_child)
#define PSX_MAIN_CHILD(app, table, child)                                   \
    void app_main(void)                                                     \
    {                                                                       \
        char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];                                \
        char *argv[PSX_ARGV_MAX];                                           \
        char *cwd;                                                          \
        int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, PSX_ARGV_MAX); \
        if (argc >= 3 && strcmp(argv[1], "child") == 0) duneos_exit(child(argv[2])); \
        duneos_exit(psx_run(app, table, (int)(sizeof(table) / sizeof((table)[0])), argc, argv)); \
    }
#endif
