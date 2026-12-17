#pragma once
/* A board whose display is not /dev/fb0: no DUNEOS_DISPLAY_DEV, as bspgen
 * generates for the CardPuter. */
#define DUNEOS_DISPLAY_SPI_DEV "/dev/spidev1.0"
