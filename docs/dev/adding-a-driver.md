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

## Kernel driver

Since Phase 24.9, kernel drivers **self-register** through a GCC constructor —
there is no central registry to edit and no `#ifdef` chain in `vfs_dev.c`.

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
    USB MSC and USB CDC are **not** registered with `DUNEOS_DRIVER_REGISTER`.
    They have a different init phase (`drv_usb_preinit` runs before the VFS
    mounts, from `vfs.c`) and stay manually wired in `vfs_dev.c`. Don't convert
    them to the macro.

## Why a GCC constructor and not an ELF section?

The choice is documented in `driver_init.h`: constructors are pure standard
C/GCC with no linker fragment and no ESP-IDF-specific section placement, so the
mechanism ports to other SoCs. ESP-IDF itself relies on constructors for its
libc init. (An ELF-section approach also runs into ESP-IDF v6's
`--orphan-handling=error`.) Because the execution order of constructors is
unspecified, the registry is re-sorted by priority before anything is called.
