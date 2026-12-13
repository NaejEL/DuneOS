# /factory-batch: several specs in parallel worktrees, one ship at a time (FB-01 to FB-08).
#
# - FB-02: the globs are expanded by the core and sorted; eligibility is the
#   one of the queue; the specs that are not eligible are reported.
# - FB-03: `--parallel` default 2, at most 4; a non-integer or < 1 is a usage error.
# - FB-04: N slots, each: worktree (WT-02), spec transfer (WT-05), then a child
#   `factory-run <spec> --deliver-only`. A spec whose dependency is in the batch
#   becomes eligible when that dependency is merged.
# - FB-05: a single ship at a time, in the FQ-05 order of the delivered specs. Before
#   each ship origin/<target> is merged into the local branch (issue #57: a merge,
#   so a resolution made once survives every resume; a branch already containing
#   the target ships as is). A trivial conflict (regenerable artefacts of
#   .knowledge/, Q11) is resolved; any other one goes to the conflict resolver (resolver.py, RS-01 to RS-05)
#   and, when it is refused or turned off, aborts the merge, stops the launches, waits for the running
#   children, then stops with kind `conflict`. The ship is a child
#   `ship-pr <target> --spec <spec>` with cwd = the worktree.
# - FB-06: state `.harness/runs/factory-batch-<ts>.state.json`; `--resume <id>`.
# - FB-07: the queue rules FQ-07 (one coordinator) and FQ-09 (policy auto) apply.
# - FB-08: journal `factory-batch-<ts>.jsonl`.

from __future__ import annotations

import glob as globlib
import re
import threading
import time
from pathlib import Path
from typing import Any, Dict, List, Optional, Set

from . import chain, ghflow, journal, queue as queue_mod, resolver, runs, specfile, stops, worktrees
from .queue import Run

DEFAULT_PARALLEL = 2
MAX_PARALLEL = 4
POLL_S = 0.1
FETCH_EVERY_S = 30.0


class BatchUsage(ValueError):
    """Invalid batch option (exit 2)."""


def batch_id(value: str) -> str:
    """Issue #48: `--resume` takes the batch as the journal and the STOP print it (`factory-batch-<ts>`, a
    path, `.jsonl` or `.state.json`) or as its bare timestamp."""
    name = Path(value.strip()).name
    for suffix in (".state.json", ".jsonl"):
        if name.endswith(suffix):
            name = name[:-len(suffix)]
    return name[len("factory-batch-"):] if name.startswith("factory-batch-") else name


def parse_parallel(value: Optional[str]) -> int:
    """FB-03."""
    if value is None:
        return DEFAULT_PARALLEL
    try:
        n = int(str(value).strip())
    except ValueError:
        raise BatchUsage("--parallel expects an integer >= 1, got %r" % (value,))
    if n < 1:
        raise BatchUsage("--parallel expects an integer >= 1, got %r" % (value,))
    return min(n, MAX_PARALLEL)


def expand(root: Path, patterns: List[str]) -> List[str]:
    """FB-02: spec files named by the globs, relative to the root, sorted, without duplicates."""
    found: Set[str] = set()
    for pattern in patterns:
        for hit in globlib.glob(str(Path(root) / pattern), recursive=True):
            path = Path(hit)
            if path.is_file() and path.suffix == ".md":
                found.add(path.resolve().relative_to(Path(root).resolve()).as_posix())
    return sorted(found)


def integrate(run: Run, wt: str, target: str, keep: bool = False) -> Dict[str, Any]:
    """FB-05 (issue #57): brings origin/<target> into the local branch before the ship, by a merge, never a rebase:
    a resolution made once (a manual merge of the target) is kept on every resume instead of being replayed and
    conflicting again. A branch that already contains the target tip is shipped as it is. Index-only conflicts
    are resolved (Q11); any other conflict aborts the merge, or with `keep` leaves it in progress for the resolver
    (`pending`, RS-03). Returns {result: clean|resolved|conflict|dirty, files};
    a dirty worktree is not a conflict (issue #37)."""
    chain.commit_knowledge(run, wt)          # issue #47: an index rebuilt after the delivery is not a dirty tree
    dirty = run(["git", "-C", wt, "status", "--porcelain"]).out.splitlines()
    if dirty:
        return {"result": "dirty", "files": [line[3:] for line in dirty][:20]}
    fetched = run(["git", "-C", wt, "fetch", "origin", target])
    if not fetched.ok:
        return {"result": "conflict", "files": [], "error": (fetched.err or fetched.out).strip()}
    if run(["git", "-C", wt, "merge-base", "--is-ancestor", "origin/%s" % target, "HEAD"]).ok:
        return {"result": "clean", "files": [], "already": True}
    try:
        return ghflow.merge_target(run, target, wt, keep=keep)
    except ghflow.Stop as exc:
        return {"result": "conflict", "files": [], "error": str(exc)}


def already_delivered(run: Run, worktree: Optional[str], spec: str, target: str) -> bool:
    """Issue #55: a resumed spec whose previous attempt delivered (its worktree branch carries the
    `feat(factory):` delivery commit and its spec there reads DELIVERED) goes to the ship queue: rebuilding it
    would stop on "spec already delivered" on every resume."""
    if not worktree or not Path(worktree).is_dir():
        return False
    subjects = run(["git", "-C", worktree, "log", "--format=%s", "origin/%s..HEAD" % target]).out.splitlines()
    if not any(line.startswith("feat(factory): ") for line in subjects):
        return False
    try:
        text = (Path(worktree) / spec).read_text(encoding="utf-8-sig", errors="replace")
    except OSError:
        return False
    return specfile.parse(text)["role"] == "delivered"


def shipped(worktree: str, since: float) -> bool:
    """Issue #44: a ship child that exits cleanly without a ship-pr run of its own (a denied command before
    `ship-pr start`, for example) opened no PR: its spec is failed, never `open`."""
    folder = Path(worktree) / runs.RUNS_DIR
    return any(p.stat().st_mtime >= since - 1 for p in folder.glob("ship-pr-*.jsonl")) if folder.is_dir() else False


def undelivered(run: Run, wt: str, result: Dict[str, Any]) -> Optional[str]:
    """Issue #37: why a successful child left no delivery commit (its `skipped` reason), or None."""
    child_run = result.get("child_run") or {}
    if child_run.get("folder") and child_run.get("run"):
        try:
            for record in journal.read(Path(child_run["folder"]) / child_run["run"]):
                if record.get("id") == "deliver" and str(record.get("result", "")).startswith("skipped"):
                    return str(record["result"])[len("skipped: "):] or "delivery skipped"
        except (OSError, ValueError):
            pass
    if run(["git", "-C", wt, "status", "--porcelain"]).out.strip():
        return "the worktree still holds uncommitted changes"
    return None


class Batch:
    """The coordinator of one batch; threads are the slots and the single shipper."""

    def __init__(self, root: Path, target: str, parallel: int, run: Run, specs: List[str], policy: str):
        self.root, self.target, self.parallel, self.run, self.policy = Path(root), target, parallel, run, policy
        self.specs = specs
        self.lock = threading.Lock()
        self.git_lock = threading.Lock()
        self.status: Dict[str, str] = {s: "queued" for s in specs}
        self.info: Dict[str, Dict[str, Any]] = {s: {} for s in specs}
        self.error: Optional[stops.StopRequest] = None
        self.journal_path: Optional[Path] = None
        self.state_path: Optional[Path] = None
        self.threads: List[threading.Thread] = []
        self.clock = time.monotonic
        self.last_fetch: Optional[float] = None

    def fetch_due(self) -> bool:
        """At most one `git fetch` every FETCH_EVERY_S seconds for the scheduling scans."""
        now = self.clock()
        if self.last_fetch is None or now - self.last_fetch >= FETCH_EVERY_S:
            self.last_fetch = now
            return True
        return False

    # -- state

    def save(self) -> None:
        state = runs.load_state(self.journal_path)
        state.update(specs=self.status, info=self.info, target=self.target, parallel=self.parallel)
        runs.save_state(self.journal_path, state)

    def set(self, spec: str, status: str, **info: Any) -> None:
        with self.lock:
            self.status[spec] = status
            self.info[spec].update(info)
            self.save()

    def fail(self, exc: stops.StopRequest) -> None:
        with self.lock:
            if self.error is None:
                self.error = exc

    def log(self, event: Dict[str, Any]) -> None:
        with self.lock:
            journal.append(self.journal_path, event)

    # -- children

    def child(self, skill: str, args: str, cwd: Path, spec: str) -> Dict[str, Any]:
        try:
            card = chain.spawn(self.root, skill, args, runs.display(self.journal_path), self.policy, cwd=cwd)
        except chain.ChainStop as exc:
            raise stops.StopRequest(exc.kind, str(exc))
        result = queue_mod.wait_child(self.root, card["id"])
        problem = chain.failure(result)
        self.log({"event": "chain", "id": card["id"], "skill": skill, "args": args,
                  "parent_run": runs.display(self.journal_path), "result": "failed" if problem else "done"})
        if problem:
            raise stops.StopRequest("child", "%s (%s)" % (problem, spec),
                                    {"child_stop": (result["stops"] or [None])[-1],
                                     "child_command": "/%s %s" % (skill, args)})
        return result

    def build(self, spec: str) -> None:
        try:
            slug = chain.slug_of(spec)
            with self.git_lock:
                prior = self.info[spec].get("worktree")
                if prior and Path(prior).is_dir():           # resume: the worktree of the previous attempt is reused
                    entry = {"path": prior, "branch": self.info[spec].get("branch")}
                else:
                    entry = worktrees.create(self.run, self.root, slug, self.target, spec, "factory-batch",
                                             runs.display(self.journal_path))
                moved = worktrees.transfer_spec(self.run, self.root, Path(entry["path"]), spec, self.target)
            self.set(spec, "building", worktree=entry["path"], branch=entry["branch"], transfer=moved)
            # the tree's uncommitted state is the cycle's own: a resume's leftover work, or the transferred spec of a
            # fresh worktree (factory-run start never reports the spec itself as carried over)
            dirty = self.run(["git", "-C", entry["path"], "status", "--porcelain"]).out.strip()
            carry = " --carry-over" if dirty else ""
            result = self.child("factory-run", "%s --deliver-only --autonomy %s%s" % (spec, self.policy, carry),
                                Path(entry["path"]), spec)
            missing = undelivered(self.run, entry["path"], result)
            if missing:
                raise stops.StopRequest("child", "the cycle of %s ended without its delivery commit: %s"
                                        % (spec, missing), {"worktree": entry["path"]})
            self.set(spec, "delivered")
        except worktrees.BaseMissing as exc:
            self.set(spec, "failed")
            self.fail(stops.StopRequest("gate", str(exc)))
        except (stops.StopRequest, worktrees.WorktreeError) as exc:
            self.set(spec, "failed")
            self.fail(exc if isinstance(exc, stops.StopRequest) else stops.StopRequest("child", str(exc)))
        except Exception as exc:   # noqa: BLE001 - a dying thread would leave the spec `building` and the batch green
            self.set(spec, "failed")
            self.fail(stops.StopRequest("child", "unexpected error while building %s: %s: %s"
                                        % (spec, type(exc).__name__, exc)))

    def ship(self, spec: str) -> None:
        wt = self.info[spec]["worktree"]
        try:
            outcome = integrate(self.run, wt, self.target, keep=resolver.enabled(self.root))
            if outcome["result"] == "conflict" and outcome.get("pending"):
                refused = self.resolve(spec, wt, outcome["files"])
                if refused:
                    outcome = dict(outcome, resolver=refused)
                else:
                    outcome = {"result": "resolved", "files": outcome["files"], "by": "resolver"}
            if outcome["result"] == "dirty":
                self.set(spec, "failed")
                self.fail(stops.StopRequest("child", "the worktree of %s holds uncommitted changes: nothing to ship"
                                            % spec, {"items": outcome["files"], "worktree": wt}))
                return
            if outcome["result"] == "conflict":
                self.set(spec, "conflict")
                why = " (the conflict resolver was refused: %s)" % outcome["resolver"] if outcome.get("resolver") else ""
                self.fail(stops.StopRequest("conflict", "merging origin/%s into %s conflicts%s: merge it into the branch in the worktree, resolve and commit, then --resume (the resolution is kept)" % (self.target, spec, why),
                                            {"items": outcome["files"], "worktree": wt}))
                return
            started = time.time()
            self.child("ship-pr", "%s --spec %s" % (self.target, spec), Path(wt), spec)
            self.run(["git", "fetch", "origin", self.target])
            merged = spec_name(spec) in queue_mod.merged_names(self.run, self.target, [spec_name(spec)])
            if merged:
                info = worktrees.remove(self.run, self.root, wt, merged=True)
                self.set(spec, "merged", cleanup=info)
            elif not shipped(wt, started):
                self.set(spec, "failed")
                self.fail(stops.StopRequest("child", "the ship child of %s exited without starting ship-pr (no ship-pr "
                                            "run in its tree): no PR was opened" % spec, {"worktree": wt}))
            else:
                self.set(spec, "open")
        except stops.StopRequest as exc:
            self.set(spec, "failed")
            self.fail(exc)
        except Exception as exc:   # noqa: BLE001 - see build()
            self.set(spec, "failed")
            self.fail(stops.StopRequest("child", "unexpected error while shipping %s: %s: %s"
                                        % (spec, type(exc).__name__, exc)))

    def resolve(self, spec: str, wt: str, files: List[str]) -> Optional[str]:
        """RS-03, RS-04: a headless resolver child on the merge left in progress; None once the merge is committed,
        else the reason of the refusal, the merge then aborted."""
        before: Optional[Dict[str, Any]] = None
        try:
            # the merge is in progress: any error here must still reach the abort below, never leave it half done
            resolver.clear_verdict(wt)
            before = resolver.snapshot(self.run, wt, files)
            card = chain.spawn(self.root, resolver.SKILL, resolver.prompt(self.target, spec, files),
                               runs.display(self.journal_path), self.policy, cwd=Path(wt),
                               model=resolver.model(self.root))
            result = queue_mod.wait_child(self.root, card["id"])
            problem = chain.failure(result)
            self.log({"event": "chain", "id": card["id"], "skill": resolver.SKILL, "args": spec,
                      "parent_run": runs.display(self.journal_path), "result": "failed" if problem else "done"})
            refused = problem or resolver.check(self.run, wt, files, before)
        except chain.ChainStop as exc:
            refused = str(exc)
        except Exception as exc:  # an invalid models.json, an OSError: a refusal, never a merge left in progress
            refused = "the conflict resolver failed: %s: %s" % (type(exc).__name__, exc)
        verdict = resolver.read_verdict(wt) or {}
        resolver.clear_verdict(wt)
        if not refused:
            refused = resolver.conclude(self.run, wt, files)
        removed: List[str] = []
        if refused:
            self.run(["git", "-C", wt, "merge", "--abort"])
            if before is not None:              # without a snapshot, nothing tells the attempt's files apart
                removed = resolver.discard(self.run, wt, before)
        self.log({"event": "resolve", "spec": spec, "files": files, "result": "refused" if refused else "resolved",
                  "reason": refused, "removed": removed, "summary": str(verdict.get("summary") or "")[:500],
                  "checks": str(verdict.get("checks") or "")[:500]})
        return refused

    # -- scheduler

    def alive(self) -> bool:
        self.threads = [t for t in self.threads if t.is_alive()]
        return bool(self.threads)

    def spawn_thread(self, target, *args) -> None:
        t = threading.Thread(target=target, args=args, daemon=True)
        self.threads.append(t)
        t.start()

    def schedule(self) -> None:
        shipping = False
        while True:
            building = [s for s, v in self.status.items() if v == "building"]
            shipping = any(v == "shipping" for v in self.status.values())
            if self.error is None:
                listing = queue_mod.scan(self.run, self.root, self.target, fetch=self.fetch_due())
                rows = {r["file"]: r for r in listing["specs"]}
                inside = {Path(s).name for s in self.specs}
                # delivered specs go first: the ship runs alone, in queue order
                if not shipping:
                    delivered = [Path(s).name for s in [r for r in self.specs if self.status[r] == "delivered"]]
                    for row in listing["specs"]:
                        if row["file"] in delivered:
                            spec = next(s for s in self.specs if Path(s).name == row["file"])
                            self.set(spec, "shipping")       # claimed before the thread starts
                            self.spawn_thread(self.ship, spec)
                            shipping = True
                            break
                free = self.parallel - len(building)
                for row in listing["specs"]:
                    if free <= 0:
                        break
                    spec = next((s for s in self.specs if Path(s).name == row["file"]), None)
                    if spec is None or self.status[spec] != "queued":
                        continue
                    waiting = [d for d in row["unsatisfied"] if d in inside and self.status.get(
                        next(s for s in self.specs if Path(s).name == d)) not in ("merged",)]
                    blocked_by_outside = [d for d in row["unsatisfied"] if d not in inside]
                    if row["status"] not in (queue_mod.PROPOSED, queue_mod.READY) or row["errors"] or waiting \
                            or blocked_by_outside:
                        continue
                    self.status[spec] = "building"       # claimed before the thread starts
                    self.spawn_thread(self.build, spec)
                    free -= 1
            if not self.alive():
                pending = [s for s, v in self.status.items() if v in ("queued", "delivered")]
                if self.error is not None or not pending or not self._progress_possible():
                    return
            time.sleep(POLL_S)

    def _progress_possible(self) -> bool:
        """False when what is left can never start (unsatisfied dependencies, errors)."""
        return any(v == "delivered" for v in self.status.values()) or any(
            v == "queued" and self._startable(s) for s, v in self.status.items())

    def _startable(self, spec: str) -> bool:
        listing = queue_mod.scan(self.run, self.root, self.target, fetch=False)
        row = next((r for r in listing["specs"] if r["file"] == Path(spec).name), None)
        if row is None or row["errors"] or row["status"] not in (queue_mod.PROPOSED, queue_mod.READY):
            return False
        inside = {Path(s).name: s for s in self.specs}
        return all(d in inside and self.status[inside[d]] != "failed" for d in row["unsatisfied"])


def spec_name(spec: str) -> str:
    return Path(spec).name


def run_batch(root: Path, patterns: List[str], parallel: int, target: str, policy: str, run: Run,
              resume: Optional[str] = None, on_run=None, include_proposed: bool = False) -> Dict[str, Any]:
    """FB-04 to FB-08. Raises StopRequest (kind gate, child or conflict) after the children in progress ended."""
    root = Path(root)
    lock = queue_mod.coordinator_lock(run, root)
    with runs.locked_file(lock, 0, "the coordinator of this repository"):
        queue_mod.preflight(run, root, target, policy)
        if resume:
            resume = batch_id(resume)
            journal_path = root / runs.RUNS_DIR / ("factory-batch-%s.jsonl" % resume)
            if not runs.state_path(journal_path).exists():
                raise BatchUsage("unknown batch: %s (give the timestamp of .harness/runs/factory-batch-<timestamp>.jsonl, "
                                 "with or without its factory-batch- prefix)" % resume)
            saved = runs.load_state(journal_path)
            specs = [s for s, v in saved["specs"].items() if v not in ("merged", "open")]
            for s in specs:                                   # WT-05: the spec parked in handoff/ comes back
                worktrees.restore_handoff(root, s)
        else:
            specs = expand(root, patterns)
            journal_path = Path(runs.create(root, "factory-batch", {"target": target, "policy": policy}))
        if on_run:
            on_run(journal_path)
        batch = Batch(root, target, parallel, run, specs, policy)
        batch.journal_path = journal_path
        if resume:
            for s, v in saved["specs"].items():
                if s in batch.status:
                    batch.status[s] = {"building": "queued", "shipping": "delivered", "failed": "queued",
                                       "conflict": "delivered",
                                       "ineligible": "queued"}.get(v, v)   # re-evaluated just below: it may be eligible now
                    batch.info[s] = saved.get("info", {}).get(s, {})
                    if batch.status[s] == "queued" and already_delivered(run, batch.info[s].get("worktree"), s, target):
                        batch.status[s] = "delivered"    # issue #55: ship it, never rebuild a delivered cycle
        journal.append(journal_path, {"event": "autonomy", "value": policy, "source": "flag"})
        listing = queue_mod.scan(run, root, target)
        batch.last_fetch = batch.clock()
        eligible_now = {r["file"] for r in listing["specs"] if queue_mod.eligible(r, include_proposed)}
        inside = {Path(s).name for s in specs}
        not_eligible = []
        for s in specs:
            row = next((r for r in listing["specs"] if r["file"] == Path(s).name), None)
            deps_ok = row is not None and not row["errors"] and queue_mod.runnable(row, include_proposed) \
                and all(d in inside for d in row["unsatisfied"])
            if batch.status.get(s) == "delivered":
                continue                       # issue #55: its cycle is done, only the ship is left
            if not deps_ok and Path(s).name not in eligible_now:
                batch.status[s] = "ineligible"
                not_eligible.append({"file": s, "status": row["status"] if row else "unknown",
                                     "reason": "; ".join(row["errors"]) if row and row["errors"] else
                                     "waits for " + ", ".join(row["unsatisfied"]) if row and row["unsatisfied"]
                                     else "not approved: set `Status: APPROVED`, or pass --include-proposed"
                                     if row and not queue_mod.runnable(row, include_proposed)
                                     else "status %s" % (row["status"] if row else "unknown")})
        batch.save()
        batch.schedule()
        while batch.alive():                  # FB-05: running children are awaited before the stop
            time.sleep(POLL_S)
        batch.save()
        if batch.error is not None:
            batch.error.run = journal_path    # type: ignore[attr-defined]
            batch.error.details.setdefault("batch_id", journal_path.name[len("factory-batch-"):-len(".jsonl")])
            raise batch.error
        return {"run": runs.display(journal_path), "batch_id": journal_path.name[len("factory-batch-"):-len(".jsonl")],
                "parallel": parallel, "status": dict(batch.status), "not_eligible": not_eligible}
