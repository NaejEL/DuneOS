# Per-agent budgets (issues #10 and #12) and the tests a Builder announces (issue #10): flagged when
# the agent is recorded, never blocking.

import json
import unittest

import helpers
import phase4
from hcore import budgets


class BudgetTest(helpers.TempDirCase):
    def test_limits_default_and_from_the_stamp(self):
        self.assertEqual(budgets.limits(self.tmp), budgets.DEFAULTS)
        (self.tmp / ".claude").mkdir()
        (self.tmp / ".claude" / "harness.json").write_text(
            json.dumps({"budgets": {"agent_tokens": 1000, "agent_minutes": "x"}}), encoding="utf-8")
        self.assertEqual(budgets.limits(self.tmp), dict(budgets.DEFAULTS, agent_tokens=1000))

    def test_check(self):
        limit = {"agent_tokens": 1000, "agent_minutes": 1}
        self.assertEqual(budgets.check("b", 999, 60000, limit), [])
        self.assertEqual(len(budgets.check("b", 1001, 60001, limit)), 2)
        self.assertEqual(budgets.check("b", None, None, limit), [])
        self.assertEqual(budgets.check("b", 10 ** 9, 10 ** 9, {"agent_tokens": 0, "agent_minutes": 0}), [])

    def test_record_flags_an_agent_over_budget_and_goes_on(self):
        rel = phase4.write_spec(self.tmp, "SPEC-a.md", phase4.spec_text("APPROUVEE"))
        src = helpers.write_output(self.tmp, "factory-run-arguments.txt", rel)
        res = helpers.harness(["factory-run", "start", "--arguments-file", src], self.tmp)
        run = json.loads(res.stdout)["run"]
        res = helpers.harness(["factory-run", "record", "--run", run, "--agent", "factory-builder", "--model",
                               "inherit", "--duration-ms", "1", "--tokens", "400000"], self.tmp)
        self.assertEqual(res.returncode, 0, res.stderr)
        decision = json.loads(res.stdout)
        self.assertEqual(decision["action"], "verify")
        self.assertIn("fresh agent", decision["budget_warnings"][0])


class AnnouncedTestsTest(helpers.TempDirCase):
    def test_a_test_announced_by_the_builder_and_found_nowhere_is_reported(self):
        """Issue #10, point 5: `Tests added:` names are looked up with git grep before the Verifier."""
        helpers.init_repo(self.tmp)
        (self.tmp / "test_x.py").write_text("def test_real():\n    pass\n", encoding="utf-8")
        rel = phase4.write_spec(self.tmp, "SPEC-a.md", phase4.spec_text("APPROUVEE"))
        src = helpers.write_output(self.tmp, "factory-run-arguments.txt", rel)
        run = json.loads(helpers.harness(["factory-run", "start", "--arguments-file", src], self.tmp).stdout)["run"]
        report = helpers.write_output(self.tmp, "builder.md", "Done.\nTests added: test_real, test_imaginary\n")
        res = helpers.harness(["factory-run", "record", "--run", run, "--agent", "factory-builder", "--model",
                               "inherit", "--duration-ms", "1", "--output", report], self.tmp)
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(json.loads(res.stdout)["missing_tests"], ["test_imaginary"])

    def test_a_bold_label_is_read_like_a_plain_one(self):
        """`**Tests added:** a, b` and `**Tests added**: a` give the bare names."""
        from hcore import factory
        self.assertEqual(factory.tests_announced("**Tests added:** test_a, test_b"), ["test_a", "test_b"])
        self.assertEqual(factory.tests_announced("- **Tests added**: `test_c`"), ["test_c"])
        self.assertEqual(factory.tests_announced("Tests added: test_d"), ["test_d"])


if __name__ == "__main__":
    unittest.main()
