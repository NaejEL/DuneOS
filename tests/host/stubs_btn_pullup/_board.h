#pragma once

/* The M5Stack Core's buttons: input-only pads with an external pull-up. */
#define DUNEOS_INPUT_DEV         "/dev/input/event0"
#define DUNEOS_BTN_GPIO_COUNT    3
#define DUNEOS_BTN_GPIO_PINS     { 39, 38, 37 }
#define DUNEOS_BTN_GPIO_CODES    { KEY_UP, KEY_ENTER, KEY_DOWN }
#define DUNEOS_BTN_GPIO_PULLUP   { 0, 0, 0 }
