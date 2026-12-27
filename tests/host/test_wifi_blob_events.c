/* Radio events: which ones the HAL reports, and the task that hands them over. */
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>

#include "duneos/osal.h"
#include "tassert.h"
#include "wifi_blob.h"
#include "wifi_events.h"

static atomic_int g_fail_task, g_fail_queue;

int __real_osal_task_create(const osal_task_config_t *cfg, osal_task_t *out);
int __wrap_osal_task_create(const osal_task_config_t *cfg, osal_task_t *out)
{
    return g_fail_task ? -ENOMEM : __real_osal_task_create(cfg, out);
}

osal_queue_t __real_osal_queue_create(uint32_t length, uint32_t item_size);
osal_queue_t __wrap_osal_queue_create(uint32_t length, uint32_t item_size)
{
    return g_fail_queue ? NULL : __real_osal_queue_create(length, item_size);
}

static atomic_int g_seen, g_finished;
static int        g_event[32];
static unsigned   g_reason[32];
static osal_sem_t g_hold;       /* while set, the first delivery waits for it */

static void deliver(int event, unsigned reason)
{
    int n = g_seen;
    g_event[n]  = event;
    g_reason[n] = reason;
    g_seen = n + 1;
    if (g_hold) osal_sem_take(g_hold, OSAL_WAIT_FOREVER);
    g_finished++;
}

static int wait_seen(int n)
{
    for (int i = 0; i < 5000 && g_seen < n; i++) osal_delay_ms(1);
    return g_seen;
}

static void test_translation(void)
{
    CHECK_INT(wifi_event_translate(WIFI_EV_STA_CONNECTED, 0), HAL_WIFI_EVENT_STA_CONNECTED);
    CHECK_INT(wifi_event_translate(WIFI_EV_STA_DISCONNECTED, 2), HAL_WIFI_EVENT_STA_DISCONNECTED);
    CHECK_INT(wifi_event_translate(WIFI_EV_STA_DISCONNECTED, 0), HAL_WIFI_EVENT_STA_DISCONNECTED);
    CHECK_INT(wifi_event_translate(WIFI_EV_STA_DISCONNECTED, WIFI_EV_REASON_LEAVE), HAL_WIFI_EVENT_STA_LEFT);
    CHECK_INT(wifi_event_translate(WIFI_EV_STA_DISCONNECTED, WIFI_EV_REASON_LEAVING), HAL_WIFI_EVENT_STA_LEFT);
    CHECK_INT(wifi_event_translate(WIFI_EV_STA_CONNECTED, WIFI_EV_REASON_LEAVE), HAL_WIFI_EVENT_STA_CONNECTED);
    CHECK_INT(wifi_event_translate(WIFI_EV_AP_STACONNECTED, 0), HAL_WIFI_EVENT_AP_STACONNECTED);
    CHECK_INT(wifi_event_translate(WIFI_EV_AP_STADISCONNECTED, 8), HAL_WIFI_EVENT_AP_STADISCONNECTED);
    CHECK_INT(wifi_event_translate(1 /* scan done */, 0), -1);
    CHECK_INT(wifi_event_translate(-1, 0), -1);
    CHECK_INT(wifi_event_translate(INT32_MAX, 0), -1);
}

static void test_delivery_keeps_the_order(void)
{
    g_seen = 0;
    CHECK_INT(wifi_blob_events_up(deliver), 0);
    CHECK_INT(wifi_blob_events_up(deliver), -EBUSY);
    for (int i = 0; i < 20; i++) CHECK_INT(wifi_blob_events_post(i % 5, 200u + (unsigned)i, OSAL_WAIT_FOREVER), 0);
    CHECK_INT(wait_seen(20), 20);
    for (int i = 0; i < 20; i++) {
        CHECK_INT(g_event[i], i % 5);
        CHECK_INT(g_reason[i], 200 + i);
    }
    wifi_blob_events_down();
    wifi_blob_events_down();
}

static void *stopper(void *done)
{
    wifi_blob_events_down();
    atomic_store((atomic_int *)done, 1);
    return NULL;
}

/* Down waits for the delivery in progress and drops the ones behind it; a full queue says so. */
static void test_down_waits_and_drops(void)
{
    g_seen = 0;
    g_finished = 0;
    g_hold = osal_sem_create_binary();
    CHECK_INT(wifi_blob_events_up(deliver), 0);
    CHECK_INT(wifi_blob_events_post(1, 0, 0), 0);
    CHECK_INT(wait_seen(1), 1);
    int posted = 0;
    while (posted < 100 && wifi_blob_events_post(2, 0, 0) == 0) posted++;
    CHECK_INT(posted, 8);
    CHECK_INT(wifi_blob_events_post(2, 0, 5), -ETIMEDOUT);

    /* Room for the end mark. */
    pthread_t th;
    atomic_int done = 0;
    pthread_create(&th, NULL, stopper, &done);
    osal_delay_ms(50);
    CHECK_INT(done, 0);
    osal_sem_t hold = g_hold;
    osal_sem_give(hold);
    osal_delay_ms(20);
    g_hold = NULL;
    osal_sem_give(hold);
    pthread_join(th, NULL);
    CHECK_INT(done, 1);
    CHECK(g_seen <= 3);
    CHECK_INT(g_finished, g_seen);
    osal_sem_destroy(hold);
}

static void test_no_memory(void)
{
    g_fail_task = 1;
    CHECK_INT(wifi_blob_events_up(deliver), -ENOMEM);
    g_fail_task  = 0;
    g_fail_queue = 1;
    CHECK_INT(wifi_blob_events_up(deliver), -ENOMEM);
    g_fail_queue = 0;
    g_seen = 0;
    CHECK_INT(wifi_blob_events_up(deliver), 0);
    CHECK_INT(wifi_blob_events_post(3, 0, 0), 0);
    CHECK_INT(wait_seen(1), 1);
    wifi_blob_events_down();
}

int main(void)
{
    test_translation();
    test_delivery_keeps_the_order();
    test_down_waits_and_drops();
    test_no_memory();
    return t_report("test_wifi_blob_events");
}
