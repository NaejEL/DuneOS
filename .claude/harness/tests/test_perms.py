# Issue #23: the Bash rules a cycle's agents need, checked against the allow rules, granted on request.

import json
import unittest

import helpers
import phase4
from hcore import chain, perms


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data) if not isinstance(data, str) else data, encoding="utf-8")


BASE = ["Bash(git *)", "Bash(python *)", "Bash(npm test)"]
QUIET = ["Bash(python .claude/harness/harness.py quiet -- git *)",
         "Bash(python .claude/harness/harness.py quiet -- python *)",
         "Bash(python .claude/harness/harness.py quiet -- npm test)"]


class CoversTest(unittest.TestCase):
    def test_exact_prefix_colon_and_bare_rules(self):
        self.assertTrue(perms.covers("Bash(git *)", "Bash(git *)"))
        self.assertTrue(perms.covers("Bash(git:*)", "Bash(git *)"))
        self.assertTrue(perms.covers("Bash", "Bash(npm test)"))
        self.assertTrue(perms.covers("Bash(npm *)", "Bash(npm test)"))
        self.assertFalse(perms.covers("Bash(npm test)", "Bash(npm *)"))
        self.assertFalse(perms.covers("Bash(git status)", "Bash(git *)"))
        self.assertFalse(perms.covers("Read", "Bash(git *)"))

    def test_the_documented_quiet_form_is_covered_by_the_generated_rules(self):
        """Issue #32: `quiet -- <command>` (unquoted, as the bodies say) is allowed whenever <command> is."""
        from hcore import chain
        tools = chain.with_quiet_variants(["Read", "Bash(py -3 .claude/harness/harness.py gate *)",
                                           "Bash(bash tools/supply-chain/*)", "Bash(cargo:*)", "Bash"])
        self.assertIn("Bash(py -3 .claude/harness/harness.py quiet -- bash tools/supply-chain/*)", tools)
        self.assertIn("Bash(py -3 .claude/harness/harness.py quiet -- cargo *)", tools)
        self.assertFalse(any("quiet -- py -3" in t or "quiet -- *" in t for t in tools))
        self.assertEqual(chain.with_quiet_variants(tools), tools)
        bodies = helpers.Path(__file__).resolve().parents[1] / "profiles" / "software" / "bodies"
        for name in ("factory-builder.md", "factory-verifier.md"):
            text = (bodies / name).read_text(encoding="utf-8")
            self.assertNotIn('quiet -- "', text, name)
            self.assertIn("quiet -- <command>", text, name)
        used = "Bash(py -3 .claude/harness/harness.py quiet -- bash tools/supply-chain/bench.sh dash)"
        self.assertTrue(any(perms.covers(t, used) for t in tools))


class ShipCoreTest(helpers.TempDirCase):
    def test_issue44_a_ship_child_runs_the_project_core_its_rules_allow(self):
        """Issue #44: a ship child is told to use the project copy of the core, and every core command ship-pr
        runs is allowed on that copy, whether or not the project's own rules already named it."""
        from hcore import chain
        narrow = ["Read", "Bash(git *)", "Bash(python .claude/harness/harness.py factory-run *)",
                  "Bash(python .claude/harness/harness.py gate *)"]
        tools = chain.with_ship_core(narrow)
        for sub in chain.SHIP_CORE_COMMANDS:
            used = "Bash(python .claude/harness/harness.py %s start --target main)" % sub
            self.assertTrue(any(perms.covers(t, used) for t in tools), sub)
        self.assertEqual(tools.count("Bash(python .claude/harness/harness.py gate *)"), 1)
        self.assertEqual(chain.with_ship_core(["Bash(python *)"]), ["Bash(python *)"])
        self.assertEqual(chain.with_core_option("main --spec s.md", self.tmp, narrow), "main --spec s.md")
        (self.tmp / ".claude" / "harness").mkdir(parents=True)
        (self.tmp / ".claude" / "harness" / "harness.py").write_text("", encoding="utf-8")
        self.assertEqual(chain.with_core_option("main --spec s.md", self.tmp, ["Bash(py -3 .claude/harness/harness.py gate *)"]),
                         'main --spec s.md --core "py -3 .claude/harness/harness.py"')
        self.assertIn("Bash(python .claude/harness/harness.py ship-pr *)",
                      chain.allowed_tools(self.tmp, "ship-pr", {"allowed_tools": narrow}))


class CheckGrantTest(helpers.TempDirCase):
    def setUp(self):
        super().setUp()
        self.home = self.tmp / "home"
        self.root = self.tmp / "p"
        write(self.root / "ci" / "factory.sh",
              'claude -p "/factory-run x" --allowedTools "Read,Edit,Bash(git *),Bash(python *),Bash(npm test)"\n')

    def test_missing_rules_are_listed_and_the_user_or_project_rules_cover_them(self):
        self.assertEqual(perms.cycle_needs(self.root), BASE + QUIET)
        self.assertEqual(perms.check(self.root, self.home)["missing"], BASE + QUIET)
        write(self.home / ".claude" / "settings.json", {"permissions": {"allow": ["Bash(git:*)"]}})
        write(self.root / ".claude" / "settings.json", '{\n  // project\n  "permissions": {"allow": ["Bash(npm *)"]}\n}\n')
        self.assertEqual(perms.missing(self.root, self.home), ["Bash(python *)"] + QUIET)

    def test_grant_writes_only_the_local_settings_and_is_idempotent(self):
        write(self.root / ".claude" / "settings.local.json", '{\n  // mine\n  "permissions": {"allow": ["Bash(ls *)"]}\n}\n')
        done = perms.grant(self.root, self.home)
        self.assertEqual(done["added"], BASE + QUIET)
        text = (self.root / ".claude" / "settings.local.json").read_text(encoding="utf-8")
        self.assertIn("// mine", text)
        self.assertFalse((self.root / ".claude" / "settings.json").exists())
        self.assertEqual(perms.missing(self.root, self.home), [])
        self.assertEqual(perms.grant(self.root, self.home)["added"], [])

    def test_the_stamp_chain_list_wins_over_ci(self):
        write(self.root / ".claude" / "harness.json", {"chain": {"allowed_tools": ["Read", "Bash(make *)"]}})
        self.assertEqual(perms.cycle_needs(self.root),
                         ["Bash(make *)", "Bash(python .claude/harness/harness.py quiet -- make *)"])

    def test_cli(self):
        res = helpers.harness(["permissions", "check", "--root", str(self.root)], self.root)
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertIn("Bash(npm test)", json.loads(res.stdout)["needed"])


class StartTest(helpers.TempDirCase):
    def test_factory_run_start_returns_the_missing_rules_and_an_allowed_rule_removes_them(self):
        """Issue #23, through the CLI: never blocking, the rules and the grant command in the result."""
        helpers.init_repo(self.tmp)
        write(self.tmp / "ci" / "factory.sh", 'claude -p x --allowedTools "Read,Bash(zz-cycle-tool *)"\n')
        phase4.write_spec(self.tmp, "SPEC-a.md", phase4.spec_text("APPROUVEE"))

        def start():
            src = helpers.write_output(self.tmp, "factory-run-arguments.txt", "specs/SPEC-a.md")
            res = helpers.harness(["factory-run", "start", "--arguments-file", src], self.tmp)
            self.assertEqual(res.returncode, 0, res.stderr)
            return json.loads(res.stdout)
        first = start()
        self.assertEqual(first["permissions_missing"]["rules"],
                         ["Bash(zz-cycle-tool *)", "Bash(python .claude/harness/harness.py quiet -- zz-cycle-tool *)"])
        self.assertIn("permissions grant", first["permissions_missing"]["grant"])
        write(self.tmp / ".claude" / "settings.local.json", {"permissions": {"allow": [
            "Bash(zz-cycle-tool:*)", "Bash(python .claude/harness/harness.py quiet -- zz-cycle-tool *)"]}})
        self.assertNotIn("permissions_missing", start())


    def test_issue61_a_headless_start_lists_the_allowed_project_commands(self):
        """Issue #61: with HARNESS_CHAIN_ID set, start returns the project command forms of the allow list (neither
        the harness nor git); an interactive start does not."""
        helpers.init_repo(self.tmp)
        write(self.tmp / ".claude" / "harness.json", {"chain": {"allowed_tools": [
            "Read", "Bash(git *)", "Bash(python .claude/harness/harness.py factory-run *)",
            "Bash(tools/supply-chain/*)", "Bash(bash tools/supply-chain/*)"]}})
        phase4.write_spec(self.tmp, "SPEC-a.md", phase4.spec_text("APPROUVEE"))
        src = helpers.write_output(self.tmp, "factory-run-arguments.txt", "specs/SPEC-a.md")
        res = helpers.harness(["factory-run", "start", "--arguments-file", src], self.tmp,
                              env={"HARNESS_CHAIN_ID": "20261213-000000"})
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(json.loads(res.stdout)["allowed_commands"], ["tools/supply-chain/*", "bash tools/supply-chain/*"])
        write(self.tmp / ".claude" / "harness.json", {"chain": {"allowed_tools": ["Read", "Bash"]}})
        self.assertIsNone(chain.project_commands(self.tmp))                 # Bash unrestricted: no list to follow


if __name__ == "__main__":
    unittest.main()
