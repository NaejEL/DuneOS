#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef struct { int unused; } dsi_host_dev_t;
extern dsi_host_dev_t g_host;
#define MIPI_DSI_LL_GET_HOST(i) (&g_host)
#define MIPI_DSI_LL_MAX_DPI_CLK_DIV 256
#define LCD_COLOR_FMT_RGB565 1
enum { MIPI_DSI_LL_TRANS_SPEED_LP, MIPI_DSI_LL_CLOCK_LANE_STATE_AUTO, MIPI_DSI_VIDEO_BURST_WITH_SYNC_PULSES };
typedef enum { MIPI_DSI_DT_DCS_SHORT_WRITE_0 = 0x05, MIPI_DSI_DT_DCS_SHORT_WRITE_1 = 0x15, MIPI_DSI_DT_DCS_READ_0 = 0x06,
               MIPI_DSI_DT_SET_MAXIMUM_RETURN_PKT = 0x37, MIPI_DSI_DT_DCS_LONG_WRITE = 0x39 } mipi_dsi_data_type_t;
bool mipi_dsi_host_ll_gen_is_cmd_fifo_full(dsi_host_dev_t *d);
bool mipi_dsi_host_ll_gen_is_write_fifo_full(dsi_host_dev_t *d);
bool mipi_dsi_host_ll_gen_is_read_cmd_busy(dsi_host_dev_t *d);
bool mipi_dsi_host_ll_gen_is_read_fifo_empty(dsi_host_dev_t *d);
bool mipi_dsi_host_ll_is_lp_rx_timeout(dsi_host_dev_t *d);
uint32_t mipi_dsi_host_ll_gen_read_payload_fifo(dsi_host_dev_t *d);
void mipi_dsi_host_ll_gen_write_payload_fifo(dsi_host_dev_t *d, uint32_t word);
void mipi_dsi_host_ll_gen_set_packet_header(dsi_host_dev_t *d, uint8_t vc, mipi_dsi_data_type_t t, uint8_t msb, uint8_t lsb);
extern bool g_video_mode;
extern uint32_t g_host_line[4], g_escape_div;
#define mipi_dsi_host_ll_enable_video_mode(d, on)  (g_video_mode = (on))
#define mipi_dsi_host_ll_dpi_set_horizontal_timing(d, a, b, c, e) (g_host_line[0] = (a), g_host_line[1] = (b), g_host_line[2] = (c), g_host_line[3] = (e))
#define mipi_dsi_host_ll_set_escape_clock_division(d, n) (g_escape_div = (n))
#define mipi_dsi_host_ll_power_on_off(d, on)       ((void)0)
#define mipi_dsi_host_ll_set_clock_lane_state(...) ((void)0)
#define mipi_dsi_host_ll_enable_rx_crc(...)        ((void)0)
#define mipi_dsi_host_ll_enable_rx_ecc(...)        ((void)0)
#define mipi_dsi_host_ll_enable_tx_eotp(...)       ((void)0)
#define mipi_dsi_host_ll_enable_te_ack(...)        ((void)0)
#define mipi_dsi_host_ll_enable_cmd_ack(...)       ((void)0)
#define mipi_dsi_host_ll_enable_bta(...)           ((void)0)
#define mipi_dsi_host_ll_gen_set_rx_vcid(...)      ((void)0)
#define mipi_dsi_host_ll_set_timeout_clock_division(...) ((void)0)
#define mipi_dsi_host_ll_set_timeout_count(...)    ((void)0)
#define mipi_dsi_host_ll_set_gen_short_wr_speed_mode(...) ((void)0)
#define mipi_dsi_host_ll_set_gen_short_rd_speed_mode(...) ((void)0)
#define mipi_dsi_host_ll_set_gen_long_wr_speed_mode(...)  ((void)0)
#define mipi_dsi_host_ll_set_dcs_short_wr_speed_mode(...) ((void)0)
#define mipi_dsi_host_ll_set_dcs_long_wr_speed_mode(...)  ((void)0)
#define mipi_dsi_host_ll_set_dcs_short_rd_speed_mode(...) ((void)0)
#define mipi_dsi_host_ll_set_mrps_speed_mode(...)  ((void)0)
#define mipi_dsi_host_ll_dpi_set_vcid(...)         ((void)0)
#define mipi_dsi_host_ll_dpi_set_color_coding(...) ((void)0)
#define mipi_dsi_host_ll_dpi_set_timing_polarity(...) ((void)0)
#define mipi_dsi_host_ll_dpi_enable_lp_horizontal_timing(...) ((void)0)
#define mipi_dsi_host_ll_dpi_enable_lp_vertical_timing(...) ((void)0)
#define mipi_dsi_host_ll_dpi_enable_lp_command(...) ((void)0)
#define mipi_dsi_host_ll_dpi_enable_frame_ack(...) ((void)0)
#define mipi_dsi_host_ll_dpi_set_video_burst_type(...) ((void)0)
#define mipi_dsi_host_ll_dpi_set_video_packet_pixel_num(...) ((void)0)
#define mipi_dsi_host_ll_dpi_set_trunks_num(...)   ((void)0)
#define mipi_dsi_host_ll_dpi_set_null_packet_size(...) ((void)0)
#define mipi_dsi_host_ll_dpi_set_vertical_timing(...) ((void)0)
