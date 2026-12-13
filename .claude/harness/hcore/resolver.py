# Conflict resolver of /factory-batch (#30, after issue #57): a headless agent resolves the conflicts of the merge of
# origin/<target> into a spec branch, so parallel specs that append to the same files ship unattended.
#
# - RS-01: on by default; `chain.resolve_conflicts: false` in .claude/harness.json turns it off (the batch then stops
#   with kind `conflict` at once, as before).
# - RS-02: the model is the role `batch.resolver` of .claude/models.json (default sonnet, MD-02); "inherit" passes
#   no --model.
# - RS-03: the merge is left in progress for the agent; it edits the conflicted files only, runs the project's build
#   and tests, and writes its verdict to VERDICT. It never stages, commits nor aborts.
# - RS-04: the core checks the result itself: a positive verdict, HEAD and MERGE_HEAD unchanged, no conflict marker
#   left in the conflicted files, no other file changed (the files of .harness/ and the regenerable index aside).
#   Then it stages the conflicted files and commits the merge. Any refusal aborts the merge and removes the untracked
#   files the attempt created: the batch stops with kind `conflict` and the reason, the manual resolution of
#   issue #57 still applies.
# - RS-05: one attempt per ship and per run of the batch (a --resume makes a new attempt).

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence

from . import chain, models
from .queue import Run

ROLE = "batch.resolver"
SKILL = "resolve-conflict"
VERDICT = ".harness/runs/resolution.json"
_MARKER = re.compile(r"^(<{7} |>{7} |<{7}$|>{7}$)", re.M)

PROMPT = """Resolve the merge conflict of this worktree, unattended (no one will answer a question).

Context: the factory batch merged origin/{target} into the branch of Spec: {spec} before shipping it. The merge is in
progress (MERGE_HEAD is set) and these files still conflict:
{files}

Steps:
1. For each conflicted file, read both sides (`git diff`, `git show :2:<file>` for this branch, `git show :3:<file>`
   for origin/{target}, `git log --oneline -5 origin/{target} -- <file>` for the intent of the other side) and the
   spec. Keep the intent of BOTH sides: two additions to a list become both entries, in an order the file accepts
   (sorted lists stay sorted, line continuations such as a trailing backslash stay valid). Never drop a side to make
   the conflict go away. Remove every conflict marker.
2. Edit only the conflicted files listed above. Do not stage, commit, stash, reset, checkout, abort the merge or
   touch any other file: the harness checks this and refuses the resolution otherwise.
3. Run the project's build and tests: `build_command` and `test_command` under `skills.software-factory.params`
   of .claude/harness.json
   (they may be prose: follow them; when absent, use what CLAUDE.md or the README documents). Delete any file they
   generate that git does not ignore.
4. Write {verdict} (create the folder if needed) as JSON:
   {{"resolved": true, "checks": "<the commands you ran and their outcome>", "summary": "<how each file was resolved>"}}
   Write "resolved": false with a "reason" when you cannot keep both intents or the build or tests fail because of
   the resolution: the batch then stops and a person resolves it. Write nothing else and end your turn.
"""


def enabled(root: Path) -> bool:
    """RS-01."""
    return chain.stamp_chain(root).get("resolve_conflicts", True) is not False


def model(root: Path) -> Optional[str]:
    """RS-02: the --model of the child, None for inherit."""
    entry = models.resolve_readonly(root, (ROLE,))["roles"][ROLE]
    return entry["model"] if entry["pass_param"] else None


def prompt(target: str, spec: str, files: Sequence[str]) -> str:
    return PROMPT.format(target=target, spec=spec, files="\n".join("- %s" % f for f in files), verdict=VERDICT)


def _ignored_path(path: str) -> bool:
    return path.startswith(".harness/") or bool(chain.REGENERABLE.match(path))


def _changed(run: Run, wt: str) -> List[str]:
    """The paths `git status` reports (both names of a rename), untracked files one by one."""
    raw = run(["git", "-C", wt, "status", "--porcelain=v1", "-z", "--untracked-files=all"]).out
    items, paths = raw.split("\0"), []
    i = 0
    while i < len(items):
        entry = items[i]
        i += 1
        if len(entry) < 4:
            continue
        paths.append(entry[3:])
        if entry[0] in "RC":           # a rename carries its source as the next item
            if i < len(items) and items[i]:
                paths.append(items[i])
            i += 1
    return paths


def _digest(run: Run, wt: str, path: str) -> str:
    if not (Path(wt) / path).exists():
        return "-"
    res = run(["git", "-C", wt, "hash-object", "--", path])
    return res.out.strip() if res.ok else "?"


def snapshot(run: Run, wt: str, conflicted: Sequence[str]) -> Dict[str, Any]:
    """RS-04: the state the agent must leave as it is: HEAD, MERGE_HEAD, every other changed path and its content."""
    skip = set(conflicted)
    files = {p: _digest(run, wt, p) for p in _changed(run, wt) if p not in skip and not _ignored_path(p)}
    return {"head": _rev(run, wt, "HEAD"), "merge_head": _rev(run, wt, "MERGE_HEAD"), "files": files}


def _rev(run: Run, wt: str, ref: str) -> Optional[str]:
    res = run(["git", "-C", wt, "rev-parse", "-q", "--verify", ref])
    return res.out.strip() if res.ok and res.out.strip() else None


def read_verdict(wt: str) -> Optional[Dict[str, Any]]:
    try:
        data = json.loads((Path(wt) / VERDICT).read_text(encoding="utf-8-sig"))
    except (OSError, ValueError):
        return None
    return data if isinstance(data, dict) else None


def clear_verdict(wt: str) -> None:
    try:
        (Path(wt) / VERDICT).unlink()
    except OSError:
        pass


def check(run: Run, wt: str, conflicted: Sequence[str], before: Dict[str, Any]) -> Optional[str]:
    """RS-04: why the agent's resolution is refused, or None."""
    verdict = read_verdict(wt)
    if verdict is None:
        return "the resolver wrote no verdict (%s)" % VERDICT
    if verdict.get("resolved") is not True:
        return "the resolver gave up: %s" % str(verdict.get("reason") or "no reason given")[:300]
    if _rev(run, wt, "HEAD") != before["head"] or _rev(run, wt, "MERGE_HEAD") != before["merge_head"]:
        return "the resolver committed, aborted or restarted the merge"
    marked = []
    for name in conflicted:
        try:
            text = (Path(wt) / name).read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue                                     # a file deleted on purpose (modify/delete conflict)
        if _MARKER.search(text):
            marked.append(name)
    if marked:
        return "conflict markers are left in %s" % ", ".join(marked)
    skip = set(conflicted)
    outside = sorted(p for p in _changed(run, wt) if p not in skip and not _ignored_path(p)
                     and before["files"].get(p) != _digest(run, wt, p))
    outside += sorted(p for p in before["files"] if p not in outside and before["files"][p] != _digest(run, wt, p))
    if outside:
        return "the resolver changed files outside the conflict: %s" % ", ".join(sorted(set(outside))[:10])
    return None


def discard(run: Run, wt: str, before: Dict[str, Any]) -> List[str]:
    """RS-04: after the merge is aborted, the untracked files the refused attempt created are removed (the abort
    already restored the tracked ones), so the next --resume does not find a dirty tree. Nothing that existed
    before the attempt is touched."""
    raw = run(["git", "-C", wt, "status", "--porcelain=v1", "-z", "--untracked-files=all"]).out
    removed = []
    for entry in raw.split("\0"):
        path = entry[3:]
        if entry.startswith("?? ") and path not in before["files"] and not _ignored_path(path):
            try:
                (Path(wt) / path).unlink()
                removed.append(path)
            except OSError:
                pass
    return removed


def conclude(run: Run, wt: str, conflicted: Sequence[str]) -> Optional[str]:
    """RS-04: stages the resolved files and commits the merge; the reason of a failure, else None."""
    added = run(["git", "-C", wt, "add", "-A", "--"] + list(conflicted))
    if not added.ok:
        return "git add failed: %s" % (added.err or added.out).strip()[:300]
    if run(["git", "-C", wt, "diff", "--name-only", "--diff-filter=U"]).out.strip():
        return "conflicts are still unmerged after staging"
    done = run(["git", "-C", wt, "-c", "core.editor=true", "commit", "--no-edit"])
    if not done.ok:
        return "merge commit failed: %s" % (done.err or done.out).strip()[:300]
    chain.commit_knowledge(run, wt)
    return None
