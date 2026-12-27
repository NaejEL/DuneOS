#pragma once
#include <stdint.h>
typedef int esp_color_fourcc_t;
typedef enum { DMA2D_TRIG_PERIPH_PPA_SRM = 1 } dma2d_trigger_peripheral_t;
typedef struct { uint32_t vb_size, hb_length, err_eof, dma2d_en, suc_eof, owner, va_size, ha_length, pbyte, y, x, mode; void *buffer, *next; } dma2d_descriptor_t;
enum { DMA2D_DESCRIPTOR_BUFFER_OWNER_CPU, DMA2D_DESCRIPTOR_BUFFER_OWNER_DMA };
enum { DMA2D_DESCRIPTOR_BLOCK_RW_MODE_SINGLE, DMA2D_CSC_TX_NONE, DMA2D_CSC_RX_NONE, DMA2D_MACRO_BLOCK_SIZE_NONE };
#define dma2d_desc_pixel_format_to_pbyte_value(f) (f)
