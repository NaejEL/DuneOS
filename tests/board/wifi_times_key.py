"""Gives two boards the same random passphrase for the test network of the wifi-times-* scripts.

    PYTHONPATH=tools tools/.dbt-venv/bin/python tests/board/wifi_times_key.py --ap 3-2 --station 3-4

Each board gets the line of its own configuration file in /tmp/wifi-times.key, which a reboot erases: run the scripts
with --no-reset. The passphrase is made here for each run and is neither printed nor kept.
"""
import argparse
import secrets
import sys

KEY_FILE = "/tmp/wifi-times.key"
KEY_BYTES = 16  # 32 hexadecimal digits: hostapd.conf takes 8 to 63 characters


def lines(passphrase):
    return {"ap": f"wpa_passphrase={passphrase}", "station": f'psk="{passphrase}"'}


def main():
    from dbt import shell

    p = argparse.ArgumentParser()
    p.add_argument("--ap", required=True, metavar="PATH", help="USB port of the access point's board")
    p.add_argument("--station", required=True, metavar="PATH", help="USB port of the station's board")
    ports = vars(p.parse_args())
    for role, line in lines(secrets.token_hex(KEY_BYTES)).items():
        args = argparse.Namespace(usb=ports[role], no_reset=True)
        seams = shell.make_seams()
        try:
            with shell._session(args, seams) as session:
                session.open()
                result = session.run(f"echo '{line}' > {KEY_FILE}")
        except shell.ShellError as exc:
            sys.exit(f"{role}: {exc}")
        if result.outcome != "ok" or result.status != 0:
            sys.exit(f"{role}: could not write {KEY_FILE}")
        print(f"{role}: ready")


if __name__ == "__main__":
    main()
