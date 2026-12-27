#pragma once
typedef struct { uint8_t mck_out_sig, m_tx_bck_sig, m_rx_bck_sig, m_tx_ws_sig, m_rx_ws_sig, data_out_sig, data_in_sig; } fake_i2s_sig_t;
extern const fake_i2s_sig_t i2s_periph_signal[1];
