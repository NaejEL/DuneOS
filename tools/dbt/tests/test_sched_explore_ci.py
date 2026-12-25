"""The bounded explorer is a CI job of its own, and `make test` runs only a smoke pass of it.

lib/sched is proven by `make sched-explore-fast` (every schedule up to two forced preemptions) and
`make sched-guard`; both take minutes, so they stay out of the ordinary `make test` that every builder runs.
What keeps a change of lib/sched from skipping them is that ci.yml runs them on every push and pull request,
with no path filter. Tracked files only (the root conftest refuses a gitignored path).
"""

import re
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
CI_YML = REPO_ROOT / ".github" / "workflows" / "ci.yml"
EXPLORE_MK = REPO_ROOT / "tests" / "host" / "sched" / "explore.mk"
EXPLORE_C = REPO_ROOT / "tests" / "host" / "sched" / "explore" / "test_dsched_explore.c"


def _jobs_running(target, workflow=None):
    wf = workflow if workflow is not None else yaml.safe_load(CI_YML.read_text(encoding="utf-8"))
    found = []
    for name, job in wf["jobs"].items():
        for step in job.get("steps", []):
            run = step.get("run", "")
            if re.search(r"make\s+-C\s+tests/host\s+%s\b" % re.escape(target), run):
                found.append((name, job, step))
    return found


def test_the_bounded_explorer_and_the_guard_run_in_ci():
    for target in ("sched-explore-fast", "sched-guard", "sched-random"):
        assert _jobs_running(target), "ci.yml runs no `make -C tests/host %s`: a change of lib/sched would go unproved" % target


def test_those_jobs_are_not_skipped_by_a_condition_or_a_path_filter():
    wf = yaml.safe_load(CI_YML.read_text(encoding="utf-8"))
    triggers = wf.get("on", wf.get(True))
    for event in ("push", "pull_request"):
        assert "paths" not in triggers[event] and "paths-ignore" not in triggers[event]
    for target in ("sched-explore-fast", "sched-guard", "sched-random"):
        for name, job, step in _jobs_running(target):
            assert "if" not in job and "if" not in step, "job %s may skip %s" % (name, target)
            assert "continue-on-error" not in job and "continue-on-error" not in step


def test_the_proof_has_no_way_to_pass_by_being_removed_from_ci():
    broken = {"jobs": {"x": {"steps": [{"run": "make -C tests/host test"}]}}}
    assert _jobs_running("sched-explore-fast", broken) == []


def test_make_test_runs_the_explorer_as_a_smoke_pass_only():
    mk = EXPLORE_MK.read_text(encoding="utf-8")
    assert re.search(r"^TESTS \+= \$\(SCHED_EXPLORE_BINS\)", mk, re.M)
    src = EXPLORE_C.read_text(encoding="utf-8")
    assert 'argc > 1 ? argv[1] : "smoke"' in src
