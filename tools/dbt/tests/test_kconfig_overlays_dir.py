"""The repository root keeps one Kconfig file, sdkconfig.defaults; the opt-in overlays live in kconfig/.

Reads the git index (LEG-38), never the working tree.
"""

import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]


def _tracked() -> list[str]:
    out = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files"],
                         capture_output=True, text=True, check=True).stdout
    return out.splitlines()


def root_sdkconfig_files(tracked: list[str]) -> list[str]:
    return [p for p in tracked if "/" not in p and p.startswith("sdkconfig.")
            and p != "sdkconfig.defaults"]


def test_no_sdkconfig_overlay_at_the_root_but_sdkconfig_defaults():
    tracked = _tracked()
    assert "sdkconfig.defaults" in tracked
    assert root_sdkconfig_files(tracked) == [], "an overlay belongs in kconfig/"


def test_the_rule_names_a_stray_overlay():
    tracked = ["sdkconfig.defaults", "kconfig/sdkconfig.no-psram-exec", "sdkconfig.new-probe"]
    assert root_sdkconfig_files(tracked) == ["sdkconfig.new-probe"]
