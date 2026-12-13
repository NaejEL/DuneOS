# /factory-batch: parallel worktrees and a single ship at a time: FB-01 to FB-08.
#
# FB-01 (the skill file, disable-model-invocation) is checked by the frontmatter gate of the verification (CA-38).

import json
import subprocess
import unittest
from pathlib import Path

import helpers
import phase4
from hcore import batch, journal, queue as queue_mod, runs, worktrees
from hcore.proc import Runner


def out(test, res, code=0):
    test.assertEqual(res.returncode, code, "stdout=%s\nstderr=%s" % (res.stdout, res.stderr))
    return json.loads(res.stdout) if res.stdout.strip() else None


class OptionsTest(unittest.TestCase):
    def test_fb03_parallel_default_cap_and_errors(self):
        """FB-03, CA-24: default 2; 9 -> 4; 0 and x are usage errors."""
        self.assertEqual(batch.parse_parallel(None), 2)
        self.assertEqual(batch.parse_parallel("3"), 3)
        self.assertEqual(batch.parse_parallel("9"), 4)
        for bad in ("0", "x", "-1", "1.5", ""):
            with self.assertRaises(batch.BatchUsage):
                batch.parse_parallel(bad)

    def test_fb03_the_cli_refuses_a_bad_value_with_exit_2(self):
        """FB-03, CA-24."""
        for bad in ("0", "x"):
            res = helpers.harness(["batch", "run", "specs/*.md", "--parallel", bad], helpers.CORE)
            self.assertEqual(res.returncode, 2, bad)

    def test_fb02_the_globs_are_expanded_and_sorted_by_the_core(self):
        """FB-02: markdown files only, sorted, no duplicates, relative to the root."""
        with helpers.tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in ("SPEC-b.md", "SPEC-a.md", "notes.txt"):
                phase4.write_spec(root, name, "x")
            self.assertEqual(batch.expand(root, ["specs/*", "specs/SPEC-a.md"]), ["specs/SPEC-a.md", "specs/SPEC-b.md"])


class RunTest(helpers.TempDirCase):
    def project(self, specs, shared=False):
        work, remote = phase4.project(self.tmp, specs)
        if shared:
            (work / "shared.txt").write_text("base\n", encoding="utf-8")
            helpers.git(work, "add", "-A")
            helpers.git(work, "commit", "-q", "-m", "shared")
            helpers.git(work, "push", "-q", "origin", "main")
        return work

    def run_batch(self, work, *args, autonomy="auto"):
        cmd = ["batch", "run", "--root", str(work), "--target", "main"] + (["--autonomy", autonomy] if autonomy else [])
        return helpers.harness(cmd + list(args), work, env=phase4.env_for(self.tmp))

    def test_fb04_fb05_slots_single_ship_cleanup_and_collection(self):
        """FB-04, FB-05, FB-06, FB-08, CA-24: at most N builds at once, never two ships at once, every PR merged,
        the logs of the worktrees collected under .harness/runs/wt-<slug>/ before the removal."""
        work = self.project({"SPEC-a.md": phase4.spec_text("APPROUVEE", "A", ["Priorité : 1"]),
                             "SPEC-b.md": phase4.spec_text("APPROUVEE", "B", ["Priorité : 2"]),
                             "SPEC-c.md": phase4.spec_text("APPROUVEE", "C", ["Priorité : 3"])})
        phase4.scenario(self.tmp, {"*": {"action": "merge", "seconds": 1.2}})
        # the two first builds must overlap whatever the speed of the machine: the worktrees are created one at a
        # time (git_lock), so the second build starts late; the builds of a, b hold a 6 s window instead of 1.2 s
        phase4.scenario(self.tmp, {"SPEC-a.md": {"action": "merge", "seconds": 6}, "SPEC-b.md": {"action": "merge", "seconds": 6},
                                   "SPEC-c.md": {"action": "merge", "seconds": 0.2}})
        res = self.run_batch(work, "specs/*.md", "--parallel", "2")
        d = out(self, res)
        self.assertEqual(sorted(d["status"].values()), ["merged"] * 3)
        calls = phase4.claude_calls(self.tmp)
        builds = [c for c in calls if c["skill"] == "factory-run"]
        ships = sorted((c for c in calls if c["skill"] == "ship-pr"), key=lambda c: c["start"])
        self.assertEqual(len(builds), 3)
        self.assertEqual(len(ships), 3)
        self.assertTrue(all("--deliver-only" in c["args"] for c in builds))
        overlap = max(sum(1 for o in builds if o["start"] < c["end"] and c["start"] < o["end"]) for c in builds)
        self.assertLessEqual(overlap, 2)
        self.assertGreaterEqual(overlap, 2)                                  # the slots were really used in parallel
        for first, second in zip(ships, ships[1:]):
            self.assertLessEqual(first["end"], second["start"] + 0.05)       # one ship at a time
        for call in ships:
            self.assertIn("--spec specs/", call["args"])
        self.assertEqual(worktrees.load(worktrees.common_dir(Runner(cwd=str(work)), work)), [])
        self.assertEqual(len(list((work / ".harness" / "runs").glob("wt-*/factory-run-simulated.jsonl"))), 3)
        batch_journal = sorted((work / ".harness" / "runs").glob("factory-batch-*.jsonl"))[0]
        self.assertEqual(journal.validate_file(batch_journal), [])
        state = runs.load_state(batch_journal)
        self.assertEqual(state["parallel"], 2)
        self.assertEqual(helpers.git(work, "status", "--porcelain").strip(), "")

    def test_fb04_the_scheduler_fetches_at_most_once_per_interval(self):
        """FB-04: the scheduling scans fetch origin every 30 s, not at every 0.1 s turn."""
        b = batch.Batch(self.tmp, "main", 2, None, [], "auto")
        now = [100.0]
        b.clock = lambda: now[0]
        self.assertTrue(b.fetch_due())
        for _ in range(50):
            now[0] += 0.1
            self.assertFalse(b.fetch_due())
        now[0] += batch.FETCH_EVERY_S
        self.assertTrue(b.fetch_due())
        self.assertFalse(b.fetch_due())

    def test_fb06_resume_rebuilds_a_failed_spec_whose_original_was_moved_to_handoff(self):
        """FB-06, WT-05: a spec transferred then failed is recovered from handoff/ on --resume and built again."""
        work = self.project({})
        (work / ".git" / "info" / "exclude").write_text(
            ".harness/runs/\n.claude/findings.jsonl\n.claude/findings.lock\nspecs/\n", encoding="utf-8")
        phase4.write_spec(work, "SPEC-a.md", phase4.spec_text("APPROUVEE", "A"))      # local only: transferred, original moved
        phase4.scenario(self.tmp, {"*": {"action": "fail"}})
        res = self.run_batch(work, "specs/*.md")
        self.assertEqual(res.returncode, 1, res.stdout + res.stderr)
        self.assertFalse((work / "specs" / "SPEC-a.md").exists())
        self.assertEqual(len(list((work / ".harness" / "runs" / "handoff").glob("*-SPEC-a.md"))), 1)
        batch_id = sorted((work / ".harness" / "runs").glob("factory-batch-*.jsonl"))[0].name[len("factory-batch-"):-len(".jsonl")]
        phase4.scenario(self.tmp, {"*": {"action": "open"}})
        d = out(self, self.run_batch(work, "--resume", batch_id))
        self.assertEqual(d["status"]["specs/SPEC-a.md"], "open")
        self.assertEqual(len([c for c in phase4.claude_calls(self.tmp) if c["skill"] == "factory-run"]), 2)

    def test_issue44_a_ship_child_that_never_started_ship_pr_fails_the_spec(self):
        """Issue #44: a ship child that exits cleanly without a ship-pr run opened no PR: failed, never `open`."""
        work = self.project({"SPEC-a.md": phase4.spec_text("APPROUVEE", "A")})
        phase4.scenario(self.tmp, {"*": {"action": "open", "ship": "silent"}})
        res = self.run_batch(work, "specs/*.md")
        self.assertEqual(res.returncode, 1, res.stdout + res.stderr)
        self.assertIn("without starting ship-pr", res.stderr)
        self.assertEqual([c["skill"] for c in phase4.claude_calls(self.tmp)], ["factory-run", "ship-pr"])

    def test_issue55_resume_ships_a_delivered_spec_instead_of_rebuilding_it(self):
        """Issue #55: the cycle delivered, its ship failed: on --resume the spec goes to the ship queue, no second
        factory-run (which would stop on "spec already delivered")."""
        work = self.project({"SPEC-a.md": phase4.spec_text("APPROUVEE", "A")})
        phase4.scenario(self.tmp, {"*": {"action": "open", "ship": "silent"}})
        self.assertEqual(self.run_batch(work, "specs/*.md").returncode, 1)
        journal_path = sorted((work / ".harness" / "runs").glob("factory-batch-*.jsonl"))[0]
        self.assertEqual(runs.load_state(journal_path)["specs"]["specs/SPEC-a.md"], "failed")
        phase4.scenario(self.tmp, {"*": {"action": "open"}})
        d = out(self, self.run_batch(work, "--resume", journal_path.stem))
        self.assertEqual(d["status"]["specs/SPEC-a.md"], "open")
        self.assertEqual([c["skill"] for c in phase4.claude_calls(self.tmp)], ["factory-run", "ship-pr", "ship-pr"])

    def test_issue37_a_cycle_without_its_delivery_commit_fails_instead_of_a_rebase_conflict(self):
        """Issue #37: an approved child that committed nothing is a failed spec, never shipped nor a conflict."""
        work = self.project({"SPEC-a.md": phase4.spec_text("APPROUVEE", "A")})
        phase4.scenario(self.tmp, {"*": {"action": "nodeliver"}})
        res = self.run_batch(work, "specs/*.md")
        self.assertEqual(res.returncode, 1, res.stdout + res.stderr)
        self.assertIn("ended without its delivery commit", res.stderr)
        self.assertNotIn("conflict", res.stderr)
        self.assertEqual([c["skill"] for c in phase4.claude_calls(self.tmp)], ["factory-run"])

    def test_issue37_resume_carries_the_previous_attempt_over_and_delivers_it(self):
        """Issue #37: the reused worktree's leftover work is the new cycle's starting point, committed by its delivery."""
        work = self.project({"SPEC-a.md": phase4.spec_text("APPROUVEE", "A")})
        phase4.scenario(self.tmp, {"*": {"action": "fail", "partial": True}})
        self.assertEqual(self.run_batch(work, "specs/*.md").returncode, 1)
        journal_path = sorted((work / ".harness" / "runs").glob("factory-batch-*.jsonl"))[0]
        wt = runs.load_state(journal_path)["info"]["specs/SPEC-a.md"]["worktree"]
        self.assertTrue((Path(wt) / "partial.txt").exists())
        phase4.scenario(self.tmp, {"*": {"action": "open"}})
        d = out(self, self.run_batch(work, "--resume", journal_path.stem))   # issue #48: the name the journal prints
        self.assertEqual(d["status"]["specs/SPEC-a.md"], "open")
        resumed = [c for c in phase4.claude_calls(self.tmp) if c["skill"] == "factory-run"][-1]
        self.assertIn("--carry-over", resumed["args"])      # the previous attempt's work is the starting point
        self.assertIn("partial.txt", helpers.git(Path(wt), "show", "--stat", "HEAD"))   # and it was delivered

    def test_issue37_a_first_build_with_a_transferred_spec_is_started_with_carry_over(self):
        """Issue #37: a fresh worktree dirty only from its transferred spec: without --carry-over, the cycle would
        start "dirty at start" and its delivery would be refused."""
        work = self.project({"SPEC-a.md": phase4.spec_text("APPROUVEE", "A")})
        phase4.write_spec(work, "SPEC-a.md", phase4.spec_text("APPROUVEE", "A, edited"))
        helpers.git(work, "commit", "-q", "-am", "edit the spec, not pushed")      # differs from origin: transferred
        phase4.scenario(self.tmp, {"*": {"action": "open"}})
        res = self.run_batch(work, "specs/*.md")
        calls = [c for c in phase4.claude_calls(self.tmp) if c["skill"] == "factory-run"]
        self.assertTrue(calls, res.stdout + res.stderr)
        self.assertIn("--carry-over", calls[0]["args"])

    def test_issue37_carry_over_makes_the_previous_work_the_cycle_s_own(self):
        """Issue #37: `factory-run start --carry-over` on a dirty tree: not dirty at start (deliverable), paths listed."""
        helpers.init_repo(self.tmp)
        phase4.write_spec(self.tmp, "SPEC-a.md", phase4.spec_text("APPROUVEE", "A"))
        helpers.git(self.tmp, "add", "-A")
        helpers.git(self.tmp, "commit", "-q", "-m", "spec")
        (self.tmp / "partial.txt").write_text("half done\n", encoding="utf-8")
        for extra, dirty in (("", True), (" --carry-over", False)):
            src = helpers.write_output(self.tmp, "factory-run-arguments.txt", "specs/SPEC-a.md" + extra)
            res = helpers.harness(["factory-run", "start", "--arguments-file", src], self.tmp)
            self.assertEqual(res.returncode, 0, res.stderr)
            data = json.loads(res.stdout)
            self.assertEqual(data["dirty_at_start"], dirty, extra)
            self.assertEqual("partial.txt" in (data.get("carried_over") or []), not dirty)
        # a fresh worktree dirty only from its transferred spec: deliverable, and nothing reported as carried over
        (self.tmp / "partial.txt").unlink()
        (self.tmp / ".git" / "info" / "exclude").write_text(".harness/\n", encoding="utf-8")    # as in a worktree
        phase4.write_spec(self.tmp, "SPEC-a.md", phase4.spec_text("APPROUVEE", "A, edited"))
        src = helpers.write_output(self.tmp, "factory-run-arguments.txt", "specs/SPEC-a.md --carry-over")
        data = json.loads(helpers.harness(["factory-run", "start", "--arguments-file", src], self.tmp).stdout)
        self.assertEqual((data["dirty_at_start"], data.get("carried_over")), (False, None))

    def test_fb06_resume_reevaluates_a_spec_recorded_ineligible(self):
        """FB-06: a spec recorded `ineligible` may have become eligible: --resume looks at it again and builds it."""
        work = self.project({"SPEC-a.md": phase4.spec_text("APPROUVEE", "A")})
        phase4.scenario(self.tmp, {"*": {"action": "fail"}})
        self.assertEqual(self.run_batch(work, "specs/*.md").returncode, 1)
        journal_path = sorted((work / ".harness" / "runs").glob("factory-batch-*.jsonl"))[0]
        state = runs.load_state(journal_path)
        state["specs"]["specs/SPEC-a.md"] = "ineligible"          # as recorded when the spec was blocked
        runs.save_state(journal_path, state)
        batch_id = journal_path.name[len("factory-batch-"):-len(".jsonl")]
        phase4.scenario(self.tmp, {"*": {"action": "merge"}})
        d = out(self, self.run_batch(work, "--resume", batch_id))
        self.assertEqual(d["status"]["specs/SPEC-a.md"], "merged")
        self.assertEqual(d["not_eligible"], [])

    def test_fb05_a_non_trivial_conflict_aborts_the_merge_and_stops_with_the_worktree_kept(self):
        """FB-05, CA-24, issue #57: merge conflict -> `merge --abort`, stop `conflict`, the worktree is kept, the first
        PR merged; once the target is merged into the branch by hand, --resume ships it without conflicting again."""
        work = self.project({"SPEC-a.md": phase4.spec_text("APPROUVEE", "A", ["Priorité : 1"]),
                             "SPEC-b.md": phase4.spec_text("APPROUVEE", "B", ["Priorité : 2"])}, shared=True)
        phase4.scenario(self.tmp, {"SPEC-a.md": {"action": "merge", "files": {"shared.txt": "from a\n"}},
                                   "SPEC-b.md": {"action": "merge", "files": {"shared.txt": "from b\n"}}})
        res = self.run_batch(work, "specs/*.md", "--parallel", "2")
        self.assertEqual(res.returncode, 1, res.stdout)
        self.assertIn("STOP:", res.stderr)
        stop = sorted((work / ".harness" / "runs").glob("STOP-*.md"))[-1].read_text(encoding="utf-8")
        self.assertIn("— conflict", stop)
        self.assertIn("/factory-batch --resume", stop)
        self.assertIn("shared.txt", stop)
        self.assertIn("the resolver wrote no verdict", stop)              # RS-04: the resolver child did nothing
        calls = [c for c in phase4.claude_calls(self.tmp) if c["skill"] == "ship-pr"]
        self.assertEqual(len(calls), 1)                                      # b was never shipped
        entries = worktrees.load(worktrees.common_dir(Runner(cwd=str(work)), work))
        self.assertEqual([e["branch"] for e in entries], ["factory/b"])
        wt = entries[0]["path"]
        self.assertEqual(helpers.git(Path(wt), "status", "--porcelain").strip(), "")       # the merge was aborted
        self.assertTrue(any(c[:1] == ["-C"] and "merge" in c and "--abort" in c for c in phase4.git_calls(self.tmp)))
        self.assertFalse(any(c[:1] == ["-C"] and "rebase" in c for c in phase4.git_calls(self.tmp)))
        # issue #57: the maintainer merges the target into the branch and resolves; the resume keeps that resolution
        helpers.git(Path(wt), "fetch", "-q", "origin", "main")
        subprocess.run(["git", "-C", wt, "merge", "-q", "origin/main"], capture_output=True)
        (Path(wt) / "shared.txt").write_text("from a\nfrom b\n", encoding="utf-8")
        helpers.git(Path(wt), "add", "shared.txt")
        helpers.git(Path(wt), "commit", "-q", "--no-edit")
        journal_path = sorted((work / ".harness" / "runs").glob("factory-batch-*.jsonl"))[0]
        d = out(self, self.run_batch(work, "--resume", journal_path.stem))
        self.assertEqual(d["status"]["specs/SPEC-b.md"], "merged")

    # -- RS-01 to RS-05: the conflict resolver

    def conflict_batch(self, resolve=None, files=None, config=None):
        """Two specs appending to shared.txt: b conflicts when it is merged after a. `resolve` is the plan of the
        simulated resolver child, `files` extra files committed to the project before the run."""
        work = self.project({"SPEC-a.md": phase4.spec_text("APPROUVEE", "A", ["Priorité : 1"]),
                             "SPEC-b.md": phase4.spec_text("APPROUVEE", "B", ["Priorité : 2"])}, shared=True)
        for name, content in (files or {}).items():
            (work / name).parent.mkdir(parents=True, exist_ok=True)
            (work / name).write_text(content, encoding="utf-8")
        if files:
            helpers.git(work, "add", "-A")
            helpers.git(work, "commit", "-q", "-m", "config")
            helpers.git(work, "push", "-q", "origin", "main")
        b = {"action": "merge", "files": {"shared.txt": "base\nfrom b\n"}}
        if resolve is not None:
            b["resolve"] = resolve
        phase4.scenario(self.tmp, {"SPEC-a.md": {"action": "merge", "files": {"shared.txt": "base\nfrom a\n"}},
                                   "SPEC-b.md": b})
        return work, self.run_batch(work, "specs/*.md", "--parallel", "2")

    def resolver_calls(self):
        return [c for c in phase4.claude_calls(self.tmp) if c["skill"] == "resolve-conflict"]

    def batch_events(self, work, kind):
        path = sorted((work / ".harness" / "runs").glob("factory-batch-*.jsonl"))[0]
        return [r for r in journal.read(path) if r.get("event") == kind]

    def test_rs03_rs04_the_resolver_keeps_both_sides_and_the_spec_ships(self):
        """RS-02 to RS-04: the merge is left to the resolver child (model batch.resolver, sonnet by default), the core
        checks and commits it, the spec ships; the target then holds both additions."""
        work, res = self.conflict_batch({"files": {"shared.txt": "base\nfrom a\nfrom b\n"},
                                         "verdict": {"resolved": True, "checks": "tests ok", "summary": "both kept"}})
        d = out(self, res)
        self.assertEqual(d["status"], {"specs/SPEC-a.md": "merged", "specs/SPEC-b.md": "merged"})
        calls = self.resolver_calls()
        self.assertEqual(len(calls), 1)
        argv = calls[0]["argv"]
        self.assertEqual(argv[argv.index("--model") + 1], "sonnet")
        self.assertIn("shared.txt", calls[0]["args"])
        self.assertIn("Bash(git show *)", argv[argv.index("--allowedTools") + 1])
        events = self.batch_events(work, "resolve")
        self.assertEqual([(e["result"], e["files"], e["summary"]) for e in events],
                         [("resolved", ["shared.txt"], "both kept")])
        helpers.git(work, "fetch", "-q", "origin", "main")
        self.assertEqual(helpers.git(work, "show", "origin/main:shared.txt"), "base\nfrom a\nfrom b\n")

    def test_rs02_the_resolver_model_comes_from_models_json(self):
        """RS-02: batch.resolver=opus in .claude/models.json -> --model opus; inherit -> no --model."""
        verdict = {"files": {"shared.txt": "base\nfrom a\nfrom b\n"}, "verdict": {"resolved": True}}
        work, res = self.conflict_batch(verdict, files={".claude/models.json": '{"batch.resolver": "opus"}'})
        out(self, res)
        argv = self.resolver_calls()[0]["argv"]
        self.assertEqual(argv[argv.index("--model") + 1], "opus")

    def test_rs02_an_inherited_resolver_model_passes_no_model_flag(self):
        verdict = {"files": {"shared.txt": "base\nfrom a\nfrom b\n"}, "verdict": {"resolved": True}}
        work, res = self.conflict_batch(verdict, files={".claude/models.json": '{"batch.resolver": "inherit"}'})
        out(self, res)
        self.assertNotIn("--model", self.resolver_calls()[0]["argv"])

    def assert_refused(self, work, res, reason):
        self.assertEqual(res.returncode, 1, res.stdout)
        stop = sorted((work / ".harness" / "runs").glob("STOP-*.md"))[-1].read_text(encoding="utf-8")
        self.assertIn("— conflict", stop)
        self.assertIn("conflict resolver was refused", stop)
        self.assertIn(reason, stop)
        entries = worktrees.load(worktrees.common_dir(Runner(cwd=str(work)), work))
        wt = Path(entries[0]["path"])
        self.assertEqual(helpers.git(wt, "status", "--porcelain").strip(), "")          # the merge was aborted
        self.assertFalse((wt / ".git").is_file() and (wt / "MERGE_HEAD").exists())
        self.assertEqual([e["result"] for e in self.batch_events(work, "resolve")], ["refused"])

    def test_rs04_a_resolver_that_gives_up_stops_the_batch_with_its_reason(self):
        """RS-04: verdict resolved false -> merge aborted, STOP conflict quoting the resolver's reason."""
        work, res = self.conflict_batch({"verdict": {"resolved": False, "reason": "both sides rename the API"}})
        self.assert_refused(work, res, "both sides rename the API")

    def test_rs04_markers_left_are_refused_even_with_a_positive_verdict(self):
        work, res = self.conflict_batch({"verdict": {"resolved": True}})
        self.assert_refused(work, res, "conflict markers are left in shared.txt")

    def test_rs04_a_change_outside_the_conflicted_files_is_refused(self):
        work, res = self.conflict_batch({"files": {"shared.txt": "base\nfrom a\nfrom b\n", "other.txt": "x\n"},
                                         "verdict": {"resolved": True}})
        self.assert_refused(work, res, "outside the conflict: other.txt")

    def test_rs04_a_resolver_that_cannot_start_aborts_the_merge(self):
        """RS-04 (PR #60 review): an error before the child (an invalid batch.resolver model) is a refusal, the merge
        aborted, never a worktree left mid-merge."""
        work, res = self.conflict_batch({"verdict": {"resolved": True}},
                                        files={".claude/models.json": '{"batch.resolver": "bogus"}'})
        self.assert_refused(work, res, "the conflict resolver failed")
        self.assertEqual(self.resolver_calls(), [])

    def test_rs01_the_resolver_can_be_turned_off(self):
        """RS-01: chain.resolve_conflicts false -> no resolver child, the merge aborted at once."""
        work, res = self.conflict_batch({"verdict": {"resolved": True}},
                                        files={".claude/harness.json": '{"chain": {"resolve_conflicts": false}}'})
        self.assertEqual(res.returncode, 1, res.stdout)
        self.assertEqual(self.resolver_calls(), [])
        stop = sorted((work / ".harness" / "runs").glob("STOP-*.md"))[-1].read_text(encoding="utf-8")
        self.assertIn("— conflict", stop)
        self.assertNotIn("resolver", stop)

    def test_fb04_a_spec_whose_dependency_is_in_the_batch_waits_for_its_merge(self):
        """FB-04: b depends on a: b is built only after a is merged."""
        work = self.project({"SPEC-a.md": phase4.spec_text("APPROUVEE", "A"),
                             "SPEC-b.md": phase4.spec_text("APPROUVEE", "B", ["Dépend de : SPEC-a"])})
        phase4.scenario(self.tmp, {"*": {"action": "merge", "seconds": 0.2}})
        d = out(self, self.run_batch(work, "specs/*.md", "--parallel", "2"))
        self.assertEqual(sorted(d["status"].values()), ["merged", "merged"])
        calls = phase4.claude_calls(self.tmp)
        build_a = next(c for c in calls if c["skill"] == "factory-run" and "SPEC-a.md" in c["args"])
        build_b = next(c for c in calls if c["skill"] == "factory-run" and "SPEC-b.md" in c["args"])
        ship_a = next(c for c in calls if c["skill"] == "ship-pr" and "SPEC-a.md" in c["args"])
        self.assertGreaterEqual(build_b["start"], ship_a["end"])
        self.assertGreater(build_b["start"], build_a["end"])

    def test_fb02_the_specs_that_are_not_eligible_are_reported(self):
        """FB-02: a blocked spec is not launched and appears in `not_eligible`."""
        work = self.project({"SPEC-a.md": phase4.spec_text("APPROUVEE", "A"),
                             "SPEC-z.md": phase4.spec_text("BLOQUEE", header=["Questions bloquantes : Q1"],
                                                          questions=["- Q1 — a ?", "  Réponse :"])})
        phase4.scenario(self.tmp, {"*": {"action": "merge"}})
        d = out(self, self.run_batch(work, "specs/*.md"))
        self.assertEqual([x["file"] for x in d["not_eligible"]], ["specs/SPEC-z.md"])
        self.assertEqual(d["status"]["specs/SPEC-a.md"], "merged")

    def test_fb07_the_batch_requires_the_auto_policy_and_one_coordinator(self):
        """FB-07: FQ-09 and FQ-07 apply to the batch."""
        work = self.project({"SPEC-a.md": phase4.spec_text("APPROUVEE", "A")})
        res = self.run_batch(work, "specs/*.md", autonomy=None)
        self.assertEqual(res.returncode, 1)
        self.assertIn("requires --autonomy auto", res.stderr)
        with runs.locked_file(queue_mod.coordinator_lock(Runner(cwd=str(work)), work), 0):
            res = self.run_batch(work, "specs/*.md")
        self.assertEqual(res.returncode, 1)
        self.assertIn("locked by another", res.stderr)

    def test_fb06_resume_of_an_unknown_batch_is_a_usage_error(self):
        """FB-06: --resume <id> needs an existing state."""
        work = self.project({"SPEC-a.md": phase4.spec_text("APPROUVEE", "A")})
        res = self.run_batch(work, "--resume", "20200101-000000")
        self.assertEqual(res.returncode, 2)
        self.assertIn("unknown batch", res.stderr)
        self.assertIn("factory-batch-", res.stderr)

    def test_issue48_resume_takes_the_batch_as_printed(self):
        """Issue #48: the timestamp, the journal name, a path and the state file all name the same batch."""
        for value in ("20261213-012451", "factory-batch-20261213-012451", "factory-batch-20261213-012451.jsonl",
                      ".harness/runs/factory-batch-20261213-012451.state.json"):
            self.assertEqual(batch.batch_id(value), "20261213-012451", value)


if __name__ == "__main__":
    unittest.main()
