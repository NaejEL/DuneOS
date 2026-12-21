#pragma once

/* A board whose buttons use the internal pull-up: boardgen emits no PULLUP macro. */
#define DUNEOS_INPUT_DEV         "/dev/input/event0"
#define DUNEOS_BTN_GPIO_COUNT    3
#define DUNEOS_BTN_GPIO_PINS     { 39, 38, 37 }
#define DUNEOS_BTN_GPIO_CODES    { KEY_UP, KEY_ENTER, KEY_DOWN }
