# Issue #47: the regenerable files of the code index never stop a delivered cycle nor block a merge.

import unittest

import helpers
import phase4
from hcore import batch, chain, ghflow
from hcore.proc import Runner


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


class KnowledgeChurnTest(helpers.TempDirCase):
    def setUp(self):
        super().setUp()
        self.work, self.remote = phase4.project(self.tmp)
        write(self.work / ".knowledge" / "files.jsonl", '{"f": "README.md"}\n')
        write(self.work / ".knowledge" / "notes.jsonl", "")
        helpers.git(self.work, "add", "-A")
        helpers.git(self.work, "commit", "-q", "-m", "index")
        helpers.git(self.work, "push", "-q", "origin", "main")
        self.run_cmd = Runner(cwd=str(self.work))

    def head(self):
        return helpers.git(self.work, "log", "-1", "--format=%s").strip()

    def test_a_reindex_alone_is_committed_and_nothing_else_is(self):
        """Only regenerable index files: one `chore(knowledge): reindex` commit, a clean tree. With a source change
        or the notes, nothing is committed."""
        write(self.work / ".knowledge" / "files.jsonl", '{"f": "README.md", "v": 2}\n')
        write(self.work / ".knowledge" / "index.sqlite", "binary")
        self.assertEqual(sorted(chain.commit_knowledge(self.run_cmd)),
                         [".knowledge/files.jsonl", ".knowledge/index.sqlite"])
        self.assertEqual(self.head(), "chore(knowledge): reindex")
        self.assertEqual(helpers.git(self.work, "status", "--porcelain").strip(), "")
        write(self.work / ".knowledge" / "files.jsonl", '{"v": 3}\n')
        write(self.work / "src.py", "x = 1\n")
        self.assertEqual(chain.commit_knowledge(self.run_cmd), [])
        (self.work / "src.py").unlink()
        write(self.work / ".knowledge" / "notes.jsonl", '{"note": "mine"}\n')
        self.assertEqual(chain.commit_knowledge(self.run_cmd), [])
        self.assertEqual(self.head(), "chore(knowledge): reindex")

    def test_the_batch_ships_a_worktree_dirty_only_from_its_index(self):
        """A post-rewrite reindex before the ship: committed, then the rebase goes on (never `dirty`)."""
        helpers.git(self.work, "checkout", "-q", "-b", "factory/a")
        write(self.work / "a.py", "a = 1\n")
        helpers.git(self.work, "add", "-A")
        helpers.git(self.work, "commit", "-q", "-m", "feat: a")
        write(self.work / ".knowledge" / "files.jsonl", '{"f": "a.py"}\n')
        out = batch.rebase(self.run_cmd, str(self.work), "main")
        self.assertEqual(out["result"], "clean", out)
        self.assertEqual(helpers.git(self.work, "status", "--porcelain").strip(), "")

    def test_merging_the_target_resolves_index_conflicts_only(self):
        """Conflicts only on the index: the target's side, merged; a source conflict: aborted and reported."""
        helpers.git(self.work, "checkout", "-q", "-b", "feat")
        write(self.work / ".knowledge" / "files.jsonl", '{"branch": 1}\n')
        helpers.git(self.work, "commit", "-q", "-am", "branch index")
        helpers.git(self.work, "checkout", "-q", "main")
        write(self.work / ".knowledge" / "files.jsonl", '{"main": 1}\n')
        helpers.git(self.work, "commit", "-q", "-am", "main index")
        helpers.git(self.work, "push", "-q", "origin", "main")
        helpers.git(self.work, "checkout", "-q", "feat")
        out = ghflow.merge_target(self.run_cmd, "main")
        self.assertEqual((out["result"], out["files"]), ("resolved", [".knowledge/files.jsonl"]))
        self.assertEqual((self.work / ".knowledge" / "files.jsonl").read_text(encoding="utf-8"), '{"main": 1}\n')
        self.assertEqual(helpers.git(self.work, "status", "--porcelain").strip(), "")
        write(self.work / "README.md", "branch\n")
        helpers.git(self.work, "commit", "-q", "-am", "branch readme")
        before = helpers.git(self.work, "rev-parse", "HEAD").strip()
        helpers.git(self.work, "checkout", "-q", "main")
        write(self.work / "README.md", "main\n")
        helpers.git(self.work, "commit", "-q", "-am", "main readme")
        helpers.git(self.work, "push", "-q", "origin", "main")
        helpers.git(self.work, "checkout", "-q", "feat")
        out = ghflow.merge_target(self.run_cmd, "main")
        self.assertEqual((out["result"], out["files"]), ("conflict", ["README.md"]))
        self.assertEqual(helpers.git(self.work, "rev-parse", "HEAD").strip(), before)
        self.assertEqual(helpers.git(self.work, "status", "--porcelain").strip(), "")


    def test_a_failing_merge_commit_leaves_no_merge_in_progress(self):
        """Review of PR #51: the index-only merge whose commit fails (a hook) is aborted, never left mid-merge."""
        helpers.git(self.work, "checkout", "-q", "-b", "feat")
        write(self.work / ".knowledge" / "files.jsonl", '{"branch": 1}\n')
        helpers.git(self.work, "commit", "-q", "-am", "branch index")
        before = helpers.git(self.work, "rev-parse", "HEAD").strip()
        helpers.git(self.work, "checkout", "-q", "main")
        write(self.work / ".knowledge" / "files.jsonl", '{"main": 1}\n')
        helpers.git(self.work, "commit", "-q", "-am", "main index")
        helpers.git(self.work, "push", "-q", "origin", "main")
        helpers.git(self.work, "checkout", "-q", "feat")
        hook = self.work / ".git" / "hooks" / "pre-commit"
        hook.parent.mkdir(exist_ok=True)
        hook.write_text("#!/bin/sh\nexit 1\n", encoding="utf-8")
        hook.chmod(0o755)
        out = ghflow.merge_target(self.run_cmd, "main")
        self.assertEqual(out["result"], "conflict")
        self.assertIn("merge commit failed", out["error"])
        self.assertEqual(helpers.git(self.work, "rev-parse", "HEAD").strip(), before)
        self.assertFalse((self.work / ".git" / "MERGE_HEAD").exists())

if __name__ == "__main__":
    unittest.main()
