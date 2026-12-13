# The spec queue: FQ-01 to FQ-10.
#
# FQ-01 (the skill file and its frontmatter) is checked by the frontmatter gate of the verification (CA-38).

import json
import os
import sys
import time
import unittest

import helpers
import phase4
from hcore import queue as queue_mod
from hcore import journal, runs
from hcore.proc import Runner


def specs():
    return {
        "SPEC-dep-a.md": phase4.spec_text("APPROUVEE", "A", ["Priorité : 2"]),
        "SPEC-dep-b.md": phase4.spec_text("APPROUVEE", "B", ["Dépend de : SPEC-dep-a", "Priorité : 1"]),
        "SPEC-solo.md": phase4.spec_text("APPROUVEE", "Solo", ["Priorité : 3"]),
    }


def out(test, res, code=0):
    test.assertEqual(res.returncode, code, "stdout=%s\nstderr=%s" % (res.stdout, res.stderr))
    return json.loads(res.stdout) if res.stdout.strip() else None


class ListTest(helpers.TempDirCase):
    def test_fq02_fq03_the_statuses_and_the_errors(self):
        """FQ-02, FQ-03, FQ-04, CA-21: merged, delivered, in progress (a stale run is interrupted: proposed again), blocked, ready, proposed;
        a cycle and an unknown dependency are errors that make the specs ineligible."""
        work, _ = phase4.project(self.tmp, {
            "SPEC-merged.md": phase4.spec_text("LIVREE", "Merged"),
            "SPEC-proposed.md": phase4.spec_text("PROPOSEE", "Proposed"),
            "SPEC-running.md": phase4.spec_text("APPROUVEE", "Running"),
            "SPEC-blocked.md": phase4.spec_text("BLOQUEE", header=["Questions bloquantes : Q1"],
                                                questions=["- Q1 — a ?", "  Réponse :"]),
            "SPEC-ready.md": phase4.spec_text("BLOQUEE", header=["Questions bloquantes : Q1"],
                                              questions=["- Q1 — a ?", "  Réponse : yes"]),
            "SPEC-cycle-x.md": phase4.spec_text("PROPOSEE", header=["Dépend de : SPEC-cycle-y"]),
            "SPEC-cycle-y.md": phase4.spec_text("PROPOSEE", header=["Dépend de : SPEC-cycle-x"]),
            "SPEC-unknown-dep.md": phase4.spec_text("PROPOSEE", header=["Dépend de : SPEC-nowhere"]),
            "SPEC-approved.md": phase4.spec_text("APPROUVEE", "Approved"),
        })
        phase4.write_spec(work, "SPEC-delivered.md", phase4.spec_text("LIVREE", "Delivered"))     # local only: not pushed
        stale = runs.create(work, "factory-run", {"status": "running", "spec": "specs/SPEC-running.md"})
        old = time.time() - 3 * 3600
        import os
        os.utime(str(runs.state_path(stale)), (old, old))
        listing = queue_mod.scan(Runner(cwd=str(work)), work, "main")
        rows = {r["file"]: r for r in listing["specs"]}
        self.assertEqual(rows["SPEC-merged.md"]["status"], queue_mod.MERGED)
        self.assertEqual(rows["SPEC-delivered.md"]["status"], queue_mod.DELIVERED)
        self.assertEqual((rows["SPEC-running.md"]["status"], rows["SPEC-running.md"]["interrupted"]),
                         (queue_mod.PROPOSED, True))           # issue #33: a dead run frees its spec
        self.assertTrue(queue_mod.eligible(rows["SPEC-running.md"]))
        self.assertEqual(rows["SPEC-blocked.md"]["status"], queue_mod.BLOCKED)
        self.assertEqual(rows["SPEC-ready.md"]["status"], queue_mod.READY)
        self.assertEqual(rows["SPEC-proposed.md"]["status"], queue_mod.PROPOSED)
        self.assertEqual((rows["SPEC-approved.md"]["status"], rows["SPEC-approved.md"]["approved"]), (queue_mod.PROPOSED, True))
        self.assertEqual({r["status"] for r in rows.values()} - {"merged", "delivered", "in progress", "blocked",
                                                                  "proposed", "proposed (answers ready)"}, set())
        self.assertTrue(rows["SPEC-cycle-x.md"]["errors"] and rows["SPEC-cycle-y.md"]["errors"])
        self.assertTrue(any("unknown dependency SPEC-nowhere" in e for e in listing["errors"]))
        self.assertFalse(queue_mod.eligible(rows["SPEC-cycle-x.md"]))
        self.assertFalse(queue_mod.eligible(rows["SPEC-unknown-dep.md"]))
        self.assertFalse(queue_mod.eligible(rows["SPEC-proposed.md"]))         # issue #30: approved specs only
        self.assertFalse(queue_mod.eligible(rows["SPEC-ready.md"]))
        self.assertTrue(queue_mod.eligible(rows["SPEC-proposed.md"], include_proposed=True))
        self.assertTrue(queue_mod.eligible(rows["SPEC-ready.md"], include_proposed=True))
        self.assertTrue(queue_mod.eligible(rows["SPEC-approved.md"]))

    def test_issue33_a_live_run_is_in_progress_and_close_ends_a_dead_one(self):
        """Issue #33: a recent running run keeps its spec in progress; `factory-run close` marks it failed,
        journals why, removes its scope marker and frees the spec; closing an ended run changes nothing."""
        work, _ = phase4.project(self.tmp, {"SPEC-live.md": phase4.spec_text("APPROUVEE", "Live")})
        run = runs.create(work, "factory-run", {"status": "running", "spec": "specs/SPEC-live.md", "root": str(work)})
        from hcore import scope
        scope.activate(work, "factory-run", run.relative_to(work).as_posix(), "s1")
        rows = {r["file"]: r for r in queue_mod.scan(Runner(cwd=str(work)), work, "main")["specs"]}
        self.assertEqual(rows["SPEC-live.md"]["status"], queue_mod.IN_PROGRESS)
        res = helpers.harness(["factory-run", "close", "--run", str(run), "--root", str(work), "--reason", "killed"], work)
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(json.loads(res.stdout)["closed"], True)
        self.assertEqual(runs.load_state(run)["status"], "failed")
        self.assertIn('"event": "closed"', run.read_text(encoding="utf-8"))
        self.assertFalse((work / ".harness" / "runs" / "active" / "s1.json").exists())
        rows = {r["file"]: r for r in queue_mod.scan(Runner(cwd=str(work)), work, "main")["specs"]}
        self.assertTrue(queue_mod.eligible(rows["SPEC-live.md"]))
        again = helpers.harness(["factory-run", "close", "--run", str(run), "--root", str(work)], work)
        self.assertEqual({k: v for k, v in json.loads(again.stdout).items() if k != "run"},
                         {"status": "failed", "closed": False})

    def test_fq02_an_approved_cycle_with_a_delivery_condition_is_verified_not_eligible(self):
        """Issue #10: `Delivered when:` keeps the spec approved after a successful cycle: verified, never re-run."""
        work, _ = phase4.project(self.tmp, {
            "SPEC-device.md": phase4.spec_text("APPROVED", "Device", header=["Delivered when: the device acceptance passed"]),
        })
        done = runs.create(work, "factory-run", {"status": "success", "spec": "specs/SPEC-device.md"})
        self.assertTrue(done.exists())
        rows = {r["file"]: r for r in queue_mod.scan(Runner(cwd=str(work)), work, "main")["specs"]}
        self.assertEqual(rows["SPEC-device.md"]["status"], queue_mod.VERIFIED)
        self.assertFalse(queue_mod.eligible(rows["SPEC-device.md"]))

    def test_fq02_a_verified_marker_in_the_spec_needs_no_local_run(self):
        """Issue #10: a spec delivered by a worktree or another clone carries `Verified:`: never eligible again."""
        work, _ = phase4.project(self.tmp, {
            "SPEC-device.md": phase4.spec_text("APPROVED", "Device", header=[
                "Delivered when: the device acceptance passed", "Verified: factory-run-20261208-000000"]),
        })
        rows = {r["file"]: r for r in queue_mod.scan(Runner(cwd=str(work)), work, "main")["specs"]}
        self.assertEqual(rows["SPEC-device.md"]["status"], queue_mod.VERIFIED)
        self.assertFalse(queue_mod.eligible(rows["SPEC-device.md"]))

    def test_fq05_topological_then_priority_then_name(self):
        """FQ-05, FQ-06: dependencies first, ties by Priorité ascending (absent last) then name."""
        work, _ = phase4.project(self.tmp, specs())
        listing = queue_mod.scan(Runner(cwd=str(work)), work, "main")
        self.assertEqual([r["file"] for r in listing["specs"]], ["SPEC-dep-a.md", "SPEC-dep-b.md", "SPEC-solo.md"])
        self.assertEqual(listing["specs"][1]["unsatisfied"], ["SPEC-dep-a.md"])
        self.assertEqual(queue_mod.next_spec(listing, set())["file"], "SPEC-dep-a.md")
        self.assertEqual(queue_mod.next_spec(listing, {"SPEC-dep-a.md"})["file"], "SPEC-solo.md")      # b waits for a: merged

    def test_fq02_a_spec_removed_during_the_scan_is_skipped(self):
        """FQ-02: a worktree cleaned up by a batch slot while the coordinator scans must not crash the scan."""
        from pathlib import Path
        from unittest import mock
        work, _ = phase4.project(self.tmp, specs())
        real = Path.read_text

        def vanishing(path, *a, **kw):
            if path.name == "SPEC-solo.md":
                raise FileNotFoundError(str(path))
            return real(path, *a, **kw)

        with mock.patch.object(Path, "read_text", vanishing):
            listing = queue_mod.scan(Runner(cwd=str(work)), work, "main")
        self.assertEqual([r["file"] for r in listing["specs"]], ["SPEC-dep-a.md", "SPEC-dep-b.md"])

    def test_fq02_the_cli_lists_and_proposes(self):
        """FQ-02: `queue list` and `queue next` answer JSON; a failed fetch is a warning that falls back to the local ref."""
        work, remote = phase4.project(self.tmp, specs())
        d = out(self, helpers.harness(["queue", "list", "--root", str(work), "--target", "main"], work))
        self.assertEqual(len(d["specs"]), 3)
        helpers.git(work, "remote", "set-url", "origin", str(self.tmp / "gone.git"))
        d = out(self, helpers.harness(["queue", "list", "--root", str(work), "--target", "main"], work))
        self.assertTrue(d["warnings"])
        n = out(self, helpers.harness(["queue", "next", "--root", str(work), "--target", "main", "--no-fetch"], work))
        self.assertEqual(n["next"]["file"], "SPEC-dep-a.md")


class RunTest(helpers.TempDirCase):
    def env(self):
        return phase4.env_for(self.tmp, HCORE_GH=json.dumps([sys.executable, str(phase4.TESTS / "fake_gh.py")]),
                              HCORE_FAKE_GH_STATE=str(self.tmp / "gh.json"))

    def run_queue(self, work, *extra, autonomy="auto"):
        args = ["queue", "run", "--root", str(work), "--target", "main"] + (["--autonomy", autonomy] if autonomy else [])
        return helpers.harness(args + list(extra), work, env=self.env())

    def launched(self):
        return [c["args"].split()[0] for c in phase4.claude_calls(self.tmp)]

    def test_30_a_usage_limit_is_waited_out_and_the_spec_retried(self):
        """Issue #30: a child cut by a usage limit is retried after the reset time, journaled as waiting."""
        work, _ = phase4.project(self.tmp, {"SPEC-solo.md": phase4.spec_text("APPROUVEE", "Solo")})
        phase4.scenario(self.tmp, {"SPEC-solo.md": {"action": "limit", "times": 1}})
        d = out(self, self.run_queue(work))
        self.assertEqual(self.launched(), ["specs/SPEC-solo.md", "specs/SPEC-solo.md"])
        self.assertEqual([o["file"] for o in d["outcomes"]], ["SPEC-solo.md"])
        records = journal.read(queue_mod.latest_run(work))
        waiting = [r for r in records if r.get("result") == "waiting"]
        self.assertEqual(len(waiting), 1)
        self.assertIn("usage limit", waiting[0]["reason"])
        self.assertGreater(waiting[0]["until"], time.time())

    def test_30_a_real_failure_that_mentions_a_rate_limit_is_not_waited_out(self):
        """Issue #30: a test log or a spec about rate limiting ("429", "rate limit") in the child's output is a real
        failure; only the child's error fields or the CLI's own wording mean a usage limit."""
        from hcore import chain
        chain_id = "c-test"
        out_file, err_file = self.tmp / "child.out", self.tmp / "child.err"
        out_file.write_text("FAILED test_rate_limit: expected 429, got 200 (overloaded)\n", encoding="utf-8")
        err_file.write_text("", encoding="utf-8")
        card = chain.card_path(self.tmp, chain_id)
        card.parent.mkdir(parents=True, exist_ok=True)
        card.write_text(json.dumps({"out": str(out_file), "err": str(err_file)}), encoding="utf-8")
        now = time.time()
        self.assertIsNone(queue_mod.transient(self.tmp, {"id": chain_id}, now))
        out_file.write_text("Claude AI usage limit reached|%d\n" % int(now + 600), encoding="utf-8")
        self.assertGreater(queue_mod.transient(self.tmp, {"id": chain_id}, now), 600)
        self.assertEqual(queue_mod.transient(self.tmp, {"id": "none", "error": "overloaded"}, now),
                         queue_mod.RETRY_WAIT_S)

    def test_30_work_cut_in_the_middle_is_stashed_then_the_spec_retried(self):
        """Issue #30: a limit in the middle of a cycle leaves a dirty tree: kept in a named stash, then retried."""
        work, _ = phase4.project(self.tmp, {"SPEC-solo.md": phase4.spec_text("APPROUVEE", "Solo")})
        phase4.scenario(self.tmp, {"SPEC-solo.md": {"action": "limit", "times": 1, "partial": True}})
        out(self, self.run_queue(work))
        self.assertEqual(self.launched(), ["specs/SPEC-solo.md", "specs/SPEC-solo.md"])
        stash = helpers.git(work, "stash", "list")
        self.assertIn("factory-queue: partial work of SPEC-solo.md", stash)

    def test_30_only_approved_specs_run_unless_include_proposed(self):
        """Issue #30, maintainer's decision: unattended runs build only `Status: APPROVED` specs by default."""
        work, _ = phase4.project(self.tmp, {"SPEC-ok.md": phase4.spec_text("APPROUVEE", "Ok"),
                                            "SPEC-draft.md": phase4.spec_text("PROPOSEE", "Draft")})
        d = out(self, self.run_queue(work))
        self.assertEqual(self.launched(), ["specs/SPEC-ok.md"])
        self.assertIn("not approved", {x["file"]: x["reason"] for x in d["left"]}["SPEC-draft.md"])
        out(self, self.run_queue(work, "--include-proposed"))
        self.assertEqual(self.launched(), ["specs/SPEC-ok.md", "specs/SPEC-draft.md"])

    def test_30_a_failed_spec_does_not_stop_the_independent_ones(self):
        """Issue #30: dep-a fails -> dep-b (its dependent) is skipped, solo still runs; the end lists the failure."""
        work, _ = phase4.project(self.tmp, specs())
        phase4.scenario(self.tmp, {"SPEC-dep-a.md": {"action": "fail"}})
        res = self.run_queue(work)
        self.assertEqual(res.returncode, 1, res.stdout)
        self.assertEqual(self.launched(), ["specs/SPEC-dep-a.md", "specs/SPEC-solo.md"])
        self.assertIn("1 spec(s) failed, the others ran: SPEC-dep-a.md", res.stderr)
        status = queue_mod.status(Runner(cwd=str(work)), work, "main")
        self.assertEqual((status["state"], status["done"], [f["file"] for f in status["failed"]]),
                         ("finished with failures", ["SPEC-solo.md"], ["SPEC-dep-a.md"]))
        self.assertNotIn("SPEC-dep-a.md", [x["file"] for x in status["left"]])    # reported once, with its reason

    def test_30_three_failures_in_a_row_stop_the_queue(self):
        """Issue #30: a systemic failure does not burn the whole queue."""
        work, _ = phase4.project(self.tmp, {"SPEC-%d.md" % i: phase4.spec_text("APPROUVEE", str(i)) for i in range(4)})
        phase4.scenario(self.tmp, {"*": {"action": "fail"}})
        res = self.run_queue(work)
        self.assertEqual(res.returncode, 1)
        self.assertEqual(len(self.launched()), 3)
        self.assertIn("3 specs failed in a row", res.stderr)

    def test_30_an_interrupted_spec_is_resumed(self):
        """Issue #30: a spec whose run was cut (queue killed, reboot) more than 2 h ago is eligible again."""
        work, _ = phase4.project(self.tmp, {"SPEC-solo.md": phase4.spec_text("APPROUVEE", "Solo")})
        old = runs.create(work, "factory-run", {"status": "running", "spec": "specs/SPEC-solo.md"})
        stamp = time.time() - 3 * 3600
        os.utime(runs.state_path(old), (stamp, stamp))
        row = queue_mod.scan(Runner(cwd=str(work)), work, "main", fetch=False)["specs"][0]
        self.assertTrue(row["interrupted"])
        out(self, self.run_queue(work))
        self.assertEqual(self.launched(), ["specs/SPEC-solo.md"])

    def test_30_check_lists_every_wall_at_once(self):
        """Issue #30: nothing to run is blocking; a manual delivery and the specs it holds back are warned."""
        work, _ = phase4.project(self.tmp, {
            "SPEC-device.md": phase4.spec_text("APPROUVEE", "Device", ["Delivered when: the device test passed"]),
            "SPEC-after.md": phase4.spec_text("APPROUVEE", "After", ["Dépend de : SPEC-device"])})
        res = helpers.harness(["queue", "check", "--root", str(work), "--target", "main", "--autonomy", "auto"],
                              work, env=self.env())
        d = out(self, res)
        self.assertTrue(d["ok"], d)
        self.assertEqual(d["will_run"], ["SPEC-device.md"])
        only = out(self, helpers.harness(["queue", "check", "--root", str(work), "--target", "main", "--autonomy",
                                          "auto", "--only", "SPEC-after.md"], work, env=self.env()))
        self.assertEqual(only["will_run"], [])          # --only narrows the plan: SPEC-after waits for SPEC-device
        self.assertTrue(any("SPEC-device.md will stop at" in w and "SPEC-after.md will not run" in w
                            for w in d["warnings"]), d["warnings"])
        (self.tmp / "empty").mkdir()
        empty, _ = phase4.project(self.tmp / "empty", {})
        d = out(self, helpers.harness(["queue", "check", "--root", str(empty), "--target", "main"], empty,
                                      env=self.env()))
        self.assertFalse(d["ok"])
        self.assertTrue(any("nothing to run" in b for b in d["blocking"]))
        self.assertTrue(any("requires --autonomy auto" in b for b in d["blocking"]))

    def test_issue43_check_warns_about_files_a_headless_cycle_cannot_write(self):
        """Issue #43: a Files scope naming a protected config file is warned before the run, not met after 3 tries."""
        work, _ = phase4.project(self.tmp, {"SPEC-npm.md": phase4.spec_text(
            "APPROUVEE", "Npm", ["Files scope: front/.npmrc, src/**, tests/**"])})
        d = out(self, helpers.harness(["queue", "check", "--root", str(work), "--target", "main", "--autonomy", "auto"],
                                      work, env=self.env()))
        self.assertTrue(any(w.startswith("SPEC-npm.md: front/.npmrc: a protected config file") for w in d["warnings"]),
                        d["warnings"])

    def test_issue61_check_warns_when_no_build_or_test_command_is_recorded(self):
        """Issue #61: no params.build_command / test_command -> a warning naming the allowed project commands; both
        recorded -> no such warning."""
        work, _ = phase4.project(self.tmp, {"SPEC-a.md": phase4.spec_text("APPROUVEE", "A")})
        stamp = work / ".claude" / "harness.json"
        stamp.write_text(json.dumps({"chain": {"allowed_tools": ["Read", "Bash(tools/ci/*)"]}}), encoding="utf-8")
        check = ["queue", "check", "--root", str(work), "--target", "main", "--autonomy", "auto"]
        d = out(self, helpers.harness(check, work, env=self.env()))
        wall = [w for w in d["warnings"] if w.startswith("no build_command nor test_command recorded")]
        self.assertEqual(len(wall), 1, d["warnings"])
        self.assertTrue(wall[0].endswith(": tools/ci/*"), wall[0])
        stamp.write_text(json.dumps({"skills": {"software-factory": {"params": {"build_command": "tools/ci/build.sh",
                                                                                "test_command": "tools/ci/test.sh"}}},
                                     "chain": {"allowed_tools": ["Read", "Bash(tools/ci/*)"]}}), encoding="utf-8")
        d = out(self, helpers.harness(check, work, env=self.env()))
        self.assertFalse([w for w in d["warnings"] if "recorded in .claude/harness.json" in w], d["warnings"])

    def test_30_detach_survives_the_caller_and_status_follows_it(self):
        """Issue #30: `run --detach` returns at once; the queue runs on its own; `status` reads it."""
        work, _ = phase4.project(self.tmp, {"SPEC-solo.md": phase4.spec_text("APPROUVEE", "Solo")})
        self.assertEqual(queue_mod.status(Runner(cwd=str(work)), work, "main")["state"], "never run")
        d = out(self, self.run_queue(work, "--detach"))
        self.assertTrue(d["detached"])
        self.assertTrue((work / d["log"]).exists())
        deadline = time.time() + 60
        state = None
        while time.time() < deadline:
            res = helpers.harness(["queue", "status", "--root", str(work), "--target", "main"], work, env=self.env())
            state = out(self, res)
            if state["state"].startswith("finished"):
                break
            time.sleep(0.5)
        self.assertEqual((state["state"], state["done"]), ("finished", ["SPEC-solo.md"]), state)

    def test_fq06_order_dependencies_and_failure(self):
        """FQ-06, CA-22: topological order; b waits for a to be merged; a failing child stops the queue (kind child)
        and the spec is not launched a second time."""
        work, _ = phase4.project(self.tmp, specs())
        phase4.scenario(self.tmp, {"SPEC-dep-a.md": {"action": "merge"}, "SPEC-solo.md": {"action": "fail"}})
        res = self.run_queue(work)
        self.assertEqual(res.returncode, 1, res.stdout)
        self.assertIn("STOP:", res.stderr)
        launched = [c["args"].split()[0] for c in phase4.claude_calls(self.tmp)]
        self.assertEqual(launched, ["specs/SPEC-dep-a.md", "specs/SPEC-dep-b.md", "specs/SPEC-solo.md"])
        stop = sorted((work / ".harness" / "runs").glob("STOP-*.md"))[-1].read_text(encoding="utf-8")
        self.assertIn("— child", stop)
        self.assertIn("/factory-run specs/SPEC-solo.md", stop)
        journal_file = sorted((work / ".harness" / "runs").glob("factory-queue-*.jsonl"))[0]
        records = journal.read(journal_file)
        self.assertEqual(records[0]["event"], "autonomy")
        ended = [x for x in records if x["event"] == "chain" and x["result"] in ("done", "failed")]
        self.assertEqual(len(ended), 3)
        self.assertEqual(journal.validate_file(journal_file), [])
        for call in phase4.claude_calls(self.tmp):
            self.assertIn("--ship main", call["args"])

    def test_fq06_a_pr_left_open_does_not_stop_the_queue_but_blocks_its_dependents(self):
        """FQ-06: PR left open -> the queue continues; the dependents stay ineligible and are reported with the reason."""
        work, _ = phase4.project(self.tmp, specs())
        phase4.scenario(self.tmp, {"SPEC-dep-a.md": {"action": "open"}})
        res = self.run_queue(work)
        d = out(self, res)
        launched = [c["args"].split()[0] for c in phase4.claude_calls(self.tmp)]
        self.assertEqual(launched, ["specs/SPEC-dep-a.md", "specs/SPEC-solo.md"])
        reasons = {x["file"]: x["reason"] for x in d["left"]}
        self.assertIn("not merged", reasons["SPEC-dep-a.md"])
        self.assertIn("waits for SPEC-dep-a.md", reasons["SPEC-dep-b.md"])
        self.assertNotIn("SPEC-solo.md", reasons)

    def test_fq09_the_queue_requires_the_auto_policy(self):
        """FQ-09, CA-22: policy gate (the default here) -> exit 1, `requires --autonomy auto`; nothing launched."""
        work, _ = phase4.project(self.tmp, specs())
        res = self.run_queue(work, autonomy=None)
        self.assertEqual(res.returncode, 1)
        self.assertIn("requires --autonomy auto", res.stderr)
        self.assertEqual(phase4.claude_calls(self.tmp), [])

    def test_fq08_the_preconditions(self):
        """FQ-08: a dirty tree, or a project without the factory, stops with kind gate."""
        work, _ = phase4.project(self.tmp, specs())
        (work / "wip.txt").write_text("x", encoding="utf-8")
        res = self.run_queue(work)
        self.assertEqual(res.returncode, 1)
        self.assertIn("not clean", res.stderr)
        (work / "wip.txt").unlink()
        (work / ".claude" / "harness" / "harness.py").unlink()
        helpers.git(work, "add", "-A")
        helpers.git(work, "commit", "-q", "-m", "drop")
        res = self.run_queue(work)
        self.assertEqual(res.returncode, 1)
        self.assertIn("not installed", res.stderr)

    def test_fq07_a_second_coordinator_is_refused(self):
        """FQ-07, CA-22: the OS lock of the repository is exclusive."""
        work, _ = phase4.project(self.tmp, specs())
        with runs.locked_file(queue_mod.coordinator_lock(Runner(cwd=str(work)), work), 0):
            res = self.run_queue(work)
        self.assertEqual(res.returncode, 1)
        self.assertIn("locked by another", res.stderr)

    def test_fq10_the_journal_is_named_factory_queue(self):
        """FQ-10: .harness/runs/factory-queue-<ts>.jsonl."""
        work, _ = phase4.project(self.tmp, {"SPEC-solo.md": phase4.spec_text("APPROUVEE", "Solo")})
        out(self, self.run_queue(work))
        self.assertEqual(len(list((work / ".harness" / "runs").glob("factory-queue-*.jsonl"))), 1)


if __name__ == "__main__":
    unittest.main()
