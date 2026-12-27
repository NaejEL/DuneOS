#pragma once
#include <stdint.h>
#define DMA_DESCRIPTOR_BUFFER_OWNER_DMA 1
typedef struct dma_descriptor_s {
    struct {
        uint32_t size : 12, length : 12, reserved24 : 4, err_eof : 1, reserved29 : 1, suc_eof : 1, owner : 1;
    } dw0;
    void *buffer;
    struct dma_descriptor_s *next;
} dma_descriptor_align4_t;
typedef dma_descriptor_align4_t lldesc_t;
