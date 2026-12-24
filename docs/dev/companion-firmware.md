# Companion firmware: declaring a chip and adding a backend

A companion chip is a second processor a board's main chip talks to: the ESP32-C6 that gives the
Guition its WiFi, the STM32WB that would give a Flipper port its Bluetooth. DuneOS describes it in
three places and updates it through one node.

## The pieces

| Piece | Where | Does |
| --- | --- | --- |
| `companions:` | `boards/<board>/board.yaml` | which chips the board has, which image each runs, at which pinned version |
| the catalogue | `firmware/catalogue.yaml` | every image DuneOS ships or plans: source, licence, hash, size, the oldest running version it can update from, the recovery class |
| the recipe | `firmware/<image>/` | how `dbt companion build` makes a shipped image from pinned source |
| the node | `/dev/companion<N>` | the kernel's facts and transport (`kernel/duneos_kernel/include/duneos/companion.h`) |
| `companion` | `apps/system/bin/companion` | the policy and the console; needs the `FIRMWARE` permission |

Declare a chip:

```yaml
companions:
  - id: c6
    chip: esp32c6
    role: radio
    transport: wifi
    update: esp_hosted_ota
    image: esp_hosted_slave_c6_sdio
    version: 2.11.7
```

bspgen refuses a key it does not know, a hosted WiFi board with no entry, an image the catalogue
does not carry, a chip the image is not for, and a `version` that differs from the catalogue's. It
emits `DUNEOS_COMPANION<i>_*` into `board_config.h` and `CONFIG_DUNEOS_DRV_COMPANION=y`, and
`<duneos/board.h>` carries the id, chip, backend and version for apps.

## The node

```c
int fd = open("/dev/companion0", O_RDWR);          /* O_RDWR makes you the one updater */
companion_info_t info;
ioctl(fd, COMPANION_GET_INFO, &info);              /* chip, pinned, running, verdict */
uint32_t size = image_size;
ioctl(fd, COMPANION_UPDATE_BEGIN, &size);
write(fd, chunk, n);                               /* at most COMPANION_CHUNK_MAX per call */
ioctl(fd, COMPANION_UPDATE_END, 0);
ioctl(fd, COMPANION_UPDATE_ACTIVATE, 0);           /* sent only to a slave that needs it */
```

An out-of-order call returns `-EINVAL` and sends nothing; a failed write or END aborts to idle;
closing the node drops a partial image; `COMPANION_RESET` is refused mid-update. Every call to the
chip is bounded by its own named liveness budget, so a chip that stops answering reboots the board
instead of freezing it.

## Adding a backend

1. Implement `hal_companion.h` (`get_version`, `update_begin/write/end/activate/abort`, `reset`) in
   `arch/<arch>/hal/hal_companion_<name>.c` and list it in the arch's `arch.cmake` under
   `CONFIG_DUNEOS_DRV_COMPANION`.
2. Add the backend's name to `COMPANION_BACKENDS` in `tools/dbt/board_facts.py`.
3. Add the image to `firmware/catalogue.yaml` (a recipe directory for an open-source image, a
   `blob` entry with `source.fetch` for a proprietary one: a blob is never committed, only its hash
   is pinned) and its licence to `NOTICE` and `LICENSES/`.
4. Declare it in a board's `companions:`.

The node, `companion` and the `dbt companion` commands do not change.

## Reproducible images

`dbt companion build <image>` fetches the pinned package with the component manager, overlays the
recipe's `sdkconfig` fragment and its `dependencies.lock`, builds with the repository's ESP-IDF,
checks the chip id, the version in the image header and the slot size, and prints the sha256. The
build is reproducible (`CONFIG_APP_REPRODUCIBLE_BUILD`): the catalogue's hash is what a rebuild must
give, and a different one means the toolchain differs, not that the catalogue should be edited.
`dbt system deploy`, `dbt system flash` and `dbt release` refuse to stage a file whose hash is not
the catalogue's.

The version of the host component, the board's pin, the recipe and the catalogue move together;
`tools/dbt/tests/test_companion_pins.py` fails when one is changed alone.
