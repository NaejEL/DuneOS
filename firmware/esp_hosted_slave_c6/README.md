# esp_hosted slave for the Guition ESP32-C6

The firmware the ESP32-C6 on the Guition JC4880P443C runs as the P4's radio. It is the
unmodified `slave/` project of the `espressif/esp_hosted` 2.11.7 package (Apache-2.0), built for
`esp32c6` with the upstream defaults (SDIO transport, capabilities 0xd) plus one overlay,
`sdkconfig.duneos`, which makes the build reproducible. `dbt companion build
esp_hosted_slave_c6_sdio` builds it; `firmware/catalogue.yaml` carries its sha256.

## What the update path relies on (cited, not assumed)

The host side is `kernel/duneos_kernel/src/drivers/net/hosted`. The OTA RPCs, with the names of Espressif's host:

| RPC | id | host API |
| --- | --- | --- |
| `Req_OTABegin` | 272 | `esp_hosted_slave_ota_begin(void)` (no size: the slave erases the passive slot) |
| `Req_OTAWrite` | 273 | `esp_hosted_slave_ota_write(uint8_t *, uint32_t)` |
| `Req_OTAEnd` | 274 | `esp_hosted_slave_ota_end(void)` |
| `Req_OTAActivate` | 266 | `esp_hosted_slave_ota_activate(void)` (slaves 2.6.0 and later) |

The slave this board ships with, 2.3.2 (commit `ddf88781` of `espressif/esp-hosted-mcu`; the
repository has no tag for it), answers the same ids. Its `OTAEnd` sets the boot partition and
restarts the chip on a 5 s timer, so on it END is the switch and there is no activate. There
is no abort RPC: an interrupted update leaves the running image untouched and is repeated from
BEGIN. A slave before 2.7.x can report a write error as success, which is why `companion` hashes
what it sends and the PC side checks the version the slave reports after the reboot.

The slave partition table of the C6 gives `ota_0` and `ota_1` 1920K (1966080 bytes) each; the
image is 1237824 bytes.

Recovery if an image is bad enough to stop the slave booting is a physical one (the C6's boot
strap pin, JP1 on this board; two sources disagree on which pin and the board has not been
opened to check), which is why the catalogue says `recovery: physical`.
