/*
 * sh_rights.h — what sh may open on its own authority (ADR 047 addendum).
 *
 * sh holds every permission bit so that a redirection run for a local shell
 * (`for ... do echo $i > /sys/... done`) behaves as the shell's own. A mask is not
 * transitive, so under any other parent — telnetd's session, an app — sh would hand
 * that authority out. It therefore applies the mask it had before (FS_READ|FS_WRITE)
 * to the paths it opens itself unless its parent is one of the local shells.
 * Fail-closed: no parent, an unreadable name or any other name restricts it.
 */
#pragma once

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/abi.h>
#include <duneos/fs_perm.h>

#define SH_RESTRICTED_PERMS (DUNEOS_PERM_FS_READ | DUNEOS_PERM_FS_WRITE)

static int s_sh_local;

static int sh_parent_is_local_shell(void)
{
    static const char *const local[] = { "usb_shell", "uart_shell", "jtag_shell", "g_shell" };
    int ppid = getppid();
    if (ppid <= 1) return 0;
    char path[32];
    snprintf(path, sizeof(path), "/proc/%d/status", ppid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    char buf[48];
    int  n = (int)read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n < 6 || strncmp(buf, "Name:\t", 6) != 0) return 0;
    buf[n] = '\0';
    char *nl = strchr(buf, '\n');
    if (nl) *nl = '\0';
    for (unsigned i = 0; i < sizeof(local) / sizeof(local[0]); i++)
        if (strcmp(buf + 6, local[i]) == 0) return 1;
    return 0;
}

static int sh_open_refused(const char *path, int flags)
{
    return !s_sh_local &&
           duneos_fs_perm_check(SH_RESTRICTED_PERMS, DUNEOS_FS_OP_OPEN, path, flags) != 0;
}
