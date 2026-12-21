#include "duneos/rf_tx_pack.h"

#include "duneos/lirc_ioctl.h"

#include <string.h>

void rf_tx_pack_init(rf_tx_pack_t *p, const void *words, size_t n_words)
{
    p->bytes = words;
    p->n     = n_words;
    p->idx   = 0;
    p->left  = 0;
    p->level = 0;
}

static bool next_run(rf_tx_pack_t *p, unsigned *level, uint32_t *dur)
{
    while (p->left == 0) {
        if (p->idx >= p->n) return false;
        uint32_t w;
        memcpy(&w, p->bytes + p->idx * sizeof(w), sizeof(w));
        p->idx++;
        uint32_t tag = LIRC_MODE2(w);
        if (tag != LIRC_MODE2_PULSE && tag != LIRC_MODE2_SPACE) continue;
        p->level = tag == LIRC_MODE2_PULSE ? 1u : 0u;
        p->left  = LIRC_VALUE(w);
    }
    uint32_t take = p->left > RF_TX_MAX_RUN_US ? RF_TX_MAX_RUN_US : p->left;
    p->left -= take;
    *level = p->level;
    *dur   = take;
    return true;
}

size_t rf_tx_pack_step(rf_tx_pack_t *p, uint32_t *syms, size_t max_syms, bool *done)
{
    size_t out = 0;
    *done = false;
    while (out < max_syms) {
        unsigned l0, l1 = 0;
        uint32_t d0, d1 = 0;
        if (!next_run(p, &l0, &d0)) { *done = true; break; }
        bool more = next_run(p, &l1, &d1);
        if (!more) { l1 = 0; d1 = 0; }
        syms[out++] = d0 | (l0 << 15) | (d1 << 16) | ((uint32_t)l1 << 31);
        if (!more) { *done = true; break; }
    }
    return out;
}

uint64_t rf_tx_total_us(const void *words, size_t n_words)
{
    const uint8_t *b = words;
    uint64_t total = 0;
    for (size_t i = 0; i < n_words; i++) {
        uint32_t w;
        memcpy(&w, b + i * sizeof(w), sizeof(w));
        uint32_t tag = LIRC_MODE2(w);
        if (tag == LIRC_MODE2_PULSE || tag == LIRC_MODE2_SPACE) total += LIRC_VALUE(w);
    }
    return total;
}
