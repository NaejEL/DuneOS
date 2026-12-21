"""NET-RAM-01 AC8, AC13, AC15, AC16 — the tuning overlay never reaches a default build, the
Phase 34 rule is written down, and the wiki page is published.

Reads the git index (LEG-38) and enters through the modules, never through tools/dbt.py.
"""

import os
import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import kernel  # noqa: E402


def _show(path: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


def _tracked(prefix: str) -> list[str]:
    out = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files", prefix],
                         capture_output=True, text=True, check=True).stdout
    return out.split()


def test_the_probe_overlay_is_selected_by_an_environment_variable_only():
    setup = _show("platform/esp_idf/setup.cmake")
    assert "sdkconfig.net-ram-probe" in setup
    assert re.search(r"DUNEOS_NET_RAM_PROBE", setup)
    assert re.search(r'NOT\s+"\$ENV\{DUNEOS_NET_TUNE\}"\s+STREQUAL\s+""', setup)


def test_the_probe_overlay_only_turns_statistics_the_region_dump_the_alloc_hook_and_heap_tracing_on():
    lines = [ln for ln in _show("sdkconfig.net-ram-probe").splitlines()
             if ln.strip() and not ln.lstrip().startswith("#")]
    assert lines == ["CONFIG_LWIP_STATS=y", "CONFIG_DUNEOS_HEAP_REGION_DUMP=y", "CONFIG_HEAP_USE_HOOKS=y",
                     "CONFIG_HEAP_TRACING_STANDALONE=y", "CONFIG_HEAP_TRACING_STACK_DEPTH=4"]


def test_a_variant_resolves_to_its_fragment_and_the_probe_to_its_switch():
    rel, env = kernel.net_tune_overlay("dyn_rx_4")
    assert rel == "tests/board/net_tune/dyn_rx_4.defaults"
    assert env == {kernel.NET_TUNE_ENV: rel}
    rel, env = kernel.net_tune_overlay(kernel.NET_TUNE_PROBE)
    assert rel == kernel.NET_TUNE_PROBE_OVERLAY
    assert env == {kernel.NET_TUNE_PROBE_ENV: "1"}


def test_an_unknown_variant_is_refused_with_the_known_ones():
    with pytest.raises(SystemExit) as exc:
        kernel.net_tune_overlay("no_such_variant")
    assert "dyn_rx_4" in str(exc.value)


def test_every_tracked_variant_is_listed_and_is_a_defaults_fragment():
    tracked = {Path(p).stem for p in _tracked("tests/board/net_tune") if p.endswith(".defaults")}
    assert tracked and tracked <= set(kernel.net_tune_variants())
    for name in tracked:
        body = _show(f"tests/board/net_tune/{name}.defaults")
        assert all(ln.startswith("#") or ln.startswith("CONFIG_") or not ln.strip()
                   for ln in body.splitlines()), name


def test_the_overlay_variables_are_cleared_around_a_default_build():
    seen = {}

    def fn(args):
        seen.update({k: os.environ.get(k) for k in kernel._OVERLAY_ENV})

    class Args:
        no_psram_exec = False
        net_tune = None

    prior = {k: os.environ.get(k) for k in kernel._OVERLAY_ENV}
    os.environ[kernel.NET_TUNE_ENV] = "tests/board/net_tune/dyn_rx_4.defaults"
    os.environ[kernel.NET_TUNE_PROBE_ENV] = "1"
    try:
        kernel._overlay_env(fn)(Args())
        assert set(seen.values()) == {None}
        assert os.environ[kernel.NET_TUNE_ENV].endswith("dyn_rx_4.defaults")
    finally:
        for k, v in prior.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v


def test_the_roadmap_states_the_ram_cost_rule_and_the_row_follows_net_core_01():
    roadmap = _show("project/roadmap/platform.md")
    assert "**RAM cost rule.**" in roadmap
    core = roadmap.index("**NET-CORE-01** — delivered")
    ram = roadmap.index("**NET-RAM-01**")
    svc = roadmap.index("**NET-SVC-01**")
    assert core < ram < svc


def test_the_planner_carries_the_rule_as_item_seven_outside_the_harness_blocks():
    planner = _show(".claude/agents/factory-planner.md")
    specifics = planner.split("## DuneOS specifics", 1)[1].split("<!-- rgkb:debut -->", 1)[0]
    assert re.search(r"^7\. RAM cost rule:", specifics, re.MULTILINE)


def test_the_wiki_page_is_in_the_nav_and_exists():
    nav = _show("mkdocs.yml").split("\nnav:", 1)[1]
    assert "dev/network-memory.md" in nav
    assert _show("docs/dev/network-memory.md").startswith("# ")
