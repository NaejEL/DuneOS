"""An I2C transfer never waits without a bound.

With no bound a slave that holds the bus makes the transfer wait for ever, in a wait that is no
safe point: the board script of LED-02 saw `bala_safe`, `bala` and `bala_leds` stop answering that
way, each with one open fd and a stop forced after 1000 ms. The shipped backend (hal_i2c.c on the
engine ll_i2c_xfer.h) bounds each transfer by one deadline; the comparison backend (hal_i2c_idf.c)
by the timeout it passes to ESP-IDF's driver. Reads the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
HAL = "arch/xtensa_esp32s3/hal/hal_i2c.c"
ENGINE = "arch/xtensa_esp32s3/hal/ll_i2c_xfer.h"
IDF = "arch/xtensa_esp32s3/hal/hal_i2c_idf.c"


def _show(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _code(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def test_the_shipped_backend_gives_every_transfer_a_deadline_and_the_wait_never_ends_at_none():
    hal = _code(_show(HAL))
    engine = _code(_show(ENGINE))

    xfers = re.findall(r"ll_i2c_(?:xfer|probe)\s*\([^;]*;", hal, re.S)
    assert len(xfers) == 2
    assert "xfer_timeout_ms(" in xfers[0] and "HAL_I2C_PROBE_MS" in xfers[1]
    assert "HAL_I2C_SLACK_MS" in hal

    assert "OSAL_WAIT_FOREVER" not in hal and "portMAX_DELAY" not in hal
    takes = re.findall(r"osal_sem_take\s*\([^;]*;", hal)
    assert takes == ["osal_sem_take(h->done, ms) == 0;"], takes

    wait = re.search(r"ll_i2c_wait_segment\s*\(.*?\n\}", engine, re.S).group(0)
    assert "deadline_us" in wait and "return -ETIMEDOUT" in wait
    assert re.search(r"if \(now >= deadline_us\)\s*return -ETIMEDOUT;", wait)

    assert "osal_mutex_lock(h->lock)" in hal   # the bus mutex stays: only transfers are bounded
    run = re.search(r"ll_i2c_run\s*\(.*?\n\}", engine, re.S).group(0)
    assert "ll_i2c_recover(x, true)" in run    # a transfer that timed out resets the controller


def test_the_comparison_backend_passes_a_timeout_to_every_driver_call():
    src = _show(IDF)
    calls = re.findall(r"i2c_master_(?:transmit_receive|transmit|receive)\s*\([^;]*;", src, re.S)
    assert len(calls) == 3
    for call in calls:
        assert not re.search(r",\s*-1\s*\)", call), call
    assert "osal_mutex_lock(h->lock)" in src
    assert "i2c_master_bus_reset" in src
