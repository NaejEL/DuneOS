/* A model of the SHA and AES engines behind the LL calls of hal_crypto.c, for the PC. It computes with hostap's and
 * lib/sha256's software, and counts every use the chip would punish: a register touched with the clock off, in the
 * middle of another task's operation, or an operation started without all it needs. */
#include <pthread.h>
#include <string.h>

#include "duneos/sha256.h"
#include "engine_model.h"
#include "hal/aes_ll.h"
#include "hal/aes_types.h"
#include "hal/sha_ll.h"
#include "ref.h"

int model_faults;
static pthread_mutex_t s_rcc = PTHREAD_MUTEX_INITIALIZER, s_guard = PTHREAD_MUTEX_INITIALIZER;
static __thread bool s_in_rcc;

typedef struct {
    bool      clock, owned;
    pthread_t owner;
    unsigned  loaded;   /* what this operation has written so far */
    int       busy;     /* polls left before the result */
} engine_t;

static engine_t s_sha, s_aes;
static esp_sha_type s_type;
static uint32_t s_h[8], s_text[16];
static uint8_t s_key[32], s_in[16], s_out[16];
static int s_mode;
static uint8_t s_key_bytes;

enum { MODE = 1, STATE = 2, DATA = 4, ALL = 7, STARTED = 8 };

static void fault(void) { __atomic_add_fetch(&model_faults, 1, __ATOMIC_RELAXED); }

void model_rcc_enter(void) { pthread_mutex_lock(&s_rcc); s_in_rcc = true; }
void model_rcc_exit(void)  { s_in_rcc = false; pthread_mutex_unlock(&s_rcc); }

static void touch(engine_t *e, unsigned what)
{
    pthread_mutex_lock(&s_guard);
    if (!e->clock) fault();
    if (!e->owned) {
        e->owned = true;
        e->owner = pthread_self();
        e->loaded = 0;
    } else if (!pthread_equal(e->owner, pthread_self())) {
        fault();
    }
    e->loaded |= what;
    pthread_mutex_unlock(&s_guard);
}

static void done(engine_t *e) { e->owned = false; }

static void gate(engine_t *e, bool on)
{
    if (!s_in_rcc) fault();
    if (!on && e->owned) fault();
    e->clock = on;
}

bool model_clocks_off(void) { return !s_sha.clock && !s_aes.clock; }

bool model_holds(const void *secret, size_t len)
{
    const struct { const void *at; size_t len; } regs[] = {
        { s_h, sizeof(s_h) }, { s_text, sizeof(s_text) }, { s_key, sizeof(s_key) }, { s_in, sizeof(s_in) }, { s_out, sizeof(s_out) },
    };
    for (size_t i = 0; i < sizeof(regs) / sizeof(regs[0]); i++)
        for (size_t at = 0; at + len <= regs[i].len; at++)
            if (memcmp((const uint8_t *)regs[i].at + at, secret, len) == 0) return true;
    return false;
}

/* --- SHA --- */

void sha_ll_enable_bus_clock(bool on) { gate(&s_sha, on); }
void sha_ll_reset_register(void)      { if (!s_in_rcc) fault(); memset(s_h, 0xa5, sizeof(s_h)); memset(s_text, 0xa5, sizeof(s_text)); }
void sha_ll_set_mode(esp_sha_type t)  { touch(&s_sha, MODE); s_type = t; }

void sha_ll_write_digest(esp_sha_type t, void *state, size_t words)
{
    (void)t;
    touch(&s_sha, STATE);
    memcpy(s_h, state, words * 4);
    if (s_sha.loaded == (STATE | DATA)) done(&s_sha);  /* the erase at close: no operation follows */
}

void sha_ll_fill_text_block(const void *text, size_t words)
{
    touch(&s_sha, DATA);
    if ((uintptr_t)text & 3) fault();
    memcpy(s_text, text, words * 4);
}

void sha_ll_continue_block(esp_sha_type t)
{
    touch(&s_sha, STARTED);
    if ((s_sha.loaded & ALL) != ALL || t != s_type) fault();
    if (s_type == SHA1) ref_sha1_block(s_h, (const uint8_t *)s_text);
    else ref_sha256_block(s_h, (const uint8_t *)s_text);
    s_sha.busy = 3;
}

bool sha_ll_busy(void) { touch(&s_sha, 0); return s_sha.busy-- > 0; }

void sha_ll_read_digest(esp_sha_type t, void *state, size_t words)
{
    (void)t;
    touch(&s_sha, 0);
    if (!(s_sha.loaded & STARTED) || s_sha.busy > 0) fault();
    memcpy(state, s_h, words * 4);
    done(&s_sha);
}

/* --- AES --- */

void aes_ll_enable_bus_clock(bool on) { gate(&s_aes, on); }
void aes_ll_reset_register(void)      { if (!s_in_rcc) fault(); memset(s_key, 0xa5, sizeof(s_key)); memset(s_out, 0xa5, sizeof(s_out)); }

void aes_ll_set_mode(int mode, uint8_t key_bytes)
{
    touch(&s_aes, MODE);
    s_mode = mode;
    s_key_bytes = key_bytes;
    if (key_bytes != 16 && key_bytes != 32) fault();
}

uint8_t aes_ll_write_key(const uint8_t *key, size_t words)
{
    touch(&s_aes, STATE);
    memcpy(s_key, key, words * 4);
    return (uint8_t)(words * 4);
}

void aes_ll_write_block(const uint8_t *in)
{
    touch(&s_aes, DATA);
    if ((uintptr_t)in & 3) fault();  /* the plain ESP32's header reads words */
    memcpy(s_in, in, 16);
}

void aes_ll_start_transform(void)
{
    touch(&s_aes, STARTED);
    if ((s_aes.loaded & ALL) != ALL) fault();
    ref_aes_block(s_key, s_key_bytes, s_mode == ESP_AES_DECRYPT, s_in, s_out);
    s_aes.busy = 3;
}

esp_aes_state_t aes_ll_get_state(void)
{
    touch(&s_aes, 0);
    bool busy = s_aes.busy-- > 0;
    static const uint8_t zero[32];
    if (!busy && memcmp(s_key, zero, 32) == 0 && memcmp(s_in, zero, 16) == 0) done(&s_aes);  /* the erase at close */
    return busy ? ESP_AES_STATE_BUSY : ESP_AES_STATE_IDLE;
}

void aes_ll_read_block(void *out)
{
    touch(&s_aes, 0);
    if (!(s_aes.loaded & STARTED) && s_aes.owned && s_aes.loaded) fault();
    memcpy(out, s_out, 16);
    done(&s_aes);
}
