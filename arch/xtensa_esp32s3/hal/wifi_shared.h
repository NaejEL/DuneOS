#ifndef DUNEOS_HAL_WIFI_SHARED_H
#define DUNEOS_HAL_WIFI_SHARED_H

#include <errno.h>
#include <stdbool.h>

/* The two services a WiFi bring-up starts for itself, the NVS partition handle and the default
 * event loop, behind the calls that start and stop them, so the order and the ownership are one
 * unit a host test can drive. Each call returns 0 or -errno; a loop that already exists answers
 * loop_create with -EEXIST and is left alone at the end. Included by one translation unit. */
typedef struct {
    int  (*nvs_init)(void);
    void (*nvs_deinit)(void);
    int  (*loop_create)(void);
    void (*loop_delete)(void);
    int  (*handler_register)(void);
    void (*handler_unregister)(void);
} wifi_shared_ops_t;

static bool s_shared_nvs_owned;
static bool s_shared_loop_owned;
static bool s_shared_up;
static bool s_shared_handler;

static inline bool wifi_shared_is_up(void)
{
    return s_shared_up;
}

/* The WiFi event handler lives on the default loop: registered at most once, and only while a
 * callback is set and the loop is up; a loop this init created takes it down with it. */
static inline void wifi_shared_handler_attach(const wifi_shared_ops_t *ops, bool have_cb)
{
    if (!have_cb || !s_shared_up || s_shared_handler) return;
    if (ops->handler_register() == 0) s_shared_handler = true;
}

static inline int wifi_shared_up(const wifi_shared_ops_t *ops)
{
    if (s_shared_up) return 0;

    int rc = ops->nvs_init();
    if (rc != 0) return rc;
    s_shared_nvs_owned = true;

    rc = ops->loop_create();
    if (rc != 0 && rc != -EEXIST) {
        ops->nvs_deinit();
        s_shared_nvs_owned = false;
        return rc;
    }
    s_shared_loop_owned = rc == 0;
    s_shared_up = true;
    return 0;
}

static inline void wifi_shared_down(const wifi_shared_ops_t *ops)
{
    if (!s_shared_up) return;

    if (s_shared_loop_owned) {
        if (s_shared_handler) ops->handler_unregister();
        s_shared_handler = false;
        ops->loop_delete();
    }
    if (s_shared_nvs_owned) ops->nvs_deinit();
    s_shared_loop_owned = false;
    s_shared_nvs_owned  = false;
    s_shared_up         = false;
}

#endif
