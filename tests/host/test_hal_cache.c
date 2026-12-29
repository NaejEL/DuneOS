/* hal_cache.c answers esp_cache_msync for ESP-IDF's drivers, and they act on the answer. The expected
 * column is what ESP-IDF 6.1.1's own function answers and does for the same call. */
#include <stdio.h>

#include "esp_cache.h"
#include "fake_cache.h"
#include "tassert.h"

fake_span_t fake_written, fake_forgotten;

#define INV  ESP_CACHE_MSYNC_FLAG_INVALIDATE
#define ANY  ESP_CACHE_MSYNC_FLAG_UNALIGNED
#define C2M  ESP_CACHE_MSYNC_FLAG_DIR_C2M
#define M2C  ESP_CACHE_MSYNC_FLAG_DIR_M2C
#define DATA ESP_CACHE_MSYNC_FLAG_TYPE_DATA
#define INST ESP_CACHE_MSYNC_FLAG_TYPE_INST
#define BAD  ESP_ERR_INVALID_ARG
#define NOT  ESP_ERR_NOT_SUPPORTED

static const struct { uint32_t a, n; int flags, want; uint32_t w0, w1, f0, f1; } T[] = {
    /* Internal RAM: "not supported", whatever the length, 0 above all (the SPI driver's descriptors), and
     * the range is looked at before the alignment: an unaligned length is not "invalid" here. */
    { 0x3FC91A38, 0,      C2M | INV,       NOT, 0, 0, 0, 0 },
    { 0x3FC91A38, 12,     C2M | INV,       NOT, 0, 0, 0, 0 },
    { 0x3FC91A38, 12,     C2M | ANY,       NOT, 0, 0, 0, 0 },
    { 0x3FC91A20, 100,    C2M,             NOT, 0, 0, 0, 0 },
    { 0x3FC88000, 4096,   M2C,             NOT, 0, 0, 0, 0 },
    { 0x40378000, 64,     M2C | INST,      NOT, 0, 0, 0, 0 },
    { 0x600FE000, 32,     C2M,             NOT, 0, 0, 0, 0 },
    /* Refused before the address is looked at. */
    { 0,          32,     C2M,             BAD, 0, 0, 0, 0 },
    { 0x3FC91A38, 12,     C2M | M2C,       BAD, 0, 0, 0, 0 },
    { 0x3FC91A38, 12,     DATA | INST,     BAD, 0, 0, 0, 0 },
    { 0xFFFFFFE0, 0x1000, C2M,             BAD, 0, 0, 0, 0 },
    /* Cached memory: aligned, or said not to be. */
    { 0x3C123440, 64,     C2M,             0, 0x3C123440, 0x3C123480, 0, 0 },
    { 0x3C123440, 64,     C2M | INV,       0, 0x3C123440, 0x3C123480, 0x3C123440, 0x3C123480 },
    { 0x3C123440, 8192,   M2C,             0, 0, 0, 0x3C123440, 0x3C125440 },
    { 0x42345680, 64,     M2C | INST,      0, 0, 0, 0x42345680, 0x423456C0 },
    { 0x3C000004, 100,    C2M | ANY,       0, 0x3C000000, 0x3C000080, 0, 0 },
    { 0x3C000004, 100,    C2M,             BAD, 0, 0, 0, 0 },
    { 0x3C000020, 100,    M2C,             BAD, 0, 0, 0, 0 },
    { 0x3C000020, 64,     M2C | ANY,       BAD, 0, 0, 0, 0 },
    { 0x42000000, 64,     C2M | INST,      BAD, 0, 0, 0, 0 },
    { 0x3DFFFFE0, 64,     C2M,             NOT, 0, 0, 0, 0 },
};

int main(void)
{
    for (size_t i = 0; i < sizeof T / sizeof *T; i++) {
        fake_written = fake_forgotten = (fake_span_t){ 0 };
        int rc = __wrap_esp_cache_msync((void *)(uintptr_t)T[i].a, T[i].n, T[i].flags);
        if (rc != T[i].want) printf("row %zu: %x\n", i, rc);
        CHECK(rc == T[i].want);
        CHECK(fake_written.from == T[i].w0 && fake_written.to == T[i].w1 && fake_written.gaps == 0);
        CHECK(fake_forgotten.from == T[i].f0 && fake_forgotten.to == T[i].f1 && fake_forgotten.gaps == 0);
    }
    return t_report("test_hal_cache");
}
