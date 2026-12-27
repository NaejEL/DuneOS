/*
 * The supplicant's cryptography on the two cores of the ESP32-S3, with DuneOS's scheduler and nothing of ESP-IDF but
 * the LL headers: the known answers, both cores on the engines at once, and tasks deleted in the middle of it.
 */
#include <stdarg.h>
#include <string.h>
#include <sys/reent.h>

#include "utils/includes.h"
#include "utils/common.h"
#include "common/defs.h"
#include "crypto/aes.h"
#include "crypto/crypto.h"
#include "crypto/sha1.h"

#include "bare_fmt.h"
#include "image.h"
#include "duneos/dsched.h"
#include "duneos/hal_crypto.h"
#include "duneos/osal.h"
#include "ref.h"
#include "test_main.h"
#include "cases.h"

#define IDLE_STACK    1024u
#define WORKER_ROUNDS 1500
#define KILLS         200

const char image_name[] = "crypto";
const wifi_osi_funcs_t *wifi_funcs;
osal_spinlock_t rcc_lock = OSAL_SPINLOCK_INIT;
static uint8_t g_idle[2][IDLE_STACK] __attribute__((aligned(16)));
static volatile uint32_t s_wrong, s_rounds[2], s_victim_rounds, s_seed = 0x2545f491;

void osal_dsched_panic_print(const char *fmt, ...)
{
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    bare_vformat(line, sizeof line, fmt, ap);
    va_end(ap);
    image_print(line);
}

int test_printf(const char *fmt, ...)
{
    char line[200];
    va_list ap;
    va_start(ap, fmt);
    int n = (int)bare_vformat(line, sizeof line, fmt, ap);
    va_end(ap);
    image_print(line);
    return n;
}

void *malloc(size_t n)            { return osal_mem_alloc(n, OSAL_MEM_INTERNAL); }
void *calloc(size_t n, size_t s)  { return osal_mem_calloc(n, s, OSAL_MEM_INTERNAL); }
void *realloc(void *p, size_t n)  { return osal_mem_realloc(p, n, OSAL_MEM_INTERNAL); }
void  free(void *p)               { osal_mem_free(p); }

static struct _reent s_reent;  /* atoi's errno */
struct _reent *__getreent(void) { return &s_reent; }

static uint32_t cycles(void)
{
    uint32_t c;
    __asm__ volatile("rsr.ccount %0" : "=a"(c));
    return c;
}

/* A test's random bytes: no secret here. */
int os_get_random(unsigned char *buf, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        uint32_t x = s_seed ^ cycles();
        x ^= x << 13, x ^= x >> 17, x ^= x << 5;
        s_seed = x;
        buf[i] = (unsigned char)(x >> 8);
    }
    return 0;
}

static void one_round(uint32_t *seed)
{
    uint8_t data[112], out[32], want[32];
    uint32_t block[16] = { 0 }, h[8];
    for (size_t i = 0; i < sizeof(data); i++) {
        *seed = *seed * 1103515245u + 12345u;
        data[i] = (uint8_t)(*seed >> 16);
    }
    const size_t key_len = data[0] & 1 ? 16 : 32, len = data[1] % 56;
    const int decrypt = data[0] & 2;
    void *c = decrypt ? aes_decrypt_init(data, key_len) : aes_encrypt_init(data, key_len);
    if (decrypt) aes_decrypt(c, data + 40, out);
    else aes_encrypt(c, data + 40, out);
    aes_encrypt_deinit(c);
    ref_aes_block(data, key_len, decrypt, data + 40, want);
    if (memcmp(out, want, 16)) s_wrong++;

    const u8 *addr[] = { data + 56 };
    memcpy(block, data + 56, len);
    ((uint8_t *)block)[len] = 0x80;
    WPA_PUT_BE32((uint8_t *)block + 60, len * 8);
    static const uint8_t iv[20] = { 0x67, 0x45, 0x23, 0x01, 0xef, 0xcd, 0xab, 0x89, 0x98, 0xba, 0xdc, 0xfe, 0x10, 0x32, 0x54, 0x76, 0xc3, 0xd2, 0xe1, 0xf0 };
    memcpy(h, iv, 20);
    ref_sha1_block(h, (uint8_t *)block);
    sha1_vector(1, addr, &len, out);
    if (memcmp(out, h, 20)) s_wrong++;
}

static void worker(void *arg)
{
    unsigned core = (unsigned)(uintptr_t)arg;
    uint32_t seed = 77u + core;
    while (s_rounds[core] < WORKER_ROUNDS) {
        one_round(&seed);
        s_rounds[core]++;
    }
    osal_task_delete(NULL);
}

static void victim(void *arg)
{
    uint8_t out[32];
    static const uint8_t salt[4];
    (void)arg;
    for (;;) {
        pbkdf2_sha1("a passphrase", salt, sizeof(salt), 2, out, sizeof(out));
        duneos_hal_aes_open();
        for (int i = 0; i < 8; i++) duneos_hal_aes_block(out, 32, i & 1, out, out);
        duneos_hal_aes_close();
        s_victim_rounds++;
    }
}

static void test_two_cores(void)
{
    osal_task_config_t w = { .name = "w", .func = worker, .stack_size = 3072, .priority = 2 };
    for (int core = 0; core < 2; core++) {
        w.core_id = core;
        w.arg = (void *)(uintptr_t)core;
        if (osal_task_create(&w, NULL)) s_wrong++;
    }
    unsigned kills = 0;
    for (; kills < KILLS; kills++) {
        osal_task_t v;
        osal_task_config_t cfg = { .name = "v", .func = victim, .stack_size = 3072, .priority = 3, .core_id = (int)(kills & 1) };
        if (osal_task_create(&cfg, &v)) {
            s_wrong++;
            break;
        }
        osal_delay_ms(1);
        for (uint32_t t = cycles(); cycles() - t < (kills * 7919u) % 40000u;) { }  /* cut it at another place each time */
        osal_task_delete(v);
    }
    while (s_rounds[0] < WORKER_ROUNDS || s_rounds[1] < WORKER_ROUNDS) osal_delay_ms(5);
    test_printf("two cores: %u + %u rounds, %u tasks deleted in %u rounds of theirs, %u wrong\r\n", (unsigned)s_rounds[0],
                (unsigned)s_rounds[1], kills, (unsigned)s_victim_rounds, (unsigned)s_wrong);
    t_checks++;
    if (s_wrong || s_victim_rounds == 0) t_failed++;
}

/* What the calls before this one left on the stack below. */
static __attribute__((noinline)) int stack_holds(const uint32_t *words)
{
    volatile uint32_t below[512];
    int found = 0;
    for (size_t i = 0; i + 1 < ARRAY_SIZE(below); i++) found |= below[i] == words[0] && below[i + 1] == words[1];
    return found;
}

static void test_stack(void)
{
    static const uint8_t scalar[32] = "a scalar that is odd, so it stay";
    uint32_t low[2];
    struct crypto_ec *e = crypto_ec_init(19);
    struct crypto_ec_point *g = crypto_ec_point_from_bin(e, k_generator), *r = crypto_ec_point_init(e);
    struct crypto_bignum *k = crypto_bignum_init_set(scalar, 32);
    memcpy(low, k, sizeof(low));
    int ret = crypto_ec_point_mul(e, g, k, r);
    int left = stack_holds(low);
    t_checks++;
    if (ret || !(low[0] & 1) || left) t_failed++, test_printf("FAILED the scalar is still on the stack (%d)\r\n", left);
    crypto_bignum_deinit(k, 1);
    crypto_ec_point_deinit(g, 1);
    crypto_ec_point_deinit(r, 1);
    crypto_ec_deinit(e);
}

static void runner_task(void *arg)
{
    (void)arg;
    image_doing("known answers");
    test_all(k_cases, ARRAY_SIZE(k_cases), 300);
    test_stack();
    image_doing("two cores");
    test_two_cores();
    test_all(k_cases, 0, 20);  /* the engines after the deletions */
    image_printf("crypto %s: %d checks, %d failed\r\n", t_failed ? "FAILED" : "PASSED", t_checks, t_failed);
    image_finished();
    for (;;) osal_delay_ms(1000);
}

/* The watchdog is fed while both cores run this. */
static void beat_task(void *arg)
{
    unsigned core = (unsigned)(uintptr_t)arg;
    for (;;) {
        image_beat(core);
        if (core == 0u) image_poll();
        osal_delay_ms(5);
    }
}

static void make_task(const char *name, void (*fn)(void *), unsigned arg, uint32_t stack, int priority, int core)
{
    osal_task_config_t cfg = { .name = name, .func = fn, .stack_size = stack, .priority = (uint8_t)priority,
                               .core_id = core, .arg = (void *)(uintptr_t)arg };
    if (osal_task_create(&cfg, NULL) != 0) dsched_port_panic("cannot create a task of the image");
}

void image_core1_main(void)
{
    __asm__ volatile("rsil a2, 0" : : : "a2");
    dsched_start(g_idle[1], IDLE_STACK);
    for (;;) { }
}

void image_main(void)
{
    dsched_init(osal_dsched_hooks());
    if (osal_dsched_start() != 0) dsched_port_panic("cannot start the timer service");
    make_task("beat0", beat_task, 0u, 3072u, osal_max_priority(), 0);
    make_task("beat1", beat_task, 1u, 2048u, osal_max_priority(), 1);
    make_task("runner", runner_task, 0u, 12288u, 5, OSAL_CORE_ANY);
    image_start_core1();
    dsched_start(g_idle[0], IDLE_STACK);
    for (;;) { }
}
