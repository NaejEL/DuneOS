/* test_fault — writes where no memory is. The kernel kills it and goes on: its caller sees a status that is not 0. */

void app_main(void)
{
    *(volatile int *)0 = 1;
}
