from dbt import netledger_items as ni

STOCK_FREE = "INTERNAL  total 300000  used  20000  free 280000\nlargest 100000  low-water 270000\n"
IDLE_FREE = "INTERNAL  total 250000  used  60000  free 190000\nlargest  80000  low-water 180000\n"
PS = "NAME DATA STACK HEAP\nshell 100 1/2 3/4\nlogd 100 1/2 3/4\n"
TMP = "- 4080  a\n- 1  b\n- 0  c\n"
STOCK_REG = "heap internal region 0 start=0x3ffb0000 size=100000 free=90000 largest=90000 caps=0x0804\n" \
            "heap iram region 1 start=0x40370000 size=50000 free=50000 largest=50000 caps=0x0001\n"
IDLE_REG = "heap internal region 0 start=0x3ffb0000 size=100000 free=40000 largest=40000 caps=0x0804\n" \
           "heap iram region 1 start=0x40370000 size=20000 free=20000 largest=20000 caps=0x0001\n"
SDK = ("#define CONFIG_ESP_MAIN_TASK_STACK_SIZE 3584\n#define CONFIG_ESP_TIMER_TASK_STACK_SIZE 3584\n"
       "#define CONFIG_FREERTOS_IDLE_TASK_STACKSIZE 1536\n#define CONFIG_ESP_IPC_TASK_STACK_SIZE 1280\n")


def test_rows_sum_to_gap_exactly():
    r = ni.itemize(STOCK_FREE, IDLE_FREE, PS, TMP, STOCK_REG, IDLE_REG, SDK)
    assert r["gap"] == 90000
    assert sum(r["rows"].values()) == r["gap"]
    assert r["rows"]["tmp_files"] == 2 * 2048 + 2048
    assert r["rows"]["iram_displaced_dram"] == 30000
    expect = 3584 * 2 + (1536 + 1280) * 2 + 6 * ni.TASK_TCB_BYTES + 2 * ni.APP_SLOT_BYTES
    assert r["rows"]["task_stacks"] == expect


def test_missing_free_line_is_an_error():
    try:
        ni.parse_free("nothing")
    except ValueError:
        return
    raise AssertionError("expected ValueError")
