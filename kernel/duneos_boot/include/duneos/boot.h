#pragma once

/*
 * The SDK-neutral boot sequence (ADR 064): baseline, console, VFS, loader,
 * supervisor, init.yaml launch, boot-stack mark. Each SDK's entry calls this
 * once from its own boot task; the SDK-specific steps come from duneos/platform.h.
 *
 * Returns when the services were launched — the entry then decides what a
 * return means (ESP-IDF deletes its main task). On a failure it never returns:
 * it idles, as the boot always did.
 */
void duneos_boot_run(void);
