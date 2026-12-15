"""SETTINGS-02 — an app that saves a preference needs FS_WRITE, and no app
reaches the prefs file by itself.

`duneos_pref_set()`, `ui_theme_save()` and `ui_wallpaper_save()` write /data/settings/prefs through
`open`/`rename`, which the kernel gates on FS_WRITE at call time (ADR 046): an
app that calls them with `permissions` lacking bit 64 gets -EACCES on the
board and nothing on the host. The launcher, iconcache and drview must learn
the theme through `ui_icon_theme()`/`ui_create()` only (ADR 054).

The tree is read from the git index, never the working tree (the repo's
test-hygiene rules); the proofs that each check can fail build their own app
under tmp_path.
"""

import re
import subprocess
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]

FS_WRITE = 1 << 6  # bit 64

_WRITER = re.compile(r"\b(?:duneos_pref_set|ui_theme_save|ui_wallpaper_save)\s*\(")
_PREFS_FILE = "/data/settings"
_THEME_READ = re.compile(r"""duneos_pref_get\s*\(\s*"theme"\s*""")


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _tracked_apps_sources() -> dict[str, str]:
    paths = [p for p in _git("ls-files", "--", "apps").splitlines()
             if p.endswith((".c", ".h", "duneos.yaml"))]
    return {p: _git("show", f":{p}") for p in paths}


def _writers_without_fs_write(files: dict[str, str]) -> list[str]:
    bad = []
    for path, text in sorted(files.items()):
        if not path.endswith(".c") or not _WRITER.search(text):
            continue
        manifest = files.get(str(Path(path).parent / "duneos.yaml"))
        perms = yaml.safe_load(manifest).get("permissions", 0) if manifest else 0
        if not perms & FS_WRITE:
            bad.append(f"{path} (permissions {perms})")
    return bad


def _prefs_bypasses(files: dict[str, str]) -> list[str]:
    return [p for p, text in sorted(files.items())
            if p.endswith((".c", ".h"))
            and (_PREFS_FILE in text or _THEME_READ.search(text))]


def _read_tree(root: Path) -> dict[str, str]:
    return {str(p.relative_to(root)): p.read_text() for p in root.rglob("*")
            if p.is_file()}


def test_the_scan_sees_the_settings_app():
    files = _tracked_apps_sources()
    writers = [p for p, t in files.items()
               if p.endswith(".c") and _WRITER.search(t)]
    assert "apps/user/settings/settings.c" in writers
    assert "apps/user/launcher/launcher.c" in files


def test_every_pref_writer_declares_fs_write():
    assert _writers_without_fs_write(_tracked_apps_sources()) == []


def test_a_pref_writer_without_fs_write_is_caught(tmp_path):
    app = tmp_path / "apps" / "user" / "theme_changer"
    app.mkdir(parents=True)
    (app / "main.c").write_text('void app_main(void) { ui_theme_save("dune"); }\n')
    (app / "duneos.yaml").write_text("name: theme_changer\npermissions: 805\n")
    ok = tmp_path / "apps" / "user" / "careful"
    ok.mkdir()
    (ok / "main.c").write_text('void app_main(void) { duneos_pref_set("a", "b"); }\n')
    (ok / "duneos.yaml").write_text("name: careful\npermissions: 869\n")

    bad = _writers_without_fs_write(_read_tree(tmp_path))
    assert len(bad) == 1 and "theme_changer/main.c" in bad[0]


def test_no_app_reaches_the_prefs_file_or_the_theme_pref():
    assert _prefs_bypasses(_tracked_apps_sources()) == []


def test_a_direct_prefs_access_is_caught(tmp_path):
    app = tmp_path / "apps" / "user" / "peeker"
    app.mkdir(parents=True)
    (app / "a.c").write_text('int f(void) { return open("/data/settings/prefs", 0); }\n')
    (app / "b.c").write_text('int g(char *o) { return duneos_pref_get("theme", o, 32); }\n')
    (app / "c.c").write_text('int h(char *o) { return duneos_pref_get("other", o, 32); }\n')

    bad = _prefs_bypasses(_read_tree(tmp_path))
    assert [Path(p).name for p in bad] == ["a.c", "b.c"]
