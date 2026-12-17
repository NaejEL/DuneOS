#include "duneos/posix_signal.h"

duneos_sigact_t duneos_signal_at_safe_point(bool pending, bool delivered, int sig,
                                            uint32_t caught, uint32_t ignored,
                                            bool has_dispatch)
{
    if (!pending || delivered) return DUNEOS_SIGACT_NONE;
    if (sig == SIGKILL || !duneos_sig_catchable(sig)) return DUNEOS_SIGACT_EXIT;
    const uint32_t bit = 1u << sig;
    if ((caught & bit) && has_dispatch) return DUNEOS_SIGACT_HANDLE;
    if (ignored & bit) return DUNEOS_SIGACT_DISCARD;
    return DUNEOS_SIGACT_EXIT;
}

int duneos_signal_register_check(bool captured, bool has_slot, bool has_dispatch,
                                 uint32_t caught, uint32_t ignored, bool *store)
{
    const uint32_t refused = 1u | (1u << SIGKILL) | (1u << SIGSTOP);   /* bit 0 is no signal */
    *store = false;
    if (((caught | ignored) & refused) || (caught & ignored) ||
        (caught != 0 && !has_dispatch))
        return -EINVAL;
    if (captured) return caught ? -EPERM : 0;
    if (!has_slot) return -EPERM;
    *store = true;
    return 0;
}
