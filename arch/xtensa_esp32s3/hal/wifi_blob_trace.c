/*
 * Tracing build only (the WiFi blob trace switch set in the environment of the
 * CMake configure, see arch.cmake; no shipped profile sets it). Every NVS call and every esp_event_post
 * the WiFi stack makes is logged with its key or event id, so what the blob needs
 * of NVS and of the event loop is read from a run instead of guessed. Each
 * function is a link-time wrapper (--wrap) that logs and calls the original.
 * esp_rom_printf is used because the calls come from the WiFi tasks, where the
 * log lock must not be taken.
 */

#include <stddef.h>
#include <stdint.h>

#include "esp_event.h"
#include "esp_rom_sys.h"
#include "nvs.h"

#define TRACE(...) esp_rom_printf("wifi-trace: " __VA_ARGS__)

esp_err_t __real_esp_event_post(esp_event_base_t base, int32_t id, const void *data,
                                size_t size, TickType_t ticks);

esp_err_t __wrap_esp_event_post(esp_event_base_t base, int32_t id, const void *data,
                                size_t size, TickType_t ticks)
{
    TRACE("event base=%s id=%d size=%u\n", base ? base : "?", (int)id, (unsigned)size);
    return __real_esp_event_post(base, id, data, size, ticks);
}

esp_err_t __real_nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out);

esp_err_t __wrap_nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out)
{
    TRACE("nvs open ns=%s mode=%d\n", ns, (int)mode);
    return __real_nvs_open(ns, mode, out);
}

void __real_nvs_close(nvs_handle_t handle);

void __wrap_nvs_close(nvs_handle_t handle)
{
    TRACE("nvs close\n");
    __real_nvs_close(handle);
}

esp_err_t __real_nvs_commit(nvs_handle_t handle);

esp_err_t __wrap_nvs_commit(nvs_handle_t handle)
{
    TRACE("nvs commit\n");
    return __real_nvs_commit(handle);
}

esp_err_t __real_nvs_erase_key(nvs_handle_t handle, const char *key);

esp_err_t __wrap_nvs_erase_key(nvs_handle_t handle, const char *key)
{
    TRACE("nvs erase_key key=%s\n", key);
    return __real_nvs_erase_key(handle, key);
}

esp_err_t __real_nvs_erase_all(nvs_handle_t handle);

esp_err_t __wrap_nvs_erase_all(nvs_handle_t handle)
{
    TRACE("nvs erase_all\n");
    return __real_nvs_erase_all(handle);
}

#define TRACE_INT(sfx, ctype)                                                              \
    esp_err_t __real_nvs_set_##sfx(nvs_handle_t handle, const char *key, ctype value);     \
    esp_err_t __wrap_nvs_set_##sfx(nvs_handle_t handle, const char *key, ctype value)      \
    {                                                                                      \
        TRACE("nvs set_" #sfx " key=%s\n", key);                                           \
        return __real_nvs_set_##sfx(handle, key, value);                                   \
    }                                                                                      \
    esp_err_t __real_nvs_get_##sfx(nvs_handle_t handle, const char *key, ctype *out);      \
    esp_err_t __wrap_nvs_get_##sfx(nvs_handle_t handle, const char *key, ctype *out)       \
    {                                                                                      \
        esp_err_t err = __real_nvs_get_##sfx(handle, key, out);                            \
        TRACE("nvs get_" #sfx " key=%s err=%d\n", key, (int)err);                          \
        return err;                                                                        \
    }

TRACE_INT(i8, int8_t)
TRACE_INT(u8, uint8_t)
TRACE_INT(i16, int16_t)
TRACE_INT(u16, uint16_t)
TRACE_INT(i32, int32_t)
TRACE_INT(u32, uint32_t)
TRACE_INT(i64, int64_t)
TRACE_INT(u64, uint64_t)

esp_err_t __real_nvs_set_str(nvs_handle_t handle, const char *key, const char *value);

esp_err_t __wrap_nvs_set_str(nvs_handle_t handle, const char *key, const char *value)
{
    TRACE("nvs set_str key=%s\n", key);
    return __real_nvs_set_str(handle, key, value);
}

esp_err_t __real_nvs_get_str(nvs_handle_t handle, const char *key, char *out, size_t *len);

esp_err_t __wrap_nvs_get_str(nvs_handle_t handle, const char *key, char *out, size_t *len)
{
    esp_err_t err = __real_nvs_get_str(handle, key, out, len);
    TRACE("nvs get_str key=%s err=%d\n", key, (int)err);
    return err;
}

esp_err_t __real_nvs_set_blob(nvs_handle_t handle, const char *key, const void *value,
                              size_t len);

esp_err_t __wrap_nvs_set_blob(nvs_handle_t handle, const char *key, const void *value,
                              size_t len)
{
    TRACE("nvs set_blob key=%s len=%u\n", key, (unsigned)len);
    return __real_nvs_set_blob(handle, key, value, len);
}

esp_err_t __real_nvs_get_blob(nvs_handle_t handle, const char *key, void *out, size_t *len);

esp_err_t __wrap_nvs_get_blob(nvs_handle_t handle, const char *key, void *out, size_t *len)
{
    esp_err_t err = __real_nvs_get_blob(handle, key, out, len);
    TRACE("nvs get_blob key=%s err=%d\n", key, (int)err);
    return err;
}
