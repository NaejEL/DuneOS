"""APP-DATA-01 — an app that looks up its shipped data needs FS_READ (permissions bit 32).

duneos_share_path() and duneos_share_dir() `stat()` the candidates, and the call-time
permission layer refuses a `stat` without FS_READ (ADR 047): the lookup then answers
-ENOENT for a file that is there. Invisible to the host suite, which stubs `stat()`.

Everything is read from the git index (never the working tree).
"""

import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

FS_READ = 1 << 5  # bit 32

CALL = re.compile(r"\b(duneos_share_path|duneos_share_dir|DUNEOS_SHARE_PATH|DUNEOS_SHARE_DIR)\s*\(")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked(pathspec: str) -> list[str]:
    return [p for p in _git("ls-files", "--", pathspec).splitlines() if p]


def _text(path: str) -> str:
    return _git("show", f":{path}")


def _calls(source: str) -> bool:
    stripped = re.sub(r"/\*.*?\*/|//[^\n]*", "", source, flags=re.DOTALL)
    return CALL.search(stripped) is not None


def violations(apps: dict[str, dict], sources: dict[str, str]) -> list[str]:
    """`apps` maps an app directory to its manifest, `sources` a tracked path to its
    text. An app owns the sources under its directory and the `$SDK/` entries of its
    `sources:`; it must carry FS_READ when any of them calls a share lookup."""
    bad = []
    for app_dir, manifest in sorted(apps.items()):
        owned = [p for p in sources if p.startswith(app_dir + "/")
                 and not any(p.startswith(other + "/") and other.startswith(app_dir + "/")
                             for other in apps)]
        owned += [f"sdk/{s[len('$SDK/'):]}" for s in manifest.get("sources", []) or []
                  if str(s).startswith("$SDK/") and f"sdk/{s[len('$SDK/'):]}" in sources]
        callers = [p for p in owned if _calls(sources[p])]
        if callers and not int(manifest.get("permissions", 0)) & FS_READ:
            bad.append(f"{manifest.get('name', app_dir)} ({app_dir}) calls the share lookup in "
                       f"{', '.join(callers)} but its permissions {manifest.get('permissions', 0)} "
                       f"lack FS_READ (32)")
    return bad


def test_the_check_names_an_app_without_fs_read():
    apps = {"apps/user/x": {"name": "x", "permissions": 0}}
    for call in ("duneos_share_path(\"x\", f, o, n)", "DUNEOS_SHARE_PATH(f, o, n)",
                 "DUNEOS_SHARE_DIR(0, o, n)", "duneos_share_dir(\"x\", 0, o, n)"):
        found = violations(apps, {"apps/user/x/x.c": f"void f(void) {{ {call}; }}\n"})
        assert found and "lack FS_READ" in found[0], call


def test_the_check_passes_with_fs_read_and_ignores_comments():
    apps = {"apps/user/x": {"name": "x", "permissions": 32}}
    assert violations(apps, {"apps/user/x/x.c": "int r = DUNEOS_SHARE_PATH(f, o, n);\n"}) == []
    apps = {"apps/user/x": {"name": "x", "permissions": 0}}
    assert violations(apps, {"apps/user/x/x.c": "/* DUNEOS_SHARE_PATH(f) */ // duneos_share_dir(a)\n"}) == []


def test_an_sdk_unit_that_calls_the_lookup_binds_the_apps_that_compile_it():
    apps = {"apps/user/x": {"name": "x", "permissions": 0, "sources": ["$SDK/web/page.c"]}}
    sources = {"sdk/web/page.c": "int r = DUNEOS_SHARE_PATH(f, o, n);\n"}
    assert violations(apps, sources)


def test_every_tracked_app_that_looks_up_its_data_declares_fs_read():
    apps = {}
    for path in _tracked("apps"):
        if Path(path).name == "duneos.yaml":
            manifest = yaml.safe_load(_text(path)) or {}
            apps[Path(path).parent.as_posix()] = manifest
    sources = {p: _text(p) for p in _tracked("apps") + _tracked("sdk")
               if p.endswith((".c", ".h"))}
    assert violations(apps, sources) == []
    assert any(_calls(t) for p, t in sources.items() if p.startswith("apps/user/test_share/"))
