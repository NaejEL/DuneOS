"""POSIX-02: pure libc functions are linked into the app, not exported.

The kernel's export table keeps what touches kernel state. A pure function the
table does not carry (`strpbrk`, `qsort`, `isalpha`, `__ashldi3`...) is taken
from the toolchain's libc.a / libgcc.a: only the archive members the app
needs, only for names `libc_pure.yaml` allows, and only when the member and
everything it pulls in is free of TLS and of kernel state. A name the table
exports is never linked in, so an app that builds today links the same bytes.

An allowed name whose closure cannot be satisfied is left undefined, and the
LOADER-01 gate (`symcheck`) then refuses the app as a true kernel gap.
"""

import re
import subprocess
from pathlib import Path

import yaml

LIST_FILE = Path(__file__).with_name("libc_pure.yaml")

_MEMBER = re.compile(r"^(?P<member>\S[^\n]*?):$")
_SYM = re.compile(r"^(?:[0-9a-fA-F]{8}|\s{8})\s+(?P<type>\S)\s+(?P<name>\S+)$")
_FILE = re.compile(r"^File: .*\((?P<member>[^()]+)\)$")


def load_policy(path: Path = LIST_FILE) -> dict:
    data = yaml.safe_load(path.read_text())
    return {
        "libc": frozenset(data["libc"]),
        "libgcc": re.compile(data["libgcc_pattern"]),
    }


def parse_nm(text: str) -> tuple:
    """`nm -g <archive>` output -> (defs: name -> member, refs: member -> names).

    Weak undefined entries (w/v) are skipped: they resolve to 0, as in the
    loader. A weak definition (W/V) counts as a definition.
    """
    defs, refs = {}, {}
    member = None
    for line in text.splitlines():
        m = _MEMBER.match(line)
        if m:
            member = m.group("member")
            refs.setdefault(member, set())
            continue
        s = _SYM.match(line)
        if not s or member is None:
            continue
        kind, name = s.group("type"), s.group("name")
        if kind == "U":
            refs[member].add(name)
        elif kind not in ("w", "v"):
            defs.setdefault(name, member)
    return defs, refs


def parse_tls_members(readelf_text: str) -> set:
    """`readelf -S -W <archive>` output -> members with a TLS section."""
    out, member = set(), None
    for line in readelf_text.splitlines():
        f = _FILE.match(line)
        if f:
            member = f.group("member")
        elif member and re.search(r"\s\.(?:tbss|tdata)\b", line):
            out.add(member)
    return out


class Archive:
    """One archive's index: who defines what, what each member needs."""

    def __init__(self, path, defs, refs, tls):
        self.path, self.defs, self.refs, self.tls = Path(path), defs, refs, tls


def index_archive(tc: dict, path: Path) -> Archive:
    nm = subprocess.run([str(tc["nm"]), "-g", str(path)], check=True,
                        capture_output=True, text=True).stdout
    re_out = subprocess.run([str(tc["readelf"]), "-S", "-W", str(path)],
                            check=True, capture_output=True, text=True).stdout
    defs, refs = parse_nm(nm)
    return Archive(path, defs, refs, parse_tls_members(re_out))


def _closure(root: str, archives: list, exported: set, provided: set,
             chosen: dict):
    """Members that satisfy `root`, or None when one name cannot be satisfied.

    `chosen` (member -> archive, already accepted) is not touched.
    """
    picked, todo, seen = {}, [root], set()
    while todo:
        name = todo.pop()
        if name in seen or name in exported or name in provided:
            continue
        seen.add(name)
        found = next(((a, a.defs[name]) for a in archives if name in a.defs),
                     None)
        if found is None:
            return None
        archive, member = found
        if member in archive.tls:
            return None
        if member in chosen or member in picked:
            continue
        picked[member] = archive
        todo.extend(archive.refs.get(member, ()))
    return picked


def select_members(undefined, defined: set, exported: set, policy: dict,
                   libc: Archive | None, libgcc: Archive | None) -> dict:
    """member -> Archive to link in, for the undefined names the policy allows."""
    archives = [a for a in (libc, libgcc) if a is not None]
    chosen = {}
    for name in sorted(set(undefined)):
        if name in exported or name in defined:
            continue
        allowed = ((name in policy["libc"] and libc is not None)
                   or (policy["libgcc"].match(name) and libgcc is not None))
        if not allowed:
            continue
        provided = set(defined)
        for member, a in chosen.items():
            provided.update(n for n, m in a.defs.items() if m == member)
        picked = _closure(name, archives, exported, provided, chosen)
        if picked is not None:
            chosen.update(picked)
    return chosen


def extract(tc: dict, chosen: dict, outdir: Path) -> list:
    """Unpack the chosen members; returns the object paths."""
    objs = []
    for i, (member, archive) in enumerate(sorted(chosen.items(),
                                                key=lambda kv: kv[0])):
        d = outdir / ("libc" if archive.path.name == "libc.a" else "libgcc")
        d.mkdir(parents=True, exist_ok=True)
        subprocess.run([str(tc["ar"]), "x", str(archive.path), member],
                       check=True, cwd=d)
        objs.append(d / member)
    return objs


def archives_for(tc: dict, cflags: list) -> tuple:
    """(libc.a, libgcc.a) of the toolchain's PicoLibc for these flags, or None."""
    cc = Path(str(tc["cc"]))
    root = cc.parent.parent / "picolibc"
    if not root.is_dir():
        return None, None

    def ask(flag):
        r = subprocess.run([str(cc)] + [f for f in cflags
                                        if not f.startswith("-isystem")]
                           + [flag], capture_output=True, text=True)
        return r.stdout.strip() if r.returncode == 0 else ""

    multi = ask("-print-multi-directory")
    libc = None
    for triple in sorted(p for p in root.iterdir()
                         if p.is_dir() and (p / "lib").is_dir()):
        cand = triple / "lib" / multi / "libc.a"
        if multi and cand.is_file():
            libc = cand
            break
    gcc = ask("-print-libgcc-file-name")
    return libc, (Path(gcc) if gcc and Path(gcc).is_file() else None)
