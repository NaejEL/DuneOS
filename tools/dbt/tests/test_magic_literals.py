"""SPEC-magic-01: no hardware literal in kernel/ or arch/ outside a generated macro.

Everything the gate judges comes from the git index (LEG-38), and every fixture
it is proven against is constructed here as a string — never a `git show` of a
historical blob, which CI's depth-1 checkout could not read.
"""

import re
import subprocess
from pathlib import Path

import pytest

from dbt import magic

REPO_ROOT = Path(__file__).resolve().parents[3]

# 91 tracked .c/.h files under kernel/ and arch/ today. The floor is what a
# path-resolution bug has to clear before it can pass as an empty sweep.
SCANNED_FLOOR = 85

BOARD_CONFIG_INCLUDE = '#include "board_config.h"\n'


def blob(path):
    """Tracked content from the index, so the gate never depends on one
    machine's working tree — and `git add` before running it is the point."""
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


@pytest.fixture(scope="module")
def index_boards(tmp_path_factory):
    """The tracked `boards/*/board.yaml` blobs, materialised outside the tree.

    So the harvest reads the index like everything else here (criterion 3)
    rather than one machine's working tree.
    """
    root = tmp_path_factory.mktemp("boards")
    yamls = [p for p in git("ls-files", "--", "boards").split()
             if p.endswith("/board.yaml")]
    assert len(yamls) == 11, yamls
    for path in yamls:
        dest = root / Path(path).parent.name
        dest.mkdir()
        (dest / "board.yaml").write_text(blob(path), encoding="utf-8")
    return root


@pytest.fixture(scope="module")
def vocabulary(index_boards):
    """Harvested by running both generators over every tracked board.yaml."""
    return magic.harvest_vocabulary(REPO_ROOT, boards_root=index_boards)


@pytest.fixture(scope="module")
def report(vocabulary):
    return magic.analyse_root(REPO_ROOT, vocabulary)


def analyse_fixture(sources, vocabulary):
    return magic.analyse(sources, vocabulary).findings


_SOURCES = None


def index_sources():
    """The 91 tracked blobs, read once. 91 `git cat-file` calls is the suite's
    whole cost; the injection test below asks for them 88 times."""
    global _SOURCES
    if _SOURCES is None:
        _SOURCES = magic.tracked_sources(REPO_ROOT)
    return _SOURCES


# ---------------------------------------------------------------------------
# Criterion 1-3 — shape, wiring, and where the input comes from
# ---------------------------------------------------------------------------

def test_module_is_importable_with_no_cli():
    source = (Path(magic.__file__)).read_text(encoding="utf-8")
    assert "argparse" not in source
    assert "__main__" not in source
    assert callable(magic.analyse_root)


def test_findings_carry_path_line_macro_value_rule(report):
    assert report.findings, "a tree with six known findings produced none"
    for finding in report.findings:
        assert finding.path and finding.line > 0 and finding.macro
        assert finding.rule in (magic.RULE_LITERAL, magic.RULE_VOCABULARY,
                                magic.RULE_INCLUDE)
        assert isinstance(finding.value, str)


def test_no_new_gate_was_added_to_testing_py():
    """The existing pytest gate carries this suite; nothing else is wired."""
    assert "magic" not in blob("tools/dbt/testing.py")
    assert "testpaths = tools" in blob("pytest.ini")


def test_scanned_paths_are_tracked_and_not_ignored(report):
    for path in sorted(report.scanned):
        proc = subprocess.run(
            ["git", "-C", str(REPO_ROOT), "check-ignore", "-q", "--", path],
            capture_output=True)
        assert proc.returncode == 1, f"{path} is gitignored"


def test_sources_come_from_the_index_not_the_working_tree():
    sources = magic.tracked_sources(REPO_ROOT)
    path = "kernel/duneos_kernel/src/vfs.c"
    sha = git("ls-files", "-s", "--", path).split()[1]
    assert sources[path] == git("cat-file", "blob", sha)


# ---------------------------------------------------------------------------
# Criteria 4-6 — the rule bites, and accepts the shipped fix
# ---------------------------------------------------------------------------

MAGIC02_FIXED = (
    "arch/xtensa_esp32s3/hal/hal_encoder.c",
    "kernel/duneos_kernel/src/drivers/input/hal_encoder_fallback.c",
)


def test_post_fix_magic02_form_is_accepted(report):
    offenders = [f.render() for f in report.findings if f.path in MAGIC02_FIXED]
    assert not offenders, "\n".join(offenders)


# `6a71d30`'s hal_encoder.c, reconstructed: a file-scope literal, no #ifdef, no
# board_config.h. A `git show` of the real blob would be unreadable under CI's
# depth-1 checkout, so the shape is spelled out here instead.
PRE_FIX_MAGIC02 = '''\
#include "duneos/hal_encoder.h"
#include "driver/pulse_cnt.h"

#define TAG "duneos/hal_encoder"

#define DETENT_COUNTS 4

int duneos_hal_encoder_read(int *out)
{
    *out = s_count / DETENT_COUNTS;
    return 0;
}
'''


def test_pre_fix_magic02_form_is_caught(vocabulary):
    path = "arch/xtensa_esp32s3/hal/hal_encoder.c"
    findings = analyse_fixture({path: PRE_FIX_MAGIC02}, vocabulary)
    assert len(findings) == 1, magic.render(findings)
    assert findings[0].macro == "DETENT_COUNTS"
    assert findings[0].value == "4"
    assert findings[0].rule == magic.RULE_LITERAL
    assert findings[0].line == PRE_FIX_MAGIC02.splitlines().index(
        "#define DETENT_COUNTS 4") + 1


# The three §4quater classes: a hardware constant in arch code, a declared pin
# nothing drove, and display geometry describing no real panel.
QUATER_CLASSES = (
    ("DETENT_COUNTS", "4", "DUNEOS_ENCODER_COUNTS_PER_DETENT"),
    ("PWR_EN_PIN", "15", "DUNEOS_BOARD_PWR_EN_PIN"),
    ("PANEL_WIDTH", "240", "DUNEOS_DISPLAY_WIDTH"),
)


@pytest.mark.parametrize("macro,value,generated", QUATER_CLASSES)
def test_quater_class_fires_bare_and_passes_guarded(macro, value, generated,
                                                    vocabulary):
    path = "kernel/duneos_kernel/src/drivers/fixture.c"
    bare = f"{BOARD_CONFIG_INCLUDE}#define {macro} {value}\n"
    findings = analyse_fixture({path: bare}, vocabulary)
    assert len(findings) == 1, magic.render(findings)
    assert findings[0].macro == macro and findings[0].value == value

    guarded = (f"{BOARD_CONFIG_INCLUDE}"
               f"#ifdef {generated}\n"
               f"#define {macro} {generated}\n"
               "#else\n"
               f"#define {macro} {value}\n"
               "#endif\n")
    assert not analyse_fixture({path: guarded}, vocabulary), (
        f"the guarded default for {macro} was flagged")
    assert generated in vocabulary, f"{generated} is not a bspgen macro"


def test_substring_collisions_do_not_fire(vocabulary):
    """Segment matching, not substring: KEE·PIN·TVL must not read as a pin."""
    path = "kernel/duneos_kernel/include/duneos/socket.h"
    source = "#define TCP_KEEPINTVL 5\n#define IPPROTO_UDP 17\n"
    assert not analyse_fixture({path: source}, vocabulary)


def test_zero_and_one_are_excluded_before_the_name(vocabulary):
    """Declared blind spot (d), asserted so it stays a known hole."""
    path = "kernel/duneos_kernel/src/drivers/fixture.c"
    source = f"{BOARD_CONFIG_INCLUDE}#define LED_STATUS_PIN 1\n"
    assert not analyse_fixture({path: source}, vocabulary)


# ---------------------------------------------------------------------------
# Criteria 7-10 — the tree is clean, and the waiver list cannot rot
# ---------------------------------------------------------------------------

def test_tracked_tree_is_clean_after_waivers(report):
    left = magic.unwaived(report.findings)
    assert not left, (
        "hardware literals in kernel/ or arch/ outside a generated macro:\n"
        + magic.render(left))


def test_every_waiver_carries_a_reason():
    assert not magic.reasonless_waivers()
    mutated = magic.WAIVERS[:-1] + (
        magic.Waiver(magic.WAIVERS[-1].path, magic.WAIVERS[-1].macro,
                     magic.WAIVERS[-1].value, "   "),)
    assert magic.reasonless_waivers(mutated)


def test_a_waiver_whose_value_moved_no_longer_applies(report):
    original = magic.WAIVERS[0]
    moved = magic.Waiver(original.path, original.macro, "0x37", original.reason)
    assert magic.stale_waivers(report.findings, (moved,)) == (moved,)


def test_a_stale_waiver_reddens(report):
    """Nothing is waived for a line that no longer exists."""
    assert not magic.stale_waivers(report.findings)
    ghost = magic.Waiver("kernel/duneos_kernel/src/gone.c", "GONE_PIN", "7",
                         "a line that was fixed or deleted")
    assert magic.stale_waivers(report.findings, (ghost,)) == (ghost,)


def test_waiver_count_is_pinned():
    assert len(magic.WAIVERS) == magic.WAIVER_COUNT


# ---------------------------------------------------------------------------
# Criteria 11-12 — coverage of the sweep and of the lexicon
# ---------------------------------------------------------------------------

def test_scanned_set_equals_the_tracked_set(report):
    tracked = {path for path in git("ls-files", "--", "kernel", "arch").split()
               if path.endswith((".c", ".h"))}
    assert report.scanned == tracked


def test_scanned_count_clears_the_floor(report):
    assert len(report.scanned) >= SCANNED_FLOOR, (
        f"{len(report.scanned)} files scanned; a sweep this narrow cannot have "
        "looked everywhere it claims to look")


def test_every_lexicon_segment_is_reachable_in_the_vocabulary(vocabulary):
    emitted = {segment for name in vocabulary for segment in name.split("_")}
    unreachable = sorted(magic.LEXICON - emitted)
    assert not unreachable, (
        "lexicon segments no generator emits — a typo or dead weight: "
        + ", ".join(unreachable))


# ---------------------------------------------------------------------------
# Criteria 13-15 — the vocabulary and the two liveness rules
# ---------------------------------------------------------------------------

def test_vocabulary_contains_the_interpolated_names(vocabulary):
    """A grep of the generators' source misses these; running them does not."""
    for name in ("DUNEOS_SPI1_HOST", "DUNEOS_UART1_TX_PIN"):
        assert name in vocabulary


def test_the_harvest_reads_the_boards_it_is_given(index_boards, tmp_path,
                                                 vocabulary):
    """The vocabulary comes from `boards_root`, so the gate judges the index.

    This replaces an assertion that the working tree's `board.yaml` files agree
    with the index. That reddened the suite when a developer edited a
    `board.yaml` without staging it — a gate depending on the state of one
    machine, which is the LEG-38 family. Nothing here reads the working tree;
    what is pinned instead is that the harvest is driven by the boards handed
    to it and refuses an empty set rather than returning a vacuous vocabulary.
    """
    one = tmp_path / "one" / "m5stack-cardputer"
    one.mkdir(parents=True)
    (one / "board.yaml").write_text(
        blob("boards/m5stack-cardputer/board.yaml"), encoding="utf-8")
    narrowed = magic.harvest_vocabulary(REPO_ROOT, boards_root=one.parent)
    assert narrowed < vocabulary, "one board emitted the whole vocabulary"

    empty = tmp_path / "empty"
    empty.mkdir()
    with pytest.raises(RuntimeError):
        magic.harvest_vocabulary(REPO_ROOT, boards_root=empty)


def test_every_guarded_name_is_live(report, vocabulary):
    stale = [f.render() for f in report.findings
             if f.rule == magic.RULE_VOCABULARY]
    assert not stale, "\n".join(stale)
    for name in ("DUNEOS_SPI2_HOST", "DUNEOS_SPI3_BUS_SHARED"):
        assert magic.is_generated(name, vocabulary), (
            f"{name} is guarded in drv_spi.c and belongs to an emitted family")


def test_a_guard_on_a_macro_no_generator_emits_fires(vocabulary):
    path = "kernel/duneos_kernel/src/drivers/fixture.c"
    source = (f"{BOARD_CONFIG_INCLUDE}"
              "#ifdef DUNEOS_NO_SUCH_KNOB\n"
              "#define RETRIES DUNEOS_NO_SUCH_KNOB\n"
              "#endif\n")
    findings = analyse_fixture({path: source}, vocabulary)
    assert [f.rule for f in findings] == [magic.RULE_VOCABULARY]
    assert findings[0].macro == "DUNEOS_NO_SUCH_KNOB"


GPIOCHIP_FILES = (
    "kernel/duneos_kernel/src/drivers/gpio/drv_gpiochip_pcf8574.c",
    "kernel/duneos_kernel/src/drivers/gpio/drv_gpiochip_sx1509.c",
)


def test_include_liveness_is_transitive(report):
    """Both reach board_config.h through gpiochip_table.h, not directly."""
    sources = magic.tracked_sources(REPO_ROOT)
    for path in GPIOCHIP_FILES:
        assert magic.BOARD_CONFIG not in sources[path]
    offenders = [f.render() for f in report.findings if f.path in GPIOCHIP_FILES]
    assert not offenders, "\n".join(offenders)


def test_a_tu_with_no_path_to_board_config_fires(vocabulary):
    path = "kernel/duneos_kernel/src/drivers/fixture.c"
    source = ("#include <stdint.h>\n"
              "#ifdef DUNEOS_DISPLAY_WIDTH\n"
              "static const int w = DUNEOS_DISPLAY_WIDTH;\n"
              "#endif\n")
    findings = analyse_fixture({path: source}, vocabulary)
    assert [f.rule for f in findings] == [magic.RULE_INCLUDE]
    assert findings[0].macro == "DUNEOS_DISPLAY_WIDTH"


# Two names that are both a bspgen output and a C enum constant, each used by a
# translation unit that includes no board_config.h. An enum constant is not a
# generated macro; without that distinction all three of these files are
# reported falsely.
ENUM_COLLISIONS = (
    ("arch/xtensa_esp32/hal/hal_phy.c", "DUNEOS_ETH_PHY_LAN8720",
     "kernel/duneos_kernel/include/duneos/hal_phy.h"),
    ("kernel/duneos_kernel/src/drivers/logic/drv_logic.c",
     "DUNEOS_GPIO_DIR_INPUT",
     "kernel/duneos_kernel/include/duneos/hal_gpio.h"),
)


@pytest.mark.parametrize("user,name,header", ENUM_COLLISIONS)
def test_a_name_that_is_also_an_enum_constant_is_not_a_macro(user, name, header,
                                                             report):
    sources = magic.tracked_sources(REPO_ROOT)
    assert name in sources[user]
    assert magic.BOARD_CONFIG not in sources[user]
    assert name in magic.parse_unit(header, sources[header]).enumerators
    offenders = [f.render() for f in report.findings if f.path == user]
    assert not offenders, "\n".join(offenders)


def test_the_enum_exclusion_is_scoped_to_the_name_not_the_file(vocabulary):
    """An enum constant in the file does not excuse the generated macro beside it."""
    sources = {
        "kernel/duneos_kernel/include/duneos/fixture.h":
            "enum { DUNEOS_GPIO_DIR_INPUT = 0 };\n",
        "kernel/duneos_kernel/src/drivers/fixture.c":
            '#include "duneos/fixture.h"\n'
            "static int dir = DUNEOS_GPIO_DIR_INPUT;\n",
    }
    assert not analyse_fixture(sources, vocabulary)

    sources["kernel/duneos_kernel/src/drivers/fixture.c"] += \
        "static int w = DUNEOS_DISPLAY_WIDTH;\n"
    findings = analyse_fixture(sources, vocabulary)
    assert [f.macro for f in findings] == ["DUNEOS_DISPLAY_WIDTH"]


# ---------------------------------------------------------------------------
# Criteria 16, 18-19 — the message, the documents, the declared blind spots
# ---------------------------------------------------------------------------

def test_the_message_says_what_to_do(vocabulary):
    path = "kernel/duneos_kernel/src/drivers/fixture.c"
    source = f"{BOARD_CONFIG_INCLUDE}#define PANEL_HEIGHT 170\n"
    rendered = magic.render(analyse_fixture({path: source}, vocabulary))
    assert path in rendered
    assert "PANEL_HEIGHT" in rendered
    assert "170" in rendered
    assert "board.yaml" in rendered
    assert "DUNEOS_DISPLAY_HEIGHT" in rendered


# Every form of the contract that a later round proved false, pinned so a
# half-corrected tree cannot pass. CLAUDE.md's rule is: correct a wrong claim
# everywhere it appears, in the same edit.
#
#   round 2 — "a presence flag is not a pin" was true only because HAS_SD
#     happens to carry no concept word, while DUNEOS_HAVE_RECOVERY_PIN exempted
#     every pin in init.c; "shares a concept segment" made PIN a universal key.
#   round 3 — "names the same quantity on the same subsystem" overstates the
#     four clauses: clause 4 requires only the subsystems the *generators* name,
#     so TOUCH_RST_PIN under #if DUNEOS_DISPLAY_RST_PIN >= 0 passes while naming
#     a different device. That is blind spot (g).
#
# `specs/` is deliberately out of scope: the spec cites the round-2 wording
# verbatim when explaining why it was replaced, and a historical citation is not
# an assertion. Matching is whitespace-normalised, so a reappearance cannot hide
# behind a line wrap.
FALSIFIED = ("a presence flag is not a pin", "shares a concept segment",
             "exempts nothing",
             "the same quantity on the same subsystem")
# What the corrected contract must say instead. "generator-known" is the word
# that lets blind spot (g) in, so a document stating the rule without it is
# overstating the rule again.
REQUIRED = ("generator-known", "(g)")
ROADMAP_FILES = ("ROADMAP.md", "project/roadmap/delivered.md", "project/roadmap/apps.md",
                 "project/roadmap/platform.md", "project/roadmap/board-runs-passed.md",
                 "project/roadmap/milestone-xtensa.md", "project/roadmap/workstreams.md",
                 "project/roadmap/board-runs-pending.md")
# The roadmap's section 4quater now lives in project/roadmap/delivered.md.
REQUIRING = ("tools/dbt/magic.py", "docs/testing.md", "project/roadmap/delivered.md")
DOCUMENTS = ("tools/dbt/magic.py", "docs/testing.md") + ROADMAP_FILES


@pytest.mark.parametrize("path", DOCUMENTS)
def test_no_document_overstates_the_guard_rule(path):
    text = " ".join(blob(path).split())
    for claim in FALSIFIED:
        assert claim not in text, f"{path} still asserts: {claim}"
    if path not in REQUIRING:
        return
    for required in REQUIRED:
        assert required in text, (
            f"{path} does not state the rule that replaced it: {required}")


def test_roadmap_no_longer_owes_magic01():
    roadmap = blob("project/roadmap/delivered.md")
    entry = re.search(r"\*\*MAGIC-01\*\*(.{0,40})", roadmap, re.DOTALL)
    assert entry, "MAGIC-01 is no longer named in the roadmap at all"
    assert "DONE" in entry.group(1), (
        "the roadmap still describes MAGIC-01 as owed: " + entry.group(1))
    assert "MAGIC-05" in roadmap, (
        "the ADC_FULL_SCALE_MV finding this gate produced is not recorded")


def test_contributing_pre_pr_block_still_has_four_commands():
    contributing = blob("CONTRIBUTING.md")
    section = contributing.split("## Before you open a pull request", 1)[1]
    block = section.split("```bash", 1)[1].split("```", 1)[0]
    commands = [line for line in block.splitlines()
                if line.strip() and not line.startswith(" ")]
    assert len(commands) == 4, block


# Bullet markers, not bare letters: the module's prose mentions "(g)" and "word
# no generator emits" in more than one place, so renaming the bullet alone left
# a bare-letter assertion green while the declared blind spot was gone.
BLIND_SPOTS = ("* (a)", "expression", "* (b)", "no concept segment",
               "* (c)", "enum constant", "* (d)", "0 or 1",
               "* (e)", "through another macro",
               "* (f)", "guarded by the macro for its own quantity",
               "* (g)", "naming its device with a **word no generator emits**")


@pytest.mark.parametrize("marker", BLIND_SPOTS)
def test_docstring_names_the_declared_blind_spot(marker):
    assert marker in magic.__doc__


# ---------------------------------------------------------------------------
# Criterion 12bis — the converse direction: no vocabulary segment is unaccounted
# ---------------------------------------------------------------------------

def test_every_vocabulary_segment_is_a_concept_or_an_excluded_one(vocabulary):
    """The direction criterion 12 left open.

    Criterion 12 pins LEXICON ⊆ vocabulary-segments, which catches dead weight
    but not a gap: 66 of the 125 harvested macros carried no concept segment and
    were board-varying by construction yet invisible. Both directions are now
    pinned, so a new bspgen macro whose segment is neither a concept nor an
    explicitly reasoned exclusion reddens.
    """
    segments = {s for name in vocabulary for s in name.split("_")}
    unaccounted = sorted(segments - magic.LEXICON
                         - set(magic.EXCLUDED_SEGMENTS))
    assert not unaccounted, (
        "harvested segments that are neither a LEXICON concept nor a reasoned "
        "exclusion — each is a place a board-varying literal can hide: "
        + ", ".join(unaccounted))


def test_the_two_sets_are_disjoint():
    overlap = sorted(magic.LEXICON & set(magic.EXCLUDED_SEGMENTS))
    assert not overlap, overlap


def test_a_stale_exclusion_reddens(vocabulary):
    """An exclusion that no longer names anything bspgen emits is dead weight.

    Same contract as a stale waiver: the set can only shrink by the generator
    changing, and it cannot carry an entry nothing justifies any more.
    """
    segments = {s for name in vocabulary for s in name.split("_")}
    dead = sorted(set(magic.EXCLUDED_SEGMENTS) - segments)
    assert not dead, (
        "excluded segments no generator emits any more: " + ", ".join(dead))


def test_every_exclusion_carries_a_reason():
    assert not magic.unreasoned_exclusions()
    mutated = dict(magic.EXCLUDED_SEGMENTS, GPIO="  ")
    assert magic.unreasoned_exclusions(mutated) == ("GPIO",)


# The escapes the widened lexicon closes, each written the way a developer
# writing a driver would write it, against the generated macro it should have
# used. Before the widening every one of these produced zero findings.
WIDENED_ESCAPES = (
    ("KB_ROWS", "7", "DUNEOS_KB_MATRIX_ROWS"),
    ("KB_COLS", "8", "DUNEOS_KB_MATRIX_COLS"),
    ("DISPLAY_X_OFFSET", "35", "DUNEOS_DISPLAY_COL_OFFSET"),
    ("UART_BAUD", "115200", "DUNEOS_UART0_BAUD"),
    ("BAT_CAPACITY_MAH", "1400", "DUNEOS_BATTERY_DESIGN_CAPACITY_MAH"),
    ("BAT_VOLTAGE_FULL", "4200", "DUNEOS_CHARGER_VOLTAGE_MV"),
    ("LCD_CS", "10", "DUNEOS_DISPLAY_CS_PIN"),
    ("LCD_DC", "11", "DUNEOS_DISPLAY_DC_PIN"),
    ("LCD_RST", "12", "DUNEOS_DISPLAY_RST_PIN"),
    ("UART_TX", "43", "DUNEOS_UART0_TX_PIN"),
    ("ETH_MDC", "23", "DUNEOS_ETH_MDC_PIN"),
    ("BL_GPIO", "38", "DUNEOS_DISPLAY_BL_PIN"),
    ("SD_FREQ_KHZ", "20000", "DUNEOS_SD_FREQ_KHZ"),
    ("FLASH_SIZE_MB", "8", "DUNEOS_FLASH_SIZE_MB"),
    ("USB_VID", "0x303A", "DUNEOS_USB_VID"),
    ("CHRG_PIN", "12", "DUNEOS_BATTERY_CHRG_GPIO"),
)


@pytest.mark.parametrize("macro,value,generated", WIDENED_ESCAPES)
def test_a_widened_escape_fires(macro, value, generated, vocabulary):
    path = "kernel/duneos_kernel/src/drivers/fixture.c"
    source = f"{BOARD_CONFIG_INCLUDE}#define {macro} {value}\n"
    findings = analyse_fixture({path: source}, vocabulary)
    assert [(f.macro, f.value) for f in findings] == [(macro, value)], (
        f"{macro} {value} still escapes: " + magic.render(findings))
    assert generated in vocabulary, f"{generated} is not a bspgen macro"


# ---------------------------------------------------------------------------
# The guard rule — a guard exempts only the quantity it names
# ---------------------------------------------------------------------------

def test_a_presence_flag_guard_exempts_nothing(vocabulary):
    """`#if DUNEOS_HAS_SD` is not a pin, so it cannot stand in for one.

    Injecting these two lines after vfs.c:411's live `#if DUNEOS_HAS_SD` block
    produced zero findings before this rule — and such blocks exist in vfs.c,
    st7789_hw.c, drv_uart.c and both drv_gpiochip_*.c.
    """
    path = "kernel/duneos_kernel/src/vfs.c"
    source = (f"{BOARD_CONFIG_INCLUDE}"
              "#if DUNEOS_HAS_SD\n"
              "#define SD_CS_PIN 10\n"
              "#define SD_FREQ_HZ 20000000\n"
              "#endif\n")
    findings = analyse_fixture({path: source}, vocabulary)
    assert sorted(f.macro for f in findings) == ["SD_CS_PIN", "SD_FREQ_HZ"], \
        magic.render(findings)


GUARD_PAIRS = (
    # (guard, literal name, exempt?) — the guard must repeat the quantity the
    # literal carries, name every generator-known subsystem the literal names,
    # and not be a presence flag. Every False row below was silent under the
    # intersection rule that shipped in round 2.
    ("DUNEOS_ENCODER_COUNTS_PER_DETENT", "DETENT_COUNTS", True),
    ("DUNEOS_DISPLAY_WIDTH", "PANEL_WIDTH", True),
    ("DUNEOS_DISPLAY_CS_PIN", "LCD_CS_PIN", True),
    ("DUNEOS_BTN_GPIO_COUNT", "BTN_COUNT", True),
    ("DUNEOS_HAS_SD", "SD_CS_PIN", False),
    ("DUNEOS_HAVE_DISPLAY", "LCD_WIDTH", False),
    ("DUNEOS_HAVE_ENCODER", "DETENT_COUNTS", False),
    ("DUNEOS_DISPLAY_WIDTH", "LCD_CS_PIN", False),
    # PIN was a universal exemption key: intersection non-empty exempted any
    # pin under any pin guard. The live macro first, the one the verifier named:
    # a presence flag whose name happens to contain the word PIN.
    ("DUNEOS_HAVE_RECOVERY_PIN", "RECOVERY_BTN_PIN", False),
    ("DUNEOS_HAVE_RECOVERY_PIN", "BOOT_SEL_PIN", False),
    ("DUNEOS_HAVE_RECOVERY_PIN", "LCD_CS_PIN", False),
    # Cross-pin: same quantity word, different quantity.
    ("DUNEOS_DISPLAY_RST_PIN", "LCD_CS_PIN", False),
    ("DUNEOS_DISPLAY_BL_PIN", "PANEL_MOSI_PIN", False),
    ("DUNEOS_UART1_TX_PIN", "UART1_RX_PIN", False),
    ("DUNEOS_SD_CD_PIN", "SD_CS_PIN", False),
    # Cross-subsystem: the same pin on another device. DUNEOS_DISPLAY_CS_PIN
    # exempts LCD_CS_PIN above, because LCD is a word no generator emits; SD is
    # a subsystem the generators do emit, so the guard must name it.
    ("DUNEOS_DISPLAY_CS_PIN", "SD_CS_PIN", False),
    ("DUNEOS_BTN_GPIO_COUNT", "LED_COUNT", False),
    # A literal whose only concept is the universal word cannot be exempted at
    # all: BOOT and SEL name nothing, so no guard can claim this quantity.
    ("DUNEOS_DISPLAY_CS_PIN", "BOOT_SEL_PIN", False),
)

# Blind spot (g), pinned as a tested fact rather than a sentence. These rows
# pass TODAY and that is a DECLARED LIMITATION, not desired behaviour: the
# literal names a different device, but with a word no generator emits, so
# `subsystems` is empty, clause 4 is trivially satisfied and the guard need only
# repeat the signal word. Closing (g) also rejects the PANEL_WIDTH row above,
# which criterion 6 requires the gate to accept, so the hole stays open and
# declared (SPEC criterion 20). If a generator ever emits TOUCH, LORA or IMU as
# a device word, the matching row flips to False on its own: boardgen now emits
# DUNEOS_IMU_* (M5CORE-01), so the IMU row is False and IMU_HOST is a finding.
BLIND_SPOT_G_PAIRS = (
    ("DUNEOS_DISPLAY_RST_PIN", "TOUCH_RST_PIN", True),
    ("DUNEOS_UART1_TX_PIN", "LORA_TX_PIN", True),
    ("DUNEOS_SPI1_HOST", "IMU_HOST", False),
)

GUARD_PAIRS = GUARD_PAIRS + BLIND_SPOT_G_PAIRS


@pytest.mark.parametrize("guard,macro,exempt", GUARD_PAIRS)
def test_a_guard_exempts_only_its_own_quantity(guard, macro, exempt,
                                               vocabulary):
    path = "kernel/duneos_kernel/src/drivers/fixture.c"
    source = (f"{BOARD_CONFIG_INCLUDE}"
              f"#ifdef {guard}\n"
              f"#define {macro} {guard}\n"
              "#else\n"
              f"#define {macro} 7\n"
              "#endif\n")
    findings = [f for f in analyse_fixture({path: source}, vocabulary)
                if f.rule == magic.RULE_LITERAL]
    if exempt:
        assert not findings, magic.render(findings)
    else:
        assert [f.macro for f in findings] == [macro], magic.render(findings)


def test_the_presence_flag_bar_is_independent_of_the_other_clauses(vocabulary):
    """Clause 1 earns its place even where clauses 2-4 would pass.

    `DUNEOS_HAVE_DISPLAY_WIDTH` would carry every concept of `PANEL_WIDTH`,
    share the non-generic segment WIDTH, and name no subsystem the literal does
    not. Only the HAS/HAVE bar stops it, so removing either rule leaves a hole
    the other does not cover — which is why both of the verifier's options are
    implemented, not one.
    """
    path = "kernel/duneos_kernel/src/drivers/fixture.c"
    source = (f"{BOARD_CONFIG_INCLUDE}"
              "#ifdef DUNEOS_HAVE_DISPLAY_WIDTH\n"
              "#define PANEL_WIDTH DUNEOS_DISPLAY_WIDTH\n"
              "#else\n"
              "#define PANEL_WIDTH 240\n"
              "#endif\n")
    literals = [f for f in analyse_fixture({path: source}, vocabulary)
                if f.rule == magic.RULE_LITERAL]
    assert [f.macro for f in literals] == ["PANEL_WIDTH"], magic.render(literals)
    assert magic.is_presence_flag("DUNEOS_HAVE_DISPLAY_WIDTH")
    assert not magic.is_presence_flag("DUNEOS_DISPLAY_WIDTH")


# Every `#if`/`#ifdef`/`#ifndef`/`#elif` in the tracked tree whose condition
# mentions a `DUNEOS_` name. `live_guard_sites()` enumerates **75** of them: its
# regex carries no word boundary, so it also matches the `CONFIG_DUNEOS_DRV_*`
# Kconfig symbols, and 31 sites reach the injection sweep that way. That is
# extra coverage, not a defect — but it is not what the guard rule sees. The
# gate's own `_DUNEOS_NAME` (negative lookbehind) sees **44** directives over
# **26** distinct `DUNEOS_*` names. All three counts are floors, so a new
# guarded region is covered the day it lands.
LIVE_GUARD_FLOOR = 70
GENERATED_GUARD_FLOOR = 40
GENERATED_GUARD_NAME_FLOOR = 22
_COND_DIRECTIVE = re.compile(r"^[ \t]*#[ \t]*(if|ifdef|ifndef|elif)\b(.*)$")

# Two pin literals whose quantity no live guard names: MOSI and CS appear in no
# guarded region. Under the intersection rule, 9 of the 44 generated-macro
# guards swallowed both.
INJECTED = (("PANEL_MOSI_PIN", "35"), ("SD_CS_PIN", "10"))


def live_guard_sites():
    for path, text in sorted(index_sources().items()):
        body = magic.strip_noise(text)
        for lineno, line in enumerate(body.splitlines(), 1):
            match = _COND_DIRECTIVE.match(line)
            if match and re.search(r"DUNEOS_[A-Za-z0-9_]*", match.group(2)):
                yield path, lineno, line.strip()


@pytest.mark.parametrize("macro,value", INJECTED)
def test_no_live_guarded_region_swallows_an_injected_pin(macro, value,
                                                         vocabulary):
    """The round-2 defect, replayed over the real blobs rather than argued.

    A pin literal is written into every live guarded region of the tracked tree
    and each one must fire. This is the measurement that found PIN to be a
    universal exemption key, kept as a test so the next widening of LEXICON or
    of a guard clause cannot reopen it silently.
    """
    sites = list(live_guard_sites())
    assert len(sites) >= LIVE_GUARD_FLOOR, f"{len(sites)} guarded regions found"
    escapes = []
    for path, lineno, directive in sites:
        lines = index_sources()[path].splitlines()
        lines.insert(lineno, f"#define {macro} {value}")
        findings = analyse_fixture({path: "\n".join(lines) + "\n"}, vocabulary)
        if not [f for f in findings
                if f.rule == magic.RULE_LITERAL and f.macro == macro]:
            escapes.append(f"{path}:{lineno} {directive}")
    assert not escapes, (
        f"#define {macro} {value} is invisible inside these guarded regions:\n"
        + "\n".join(escapes))


def test_the_sweep_count_and_the_guard_count_are_what_the_comment_says():
    """Two different numbers, both pinned, because one comment claimed one.

    The comment above `LIVE_GUARD_FLOOR` used to read "44 directives over 19
    distinct names" while `live_guard_sites()` enumerated 75 and the guard rule
    saw 44 over 26. The sweep is wider than the rule — it also matches
    `CONFIG_DUNEOS_DRV_*` — and that is extra injection coverage, so what is
    wrong is the number, not the regex.
    """
    sites = list(live_guard_sites())
    assert len(sites) >= LIVE_GUARD_FLOOR, f"{len(sites)} sites enumerated"

    word_boundary = re.compile(r"(?<![A-Za-z0-9_])DUNEOS_[A-Za-z0-9_]*")
    generated, names = 0, set()
    for _path, _lineno, directive in sites:
        hits = word_boundary.findall(directive)
        if hits:
            generated += 1
            names.update(hits)
    assert generated >= GENERATED_GUARD_FLOOR, generated
    assert len(names) >= GENERATED_GUARD_NAME_FLOOR, sorted(names)
    assert generated < len(sites), (
        "every enumerated site names a DUNEOS_* macro at a word boundary, so "
        "the CONFIG_DUNEOS_DRV_* widening the comment describes is gone")


def test_neutering_the_guard_rule_adds_exactly_two_findings(monkeypatch,
                                                            vocabulary):
    """The checkable replacement for a claim that was false as written.

    Round 3 asserted that none of the live guarded directives contains a
    `#define`. Thirteen do — `hal_encoder.c:34,36`, `hal_encoder_fallback.c`,
    `vfs.h:14`, `vfs.c:22`, `drv_input.c`, `gpiochip_table.h` and both
    `drv_gpiochip_*.c` — and all thirteen are benign for a reason the structural
    claim never checked: a 0/1 value, an include guard, a non-constant `sizeof`,
    a function-like macro, or the accepted MAGIC-02 default. The conclusion the
    claim was reaching for is this experiment, which is measurable: with
    `guard_exempts()` disabled entirely, the whole tree gains exactly the two
    `DETENT_COUNTS 4` defaults MAGIC-02 shipped and nothing else. That is the
    evidence the four-clause conjunction exempts only what it must.
    """
    sources = index_sources()
    base = magic.analyse(sources, vocabulary).findings
    monkeypatch.setattr(magic, "guard_exempts", lambda stack, name: False)
    neutered = magic.analyse(sources, vocabulary).findings

    known = {f.key for f in base}
    added = [f for f in neutered if f.key not in known]
    assert len(added) == 2, magic.render(added)
    assert {f.macro for f in added} == {"DETENT_COUNTS"}
    assert {f.value for f in added} == {"4"}
    assert sorted(f.path for f in added) == sorted(MAGIC02_FIXED)


def test_the_shipped_guarded_forms_are_accepted_by_the_tightened_rule(report):
    """The two reference acceptances, re-asserted against the whole report.

    `hal_encoder.c:33-37` and `hal_encoder_fallback.c:19-23` are the forms
    MAGIC-02 shipped; a guard rule that rejected either would be wrong.
    """
    sources = magic.tracked_sources(REPO_ROOT)
    for path in MAGIC02_FIXED:
        assert "#ifdef DUNEOS_ENCODER_COUNTS_PER_DETENT" in sources[path]
        assert "#define DETENT_COUNTS 4" in sources[path]
    offenders = [f.render() for f in report.findings if f.path in MAGIC02_FIXED]
    assert not offenders, "\n".join(offenders)


# ---------------------------------------------------------------------------
# Constant expressions on the #define line
# ---------------------------------------------------------------------------

CONSTANT_VALUES = (
    ("38", "38"),
    ("38u", "38"),
    ("(38)", "38"),
    ("(32+6)", "(32+6)"),
    ("(32 + 6)", "(32 + 6)"),
    ("(0x20 | 0x06)", "(0x20 | 0x06)"),
    ("0", None),
    ("(1 << 0)", None),
    ("DUNEOS_DISPLAY_CS_PIN", None),
    ("deadbeef", None),
    ("", None),
)


@pytest.mark.parametrize("body,expected", CONSTANT_VALUES)
def test_constant_value_reads_the_define_body(body, expected):
    assert magic.constant_value(body) == expected


def test_a_parenthesised_sum_does_not_escape(vocabulary):
    path = "kernel/duneos_kernel/src/drivers/fixture.c"
    source = f"{BOARD_CONFIG_INCLUDE}#define BL_PIN (32+6)\n"
    findings = analyse_fixture({path: source}, vocabulary)
    assert [(f.macro, f.value) for f in findings] == [("BL_PIN", "(32+6)")], \
        magic.render(findings)


def test_a_function_like_macro_is_not_a_literal(vocabulary):
    path = "kernel/duneos_kernel/src/drivers/fixture.c"
    source = (f"{BOARD_CONFIG_INCLUDE}"
              "#define PIN_MASK(n) (1u << (n))\n"
              "#define CS_PIN_OF(a, b) ((a) + 7)\n")
    assert not analyse_fixture({path: source}, vocabulary)


# ---------------------------------------------------------------------------
# The suggestion is trustworthy or absent
# ---------------------------------------------------------------------------

def test_an_ambiguous_suggestion_is_withheld(vocabulary):
    """MV names three generated macros, so no macro is named — only board.yaml.

    The first cut guessed by raw segment overlap and told the reader to route
    ADC_FULL_SCALE_MV through DUNEOS_CHARGER_VOLTAGE_MV and DEFAULT_SPEED_HZ
    through DUNEOS_I2C0_FREQ_HZ, neither of which is the right macro.
    """
    path = "kernel/duneos_kernel/src/drivers/fixture.c"
    for macro, value in (("ADC_FULL_SCALE_MV", "3100"),
                         ("DEFAULT_SPEED_HZ", "1000000")):
        rendered = magic.render(analyse_fixture(
            {path: f"{BOARD_CONFIG_INCLUDE}#define {macro} {value}\n"},
            vocabulary))
        assert "board.yaml" in rendered
        assert "route it through" not in rendered, rendered


def test_an_unambiguous_suggestion_is_given(vocabulary):
    assert magic._generated_match("PANEL_HEIGHT", vocabulary) == \
        "DUNEOS_DISPLAY_HEIGHT"
