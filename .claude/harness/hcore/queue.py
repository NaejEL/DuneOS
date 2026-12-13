# The spec queue: derived statuses, dependency order, sequential run (FQ-01 to FQ-10).
#
# - FQ-02: `scan` gives one row per specs/*.md of the current tree and of the
#   registered worktrees: id, title, status, approved, dependencies (and the
#   unsatisfied ones), priority, worktree, last run, interrupted.
# - FQ-03: derived statuses: merged (delivered on origin/<target>), delivered
#   (delivered here or in a worktree), in progress (run `running` updated less than
#   2 h ago), blocked (blocked with open questions), proposed (proposed, a blocked spec whose
#   questions are all answered, or an inactive ready one). A `running` run older than 2 h is
#   `interrupted` (its process died): the flag is kept on the row, and the spec takes the status of
#   its file again, so a new attempt can pick it (issue #33).
# - FQ-04: `Depends on` is resolved by file name or id prefix; an unknown
#   dependency or a cycle makes the specs concerned ineligible, with an error.
# - FQ-05: order = topological, then `Priority` (absent = last), then file name.
# - FQ-06: `next_spec` = first eligible spec: proposed, every dependency merged,
#   not attempted in this queue run.
# - FQ-07: one coordinator per repository (OS lock shared with the batch).
# - FQ-10: journal `.harness/runs/factory-queue-<ts>.jsonl`.
#
# Unattended long runs (issue #30):
# - `check` lists every wall at once before a run: policy, factory, clean tree,
#   claude and gh, billing variables, nothing to run, specs not approved, specs
#   that will stop at "verified" (manual `Delivered when:`) and the specs that
#   depend on them, a live cycle in the same tree.
# - A failed spec no longer stops the queue: its dependents stay ineligible, the
#   independent specs run; the queue stops after MAX_FAILURES_IN_A_ROW failures in
#   a row (something beyond one spec), and ends with a `child` stop listing them.
# - A child cut by a usage limit or an API error is retried after the reset time
#   it gives (else RETRY_WAIT_S), up to MAX_WAIT_S of waiting per spec.
# - A spec whose run was interrupted (a queue killed, a reboot) is eligible again.
# - `status` reads the latest queue run: alive or not, done, failed, current spec,
#   waiting until when, what is left and why.

from __future__ import annotations

import json
import os
import re
import time
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Set

from . import chain, journal, runs, scope, specfile, stops, stuck, worktrees
from .proc import Result

Run = Callable[..., Result]
MERGED, DELIVERED, IN_PROGRESS, BLOCKED, PROPOSED, READY = (
    "merged", "delivered", "in progress", "blocked", "proposed", "proposed (answers ready)")
VERIFIED = "verified (delivery to confirm)"     # cycle approved, `Delivered when:` not confirmed yet
STALE_SECONDS = 2 * 3600
RETRY_WAIT_S = 30 * 60              # a usage limit or an API error that gives no reset time
MAX_WAIT_S = 6 * 3600               # waiting allowed per spec; beyond, the spec counts as failed
MAX_FAILURES_IN_A_ROW = 3           # beyond one spec: stop instead of burning the whole queue
_LIMIT = re.compile(r"usage limit|rate.limit|hit your limit|limit reached|limit will reset|overloaded|"
                    r"\b(?:429|529)\b|API Error: 5\d\d", re.I)       # the child's own error fields
# free-form output (a test log, a spec about rate limiting): only the CLI's own wording
_LIMIT_OUTPUT = re.compile(r"usage limit reached|hit your limit|limit reached\|\d{9,11}|limit will reset|"
                           r"API Error: (?:429|5\d\d)\b", re.I)
_RESET_EPOCH = re.compile(r"limit reached\|(\d{9,11})")


def _read(path: Path) -> Optional[Dict[str, Any]]:
    try:
        return specfile.parse(path.read_text(encoding="utf-8-sig", errors="replace"))
    except OSError:
        return None


def _title(text: str, fallback: str) -> str:
    for line in text.splitlines():
        if line.startswith("# "):
            return line[2:].strip()
    return fallback


def merged_names(run: Run, target: str, names: List[str]) -> Set[str]:
    """Specs whose copy on origin/<target> is delivered (`git show`, no checkout)."""
    out: Set[str] = set()
    for name in names:
        shown = run(["git", "show", "origin/%s:specs/%s" % (target, name)])
        if shown.ok and specfile.parse(shown.out)["role"] == "delivered":
            out.add(name)
    return out


def last_run(root: Path, rel: str, now: float) -> Optional[Dict[str, Any]]:
    """Latest run of the current tree that worked on `rel` (FQ-02), with the 2 h rule (FQ-03)."""
    folder = Path(root) / runs.RUNS_DIR
    best: Optional[Dict[str, Any]] = None
    for path in sorted(folder.glob("*.state.json")) if folder.is_dir() else []:
        try:
            state = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        if state.get("spec") != rel:
            continue
        age = now - path.stat().st_mtime
        best = {"run": path.name[: -len(".state.json")] + ".jsonl", "status": state.get("status"),
                "interrupted": state.get("status") == "running" and age > STALE_SECONDS,
                "active": state.get("status") == "running" and age <= STALE_SECONDS}
    return best


def scan(run: Run, root: Path, target: str, fetch: bool = True, now: Optional[float] = None) -> Dict[str, Any]:
    """FQ-02 to FQ-05: rows in queue order, plus warnings and errors."""
    root = Path(root)
    now = time.time() if now is None else now
    warnings: List[str] = []
    if fetch:
        res = run(["git", "fetch", "origin", target])
        if not res.ok:
            warnings.append("git fetch origin %s failed: the local reference is used" % target)
    rows: Dict[str, Dict[str, Any]] = {}

    def add(path: Path, worktree: Optional[str]) -> None:
        try:
            text = path.read_text(encoding="utf-8-sig", errors="replace")
        except FileNotFoundError:
            return          # removed meanwhile (a merged worktree cleaned up by a batch slot)
        parsed = specfile.parse(text)
        name = path.name
        if name in rows and rows[name]["worktree"] is None:
            return          # the current tree wins over a worktree copy
        rows[name] = {"file": name, "id": path.stem, "title": _title(text, path.stem), "word": parsed["word"], "role": parsed["role"],
                      "approved": parsed["role"] == "ready", "depends_on": parsed["depends_on"],
                      "priority": parsed["priority"], "unanswered": parsed["unanswered"],
                      "worktree": worktree, "errors": list(parsed["errors"]),
                      "delivered_when": parsed["delivered_when"], "verified": parsed["verified"],
                      "perimeter": parsed.get("perimeter") or []}

    folder = root / "specs"
    for path in sorted(folder.glob("*.md")) if folder.is_dir() else []:
        add(path, None)
    try:
        for entry in worktrees.listing(run, root):
            wt_specs = Path(entry["path"]) / "specs"
            if entry.get("listed") and entry.get("state") == worktrees.STATE_ACTIVE and wt_specs.is_dir():
                for path in sorted(wt_specs.glob("*.md")):
                    add(path, entry["path"])
    except worktrees.WorktreeError:
        pass
    merged = merged_names(run, target, list(rows))
    for name, row in rows.items():
        run_info = last_run(root, "specs/" + name, now) if row["worktree"] is None else None
        row["last_run"] = run_info["run"] if run_info else None
        row["interrupted"] = bool(run_info and run_info["interrupted"])
        if name in merged:
            row["status"] = MERGED
        elif row["role"] == "delivered":
            row["status"] = DELIVERED
        elif run_info and run_info["active"]:
            row["status"] = IN_PROGRESS
        elif row["delivered_when"] and row["role"] == "ready" and (
                row["verified"] or (run_info and run_info["status"] == "success")):
            row["status"] = VERIFIED
        elif row["role"] == "blocked":
            row["status"] = BLOCKED if row["unanswered"] else READY
        else:
            row["status"] = PROPOSED
    errors = resolve_dependencies(rows)
    ordered = order(rows)
    for row in rows.values():
        row["unsatisfied"] = [d for d in row["resolved"] if rows[d]["status"] != MERGED]
    return {"specs": [rows[n] for n in ordered], "warnings": warnings, "errors": errors}


def resolve_dependencies(rows: Dict[str, Dict[str, Any]]) -> List[str]:
    """FQ-04: `resolved` file names per spec; unknown dependencies and cycles are errors."""
    errors: List[str] = []
    for name, row in rows.items():
        row["resolved"] = []
        for token in row["depends_on"]:
            hits = [n for n in rows if n == token or n == token + ".md" or n.startswith(token)]
            if not hits:
                errors.append("%s: unknown dependency %s" % (name, token))
                row["errors"].append("unknown dependency %s" % token)
            else:
                row["resolved"].append(sorted(hits)[0])
    state: Dict[str, int] = {}

    def visit(n: str, stack: List[str]) -> None:
        state[n] = 1
        for d in rows[n]["resolved"]:
            if state.get(d) == 1:
                members = stack[stack.index(d):] + [d] if d in stack else [n, d]
                for m in set(members):
                    if "dependency cycle" not in " ".join(rows[m]["errors"]):
                        rows[m]["errors"].append("dependency cycle: " + " -> ".join(members))
                errors.append("dependency cycle: " + " -> ".join(members))
            elif d not in state:
                visit(d, stack + [d])
        state[n] = 2

    for name in sorted(rows):
        if name not in state:
            visit(name, [name])
    return errors


def order(rows: Dict[str, Dict[str, Any]]) -> List[str]:
    """FQ-05: topological (dependencies first), ties by priority then name; a cycle's members come last."""
    pending = dict(rows)
    done: List[str] = []
    key = lambda n: (rows[n]["priority"] is None, rows[n]["priority"] or 0, n)   # noqa: E731
    while pending:
        ready = [n for n in pending if all(d in done or d not in pending for d in pending[n]["resolved"])]
        if not ready:
            done += sorted(pending, key=key)
            break
        pick = min(ready, key=key)
        done.append(pick)
        del pending[pick]
    return done


def runnable(row: Dict[str, Any], include_proposed: bool = False) -> bool:
    """A spec the queue may build: `Status: APPROVED`, or any proposed one with `include_proposed`
    (the maintainer reviews what runs unattended; an /audit queue passes the flag)."""
    return row["status"] in (PROPOSED, READY) and (include_proposed or bool(row.get("approved")))


def eligible(row: Dict[str, Any], include_proposed: bool = False) -> bool:
    """FQ-06: approved (or proposed with `include_proposed`), every dependency merged, no error."""
    return runnable(row, include_proposed) and not row["unsatisfied"] and not row["errors"]


def next_spec(listing: Dict[str, Any], attempted: Set[str],
              include_proposed: bool = False) -> Optional[Dict[str, Any]]:
    return next((r for r in listing["specs"] if r["file"] not in attempted and eligible(r, include_proposed)), None)


def leftovers(listing: Dict[str, Any], attempted: Set[str], include_proposed: bool = False) -> List[Dict[str, str]]:
    """FQ-06: what is left at the end of the queue, and why."""
    out = []
    for r in listing["specs"]:
        if r["status"] == MERGED:
            continue
        if r["errors"]:
            why = "; ".join(r["errors"])
        elif r["file"] in attempted:
            why = "attempted in this queue: not merged (PR left open or child stopped)"
        elif r["status"] in (PROPOSED, READY) and not runnable(r, include_proposed):
            why = "not approved: set `Status: APPROVED`, or run the queue with --include-proposed"
        elif r["unsatisfied"]:
            why = "waits for " + ", ".join(r["unsatisfied"])
        else:
            why = "status %s" % r["status"]
        out.append({"file": r["file"], "status": r["status"], "reason": why})
    return out


# ------------------------------------------------------------------ queue run

def coordinator_lock(run: Run, cwd: Path) -> Path:
    """FQ-07: the OS lock file shared by the queue and the batch of one repository."""
    path = worktrees.common_dir(run, cwd) / "harness" / "coordinator.lock"
    path.parent.mkdir(parents=True, exist_ok=True)
    return path


def preflight(run: Run, root: Path, target: str, policy: str) -> None:
    """FQ-08 and FQ-09: auto policy, factory installed, clean tree, target checked out."""
    if policy != "auto":
        raise stops.StopRequest("gate", "requires --autonomy auto: the children cannot ask questions")
    if not (Path(root) / ".claude" / "harness" / "harness.py").is_file():
        raise stops.StopRequest("gate", "the software factory is not installed here: run /software-factory first")
    status = run(["git", "status", "--porcelain"])
    if not status.ok or status.out.strip():
        raise stops.StopRequest("gate", "the working tree is not clean", {"items": status.out.splitlines()[:10]})
    branch = run(["git", "rev-parse", "--abbrev-ref", "HEAD"]).out.strip()
    if branch != target:
        res = run(["git", "checkout", target])
        if not res.ok:
            raise stops.StopRequest("gate", "cannot switch cleanly to %s: %s" % (target, (res.err or res.out).strip()))


def wait_child(root: Path, chain_id: str, slice_s: float = 540) -> Dict[str, Any]:
    """The child is awaited slice by slice (the Bash tool limit), until it ends."""
    while True:
        result = chain.wait(root, chain_id, slice_s)
        if result["done"]:
            return result


def _tail(path: Optional[str], size: int = 4000) -> str:
    try:
        with open(path or "", "rb") as fh:
            fh.seek(0, os.SEEK_END)
            fh.seek(max(0, fh.tell() - size))
            return fh.read().decode("utf-8", "replace")
    except OSError:
        return ""


def transient(root: Path, result: Dict[str, Any], now: float) -> Optional[float]:
    """Seconds to wait before retrying a child cut by a usage limit or an API error, else None."""
    try:
        card = chain.read_card(root, result["id"])
    except (OSError, ValueError, KeyError):
        card = {}
    errors = "\n".join([str(result.get("output_error") or ""), str(result.get("error") or "")])
    output = "\n".join([_tail(card.get("err")), _tail(card.get("out"))])
    if not (_LIMIT.search(errors) or _LIMIT_OUTPUT.search(output)):
        return None
    text = errors + "\n" + output
    reset = _RESET_EPOCH.search(text)
    return max(60.0, float(reset.group(1)) - now + 60) if reset else float(RETRY_WAIT_S)


def back_to_target(run: Run, target: str, set_aside: Optional[str] = None) -> Optional[str]:
    """A clean tree on an up-to-date target, or why not. With `set_aside` (after a failed or cut
    cycle), the partial work of a dirty tree is kept in a named stash instead of stopping the queue."""
    if run(["git", "status", "--porcelain"]).out.strip():
        if not set_aside:
            return "the tree is dirty"
        res = run(["git", "stash", "push", "--include-untracked", "-m", set_aside])
        if not res.ok or run(["git", "status", "--porcelain"]).out.strip():
            return "the tree is dirty and could not be stashed: %s" % (res.err or res.out).strip()
    for cmd in (["git", "checkout", target], ["git", "pull", "--ff-only"]):
        res = run(cmd)
        if not res.ok:
            return "%s failed: %s" % (" ".join(cmd), (res.err or res.out).strip())
    return None


def _aside(spec: str, chain_id: str) -> str:
    return "factory-queue: partial work of %s (chain %s)" % (spec, chain_id)


def _failed_items(failures: List[Dict[str, Any]]) -> List[str]:
    return ["%s — %s" % (f["file"], f["reason"]) for f in failures]


def run_queue(root: Path, target: str, only: Optional[List[str]], policy: str, run: Run,
              on_run: Optional[Callable[[Path], None]] = None, sleep: Callable[[float], None] = time.sleep,
              clock: Callable[[], float] = time.time, include_proposed: bool = False) -> Dict[str, Any]:
    """FQ-06: the sequential loop. A StopRequest is raised for the stops of the
    loop; `on_run` receives the journal path of the queue run as soon as it exists
    (the CLI writes the STOP file against it)."""
    root = Path(root)
    lock = coordinator_lock(run, root)
    with runs.locked_file(lock, 0, "the coordinator of this repository"):
        preflight(run, root, target, policy)
        journal_path = Path(runs.create(root, "factory-queue", {"target": target, "policy": policy,
                                                                 "pid": os.getpid(), "status": "running",
                                                                 "include_proposed": include_proposed}))
        if on_run:
            on_run(journal_path)
        journal.append(journal_path, {"event": "autonomy", "value": policy, "source": "flag"})
        attempted: Set[str] = set()
        outcomes: List[Dict[str, Any]] = []
        failures: List[Dict[str, Any]] = []
        in_a_row = 0
        wanted = {Path(o).name for o in only or []}
        while True:
            listing = scan(run, root, target)
            skipped = {r["file"] for r in listing["specs"] if wanted and r["file"] not in wanted}
            row = next_spec(listing, attempted | skipped, include_proposed)
            if row is None:
                break
            attempted.add(row["file"])
            args = "specs/%s --ship %s" % (row["file"], target)
            waited = 0.0
            while True:
                try:
                    card = chain.spawn(root, "factory-run", args, runs.display(journal_path), policy)
                except chain.ChainStop as exc:
                    raise stops.StopRequest(exc.kind, str(exc), {"items": _failed_items(failures)})
                journal.append(journal_path, {"event": "chain", "id": card["id"], "skill": "factory-run",
                                              "spec": row["file"], "result": "running", "at": clock()})
                result = wait_child(root, card["id"])
                problem = chain.failure(result)
                said = result.get("output_error")
                if problem and said and said not in problem:
                    problem = "%s — %s" % (problem, said)
                pause = transient(root, result, clock()) if problem else None
                if pause is None or waited + pause > MAX_WAIT_S:
                    break
                if back_to_target(run, target, _aside(row["file"], card["id"])):
                    break
                journal.append(journal_path, {"event": "chain", "id": card["id"], "skill": "factory-run",
                                              "spec": row["file"], "result": "waiting", "until": clock() + pause,
                                              "reason": problem[:300]})
                sleep(pause)
                waited += pause
            journal.append(journal_path, {"event": "chain", "id": card["id"], "skill": "factory-run", "args": args,
                                          "spec": row["file"], "parent_run": runs.display(journal_path),
                                          "result": "failed" if problem else "done",
                                          **({"reason": problem[:300]} if problem else {})})
            if problem:
                failures.append({"file": row["file"], "reason": problem, "chain": card["id"]})
                in_a_row += 1
                why = back_to_target(run, target, _aside(row["file"], card["id"]))
                if why:
                    raise stops.StopRequest("gate", "%s after the failed cycle of %s" % (why, row["file"]),
                                            {"items": _failed_items(failures)})
                if in_a_row >= MAX_FAILURES_IN_A_ROW:
                    raise stops.StopRequest("child", "%d specs failed in a row: the cause is likely beyond one spec"
                                            % in_a_row, {"items": _failed_items(failures),
                                                         "child_command": "/factory-run specs/%s" % row["file"]})
                continue
            in_a_row = 0
            why = back_to_target(run, target)
            if why:
                raise stops.StopRequest("gate", "%s after the cycle of %s" % (why, row["file"]),
                                        {"items": _failed_items(failures)})
            outcomes.append({"file": row["file"], "chain": card["id"]})
        final = scan(run, root, target)
        summary = {"run": runs.display(journal_path), "attempted": sorted(attempted), "outcomes": outcomes,
                   "failed": failures, "left": leftovers(final, attempted, include_proposed)}
        runs.save_state(journal_path, dict(runs.load_state(journal_path), status="success" if not failures else "failed"))
        if failures:
            first = failures[0]
            raise stops.StopRequest("child", "%d spec(s) failed, the others ran: %s"
                                    % (len(failures), ", ".join(f["file"] for f in failures)),
                                    {"items": _failed_items(failures),
                                     "child_command": "/factory-run specs/%s" % first["file"],
                                     "child_stop": None})
        return summary


# ------------------------------------------------------------------ check and status (issue #30)

def will_run(listing: Dict[str, Any], include_proposed: bool = False) -> List[Dict[str, Any]]:
    """The specs a queue run would reach, in order: eligible now, or once their dependencies are merged
    by this run (a dependency that stops at "verified" is never merged)."""
    rows = {r["file"]: r for r in listing["specs"]}
    merged = {f for f, r in rows.items() if r["status"] == MERGED}
    chosen: List[str] = []
    changed = True
    while changed:
        changed = False
        for r in listing["specs"]:
            if r["file"] in chosen or r["errors"]:
                continue
            ready = runnable(r, include_proposed)
            deps_ok = all(d in merged or (d in chosen and not rows[d].get("delivered_when"))
                          for d in r.get("resolved") or [])
            if ready and deps_ok:
                chosen.append(r["file"])
                changed = True
    return [rows[f] for f in chosen]


def check(run: Run, root: Path, target: str, policy: str, include_proposed: bool = False,
          only: Optional[List[str]] = None) -> Dict[str, Any]:
    """Every wall of an unattended run, listed at once (blocking ones and warnings)."""
    root = Path(root)
    blocking: List[str] = []
    warnings: List[str] = []
    if policy != "auto":
        blocking.append("the queue requires --autonomy auto: its children cannot ask questions")
    if not (root / ".claude" / "harness" / "harness.py").is_file():
        blocking.append("the software factory is not installed here: run /software-factory first")
    dirty = run(["git", "status", "--porcelain"]).out.strip()
    if dirty:
        blocking.append("the working tree is not clean (%d path(s)): commit or stash first" % len(dirty.splitlines()))
    if chain.resolve_claude() is None:
        blocking.append("claude is not on the PATH: no child can start")
    billing = chain.cost_guard(dict(os.environ), chain.stamp_chain(root))
    if billing:
        blocking.append("%s is set: the children would not use the subscription" % billing)
    if not run(["gh", "auth", "status"]).ok:
        blocking.append("gh is not authenticated: the children cannot open or merge their PRs (gh auth login)")
    try:
        live = [a for a in stuck.active(run, root) if a.get("main") and not a.get("stale") and not a.get("unreadable")]
    except Exception:          # noqa: BLE001
        live = []
    for entry in live:
        warnings.append("a %s cycle is live in this tree (session %s): the queue switches branches and pulls here"
                        % (entry.get("skill"), entry.get("session") or "project"))
    listing = scan(run, root, target)
    warnings += listing.get("warnings") or []
    wanted = {Path(o).name for o in only or [] if o.strip()}
    planned = [r for r in will_run(listing, include_proposed) if not wanted or r["file"] in wanted]
    names = [r["file"] for r in planned]
    if not planned:
        held = [r["file"] for r in listing["specs"] if r["status"] in (PROPOSED, READY) and not r.get("approved")]
        blocking.append("nothing to run: no spec is approved and ready (see `left`)%s"
                        % ("; %d proposed spec(s) would run with --include-proposed" % len(held)
                           if held and not include_proposed else ""))
    unapproved = [r["file"] for r in planned if not r.get("approved")]
    if unapproved:
        warnings.append("%d of the %d specs to run are not approved (Status: APPROVED): the auto policy builds and "
                        "merges them as written: %s" % (len(unapproved), len(planned), ", ".join(unapproved)))
    for r in planned:
        if r.get("delivered_when"):
            waiting = [d["file"] for d in listing["specs"] if r["file"] in (d.get("resolved") or [])]
            warnings.append("%s will stop at \"verified\" (Delivered when: %s)%s"
                            % (r["file"], r["delivered_when"][:120],
                               "; never merged by the queue, so %s will not run" % ", ".join(waiting) if waiting else ""))
        for wall in scope.headless_walls(r.get("perimeter") or []):
            warnings.append("%s: %s; create it before the run" % (r["file"], wall))
    if planned:
        warnings += command_walls(root)
    return {"ok": not blocking, "blocking": blocking, "warnings": warnings, "will_run": names,
            "left": [x for x in leftovers(listing, set(), include_proposed) if x["file"] not in names]}


def command_walls(root: Path) -> List[str]:
    """Issue #61: an unattended cycle with no recorded build or test command makes its agents guess one, which its
    allow list then denies."""
    try:
        stamp = json.loads((Path(root) / ".claude" / "harness.json").read_text(encoding="utf-8-sig"))
    except (OSError, ValueError):
        stamp = {}
    # The stamp keeps the params per skill (upgrade.py): skills["software-factory"]["params"].
    params: Any = stamp
    for key in ("skills", "software-factory", "params"):
        params = params.get(key) if isinstance(params, dict) else None
    params = params if isinstance(params, dict) else {}
    missing = [k for k in ("build_command", "test_command") if not str(params.get(k) or "").strip()]
    if not missing:
        return []
    allowed = chain.project_commands(root)
    return ["no %s recorded in .claude/harness.json (skills.software-factory.params): the unattended agents must find the project's own, "
            "and only the forms of chain.allowed_tools run%s" % (" nor ".join(missing),
                                                                ": %s" % ", ".join(allowed) if allowed else "")]


def latest_run(root: Path) -> Optional[Path]:
    folder = Path(root) / runs.RUNS_DIR
    found = sorted(folder.glob("factory-queue-*.jsonl")) if folder.is_dir() else []
    return found[-1] if found else None


def status(run: Run, root: Path, target: str, now: Optional[float] = None) -> Dict[str, Any]:
    """The latest queue run: alive or not, done, failed, current spec, waiting until when, what is left."""
    now = time.time() if now is None else now
    path = latest_run(root)
    if path is None:
        return {"run": None, "state": "never run"}
    state = runs.load_state(path)
    events = journal.read(path)
    stopped = next((e for e in reversed(events) if e.get("event") == "stop"), None)
    last: Dict[str, Dict[str, Any]] = {}
    for e in events:
        if e.get("event") == "chain" and e.get("spec"):
            last[e["spec"]] = e
    done = [f for f, e in last.items() if e.get("result") == "done"]
    failed = [{"file": f, "reason": e.get("reason")} for f, e in last.items() if e.get("result") == "failed"]
    current = next(({"file": f, "chain": e.get("id"), "since": e.get("at"),
                     **({"waiting_until": e.get("until")} if e.get("result") == "waiting" else {})}
                    for f, e in last.items() if e.get("result") in ("running", "waiting")), None)
    alive = chain.pid_alive(state.get("pid"))
    if state.get("status") in ("success", "failed"):
        word = "finished" if state["status"] == "success" else "finished with failures"
    elif stopped:
        word = "stopped"
    else:
        word = "running" if alive else "dead (interrupted): run it again, it resumes the interrupted spec"
    return {"run": runs.display(path), "state": word, "pid": state.get("pid"), "done": done, "failed": failed,
            "current": current if word == "running" else None,
            "stop": stopped.get("path") if stopped else None,
            "left": [x for x in leftovers(scan(run, root, target, fetch=False), set(done),
                                          bool(state.get("include_proposed")))
                     if x["file"] not in {f["file"] for f in failed}]}
