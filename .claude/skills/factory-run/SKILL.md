---
# harness: claude-skills 3.0.34 (core 4.1.33)
# >>> harness.frontmatter >>>
name: factory-run
description: "Runs one cycle of the software factory (Planner → human gate on the spec → Builder → Verifier with a fix loop) on a need or an approved spec."
disable-model-invocation: true
argument-hint: "<need | spec path> [--models \"role=modele;...\"] [--autonomy gate|auto] [--ship <cible> | --no-ship] [--worktree]"
# <<< harness.frontmatter <<<
---

<!-- harness.profile.software:debut -->
Drive a full cycle of this repository's software factory on the input `$ARGUMENTS`. You, the main session, are the orchestrator: you write neither code nor spec yourself, you delegate to the subagents `factory-planner`, `factory-builder` and `factory-verifier`, and you hold the gates.

## Core

The deterministic rules of the cycle are carried by the copy of the core under `.claude/harness/`: never reimplement them by hand. Below, `H` stands for `python3 .claude/harness/harness.py`: a shorthand of this text only. Write the command in full in every Bash call, one harness command per call: never define a shell variable for it (`H=…`, `R=…`) and never chain calls with `&&` or `;`. An unattended cycle allows each command by its prefix and denies any other form. Each command returns a JSON object; its `action` field dictates what follows: never skip a call or decide in the core's place.

**Every subagent launched is recorded** with `H factory-run record --run <run> --agent <name> --duration-ms <ms> --tokens <n>` (values from the Agent tool's usage block). Without a duration: `H begin --run <run> --slot <name>` just before the agent; without tokens: omit the option; a missing measurement is journaled as `null` and flagged, never blocking; if only known after the call, it completes the slot's last entry with `H journal amend --run <run> --slot <name> --duration-ms <ms> --tokens <n>` (add `--add` when the agent was relaunched: the measurements of each call are summed). The Verifier's output is written as is with the Write tool to `.harness/runs/verifier-<n>.md`, then passed via `--output` (never via stdin or through the shell: backticks, `$`, apostrophes). `--dead` if the agent died.

**Subagents in the foreground**: launch every subagent in the foreground (never `run_in_background`) and never end your turn while one is still working. A headless session (`claude -p`, a chained child) ends with your turn and kills any agent left running: the parent then reads the unfinished cycle as `abandoned`.

**Budgets**: when `record` returns `budget_warnings` (tokens or duration over `budgets` of `.claude/harness.json`, by default 300,000 tokens and 90 min per agent), tell the user, and give any later round to a fresh agent with a short summary.

**Gates**: `H gate decide --run <run> --id <id>`, then AskUserQuestion if the decision is `ask`, then `H gate answer --run <run> --id <id> --answer-file .harness/runs/gate-answer.txt` (answer written with Write; `reask` returned: ask the question again). With `--default`, the catalog's default answer is applied; with no interaction possible (headless), `H gate answer --run <run> --id <id> --headless`.

## 1. Qualify the input

Write `$ARGUMENTS` as is with the Write tool to `.harness/runs/factory-run-arguments.txt` (never on a shell command line: a need may contain quotes, `$` or backticks), then `H factory-run start --arguments-file .harness/runs/factory-run-arguments.txt`. The command opens the journal `.harness/runs/factory-run-<timestamp>.jsonl` and returns `mode`:

- `build` (spec `APPROVED`) → step 3;
- `approve` (spec `PROPOSED`, or `BLOCKED` fully answered: integrate the answers) → approval gate of step 2, then step 3;
- `plan` → treat `need` as the need → step 2.

Exit 1: spec `BLOCKED` with unanswered questions, or spec `DELIVERED`; display the stderr message (it cites the `STOP-*.md` file) and stop. When the result carries `model_warnings`, show them once (every role set to `inherit` in `models.json` runs on the session's model). When the result carries `scope_overlaps`, tell the user which active cycles share files with this spec (never blocking: they decide whether to wait for a merge). When it carries `carried_over` (a resumed batch: the tree holds the previous attempt's work on this same spec), tell the Builder to start from that work, check it against the spec and complete it, not to rebuild from scratch; the Verifier sees it whole in `git diff`. When it carries `permissions_missing`, tell the user once that the agents may be refused these Bash rules in auto mode (`rules`) and that `harness.py permissions grant --root .` adds them to `.claude/settings.local.json`; never run that command yourself, allowing a command is the user's decision. When it carries `allowed_commands` (an unattended cycle: the only project commands its allow list runs), give that list to every Builder and Verifier: the build and the tests use only these forms (through `quiet --`), never a command they guess.

**Denied command (unattended cycle)**: when an agent reports that a build or test command it needs was denied, do not end your turn with the run open and do not launch another round for it: write `{"reason": "<the denied command> is denied by the allow list", "spec": "<spec>", "items": ["<each denied command>"]}` with Write to `.harness/runs/stop-details.json`, run `H stop write --root . --skill factory-run --kind permission --run <run> --details-file .harness/runs/stop-details.json`, then `H deactivate` and stop. Never end a turn while the run is still `running` for any other reason either: follow the `action` until the core ends the run, or write a stop.

The command removes from `$ARGUMENTS` `--models "role=modele;…"` (roles `factory.planner`, `factory.builder`, `factory.verifier`, this cycle only; unknown role or value → exit 2) and returns `models`: pass each subagent the role's `model` parameter when `pass_param` is true, never for `inherit`. It also removes `--autonomy gate|auto` (this run only), `--ship <cible>`, `--no-ship`, `--deliver-only`, `--worktree` and the internal options `--chained-from`, `--chain-id`; the effective policy is returned (`autonomy`) and passed to any chained skill. With `--worktree`, a need first goes through the Plan phase in this session, then `H worktree create` and `H worktree transfer`, the child `factory-run <spec> --ship <cible>` runs in the worktree, waiting is done with `H chain wait`, and `H worktree remove --merged` cleans up if the PR is merged.

## 2. Plan phase and approval

1. Launch the `factory-planner` subagent with the full need. Record it.
2. Write `specs/SPEC-<need-slug>.md` headed by `Status: PROPOSED` followed, on contiguous lines, by `Blocking questions: Q<n>, … | none`, `Files scope: <globs>` (if the spec can bound it), `Depends on:`, `Priority:`, and `Delivered when: <condition>` when something beyond the verifier's approval conditions delivery (a device acceptance, a manual check). Each open question is `- Q<n> — <text>` with a `Default:` line (mandatory outside a blocking question).
3. `H factory-run bind --run <run> --spec <spec>` then `H spec settle --run <run> --file <spec>`. In `auto`, an unanswered blocking question sets the spec to `BLOCKED` and stops the cycle (exit 1, STOP `blocked`); otherwise each non-blocking question gets its `Default:` (`Answer: … (default applied automatically)`, a single `factory-run.questions` decision journaled). In `gate`, ask the questions (gate `factory-run.questions`, option `draft options`: the options of the draft).
4. Approval (gate `factory-run.approval`: `approval / iterate`): `H gate decide --run <run> --id factory-run.approval`, AskUserQuestion if `ask`, then `H gate answer --run <run> --id factory-run.approval --answer "<option>"` (or `--default`, or `--headless` with no interaction possible → stop, exit 1). Approved: `H spec set-status <spec> APPROVED`; otherwise iterate.
5. Never build without an approved spec.

Defaults under the `auto` policy: `factory-run.profile` → `first profile of the stamp` (the first profile in the stamp, the first one retained at installation); `factory-run.questions` → `Planner default` (the `Default:` declared by the Planner; nothing is invented, a blocking question blocks the spec); `factory-run.approval` → `approval` (approve, without waiting, a blocking question having already blocked the spec); `factory-run.ship` → `deliver and run ship-pr` (deliver and launch ship-pr; a green build is delivered when CH-02 holds; the other option is `do not deliver`).

## 3. Build phase

`H activate --run <run> --skill factory-run --session "${CLAUDE_SESSION_ID}" --spec <spec>` activates the scope hooks. Then launch the `factory-builder` subagent (fresh context) with the path of the approved spec. At the end of the cycle — success, failure or stop — `H deactivate --run <run> --session "${CLAUDE_SESSION_ID}"`. Any stop (exit 1, message `STOP: … (see <file>)`) is final: display the message and stop, no further command on this run.

## 4. Verify phase — fix loop, 3 iterations maximum

Record the Builder with its report (`--output`): when the result carries `missing_tests` (test names the Builder announced and that are found nowhere), give that list to the Verifier. Launch a `factory-verifier` subagent (blank context, independent of the Builder) with the spec path — from the second iteration on, also the previous round's `issues` and the diff since that round, so it re-checks those points first and does not redo from scratch what passed (it still runs the full test command) — record its JSON block, then according to `action`:

- `success` (`APPROVED` **and** `tests_passed` true): exit the loop;
- `fix`: launch a **new** `factory-builder` (never resume the previous one with SendMessage: its history would be re-read at every turn) with the spec, **the complete list of returned `issues`** (file, severity, description), the `git diff` of the previous round and the instruction to fix without regressing; then a new Verifier;
- `relaunch`: relaunch **once** the agent that died or whose output was unusable, without consuming an iteration;
- `fail`: **fail explicitly** by publishing `reason` and the remaining issues (3rd iteration not approved, or second failure of an agent). Never approve by exhaustion.

**A silent Verifier is not a satisfied Verifier**: never treat the absence of a verdict as an approval, never move on given a missing verdict. A cycle that delivers unverified code because its verifier went down is worse than a cycle that fails.

## 5. Final report

Modified files (`git status`), test result, verdict, number of iterations, journal path, next action. On `success` the spec is set to `DELIVERED` by the core, unless it declares `Delivered when: <condition>` (a device acceptance, a manual check): the core writes `Verified: <run>` in the spec header (the queue never reruns it) and the result carries `delivery_condition`; tell the user, and set `DELIVERED` only once they confirm it holds (`spec_status_command`).

Delivery (gate `factory-run.ship`, unless `--no-ship`): `H factory-run deliver --run <run> [--trailer "<attribution line>"]` creates the `factory/<slug>` branch if needed, commits `feat(factory): <title>` (never a push) and returns `ship_args`; without `--deliver-only`, invoke `ship-pr <ship_args>` through the Skill tool; condition false → nothing is committed, the reason is journaled, suggest `/ship-pr <cible>`. Outside delivery, do not commit in the user's place.
<!-- harness.profile.software:fin -->

## DuneOS specifics

When launching `factory-builder` or `factory-verifier`, give it this environment (Linux host, zsh):
- Run everything through `python3 tools/dbt.py …` — it bootstraps `tools/.dbt-venv` and the ESP-IDF environment itself. Never call `idf.py`, `export.sh`, a bare `pytest` or `tools/.dbt-venv/bin/python` directly: they are not on PATH or not permitted.
- Python tests: `python3 tools/dbt.py test` (all gates the machine can run; add `--qemu` for the QEMU bench). Host C suites: `make -C tests/host test`.
- Kernel build: `python3 tools/dbt.py flash kernel --build-only`; apps: `python3 tools/dbt.py buildall`. The board comes from `.duneos_board`; switching boards needs `python3 tools/dbt.py bspgen boards/<b>/board.yaml` and a full clean (CMake refuses otherwise).
- The harness copies the gitignored per-developer files (`.duneos_board`, `.duneos_idf`, `.duneos_port`) into every worktree it creates (`worktree.copy` in `.claude/harness.json`); never create or edit them.
- Hardware runs (LEG-37) are never done by the cycle: they go in the spec's `Delivered when:`.

<!-- rgkb:debut -->
<!-- rgkb: claude-skills 2.1.3 (rgkb 1.0.1) -->
## Repository knowledge base (rgkb)

For `factory-run`, two anchor points, without renumbering the steps:

- **Before the first phase that spends** (Plan, Scoping): `python3 .claude/rgkb/rgkb.py status`, then `python3 .claude/rgkb/rgkb.py index` if the index is stale: scoping on a stale index produces a wrong plan, the most expensive error in the chain.
- **At the final recording**, after approval: propose `mcp__rgkb__note_add` notes for what the code does not say (a decision and its reason, a pitfall, a measured result, a sensitive area). `subject` = file path or symbol, otherwise a stable free-form subject; `source` = the spec or protocol; one or two `tags`. **One to three notes per cycle, no more**; never record what the index finds on its own. The final report cites the notes added and reminds that `.knowledge/` gets committed.
<!-- rgkb:fin -->