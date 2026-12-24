"""The typed board keys `flash_driver`, `dcache_kb` and `flash_mode`.

`flash_driver: rom` selects the ESP32-S3 ROM SPI flash driver (CONFIG_SPI_FLASH_ROM_IMPL),
`dcache_kb` the size of the data cache (CONFIG_ESP32S3_DATA_CACHE_*KB), and `flash_mode`
says whether ESP-IDF's octal flash driver is needed. They are typed so
bspgen can refuse them on a target or a flash that cannot take them; a raw `kconfig:`
entry would not be checked.
"""

import importlib.util
import io
import subprocess
import sys
import tarfile
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import sdkconfig_check  # noqa: E402
from test_ram04_iram import WANTED  # noqa: E402

ROM = "CONFIG_SPI_FLASH_ROM_IMPL"
DC16 = "CONFIG_ESP32S3_DATA_CACHE_16KB"
DC32 = "CONFIG_ESP32S3_DATA_CACHE_32KB"
DC64 = "CONFIG_ESP32S3_DATA_CACHE_64KB"
TYPED = ("flash_driver", "dcache_kb", "flash_mode")
OCTAL_DRIVER = "CONFIG_SPI_FLASH_SUPPORT_MXIC_OPI_CHIP"
OCTAL_FLASH = "CONFIG_ESPTOOLPY_OCT_FLASH"


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()

S3 = {
    "name": "testboard",
    "cpu": "esp32s3",
    "flash_size_mb": 8,
    "uart": [{"id": 0, "tx_pin": 43, "rx_pin": 44, "default_baud": 115200}],
}


def board(**extra):
    b = dict(S3)
    b.update(extra)
    return b


def run_bspgen(tmp_path, b):
    path = tmp_path / "board.yaml"
    path.write_text(yaml.safe_dump({"board": b}), encoding="utf-8")
    return subprocess.run(
        [sys.executable, str(REPO_ROOT / "tools" / "duneos-bspgen.py"), str(path),
         "--out", str(tmp_path / "board_config.h")],
        capture_output=True, text=True)


def fragment(tmp_path, b):
    proc = run_bspgen(tmp_path, b)
    assert proc.returncode == 0, proc.stderr
    return (tmp_path / "sdkconfig.board").read_text(encoding="utf-8")


def test_rom_driver_emits_the_option(tmp_path):
    assert f"{ROM}=y" in fragment(tmp_path, board(flash_driver="rom")).splitlines()


def test_idf_driver_and_no_key_emit_nothing(tmp_path):
    for b in (board(flash_driver="idf"), board()):
        assert ROM not in fragment(tmp_path, b)


@pytest.mark.parametrize("cpu", ["esp32", "esp32p4", "esp32c3"])
def test_rom_driver_refused_off_the_s3(tmp_path, cpu):
    proc = run_bspgen(tmp_path, board(cpu=cpu, flash_driver="rom"))
    assert proc.returncode != 0
    assert "flash_driver" in proc.stderr


def test_rom_driver_refused_on_octal_flash(tmp_path):
    proc = run_bspgen(tmp_path, board(
        flash_driver="rom", kconfig=["CONFIG_ESPTOOLPY_OCT_FLASH=y"]))
    assert proc.returncode != 0
    assert "flash_driver" in proc.stderr


@pytest.mark.parametrize("value", ["ROM", "flash", True, 1])
def test_invalid_flash_driver_refused(tmp_path, value):
    proc = run_bspgen(tmp_path, board(flash_driver=value))
    assert proc.returncode != 0
    assert "flash_driver" in proc.stderr


@pytest.mark.parametrize("kb,line,others", [(16, DC16, (DC32, DC64)),
                                            (32, DC32, (DC16, DC64)),
                                            (64, DC64, (DC16, DC32))])
def test_dcache_emits_exactly_its_line(tmp_path, kb, line, others):
    lines = fragment(tmp_path, board(dcache_kb=kb)).splitlines()
    assert f"{line}=y" in lines
    for other in others:
        assert not any(l.startswith(other) for l in lines)


@pytest.mark.parametrize("value", [8, 0, 128, "16", True, 16.0])
def test_invalid_dcache_refused(tmp_path, value):
    proc = run_bspgen(tmp_path, board(dcache_kb=value))
    assert proc.returncode != 0
    assert "dcache_kb" in proc.stderr


@pytest.mark.parametrize("cpu", ["esp32", "esp32p4"])
def test_dcache_refused_off_the_s3(tmp_path, cpu):
    proc = run_bspgen(tmp_path, board(cpu=cpu, dcache_kb=16))
    assert proc.returncode != 0
    assert "dcache_kb" in proc.stderr


@pytest.mark.parametrize("entry", [f"{ROM}=y", f"{DC16}=y", f"{DC64}=y"])
def test_raw_kconfig_cannot_bypass_the_typed_keys(tmp_path, entry):
    proc = run_bspgen(tmp_path, board(kconfig=[entry]))
    assert proc.returncode != 0
    assert "typed key" in proc.stderr


def test_the_typed_keys_are_known():
    for key in TYPED:
        assert key in BSPGEN.KNOWN_BOARD_KEYS


def test_a_quad_flash_drops_the_octal_driver(tmp_path):
    text = fragment(tmp_path, board(flash_mode="quad"))
    assert f"# {OCTAL_DRIVER} is not set" in text.splitlines()
    assert OCTAL_FLASH not in text


def test_an_octal_flash_keeps_its_driver(tmp_path):
    """Declared with the typed key, declared raw, or not declared at all: only `quad` may
    drop the driver, since ESP-IDF aborts at start-up on an octal flash without it."""
    assert f"{OCTAL_FLASH}=y" in fragment(tmp_path, board(flash_mode="octal")).splitlines()
    for b in (board(flash_mode="octal"), board(), board(kconfig=[f"{OCTAL_FLASH}=y"])):
        assert f"{OCTAL_DRIVER}=y" in fragment(tmp_path, b).splitlines()
    assert OCTAL_DRIVER not in (REPO_ROOT / "sdkconfig.defaults").read_text(encoding="utf-8")
    assert OCTAL_DRIVER not in fragment(tmp_path, board(cpu="esp32c3"))


def test_removing_quad_makes_the_old_build_directory_refused(tmp_path):
    """The directory caches "is not set", which no longer matches anything unless the
    fragment says the driver is on."""
    fragment(tmp_path, board(flash_mode="quad"))
    cached = tmp_path / "sdkconfig"
    cached.write_text((tmp_path / "sdkconfig.board").read_text(encoding="utf-8"), encoding="utf-8")
    fragment(tmp_path, board())
    conflicts = sdkconfig_check.find_conflicts(
        sdkconfig_check.declared_config([tmp_path / "sdkconfig.board"]),
        sdkconfig_check.parse_sdkconfig(cached.read_text(encoding="utf-8")))
    assert OCTAL_DRIVER in [c[0] for c in conflicts]


@pytest.mark.parametrize("extra, named", [
    ({"flash_mode": "opi"}, "flash_mode"),
    ({"flash_mode": True}, "flash_mode"),
    ({"flash_mode": "quad", "cpu": "esp32"}, "flash_mode"),
    ({"flash_mode": "quad", "cpu": "esp32p4"}, "flash_mode"),
    ({"flash_mode": "quad", "kconfig": [f"{OCTAL_FLASH}=y"]}, "flash_mode"),
    ({"flash_mode": "octal", "flash_driver": "rom"}, "flash_driver"),
    ({"kconfig": [f"{OCTAL_DRIVER}=n"]}, "flash_mode"),
    ({"kconfig": [f"# {OCTAL_DRIVER} is not set"]}, "kconfig"),
])
def test_a_flash_mode_that_could_lose_the_driver_is_refused(tmp_path, extra, named):
    proc = run_bspgen(tmp_path, board(**extra))
    assert proc.returncode != 0
    assert named in proc.stderr


def board_yamls():
    return sorted((REPO_ROOT / "boards").glob("*/board.yaml"))


@pytest.mark.parametrize("path", board_yamls(), ids=lambda p: p.parent.name)
def test_regenerated_fragment_carries_the_lines_only_where_declared(path, regenerated_root):
    spec = yaml.safe_load(path.read_text(encoding="utf-8"))["board"]
    declared = sdkconfig_check.declared_config(
        [regenerated_root / "boards" / path.parent.name / "sdkconfig.board"])
    assert (declared.get(ROM) == "y") == (spec.get("flash_driver") == "rom")
    assert (declared.get(OCTAL_DRIVER) == NOT_SET) == (spec.get("flash_mode") == "quad")
    want = spec.get("dcache_kb")
    for kb, sym in ((16, DC16), (32, DC32), (64, DC64)):
        assert (declared.get(sym) == "y") == (want == kb), sym


TYPED_SYMBOLS = {"flash_driver": (ROM,),
                 "dcache_kb": (DC16, DC32, DC64),
                 "flash_mode": (OCTAL_DRIVER, OCTAL_FLASH)}
NOT_SET = sdkconfig_check.NOT_SET


def unexpected_changes(base, now, allowed):
    """Symbols whose declared value differs from the base and are not in `allowed`
    (symbol -> required new value, or None when only the presence of a change is allowed)."""
    bad = []
    for sym in sorted(set(base) | set(now)):
        before, after = base.get(sym), now.get(sym)
        if before == after:
            continue
        if sym not in allowed or (allowed[sym] is not None and after != allowed[sym]):
            bad.append((sym, before, after))
    return bad


def _git(*args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True)


def resolve_base():
    """The merge base with origin/main (main when there is no origin/main), or None."""
    for ref in ("origin/main", "main"):
        proc = _git("merge-base", "HEAD", ref)
        sha = proc.stdout.decode().strip()
        if proc.returncode == 0 and sha:
            return sha
    return None


def base_file(base, path):
    proc = _git("show", f"{base}:{path}")
    return proc.stdout.decode("utf-8") if proc.returncode == 0 else None


@pytest.fixture(scope="module")
def base_root(tmp_path_factory):
    base = resolve_base()
    if base is None:
        pytest.skip("no merge base with origin/main or main (shallow or detached history)")
    defaults = base_file(base, "sdkconfig.defaults")
    if defaults is None:
        pytest.skip(f"base {base[:8]} has no sdkconfig.defaults")
    adopted = [sym for sym, val in WANTED.items() if val != "n" and f"{sym}={val}" in defaults]
    if adopted:
        pytest.skip(f"base {base[:8]} already carries the RAM-04 lines ({adopted[0]}...): "
                    "nothing left to compare against")
    root = tmp_path_factory.mktemp("base")
    archive = _git("archive", base, "boards", "sdkconfig.defaults",
                   "firmware", "NOTICE", "sdk/ui/include", "lib/ledfx", "tools/duneos-bspgen.py",
                   "tools/dbt", ":(exclude)tools/dbt/tests")
    if archive.returncode != 0:
        pytest.skip(f"cannot archive the base {base[:8]}: {archive.stderr.decode()[:200]}")
    tarfile.open(fileobj=io.BytesIO(archive.stdout)).extractall(root, filter="data")
    for yaml_path in sorted((root / "boards").glob("*/board.yaml")):
        proc = subprocess.run(
            [sys.executable, str(root / "tools" / "duneos-bspgen.py"), str(yaml_path),
             "--out", str(yaml_path.parent / "board_config.h")],
            capture_output=True, text=True)
        assert proc.returncode == 0, proc.stderr
    return root


def declared(root, board):
    return sdkconfig_check.declared_config(
        [root / "sdkconfig.defaults", root / "boards" / board / "sdkconfig.board"])


def allowed_for(spec):
    allowed = {sym: (NOT_SET if val == "n" else val) for sym, val in WANTED.items()}
    for key, symbols in TYPED_SYMBOLS.items():
        if key in spec:
            allowed.update({sym: None for sym in symbols})
    return allowed


@pytest.mark.parametrize("path", board_yamls(), ids=lambda p: p.parent.name)
def test_a_board_declares_only_the_ram04_lines_more_than_the_base(
        path, base_root, regenerated_root):
    board_name = path.parent.name
    if not (base_root / "boards" / board_name / "sdkconfig.board").exists():
        pytest.skip(f"{board_name} is not in the base: nothing to compare")
    spec = yaml.safe_load(path.read_text(encoding="utf-8"))["board"]
    base = declared(base_root, board_name)
    now = declared(regenerated_root, board_name)
    assert unexpected_changes(base, now, allowed_for(spec)) == []
    for sym, val in WANTED.items():
        assert now[sym] == (NOT_SET if val == "n" else val), sym


def test_the_comparison_flags_an_unrelated_change():
    base = {"CONFIG_A": "y", "CONFIG_B": "1"}
    allowed = allowed_for({})
    assert unexpected_changes(base, dict(base), allowed) == []
    assert unexpected_changes(base, {**base, "CONFIG_B": "2"}, allowed) == [
        ("CONFIG_B", "1", "2")]
    assert unexpected_changes(base, {"CONFIG_A": "y"}, allowed) == [("CONFIG_B", "1", None)]
    assert unexpected_changes(base, {**base, "CONFIG_FREERTOS_HZ": "100"}, allowed) == [
        ("CONFIG_FREERTOS_HZ", None, "100")]
    wrong = {**base, "CONFIG_RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH": NOT_SET}
    assert unexpected_changes(base, wrong, allowed)
    assert unexpected_changes(base, {**base, ROM: "y"}, allowed)
    assert unexpected_changes(base, {**base, ROM: "y"}, allowed_for({"flash_driver": "rom"})) == []
