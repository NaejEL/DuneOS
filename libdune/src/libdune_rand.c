/*
 * libdune — rand/srand (POSIX-02). The generator state is the app's own, so
 * two apps never perturb each other's sequence. xorshift32: no division, no
 * 64-bit arithmetic, and a seed of 0 is mapped to a non-zero state.
 */

#include <stdlib.h>

static unsigned s_state = 1u;

void srand(unsigned seed)
{
    s_state = seed ? seed : 1u;
}

int rand(void)
{
    unsigned x = s_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_state = x;
    return (int)(x & (unsigned)RAND_MAX);
}
