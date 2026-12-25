"""SCHED-02 AC7 and AC8 — what the RP2350 sources may and may not contain, and the link map."""
import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))
sys.path.insert(0, str(Path(__file__).parent))

from dbt.toolchain import _pico_image  # noqa: E402
from rp2350_image_fixture import built_image, neutral_tools  # noqa: E402,F401

# The datasheet's full -march string for Hazard3 (section 3.8.9, Control and status registers).
HAZARD3_MARCH = "rv32ima_zicsr_zifencei_zba_zbb_zbs_zbkb_zca_zcb_zcmp"
COMMON_FILES = ("platform/pico_sdk/bare_fmt.c", "platform/pico_sdk/bare_log.c",
                "platform/pico_sdk/bare_cmd.c")


def _tracked(*folders: str) -> list[str]:
    out = subprocess.run(["git", "ls-files", "-s", "--", *folders], cwd=REPO_ROOT,
                         capture_output=True, text=True, check=True).stdout
    return [line.split("\t", 1)[1] for line in out.splitlines()]


def _blob(path: str) -> str:
    return subprocess.run(["git", "show", f":{path}"], cwd=REPO_ROOT, capture_output=True,
                          text=True, check=True).stdout


def _code_files(*folders: str) -> list[str]:
    return [p for p in _tracked(*folders) if p.endswith((".c", ".h", ".S", ".s", ".ld"))]


def test_the_portable_folder_has_files_and_no_assembler():
    files = _tracked("arch/rp2350")
    assert any(p.endswith(".c") for p in files)
    for path in files:
        assert not path.endswith((".S", ".s")), path
        if path.endswith((".c", ".h")):
            text = _blob(path)
            assert not re.search(r"\b(__asm__|__asm|asm)\b\s*(volatile|__volatile__)?\s*\(", text), path


def test_the_portable_folder_includes_no_arm_only_header():
    arm_only = re.compile(r'#\s*include\s*[<"][^>"]*(m33|cmsis|core_cm|arm_cpu|arm_acle|arm_neon)[^>"]*[>"]')
    for path in _code_files("arch/rp2350"):
        assert not arm_only.search(_blob(path)), path


def test_the_common_files_compile_with_the_pinned_riscv_compiler(neutral_tools, tmp_path):
    from dbt.toolchain import pico_sdk
    sdk = pico_sdk.sdk_dir()
    if sdk is None or pico_sdk.tool_dir(pico_sdk.RISCV_TOOL) is None:
        pytest.skip("the pinned riscv compiler and pico-sdk are not fetched; the arm-image job runs this")
    cc = pico_sdk.find_compiler("riscv32", "rp2350")["cc"]
    sources = [p for p in _tracked("arch/rp2350") if p.endswith(".c")] + list(COMMON_FILES)
    for board in RP2350_BOARDS:
        header_dir = tmp_path / board
        header_dir.mkdir()
        gen = subprocess.run([sys.executable, str(REPO_ROOT / "tools" / "duneos-bspgen.py"),
                              str(REPO_ROOT / "boards" / board / "board.yaml"), "--out",
                              str(header_dir / "board_config.h")], capture_output=True, text=True)
        assert gen.returncode == 0, gen.stderr
        includes = [f"-I{d}" for d in (header_dir, REPO_ROOT / "arch/rp2350/hal", REPO_ROOT / "platform/pico_sdk",
                                       REPO_ROOT / "lib/sched/include", REPO_ROOT / "lib/sched",
                                       REPO_ROOT / "arch/rp2350/sched", REPO_ROOT / "arch/rp2350/sched/include",
                                       REPO_ROOT / "tests/host/sched/riscv_compile")]
        # After the compiler's own: the SDK carries a <stdatomic.h> of its own that must not shadow it.
        includes += [f"-idirafter{d}" for d in _pico_image.sdk_include_dirs(sdk)]
        for src in sources:
            proc = subprocess.run(
                [str(cc), f"-march={HAZARD3_MARCH}", "-mabi=ilp32", "-std=gnu17", "-Os", "-Wall",
                 "-Wextra", "-Werror", "-ffreestanding", "-c", str(REPO_ROOT / src), *includes,
                 "-o", str(header_dir / (Path(src).stem + ".o"))],
                capture_output=True, text=True)
            assert proc.returncode == 0, f"{board} {src}:\n{proc.stderr}"


def test_the_link_map_checker_names_a_lock_and_an_unlisted_object():
    allowed = _pico_image.sdk_sources()
    bad = ("/x/pico_sdk_obj/spin_lock.o\n/x/pico_sdk_obj/clocks.o\n/x/pico_sdk_obj/extras.o\n"
           "/x/arch_rp2350_hal/hal_gpio.o\n")
    problems = _pico_image.check_link_map(bad, None, allowed)
    assert any("spin_lock" in p for p in problems)
    assert any("extras" in p and "tracked list" in p for p in problems)
    assert not any("clocks" in p or "hal_gpio" in p for p in problems)


def test_the_built_image_links_only_listed_pico_sdk_objects(built_image):
    text = (built_image / "bare.map").read_text(encoding="utf-8", errors="replace")
    listed = {Path(s).stem for s in _pico_image.sdk_sources()}
    linked = {Path(m).stem for m in re.findall(r"(\S+/pico_sdk_obj/\S+\.o)", text)}
    assert linked, "the map names no pico-sdk object: the check would see nothing"
    assert linked <= listed
    assert _pico_image.check_link_map(text, None, _pico_image.sdk_sources()) == []
    for word in _pico_image.BANNED_SDK_NAMES:
        assert not re.search(rf"pico_sdk_obj/\w*{word}\w*\.o", text), word


def test_no_source_writes_the_otp():
    otp = re.compile(r"\bOTP_(BASE|DATA|SW_LOCK)\w*|\botp_(write|set|program|lock)\w*|hardware/regs/otp"
                     r"|hardware/otp|\bOTP_DATA_RAW_WRITE\b", re.I)
    for path in _code_files("arch/rp2350", "arch/arm_cortex_m", "platform/pico_sdk"):
        assert not otp.search(_blob(path)), path
    for rel in _pico_image.sdk_sources():
        assert "otp" not in rel.lower(), rel


RP2350_BOARDS = ("waveshare-rp2350-touch-lcd-28", "waveshare-rp2350-lcd-147")


def _board_pins(name):
    sys.path.insert(0, str(REPO_ROOT / "tools"))
    import yaml
    board = yaml.safe_load(_blob(f"boards/{name}/board.yaml"))
    used, audio = set(), set()

    def walk(node, in_audio):
        if isinstance(node, dict):
            for key, value in node.items():
                if key.endswith("_pin") and isinstance(value, int):
                    (audio if in_audio else used).add(value)
                walk(value, in_audio or key == "audio")
        elif isinstance(node, list):
            for item in node:
                walk(item, in_audio)

    walk(board, False)
    return used, audio


def test_no_source_names_a_pin_by_number_to_the_gpio_calls():
    call = re.compile(r"rp2350_(gpio_(init_output|put|function)|ws2812_init)\s*\(\s*\d")
    for path in _code_files("arch/rp2350", "arch/arm_cortex_m", "platform/pico_sdk", "tests/board/rp2350"):
        assert not call.search(_blob(path)), path


def test_the_pins_a_board_uses_are_not_the_audio_pins_it_declares():
    for name in RP2350_BOARDS:
        used, audio = _board_pins(name)
        assert used, name
        assert not used & audio, name


def test_the_touch_lcd_28_declares_the_audio_bus_and_the_lcd_147_has_none():
    assert _board_pins("waveshare-rp2350-touch-lcd-28")[1] == {2, 3, 4}
    assert _board_pins("waveshare-rp2350-lcd-147")[1] == set()


@pytest.mark.parametrize("name,mask", [("waveshare-rp2350-touch-lcd-28", 0x1c), ("waveshare-rp2350-lcd-147", 0)])
def test_the_hal_refuses_the_audio_pins_the_board_declares_and_no_others(tmp_path, name, mask):
    header = tmp_path / "board_config.h"
    proc = subprocess.run([sys.executable, str(REPO_ROOT / "tools" / "duneos-bspgen.py"),
                           str(REPO_ROOT / "boards" / name / "board.yaml"), "--out", str(header)],
                          capture_output=True, text=True)
    assert proc.returncode == 0, proc.stderr
    hal = tmp_path / "hal"
    hal.mkdir()
    (hal / "rp2350_hal.h").write_text(_blob("arch/rp2350/hal/rp2350_hal.h"))
    prog = tmp_path / "m.c"
    prog.write_text('#include <stdio.h>\n#include "rp2350_hal.h"\n'
                    'int main(void){printf("%u", (unsigned)RP2350_GPIO_NEVER_DRIVEN_MASK);return 0;}\n')
    exe = tmp_path / "m"
    subprocess.run(["gcc", "-I", str(tmp_path), "-I", str(hal), str(prog), "-o", str(exe)], check=True)
    out = subprocess.run([str(exe)], capture_output=True, text=True, check=True).stdout
    assert int(out) == mask


def test_the_image_carries_a_valid_usb_device_descriptor(built_image):
    from dbt.toolchain import pico_sdk
    tc = pico_sdk.find_compiler("arm_cortex_m", "rp2350")
    nm = subprocess.run([str(tc["nm"]), str(built_image / "bare.elf")], capture_output=True,
                        text=True, check=True).stdout
    addr = int(re.search(r"^([0-9a-f]{8}) \w desc_device$", nm, re.M).group(1), 16)
    dump = subprocess.run([str(tc["objdump"]), "-s", f"--start-address={addr:#x}",
                           f"--stop-address={addr + 18:#x}", str(built_image / "bare.elf")],
                          capture_output=True, text=True, check=True).stdout
    raw = bytes.fromhex("".join(
        part for line in dump.splitlines() if re.match(r"^ [0-9a-f]{8} ", line)
        for part in line.split()[1:5] if re.fullmatch(r"[0-9a-f]{2,8}", part)))[:18]
    assert raw[0] == 18 and raw[1] == 1
    assert int.from_bytes(raw[2:4], "little") == 0x0200
    assert raw[7] == 64
    assert int.from_bytes(raw[8:10], "little") == 0x2E8A
