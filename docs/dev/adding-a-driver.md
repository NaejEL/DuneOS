# Adding a driver

There are two very different things people mean by "a driver" in DuneOS, and
the right one depends on whether you are touching a shared bus or a chip on it.

## First decide: kernel or userspace?

- If the hardware is a **shared bus or a resource the kernel must arbitrate** —
  the I2C/SPI controllers, GPIO, the framebuffer, UART, input, networking — it
  is a **kernel driver** that registers a `/dev` node.
- If the hardware is a **specific chip sitting on a bus** — a display
  controller, a radio, an I2C/SPI fuel gauge, a GPIO expander — write it as a
  **userspace library** that opens the relevant `/dev` node and speaks the
  chip's protocol. This keeps the kernel small and lets apps carry their own
  drivers. See [ADR 009](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/009-driver-boundary.md)
  for the boundary.

Most new hardware support is a userspace library, not a kernel driver.

## Userspace driver (the common case)

A userspace driver is just app/SDK code. For example, a sensor backend lives at
`sdk/sensor/lib<chip>.c`: it opens `/dev/i2c-0`, reads its device path and
address from the generated `<duneos/board.h>`, and implements an ops struct the
daemon calls. There are no kernel edits — the capability resolver pulls the
library in when a board declares it needs that chip. The displays
(`sdk/display/libst7789.c`) and radios work the same way.

When the same chip is also driven by a kernel driver, the command layer is not
written twice: it lives in a shared pure unit under `lib/<name>/` (ADR 043),
compiled in place by the kernel's CMake and, for apps, named in the
capability's `driver_units`. The ST7789 is the example: `lib/st7789/` holds the
init sequence, window and byte-swap, and both `st7789_hw.c` and `libst7789.c`
send them through their own transport.

## Kernel driver

Kernel drivers **self-register** through a GCC constructor —
there is no central registry to edit and no `#ifdef` chain in `vfs_dev.c`.

!!! warning "Ignore the registration recipe in `dev_driver.h`"
    The header comment block at the top of
    `kernel/duneos_kernel/include/duneos/dev_driver.h` still describes the
    **old** manual model — "Export `drv_mydev_register(void)` … Call
    `drv_mydev_register()` from `duneos_vfs_mount_dev()` in `vfs_dev.c`". That is
    **superseded** by the `DUNEOS_DRIVER_REGISTER()` self-registration described
    below. You still write a `drv_<name>_register()` function, but you do **not**
    call it from `vfs_dev.c` — the macro does. Follow this page, not that stale
    comment, until someone deletes it.

**1. Write the driver.** Create
`kernel/duneos_kernel/src/drivers/<category>/drv_<name>.c`, implement the
`duneos_dev_driver_t` callbacks and a `drv_<name>_register()` function, then add
one line at file scope:

```c
#include "duneos/driver_init.h"

/* ... driver implementation and drv_<name>_register() ... */

DUNEOS_DRIVER_REGISTER(5, drv_<name>_register);
```

`DUNEOS_DRIVER_REGISTER(prio, fn)` (defined in
`kernel/duneos_kernel/include/duneos/driver_init.h`) expands to a
`__attribute__((constructor(101)))` function that records `(prio, fn)` into a
static list. At VFS mount time, `duneos_drivers_run_init()` sorts the list by
priority and calls each registered function. The priority decides ordering, not
the unspecified constructor execution order:

| Priority | For |
| --- | --- |
| `1` | bus controllers (I2C, SPI) — others depend on them |
| `2` | native peripherals (GPIO chip) |
| `5` | standard drivers (null, uart, klog, fb, input, …) |
| `8` | bus consumers (GPIO expanders, I2C sensors) — need bus init first |

**2. Add a Kconfig option.** Add `config DUNEOS_DRV_<NAME>` to
`kernel/duneos_kernel/Kconfig`.

**3. Wire the build.** Add a conditional
`list(APPEND DUNEOS_KERNEL_SRCS ...)` entry in
`kernel/duneos_kernel/CMakeLists.txt`, guarded on that config symbol. An unused
driver is not compiled, so it contributes nothing to the registry.

**4. Enable it for a board.** Add the relevant section to
`boards/<board>/board.yaml` and re-run the board generator (see
[Adding a board](adding-a-board.md)).

**5. Teach bspgen.** Update `tools/duneos-bspgen.py` to emit
`CONFIG_DUNEOS_DRV_<NAME>=y` when the YAML section is present.

!!! warning "The USB drivers are different"
    USB MTP, USB MSC and USB CDC are **not** registered with `DUNEOS_DRIVER_REGISTER`.
    They have a different init phase (`drv_usb_preinit` runs before the VFS
    mounts, from `vfs.c`) and stay manually wired in `vfs_dev.c`. Don't convert
    them to the macro.

## Kernel sections: what a stop never interrupts

A call into the kernel that holds something a task delete would strand (a lock, a file descriptor, a socket, the radio, a buffer a callback still writes) runs in a kernel section. While an app is inside one, a stop waits for the call to return and the app leaves at the next safe point; the kernel never deletes it in the middle. A section that makes no progress for 15 s reboots the board and names the app.

Rules for a driver:

- Every function an app can reach through the export table or the API table is in a section. Wrap the call with `DUNEOS_SECTION(call)` from `duneos/section.h`, or go through the VFS dispatcher, which opens one around each backend call.
- A call that waits for a long time (a read that blocks, a lookup, an association) does not hold its section for the whole wait: wait in slices, or end the wait with `duneos_supervisor_stop_pending()` or `duneos_supervisor_stop_overdue()` (the grace of a stop whose signal a handler took is over), and return `EINTR`. A wait inside a section that looks at only the first leaves a healthy app to the 15 s reboot after a handled signal. A backend whose read and write wait sets `.waits = true`, and the dispatcher then opens no section around them; `/dev` is such a backend. It opens a section around every driver read and write; the wait for readiness of a blocking read comes first and is outside any, so it holds nothing. Every driver read and write is bounded: a call that can last longer than a few seconds goes out in pieces (a serial write), reporting `duneos_supervisor_io_progress()` after each and looking at the stop between two. A transmission the hardware runs on its own (an infrared or sub-GHz frame) is never cut: it is started once and waited for in short slices whose `go_on` is `duneos_tx_go_on` from `duneos/stop_wait.h`, which marks progress and cancels the frame at the hardware when a stop is pending or overdue. A driver whose `read` or `write` waits for a peer, owns nothing meanwhile and cannot end that wait at a stop (the shell pipe) sets `read_waits` or `write_waits` in `duneos_dev_driver_t`, and `/dev` opens no section around that call. Nothing else does: a driver that takes its own lock or writes into the caller's buffer in `read` runs in a section.
- The end of a section is a safe point only for the outermost one. A wrapper that still has bookkeeping after the call (recording a file descriptor, binding a handle) opens its own section around both, so a stop never lands between them.
- Memory a late callback may write belongs to the kernel, not to the caller's stack or heap: the caller can be gone when it fires.
- A new export gets a class in `kernel/duneos_kernel/src/section_classes.txt`; the test fails until it has one.

## Per-fd state: the `priv[]` convention

The devfs never heap-allocates per-open state. Each open file descriptor carries
`DUNEOS_DEV_PRIV_SIZE` (16) bytes in `duneos_devfd_t.priv[]`; a driver casts that
array to its own small struct and stores whatever it needs there — a ring
position, an I2C address, flags. The buffer is zeroed on `open`. Keep it under 16
bytes (enough for the existing drivers; a `size_t` here, a `uint16_t` there); if
you genuinely need more, store a pointer and own the lifetime yourself across
`open`/`close`.

```c
typedef struct { size_t read_pos; } my_priv_t;
_Static_assert(sizeof(my_priv_t) <= DUNEOS_DEV_PRIV_SIZE, "priv too big");

static ssize_t my_read(duneos_devfd_t *fd, void *buf, size_t len) {
    my_priv_t *p = (my_priv_t *)fd->priv;
    /* ... use p->read_pos ... */
}
```

## Event-driven drivers: `select()` / `poll()`

A synchronous device (one whose `read()` never blocks, or always blocks until
done) needs nothing here — leave the `readable` callback `NULL` and the devfs
treats the fd as always-readable. An **event-driven** device — input, a
gpiochip, an IR receiver, anything fed by an ISR or another task — must tell the
devfs when it becomes readable, or a `select()`/`poll()` on it will never wake.

Two pieces wire this up:

**1. A `readable` callback** on your `duneos_dev_driver_t`. It returns whether a
`read()` would complete without blocking — typically "is my ring non-empty?".
It is called from the devfs `start_select` path to catch data that already
arrived before the caller selected:

```c
static bool my_readable(duneos_devfd_t *fd) {
    (void)fd;
    return s_head != s_tail;   /* data queued */
}

static const duneos_dev_driver_t s_drv = {
    .name     = "mydev",
    .read     = my_read,
    .readable = my_readable,
    /* ... */
};
```

**2. A notify call** every time you push data into the queue, so a blocked
selector re-evaluates. Use the plain variant from task context and the `_isr`
variant from an interrupt; the latter reports through `*woken` whether a
higher-priority task must be resumed:

```c
void mydev_push(const my_event_t *ev) {
    /* enqueue ev under your own lock ... */

    if (xPortInIsrContext()) {
        int woken = 0;
        duneos_dev_select_notify_isr(&s_drv, &woken);
        if (woken) portYIELD_FROM_ISR();
        return;
    }
    duneos_dev_select_notify(&s_drv);
}
```

`duneos_dev_select_notify(drv)` finds every open fd that belongs to `drv`, marks
it readable in the native wait queues that watch it and wakes those waiters
(`vfs_wait.h`, ADR 062). It allocates nothing, so the `_isr` form is safe from any
interrupt. It notifies read-readiness only: a device that has a `write` callback
is always reported writable and none is ever exceptional, since writes are
synchronous. `drv_input.c` is the reference
implementation (ring buffer, binary semaphore for blocking `read()`, plus the
select notify for `poll()`); `drv_gpio.c` and `drv_ir.c` follow the same shape.

!!! note "`select` and `poll` for apps"
    Apps may `select()` or `poll()` on `/dev` fds; both wait on the native queues.
    The exported `poll` is a translation onto `select()` (`vfs_poll.c`): it needs
    no permission, takes `POLLIN` from the `readable` callback, and reports
    `POLLOUT` for a device with a `write` callback. Concurrent pollers and
    selectors share eight waiters. A set may not mix a `/dev` fd with a socket
    (`EINVAL`, until S3). A task asked to stop leaves `poll()` at the same safe
    point as `select()`.

## A driver that hands out a second fd

An ioctl that returns a new fd (Linux's GPIO line request, an `eventfd`-style handle) calls
`duneos_dev_anon_open(&drv, oflags, &priv, len)`. The driver `drv` is a plain
`duneos_dev_driver_t` that is never registered, so it has no `/dev` name and takes no slot of
the driver table; up to 16 bytes of `priv` become the fd's private state, and `drv->close`
runs when the last fd closes. The call returns the fd, or `-errno` when the tables are full.
`drivers/gpio/gpio_v2.c` is the reference user.

## Why a GCC constructor and not an ELF section?

The choice is documented in `driver_init.h`: constructors are pure standard
C/GCC with no linker fragment and no ESP-IDF-specific section placement, so the
mechanism ports to other SoCs. ESP-IDF itself relies on constructors for its
libc init. (An ELF-section approach also runs into ESP-IDF v6's
`--orphan-handling=error`.) Because the execution order of constructors is
unspecified, the registry is re-sorted by priority before anything is called.
