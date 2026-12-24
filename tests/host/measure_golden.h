/*
 * MEASURE-01: the report lines the C formatter must produce for the fixtures of
 * test_measure.c. tools/dbt/tests/test_measure_report.py reads this file and feeds each
 * GOLDEN_* line to tools/measure-report.py, so the writer and the parser cannot drift apart.
 */
#define GOLDEN_BEGIN "measure: begin run=3 board=m5stack-cardputer cpu_mhz=160 cores=2 uptime_s=95 sampler_period_us=40"
#define GOLDEN_HIST  "measure: hist name=timer_task core=0 n=1000 p50_us=7.75 p99_us=19.75 p999_us=39.75 max_us=61.50"
#define GOLDEN_IRQ   "measure: irqoff core=1 level=1 runs=3 p50_us=47.75 p99_us=200.00 max_us=200.00 gaps=1 gap_max_us=250.00 waited_max_us=63.75"
#define GOLDEN_TOP   "measure: irqtop core=1 level=1 rank=1 len_us=200.00 samples=5 pc_first=0x403a0b12 pc_last=0x403a0b6e"
#define GOLDEN_CPU   "measure: cpu core=0 wall_ms=20000 idle_ms=18000 idle_pct=90.0"
#define GOLDEN_WORK  "measure: work core=1 probes=1000 probe_ms=20000 usable_mhz=151.8 usable_pct=94.8"
#define GOLDEN_FLASH "measure: flash op=erase n=4 bytes_max=4096 bytes_total=16384 stops=9 stop_total_ms=1234"
#define GOLDEN_END   "measure: end"
#define GOLDEN_TASK  "measure: task name=wifi core=0 prio=23 cpu_ms=1520 state=B"
#define GOLDEN_INTR  "measure: intr core=1 num=7 level=1 type=Level src=WIFI_MAC,WIFI_BB"
