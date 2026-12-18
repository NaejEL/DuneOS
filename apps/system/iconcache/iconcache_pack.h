#pragma once

/*
 * iconcache_pack — the writer of the icon pack (<duneos/icon_pack.h>), over plain
 * POSIX so tests/host runs it on a directory of the host (test_icon_pack_writer.c)
 * with a write that fails on demand.
 *
 * A pack is never edited. It is rebuilt whole into icons.pack.tmp, checked, then
 * put in the place of icons.pack: unlink, rename (FAT's rename refuses an existing
 * destination). A power loss in between leaves a complete .tmp that icp_recover()
 * promotes at the next start, or a partial one it deletes; icons.pack is never a
 * truncated file.
 */

#include <stddef.h>
#include <sys/types.h>

/* write(2), replaceable by a test. */
typedef ssize_t (*icp_write_fn)(int fd, const void *buf, size_t n);

/* Rebuilds `dir`/icons.pack (dir = .../<theme>/<size>) from, in this order of
 * precedence, its valid pack, then every `<name>.dr` of `dir` of the right size
 * and format that the pack lacks. The .dr files stay. 0, or -errno with the old
 * pack untouched (or, from the moment the old one is unlinked, a complete .tmp
 * for icp_recover()). `wr` NULL = write(2). */
int icp_rebuild(const char *dir, int size, icp_write_fn wr);

/* A leftover icons.pack.tmp: promoted when it is a whole pack and icons.pack is
 * not, deleted otherwise. */
void icp_recover(const char *dir, int size);
