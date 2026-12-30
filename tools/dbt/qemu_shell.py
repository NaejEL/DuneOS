"""The shell session of `dbt qemu` (HAL-LL-01 LL-6): the real uart_shell on the emulated UART.

The payloads of qemu.py boot one app and read what it prints. This one boots the shipped
uart_shell as the board's service and drives it over the serial line from the PC, the way the
M5Stack Core is driven: the prompt, `stty`, an XMODEM/YMODEM `rb` of 5000 and 70000 bytes at 460800
and at 115200 baud with the digests compared, 4000 bytes of input nobody asked for, and Ctrl-C
over `tail -f`. Since the kernel owns the console as a terminal (ADR 087) a command that reads it
(`cat` with no file) is driven too: Ctrl-C ends `cat` twenty times in a row with status 130, ends
`sleep 100` under 4000 bytes of input, a pipeline and a loop, also when it is typed while their programs
are being loaded, leaves a job running, and what is typed
during `sleep 3` runs after it. Losing a byte or the prompt on that line is the regression it exists for.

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

APPS = ("uart_shell", "rb", "stty", "sha256sum", "ls", "cat", "tail", "sleep", "wc", "rm",
        "killall", "dmesg", "test_posix_libc", "test_fault")
PSRAM_APPS = ("sh",)   # a board with PSRAM runs `while` and `for` through /bin/sh
EARLY_S = (0.0, 0.05, 0.15, 0.4)   # after Enter: while the programs of the line are being loaded, wherever that falls
PROMPT_S = 3.0         # every Ctrl-C step ends at a prompt within this
BOOT_S = 90.0
CMD_START_S = 8.0
RB_BAUDS = (460800, 115200)
RB_FILES = ((1, 5000), (2, 70000))
CONTROL_BYTES = (0x03, 0x04, 0x0D, 0x11, 0x13, 0x15, 0x7F)   # Ctrl-C, Ctrl-D, CR, XON, XOFF, Ctrl-U, DEL: all data to rb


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


def _command(port: _Port, text: str, seconds: float = 30.0) -> bytes:
    """Type `text` and read up to the prompt that follows it: a slow emulator is waited for."""
    port.write(text.encode() + b"\r")
    end = time.time() + seconds
    out = b""
    while time.time() < end:
        port.timeout = 0.3
        data = port.read(4096)
        out += data
        if not data and out.partition(b"\r\n")[2].endswith(b"]$ "):
            break
    return out


def _stage_image(board: str, build_dir: Path, plugin, arch, cpu, board_cfg, psram_mb: int = 0) -> Path:
    from .builder import build_single
    from .flashimg import cmd_flashimg
    from .qemu import _write_flash_image

    tc = plugin.find_compiler(arch, cpu)
    apps = APPS + (PSRAM_APPS if psram_mb else ())
    for app in apps:
        base = DUNEOS_ROOT / "apps" / "system"
        path = base / app if app == "uart_shell" else base / "bin" / app
        if app.startswith("test_"):
            path = DUNEOS_ROOT / "apps" / "user" / app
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
    a.profile = {"name": "qemu-shell", "board": board, "apps_flash": list(apps),
                 "init_flash": [{"path": "/bin/uart_shell.dap", "restart": "always"}]}
    cmd_flashimg(a)
    return _write_flash_image(build_dir, board, build_dir / "sysbin.bin", "shell")


def _status(port: _Port) -> bytes:
    return _command(port, "echo $?")


def _interrupt(port: _Port, failures: list[str], label: str, started: str, typed: bytes = b"",
               wait: float = 1.0) -> None:
    """Type `started`, then `typed`, wait, press Ctrl-C: a prompt within PROMPT_S and status 130."""
    port.write(started.encode() + b"\r")
    time.sleep(CMD_START_S / 4)
    if typed:
        port.write(typed)
    time.sleep(wait)
    _press(port, failures, label)


def _interrupt_early(port: _Port, failures: list[str], label: str, started: str) -> None:
    """Ctrl-C at once and a little later: the line ends the same way whatever had started by then."""
    for delay in EARLY_S:
        port.write(started.encode() + b"\r")
        _until(port, b"\r\n", 10)      # the shell has left its line editor, where the key is not a signal
        time.sleep(delay)
        _press(port, failures, f"{label} after {delay:g} s")


def _press(port: _Port, failures: list[str], label: str) -> None:
    port.write(b"\x03")
    seen = _until(port, b"^C", PROMPT_S)          # the redraw of the typed line holds a prompt already
    if b"^C" not in seen or b"]$ " not in seen.split(b"^C", 1)[1] + _until(port, b"]$ ", PROMPT_S):
        failures.append(f"{label}: no prompt within {PROMPT_S:g} s of Ctrl-C")
        _until(port, b"]$ ", 10)
        return
    if b"130" not in _status(port):
        failures.append(f"{label}: status is not 130")


def _tmp_scenarios(port: _Port, failures: list[str], psram: bool) -> None:
    """Commands start whatever /tmp holds, leave nothing there, and a writer nobody reads stops when asked."""
    many = [f"/tmp/e{i}" for i in range(24)]
    for name in many:
        _command(port, f"echo line > {name}")
    run = "cat /tmp/e23 | cat | wc -l"
    if psram:
        _command(port, f"echo '{run}' > /tmp/e.sh")
        run = "sh /tmp/e.sh"
    for _ in range(3):
        out = _command(port, run)
        if not re.search(rb"\n *1\r\n", out):
            failures.append(f"24 files in /tmp: `{run}` gave {out[-160:]!r}")
            break
    listing = _command(port, "ls -a /tmp")
    if b"e23" not in listing or b"exec_args" in listing:
        failures.append(f"/tmp after those commands: {listing[-300:]!r}")
    for i in range(0, len(many), 8):
        _command(port, "rm " + " ".join(many[i:i + 8]))
    if psram:
        _command(port, "echo 'cat /bin/uart_shell.dap | sleep 30' > /tmp/e.sh")
        _command(port, "sh /tmp/e.sh &")        # a pipeline with a `&` of its own would be waited for
        time.sleep(3)
        _command(port, "killall cat")
        time.sleep(3)
        log = _command(port, "dmesg | tail -n 6")
        if b"'cat' stopped at a safe point" not in log:
            failures.append(f"cat into a pipe nobody reads, then killall: {log[-300:]!r}")
        _command(port, "killall sleep")


def _ctrl_c_scenarios(port: _Port, failures: list[str]) -> None:
    for i in range(20):
        _interrupt(port, failures, f"cat #{i + 1}", "cat", b"some text")
    _interrupt(port, failures, "sleep 100 under input", "sleep 100", b"x" * 4000)
    _interrupt(port, failures, "cat | wc", "cat | wc", b"line")
    _interrupt(port, failures, "while loop", "while true; do sleep 1; done")
    _interrupt_early(port, failures, "cat | sleep 100", "cat | sleep 100")
    _interrupt_early(port, failures, "a loop of short programs", "while true; do sleep 0 | wc; done")
    _interrupt_early(port, failures, "a loop of built-ins", "while true; do true; done")
    _command(port, "sleep 60 &")
    _interrupt(port, failures, "cat beside a job", "cat")
    if b"sleep" not in _command(port, "jobs"):
        failures.append("jobs: the background sleep is gone after Ctrl-C")
    _command(port, "kill %1")
    _command(port, "cat &")
    if b"\r\nok\r\n" not in _command(port, "echo ok"):
        failures.append("cat &: `echo ok` is not answered")
    port.write(b"sleep 3\recho ahead\r")
    out = _until(port, b"ahead\r\n", 10)
    if b"ahead" not in out:
        failures.append("typed during sleep 3: `echo ahead` never ran")


def run(plugin, arch, cpu, board_cfg, board: str, build_dir: Path,
        psram_mb: int) -> tuple[int, str]:
    """Run the session; (0, "") when every step held, else (exit code, what failed)."""
    from .qemu import EXIT_ASSERT, EXIT_BUILD, EXIT_CONFIG, EXIT_PANIC, EXIT_TIMEOUT, pick_gdb_port
    from .toolchain.esp_idf import qemu_psram_args

    print("\nShell session: uart_shell over the serial line…")
    try:
        image = _stage_image(board, build_dir, plugin, arch, cpu, board_cfg, psram_mb)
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
        expect("tty", _command(port, "echo $TTY"), b"/dev/ttyS0")
        expect("ls", _command(port, "ls /bin"), b"uart_shell")
        libc = _command(port, "test_posix_libc", 30)
        failures += [f"test_posix_libc: {line.decode(errors='replace').strip()}"
                     for line in libc.splitlines() if line.startswith(b"FAIL")]
        expect("test_posix_libc", libc, b"checks, 0 failed")
        meminfo = _command(port, "cat /proc/meminfo")
        peak = re.search(rb"BootStackPeak: +(\d+)", meminfo)
        print(f"  boot stack peak: {peak.group(1).decode() if peak else 'not reported'} B")

        _tmp_scenarios(port, failures, psram_mb > 0)

        for _ in range(3):
            _command(port, "test_fault")
        if b"\r\n0\r\n" in _status(port) or port.log.count(b"'test_fault' CPU exception: cause=29") != 3:
            failures.append("a program that faults: not killed each time, or a status of 0")
        expect("after a program that faulted", _command(port, "echo still-here"), b"still-here\r\n")

        for baud in RB_BAUDS:
            files = [(f"f{seed}_{baud}.bin", random.Random(seed).randbytes(n)) for seed, n in RB_FILES]
            files.append((f"ctl_{baud}.bin", bytes(CONTROL_BYTES) * 40 + random.Random(3).randbytes(300)))
            port.write(f"cd /data && stty {baud} && rb -y; stty 115200\r".encode())
            result = xymodem.Sender(port).send_batch(files)
            if result.failed:
                failures.append(f"rb at {baud}: {result.failed}")
            time.sleep(3)
            names = " ".join(f"/data/{n}" for n, _ in files)
            out = _command(port, f"sha256sum {names}", 40)
            for name, data in files:
                got = re.search(rb"([0-9a-f]{64})  /data/" + re.escape(name.encode()), out)
                if not got:
                    failures.append(f"rb at {baud}: sha256sum gave no digest of {name}")
                elif got[1].decode() != hashlib.sha256(data).hexdigest():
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
        _ctrl_c_scenarios(port, failures)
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
    print("  [ ok ] prompt, stty, a program that faults, rb x2 at two rates with equal digests, a flood, Ctrl-C over tail, cat, sleep, a pipeline and a loop")
    return 0, ""


if __name__ == "__main__":
    sys.exit("run it through `dbt qemu`")
