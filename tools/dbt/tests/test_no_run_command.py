"""`run` is not a command any more: nothing in the tree types it at a device shell.

An app is started by its name, and `cmd &` makes a job; the shell answers `run: command not found`.
The rule, written once here (the `dbt shell run` verb of the PC tool is not the device command and
passes; so does English prose that says an app runs or that a test run passed):

  * a `command:` value of a YAML script, and a line of a `.sh` script, whose first word of any
    segment (split on `;`, `&&`, `||`, `|`, `&`) is `run`;
  * a line of a fenced block of a Markdown page that starts, after an optional `$ `, with `run `
    and a word;
  * a code span (between backticks), in any text file, that starts with `run ` and a word, such as
    `run -b wifi_daemon` or `run nfc probe`;
  * `run -b` anywhere, and in the tools a string sent to the board (`_send(ser, "run ...")`).

One script is allowed one such command: the board run that proves the answer is `command not found`.
Reads the git index (LEG-38).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

SCOPES = ("tests/board/", "profiles/", "docs/user/", "docs/dev/", "apps/", "sdk/", "tools/dbt/")
SKIPPED = ("tools/dbt/tests/",)
SUFFIXES = {".yaml", ".yml", ".md", ".c", ".h", ".py", ".sh"}

# The one place `run` is typed on purpose: the proof that it is gone.
ALLOWED = {"tests/board/shell-run-01.yaml": {"run ls"}}

_WORD = r"[-A-Za-z_./<$%{]"
_SPAN = re.compile(r"`(run\s+%s[^`]*)`" % _WORD)
_RUN_B = re.compile(r"(?<![-\w])run -b\b")
_SENT = re.compile(r"""_send\(\s*\w+\s*,\s*f?["']run\s""")
_COMMAND_LINE = re.compile(r"^\s*(?:-\s*)?command:\s*(.+?)\s*$")
_FENCE = re.compile(r"^\s*```")
_PROMPT = re.compile(r"^\s*(?:\$\s+)?run\s+%s" % _WORD)
_CONNECTORS = re.compile(r"&&|\|\||;|\||&")
_STRIP_REDIRECT = re.compile(r"&>|\d*>&\d*")


def _first_words(command: str) -> list[str]:
    command = _STRIP_REDIRECT.sub(" ", command).strip("'\"")
    out = []
    for segment in _CONNECTORS.split(command):
        words = segment.split()
        while words and words[0] in ("do", "then", "else", "!", "{", "("):
            words = words[1:]
        if words:
            out.append(words[0])
    return out


def _command_of(line: str, path: str) -> str | None:
    if path.endswith((".yaml", ".yml")):
        m = _COMMAND_LINE.match(line)
        return m.group(1) if m else None
    if path.endswith(".sh") and not line.lstrip().startswith("#"):
        return line
    return None


def violations(path: str, text: str) -> list[str]:
    allowed = ALLOWED.get(path, set())
    found = []
    in_fence = False
    for number, line in enumerate(text.splitlines(), 1):
        where = f"{path}:{number}"
        command = _command_of(line, path)
        if command is not None and "run" in _first_words(command):
            if command.strip("'\"") not in allowed:
                found.append(f"{where}: `run` typed as a command: {command}")
        if path.endswith(".md"):
            if _FENCE.match(line):
                in_fence = not in_fence
            elif in_fence and _PROMPT.match(line):
                found.append(f"{where}: `run` in a code block: {line.strip()}")
        for m in _SPAN.finditer(line):
            found.append(f"{where}: `{m.group(1)}`")
        if _RUN_B.search(line):
            found.append(f"{where}: `run -b`")
        if _SENT.search(line):
            found.append(f"{where}: a `run` line sent to the board")
    return found


def _tracked() -> dict[str, str]:
    out = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files"],
                         capture_output=True, text=True, check=True).stdout.splitlines()
    files = {}
    for path in out:
        scoped = path.startswith(SCOPES) or re.match(r"boards/[^/]+/etc/", path)
        if not scoped or path.startswith(SKIPPED) or Path(path).suffix not in SUFFIXES:
            continue
        files[path] = subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                                     capture_output=True, text=True, check=True).stdout
    return files


def test_nothing_in_the_tree_types_run_at_a_device_shell():
    files = _tracked()
    assert "tests/board/shell-run-01.yaml" in files and "docs/user/running-apps.md" in files
    found = [v for path, text in files.items() for v in violations(path, text)]
    assert not found, "\n".join(found[:40])


def test_the_rule_catches_a_script_command_a_chain_and_a_prompt_in_a_page():
    assert violations("tests/board/x.yaml", "  - kind: run\n    command: run x\n")
    assert violations("tests/board/x.yaml", "    command: run -b wifi_daemon\n")
    assert violations("tests/board/x.yaml", "    command: a; run -b x\n")
    assert violations("tests/board/x.yaml", "    command: 'ls && run x'\n")
    assert violations("tests/board/x.yaml", "    command: for n in 1 2; do run x; done\n")
    assert violations("boards/b/etc/s.sh", "ls\nrun x\n")
    assert violations("docs/user/p.md", "Text\n\n```text\n$ run x\n```\n")
    assert violations("docs/user/p.md", "```\nrun snake\n```\n")
    assert violations("docs/user/p.md", "Start it with `run nfc probe`.\n")
    assert violations("apps/user/a/a.c", "/* usage: `run -b app` */\n")
    assert violations("tools/dbt/x.py", '    _send(ser, f"run -b {app}")\n')


def test_the_rule_passes_dbt_shell_run_and_english_prose():
    assert not violations("docs/dev/p.md", "```bash\npython3 tools/dbt.py shell run \"ps\"\n```\n")
    assert not violations("docs/dev/p.md", "`dbt shell run` types one command.\n")
    assert not violations("docs/dev/p.md", "To run an app, type its name; the run ends at the prompt.\n")
    assert not violations("docs/dev/p.md", "```text\n$ snake\n$ ls &\n```\n")
    assert not violations("tests/board/x.yaml", "# the board runs this script\n    command: ls\n")
    assert not violations("tests/board/x.yaml", "    command: echo run x\n")
    assert not violations("tools/dbt/x.py", '    title = "run"\n')
    assert not violations("tests/board/x.yaml", "    command: for p in /proc/[0-9]*; do cat $p/status; done\n")


def test_the_one_exemption_is_narrow():
    allowed = "  - kind: run\n    command: run ls\n"
    assert not violations("tests/board/shell-run-01.yaml", allowed)
    assert violations("tests/board/shell-run-01.yaml", "    command: run snake\n")
    assert violations("tests/board/other.yaml", allowed)
