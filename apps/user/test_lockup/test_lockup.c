/*
 * test_lockup — a core that never answers again. IT REBOOTS THE BOARD BY DESIGN.
 *
 * Expected on an RP2350: the watchdog resets the board within 3 s and `dmesg` shows `previous reset: task watchdog`.
 * Run four times in a row, each within 30 s of the start, it ends in the boot ROM's USB drive (ADR 090).
 * Never list it in a release profile.
 */
void app_main(void)
{
#ifdef __arm__
    __asm__ volatile("cpsid i");
#endif
    for (volatile unsigned long spin = 0;; spin++) {
    }
}
