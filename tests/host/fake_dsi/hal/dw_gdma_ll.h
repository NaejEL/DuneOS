#pragma once
#include "ll_idf.h"
typedef struct { uintptr_t src; uint32_t words; bool valid; char pad[40]; } dw_gdma_link_list_item_t;
#define DW_GDMA_LL_GET_HW(i) 0
#define DW_GDMA_LL_LINK_LIST_ALIGNMENT 64
#define DW_GDMA_LL_MASTER_PORT_MEMORY  1
#define DW_GDMA_LL_CHANNEL_EVENT_DMA_TFR_DONE 2
enum { DW_GDMA_ROLE_MEM, DW_GDMA_ROLE_PERIPH_DSI, DW_GDMA_FLOW_CTRL_SELF, DW_GDMA_BLOCK_TRANSFER_LIST, DW_GDMA_HANDSHAKE_HW,
       DW_GDMA_TRANS_WIDTH_64, DW_GDMA_BURST_ITEMS_512, DW_GDMA_BURST_ITEMS_256, DW_GDMA_BURST_MODE_INCREMENT, DW_GDMA_BURST_MODE_FIXED };
extern uint32_t g_head, g_dma_events;
extern bool g_dma_runs;
void fake_dma_start(bool on);
#define dw_gdma_ll_enable_bus_clock(i, on)              fake_gate("axi dma", on)
#define dw_gdma_ll_channel_enable(d, c, on)             fake_dma_start(on)
#define dw_gdma_ll_channel_set_link_list_head_addr(d, c, a) (g_head = (a))
#define dw_gdma_ll_lli_set_block_markers(i, e, l, v)    (((dw_gdma_link_list_item_t *)(i))->valid = (v))
#define dw_gdma_ll_lli_set_src_addr(i, a)               ((i)->src = (a))
#define dw_gdma_ll_lli_set_trans_block_size(i, n)       ((i)->words = (n))
#define dw_gdma_ll_channel_get_intr_status(d, c)        (g_dma_events)
#define dw_gdma_ll_channel_clear_intr(d, c, m)          ((void)(m), (void)(g_dma_events = 0))
#define dw_gdma_ll_reset_register(...)                  ((void)0)
#define dw_gdma_ll_reset(...)                           ((void)0)
#define dw_gdma_ll_enable_controller(...)               ((void)0)
#define dw_gdma_ll_enable_intr_global(...)              ((void)0)
#define dw_gdma_ll_lli_set_next_item_addr(...)          ((void)0)
#define dw_gdma_ll_lli_set_link_list_master_port(...)   ((void)0)
#define dw_gdma_ll_lli_set_dst_addr(i, a)               ((void)(a))
#define dw_gdma_ll_lli_set_src_master_port(...)         ((void)0)
#define dw_gdma_ll_lli_set_dst_master_port(...)         ((void)0)
#define dw_gdma_ll_lli_set_src_trans_width(...)         ((void)0)
#define dw_gdma_ll_lli_set_dst_trans_width(...)         ((void)0)
#define dw_gdma_ll_lli_set_src_burst_items(...)         ((void)0)
#define dw_gdma_ll_lli_set_dst_burst_items(...)         ((void)0)
#define dw_gdma_ll_lli_set_src_burst_mode(...)          ((void)0)
#define dw_gdma_ll_lli_set_dst_burst_mode(...)          ((void)0)
#define dw_gdma_ll_lli_set_src_burst_len(...)           ((void)0)
#define dw_gdma_ll_lli_set_dst_burst_len(...)           ((void)0)
#define dw_gdma_ll_lli_enable_src_periph_status_write_back(...) ((void)0)
#define dw_gdma_ll_lli_enable_dst_periph_status_write_back(...) ((void)0)
#define dw_gdma_ll_channel_set_link_list_master_port(...) ((void)0)
#define dw_gdma_ll_channel_set_trans_flow(...)          ((void)0)
#define dw_gdma_ll_channel_set_src_multi_block_type(...) ((void)0)
#define dw_gdma_ll_channel_set_dst_multi_block_type(...) ((void)0)
#define dw_gdma_ll_channel_set_src_handshake_interface(...) ((void)0)
#define dw_gdma_ll_channel_set_dst_handshake_interface(...) ((void)0)
#define dw_gdma_ll_channel_set_dst_handshake_periph(...) ((void)0)
#define dw_gdma_ll_channel_set_priority(...)            ((void)0)
#define dw_gdma_ll_channel_set_src_outstanding_limit(...) ((void)0)
#define dw_gdma_ll_channel_set_dst_outstanding_limit(...) ((void)0)
#define dw_gdma_ll_channel_set_src_periph_status_addr(...) ((void)0)
#define dw_gdma_ll_channel_set_dst_periph_status_addr(...) ((void)0)
#define dw_gdma_ll_channel_enable_intr_generation(...)  ((void)0)
#define dw_gdma_ll_channel_enable_intr_propagation(...) ((void)0)
