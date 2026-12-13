# Inspection of the runs of a repository and its worktrees.
#
# The open runs nobody is moving (issue #11, point 3): `harness.py runs stuck`.
#
# A run is listed when its journal has not changed for `older_than_min` minutes
# and its state says it is not over: a cycle still `running` (waiting for its
# builder, or for its verifier), a successful cycle with delivery expected but
# never delivered, a ship-pr run that never opened its PR or never ended. The
# repository and every worktree that `git worktree list` knows are scanned:
# a child in a worktree journals there.
#
# The activation markers of the hooks, in the repository and every worktree (issue #21):
# `harness.py runs active`. A marker written in a worktree is otherwise invisible from the
# main tree; each one comes with the `deactivate --root <worktree>` command that removes it.
#
# The active cycles whose `Files scope` meets the scope of a cycle that starts
# (issue #10, point 6): `overlaps`, a warning of `factory-run start`.

from __future__ import annotations

import json
import re
import time
from pathlib import Path
from typing import Any, Dict, List, Optional

from . import factory, runs, scope, specfile, worktrees
from .worktrees import Run

CYCLE_SKILLS = ("factory-run", "lab-run")


def folders(run: Run, root: Path) -> List[Path]:
    """The run folders of the repository and of its worktrees, each once."""
    places = [Path(root)]
    try:
        places += [Path(item["path"]) for item in worktrees.listed(run) if item.get("path")]
    except worktrees.WorktreeError:
        pass
    seen, out = set(), []
    for place in places:
        key = worktrees._norm(place)
        if key in seen:
            continue
        seen.add(key)
        folder = place / runs.RUNS_DIR
        if folder.is_dir():
            out.append(folder)
    return out


def reason(state: Dict[str, Any]) -> Optional[str]:
    """Why a run is still open, or None when it is over (or never meant to go further)."""
    skill = state.get("skill")
    if state.get("stopped") or state.get("status") == "stopped":
        return None
    if skill in CYCLE_SKILLS:
        if state.get("status") == "running":
            expect = state.get("expect")
            if expect == factory.VERIFIER:
                return "the builder is done, the verifier was never launched"
            if state.get("chain_id"):
                return "cycle of a chained child still running (child abandoned or still working)"
            return "cycle running, waiting for its %s" % (expect or "next agent")
        if state.get("status") == "success" and skill == "factory-run" and not state.get("no_ship") \
                and not state.get("delivered") and (state.get("ship") or state.get("deliver_only")):
            return "approved, never delivered (H factory-run deliver)"
        return None
    if skill == "ship-pr":
        if state.get("gate_only") or state.get("merged"):
            return None
        if state.get("pr") is None:
            return "the PR was never opened"
        if state.get("exit") is None:
            return "PR #%s: review rounds not finished" % state["pr"]
        return "PR #%s: reviews done, not merged (left open, refused, or never decided)" % state["pr"]
    return None


def scan(run: Run, root: Path, older_than_min: float = 30.0, max_age_days: float = 14.0,
         now: Optional[float] = None) -> List[Dict[str, Any]]:
    """The open runs idle for at least `older_than_min` minutes, ignoring those idle for over `max_age_days`."""
    now = time.time() if now is None else now
    found: List[Dict[str, Any]] = []
    for folder in folders(run, root):
        for path in sorted(folder.glob("*.state.json")):
            journal_path = path.with_name(path.name[: -len(".state.json")] + ".jsonl")
            try:
                state = json.loads(path.read_text(encoding="utf-8"))
                moved = max(path.stat().st_mtime, journal_path.stat().st_mtime if journal_path.exists() else 0)
            except (OSError, ValueError):
                continue
            why = reason(state)
            idle = (now - moved) / 60.0
            if why is None or idle < older_than_min or idle > max_age_days * 24 * 60:
                continue
            found.append({"run": str(journal_path), "skill": state.get("skill"), "spec": state.get("spec"),
                          "idle_min": round(idle), "reason": why})
    return found


def active(run: Run, root: Path, now: Optional[float] = None) -> List[Dict[str, Any]]:
    """Issue #21: every entry of every activation marker of the repository and its worktrees, stale or not."""
    now = time.time() if now is None else now
    root = Path(root)
    found: List[Dict[str, Any]] = []
    for folder in folders(run, root):
        place = folder.parent.parent                       # <place>/.harness/runs
        for path in sorted((folder / "active").glob("*.json")):
            try:
                stack = json.loads(path.read_text(encoding="utf-8"))["stack"]
            except (OSError, ValueError, KeyError, TypeError):
                found.append({"worktree": str(place), "marker": str(path), "unreadable": True})
                continue
            session = None if path.stem == "project" else path.stem
            for entry in stack:
                if not isinstance(entry, dict):
                    continue
                # an absolute --run: `deactivate` resolves it against the cwd, not --root
                command = 'harness.py deactivate --root "%s" --run "%s"' % (place, place / str(entry.get("run")))
                if session:
                    command += ' --session "%s"' % session
                found.append({"worktree": str(place), "main": worktrees._norm(place) == worktrees._norm(root),
                              "session": session, "skill": entry.get("skill"), "run": entry.get("run"),
                              "phase": entry.get("phase"), "spec": entry.get("spec"),
                              "age_min": round((now - float(entry.get("started", now))) / 60.0),
                              "stale": scope.entry_is_stale(place, entry, now), "deactivate": command})
    return found


# ------------------------------------------------- overlapping active cycles (issue #10, point 6)

_WILD = re.compile(r"[*?\[]")


def _literal_prefix(glob: str) -> str:
    m = _WILD.search(glob)
    return glob if m is None else glob[: m.start()]


def globs_overlap(a: str, b: str) -> bool:
    """Whether two `Files scope` globs may name a common file (an approximation, meant for a warning)."""
    a, b = a.strip().removeprefix("./"), b.strip().removeprefix("./")
    if a == b:
        return True
    pa, pb = _literal_prefix(a), _literal_prefix(b)
    if pa == a and scope.matches(b, a) or pb == b and scope.matches(a, b):
        return True                                   # one is a plain path the other glob covers
    if pa != a and pb != b:
        return pa.startswith(pb) or pb.startswith(pa)  # two globs under a common folder
    return False


def overlaps(run: Run, root: Path, spec: str, perimeter: List[str], now: Optional[float] = None) -> List[Dict[str, Any]]:
    """The other active cycles (repository and worktrees, not stale) whose spec scope meets `perimeter`."""
    now = time.time() if now is None else now
    found: List[Dict[str, Any]] = []
    for folder in folders(run, root):
        for path in sorted(folder.glob("*.state.json")):
            try:
                state = json.loads(path.read_text(encoding="utf-8"))
                idle = now - path.stat().st_mtime
            except (OSError, ValueError):
                continue
            if state.get("skill") not in CYCLE_SKILLS or state.get("status") != "running" or state.get("stopped") \
                    or not state.get("spec") or idle > scope.STALE_SECONDS:
                continue
            try:
                text = (Path(state.get("root") or folder.parent.parent) / state["spec"]).read_text(encoding="utf-8")
            except OSError:
                continue
            theirs = specfile.parse(text)["perimeter"]
            pairs = [[a, b] for a in perimeter for b in theirs if globs_overlap(a, b)]
            if pairs:
                found.append({"run": str(path.with_name(path.name[: -len(".state.json")] + ".jsonl")),
                              "spec": state["spec"], "globs": pairs})
    return found
