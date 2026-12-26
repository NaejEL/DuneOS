#pragma once
int usb_task_start(void);

/* One pass of the device stack. Returns how long to sleep before the next, in microseconds. */
unsigned usb_poll(void);
