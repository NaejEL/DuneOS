#!/usr/bin/env python3
"""Build, flash and read the stock ESP-IDF reference of the network ledger (see README.md)."""

import argparse
import re
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
sys.path.insert(0, str(HERE.parent))

from dbt import serial_ports  # noqa: E402
from dbt.toolchain import _esp_idf_env as idf  # noqa: E402
from dbt.toolchain import esp_idf as esp_idf_plugin  # noqa: E402

# The keys that shape the network stacks' RAM. Everything else of DuneOS's configuration (drivers,
# partitions, console) is not part of what the comparison measures.
STACK_KEYS = re.compile(r"^CONFIG_(LWIP_|ESP_WIFI_|ESP_NETIF)")

MODES = ("sta", "ap")


def derive_kconfig(*fragments: str) -> str:
    """The lwIP, WiFi and netif lines of the given Kconfig fragments, later ones winning."""
    chosen: dict[str, str] = {}
    for text in fragments:
        for line in text.splitlines():
            line = line.strip()
            if "=" not in line or line.startswith("#"):
                continue
            key = line.split("=", 1)[0]
            if STACK_KEYS.match(key):
                chosen[key] = line
    return "".join(f"{chosen[k]}\n" for k in sorted(chosen))


USB_CONSOLE_TARGETS = ("esp32s3", "esp32c3", "esp32c6", "esp32h2")


def console_defaults(target: str) -> str:
    """Where the NETREF lines come out: the chip's USB-Serial/JTAG where it has one (the
    CardPuter has no UART header), otherwise the UART (the Core's USB bridge)."""
    if target in USB_CONSOLE_TARGETS:
        return "CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y\n"
    return "CONFIG_ESP_CONSOLE_UART_DEFAULT=y\n"


def board_target(board: str) -> str:
    target = REPO / "boards" / board / "idf_target.txt"
    if not target.is_file():
        raise SystemExit(f"netref: {target} is missing, run `python3 tools/dbt.py bspgen "
                         f"{board}`")
    return target.read_text(encoding="utf-8").strip()


def derived_defaults(board: str) -> str:
    fragment = REPO / "boards" / board / "sdkconfig.board"
    if not fragment.is_file():
        raise SystemExit(f"netref: {fragment} is missing, run `python3 tools/dbt.py bspgen "
                         f"{board}`")
    return derive_kconfig((REPO / "sdkconfig.defaults").read_text(encoding="utf-8"),
                          fragment.read_text(encoding="utf-8"))


def default_build_root() -> Path:
    return REPO.parent / "_tmp" / "wt"


def build_args(build: Path, defaults: Path, mode: str) -> list[str]:
    return ["-C", str(HERE), "-B", str(build),
            "-D", f"SDKCONFIG={build / 'sdkconfig'}",
            "-D", f"SDKCONFIG_DEFAULTS={HERE / 'sdkconfig.defaults'};{defaults}",
            "-D", f"NETREF_MODE={mode}"]


def reset_flags(port: str, records=None) -> list[str]:
    """esptool's reset options for `port`, the ones dbt's own flashes use: a USB-Serial-JTAG
    chip leaves through a watchdog reset, because the default hard reset can leave it in its ROM
    loader with USB protocol errors, and only a manual reset recovers it."""
    found = serial_ports.list_records() if records is None else records
    return serial_ports.resolve_port(found, port, None, None, "posix").reset_args()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--board", required=True, help="a board under boards/ (its generated files must exist)")
    ap.add_argument("--port", help="serial port; required unless --build-only")
    ap.add_argument("--mode", choices=(*MODES, "both"), default="both")
    ap.add_argument("--seconds", type=int, default=40)
    ap.add_argument("--build-only", action="store_true")
    ap.add_argument("--build-root", type=Path, default=default_build_root(),
                    help="scratch directory for the builds (never /tmp)")
    args = ap.parse_args()
    if not args.build_only and not args.port:
        ap.error("--port is required unless --build-only")

    root = idf.find_idf_root()
    if root is None:
        print("netref: no ESP-IDF found (see dbt's setup)", file=sys.stderr)
        return 1
    env = idf.build_idf_env(root)
    env["IDF_TARGET"] = board_target(args.board)
    python = idf.idf_python(root) or Path(sys.executable)
    idf_py = [str(python), str(root / "tools" / "idf.py")]

    for mode in (MODES if args.mode == "both" else (args.mode,)):
        build = args.build_root / f"netref-{args.board}-{mode}"
        build.mkdir(parents=True, exist_ok=True)
        defaults = build / "sdkconfig.stack"
        defaults.write_text(derived_defaults(args.board) + console_defaults(board_target(args.board)),
                            encoding="utf-8")

        if subprocess.run(idf_py + build_args(build, defaults, mode) + ["build"], env=env).returncode != 0:
            return 1
        if args.build_only:
            continue

        flags = reset_flags(args.port)
        if flags:
            if esp_idf_plugin._flash_kernel_esptool(build, args.port, 460800, flags) != 0:
                return 1
        elif subprocess.run(idf_py + build_args(build, defaults, mode) + ["-p", args.port, "flash"],
                            env=env).returncode != 0:
            return 1

        import serial  # pyserial is a dbt dependency

        print(f"netref: {args.board} {mode}")
        with serial.Serial(args.port, 115200, timeout=1) as port:
            port.dtr = False
            port.rts = False
            deadline = time.time() + args.seconds
            while time.time() < deadline:
                line = port.readline().decode("utf-8", "replace").strip()
                if line.startswith("NETREF"):
                    print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
