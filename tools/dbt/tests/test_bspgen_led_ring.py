"""LED-RING-01 AC1, AC2, AC3 and the static parts of AC5, AC7, AC14, AC19, AC20 — the `ring:`
sub-key of a `leds:` strip entry in bspgen and boardgen, and what the sources promise.

Boards are dicts built in the test body, or bspgen's output regenerated into tmp_path (the
regenerated_root fixture); no gitignored file is read (LEG-38).
"""

import copy
import importlib.util
import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import boardgen  # noqa: E402
from dbt.tests.bspgen_stamp import mask, masked_output, without_speed_keys  # noqa: E402
import sys as _sys, pathlib as _pl
_sys.path.insert(0, str(_pl.Path(__file__).parent))
from arm_boards import ARM_BOARDS  # noqa: E402


def _load_bspgen():
    spec = importlib.util.spec_from_file_location(
        "duneos_bspgen_led_ring", REPO_ROOT / "tools" / "duneos-bspgen.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


BSPGEN = _load_bspgen()
YAML = Path("board.yaml")
T_EMBED = "lilygo-t-embed-cc1101"
ENCODER = {"a_pin": 4, "b_pin": 5, "axis": "primary", "counts_per_detent": 2}


def _board(leds, encoder=True, screen=True):
    board = {"name": "testboard", "cpu": "esp32s3", "flash_size_mb": 8, "leds": leds}
    if encoder:
        board["encoder"] = dict(ENCODER)
    if screen:
        t_embed = _tracked_boards()[T_EMBED]
        board["display"] = copy.deepcopy(t_embed.get("board", t_embed)["display"])
        board["power"] = {"screen_off_s": 60}
    return board


def _strip(ring=None, **kw):
    led = {"id": "ringled", "pin": 14, "type": "ws2812", "size": 8, **kw}
    if ring is not None:
        led["ring"] = ring
    return led


def _ring(**kw):
    return {"around": "encoder", **kw}


def _refused(board, capsys):
    with pytest.raises(SystemExit) as exc:
        BSPGEN.validate(board, YAML)
    assert exc.value.code not in (0, None)
    return capsys.readouterr().err


def _defines(text):
    out = {}
    for line in text.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0] == "#define":
            out[parts[1]] = parts[2].strip()
    return out


def _index_bytes(rel):
    """The staged content of a tracked file: what a gate must read, not the working tree."""
    return subprocess.run(["git", "show", f":{rel}"], cwd=REPO_ROOT, check=True,
                          capture_output=True).stdout


def _tracked_board_files():
    names = subprocess.run(["git", "ls-files", "--", "boards"], cwd=REPO_ROOT, check=True,
                           capture_output=True, text=True).stdout.split()
    return sorted(n for n in names if re.fullmatch(r"boards/[^/]+/board\.yaml", n))


def _tracked_boards():
    return {Path(rel).parent.name: yaml.safe_load(_index_bytes(rel))
            for rel in _tracked_board_files()}


# --- AC1 ---------------------------------------------------------------------

@pytest.mark.parametrize("ring", [
    _ring(),
    _ring(offset=0),
    _ring(offset=7, direction="ccw"),
    _ring(direction="cw"),
])
def test_a_valid_ring_is_accepted(ring):
    BSPGEN.validate(_board([_strip(ring)]), YAML)


@pytest.mark.parametrize("size", [2, 8, 12, 16])
def test_every_offset_of_every_size_is_accepted(size):
    for offset in range(size):
        BSPGEN.validate(_board([_strip(_ring(offset=offset), size=size)]), YAML)


@pytest.mark.parametrize("board,needle", [
    (_board([{"id": "s", "pin": 2, "type": "gpio", "ring": _ring()}]), "ring"),
    (_board([_strip(_ring(around="knob"))]), "around"),
    (_board([_strip({"offset": 0})]), "around"),
    (_board([_strip(_ring())], encoder=False), "encoder"),
    (_board([_strip(_ring(offset=8))]), "offset"),
    (_board([_strip(_ring(offset=-1))]), "offset"),
    (_board([_strip(_ring(offset=1.5))]), "offset"),
    (_board([_strip(_ring(offset="2"))]), "offset"),
    (_board([_strip(_ring(offset=True))]), "offset"),
    (_board([_strip(_ring(direction="up"))]), "direction"),
    (_board([_strip(_ring(direction="CW"))]), "direction"),
    (_board([_strip(_ring(colour="red"))]), "colour"),
    (_board([_strip(_ring(), size=1)]), "size"),
    (_board([_strip(_ring(), size=17)]), "pixels"),
    (_board([_strip("encoder")]), "ring"),
])
def test_a_malformed_ring_is_refused_naming_the_key(board, needle, capsys):
    assert needle in _refused(board, capsys)


def test_two_rings_around_the_same_encoder_are_refused(capsys):
    board = _board([_strip(_ring(), id="a", pin=14), _strip(_ring(), id="b", pin=15)])
    err = _refused(board, capsys)
    assert "'a'" in err and "'b'" in err and "ring" in err


@pytest.mark.parametrize("board", [
    _board([_strip(_ring())], screen=False),
    {**_board([_strip(_ring())]), "power": {"screen_off_s": 0}},
    {k: v for k, v in _board([_strip(_ring())]).items() if k != "power"},
    {k: v for k, v in _board([_strip(_ring())]).items() if k != "display"},
])
def test_a_ring_without_the_screen_power_task_is_refused(board, capsys):
    # the encoder interrupt starts the renderer through that task (drv_input.c)
    assert "screen_off_s" in _refused(board, capsys)


def test_a_ring_beside_a_plain_strip_is_accepted():
    BSPGEN.validate(_board([_strip(_ring(), id="a", pin=14), _strip(id="b", pin=15)]), YAML)


# --- AC2 ---------------------------------------------------------------------

def test_the_t_embed_emits_its_ring(regenerated_root):
    d = regenerated_root / "boards" / T_EMBED
    h = _defines((d / "board_config.h").read_text())
    assert h["DUNEOS_LEDSTRIP0_RING"] == "1"
    assert h["DUNEOS_LEDSTRIP0_RING_OFFSET"] == "0"
    assert h["DUNEOS_LEDSTRIP0_RING_CCW"] == "0"
    assert h["DUNEOS_LEDRING_STRIP"] == "0"
    assert "CONFIG_DUNEOS_LEDTRIG_INPUT=y" in (d / "sdkconfig.board").read_text()

    cfg = _tracked_boards()[T_EMBED]
    app = _defines(boardgen.generate(cfg, T_EMBED, []))
    assert app["DUNEOS_LEDRING_DEV"] == '"/dev/ledstrip0"'
    assert app["DUNEOS_LEDRING_SIZE"] == "8"
    assert app["DUNEOS_LEDRING_OFFSET"] == "0"
    assert app["DUNEOS_LEDRING_CCW"] == "0"


def test_the_geometry_follows_the_yaml():
    board = _board([_strip(_ring(offset=3, direction="ccw"))])
    h = _defines(BSPGEN.generate(board))
    assert (h["DUNEOS_LEDSTRIP0_RING_OFFSET"], h["DUNEOS_LEDSTRIP0_RING_CCW"]) == ("3", "1")
    app = _defines(boardgen.generate({"board": board}, "t", []))
    assert (app["DUNEOS_LEDRING_OFFSET"], app["DUNEOS_LEDRING_CCW"]) == ("3", "1")


def test_the_ring_strip_index_counts_only_strips():
    board = _board([{"id": "status", "pin": 2}, _strip(id="a", pin=14), _strip(_ring(), id="b", pin=15)])
    h = _defines(BSPGEN.generate(board))
    assert h["DUNEOS_LEDRING_STRIP"] == "1"
    assert "DUNEOS_LEDSTRIP0_RING" not in h and h["DUNEOS_LEDSTRIP1_RING"] == "1"
    app = _defines(boardgen.generate({"board": board}, "t", []))
    assert app["DUNEOS_LEDRING_DEV"] == '"/dev/ledstrip1"'


# --- AC3 ---------------------------------------------------------------------

def _outputs(board_cfg, name):
    b = board_cfg.get("board", board_cfg)
    return {
        "board_config.h": mask(BSPGEN.generate(b)),
        "sdkconfig.board": BSPGEN.generate_sdkconfig_board(b),
        "partitions.csv": BSPGEN.generate_partitions(b),
        "_board.h": boardgen.generate(board_cfg, name, []),
    }


RING_TOKEN = re.compile(r"RING|LEDTRIG|ledring", re.I)


def test_a_board_without_a_ring_carries_no_ring_line():
    plain = {n: c for n, c in _tracked_boards().items()
             if not BSPGEN.led_ring(c.get("board", c))}
    assert "m5stack-cardputer" in plain
    for name, cfg in plain.items():
        for fname, text in _outputs(cfg, name).items():
            hits = [ln for ln in text.splitlines() if RING_TOKEN.search(ln)]
            assert not hits, (name, fname, hits)


def test_the_ring_adds_only_its_own_lines_to_the_t_embed():
    cfg = _tracked_boards()[T_EMBED]
    assert BSPGEN.led_ring(cfg.get("board", cfg))
    bare = copy.deepcopy(cfg)
    for led in bare.get("board", bare)["leds"]:
        led.pop("ring", None)
    with_ring, without = _outputs(cfg, T_EMBED), _outputs(bare, T_EMBED)
    for fname in with_ring:
        a, b = with_ring[fname].splitlines(), without[fname].splitlines()
        extra = [ln for ln in a if ln not in b]
        assert [ln for ln in b if ln not in a] == [], fname
        if fname in ("board_config.h", "sdkconfig.board", "_board.h"):
            assert extra and all(RING_TOKEN.search(ln) or ln.startswith("/*") for ln in extra), \
                (fname, extra)
        else:
            assert extra == [], fname
    for fname, text in without.items():
        assert not RING_TOKEN.search(text.replace("ledring_", "")), fname


# The generators the feature started from: origin/main of the spec (9d9e1a7e). A full clone has
# the commit and the comparison is against its bytes; a shallow one (CI's checkout) has not, and
# the reference is then this tree's generators on boards stripped of `ring:`, which main's could
# not read. Either way every board is generated through the real command line.
BASE_COMMIT = "9d9e1a7e"

_GENERATE_ALL = (
    "import pathlib, runpy, sys, yaml\n"
    "tools, out, boards = sys.argv[1], pathlib.Path(sys.argv[2]), pathlib.Path(sys.argv[3])\n"
    "sys.path.insert(0, tools)\n"
    "from dbt import boardgen\n"
    "for p in sorted(boards.glob('*/board.yaml')):\n"
    "    d = out / p.parent.name\n"
    "    d.mkdir(parents=True)\n"
    "    sys.argv = ['bspgen', str(p), '--out', str(d / 'board_config.h')]\n"
    "    try:\n"
    "        runpy.run_path(str(pathlib.Path(tools) / 'duneos-bspgen.py'), run_name='__main__')\n"
    "    except SystemExit as e:\n"
    "        if e.code not in (0, None):\n"
    "            raise\n"
    "    cfg = yaml.safe_load(p.read_text(encoding='utf-8'))\n"
    "    name = cfg['board']['name'] if 'board' in cfg else p.parent.name\n"
    "    (d / '_board.h').write_text(\n"
    "        boardgen.generate(cfg, name, list(boardgen.CAPABILITY_TO_BLOCKS)), encoding='utf-8')\n"
)
_OUTPUT_FILES = ("board_config.h", "sdkconfig.board", "partitions.csv", "idf_target.txt", "_board.h")


def _generate_all(tools, out, boards):
    out.mkdir(parents=True)
    done = subprocess.run([sys.executable, "-c", _GENERATE_ALL, str(tools), str(out), str(boards)],
                          capture_output=True, text=True)
    assert done.returncode == 0, done.stderr


# INPUT-ISR-01 moved the GPIO buttons into the kernel's board_config.h; the generators before it emitted only the presence flag.
_KERNEL_BUTTONS = re.compile(rb"/\* -+ GPIO buttons \(interrupt-driven, kernel-side\) -+ \*/\n.*?\n\n", re.S)


def _without_kernel_buttons(data: bytes) -> bytes:
    return _KERNEL_BUTTONS.sub(b"#define DUNEOS_HAVE_BTN_GPIO                     1\n\n", data)


def _strip_rings(node):
    if isinstance(node, dict):
        return {k: _strip_rings(v) for k, v in node.items() if k != "ring"}
    if isinstance(node, list):
        return [_strip_rings(v) for v in node]
    return node


def _base_tools(tmp_path):
    has = subprocess.run(["git", "-C", str(REPO_ROOT), "cat-file", "-e", f"{BASE_COMMIT}^{{commit}}"],
                         capture_output=True).returncode == 0
    if not has:
        return None
    dest = tmp_path / "base"
    dest.mkdir()
    tar = subprocess.run(["git", "-C", str(REPO_ROOT), "archive", BASE_COMMIT,
                          "tools/duneos-bspgen.py", "tools/dbt", "firmware", "NOTICE"], capture_output=True)
    assert tar.returncode == 0, tar.stderr
    unpack = subprocess.run(["tar", "-x", "-C", str(dest)], input=tar.stdout, capture_output=True)
    assert unpack.returncode == 0, unpack.stderr
    return dest / "tools"


def test_every_board_without_a_ring_is_byte_identical_to_the_generators_before_the_feature(tmp_path):
    boards = tmp_path / "boards"
    for rel in _tracked_board_files():
        name = Path(rel).parent.name
        if name in ARM_BOARDS:
            continue  # an Arm chip: the generators before the feature do not know it
        raw = _index_bytes(rel)
        if re.search(rb"^\s+(?:segments|pin_groups|pmic):", raw, re.M):
            continue  # a key newer than the ring: the generators before the feature refuse it
        (boards / name).mkdir(parents=True)
        raw = re.sub(rb"^[ \t]+wifi_min_free_internal:.*\n", b"", raw, flags=re.M)  # a key newer than the ring, orthogonal to it
        raw = re.sub(rb"^[ \t]+flash_mode:.*\n", b"", raw, flags=re.M)  # likewise
        raw = without_speed_keys(raw)
        raw = re.sub(rb"^[ \t]+wake_pin:\n(?:[ \t]+(?:pin|active_low):.*\n)+", b"", raw, flags=re.M)  # a key newer than the ring, orthogonal to it
        (boards / name / "board.yaml").write_bytes(raw)
    stripped = tmp_path / "boards_without_rings"
    for src in sorted(boards.glob("*/board.yaml")):
        (stripped / src.parent.name).mkdir(parents=True)
        text = yaml.safe_dump(_strip_rings(yaml.safe_load(src.read_text(encoding="utf-8"))))
        (stripped / src.parent.name / "board.yaml").write_text(text, encoding="utf-8")

    _generate_all(REPO_ROOT / "tools", tmp_path / "now", boards)
    base_tools = _base_tools(tmp_path)
    if base_tools is None:
        _generate_all(REPO_ROOT / "tools", tmp_path / "before", stripped)
    else:
        _generate_all(base_tools, tmp_path / "before", stripped)

    ring_boards, plain = [], []
    for board in sorted(p.name for p in (tmp_path / "now").iterdir()):
        text = (boards / board / "board.yaml").read_text(encoding="utf-8")
        (ring_boards if re.search(r"^\s+ring:", text, re.M) else plain).append(board)
        for fname in _OUTPUT_FILES:
            now = tmp_path / "now" / board / fname
            before = tmp_path / "before" / board / fname
            assert now.exists() == before.exists(), (board, fname)
            if not now.exists() or board in ring_boards or board == "guition-jc4880p443c":
                continue  # the Guition's usb section is the intended change of PORT-P4-11 (test_bspgen_usb_otg_port.py)
            assert masked_output(fname, _without_kernel_buttons(now.read_bytes())) == masked_output(fname, before.read_bytes()), (board, fname)
    assert ring_boards == [T_EMBED]
    assert "esp32s3-devkitc" in plain and len(plain) >= 5

    only_ring_lines = ("board_config.h", "sdkconfig.board", "_board.h")
    for fname in _OUTPUT_FILES:
        a = masked_output(fname, _without_kernel_buttons((tmp_path / "now" / T_EMBED / fname).read_bytes()).decode("utf-8")).splitlines()
        b = masked_output(fname, (tmp_path / "before" / T_EMBED / fname).read_text(encoding="utf-8")).splitlines()
        if fname == "_board.h":
            b = [ln for ln in b if "BTN_GPIO" not in ln and "btn_gpio" not in ln]  # INPUT-ISR-01: the kernel arms the buttons, the app header no longer names them
        assert [ln for ln in b if ln not in a] == [], fname
        extra = [ln for ln in a if ln not in b]
        if fname in only_ring_lines:
            assert extra and all(RING_TOKEN.search(ln) or ln.startswith("/*") for ln in extra), (fname, extra)
        else:
            assert extra == [], fname


# --- AC7 (static half), AC5, AC14, AC19, AC20 -----------------------------------

def _read(rel):
    return _index_bytes(rel).decode()


def _tracked_under(rel_dir):
    out = subprocess.run(["git", "ls-files", "--", rel_dir], cwd=REPO_ROOT, check=True,
                         capture_output=True, text=True).stdout.split()
    assert out, rel_dir
    return out


def _strip_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def test_the_ioctl_header_pins_its_structs_and_the_abi_does_not_move():
    h = _read("kernel/duneos_kernel/include/duneos/ledstrip.h")
    for name in ("LEDSTRIP_SET_TRIGGER", "LEDSTRIP_GET_TRIGGER", "LEDSTRIP_GET_FRAME"):
        assert re.search(rf"#define\s+{name}\s+0x0[2-4]", h)
    assert h.count("_Static_assert") >= 2
    for mode in ("NONE", "COMET", "WHEEL", "GAUGE", "RAINBOW", "AMBIENT"):
        assert f"LEDSTRIP_TRIG_{mode}" in h
    abi = _read("kernel/duneos_kernel/include/duneos/abi.h")
    assert int(re.search(r"#define\s+DUNEOS_ABI_VERSION\s+(\d+)\b", abi).group(1)) >= 16
    assert "ledring" not in _read("kernel/duneos_kernel/src/symbols.c").lower()


def test_the_ring_unit_is_integer_only_and_the_kernel_calls_it():
    for rel in ("lib/ledstrip/ledring.c", "lib/ledstrip/include/duneos/ledring.h",
                "lib/ledstrip/include/duneos/ledring_sum.h"):
        assert not re.search(r"\b(float|double)\b", _strip_comments(_read(rel))), rel
    trig = _strip_comments(_read("kernel/duneos_kernel/src/drivers/led/ledtrig_input.c"))
    for fn in ("ledring_turn", "ledring_press", "ledring_render", "ledring_active"):
        assert fn in trig
    assert not re.search(r"\b(float|double)\b", trig)


def test_the_input_hook_is_isr_safe():
    trig = _strip_comments(_read("kernel/duneos_kernel/src/drivers/led/ledtrig_input.c"))
    hook = trig[trig.index("bool ledtrig_input_event"):trig.index("void ledtrig_input_kick(void)")]
    for banned in ("duneos_hal_ledstrip_", "malloc", "osal_mutex_lock", "klog_", "ledstrip_trig_"):
        assert banned not in hook, banned
    drv = _strip_comments(_read("kernel/duneos_kernel/src/drivers/input/drv_input.c"))
    decide = drv.index("screen_power_decide(&stamped")
    assert decide < drv.index("ledtrig_input_event(&stamped")
    assert "if (deliver)" in drv[decide:drv.index("ledtrig_input_event(&stamped")]


def test_the_trigger_has_no_task_no_polling_loop_and_no_per_event_warning():
    trig = _strip_comments(_read("kernel/duneos_kernel/src/drivers/led/ledtrig_input.c"))
    assert "osal_task_create" not in trig and "usleep" not in trig and "select(" not in trig
    assert "klog_w" not in trig
    assert trig.count("osal_utimer_create") == 1


def test_trigger_frames_go_through_emit_only():
    drv = _strip_comments(_read("kernel/duneos_kernel/src/drivers/led/drv_ledstrip.c"))
    body = drv[drv.index("int ledstrip_trig_frame"):drv.index("void ledstrip_trig_release")]
    assert "emit(s)" in body
    assert "duneos_hal_ledstrip_send" not in body


def test_the_feature_touches_no_audio_and_no_gpio15_rail():
    for rel in _tracked_under("kernel/duneos_kernel/src/drivers/led") + ["lib/ledstrip/ledring.c"]:
        text = _read(rel)
        assert "dsp" not in text.lower().split("//")[0] or "dsp" not in _strip_comments(text).lower()
        assert not re.search(r"\bgpio_set_level\s*\(\s*15\b|pwr_enable", _strip_comments(text))
    assert "ledring" not in _read("kernel/duneos_kernel/src/drivers/audio/drv_i2s.c").lower()


def _guarded_lines(src, needle):
    """True when every line holding `needle` sits inside an #if(def) that names the ring
    option and is not its #else branch."""
    stack, found = [], 0
    for line in src.splitlines():
        s = line.strip()
        if re.match(r"#\s*if", s):
            stack.append(s)
        elif re.match(r"#\s*else", s) and stack:
            stack[-1] = "!else " + stack[-1]
        elif re.match(r"#\s*endif", s) and stack:
            stack.pop()
        elif needle in line:
            found += 1
            if not any("CONFIG_DUNEOS_LEDTRIG_INPUT" in c and not c.startswith("!else")
                       and "!defined" not in c for c in stack):
                return False
    return found > 0


def test_a_board_without_a_ring_links_no_trigger_symbol():
    """AC13 and AC15 for the CardPuter kernel, by construction: every trigger object, static
    and definition sits behind CONFIG_DUNEOS_LEDTRIG_INPUT, which bspgen sets only on a ring
    board, and the header's other branch is inline stubs. The linked image is measured by
    `dbt flash kernel --build-only` on that board."""
    cmake = _read("kernel/duneos_kernel/sources.cmake")
    block = cmake[cmake.index("if(CONFIG_DUNEOS_LEDTRIG_INPUT)"):]
    block = block[:block.index("endif()")]
    for rel in ("ledtrig_input.c", "lib/ledstrip/ledring.c", "lib/ledfx/led_fx.c",
                "lib/ledfx/led_gradient.c", "lib/ledfx/led_tables.c"):
        assert rel in block, rel
        assert cmake.count(rel) == 1, rel

    trig = _strip_comments(_read("kernel/duneos_kernel/src/drivers/led/ledtrig_input.c"))
    head, _, rest = trig.partition("#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT")
    assert all(ln.strip().startswith("#include") or not ln.strip() for ln in head.splitlines())
    assert rest.rstrip().endswith("#endif")

    hdr = _strip_comments(_read("kernel/duneos_kernel/src/drivers/led/ledtrig_input.h"))
    stubs = hdr[hdr.index("#else"):]
    assert stubs.count("static inline") >= 6
    assert not re.search(r"^(void|int|bool)\s+ledtrig_", stubs, re.M)

    drv = _strip_comments(_read("kernel/duneos_kernel/src/drivers/led/drv_ledstrip.c"))
    for needle in ("trig_claim", "int ledstrip_trig_frame", "void ledstrip_trig_release"):
        assert _guarded_lines(drv, needle), needle
    inp = _strip_comments(_read("kernel/duneos_kernel/src/drivers/input/drv_input.c"))
    for needle in ("ledtrig_input_event(", "ledtrig_input_kick()", "is_validate_press("):
        assert _guarded_lines(inp, needle), needle

    bsp = _read("tools/duneos-bspgen.py")
    emit = bsp[bsp.index("if led_ring(board):"):]
    assert "CONFIG_DUNEOS_LEDTRIG_INPUT=y" in emit[:emit.index("\n\n")] \
        or "CONFIG_DUNEOS_LEDTRIG_INPUT=y" in emit[:600]


def test_ledring_is_in_the_host_suite_and_in_ci():
    makefile = _read("tests/host/Makefile")
    assert re.search(r"TESTS \+= test_ledring test_led_ring_policy", makefile)
    assert "test_ledring" in _read("tests/host/.gitignore")


# --- B2, B3: the build-time table of theme palettes ----------------------------------------------

def _theme_table(text):
    count = int(_defines(text)["DUNEOS_LEDRING_THEME_COUNT"])
    default = int(_defines(text)["DUNEOS_LEDRING_THEME_DEFAULT"])
    body = _defines(text)["DUNEOS_LEDRING_THEME_PALS"]
    rows = [[int(x) for x in row.split(",")] for row in re.findall(r"\{([\d,]+)\}", body)]
    return count, default, rows


def test_the_t_embed_carries_every_themes_palette(regenerated_root):
    text = (regenerated_root / "boards" / T_EMBED / "board_config.h").read_text()
    count, default, rows = _theme_table(text)
    table = _read("sdk/ui/include/duneos/ui_themes_table.h")
    names = re.findall(r'UI_THEME_ROW\("([^"]+)"', table)
    assert count == len(names) == len(rows) >= 11
    assert all(len(r) == 48 and max(r) <= 65535 for r in rows)
    assert names[default] == re.search(r'UI_THEME_DEFAULT\s+"([^"]+)"',
                                       _read("sdk/ui/include/duneos/ui_themes.h")).group(1)
    for row in rows:
        assert len({tuple(row[i:i + 3]) for i in range(0, 48, 3)}) >= 2


def test_the_palette_table_is_deterministic_and_follows_the_theme_table():
    from dbt import board_facts
    first = board_facts.ledring_theme_palettes()
    assert first == board_facts.ledring_theme_palettes()
    rows = board_facts.ledring_theme_rows()
    assert len(rows) == len(first[1])
    assert len({tuple(r) for r in first[1]}) == len(rows)


def test_the_palette_builder_uses_the_constants_of_the_c_sources():
    from dbt import board_facts
    ring = _read("lib/ledstrip/include/duneos/ledring.h")
    assert int(re.search(r"#define\s+LEDRING_LUMA_FLOOR\s+(\d+)", ring).group(1)) == \
        board_facts.LEDRING_LUMA_FLOOR
    ioctl = _read("kernel/duneos_kernel/include/duneos/ledstrip.h")
    assert int(re.search(r"#define\s+LEDSTRIP_STOPS_MAX\s+(\d+)", ioctl).group(1)) == \
        board_facts.LEDRING_STOPS_MAX


def test_the_theme_floor_drops_dark_colours_and_pads_to_two_stops():
    from dbt import board_facts
    assert board_facts.ledring_theme_stops([0xFF8000, 0x050505, 0x101010]) == [0xFF8000, 0xFFFFFF]
    assert board_facts.ledring_theme_stops([0, 0]) == [0xFFFFFF, 0xFFD080]
    assert board_facts.ledring_theme_stops([0xFFFFFF, 0xFFFFFF]) == [0xFFFFFF, 0xFFD080]
    assert board_facts.ledring_theme_stops([0x336699, 0x336699, 0x99CC33]) == [0x336699, 0x99CC33]


def test_the_kernel_default_is_the_default_themes_palette_not_white():
    trig = _strip_comments(_read("kernel/duneos_kernel/src/drivers/led/ledtrig_input.c"))
    init = trig[trig.index("void ledtrig_input_init"):]
    assert "k_theme_pal[DUNEOS_LEDRING_THEME_DEFAULT]" in init
    assert "ledring_theme_stops" not in trig and "led_ring_theme_colours" not in _read(
        "sdk/led/include/duneos/led_ring.h")
    assert "DUNEOS_LEDRING_THEME_PALS" in trig


def test_the_apps_name_a_theme_and_link_no_colour_engine():
    for app in ("launcher", "settings"):
        manifest = yaml.safe_load(_read(f"apps/user/{app}/duneos.yaml"))
        sources = " ".join(manifest["sources"])
        assert "$SDK/led/ring_theme.c" in sources and "$SDK/led/led_ring.c" in sources
        assert "lib/ledfx" not in sources and "$SDK/led/led_fx" not in sources


# --- the review round's smaller promises ----------------------------------------------------------

def test_the_frame_rate_band_of_the_led_script_is_still_500():
    script = _read("tests/board/ledstrip.yaml")
    assert r"fps=([5-9]\d\d|\d{4,})" in script
    assert "400" not in "".join(ln for ln in script.splitlines() if "fps" in ln)


def test_ledbench_frames_leaves_the_probe_out_of_the_rate():
    src = _strip_comments(_read("apps/user/ledbench/ledbench.c"))
    body = src[src.index("static int cmd_frames"):src.index("static int cmd_write")]
    assert "fps_text(fps, sizeof(fps), n, st.loop_ns)" in body
    assert "st.loop_ns = dt - probe_ns" in body


def test_no_host_test_binary_is_tracked():
    tracked = set(subprocess.run(["git", "ls-files", "--", "tests/host"], cwd=REPO_ROOT, check=True,
                                 capture_output=True, text=True).stdout.split())
    assert "tests/host/test_ledstrip_stage" not in tracked
    assert "test_ledstrip_stage" in _read("tests/host/.gitignore").split()
    assert "ledring_theme_table.gen.h" in _read("tests/host/.gitignore").split()
