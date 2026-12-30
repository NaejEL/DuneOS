#pragma once
typedef int   esp_err_t;
typedef void *intr_handle_t;
#define ESP_OK 0
#define LL_PERIPH_ATOMIC() for (int once_ = 1; once_; once_ = 0)
esp_err_t ll_intr_alloc(int source, int flags, void (*handler)(void *), void *arg, intr_handle_t *out);
