# SPEC — TELNET-LOGIN-01: `telnetd` asks for a login before any shell

Status: APPROVED (owner, 2026-12-24)
Blocking questions: none
Files scope: apps/system/telnetd/**, apps/system/bin/login/**, apps/system/bin/passwd/**, apps/system/shell_core/shell_cmds.c, apps/system/shell_core/shell_core.c, apps/system/shell_core/shell_tty.h, CLAUDE.md, project/legacy-audit.md, lib/auth/**, profiles/cardputer-net/**, profiles/cardputer-full/profile.yaml, profiles/t-embed-full/profile.yaml, profiles/groups/cli-core.yaml, tests/host/**, tests/board/**, tools/dbt/tests/**, docs/**, apps/system/**/README.md, CHANGELOG.md, ROADMAP.md, project/roadmap/board-runs-pending.md, mkdocs.yml
Depends on: SHELL-RUN-01 (spawn by name). Another branch (factory/shell-rights) gives the local shells every right; `telnetd` keeps its rights (NET, FS_READ, FS_WRITE).
Delivered when: the verifier approves, CI is green, and `tests/board/telnet-login-01.yaml` plus its PC half have run on the CardPuter. Until then it is a row of `project/roadmap/board-runs-pending.md`.

## Context

Owner decision, 2026-12-24 (study `users-groups`, level a): port 23 gives a full shell with no password. The fix is the smallest one that closes it: one user, `root`, a password, checked before the shell starts, with the file formats of Linux. Users and groups for processes and files (level b) are not part of this spec; they are ROADMAP rows.

Linux counterparts (ADR 083): BusyBox `telnetd` starts `/bin/login` (`-l`), `login`, `passwd`, `/etc/passwd`, `/etc/shadow`, sha512crypt `$6$` with 5000 rounds.

## Scope

1. **`login`** (a bin, `/bin/login`): `login [USER]`. Reads standard input and output, asks `login: ` and `Password: ` (not echoed), checks the hash of `shadow`, exits 0 on success. Three tries, then it exits. A login timeout of 60 s. `-f`, `-h`, `-p` and every other flag are refused by name.
2. **`passwd`** (a bin): `passwd [-d] [USER]`, user `root` only. Asks the new password twice without echo, refuses an empty one and one over 63 bytes, writes `shadow` atomically (temp file, `rename`). From a telnet session it asks the old password first (three tries). `-d` is refused by name: on Linux it deletes the password so that the account opens without one, and here that would put the board back in the state this spec closes.
3. **Files.** `shadow` is `/data/etc/shadow` when it exists, else `/etc/shadow`; `passwd` always writes `/data/etc/shadow` (a flash replaces `/etc`, ADR 080's rule for state that must survive an image update) and `/data/etc/passwd` (`root:x:0:0:root:/:/bin/sh`). Formats as on Linux; hash `$6$` salt (16 characters from `getentropy`) 5000 rounds, readable by `openssl passwd -6`, libxcrypt, musl, BusyBox. No password is shipped by any image.
4. **`telnetd`.**
   - Starts only when `shadow` holds a usable hash; otherwise it prints one line, `telnetd: no password set, run passwd first`, and exits 1. A hash field of `!`, `*` or empty is not usable.
   - For each connection it starts `/bin/login` with standard input, output and error on the socket (`posix_spawn` file actions), waits for it, and starts the shell only on exit status 0.
   - `-l PROG`: `/bin/login` (the default) is accepted; `/bin/sh` is refused by name, because it would remove the login. `-p`, `-F` keep their meaning. `-b ADDR` listens on that IPv4 address only.
5. **Network side.**
   - Three tries per connection, then the connection closes.
   - A growing delay that survives a reconnection: `telnetd` counts the wrong passwords across connections (reset by a success or after 10 minutes with none); from the third, a new connection is told `Try again later` and closed until `2^(n-2)` seconds (capped at 60) after the last failure.
   - A login timeout of 60 s inside `login`, and a kill by `telnetd` after 75 s, so a silent client frees the single slot.
   - The comparison is constant time; an unknown user, a locked one and a wrong password take the same path and the same hash computation and give the same answer.
   - What is typed is never logged and a password is never echoed.
   - Telnet option bytes (IAC), CR LF and CR NUL are handled; a line over its bound is rejected, not truncated.
6. **Memory.** `login` is a separate program loaded only during a login: the 1.4 KB stack of the hash and its 3.8 KB of code exist only while someone logs in, then are freed. `telnetd` idles with a small state (`auth_gate_t`, 8 bytes) and the extra code of the spawn; the figure is measured and reported.
7. **A shell asks for a terminal.** A child cannot read the console of the shell that ran it (fd 0 is the ESP-IDF console, a null device on a board with `console: none`), and the shell reads its own input while a child runs (Ctrl-C), which would steal the characters of a password and replay them as type-ahead. So, for `passwd` only, the shell (a) writes `/tmp/.tty.<shell pid>` (`<in fd> <out fd> <remote>`) before it starts it and removes it after, and (b) does not poll its console while it runs. `telnetd` marks its file remote.
8. **Docs.** Pages for `login`, `passwd`, `telnetd` (telnet sends the password in clear and suits a trusted network only); CHANGELOG entry marked as a change of behaviour; the profiles that ship `telnetd` ship `login` and `passwd`; ROADMAP rows for what comes later.

## Acceptance criteria

1. `sha512crypt` matches `openssl passwd -6 -salt S` for every vector of the host test (empty salt part, 1 and 16 character salts, passwords of 1, 63 bytes, `rounds=1000`).
2. `shadow` lookup finds a user, ignores a prefix or longer name, refuses locked fields, and rewrites a file keeping other users' lines.
3. A wrong password, an unknown user and a locked account take the same code path (one hash computation each) and are all refused.
4. The telnet line reader strips IAC commands and subnegotiations, swallows LF or NUL after CR, handles backspace, and rejects a line over its bound.
5. The failure delay: 0 below three wrong passwords; then 2, 4, 8, ... 60 s; counts survive across calls; reset on success and after 10 quiet minutes; correct across a wrap of the 32-bit clock (fake clock).
6. `telnetd` argument parsing: `-b ADDR` valid and invalid forms, `-l /bin/login` accepted, `-l /bin/sh` refused, the old flags unchanged.
7. `telnetd` with no usable hash refuses to start with the one line above.
8. `passwd` refuses an empty password, a mismatch, an over-long one and `-d`; the write is atomic.
9. `login` and `passwd` build for the CardPuter and the T-Embed; `system check` and `system size` of `cardputer-net` and the other shipped profiles pass against the base.
10. Board (not run here): a telnet client gets a login; a wrong password is refused three times and closed; the right one opens the shell; a silent client is dropped; `passwd` from the telnet shell asks the old password.

## Out of scope

Users and groups for processes and files, `chmod`, `chown`, `umask`, `access`, a rule for the files that hold secrets, authentication for `httpd`, a right for service control, SSH, `stat` mode bits on LittleFS: ROADMAP rows. A password on USB or serial shells.

## Risks

- `F_DUPFD` of a socket fd at spawn (the file actions) is untested on a board; the board script covers it.
- `telnetd` serves one client at a time: a client that keeps connecting and failing holds the slot for the length of its login (at most 60 s) and the delay grows for everyone, the owner included.
