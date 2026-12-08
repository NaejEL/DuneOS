# Bounded command output (issue #12, lever 2): `harness.py quiet -- <command>`.

import json
import sys
import unittest
from pathlib import Path

import helpers


class QuietTest(helpers.TempDirCase):
    def test_full_output_to_the_log_a_bounded_summary_out(self):
        script = self.tmp / "noisy.py"
        script.write_text("import sys\nfor i in range(500):\n    print('line', i)\nprint('FAIL: test_x')\nsys.exit(3)\n",
                          encoding="utf-8")
        res = helpers.harness(["quiet", "--", sys.executable, str(script)], self.tmp)
        self.assertEqual(res.returncode, 1, res.stderr)
        data = json.loads(res.stdout)
        self.assertEqual((data["exit_code"], data["lines"]), (3, 501))
        self.assertEqual(data["failures"], ["FAIL: test_x"])
        self.assertEqual(len(data["tail"]), 20)
        self.assertLess(len(res.stdout), 2000)
        self.assertIn("line 0", Path(data["log"]).read_text(encoding="utf-8"))

    def test_a_passing_command_exits_0_and_a_missing_command_is_a_usage_error(self):
        res = helpers.harness(["quiet", "--", sys.executable, "-c", "print('ok')"], self.tmp)
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(json.loads(res.stdout)["failures"], [])
        self.assertEqual(helpers.harness(["quiet"], self.tmp).returncode, 2)

    def test_only_the_leading_separator_is_dropped(self):
        """`quiet -- cmd -- x`: the command's own `--` reaches it."""
        res = helpers.harness(["quiet", "--", sys.executable, "-c", "import sys; print(sys.argv[1:])", "--", "x"],
                              self.tmp)
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertIn("['--', 'x']", json.loads(res.stdout)["tail"][-1])


if __name__ == "__main__":
    unittest.main()
