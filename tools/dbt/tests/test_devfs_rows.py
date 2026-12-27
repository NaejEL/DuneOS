"""PERM-03: every devfs node a kernel driver registers has a row.

`dev_node_perm()` is fail-closed (ADR 047), so a node registered without a row
is refused to every app, and only a board run would show it. This gate reads
the driver sources, `fs_perm.c` and `test_fs_perm.c` from the git index
(LEG-38) and asks that each registered name is matched by a `named()` or
`numbered()` row of `dev_node_perm()` and appears in `test_dev_nodes`.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
DRIVERS = "kernel/duneos_kernel/src/drivers/"
FS_PERM = "kernel/duneos_kernel/src/fs_perm.c"
TEST_FS_PERM = "tests/host/test_fs_perm.c"

LITERAL_NAME = re.compile(r'\.name\s*=\s*"([^"]+)"')
# A task made through the OSAL names the task, not a node: `.name = "enc_fallback"`.
TASK_CONFIG = re.compile(r"osal_task_config_t\s+\w+\s*=\s*\{.*?\};", re.S)
COMPUTED_NAME = re.compile(r'\bname\s*=(?!\s*")\s*([^;,]+)[;,]')
SNPRINTF_NAME = re.compile(r'snprintf\(\s*[\w.>-]*name_buf\s*,[^,]+,\s*"([^"]+)"')
ROW = re.compile(r'\b(named|numbered)\(\s*node\s*,\s*len\s*,\s*"([^"]+)"\s*\)'
                 r'|\b(spidev)_node\(\s*node\s*,\s*len\s*\)')
SPIDEV_NODE = re.compile(r"spidev\d+\.\d+\Z")


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def index_drivers():
    """The driver sources, minus the link drivers of the network-interface layer: a
    `netdev_desc_t` names an interface ("wlan0", "ap0") of the registry, which is not a
    /dev node and is reached by SIOC* ioctls, not by open() (ADR 079). An `eth_phy_chip_t`
    names a chip, and a `memp_desc` one of lwIP's pools."""
    files = {p: blob(p) for p in git("ls-files", "--", DRIVERS).split()
             if p.endswith(".c")}
    not_a_node = ("netdev_desc_t", "eth_phy_chip_t", "memp_desc")
    return {p: text for p, text in files.items() if not any(word in text for word in not_a_node)}


def registered_names(sources):
    """(names, problems): literal names as-is, snprintf'd ones as their format
    ("spi-%d"); a computed name with no readable format is a problem."""
    names, problems = set(), []
    for path, text in sources.items():
        text = TASK_CONFIG.sub("", text)
        names |= set(LITERAL_NAME.findall(text))
        formats = SNPRINTF_NAME.findall(text)
        names |= set(formats)
        if COMPUTED_NAME.search(text) and not formats:
            problems.append(f"{path}: computed device name with no snprintf "
                            "format this gate can read")
    return names, problems


def samples(name):
    """Concrete instances of a name; a format's conversions become digits."""
    if "%" not in name:
        return [name]
    return [re.sub(r"%[a-z]+", d, name) for d in ("0", "7")]


def dev_node_rows(fs_perm_c):
    body = fs_perm_c.split("dev_node_perm(", 1)[1].split("\n}\n", 1)[0]
    return [(m.group(1) or m.group(3), m.group(2) or "") for m in ROW.finditer(body)]


def row_matches(rows, node):
    first = node.split("/", 1)[0]
    for kind, word in rows:
        if kind == "spidev" and SPIDEV_NODE.match(first):
            return True
        if kind == "named" and first == word:
            return True
        if (kind == "numbered" and first.startswith(word)
                and first[len(word):].isdigit()):
            return True
    return False


def dev_nodes_entries(test_c):
    body = test_c.split("static void test_dev_nodes(void)", 1)[1]
    body = body.split("};", 1)[0]
    return set(re.findall(r'\{\s*"([^"]+)"\s*,', body))


def missing_rows(sources, fs_perm_c, test_c):
    names, problems = registered_names(sources)
    rows = dev_node_rows(fs_perm_c)
    tested = dev_nodes_entries(test_c)
    for name in sorted(names):
        if not all(row_matches(rows, s) for s in samples(name)):
            problems.append(f"{name}: no row in fs_perm.c dev_node_perm()")
        if "%" in name:
            pat = re.compile(re.sub(r"%[a-z]+", r"\\d+", re.escape(name)
                                    .replace(r"\%", "%")) + r"\Z")
            if not any(pat.match(t) for t in tested):
                problems.append(f"{name}: no instance in test_dev_nodes")
        elif name not in tested:
            problems.append(f"{name}: not in test_dev_nodes")
    return problems


def test_every_registered_node_has_a_row():
    sources = index_drivers()
    names, _ = registered_names(sources)
    # 15 literal names and two formats today; a reader that finds none must
    # not pass as an empty sweep.
    assert len(names) >= 15, sorted(names)
    assert "spidev%d.%d" in names and "gpiochip%u" in names, sorted(names)
    assert missing_rows(sources, blob(FS_PERM), blob(TEST_FS_PERM)) == []


def test_gate_is_red_on_an_unlisted_driver():
    sources = index_drivers()
    fs_perm_c, test_c = blob(FS_PERM), blob(TEST_FS_PERM)
    sources[DRIVERS + "drv_foo.c"] = (
        'static const duneos_dev_driver_t s_drv = {\n    .name  = "foo0",\n};\n')
    problems = missing_rows(sources, fs_perm_c, test_c)
    assert any(p.startswith("foo0: no row") for p in problems), problems
    assert any(p.startswith("foo0: not in test_dev_nodes") for p in problems)


def test_gate_is_red_on_an_unlisted_format():
    sources = {DRIVERS + "drv_bar.c": (
        'snprintf(s->name_buf, sizeof(s->name_buf), "bar%u", id);\n'
        's->drv.name = s->name_buf;\n')}
    problems = missing_rows(sources, blob(FS_PERM), blob(TEST_FS_PERM))
    assert "bar%u: no row in fs_perm.c dev_node_perm()" in problems
    assert "bar%u: no instance in test_dev_nodes" in problems


def test_gate_is_red_on_an_unreadable_computed_name():
    sources = {DRIVERS + "drv_baz.c": "s->drv.name = pick_name(id);\n"}
    problems = missing_rows(sources, blob(FS_PERM), blob(TEST_FS_PERM))
    assert any("computed device name" in p for p in problems), problems


def test_row_matching_follows_fs_perm():
    rows = dev_node_rows(blob(FS_PERM))
    assert row_matches(rows, "input/event0")
    assert row_matches(rows, "spidev1.0")
    assert row_matches(rows, "spidev12.34")
    assert not row_matches(rows, "spi-1")
    assert not row_matches(rows, "spidev1")
    assert not row_matches(rows, "ttyS0x")
    assert not row_matches(rows, "disp0")
