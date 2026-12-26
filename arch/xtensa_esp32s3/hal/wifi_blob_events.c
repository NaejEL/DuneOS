#include "wifi_blob.h"

#include <errno.h>

#include "duneos/osal.h"

/* The HAL's callback waits for the TCP/IP thread, which may itself be waiting for the radio task to
 * take a frame: it cannot run on the radio task that posts. */

#define EVENTS_WAITING 8
#define EVENTS_STACK   2304
#define EV_END         0xffu

typedef struct {
    uint8_t event;
    uint8_t reason;
} item_t;

static osal_queue_t s_queue;
static osal_sem_t   s_ended;
static osal_task_t  s_task;
static void       (*s_deliver)(int event, unsigned reason);

static void events_task(void *unused)
{
    (void)unused;
    item_t it;
    for (;;) {
        if (osal_queue_receive(s_queue, &it, OSAL_WAIT_FOREVER) != 0) continue;
        if (it.event == EV_END) break;
        s_deliver(it.event, it.reason);
    }
    osal_sem_give(s_ended);
    osal_task_suspend(NULL);   /* deleted by events_down, which frees the stack before it returns */
    osal_task_delete(NULL);
}

int wifi_blob_events_up(void (*deliver)(int event, unsigned reason))
{
    if (s_task) return -EBUSY;
    s_deliver = deliver;
    s_queue   = osal_queue_create(EVENTS_WAITING, sizeof(item_t));
    s_ended   = osal_sem_create_binary();
    const osal_task_config_t cfg = {
        .name       = "wifi_ev",
        .func       = events_task,
        .stack_size = EVENTS_STACK,
        .priority   = (uint8_t)(osal_max_priority() - 4),
        .core_id    = 0,
    };
    if (s_queue && s_ended && osal_task_create(&cfg, &s_task) == 0) return 0;

    osal_queue_destroy(s_queue);
    osal_sem_destroy(s_ended);
    s_queue = NULL;
    s_ended = NULL;
    s_task  = NULL;
    return -ENOMEM;
}

int wifi_blob_events_post(int event, unsigned reason, uint32_t timeout_ms)
{
    const item_t it = { .event = (uint8_t)event, .reason = (uint8_t)reason };
    return osal_queue_send(s_queue, &it, timeout_ms);
}

void wifi_blob_events_down(void)
{
    if (!s_task) return;
    const item_t end = { .event = EV_END };
    osal_queue_send_front(s_queue, &end, OSAL_WAIT_FOREVER);
    osal_sem_take(s_ended, OSAL_WAIT_FOREVER);
    osal_task_delete(s_task);
    osal_queue_destroy(s_queue);
    osal_sem_destroy(s_ended);
    s_task  = NULL;
    s_queue = NULL;
    s_ended = NULL;
}
