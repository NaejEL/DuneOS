"""POSIX-02: pure libc functions are linked into the app, not exported.

The kernel's export table keeps what touches kernel state. A function the
table does not carry (`strpbrk`, `qsort`, `strtod`, `__ashldi3`...) is taken
from the app libc (`applibc`, the vendored PicoLibc built without TLS) or the
toolchain's libgcc.a: only the archive members the app needs, only for names
`libc_pure.yaml` allows, and only when the member and everything it pulls in
is free of TLS, the heap and stdio. A name the table
exports is never linked in, so an app that builds today links the same bytes.

An allowed name whose closure cannot be satisfied is left undefined, and the
LOADER-01 gate (`symcheck`) then refuses the app as a true kernel gap.
"""

import re
import subprocess
from pathlib import Path

LIST_FILE = Path(__file__).with_name("libc_pure.yaml")

_MEMBER = re.compile(r"^(?P<member>\S[^\n]*?):$")
_SYM = re.compile(r"^(?:[0-9a-fA-F]{8}|\s{8})\s+(?P<type>\S)\s+(?P<name>\S+)$")
_FILE = re.compile(r"^File: .*\((?P<member>[^()]+)\)$")


def load_policy(path: Path = LIST_FILE) -> dict:
    import yaml     # here: the kernel's library build runs this module with a Python that may lack it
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
             chosen: dict, conflicts: set | None = None):
    """Members that satisfy `root`, or None when one name cannot be satisfied.

    `chosen` (member -> archive, already accepted) is not touched. A member
    that defines a name `provided` already has is a second copy of an object
    the first link took part of (its other functions were collected): linking
    it again would define them twice. Such a name goes to `conflicts`, for the
    caller to keep in the first link instead.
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
        if provided.intersection(n for n, m in archive.defs.items()
                                 if m == member):
            if conflicts is not None:
                conflicts.add(name)
            return None
        picked[member] = archive
        todo.extend(archive.refs.get(member, ()))
    return picked


def select_members(undefined, defined: set, exported: set, policy: dict,
                   libc: Archive | None, libgcc: Archive | None,
                   libdune: Archive | None = None,
                   conflicts: set | None = None) -> dict:
    """member -> Archive to link in, for the undefined names the policy allows.

    `libdune` is searched first: a libc member that needs `getenv` or the
    `__retarget_lock_*` functions is satisfied by the app's own definitions
    (the environment and the lock layer), not by the libc's, which the app
    libc leaves unbacked. The pass-1 link only pulled the libdune members the
    app itself named, so the ones a libc member names are pulled here. A name
    whose member the first link already holds in part is not pulled again: it
    is added to `conflicts`, to be kept in the first link (`--undefined`).
    """
    archives = [a for a in (libdune, libc, libgcc) if a is not None]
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
        picked = _closure(name, archives, exported, provided, chosen,
                          conflicts)
        if picked is not None:
            chosen.update(picked)
    return chosen


def extract(tc: dict, chosen: dict, outdir: Path) -> list:
    """Unpack the chosen members; returns the object paths."""
    objs = []
    for i, (member, archive) in enumerate(sorted(chosen.items(),
                                                key=lambda kv: kv[0])):
        d = outdir / archive.path.stem
        d.mkdir(parents=True, exist_ok=True)
        subprocess.run([str(tc["ar"]), "x", str(archive.path), member],
                       check=True, cwd=d)
        objs.append(d / member)
    return objs


def archives_for(tc: dict, cflags: list) -> tuple:
    """(libc.a, libgcc.a): the app libc built from the vendored PicoLibc, and
    the toolchain's libgcc, for these flags."""
    from . import applibc
    cc = Path(str(tc["cc"]))

    def ask(flag):
        r = subprocess.run([str(cc)] + [f for f in cflags
                                        if not f.startswith("-isystem")]
                           + [flag], capture_output=True, text=True)
        return r.stdout.strip() if r.returncode == 0 else ""

    gcc = ask("-print-libgcc-file-name")
    return (applibc.ensure(tc, cflags).archive,
            Path(gcc) if gcc and Path(gcc).is_file() else None)
