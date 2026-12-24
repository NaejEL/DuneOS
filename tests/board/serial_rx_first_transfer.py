"""SERIAL-RX-01, the first real transfer to an M5Stack Core, with nothing of the board overwritten.

    PYTHONPATH=tools tools/.dbt-venv/bin/python tests/board/serial_rx_first_transfer.py [--port DEV | --usb LOCATION]

Run it with the dbt venv's Python (pyserial lives there), not with -I: that flag drops PYTHONPATH.

It writes four files into /sd/serial-rx-test, a folder it creates itself and refuses to reuse,
sends them with `rb` (no -y: nothing is replaced) at 460800 baud, reads each one back with
`sha256sum` on the board, checks that no `.part` file is left and that the line is at 115200,
then removes that folder and nothing else. The deploy manifest, /data and every other file of
the card are never named. Exit status 0 when every checksum matches. Opening the port resets
the board, as `dbt shell` does.
"""
import argparse
import hashlib
import os
import random
import sys

TEST_DIR = "/sd/serial-rx-test"


def payload():
    rng = random.Random(20261224)
    return [
        ("a.bin", rng.randbytes(5000)),
        ("note.txt", b"serial-rx-01 first transfer\n" * 12),
        ("sub/deep/c.bin", rng.randbytes(70000)),
        ("sub/trailing.bin", rng.randbytes(1997) + b"\x1a\x1a\x1a"),
    ]


def run_transfer(link, files, say, baud=460800, expect_board="m5stack-core"):
    """Returns (ok, report lines). `link` is dbt's SessionLink (or a fake with the same calls)."""
    report = []

    def check(label, ok, detail=""):
        report.append(f"{'PASS' if ok else 'FAIL'}  {label}{(': ' + detail) if detail else ''}")
        return ok

    link.open()
    try:
        out, status = link.run("cat /board.info")
        if not check("board is a Core", status == 0 and f"board: {expect_board}" in out, out.strip()[:60]):
            return False, report
        out, status = link.run("cat /proc/mounts")
        if not check("card mounted on /sd", any(ln.split()[1:2] == ["/sd"] for ln in out.splitlines())):
            return False, report
        _, status = link.run(f"ls {TEST_DIR}")
        if not check("test folder is absent", status != 0, "it exists: remove it by hand first"):
            return False, report
        free_before, _ = link.run("free")
        _, status = link.run(f"mkdir {TEST_DIR}")
        if not check("test folder created", status == 0):
            return False, report

        try:
            command = f"cd {TEST_DIR} && stty {baud} && rb; stty 115200"
            result = link.send_batch(command, files, baud, fallback=f"cd {TEST_DIR} && rb")
            link.run("cd /")
            blocks = max(result.blocks, 1)
            check("no file reported failed", not result.failed, str(result.failed))
            say(f"{result.blocks} blocks, {result.resent} resent ({100.0 * result.resent / blocks:.2f} %), "
                f"{result.seconds:.1f} s")

            names = [n for n, _ in files]
            out, _ = link.run("sha256sum " + " ".join(f"{TEST_DIR}/{n}" for n in names))
            have = {}
            for line in out.splitlines():
                parts = line.split()
                if len(parts) == 2 and parts[1].startswith(TEST_DIR + "/"):
                    have[parts[1][len(TEST_DIR) + 1:]] = parts[0]
            for name, data in files:
                check(f"checksum of {name} ({len(data)} B)", have.get(name) == hashlib.sha256(data).hexdigest())
            out, _ = link.run(f"find {TEST_DIR} -name '*.part'")
            check("no temporary file left", ".part" not in out, out.strip())
            out, _ = link.run("stty")
            check("line back at 115200", "speed 115200 baud" in out, out.strip()[:60])
            free_after, _ = link.run("free")
            say("free before:\n" + free_before.strip() + "\nfree after:\n" + free_after.strip())
        finally:
            link.run(f"rm -r {TEST_DIR}")
            out, status = link.run(f"ls {TEST_DIR}")
            check("test folder removed", status != 0)
    finally:
        link.close()
    return all(ln.startswith("PASS") for ln in report), report


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--port")
    ap.add_argument("--usb")
    ap.add_argument("--baud", type=int, default=460800)
    args = ap.parse_args(argv)

    from dbt import serial_ports as SP
    from dbt import shell as SH
    from dbt.serialtarget import SessionLink, pick_port

    seams = SH.make_seams()

    def locate():
        records = seams.list_records()
        if args.usb:
            return SP.resolve_usb(records, args.usb)
        return pick_port(records, args.port, SP.read_port_file(), os.environ.get("DUNEOS_PORT"))

    ok, report = run_transfer(SessionLink(locate, seams), payload(), print, baud=args.baud)
    print("\n".join(report))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
