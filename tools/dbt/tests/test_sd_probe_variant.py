"""--sd-probe builds in its own directory; an ambient DUNEOS_SD_PROBE never reaches the ordinary one."""
import os
import sys
from argparse import Namespace
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import kernel  # noqa: E402


def _seen(args):
    seen = []

    @kernel._overlay_env
    def fn(a):
        seen.append(os.environ.get(kernel.SD_PROBE_ENV))
    fn(args)
    return seen[0]


def test_the_probe_variable_is_set_only_by_the_flag(monkeypatch):
    monkeypatch.delenv(kernel.SD_PROBE_ENV, raising=False)
    assert _seen(Namespace(sd_probe=True)) == "1"
    assert kernel.SD_PROBE_ENV not in os.environ


def test_an_ambient_variable_never_reaches_the_ordinary_build(monkeypatch):
    monkeypatch.setenv(kernel.SD_PROBE_ENV, "1")
    assert _seen(Namespace(sd_probe=False)) is None
    assert os.environ[kernel.SD_PROBE_ENV] == "1"


def test_the_probe_has_a_build_directory_of_its_own():
    from dbt.builddir import kernel_build_dir
    assert kernel_build_dir("m5stack-cardputer", kernel.SD_PROBE_VARIANT).name == \
        "build-m5stack-cardputer.sd-probe"
