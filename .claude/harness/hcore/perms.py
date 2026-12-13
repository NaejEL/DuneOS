# Permissions a cycle's agents need (issue #23).
#
# In auto mode, the permission classifier may refuse a subagent's command in the middle of a
# cycle (the builder's test command, the verifier's `git diff`, the core's own `harness.py`).
# The Bash commands a cycle needs are already declared once: `chain.allowed_tools` of the stamp,
# else the `--allowedTools` list of ci/factory.sh, the list a headless child receives.
#
# - `missing`: those Bash commands not covered by any `permissions.allow` rule of the project
#   (`.claude/settings.json`, `.claude/settings.local.json`) or of the user (`~/.claude/settings.json`,
#   `settings.local.json`). `factory-run start` returns them as `permissions_missing`; the
#   orchestrator shows them once, with the command below. Never blocking.
# - `grant`: adds the missing rules to `.claude/settings.local.json` (personal, not versioned),
#   merged without duplicating and keeping comments. Only the user runs it: allowing a command
#   is their decision. The harness guard still applies to an allowed command.

from __future__ import annotations

import re
from pathlib import Path
from typing import Any, Dict, List, Optional

from . import chain, fusion, jsonc

LOCAL_SETTINGS = Path(".claude") / "settings.local.json"
_BASH = re.compile(r"^Bash\((?P<pattern>.*)\)$")


def _pattern(rule: str) -> Optional[str]:
    """The command pattern of a Bash rule (`Bash(git:*)` is read as `git *`); `*` for a bare `Bash`."""
    if rule.strip() == "Bash":
        return "*"
    m = _BASH.match(rule.strip())
    if not m:
        return None
    pattern = m.group("pattern").strip()
    return pattern[:-2] + " *" if pattern.endswith(":*") else pattern


def covers(rule: str, needed: str) -> bool:
    """Does the allow `rule` cover the `needed` Bash rule? Exact pattern, or a `prefix *` rule whose
    prefix starts the needed pattern."""
    have, want = _pattern(rule), _pattern(needed)
    if have is None or want is None:
        return False
    if have in ("*", want):
        return True
    return have.endswith("*") and want.startswith(have[:-1])


def cycle_needs(root: Path) -> List[str]:
    """The Bash rules of the cycle: what a headless factory-run child is allowed (a bare `Bash` is
    left out: it would mean allowing every command)."""
    tools = chain.allowed_tools(Path(root), "factory-run")
    return [t for t in tools if _BASH.match(t)]


def settings_files(root: Path, home: Optional[Path] = None) -> List[Path]:
    home = Path.home() if home is None else Path(home)
    return [Path(root) / ".claude" / "settings.json", Path(root) / LOCAL_SETTINGS,
            home / ".claude" / "settings.json", home / ".claude" / "settings.local.json"]


def allowed(root: Path, home: Optional[Path] = None) -> List[str]:
    rules: List[str] = []
    for path in settings_files(root, home):
        try:
            data = jsonc.loads(path.read_text(encoding="utf-8")).value
        except (OSError, ValueError):
            continue
        allow = ((data or {}).get("permissions") or {}).get("allow") if isinstance(data, dict) else None
        rules += [r for r in allow or [] if isinstance(r, str)]
    return rules


def missing(root: Path, home: Optional[Path] = None) -> List[str]:
    rules = allowed(root, home)
    return [n for n in cycle_needs(root) if not any(covers(r, n) for r in rules)]


def check(root: Path, home: Optional[Path] = None) -> Dict[str, Any]:
    gap = missing(root, home)
    return {"needed": cycle_needs(root), "missing": gap,
            "grant": "harness.py permissions grant --root ." if gap else None}


def grant(root: Path, home: Optional[Path] = None) -> Dict[str, Any]:
    """Adds the missing rules to .claude/settings.local.json (created if absent)."""
    gap = missing(root, home)
    if not gap:
        return {"file": LOCAL_SETTINGS.as_posix(), "added": [], "state": fusion.IDENTICAL}
    plan = fusion.plan_json(Path(root) / LOCAL_SETTINGS, [fusion.op_array_union(("permissions", "allow"), gap)])
    states = fusion.write_plans(Path(root), {LOCAL_SETTINGS.as_posix(): plan})
    return {"file": LOCAL_SETTINGS.as_posix(), "added": gap, "state": states[LOCAL_SETTINGS.as_posix()]}
