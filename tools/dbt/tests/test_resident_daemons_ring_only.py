"""A daemon that stays loaded sends its faults to the kernel ring and keeps no log file.

On Linux a daemon hands its lines to syslog and `syslogd` alone writes them; `dlog.c` (an own
file on the card, the date, the host name, the rotation) costs about 1000 B of exec pool in each
daemon, which the CardPuter does not have. A resident daemon links `$SDK/log/dlog_ring.c`
(warnings and errors to /dev/kmsg, nothing else) or nothing at all.

Tracked content is read from the git index (LEG-38): `git add` before running the suite.
"""

import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

RESIDENT_DAEMONS = (
    "wpa_supplicant", "ntpd", "telnetd", "kb_iomatrix", "hostapd", "dnsmasq",
    "syslogd", "battery_daemon", "iconcache",
)

FILE_LOGGER = "$SDK/log/dlog.c"


def _manifest(app):
    path = f"apps/system/{app}/duneos.yaml"
    blob = subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"], capture_output=True,
                          check=True).stdout.decode()
    return yaml.safe_load(blob)


def test_no_resident_daemon_links_the_file_logger():
    offenders = [app for app in RESIDENT_DAEMONS
                 if FILE_LOGGER in (_manifest(app).get("sources") or [])]
    assert not offenders, (
        f"{offenders} list {FILE_LOGGER}: a resident daemon links $SDK/log/dlog_ring.c instead "
        "(its lines go to the ring and syslogd copies them to the card)")


def test_the_daemons_of_the_list_exist_and_build_from_sources():
    for app in RESIDENT_DAEMONS:
        assert _manifest(app)["name"] == app
