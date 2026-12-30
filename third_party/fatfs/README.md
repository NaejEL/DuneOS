# FatFs R0.16

The FAT file system by ChaN, https://elm-chan.org/fsw/ff/, licence in `LICENSE.txt` (BSD, one clause).

Unmodified: `ff.c` is the file of `ff16.zip` with its author's own two patches (`ff16p1.diff`,
`ff16p2.diff`, https://elm-chan.org/fsw/ff/patches.html), the other files are those of the archive.
Patch 2 closes CVE-2026-6682, CVE-2026-6683 and CVE-2026-6687: a forged card could crash the system or
worse. Line ends are LF here and CRLF there. There is no upstream repository to point a submodule at.

`dbt deps --check` compares the files with this table.

| File | SHA-256 |
| --- | --- |
| `LICENSE.txt` | `b896e32fb2cdb3fc8b3b6fd854706fca4ac55619fbb6d5eb2429cb05ee338966` |
| `diskio.h` | `2279ac777bc7a8a317b1b44519df8604e4cdd0cd3b1608861eed3c78045d89c6` |
| `ff.c` | `3c30280ffe2d0fb19a5241d9ed9f20a2c3911c2861652ebf6ad57f74fb369250` |
| `ff.h` | `86099100a6ef3c3623dfbeaacb3a2613ff266df76aad1386513042b831c5b733` |
| `ffunicode.c` | `6cd4dc4a664386ebd108e56d367582c35f005fc20381486366b5d77ac58119bd` |

`ff16.zip`: `99f7dc1f7e095356e4a9e3dbe29959090d8b948afe2bbc5441e52fdf4b85449e`.

What is DuneOS's: `ffconf.h`, the disks, the clock, the memory and the locks, in
`kernel/duneos_kernel/src/vfs/fat/`.

To move to another release: replace the files, apply the patches its page lists, update the table, and
run `tests/host/test_vfs_fat.c`.
