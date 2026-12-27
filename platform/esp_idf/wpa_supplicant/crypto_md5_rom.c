/* hostap's md5_vector on the chip's ROM. MD5 is still in WPA's first key descriptor (HMAC-MD5 beside TKIP). */
#include "utils/includes.h"
#include "utils/common.h"
#include "crypto/crypto.h"

#include "esp_rom_md5.h"

int md5_vector(size_t num_elem, const u8 *addr[], const size_t *len, u8 *mac)
{
    md5_context_t c;
    esp_rom_md5_init(&c);
    for (size_t i = 0; i < num_elem; i++)
        esp_rom_md5_update(&c, addr[i], len[i]);
    esp_rom_md5_final(mac, &c);
    forced_memzero(&c, sizeof(c));
    return 0;
}
