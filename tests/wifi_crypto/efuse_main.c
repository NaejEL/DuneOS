/* hal_efuse.c on the PC, over a read-only page where the chip has its eFuse registers (run.py gives their addresses):
 * the values are right, and a write of any register would end the program. */
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#include "esp_efuse.h"
#include "esp_efuse_table.h"
#include "sdkconfig.h"

#define PAGE_LEN 4096u
#if CONFIG_IDF_TARGET_ESP32
#define FIRST EFUSE_BLK0_RDATA0_REG
#define MAC_WORD0 EFUSE_BLK0_RDATA1_REG
#elif CONFIG_IDF_TARGET_ESP32P4
#define FIRST EFUSE_RD_WR_DIS_REG
#define MAC_WORD0 EFUSE_RD_MAC_SYS_0_REG
#else
#define FIRST EFUSE_RD_WR_DIS_REG
#define MAC_WORD0 EFUSE_RD_MAC_SPI_SYS_0_REG
#endif

static int s_failed, s_checks;
#define CHECK(x) do { s_checks++; if (!(x)) { s_failed++; printf("FAILED line %d: %s\n", __LINE__, #x); } } while (0)

bool efuse_hal_flash_encryption_enabled(void) { return true; }
void efuse_hal_read(void) { }

static uint32_t reg(uintptr_t at) { return *(const volatile uint32_t *)at; }

/* A field read bit by bit from its description, against ESP-IDF's field tables. */
static void field(const esp_efuse_desc_t *f[], const char *name)
{
    uint8_t got[80] = { 0 };
    int bits = esp_efuse_get_field_size(f), at = 0;
    CHECK(bits > 0 && esp_efuse_read_field_blob(f, got, (size_t)bits) == ESP_OK);
    static const uint8_t before[] = {
#if CONFIG_IDF_TARGET_ESP32
        0
#else
        0, 6, 12, 20, 28, 36, 44, 52, 60, 68, 76  /* words before each block: two of six, then eight each */
#endif
    };
    for (int i = 0; f[i]; i++) {
        for (int b = 0; b < f[i]->bit_count; b++, at++) {
            if (f[i]->efuse_block >= sizeof(before)) return;
            uint32_t w = reg(FIRST + 4u * (before[f[i]->efuse_block] + (f[i]->bit_start + b) / 32u));
            if (((w >> ((f[i]->bit_start + b) % 32)) & 1) != ((got[at / 8] >> (at % 8)) & 1u)) {
                CHECK(!name);
                printf("  %s, bit %d\n", name, at);
                return;
            }
        }
    }
}
#define FIELD(f) field(f, #f)

int main(void)
{
    uintptr_t page = FIRST & ~(uintptr_t)(PAGE_LEN - 1);
    uint8_t *m = mmap((void *)page, PAGE_LEN, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (m == MAP_FAILED) return perror("mmap"), 1;
    uint32_t x = 0x12345679;
    for (size_t i = 0; i < PAGE_LEN; i++) x ^= x << 13, x ^= x >> 17, x ^= x << 5, m[i] = (uint8_t)x;
    mprotect(m, PAGE_LEN, PROT_READ);

    uint8_t mac[8];
    CHECK(esp_efuse_read_field_blob(ESP_EFUSE_MAC, mac, 48) == ESP_OK);
    uint32_t lo = reg(MAC_WORD0), hi = reg(MAC_WORD0 + 4);
    const uint8_t want[6] = { (uint8_t)(hi >> 8), (uint8_t)hi, (uint8_t)(lo >> 24), (uint8_t)(lo >> 16), (uint8_t)(lo >> 8), (uint8_t)lo };
    CHECK(!memcmp(mac, want, 6));
    FIELD(ESP_EFUSE_MAC);
    FIELD(ESP_EFUSE_WR_DIS);
#if CONFIG_IDF_TARGET_ESP32
    FIELD(ESP_EFUSE_CHIP_VER_PKG);
    CHECK(esp_efuse_get_pkg_ver() < 16);
#else
    FIELD(ESP_EFUSE_PKG_VERSION);
    FIELD(ESP_EFUSE_KEY5);
    FIELD(ESP_EFUSE_KEY0);
    FIELD(ESP_EFUSE_USER_DATA);
    FIELD(ESP_EFUSE_OPTIONAL_UNIQUE_ID);
#if !CONFIG_IDF_TARGET_ESP32P4
    FIELD(ESP_EFUSE_SYS_DATA_PART2);
#endif
    FIELD(ESP_EFUSE_BLK_VERSION_MAJOR);
    CHECK(esp_efuse_get_pkg_ver() < 8);
#endif
#if CONFIG_IDF_TARGET_ESP32S3
    FIELD(ESP_EFUSE_ADC1_INIT_CODE_ATTEN0);
    FIELD(ESP_EFUSE_ADC2_CAL_VOL_ATTEN3);
#endif
    uint8_t part[2] = { 0xff, 0xff };
    CHECK(esp_efuse_read_field_blob(ESP_EFUSE_MAC, part, 5) == ESP_OK && part[0] == (want[0] & 0x1f) && part[1] == 0xff);
    CHECK(esp_efuse_read_field_blob(NULL, part, 5) != ESP_OK && esp_efuse_read_field_blob(ESP_EFUSE_MAC, NULL, 5) != ESP_OK);
    CHECK(esp_efuse_read_field_blob(ESP_EFUSE_MAC, part, 0) != ESP_OK);
    static const esp_efuse_desc_t past = { EFUSE_BLK0, 7 * 32, 1 }, none = { EFUSE_BLK_MAX, 0, 1 };
    const esp_efuse_desc_t *bad[] = { &past, NULL }, *worse[] = { &none, NULL };
    CHECK(esp_efuse_read_field_blob(bad, part, 1) == ESP_ERR_CODING && esp_efuse_read_field_blob(worse, part, 1) == ESP_ERR_CODING);
    (void)esp_efuse_check_errors();  /* reads the ESP32-C3's error registers */
    CHECK(esp_efuse_is_flash_encryption_enabled());
    CHECK(esp_efuse_read_field_bit(ESP_EFUSE_WR_DIS) == (reg(FIRST) & 1));
    printf("efuse %s: %d checks, %d failed\n", s_failed ? "FAILED" : "PASSED", s_checks, s_failed);
    return s_failed != 0;
}
