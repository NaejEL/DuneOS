# Run tooling (issue #11): `runs stuck` lists the open runs nobody is moving; `--run` takes a run id.

import json
import os
import shlex
import subprocess
import time
import unittest

import helpers
import phase4
from hcore import factory, journal, runs, scope, stuck
from hcore.proc import Runner


def age(path, minutes):
    """Makes a run look idle for `minutes` (state and journal)."""
    moment = time.time() - minutes * 60
    for p in (path, runs.state_path(path)):
        os.utime(p, (moment, moment))


class ReasonTest(unittest.TestCase):
    def test_a_running_cycle_says_what_it_waits_for(self):
        self.assertIn("verifier was never launched",
                      stuck.reason({"skill": "factory-run", "status": "running", "expect": factory.VERIFIER}))
        self.assertIn("waiting for its %s" % factory.BUILDER,
                      stuck.reason({"skill": "factory-run", "status": "running", "expect": factory.BUILDER}))
        self.assertIn("chained child", stuck.reason({"skill": "factory-run", "status": "running", "chain_id": "x"}))

    def test_an_approved_cycle_with_a_delivery_expected_but_not_done(self):
        self.assertIn("never delivered", stuck.reason({"skill": "factory-run", "status": "success", "ship": "main"}))
        self.assertIsNone(stuck.reason({"skill": "factory-run", "status": "success", "ship": "main",
                                        "delivered": {"commit": "x"}}))
        self.assertIsNone(stuck.reason({"skill": "factory-run", "status": "success"}))   # no delivery asked
        self.assertIsNone(stuck.reason({"skill": "factory-run", "status": "failed"}))

    def test_ship_pr(self):
        self.assertIn("never opened", stuck.reason({"skill": "ship-pr", "pr": None}))
        self.assertIn("rounds not finished", stuck.reason({"skill": "ship-pr", "pr": 4, "exit": None}))
        self.assertIn("not merged", stuck.reason({"skill": "ship-pr", "pr": 4, "exit": "exhaustion"}))
        self.assertIsNone(stuck.reason({"skill": "ship-pr", "pr": 4, "merged": True}))
        self.assertIsNone(stuck.reason({"skill": "ship-pr", "gate_only": True}))

    def test_a_stopped_run_is_not_stuck(self):
        self.assertIsNone(stuck.reason({"skill": "factory-run", "status": "stopped", "stopped": {"kind": "gate"}}))


class ScanTest(helpers.TempDirCase):
    def setUp(self):
        super().setUp()
        self.repo = self.tmp / "repo"
        self.repo.mkdir()
        helpers.init_repo(self.repo)
        self.run = Runner(cwd=str(self.repo))

    def test_the_repository_and_its_worktrees_are_scanned_and_fresh_or_old_runs_skipped(self):
        idle = runs.create(self.repo, "factory-run", dict(factory.new_state(), spec="specs/SPEC-a.md"))
        age(idle, 45)
        fresh = runs.create(self.repo, "ship-pr", {"pr": None})
        ancient = runs.create(self.repo, "ship-pr", {"pr": None})
        age(ancient, 60 * 24 * 30)
        wt = self.tmp / "wt"
        res = subprocess.run(["git", "worktree", "add", "-q", "-b", "feature", str(wt)], cwd=str(self.repo),
                             capture_output=True, text=True)
        self.assertEqual(res.returncode, 0, res.stderr)
        child = runs.create(wt, "factory-run", dict(factory.new_state(), expect=factory.VERIFIER))
        age(child, 45)
        found = stuck.scan(self.run, self.repo, 30, 14)
        norm = lambda p: os.path.realpath(str(p))
        by_path = {norm(f["run"]): f for f in found}
        self.assertEqual(sorted(by_path), sorted([norm(idle), norm(child)]))
        self.assertNotIn(norm(fresh), by_path)
        self.assertIn("verifier", by_path[norm(child)]["reason"])
        self.assertEqual(by_path[norm(idle)]["spec"], "specs/SPEC-a.md")
        self.assertGreaterEqual(by_path[norm(idle)]["idle_min"], 44)

    def test_cli(self):
        idle = runs.create(self.repo, "ship-pr", {"pr": None})
        age(idle, 90)
        res = helpers.harness(["runs", "stuck"], self.repo)
        self.assertEqual(res.returncode, 0, res.stderr)
        data = json.loads(res.stdout)
        self.assertEqual(data["count"], 1)
        self.assertIn("never opened", data["stuck"][0]["reason"])


class ActiveTest(helpers.TempDirCase):
    def test_markers_of_the_repository_and_its_worktrees_are_listed_with_their_command(self):
        """Issue #21: a marker written in a worktree is listed from the main tree, stale ones flagged."""
        repo = self.tmp / "repo"
        repo.mkdir()
        helpers.init_repo(repo)
        wt = self.tmp / "wt"
        res = subprocess.run(["git", "worktree", "add", "-q", "-b", "feature", str(wt)], cwd=str(repo),
                             capture_output=True, text=True)
        self.assertEqual(res.returncode, 0, res.stderr)
        live = runs.create(wt, "factory-run", dict(factory.new_state(), spec="specs/SPEC-a.md"))
        scope.activate(wt, "factory-run", live.relative_to(wt).as_posix(), "sess-1", spec="specs/SPEC-a.md")
        done = runs.create(repo, "ship-pr", {"pr": 3})
        runs.save_state(done, dict(runs.load_state(done), status="success"))
        scope.activate(repo, "ship-pr", done.relative_to(repo).as_posix(), None)
        found = stuck.active(Runner(cwd=str(repo)), repo)
        by_skill = {f["skill"]: f for f in found}
        self.assertEqual(sorted(by_skill), ["factory-run", "ship-pr"])
        wt_entry = by_skill["factory-run"]
        self.assertEqual((wt_entry["session"], wt_entry["spec"], wt_entry["stale"], wt_entry["main"]),
                         ("sess-1", "specs/SPEC-a.md", False, False))
        self.assertIn('--root "%s"' % wt_entry["worktree"], wt_entry["deactivate"])
        self.assertIn('--session "sess-1"', wt_entry["deactivate"])
        self.assertEqual((by_skill["ship-pr"]["stale"], by_skill["ship-pr"]["main"], by_skill["ship-pr"]["session"]),
                         (True, True, None))
        res = helpers.harness(["runs", "active"], repo)
        self.assertEqual(res.returncode, 0, res.stderr)
        data = json.loads(res.stdout)
        self.assertEqual((data["live"], data["stale"]), (1, 1))
        args = shlex.split(wt_entry["deactivate"])[1:]                      # the listed command, run from the main tree
        res = helpers.harness(args, repo)
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(json.loads(res.stdout)["removed"], 1)
        self.assertEqual([f["skill"] for f in stuck.active(Runner(cwd=str(repo)), repo)], ["ship-pr"])


class OverlapTest(helpers.TempDirCase):
    def test_globs_overlap(self):
        for a, b in (("src/**", "src/a.py"), ("src/a/*.py", "src/a/b.py"), ("src/a/**", "src/**"), ("./x.md", "x.md")):
            self.assertTrue(stuck.globs_overlap(a, b), (a, b))
        for a, b in (("src/**", "tests/**"), ("docs/x.md", "docs/y.md"), ("app/*.kt", "app/build.gradle")):
            self.assertFalse(stuck.globs_overlap(a, b), (a, b))

    def test_an_active_cycle_on_the_same_files_is_reported_a_finished_or_disjoint_one_is_not(self):
        repo = self.tmp / "repo"
        helpers.init_repo(repo)
        specs = repo / "specs"
        specs.mkdir()
        for name, scope_line in (("SPEC-a.md", "src/core/**"), ("SPEC-b.md", "docs/**"), ("SPEC-c.md", "src/core/x.py")):
            (specs / name).write_text("# %s\n\nStatus: APPROVED\nFiles scope: %s\n" % (name, scope_line),
                                      encoding="utf-8")
        a = runs.create(repo, "factory-run", dict(factory.new_state(), spec="specs/SPEC-a.md"))
        runs.create(repo, "factory-run", dict(factory.new_state(), spec="specs/SPEC-b.md"))
        done = runs.create(repo, "factory-run", dict(factory.new_state(), spec="specs/SPEC-a.md"))
        runs.save_state(done, dict(runs.load_state(done), status="success"))
        found = stuck.overlaps(Runner(cwd=str(repo)), repo, "specs/SPEC-c.md", ["src/core/x.py"])
        self.assertEqual([f["spec"] for f in found], ["specs/SPEC-a.md"])
        self.assertEqual(os.path.realpath(found[0]["run"]), os.path.realpath(str(a)))
        self.assertEqual(found[0]["globs"], [["src/core/x.py", "src/core/**"]])


class StartOverlapTest(helpers.TempDirCase):
    def test_factory_run_start_reports_and_journals_an_overlap(self):
        """Issue #10, through the CLI: a second cycle on the same files gets `scope_overlaps`, journaled."""
        helpers.init_repo(self.tmp)
        for name in ("SPEC-a.md", "SPEC-b.md"):
            phase4.write_spec(self.tmp, name, phase4.spec_text("APPROUVEE", header=["Périmètre fichiers : src/**"]))
        starts = []
        for name in ("SPEC-a.md", "SPEC-b.md"):
            src = helpers.write_output(self.tmp, "factory-run-arguments.txt", "specs/" + name)
            res = helpers.harness(["factory-run", "start", "--arguments-file", src], self.tmp)
            self.assertEqual(res.returncode, 0, res.stderr)
            starts.append(json.loads(res.stdout))
        self.assertNotIn("scope_overlaps", starts[0])
        self.assertEqual([o["spec"] for o in starts[1]["scope_overlaps"]], ["specs/SPEC-a.md"])
        events = [r.get("event") for r in journal.read(self.tmp / starts[1]["run"])]
        self.assertIn("scope_overlap", events)
        self.assertEqual(journal.validate_file(self.tmp / starts[1]["run"]), [])


class RunIdTest(helpers.TempDirCase):
    def test_run_takes_its_id_or_its_state_file_and_says_what_to_pass(self):
        helpers.init_repo(self.tmp)
        run = runs.create(self.tmp, "ship-pr", {"pr": None})
        stem = run.name[: -len(".jsonl")]
        for given in (stem, run.name, ".harness/runs/" + stem, ".harness/runs/%s.state.json" % stem):
            res = helpers.harness(["begin", "--run", given, "--slot", "x"], self.tmp)
            self.assertEqual(res.returncode, 0, "%s: %s" % (given, res.stderr))
        res = helpers.harness(["begin", "--run", "factory-run-20990101-000000", "--slot", "x"], self.tmp)
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("<skill>-<timestamp>", res.stderr)


if __name__ == "__main__":
    unittest.main()
