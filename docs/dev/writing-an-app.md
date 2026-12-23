# Writing an app

A DuneOS app is a C program compiled into an ET_REL ELF object (`.dap`),
described by a `duneos.yaml` manifest, built and deployed with the `dbt` tool.
`dbt build` strips the linked object of what the loader never reads (`.xt.prop`, `.xt.lit`,
`.xtensa.info`, `.comment`, the relocation entries it never applies and unreferenced local symbols), so `dbt info` shows the shipped
footprint. This page walks through it using `apps/user/hello_world` as the worked example.
It is the hands-on tutorial; for the reference on what the SDK gives you —
every libdune module and the higher-level `sdk/` libraries — see
[The SDK](the-sdk.md).

## The smallest app

`apps/user/hello_world/hello_world.c`:

```c
#include <unistd.h>
#include <string.h>

extern void duneos_exit(int code);

void app_main(void)
{
    const char msg[] = "Hello from DuneOS!\r\n";
    write(STDOUT_FILENO, msg, strlen(msg));
    duneos_exit(0);
}
```

The entry point is `app_main(void)`. The app writes to `STDOUT_FILENO` — which
the VFS routes to whatever the launching context connected (the shell's output
when the shell starts the app) — and ends with `duneos_exit()`.

Its manifest, `apps/user/hello_world/duneos.yaml`:

```yaml
name: hello_world
version: "0.1.0"
required_abi_version: 1
permissions: 0
```

This app needs no permissions and declares `required_abi_version: 1` because it
uses only `write()` and `duneos_exit()`. Most real apps link `libdune.a` and
declare `required_abi_version: 3` or higher (the typed dispatch table — see
[The ABI](abi.md)).

## The manifest

`duneos.yaml` is parsed by `tools/dbt/manifest.py` and compiled into the
`.duneos_manifest` ELF section as JSON. The recognised fields:

| Field | Meaning |
| --- | --- |
| `name` | app name (required) |
| `version` | version string (required) |
| `required_abi_version` | minimum kernel ABI the app needs (required) |
| `permissions` | permission bitmask — the OR of the `DUNEOS_PERM_*` bits from `abi.h` |
| `stack_size` | app task stack in bytes; `0` → default |
| `heap_size` | per-app heap pool in bytes; `0` → no pool of its own: a shell child shares the fixed captured pool when it is free and the kernel heap otherwise (see [How the shell runs your app](#how-the-shell-runs-your-app)) |
| `wdt_timeout_ms` | software watchdog timeout; `0` → disabled |
| `icon` | builtin icon name (e.g. `app`, `gear`) or a path to an RGB565 asset |
| `category` | launcher category: one of `radio`, `nfc`, `wifi`, `tools`, `games`, `utilities`, `system` |
| `launchable` | `false` marks a boot asset or the launcher itself as not a menu entry |
| `requires` | what the app needs from the board (psram, min_heap, keyboard, capability tokens) — [ADR 045] |
| `opens` | file extensions this app handles, for file-type association — [ADR 026] |
| `capabilities` | capability tokens that pull in the matching SDK libraries |
| `sources` | extra source files to compile in (SDK libs, via `$SDK`/`$ROOT`) |
| `data` | files installed under `share/<app>/`, in flash or on the SD — [Shipping data with your app](#shipping-data-with-your-app) |

A richer manifest, from `apps/user/snake/duneos.yaml`:

```yaml
name: snake
version: "0.1.0"
required_abi_version: 1
icon: snake
permissions: 869          # GPIO | SPI | FS_READ | FS_WRITE | INPUT | FB
heap_size: 8192
capabilities:
  - display
sources:
  - $SDK/input/libinput.c
  - $SDK/display/gfx.c
  - $SDK/ui/ui.c
  - $SDK/game/libgame.c
category: games
```

Here `heap_size: 8192` puts the app in **spawned mode** (its own task and heap
pool), and the `sources` list compiles in the SDK libraries the app uses.

## Shipping data with your app

An app that reads files at run time (scenarios, a web page, a table) declares them in `data:` and
looks them up by name, rather than hard-coding a path on the card:

```yaml
data:
  - { src: scenarios }                       # share/<app>/<files of the directory>
  - { src: $SDK/net/www/page.html, dst: www } # share/<app>/www/page.html
```

**Where it lands.** Everything goes to `share/<app>/`. `dbt` puts it where the profile puts the app:
in the sysbin image as `/share/<app>/` for an app in `apps_flash` (the only place on a board with no
card), on the SD as `/sd/share/<app>/` for an app in `apps_sd`. A profile can send a flash app's data
to the card with `data_on_sd: [<app>]`, for data the app can run without. `dbt deploy` of one app
writes its data to the card.

**Finding a file.** The SD is searched first, then flash, so a file on the card overrides the shipped
one:

```c
#include <duneos/libdune.h>

char path[96];
if (DUNEOS_SHARE_PATH("page.html", path, sizeof(path)) == 0)
    serve(path);                       /* /sd/share/<app>/page.html or /share/<app>/page.html */

char dir[48];
for (int i = 0; DUNEOS_SHARE_DIR(i, dir, sizeof(dir)) == 0; i++)
    list(dir);                         /* the SD directory first, then the flash one */
```

`DUNEOS_SHARE_PATH` and `DUNEOS_SHARE_DIR` pass your own manifest name, which `dbt build` defines for
your sources. `duneos_share_path(app, file, out, outsz)` and `duneos_share_dir(app, index, out, outsz)`
take the name explicitly. They return `0`, `-ENOENT` when neither place has it, `-EINVAL` for a bad
name, and `-ENAMETOOLONG` when `out` is too small, and they leave `out` empty on an error. An absent
card is not an error: the lookup falls through to flash. They allocate nothing, so they are safe in
any run mode. The app needs **FS_READ** (`permissions` bit 32).

**What belongs there.** A file read or served in chunks, never a table compiled into the binary: an
app's read-only data is resident RAM for as long as it runs. A test fails a tracked C source under
`apps/` or `sdk/` that embeds a string over 2048 bytes, an initializer of over 1024 values, a
non-source `#include` or `.incbin`.

**Rules.** Names are case-sensitive in flash and not on the card: keep them lowercase and never
depend on case. A shipped file on the card is replaced when its app is redeployed; put your own
files under a new name. The names `icons`, `wallpapers` and `themes.bin` are reserved under
`share/`.

**Room in the sysbin.** Data in `apps_flash` costs blocks of the image, and `dbt system size` counts
them and prints each app's data and where it goes. A board that needs more room sets
`sysbin_size_kb` in its `board.yaml` (a multiple of 4, at least 1024), re-runs bspgen and reflashes
the partition table once; the user data partition shrinks and keeps at least 1 MiB.

## Starting another app

An app starts one with `posix_spawn` (a path) or `posix_spawnp` (a name searched
in `/bin`, `/sd/bin`, `/sd/apps`) and reaps it with `waitpid`. The child gets its
own task, stack and permissions; `posix_spawn_file_actions_*` point its fd 0, 1 or
2 at a file or at a descriptor you hold, and nothing else about the table
changes. See [Processes](the-sdk.md#processes-libdune_spawn) for the limits.

```c
char *argv[] = { "ls", "/", NULL };
pid_t pid; int st;
if (posix_spawnp(&pid, "ls", NULL, NULL, argv, environ) == 0 &&
    waitpid(pid, &st, 0) == pid && WIFEXITED(st))
    use(WEXITSTATUS(st));
```

## Linking: `libdune.a` and the SDK

Apps link against `libdune.a`, which provides the POSIX-ish C surface
(`libdune_fs`, `libdune_mem`, `libdune_thread`, `libdune_time`, `libdune_sys`,
`libdune_ptr`) by calling through the injected ABI dispatch table. On top of
that, the libraries under `sdk/` provide higher-level helpers — `sdk/display`
(the `gfx` drawing API, including the streaming mode), `sdk/input` (input
intents), `sdk/ui`, `sdk/game`, `sdk/net`, `sdk/sensor`, and more. An app pulls
these in through its `capabilities` and `sources` lists. `dbt build` compiles
and links `libdune.a` for you — you never name it. [The SDK](the-sdk.md) is the
reference for each libdune module and every `sdk/` library, with the header to
include for each.

Everything your app imports that neither it nor `libdune.a` defines must be in
the kernel's export table (`symbols.c`; see [the ABI](abi.md#the-symbol-table))
or be a pure libc function the build links into the app itself (see
[Pure libc in the app](abi.md#pure-libc-in-the-app)).
An app that imports a name the kernel does not export is refused twice: `dbt
build` fails after the link, naming each missing symbol, and the loader refuses
the image at load time (`-ENOENT`, one `unresolved symbol` line per name in
klog) instead of loading it with the call sites pointing at address 0. The same
holds for an import whose permission bit your `duneos.yaml` `permissions` lacks
(for example `socket` without NET): `dbt build` fails naming the bit, and the
loader refuses with `-EACCES`. Use an exported function, or rewrite the call
(`fopen` is not exported: use `open`).

## The POSIX subset

Apps get a POSIX subset, not a full libc runtime: file I/O (`open`, `read`,
`write`, `close`, `opendir`), memory (`malloc`/`free`), threads (`pthread_*`,
**spawned mode only**), and time. A few functions are special:

- `nanosleep` is not in ESP-IDF's libc (PicoLibc) — DuneOS implements it as
  `duneos_nanosleep()` on top of `usleep()`.
- `dup`/`dup2` cannot have their address taken safely in PicoLibc, so they are
  wrapped as `duneos_dup`/`duneos_dup2`.
- `getenv`/`setenv` work on an environment the app owns and a child inherits;
  `signal`/`sigaction` handlers run at a safe point and never cancel a stop
  (see [The SDK](the-sdk.md#environment-and-signals-libdune_env-libdune_signal)).

The generated [POSIX conformance](posix-conformance.md) page lists, interface by
interface, what an app can call today.

See [The SDK](the-sdk.md#the-libdune-modules) for the full module breakdown and
the permission gotchas (for example, a bin app that reads its arguments needs
`FS_READ`).

## Sockets

An app that opens sockets declares the `NET` permission and `requires: {wifi:
true}`, and includes the standard header names: `<sys/socket.h>`,
`<netinet/in.h>`, `<netinet/tcp.h>`, `<arpa/inet.h>`, `<netdb.h>` and
`<sys/uio.h>`. `<duneos/socket.h>`, which they include, keeps working.

```c
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
```

- The network stack starts with WiFi: call `duneos_wifi_init()` (or let
  `wifi_daemon` run). Before that, `socket()` fails with `ENETDOWN` and
  `getaddrinfo()` returns `EAI_FAIL`. Loopback (`127.0.0.1`) needs no
  association.
- A socket is an ordinary fd: `read`, `write`, `close`, `fcntl`, `ioctl`
  (`FIONREAD`, `FIONBIO`), `poll` and `select` work on it, and one `poll` or
  `select` can wait on a device and a socket together.
- A blocking `recv`, `send`, `accept` or `connect` is interruptible. A stop
  request ends the app there, and a signal handler that returns ends the call
  with `EINTR`, within about 50 ms. `SO_RCVTIMEO` and `SO_SNDTIMEO` are
  honoured.
- Buffers passed to `recv`, `recvfrom`, `send` and `sendto` must be the app's
  own memory (stack, `.data`, `.bss`, its heap); anything else fails with
  `EFAULT`.
- Name lookup is lwIP's resolver: IPv4 only, numeric service names only
  (`"80"`, not `"http"`), DNS servers from the DHCP lease, no hosts or services
  file. A lookup blocks until the servers answer or give up. `gai_strerror()`
  names the `EAI_*` codes. A list the app never frees is released when it ends.

## Access point

An app can open a WiFi network of its own and serve pages on it with the SDK's
`httpd`. Declare the `NET` permission and `requires: {wifi: true}`, include
`<duneos/wifi.h>`, and use four calls:

- `duneos_wifi_ap_start(ssid, psk, channel, flags)` opens the network,
  `duneos_wifi_ap_stop()` closes it, `duneos_wifi_ap_status()` reports it and
  `duneos_wifi_ap_clients()` lists the stations (up to 4).
- The network is 192.168.4.1/24; a DHCP server leases 192.168.4.2 to .9. It
  offers no router and no DNS server, and never becomes the default route, so a
  station connection keeps working beside it.
- One app owns the access point at a time (`-EBUSY` for the next one), and the
  kernel stops it when that app ends.
- A network without a passphrase must be asked for: pass `DUNEOS_WIFI_AP_OPEN`
  with a `NULL` passphrase. A passphrase of 8 to 63 characters gives WPA2.
- Never take the passphrase from the command line, which a shell echoes and
  `ps` prints. Read it from a file with `psk_file_read()` from
  `$SDK/net/psk_file.c` (list it in `sources:` and declare `FS_READ`).
- On a board whose WiFi runs on a companion chip (the hosted radio) there is no
  access point mode: `duneos_wifi_ap_start()` returns `-ENOTSUP`, while stop,
  status and clients succeed and report no access point.

See [Access point and HTTP server](../../sdk/net/README.md) for the details and the
HTTP server.

## How the shell runs your app

The shell starts your app as a foreground child in its own task
([ADR 059](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/059-shell-spawn-and-wait.md)):
threads are allowed and your stack is the one `dbt build` computes. With no `heap_size` your
`malloc` is served by one fixed pool (8 KiB, 32 KiB on PSRAM boards) when it is free, reclaimed when
you exit, and by the kernel heap otherwise, so free what you allocate; declare a `heap_size` for a
pool of your own. A pipeline runs its stages together, each reading the previous one's output from
`/dev/shellpipe` (the shell appends that path as your last argument; a `<` file arrives as
`DUNEOS_STDIN_MARK` plus the path), so read your input as a stream. `duneos_bin_args()` takes
that argument off `argv`, opens it on a descriptor of its own and returns the shorter `argc`: `bin_args.h` makes
`STDIN_FILENO` name that descriptor (fd 0 is global to every task and is never replaced), so a bin
reads `STDIN_FILENO` when it has no file operand and never sees the pipe path. Ctrl-C on a serial console, or `kill <name>` from another shell, stops you. The full rationale is in
[Kernel / userspace boundary](kernel-userspace-boundary.md#captured-vs-spawned-apps).

A background app (a line ending in `&`) gets its arguments through `/tmp/.exec_args`, which is one
shared file: read them as soon as you start, because a command typed right afterwards can overwrite
them.

## Document your app

Write a `README.md` in the folder that holds your `duneos.yaml`. It is your app's page in the wiki's
[Apps and commands](../apps/index.md), and nothing else is asked of you: no field in the manifest,
no header in the page.

- Start with `# name`, then a paragraph whose first sentence says what the app is for. That
  sentence is your line in the catalogue.
- Put an example before the options.
- Use plain Markdown that reads the same on GitHub: no `!!!` boxes or tabs (write
  `> **Warning:** text`), and relative links to files of the repository.
- The group is the `category` your manifest already declares for the launcher, or "Other". A folder
  under `apps/system/bin/` is a command.

The page never enters the `.dap` or the flash image. An app with no README is simply not listed.

## Build and deploy with `dbt`

From the app's directory:

```bash
# Scaffold a new app elsewhere:
python tools/dbt.py new my_app

# Build the app in the current directory → my_app.dap
python tools/dbt.py build

# Inspect the built ELF (sections, symbols, relocations, manifest):
python tools/dbt.py info

# Copy the built app onto an SD card mount point:
python tools/dbt.py deploy /path/to/sd
```

`dbt build` produces the `.dap`; `dbt deploy` copies it (and any `data:` files)
to the SD card. See [Build and flash](build-and-flash.md) for building the whole
system image and flashing the kernel.

### What the link keeps

On Xtensa boards `dbt build` compiles every function and every data object into a
section of its own, then links from `app_main`: a function or variable that nothing the
app calls can reach is dropped, including the unused parts of libdune and of the SDK
libraries the app pulls in. What is left is merged back into one code, one read-only,
one data and one zero-initialised section. So an app pays RAM only for what it uses, and
an unused helper costs nothing. Two things are kept whatever the code does: the manifest
and the libdune API pointer. RISC-V apps are linked as before, with no collection.

[ADR 045]: https://github.com/NaejEL/DuneOS/blob/main/docs/adr/045-manifest-requires.md
[ADR 026]: https://github.com/NaejEL/DuneOS/blob/main/docs/adr/026-file-type-associations.md
