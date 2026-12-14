/*
 * test_hang — spins forever without yielding. IT REBOOTS THE BOARD BY DESIGN.
 *
 * BRICK-01 board-run fixture: the manifest sets neither wdt_timeout_ms nor
 * heap_size, so no supervisor watchdog kills it and the app starves IDLE0 until
 * the task watchdog (CONFIG_ESP_TASK_WDT_PANIC, 5 s) resets the whole board.
 *
 * Expected after `run test_hang` from usb_shell: within ~10 s the CDC port
 * drops, the board reboots, usb_shell answers again, and `klog` shows
 *   previous reset: task watchdog
 *
 * Never list it in a release profile.
 */

void app_main(void)
{
    volatile unsigned long spin = 0;

    for (;;)
        spin++;
}
