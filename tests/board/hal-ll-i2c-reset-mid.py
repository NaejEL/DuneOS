#!/usr/bin/env python3
"""Reset the M5Stack Core at random moments of an I2C loop, 20 times, and check the bus afterwards.

The shell runs a `for ... &` loop in the foreground, so a dbt shell script cannot cut a transfer: the
reset here goes through the serial line's RTS (the CP2104 of the Core wires it to EN), at a random
moment of a loop of four 32-byte reads; about a quarter of the cuts fall inside a transfer. After each
reset the first read of the MPU9250's WHO_AM_I must answer 0x71.

    python3 tests/board/hal-ll-i2c-reset-mid.py /dev/ttyUSB0

Needs pyserial (the dbt venv has it). Reads only: nothing here writes to a device.
"""
import random
import re
import sys
import time

import serial

CMD = "i2ctransfer -y 0" + " w1@0x68 0x00 r32" * 4 + " > /dev/null"
ROUNDS = 20


def main(port: str) -> int:
    s = serial.Serial(port, 115200, timeout=0.05)

    def reset():
        s.dtr = False
        s.rts = True
        time.sleep(0.1)
        s.rts = False

    def until(pattern, seconds):
        buf, end = b"", time.time() + seconds
        while time.time() < end:
            buf += s.read(256)
            if re.search(pattern, buf):
                return buf
        return None

    def prompt():
        for _ in range(25):
            s.reset_input_buffer()
            s.write(b"\r")
            if until(rb"[$#>] ?(\x1b\[[0-9;]*[a-zA-Z])*$", 1.0):
                return True
        return False

    def who_am_i():
        s.write(b"i2cget -y 0 0x68 0x75\r")
        out = until(rb"\n(0x[0-9a-f]{2}|Error)[^\n]*\n", 8) or b""
        found = re.findall(rb"\n(0x[0-9a-f]{2}|Error[^\r\n]*)", out)
        return bool(found) and found[-1] == b"0x71"

    reset()
    good = 0
    for i in range(ROUNDS):
        if not prompt():
            print(f"round {i}: no prompt")
            break
        good += who_am_i()
        prompt()
        s.write(("for n in 1 2 3 4 5 6 7 8 9 10 11 12; do echo r$n; " + CMD + "; done\r").encode())
        until(rb"\nr3\r?\n", 10)
        time.sleep(random.uniform(0.0, 0.35))
        reset()
    prompt()
    final = who_am_i()
    print(f"final read {'ok' if final else 'FAILED'}, {good} of {ROUNDS} reads after a cut good")
    return 0 if final and good == ROUNDS else 1


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    sys.exit(main(sys.argv[1]))
