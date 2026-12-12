# Running apps

!!! warning "Draft — to expand"
    This user-guide page is a stub.

DuneOS loads apps at runtime from storage. The kernel looks for apps in `/bin`
(on the flash filesystem), then `/sd/bin` and `/sd/apps` on the SD card, so you
can add new apps simply by copying a `.dap` file to the SD card — no reflashing.
You launch them from the shell by name, or pick them from the on-screen
launcher. Apps declare up front what they are allowed to touch (GPIO, I2C,
network, files, …) through a permissions bitmask the kernel enforces when the
app loads.

**TODO for this page:**

- [ ] How to copy apps onto the SD card.
- [ ] Launching from the shell vs the launcher.
- [ ] What app permissions mean for you, and the prompts you might see.
- [ ] Where app data and settings are stored.
