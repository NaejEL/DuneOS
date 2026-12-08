# Issue #1: AUDIT.md says what was audited and what was not (coverage table).

import unittest

import helpers
from hcore import findings, unified


def state(skill, auditors, confirmed_by):
    found, origin = {}, {}
    for i, name in enumerate(confirmed_by):
        fid = "F-%d" % i
        found[fid] = {"id": fid, "status": findings.CONFIRMED, "severity": "major", "count": 1}
        origin[fid] = name
    return {"audit_skill": skill, "auditors": auditors, "findings": found, "origin": origin, "split": []}


class CoverageTest(helpers.TempDirCase):
    def rows(self):
        vib = state("vibecode-audit", {"acces": {"status": "ok", "raw": 2, "failures": 0},
                                       "metier": {"status": "ok", "raw": 0, "failures": 0},
                                       "injection": {"status": "failed", "raw": 0, "failures": 2}}, ["acces", "acces"])
        return unified.coverage_rows([vib], [("Fiscal receipts", "a cash register")])

    def test_every_family_has_a_line_and_silence_is_not_health(self):
        by = {r[0]: r[2] for r in self.rows()}
        self.assertEqual(by["acces"], "audited: 2 confirmed")
        self.assertEqual(by["metier"], "audited: nothing confirmed")
        self.assertIn("inconclusive", by["injection"])
        self.assertEqual(by["Regulatory compliance (tax, data protection, sector rules)"], "not audited")
        self.assertIn("partly within `metier`", by["Concurrency and transactional integrity"])
        self.assertIn("partly within `acces`", by["Multi-tenant isolation"])
        self.assertIn("imposed by the domain (a cash register)", by["Fiscal receipts"])
        self.assertFalse(any("sound" in v or "healthy" in v for v in by.values()))

    def test_the_table_is_written_in_audit_md(self):
        repo = self.tmp
        unified.assemble(repo, [("vibecode-audit", "## V\n")], "2026-12-08", ["software"], ["acces"], False, [],
                         self.rows())
        text = (repo / "AUDIT.md").read_text(encoding="utf-8")
        self.assertIn("## Coverage", text)
        self.assertIn("| Fiscal receipts | - | not audited: imposed by the domain (a cash register) |", text)
        self.assertLess(text.index("## Coverage"), text.index("## Next"))

    def test_the_parts_of_a_split_count_as_confirmed(self):
        vib = state("vibecode-audit", {"acces": {"status": "ok", "raw": 1, "failures": 0}}, ["acces", "acces"])
        for f in vib["findings"].values():
            f["split_from"] = "F-orig"
        self.assertEqual(unified.coverage_rows([vib])[0][2], "audited: 2 confirmed")

    def test_a_research_only_audit_lists_no_software_family(self):
        lab = state("ai-lab-audit", {"fuites": {"status": "ok", "raw": 0, "failures": 0}}, [])
        self.assertEqual([r[0] for r in unified.coverage_rows([lab])], ["fuites"])


class ProtectedCapTest(unittest.TestCase):
    def test_the_ceiling_never_relegates_a_major_or_critical_unit(self):
        from hcore import tshirt
        units = [{"s": "minor"}, {"s": "major"}, {"s": "minor"}, {"s": "critical"}]
        heavy = lambda u: u["s"] in ("major", "critical")
        two = tshirt.apply_cap_protecting(units, 2, heavy)
        self.assertEqual([u["s"] for u in two["kept"]], ["major", "critical"])
        self.assertEqual(two["over_cap"], 0)
        one = tshirt.apply_cap_protecting(units, 1, heavy)
        self.assertEqual([u["s"] for u in one["kept"]], ["major", "critical"])
        self.assertEqual(one["over_cap"], 1)
        three = tshirt.apply_cap_protecting(units, 3, heavy)
        self.assertEqual([u["s"] for u in three["kept"]], ["minor", "major", "critical"])   # order kept


if __name__ == "__main__":
    unittest.main()
