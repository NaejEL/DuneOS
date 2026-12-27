#pragma once
#include <stdint.h>
#define DMA_DESCRIPTOR_BUFFER_OWNER_DMA 1
typedef struct fake_desc {
    struct { uint32_t size : 12, length : 12, err_eof : 1, reserved29 : 1, suc_eof : 1, owner : 1; } dw0;
    void *buffer;
    struct fake_desc *next;
} dma_descriptor_align4_t;
