/* A fault of an app's task: the task goes on in the supervisor's exit path, and the kernel lives. */
#include <signal.h>
#include <stdint.h>

#include "dsched_armv8m.h"
#include "duneos/supervisor.h"

#define FRAME_PC    6
#define FRAME_XPSR  7
#define XPSR_THUMB  (1u << 24)
#define CFSR_UNSTACKED ((1u << 3) | (1u << 4) | (1u << 11) | (1u << 12))   /* the frame was not saved whole */
#define CFSR_UNDEFINSTR (1u << 16)
#define CFSR_DIVBYZERO  (1u << 25)

int arm_app_fault(uint32_t *frame, uint32_t exc_return, uint32_t exception)
{
    uint32_t masked;
    __asm__ volatile("mrs %0, primask" : "=r"(masked));
    uint32_t cfsr = DSCHED_ARM_SCS(DSCHED_ARM_CFSR);
    const int from_task = (exc_return & 0x0Cu) == 0x0Cu;
    if (!from_task || (masked & 1u) || (cfsr & CFSR_UNSTACKED)) return 0;

    const int sig = (cfsr & CFSR_UNDEFINSTR) ? SIGILL : (cfsr & CFSR_DIVBYZERO) ? SIGFPE : SIGSEGV;
    void (*exit_path)(void) = duneos_supervisor_fault_exit(exception, frame[FRAME_PC], sig);
    if (!exit_path) return 0;
    frame[FRAME_PC] = (uint32_t)(uintptr_t)exit_path & ~1u;
    frame[FRAME_XPSR] = XPSR_THUMB;
    DSCHED_ARM_SCS(DSCHED_ARM_CFSR) = cfsr;
    DSCHED_ARM_SCS(DSCHED_ARM_HFSR) = DSCHED_ARM_SCS(DSCHED_ARM_HFSR);
    __asm__ volatile("dsb" : : : "memory");
    return 1;
}
