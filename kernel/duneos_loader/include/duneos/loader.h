#pragma once

#include <stdint.h>
#include "duneos/sys_backend.h"
#include "duneos/abi.h"
#include "duneos/shellpipe.h"   /* duneos_shell_sink_fn */

/*
 * DuneOS ELF loader.
 *
 * Apps are ET_REL ELF files dropped in /sd/apps/. There is no separate
 * manifest file on the filesystem — each ELF embeds its own manifest as
 * a JSON string in the DUNEOS_MANIFEST_SECTION ELF section.
 *
 * Typical boot sequence:
 *   1. duneos_loader_scan()  — discover all apps on SD, read their manifests
 *   2. duneos_loader_load()  — load selected ELF into PSRAM, apply relocations
 *   3. duneos_loader_run()   — jump to app_main (blocks until duneos_exit())
 *   4. duneos_loader_unload() — free PSRAM
 */

/* -------------------------------------------------------------------------
 * App discovery
 * ---------------------------------------------------------------------- */

#define DUNEOS_APPS_DIR         "/sd/apps"
#define DUNEOS_AUTOBOOT_FILE    "/sd/autoboot"   /* contains app name, no extension */
#define DUNEOS_MAX_APPS         32

/*
 * Lightweight app descriptor built during scan.
 * The ELF is not loaded into PSRAM at this stage — only the manifest
 * section is read from the file to populate meta.
 */
typedef struct {
    char                  path[272];   /* DUNEOS_APPS_DIR + '/' + NAME_MAX + NUL */
    duneos_app_manifest_t meta;
} duneos_app_info_t;

/*
 * Scan DUNEOS_APPS_DIR for *.elf files.
 * For each file, open it, extract the embedded manifest, and populate
 * an entry in list[]. At most max entries are filled.
 * *found receives the number of valid entries written.
 *
 * Files whose manifest cannot be read (bad ELF, missing section, ABI
 * mismatch) are skipped with a warning log — not a fatal error.
 */
esp_err_t duneos_loader_scan(duneos_app_info_t *list, int max, int *found);

/*
 * Read /sd/autoboot and return the app info for that name, or NULL.
 * Falls back to list[0] if the file is absent or the name is not found.
 */
const duneos_app_info_t *duneos_loader_select(const duneos_app_info_t *list,
                                               int count);

/* -------------------------------------------------------------------------
 * App loading and execution
 * ---------------------------------------------------------------------- */

/* duneos_app_t is declared in duneos/abi.h; defined (struct body) in loader.c */

/* Register loader ops with the supervisor. Call once before supervisor_launch. */
void duneos_loader_init(void);

/*
 * Load an ELF from path into PSRAM and apply relocations.
 * On success *out_app is valid and must be freed with duneos_loader_unload().
 * Returns 0 on success, -errno on failure (ADR 001).
 */
int duneos_loader_load(const char *path, duneos_app_t **out_app);

/* Jump to app_main. Blocks until the app calls duneos_exit().
 * Returns 0 on success, -errno on failure (ADR 001). */
int duneos_loader_run(duneos_app_t *app);

/*
 * Like duneos_loader_run() but captures the app's stdout into a heap buffer.
 * On success, *out_buf points to a NUL-terminated string that the caller must
 * free(), and *out_len receives the byte count (excluding the NUL).
 *
 * fd 1 is bound to /dev/shellpipe on the first captured run and stays there
 * (SHELL-02): a run only points the device at a buffer-collecting sink. The bind
 * opens the device, puts it on fd 1 with the fd table's atomic dup2 (fd 1 is never
 * free, so no other task's open() can take it) and closes the temporary fd; it is
 * redone only when a probe finds the binding replaced (an app did close(1) or dup2
 * over it). A healthy run touches nothing. Whatever held fd 1 at the first run is
 * closed, not restored. Between runs, writes to fd 1 are dropped. Kernel log output
 * goes to the hardware UART, not fd 1, and is unaffected. fds the app opened and left
 * open are closed when the run ends.
 *
 * Captured-mode exit semantics (ADR 016): if the app calls duneos_exit(N)
 * the loader installs a setjmp checkpoint and longjmps back here, so the
 * shell task survives a captured-app exit. Use
 * duneos_loader_get_captured_exit_code() right after this call to read
 * the exit code (0 = clean / app returned without calling duneos_exit;
 * non-zero = value passed to duneos_exit).
 *
 * Returns ESP_FAIL if fd 1 cannot be bound (the device cannot be opened, ENOMEM or
 * EMFILE: the errno is logged once, fd 1 keeps what it had and the next run tries
 * again), ESP_ERR_INVALID_STATE if called recursively from inside a captured app,
 * ESP_ERR_TIMEOUT at once if another task is running a captured app (only one
 * captured run at a time; the call does not wait), ESP_ERR_NOT_ALLOWED if the
 * calling task is not an app slot's task (a pthread, say: only a slot task's
 * deletion releases a run it dies holding), ESP_ERR_NO_MEM if the calling
 * task's free stack is below the guard or the output cannot be buffered.
 * The nested, busy, thread and stack refusals come before fd 1 is touched.
 */
esp_err_t duneos_loader_run_captured(duneos_app_t *app,
                                      char **out_buf, size_t *out_len);

/*
 * Like duneos_loader_run_captured() but streams the app's stdout: every write
 * the app makes is handed to `sink` as it happens, in the caller's task. No
 * /tmp spool, no whole-output buffer — so output is unbounded by heap, which a
 * captured `cat` of a large file needs. Same setjmp/exit semantics (ADR 016);
 * read the exit code with duneos_loader_get_captured_exit_code() afterwards.
 * Same fd 1 contract, same refusals, ESP_ERR_NO_MEM for the stack
 * guard included.
 *
 * `sink` runs while the app holds fd 1, and may re-enter the VFS (e.g. write to
 * the console). Pass the shell's chunk writer + its context.
 */
esp_err_t duneos_loader_run_captured_streamed(duneos_app_t *app,
                                              duneos_shell_sink_fn sink, void *ctx);

/*
 * The exit code of the calling task's last captured run (ADR 016): 0 when the
 * app returned without duneos_exit, else the value it passed. Another task's
 * captured run never changes it (EXIT-01).
 */
int  duneos_loader_get_captured_exit_code(void);

/* Free all PSRAM sections and metadata. */
void duneos_loader_unload(duneos_app_t *app);

/* Return a pointer to the app's parsed manifest (valid until unload). */
const duneos_app_manifest_t *duneos_loader_get_manifest(const duneos_app_t *app);

/* POSIX-04: the address of the app's own `environ` variable, or NULL when the
 * app defines none. */
void *duneos_loader_get_environ(const duneos_app_t *app);

/*
 * Return the base address and size of the app's monolithic data pool
 * (rodata + data + bss).  Valid until duneos_loader_unload().
 * Used by the supervisor for syscall pointer bounds checking.
 */
void duneos_loader_get_data_pool(const duneos_app_t *app,
                                  uintptr_t *base, size_t *size);
