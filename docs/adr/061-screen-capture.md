# ADR 061 — Screen capture: the kernel writes the capture on behalf of an FB holder

**Status:** Proposed · 2026-12-16 — accepted once SHOTS-01's board run is recorded.

## Context

The documentation screenshots are mockups. A real capture has two sources:

- **T-Embed (PSRAM):** `/dev/fb0` keeps the whole RGB565 frame in a kernel back-buffer. Every libgfx app draws into it.
- **CardPuter (no PSRAM):** no frame is kept, and the display SPI has no MISO, so the panel cannot be read back. The only place the pixels exist is the call to `disp_write_area()`.

Writing a capture file from the drawing app would need FS_WRITE in every display app (ADR 046), and `files` has none.

## Decision

1. **A kernel node `/dev/shot0`**, gated on FB (ADR 047). Ioctls: arm, set area, take, off, get state (`shot_ioctl.h`).
2. **Mirror on boards without fb0.** While armed, libdisp sends each area it writes to the panel to `/dev/shot0` too; the kernel writes the rows at their offset into `/sd/shots/.mirror`, used as a framebuffer on the SD. No pixel buffer in RAM. Only what is drawn after `shot arm` is captured.
3. **Snapshot on boards with fb0.** `take` asks `drv_fb_st7789_capture()` for the back-buffer as it stands at the end of the next `FB_FLUSH`/`FB_FLUSH_RECT`, copied under the fb lock, so the file holds a frame the app finished and not one it is drawing; with no flush within `SHOT_FLUSH_WAIT_MS` (a static screen) it copies the buffer as it is. Arming is a no-op there.
4. **Capture file** (`shot_format.h`): 16-byte header (`DSHT`, version 1, RGB565, byte order, rotation, width, height, flags), then the pixels. The host converts it to a PNG (`dbt screenshot`).
5. **Permission exception.** The kernel creates files on the SD for a caller that holds FB but not FS_WRITE. The guard: it writes only under `/sd/shots/`, only names it generates (`<stem>-<n>.shot`, stem `[A-Za-z0-9_-]{1,24}`), and never a name or path from the caller. The mirror is opened with the kernel's own `open`, not the tracked app wrappers, so it outlives the process that armed it (SHELL-02).
6. No ABI change: `abi.h` and `symbols.c` are untouched; apps reach the node through `open`/`ioctl`/`write`.

## Consequences

- While armed, the drawing app's task runs an SD write per area (one per pixel for `gfx_pixel` in STREAM): slower frames, and the FAT path runs on the app's stack (LEG-37, board run).
- Two display apps drawing at once are mixed in the mirror.
- In `usb.msc` mode SD writes fail with `EIO`; `shot` reports it.
- Arming is RAM state: a reboot disarms, and a stale mirror is overwritten at the next arm.

## Alternatives considered

- **App-side file writes:** FS_WRITE in every display app, and none for `files`. Refused.
- **RAM copy of the frame on the CardPuter:** 150 KB, more than the free heap. Refused.
- **Reading the panel back (RAMRD):** impossible without MISO.
