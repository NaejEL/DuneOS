/*
 * sub_rolling — see <duneos/sub_rolling.h>.
 */

#include "duneos/sub_rolling.h"

#define TE_MIN       150
#define TE_MAX       800
#define PREAMBLE_MIN 10
#define GAP_TE       6
#define BITS_MIN     60

static int mag(int32_t v)
{
    return v < 0 ? -v : v;
}

/* a within +-35 % of b */
static int near(int a, int b)
{
    return a * 100 >= b * 65 && a * 100 <= b * 135;
}

/* From a pulse at i: the number of consecutive pulse/space pairs that all
 * match te. */
static size_t equal_pairs(const int32_t *s, size_t n, size_t i, int te)
{
    size_t k = 0;
    while (i + 1 < n && s[i] > 0 && s[i + 1] < 0 && near(s[i], te) && near(mag(s[i + 1]), te)) {
        k++;
        i += 2;
    }
    return k;
}

static int frame_at(const int32_t *s, size_t n, size_t i)
{
    int te = s[i];
    if (te < TE_MIN || te > TE_MAX) return 0;
    size_t pre = equal_pairs(s, n, i, te);
    if (pre < PREAMBLE_MIN) return 0;

    /* The last preamble pulse is followed by the header gap, not a short space. */
    size_t j = i + 2 * pre;
    if (j + 1 >= n || s[j] <= 0 || !near(s[j], te) || s[j + 1] >= 0 ||
        mag(s[j + 1]) < GAP_TE * te)
        return 0;
    j += 2;

    int bits = 0;
    while (j + 1 < n && s[j] > 0 && s[j + 1] < 0) {
        int p = s[j], q = mag(s[j + 1]);
        if (!near(p + q, 3 * te)) break;
        if (!(near(p, te) || near(p, 2 * te))) break;
        bits++;
        j += 2;
    }
    return bits >= BITS_MIN;
}

int sub_is_rolling_code(const int32_t *samples, size_t n)
{
    if (!samples) return 0;
    for (size_t i = 0; i + 1 < n; i++)
        if (samples[i] > 0 && frame_at(samples, n, i)) return 1;
    return 0;
}
