#pragma once
typedef struct { int irq; struct { int tx_sig, rx_sig; } channels[8]; } fake_rmt_signals_t;
extern const fake_rmt_signals_t soc_rmt_signals[1];
