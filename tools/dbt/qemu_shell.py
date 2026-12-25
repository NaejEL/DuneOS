"""The shell session of `dbt qemu` (HAL-LL-01 LL-6): the real uart_shell on the emulated UART.

The payloads of qemu.py boot one app and read what it prints. This one boots the shipped
uart_shell as the board's service and drives it over the serial line from the PC, the way the
M5Stack Core is driven: the prompt, `stty`, an XMODEM/YMODEM `rb` of 5000 and 70000 bytes at 460800
and at 115200 baud with the digests compared, 4000 bytes of input nobody asked for, and Ctrl-C
over `tail -f`, a line typed into `cat`. Losing a byte or the prompt on
that line is the regression it exists for.

It needs the board's main task stack to hold a service start (boards/esp32s3-qemu*/board.yaml
`main_task_stack: 5120`, as the physical boards declare), the efuse image `idf.py qemu` writes into the
build directory (so it runs after the payloads), and no port but a loopback TCP socket.
"""
from __future__ import annotations

import hashlib
import random
import re
import shlex
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path

from . import xymodem
from .constants import DUNEOS_ROOT

APPS = ("uart_shell", "rb", "stty", "sha256sum", "ls", "cat", "tail")
BOOT_S = 90.0
CMD_START_S = 8.0
RB_BAUDS = (460800, 115200)
RB_FILES = ((1, 5000), (2, 70000))


class _Port:
    """What xymodem.Sender wants of a serial port, over a connected socket."""

    in_waiting = 1

    def __init__(self, conn: socket.socket):
        self.conn = conn
        self.timeout = 0.0
        self.log = bytearray()

    def read(self, n: int) -> bytes:
        self.conn.settimeout(self.timeout if self.timeout else 0.0)
        try:
            data = self.conn.recv(n)
        except (TimeoutError, BlockingIOError):
            return b""
        self.log += data
        return data

    def write(self, data: bytes) -> None:
        self.conn.settimeout(20)
        self.conn.sendall(data)


def _until(port: _Port, pattern: bytes, seconds: float) -> bytes:
    got = b""
    end = time.time() + seconds
    while time.time() < end and pattern not in got:
        port.timeout = 0.2
        got += port.read(4096)
    return got


def _command(port: _Port, text: str, seconds: float = 15.0) -> bytes:
    port.write(text.encode() + b"\r")
    start = last = time.time()
    out = b""
    while time.time() - start < seconds:
        port.timeout = 0.3
        data = port.read(4096)
        if data:
            out += data
            last = time.time()
        elif out and time.time() - last > 1.5:
            break
    return out


def _stage_image(board: str, build_dir: Path, plugin, arch, cpu, board_cfg) -> Path:
    from .builder import build_single
    from .flashimg import cmd_flashimg
    from .qemu import _write_flash_image

    tc = plugin.find_compiler(arch, cpu)
    for app in APPS:
        base = DUNEOS_ROOT / "apps" / "system"
        path = base / app if app == "uart_shell" else base / "bin" / app
        if not build_single(path, plugin, arch, cpu, board_cfg, tc).built:
            raise RuntimeError(f"{app} did not build")

    class _Args:
        pass

    a = _Args()
    a.build = False
    a.port = None
    a.board = board
    a.image_only = True
    a.no_init = False
    a.out_dir = build_dir
    a.profile = {"name": "qemu-shell", "board": board, "apps_flash": list(APPS),
                 "init_flash": [{"path": "/bin/uart_shell.dap", "restart": "always"}]}
    cmd_flashimg(a)
    return _write_flash_image(build_dir, board, build_dir / "sysbin.bin", "shell")


def run(plugin, arch, cpu, board_cfg, board: str, build_dir: Path,
        psram_mb: int) -> tuple[int, str]:
    """Run the session; (0, "") when every step held, else (exit code, what failed)."""
    from .qemu import EXIT_ASSERT, EXIT_BUILD, EXIT_CONFIG, EXIT_PANIC, EXIT_TIMEOUT, pick_gdb_port
    from .toolchain.esp_idf import qemu_psram_args

    print("\nShell session: uart_shell over the serial line…")
    try:
        image = _stage_image(board, build_dir, plugin, arch, cpu, board_cfg)
    except RuntimeError as exc:
        return EXIT_BUILD, str(exc)
    efuse = build_dir / "qemu_efuse.bin"
    qemu_bin = plugin.find_qemu()
    if not qemu_bin or not efuse.exists():
        return EXIT_CONFIG, f"no emulator or no {efuse.name} (the payloads write it first)"
    work = build_dir / "qemu_shell"
    work.mkdir(exist_ok=True)
    shutil.copy(efuse, work / "efuse.bin")

    server = socket.socket()
    server.bind(("127.0.0.1", 0))
    server.listen(1)
    cmdline = [str(qemu_bin), "-M", "esp32s3", "-m", "32M",
               "-drive", f"file={image},if=mtd,format=raw",
               "-drive", f"file={work / 'efuse.bin'},if=none,format=raw,id=efuse",
               "-global", "driver=nvram.esp32s3.efuse,property=drive,value=efuse",
               "-global", "driver=timer.esp32s3.timg,property=wdt_disable,value=true",
               "-gdb", f"tcp::{pick_gdb_port()}", "-nic", "none", "-display", "none",
               "-monitor", "none", "-serial", f"tcp:127.0.0.1:{server.getsockname()[1]}"]
    cmdline += shlex.split(qemu_psram_args(psram_mb))
    proc = subprocess.Popen(cmdline, stdout=open(work / "qemu.out", "w"), stderr=subprocess.STDOUT)
    failures: list[str] = []
    port = None
    try:
        server.settimeout(30)
        conn, _ = server.accept()
        port = _Port(conn)
        banner = _until(port, b"uart_shell --", BOOT_S)
        if b"uart_shell --" not in banner:
            tail = bytes(port.log[-600:]).decode(errors="replace")
            panic = "assert failed" in tail or "Guru Meditation" in tail or "abort()" in tail
            return (EXIT_PANIC if panic else EXIT_TIMEOUT), f"no prompt within {BOOT_S:g} s: {tail[-300:]!r}"
        time.sleep(3)

        def expect(label: str, out: bytes, needle: bytes) -> None:
            if needle not in out:
                failures.append(f"{label}: {needle.decode()!r} not in {out[-200:]!r}")

        expect("stty", _command(port, "stty"), b"speed 115200 baud")
        expect("tty", _command(port, "echo $TTY"), b"/dev/uart0")
        expect("ls", _command(port, "ls /bin"), b"uart_shell")
        meminfo = _command(port, "cat /proc/meminfo")
        peak = re.search(rb"BootStackPeak: +(\d+)", meminfo)
        print(f"  boot stack peak: {peak.group(1).decode() if peak else 'not reported'} B")

        for baud in RB_BAUDS:
            files = [(f"f{seed}_{baud}.bin", random.Random(seed).randbytes(n)) for seed, n in RB_FILES]
            port.write(f"cd /data && stty {baud} && rb -y; stty 115200\r".encode())
            result = xymodem.Sender(port).send_batch(files)
            if result.failed:
                failures.append(f"rb at {baud}: {result.failed}")
            time.sleep(3)
            names = " ".join(f"/data/{n}" for n, _ in files)
            out = _command(port, f"sha256sum {names}", 40)
            for name, data in files:
                if hashlib.sha256(data).hexdigest().encode() not in out:
                    failures.append(f"rb at {baud}: digest of {name} differs")

        expect("stty after rb", _command(port, "stty"), b"speed 115200 baud")
        port.write(b"x" * 4000)
        time.sleep(3)
        port.write(b"\x03")
        _until(port, b"]$ ", 10)
        expect("after a flood", _command(port, "echo after-flood"), b"after-flood\r\n")
        _command(port, "echo hello > /data/t")
        port.write(b"tail -f /data/t\r")
        time.sleep(CMD_START_S)
        port.write(b"\x03")
        if b"]$ " not in _until(port, b"]$ ", 10):
            failures.append("Ctrl-C over tail -f: no prompt within 10 s")
        expect("after tail", _command(port, "echo after-tail"), b"after-tail\r\n")
        # `cat` with no file reads the console itself and races the shell for a Ctrl-C (the same on
        # either UART back end), so it is last and only proves that what is typed reaches it.
        port.write(b"cat\r")
        time.sleep(CMD_START_S)
        port.write(b"typed-into-cat\r")
        got = _until(port, b"typed-into-cat\r\ntyped-into-cat", 10)
        expect("cat reads fd 0", got, b"typed-into-cat")
    finally:
        proc.kill()
        proc.wait()
        if port is not None:
            (work / "serial.log").write_bytes(bytes(port.log))
        server.close()

    if failures:
        for line in failures:
            print(f"  [FAIL] {line}")
        return EXIT_ASSERT, "; ".join(failures)[:400]
    print("  [ ok ] prompt, stty, rb x2 at two rates with equal digests, a flood, Ctrl-C over tail, input reaching cat")
    return 0, ""


if __name__ == "__main__":
    sys.exit("run it through `dbt qemu`")
