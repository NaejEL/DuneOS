/* The system theme's row in /share/themes.bin, for the ring's theme palette (LED-RING-01).
 * Apart from led_ring.c because it needs libui, which the host policy test does not link. */
#include "duneos/led_ring.h"
#include "duneos/ui_themes.h"

#include <string.h>

int led_ring_theme_index(void)
{
    const char *name = ui_icon_theme();
    ui_theme_def_t def;
    for (int i = 0; ui_theme_def_at(i, &def) == 0; i++)
        if (strcmp(def.name, name) == 0) return i;
    return 0;
}
