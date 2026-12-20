/* The ring's six prefs read into a led_ring_cfg_t (LED-RING-01). Apart from led_ring.c so
 * that the policy maths links into host tests with no libdune. Needs FS_READ. */
#include "duneos/led_ring.h"
#include "duneos/libdune.h"

#include <string.h>

void led_ring_cfg_load(led_ring_cfg_t *cfg)
{
    char buf[6][32];
    const char *v[6];
    const char *key = led_ring_pref_keys;
    for (int i = 0; i < 6; i++, key += strlen(key) + 1)
        v[i] = duneos_pref_get(key, buf[i], sizeof(buf[i])) == 0 ? buf[i] : NULL;
    led_ring_cfg_parse(cfg, v[0], v[1], v[2], v[3], v[4], v[5]);
}
