/*
 * test_block — sleeps forever. IT BLOCKS usb_shell BY DESIGN.
 *
 * RESET-01 board-run fixture: captured by the shell, so the shell task never
 * returns to its prompt. It yields, so neither the task watchdog nor the
 * liveness guard fires, and the manifest sets neither wdt_timeout_ms nor
 * heap_size. TinyUSB and MTP keep answering.
 *
 * Expected after `run test_block` from usb_shell: no echo. `dbt reboot
 * --download` still reaches the ROM port with no physical action, and a plain
 * `dbt reboot` brings DuneOS back.
 *
 * Never list it in a profile.
 */

extern int usleep(unsigned int usec);

void app_main(void)
{
    for (;;)
        usleep(1000000);
}
