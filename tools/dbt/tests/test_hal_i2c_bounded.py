"""An I2C transfer never waits without a bound.

With a timeout of -1 a slave that holds the bus makes the transfer wait for ever, in a
driver wait that is no safe point: the board script of LED-02 saw `bala_safe`, `bala` and
`bala_leds` stop answering that way, each with one open fd and a stop forced after 1000 ms.
Reads the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]


def _show(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def test_no_i2c_master_call_waits_for_ever():
    src = _show("arch/xtensa_esp32s3/hal/hal_i2c.c")
    calls = re.findall(r"i2c_master_(?:transmit_receive|transmit|receive)\s*\([^;]*;", src, re.S)
    assert len(calls) == 3
    for call in calls:
        assert not re.search(r",\s*-1\s*\)", call), call
    assert "osal_mutex_lock(h->lock)" in src   # the bus mutex stays: only transfers are bounded
    assert "i2c_master_bus_reset" in src
