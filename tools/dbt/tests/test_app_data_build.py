"""APP-DATA-01 — `dbt build` hands an app its own name; libdune never sees it.

No compiler runs: `builder.run` records every command. The libdune archive is
cached per flag set, so a per-app define reaching it would rebuild it for every
app.
"""
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import builder  # noqa: E402

DEFINE = '-DDUNEOS_APP_NAME="foo"'


class _Plugin:
    def cflags(self, cfg, tc):
        return ["-O1"]

    def ldflags(self, cfg):
        return []


def _toolchain(monkeypatch, tmp_path):
    import dbt.boardgen as boardgen
    import dbt.capabilities as capabilities
    import dbt.stackusage as stackusage

    app = tmp_path / "foo"
    (app / "lib").mkdir(parents=True)
    (app / "main.c").write_text("void app_main(void){}\n")
    (app / "lib" / "extra.c").write_text("int extra;\n")
    libdune = tmp_path / "libdune"
    (libdune / "src").mkdir(parents=True)
    (libdune / "src" / "libdune_x.c").write_text("int x;\n")

    monkeypatch.setattr(builder, "LIBDUNE_DIR", libdune)
    monkeypatch.setattr(builder, "load_manifest",
                        lambda d: {"name": "foo", "sources": ["lib/extra.c"]})
    monkeypatch.setattr(builder, "validate_manifest", lambda m: None)
    monkeypatch.setattr(builder, "link_pure_libc", lambda *a, **k: None)
    monkeypatch.setattr(builder, "check_app_tls", lambda *a: True)
    monkeypatch.setattr(builder, "check_app_imports", lambda *a, **k: True)
    monkeypatch.setattr(builder, "strip_app_elf", lambda *a: True)
    monkeypatch.setattr(builder, "check_app_relocs", lambda *a: True)
    monkeypatch.setattr(boardgen, "write_to", lambda *a, **k: None)
    monkeypatch.setattr(capabilities, "resolve", lambda *a, **k: [])
    monkeypatch.setattr(stackusage, "analyze", lambda d: {"worst": 0})
    monkeypatch.setattr(stackusage, "recommend", lambda a, fpu_save=0: (1024, ""))

    commands = []

    def run(cmd, capture=False):
        cmd = [str(c) for c in cmd]
        commands.append(cmd)
        if "-o" in cmd:
            Path(cmd[cmd.index("-o") + 1]).write_bytes(b"obj")
        return ""
    monkeypatch.setattr(builder, "run", run)
    return app, commands


def _compiles_of(commands, name):
    return [c for c in commands if "-c" in c and c[c.index("-c") + 1].endswith(name)]


def test_every_app_compile_carries_the_manifest_name_and_libdune_none(monkeypatch, tmp_path):
    app, commands = _toolchain(monkeypatch, tmp_path)
    result = builder.build_single(app, _Plugin(), "xtensa", "esp32s3",
                                  {"board": {"name": "b"}}, {"cc": "cc", "objcopy": "objcopy"})
    assert result.built

    for source in ("main.c", "extra.c"):
        found = _compiles_of(commands, source)
        assert len(found) == 1, source
        assert found[0].count(DEFINE) == 1, found[0]

    libdune = _compiles_of(commands, "libdune_x.c")
    assert libdune, "libdune was not compiled"
    assert not any("DUNEOS_APP_NAME" in arg for cmd in libdune for arg in cmd)


def test_the_libdune_cache_key_does_not_depend_on_the_app():
    flags = ["-O1", "-ffunction-sections"]
    assert builder.libdune_build_dir("xtensa", flags) == builder.libdune_build_dir("xtensa", flags)
    assert (builder.libdune_build_dir("xtensa", flags)
            != builder.libdune_build_dir("xtensa", flags + [DEFINE]))


def test_share_macros_are_defined_without_an_ifdef_guard():
    # tools/dbt/magic.py flags a guard on a DUNEOS_* name no generator emits; a build
    # that does not define DUNEOS_APP_NAME fails at compile time on the undeclared name.
    text = (REPO_ROOT / "kernel/duneos_kernel/include/duneos/libdune.h").read_text(encoding="utf-8")
    for macro in ("DUNEOS_SHARE_PATH", "DUNEOS_SHARE_DIR"):
        start = text.index(f"#define {macro}(")
        assert "#ifdef DUNEOS_APP_NAME" not in text[max(0, start - 200):start]
        assert "duneos_share_" in text[start:start + 120] and "DUNEOS_APP_NAME" in text[start:start + 120]
