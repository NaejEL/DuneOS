#include "duneos/thread_place.h"

duneos_thread_place_t duneos_thread_place(int request, int ceiling, int ncores)
{
    duneos_thread_place_t p = { .prio = 0, .core = -1 };
    if (request < 0) return p;

    int prio = request & (int)DUNEOS_SCHED_PRIO_MASK;
    if (prio > 0) p.prio = prio > ceiling ? ceiling : prio;
    if (p.prio < 0) p.prio = 0;

    int hint = (request >> DUNEOS_SCHED_CORE_SHIFT) & 0xff;
    if (hint > 0 && ncores > 1 && hint - 1 < ncores) p.core = hint - 1;
    return p;
}
