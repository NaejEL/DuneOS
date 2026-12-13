"""DUP-08 — the BQ27220 backend talks through sdk/i2c/smbus.c.

libbq27220.c hand-built the I2C_RDWR messages that smbus.c already builds, five
times over, including the gauge's data-memory write path. The wire shape of
each smbus_* operation is pinned by tests/host/test_smbus.c.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
BACKEND = "sdk/sensor/libbq27220.c"

OPERATIONS = ("smbus_read_word_data", "smbus_read_byte_data",
              "smbus_read_i2c_block", "smbus_write_word_data",
              "smbus_write_i2c_block")


def _backend():
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{BACKEND}"],
                          capture_output=True, check=True).stdout.decode()


def _code(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    return re.sub(r"//[^\n]*", "", text)


def test_the_backend_builds_no_i2c_message_by_hand():
    code = _code(_backend())
    assert "I2C_RDWR" not in code
    assert "struct i2c_msg" not in code


def test_the_backend_calls_every_smbus_operation():
    code = _code(_backend())
    assert [op for op in OPERATIONS if not re.search(rf"\b{op}\s*\(", code)] == []
