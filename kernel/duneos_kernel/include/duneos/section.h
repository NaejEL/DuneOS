#pragma once

#include <errno.h>

#include "duneos/supervisor.h"

/*
 * A call that can take a kernel, file system, lwIP, radio or driver lock, or hand
 * its memory to another task, runs inside a kernel section (supervisor.h): the
 * kernel never deletes a task or thread there, so the lock is never left owned by
 * a task that is gone. The macro keeps errno and ends with the section's safe
 * point.
 *
 *     #define lwip_close(...) DUNEOS_SECTION(lwip_close(__VA_ARGS__))
 *
 * The inner name is not expanded again, so the line wraps every call of the file.
 * Calls from a task that is neither an app's task nor one of its threads (the
 * supervisor, a driver's own task) pass through untouched.
 */
#define DUNEOS_SECTION(call)                                                  \
    __extension__({                                                           \
        duneos_supervisor_io_enter();                                         \
        __typeof__(call) duneos_section_rc_ = (call);                         \
        int duneos_section_errno_ = errno;                                    \
        duneos_supervisor_io_leave();                                         \
        errno = duneos_section_errno_;                                        \
        duneos_section_rc_;                                                   \
    })
