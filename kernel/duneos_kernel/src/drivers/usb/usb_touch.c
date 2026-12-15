#include "duneos/usb_touch.h"

void duneos_usb_touch_init(duneos_usb_touch_t *t)
{
    t->rate = 0;
    t->dtr  = false;
}

void duneos_usb_touch_line_coding(duneos_usb_touch_t *t, uint32_t rate)
{
    t->rate = rate;
}

duneos_usb_touch_action_t duneos_usb_touch_line_state(duneos_usb_touch_t *t,
                                                      bool dtr, bool rts)
{
    (void)rts;
    bool dropped = t->dtr && !dtr;
    t->dtr = dtr;
    if (!dropped)
        return DUNEOS_USB_TOUCH_NONE;
    if (t->rate == DUNEOS_USB_TOUCH_RATE_DOWNLOAD)
        return DUNEOS_USB_TOUCH_DOWNLOAD;
    if (t->rate == DUNEOS_USB_TOUCH_RATE_REBOOT)
        return DUNEOS_USB_TOUCH_REBOOT;
    return DUNEOS_USB_TOUCH_NONE;
}
