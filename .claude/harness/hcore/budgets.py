# Per-agent budgets (issues #10 and #12): an agent that ran too long or read too much context is
# flagged when it is recorded, so the orchestrator hands the next round to a fresh agent.
#
# Limits: `budgets` of .claude/harness.json ({"agent_tokens": n, "agent_minutes": n}), else the
# defaults below; 0 turns a limit off. Never blocking: the result is a list of warnings.

from __future__ import annotations

import json
from pathlib import Path
from typing import Any, Dict, List, Optional

from . import gates

DEFAULTS = {"agent_tokens": 300000, "agent_minutes": 90}


def limits(root: Path) -> Dict[str, float]:
    out = dict(DEFAULTS)
    try:
        data = json.loads((Path(root) / gates.POLICY_FILE).read_text(encoding="utf-8-sig"))
    except (OSError, UnicodeDecodeError, ValueError):
        return out
    given = data.get("budgets") if isinstance(data, dict) else None
    for key in DEFAULTS:
        value = given.get(key) if isinstance(given, dict) else None
        if isinstance(value, (int, float)) and not isinstance(value, bool) and value >= 0:
            out[key] = value
    return out


def check(agent: str, tokens: Optional[int], duration_ms: Optional[int], limit: Dict[str, float]) -> List[str]:
    warnings: List[str] = []
    if tokens is not None and limit["agent_tokens"] and tokens > limit["agent_tokens"]:
        warnings.append("%s used %d tokens (budget %d): hand the next round to a fresh agent with a summary"
                        % (agent, tokens, limit["agent_tokens"]))
    if duration_ms is not None and limit["agent_minutes"] and duration_ms > limit["agent_minutes"] * 60000:
        warnings.append("%s ran %d min (budget %d min): check it progressed, not just stayed busy"
                        % (agent, duration_ms // 60000, limit["agent_minutes"]))
    return warnings
