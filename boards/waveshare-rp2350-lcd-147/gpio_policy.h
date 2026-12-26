/*
 * gpio_policy.h — what no image of this project may do with this board's GPIO (hand-written, read by
 * arch/rp2350/hal through the board's folder on the include path; bspgen does not touch it).
 *
 * The RP2350-LCD-1.47-A has no audio, no battery and nothing else that a driven pin could disturb: every pin is
 * free. GPIO16 is the screen's data/command line and GPIO21 its backlight, so the images take their pins from
 * board_config.h and name none.
 */
#pragma once

#define RP2350_GPIO_NEVER_DRIVEN_MASK 0u
