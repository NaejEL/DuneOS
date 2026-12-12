# Flashing a device

!!! warning "Draft — to expand"
    This user-guide page is a stub. For the full, developer-oriented procedure,
    see [Build and flash](../dev/build-and-flash.md).

To put DuneOS on a supported board you flash the kernel firmware over USB and
write the system image (the apps and boot configuration) to flash. During
development this is driven by the `dbt` tool — `python tools/dbt.py flash
kernel` for the firmware and `python tools/dbt.py system flash` for the system
image — using the serial port recorded in `.duneos_port`. A pre-built,
end-user-friendly flashing path is still to be written.

**TODO for this page:**

- [ ] A step-by-step guide for a pre-built release, with no build tools needed.
- [ ] How to find your serial port on Windows, macOS, and Linux.
- [ ] Recovery / safe-boot (the recovery-pin hold) if a flash goes wrong.
- [ ] Troubleshooting (device not enumerating, USB CDC vs JTAG).
