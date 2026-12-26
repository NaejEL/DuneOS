/*
 * The task that serves the USB controller, polled as in the bare images (ADR 088), and the calls that need the
 * OSAL: TinyUSB's headers define names of duneos/osal.h, so usb_cdc.c cannot include it.
 */
#include "kernel_platform.h"
#include "usb_task.h"

#include "duneos/klog.h"
#include "duneos/osal.h"

#define USB_TASK_STACK    3072u
#define USB_TASK_PRIORITY 6

static const char *TAG = "usb";

static void usb_task(void *arg)
{
    (void)arg;
    for (;;) osal_sleep_us(usb_poll());
}

int usb_task_start(void)
{
    osal_task_config_t cfg = { .name = "usb", .func = usb_task, .stack_size = USB_TASK_STACK,
                               .priority = USB_TASK_PRIORITY, .core_id = 0 };
    int rc = osal_task_create(&cfg, NULL);
    if (rc != 0) klog_e(TAG, "USB task not started: %d", rc);
    return rc;
}

void usb_console_settle(unsigned ms)
{
    osal_delay_ms(ms);
}
