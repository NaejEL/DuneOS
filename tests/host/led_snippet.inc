#include <duneos/led_fx.h>
#include <duneos/led_strip.h>
int status_demo(void)
{
    led_strip_t strip;
    led_fx_params_t p;
    led_rgb16_t frame[LED_STRIP_MAX_PIXELS];
    if (led_strip_open(DUNEOS_LEDSTRIP_DEV, &strip) < 0) return -1;
    led_fx_params_default(&p);
    p.arg = LED_STATUS_BUSY;
    led_segment_t all = { 0, strip.info.count, 0 };
    for (uint32_t t = 0; t < 4000; t += 16) {
        led_fx_render(LED_FX_STATUS, &all, &p, t, 0, frame);
        led_strip_show(&strip, frame, t);
    }
    return led_strip_close(&strip);
}
