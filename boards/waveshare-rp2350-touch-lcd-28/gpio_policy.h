/*
 * gpio_policy.h — what no image of this project may do with this board's GPIO (hand-written, read by
 * arch/rp2350/hal through the board's folder on the include path; bspgen does not touch it).
 *
 * GPIO2 (I2S BCK), GPIO3 (I2S LRCK) and GPIO4 (I2S DIN) go to the PCM5101 converter, and the amplifier behind it has
 * no control pin: it is always on (schematic RP2350-Touch-LCD-2.8, Codec and Power Amplifier). A driven pin is sound
 * in the room, so the HAL refuses the three.
 */
#pragma once

#define RP2350_GPIO_NEVER_DRIVEN_MASK ((1u << 2) | (1u << 3) | (1u << 4))
