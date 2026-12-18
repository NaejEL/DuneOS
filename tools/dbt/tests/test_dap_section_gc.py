"""RAM-GC-01 - an Xtensa app is garbage-collected from app_main at link time.

The flag, script and cache-key checks need no toolchain. The build checks make
a tiny app from a fixture source under tmp_path with the real cross toolchain and
skip, as test_posix_inventory does, where it is absent. Nothing reads a gitignored
artefact: the link script is read from the git index, every ELF is built here.
"""

import shutil
import struct
import subprocess
import sys
import types
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import builder, constants  # noqa: E402
from dbt.toolchain import esp_idf  # noqa: E402

SCRIPT = "tools/dbt/toolchain/app_gc_xtensa.ld"
XTENSA = {"board": {"arch": "xtensa-esp32s3", "cpu": "esp32s3", "name": "fixture"}}
RISCV = {"board": {"arch": "riscv32", "cpu": "esp32c3", "name": "fixture"}}


def git_show(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, check=True).stdout.decode()


def script_sections():
    """(name, address, body) of every output section statement of the script."""
    import re
    text = re.sub(r"/\*.*?\*/", "", git_show(SCRIPT), flags=re.S)
    return re.findall(r"^\s*(\.[\w.]+)\s+(\w+)\s*:\s*\{(.*?)\}", text, flags=re.M | re.S)


def test_xtensa_compiles_one_section_per_function_and_datum():
    flags = esp_idf.cflags(XTENSA)
    assert "-ffunction-sections" in flags and "-fdata-sections" in flags


def test_riscv_keeps_one_section_per_object():
    flags = esp_idf.cflags(RISCV)
    assert "-ffunction-sections" not in flags and "-fdata-sections" not in flags


def test_xtensa_link_collects_from_app_main_with_the_script():
    flags = esp_idf.ldflags(XTENSA)
    assert "-Wl,--gc-sections" in flags
    assert "-Wl,--require-defined=app_main" in flags
    assert f"-Wl,-T,{esp_idf.APP_GC_SCRIPT}" in flags
    assert esp_idf.APP_GC_SCRIPT.name == Path(SCRIPT).name
    assert "-r" in flags


def test_the_api_pointer_is_kept_by_the_script_not_by_dash_u():
    for flag in esp_idf.ldflags(XTENSA):
        assert not flag.startswith(("-u", "-Wl,-u", "-Wl,--undefined", "-Wl,--require-defined=__"))


def test_riscv_link_is_unchanged():
    assert esp_idf.ldflags(RISCV) == constants.LDFLAGS


def test_every_output_section_is_at_vma_zero():
    sections = script_sections()
    assert len(sections) >= 7
    assert {addr for _, addr, _ in sections} == {"0"}


def test_the_script_keeps_the_manifest_and_the_api_pointer():
    by_name = {name: body for name, _, body in script_sections()}
    assert "KEEP(*(.duneos_manifest))" in by_name[".duneos_manifest"]
    assert "KEEP(*(.data.__duneos_api_ptr))" in by_name[".data"]


def test_the_script_folds_the_xtensa_tool_sections_back_to_their_names():
    names = {name for name, _, _ in script_sections()}
    assert {".text", ".rodata", ".data", ".bss", ".xt.lit", ".xt.prop"} <= names


def test_the_ldflags_pass_two_of_the_pure_libc_relink_drops_only_the_gc(monkeypatch, tmp_path):
    seen = {}
    plugin = types.SimpleNamespace(ldflags=esp_idf.ldflags)
    import dbt.purelibc as purelibc
    monkeypatch.setattr(purelibc, "archives_for", lambda tc, cflags: ("libc.a", None))
    monkeypatch.setattr(purelibc, "index_archive", lambda tc, a: object())
    monkeypatch.setattr(purelibc, "load_policy", lambda: {})
    monkeypatch.setattr(purelibc, "select_members", lambda *a: {"strspn"})
    monkeypatch.setattr(purelibc, "extract", lambda tc, chosen, d: [tmp_path / "m.o"])
    monkeypatch.setattr(builder, "run", lambda cmd, capture=False: seen.setdefault("cmd", cmd))
    elf = tmp_path / "app.elf"
    elf.write_bytes(b"\x7fELF" + bytes(60))
    import dbt.symcheck as symcheck
    monkeypatch.setattr(symcheck, "exported_names", lambda *a, **k: set())
    monkeypatch.setattr(symcheck, "board_configs", lambda b: {})
    monkeypatch.setattr(symcheck, "undefined_symbols", lambda d: set())
    monkeypatch.setattr(symcheck, "defined_symbols", lambda d: set())
    tc = {k: "x" for k in ("cc", "nm", "ar", "readelf")}
    builder.link_pure_libc(elf, tmp_path, plugin, tc, ["-Os"], XTENSA)
    cmd = seen["cmd"]
    assert "-Wl,--gc-sections" not in cmd
    assert f"-Wl,-T,{esp_idf.APP_GC_SCRIPT}" in cmd
    assert "-Wl,--require-defined=app_main" in cmd


def test_libdune_directory_follows_the_compile_flags():
    a = builder.libdune_build_dir("xtensa-esp32s3", ["-Os", "-mlongcalls"])
    b = builder.libdune_build_dir("xtensa-esp32s3", ["-Os", "-mlongcalls", "-ffunction-sections"])
    assert a == builder.libdune_build_dir("xtensa-esp32s3", ["-Os", "-mlongcalls"])
    assert a != b
    assert a.parent == b.parent


def test_libdune_is_rebuilt_when_the_flags_change_and_cached_when_they_do_not(monkeypatch, tmp_path):
    lib = tmp_path / "libdune"
    (lib / "src").mkdir(parents=True)
    (lib / "src" / "a.c").write_text("int a;\n")
    inc = tmp_path / "inc"
    (inc / "duneos").mkdir(parents=True)
    monkeypatch.setattr(builder, "LIBDUNE_DIR", lib)
    monkeypatch.setattr(builder, "SDK_INCLUDE", inc)
    calls = []

    def fake_run(cmd, capture=False):
        calls.append(cmd)
        out = Path(cmd[cmd.index("-o") + 1]) if "-o" in cmd else Path(cmd[2])
        out.write_bytes(b"x")
        return ""

    import dbt.applibc as applibc
    stale = tmp_path / "libc.a"
    stale.write_bytes(b"x")
    stale.touch()
    monkeypatch.setattr(builder, "run", fake_run)
    monkeypatch.setattr(applibc, "ensure", lambda tc, cflags: types.SimpleNamespace(archive=stale))
    flags = {"v": ["-Os"]}
    plugin = types.SimpleNamespace(cflags=lambda cfg, tc: flags["v"])
    tc = {"cc": "gcc", "ar": "ar"}

    first = builder.build_libdune(plugin, "xtensa-esp32s3", XTENSA, tc)
    n = len(calls)
    assert n == 2
    import os
    future = first.stat().st_mtime + 10
    os.utime(first, (future, future))
    assert builder.build_libdune(plugin, "xtensa-esp32s3", XTENSA, tc) == first
    assert len(calls) == n
    flags["v"] = ["-Os", "-ffunction-sections"]
    second = builder.build_libdune(plugin, "xtensa-esp32s3", XTENSA, tc)
    assert second != first
    assert len(calls) > n


# --- builds with the real cross toolchain ------------------------------------

APP_MAIN = r"""
extern int usleep(unsigned);
extern unsigned long strspn(const char *, const char *);
const char *unused_helper(void) { return "unused-function-marker"; }
const char unused_table[] = "unused-datum-marker";
__attribute__((noinline, noclone)) const char *kept_helper(void) { return "kept-function-marker"; }
void app_main(void)
{
    usleep((unsigned)(unsigned char)kept_helper()[0]);
    (void)strspn("abc", "a");
    usleep(1);
}
"""

NO_LIB = r"""
void app_main(void) { for (;;) { } }
"""


def build_fixture(tmp_path, name, source, monkeypatch):
    try:
        tc = esp_idf.find_compiler("xtensa-esp32s3", "esp32s3")
    except SystemExit:
        pytest.skip("xtensa-esp32s3-elf-gcc not found: cannot build an app")
    lib = tmp_path / "libdune"
    lib.mkdir(exist_ok=True)
    if not (lib / "src").exists():
        (lib / "src").symlink_to(REPO_ROOT / "libdune" / "src")
    monkeypatch.setattr(builder, "LIBDUNE_DIR", lib)
    app = tmp_path / name
    app.mkdir()
    (app / "duneos.yaml").write_text(
        f'name: {name}\nversion: "0.1.0"\nrequired_abi_version: 1\npermissions: 0\n')
    (app / f"{name}.c").write_text(source)
    result = builder.build_single(app, esp_idf, "xtensa-esp32s3", "esp32s3", XTENSA, tc)
    assert result.built, "the fixture app did not build"
    return app / "build" / "app.elf", tc


def sections(path):
    data = path.read_bytes()
    shoff, = struct.unpack_from("<I", data, 0x20)
    shnum, shstr = struct.unpack_from("<HH", data, 0x30)
    rows = [struct.unpack_from("<10I", data, shoff + 40 * i) for i in range(shnum)]
    base = rows[shstr][4]
    out = []
    for r in rows:
        name = data[base + r[0]:data.index(b"\0", base + r[0])].decode()
        out.append((name, r[1], r[2], r[3], r[5]))
    return out


def nm_names(tc, elf):
    out = subprocess.run([tc["nm"], str(elf)], capture_output=True, text=True, check=True).stdout
    return {line.split()[-1] for line in out.splitlines() if line.split()}


@pytest.fixture
def app_with_libdune(tmp_path, monkeypatch):
    return build_fixture(tmp_path, "gcfix", APP_MAIN, monkeypatch)


def test_an_unused_function_and_datum_are_collected(app_with_libdune):
    elf, tc = app_with_libdune
    names = nm_names(tc, elf)
    data = elf.read_bytes()
    assert b"kept-function-marker" in data
    assert b"unused-function-marker" not in data
    assert b"unused-datum-marker" not in data
    assert "unused_helper" not in names and "unused_table" not in names


def test_app_main_the_used_helper_and_the_api_pointer_survive(app_with_libdune):
    elf, tc = app_with_libdune
    names = nm_names(tc, elf)
    assert {"app_main", "kept_helper", "__duneos_api_ptr"} <= names


def test_the_manifest_survives_and_sections_stay_few_and_at_vma_zero(app_with_libdune):
    elf, _ = app_with_libdune
    rows = sections(elf)
    assert any(r[0] == constants.MANIFEST_SECTION for r in rows)
    loaded = [r for r in rows if r[2] & 2 and r[4]]
    assert len(loaded) <= 8
    assert all(r[3] == 0 for r in loaded)
    assert len(rows) <= 20


def test_the_pure_libc_relink_keeps_the_manifest_and_the_api_pointer(app_with_libdune):
    elf, tc = app_with_libdune
    assert "strspn" in nm_names(tc, elf)
    assert constants.MANIFEST_SECTION in {r[0] for r in sections(elf)}
    assert "__duneos_api_ptr" in nm_names(tc, elf)


def test_the_loader_reader_opens_the_variant(app_with_libdune, tmp_path):
    elf, _ = app_with_libdune
    cc = shutil.which("cc") or shutil.which("gcc")
    if cc is None:
        pytest.skip("no host C compiler")
    exe = tmp_path / "dap_open_check"
    subprocess.run([cc, "-std=c17", "-D_POSIX_C_SOURCE=200809L",
                    f"-I{REPO_ROOT / 'lib/elf/include'}",
                    str(REPO_ROOT / "tests/host/dap_open_check.c"),
                    str(REPO_ROOT / "lib/elf/elf_parse.c"), "-o", str(exe)],
                   check=True)
    assert subprocess.run([str(exe), str(elf), "api"]).returncode == 0


def test_an_app_without_libdune_links_and_has_no_undefined_api_pointer(tmp_path, monkeypatch):
    elf, tc = build_fixture(tmp_path, "nolib", NO_LIB, monkeypatch)
    out = subprocess.run([tc["nm"], "-u", str(elf)], capture_output=True, text=True,
                         check=True).stdout
    assert "__duneos_api_ptr" not in out
    assert "app_main" in nm_names(tc, elf)


ENV_AND_TIME = r"""
extern int setenv(const char *, const char *, int);
extern long mktime(void *);
void app_main(void)
{
    char tm[64] = { 0 };
    setenv("TZ", "UTC0", 1);
    (void)mktime(tm);
}
"""


def test_a_libc_member_needing_a_collected_libdune_function_still_links(tmp_path, monkeypatch):
    """setenv keeps libdune_env.o in pass 1 but collects getenv; mktime's tzset
    needs getenv. Pass 2 used to take the object again: multiple definition."""
    elf, tc = build_fixture(tmp_path, "env_time", ENV_AND_TIME, monkeypatch)
    nm = subprocess.run([str(tc["nm"]), str(elf)], capture_output=True,
                        text=True, check=True).stdout
    defs = [l.split()[-1] for l in nm.splitlines() if " T " in l or " D " in l]
    assert defs.count("setenv") == 1 and defs.count("getenv") == 1
    assert defs.count("environ") == 1
