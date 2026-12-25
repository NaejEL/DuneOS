"""PSRAM-EXEC-01 — app code in PSRAM is a board.yaml choice (AC1, AC2, AC3).

The symbol and the CMake hook are read from tracked files; every bspgen output is
regenerated into tmp_path (`regenerated_root`) or built in memory. No gitignored
artefact is read.
"""

import importlib.util
import re
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
SYMBOL = "CONFIG_DUNEOS_PSRAM_APP_EXEC"
KCONFIG = REPO_ROOT / "kernel" / "duneos_loader" / "Kconfig"
OVERLAY = REPO_ROOT / "kconfig/sdkconfig.no-psram-exec"
CMAKE = REPO_ROOT / "platform" / "esp_idf" / "setup.cmake"
TEMBED = "lilygo-t-embed-cc1101"


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()

PSRAM_BOARD = {
    "name": "testboard",
    "cpu": "esp32s3",
    "flash_size_mb": 16,
    "psram_size_mb": 8,
    "psram_type": "opi",
    "uart": [{"id": 0, "tx_pin": 43, "rx_pin": 44, "default_baud": 115200}],
}


def _symbol_block() -> list[str]:
    lines = KCONFIG.read_text(encoding="utf-8").splitlines()
    start = next(i for i, ln in enumerate(lines)
                 if ln.strip() == "config DUNEOS_PSRAM_APP_EXEC")
    block = []
    for ln in lines[start + 1:]:
        if re.match(r"\s*(config|endmenu|menu|choice)\b", ln):
            break
        block.append(ln.strip())
    return block


def _board(name):
    with open(REPO_ROOT / "boards" / name / "board.yaml", encoding="utf-8") as f:
        return yaml.safe_load(f)["board"]


def test_symbol_is_a_bool_defaulting_to_n():
    block = _symbol_block()
    assert any(ln.startswith("bool") for ln in block)
    assert "default n" in block
    assert not any(ln.startswith("default") and ln != "default n" for ln in block)


def test_symbol_depends_on_spiram_s3_and_real_silicon():
    deps = next(ln for ln in _symbol_block() if ln.startswith("depends on"))
    terms = {t.strip() for t in deps[len("depends on"):].split("&&")}
    assert {"SPIRAM", "IDF_TARGET_ESP32S3", "!DUNEOS_TARGET_QEMU"} <= terms


def test_no_hand_written_default_turns_it_on():
    paths = [REPO_ROOT / "sdkconfig.defaults", CMAKE, OVERLAY]
    paths += sorted((REPO_ROOT / "profiles").glob("*/profile.yaml"))
    assert len(paths) > 10
    for p in paths:
        assert f"{SYMBOL}=y" not in p.read_text(encoding="utf-8"), p


def test_bspgen_emits_it_for_the_tembed(regenerated_root):
    frag = regenerated_root / "boards" / TEMBED / "sdkconfig.board"
    lines = frag.read_text(encoding="utf-8").splitlines()
    assert "CONFIG_SPIRAM=y" in lines
    assert f"{SYMBOL}=y" in lines


def test_the_tembed_board_yaml_opts_in():
    assert _board(TEMBED)["psram_app_exec"] is True


def test_no_other_board_opts_in_and_none_emits_it(regenerated_root):
    for yml in sorted((REPO_ROOT / "boards").glob("*/board.yaml")):
        name = yml.parent.name
        if name == TEMBED:
            continue
        assert "psram_app_exec" not in _board(name), name
        frag = regenerated_root / "boards" / name / "sdkconfig.board"
        if frag.exists():
            assert SYMBOL not in frag.read_text(encoding="utf-8"), name


def test_the_cardputer_has_no_psram_and_never_gets_it(regenerated_root):
    assert "psram_size_mb" not in _board("m5stack-cardputer") \
        or _board("m5stack-cardputer")["psram_size_mb"] == 0
    frag = regenerated_root / "boards" / "m5stack-cardputer" / "sdkconfig.board"
    text = frag.read_text(encoding="utf-8")
    assert "CONFIG_SPIRAM=n" in text
    assert SYMBOL not in text


def test_bspgen_default_for_a_psram_board_is_off():
    frag = BSPGEN.generate_sdkconfig_board(dict(PSRAM_BOARD))
    assert SYMBOL not in frag


def test_bspgen_false_is_off_and_true_is_on():
    assert SYMBOL not in BSPGEN.generate_sdkconfig_board(
        dict(PSRAM_BOARD, psram_app_exec=False))
    assert f"{SYMBOL}=y" in BSPGEN.generate_sdkconfig_board(
        dict(PSRAM_BOARD, psram_app_exec=True)).splitlines()


@pytest.mark.parametrize("override, word", [
    (dict(psram_size_mb=0), "no PSRAM"),
    (dict(cpu="esp32"), "esp32s3"),
    (dict(psram_app_exec="yes"), "true or false"),
])
def test_bspgen_refuses_a_bad_psram_app_exec(override, word, capsys):
    board = dict(PSRAM_BOARD, psram_app_exec=True)
    board.update(override)
    with pytest.raises(SystemExit):
        BSPGEN.validate(board, Path("board.yaml"))
    assert word in capsys.readouterr().err


def test_bspgen_accepts_it_on_an_s3_with_psram():
    BSPGEN.validate(dict(PSRAM_BOARD, psram_app_exec=True), Path("board.yaml"))


def test_cmake_appends_the_overlay_only_under_the_env_var_after_the_board_fragment():
    text = CMAKE.read_text(encoding="utf-8")
    m = re.search(r'if\(NOT "\$ENV\{DUNEOS_NO_PSRAM_EXEC\}" STREQUAL ""'
                  r' AND NOT "\$ENV\{DUNEOS_NO_PSRAM_EXEC\}" STREQUAL "0"\)\s*'
                  r'list\(APPEND SDKCONFIG_DEFAULTS "kconfig/sdkconfig.no-psram-exec"\)\s*endif\(\)',
                  text)
    assert m, "the overlay must be appended under an env-gated if()"
    assert text.index("boards/${DUNEOS_BOARD}/sdkconfig.board") < m.start()
    assert text.count("kconfig/sdkconfig.no-psram-exec") == 1


def test_overlay_has_exactly_the_one_setting():
    active = [ln.strip() for ln in OVERLAY.read_text(encoding="utf-8").splitlines()
              if ln.strip()]
    assert [ln for ln in active if not ln.startswith("# ")] == []
    assert f"# {SYMBOL} is not set" in active
