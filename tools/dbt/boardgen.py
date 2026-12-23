"""
boardgen — generate per-app `_board.h` from the active board.yaml + the app's
declared capabilities.

The header lands in `<app_build_dir>/_board.h` and is exposed to the app via
`-I<app_build_dir>` plus the alias header `kernel/duneos_kernel/include/duneos/
board.h` which simply does `#include "_board.h"`. App code writes:

    #include <duneos/board.h>
    int fd = open(DUNEOS_DISPLAY_DEV, O_WRONLY);

Moving the chip to a different bus (e.g. exposing SPI3 as /dev/spidev2.0 once
Phase 24.6 lands) means `DUNEOS_DISPLAY_DEV` changes value at build time; the
app source and SDK libs (libdisp.c, libgfx.c, …) keep working untouched.

This is ADR 015 Pattern 2.
"""

from __future__ import annotations

from pathlib import Path

from . import board_facts
from .input_map import InputTopologyError, button_codes, button_pull_ups


def _flatten(board_cfg: dict) -> dict:
    """Return the board YAML's payload — either the top dict, or its `board:`
    sub-section if the file uses that nesting."""
    if "board" in board_cfg and isinstance(board_cfg["board"], dict):
        merged = {**board_cfg.get("board", {})}
        for k, v in board_cfg.items():
            if k != "board" and k not in merged:
                merged[k] = v
        return merged
    return board_cfg


def _display_block(board: dict, lines: list[str]) -> None:
    """Emit display-related defines for the app.

    Two paths:
      * PSRAM board → kernel /dev/fb0 (libgfx Tier B opens it directly).
        Emits DUNEOS_DISPLAY_DEV "/dev/fb0".
      * Non-PSRAM board with display on a raw SPI bus → userspace libst7789
        opens its /dev/spidev<B>.<C> node. Emits DUNEOS_DISPLAY_SPI_DEV (that
        path) plus the device pins (CS/DC/RST/BL), MADCTL,
        rotation, and CASET/RASET offsets needed by the userspace init
        sequence.
    """
    disp = board.get("display")
    if not isinstance(disp, dict):
        return
    psram = int(board.get("psram_size_mb", 0) or 0)
    lines.append("/* ----- display ----- */")
    if "driver" in disp:
        lines.append(f'#define DUNEOS_DISPLAY_DRIVER    "{disp["driver"]}"')
    if "width" in disp:
        lines.append(f"#define DUNEOS_DISPLAY_WIDTH     {int(disp['width'])}")
    if "height" in disp:
        lines.append(f"#define DUNEOS_DISPLAY_HEIGHT    {int(disp['height'])}")
    if board_facts.display_is_dsi(disp) and "invert" in disp:
        raise SystemExit("ERROR: display.invert is not accepted on a bus: mipi_dsi display")
    if "invert" in disp:
        board_facts.display_invert(disp)
    if psram > 0:
        lines.append('#define DUNEOS_DISPLAY_DEV       "/dev/fb0"')
    else:
        path = board_facts.spidev_path(board, "display")
        if path is not None:
            lines.append(f'#define DUNEOS_DISPLAY_SPI_DEV   "{path}"')
        for k in ("cs_pin", "dc_pin", "rst_pin"):
            if k in disp:
                lines.append(f"#define DUNEOS_DISPLAY_{k.upper()}     {int(disp[k])}")
        if "bl_pin" in disp:
            lines.append(f"#define DUNEOS_DISPLAY_BL_PIN     {board_facts.display_bl_pin(disp)}")
        if "freq_hz" in disp:
            lines.append(f"#define DUNEOS_DISPLAY_FREQ_HZ   {board_facts.display_freq_hz(disp)}")
        lines.append(f"#define DUNEOS_DISPLAY_ROTATION    {board_facts.display_rotation(disp)}")
        lines.append(f"#define DUNEOS_DISPLAY_MADCTL      {hex(board_facts.display_madctl(disp))}")
        lines.append(f"#define DUNEOS_DISPLAY_SWAP_XY     {board_facts.display_swap_xy(disp)}")
        lines.append(f"#define DUNEOS_DISPLAY_INVERT      {board_facts.display_invert(disp)}")
        lines.append(f"#define DUNEOS_DISPLAY_COL_OFFSET  {board_facts.display_col_offset(disp)}")
        lines.append(f"#define DUNEOS_DISPLAY_ROW_OFFSET  {board_facts.display_row_offset(disp)}")
    lines.append("")


def _input_dev_block(board: dict, lines: list[str]) -> None:
    """Emit only the /dev/input/event0 path — universally useful and cheap.
    Consumers (g_shell, any app reading events) just open this. Always
    emitted regardless of declared capabilities."""
    if board.get("keyboard_matrix") or board.get("buttons") or board.get("encoder"):
        lines.append("/* ----- input device path ----- */")
        lines.append('#define DUNEOS_INPUT_DEV         "/dev/input/event0"')
        lines.append("")


def _input_block(board: dict, lines: list[str]) -> None:
    """Emit the producer-side input defines for kb_iomatrix + btn_gpio daemons.

    Gated by `capabilities: [input]` in the app manifest — only the daemons
    that actually scan hardware need DUNEOS_KB_* + DUNEOS_BTN_GPIO_*. Apps
    that just consume events (g_shell …) don't declare `input` and won't
    see these defines, keeping their <duneos/board.h> small.

    Encoder pins stay in the kernel's board_config.h (the encoder backend
    lives in the kernel — see ADR 010 / Phase 24 hal_encoder).
    """
    kb   = board.get("keyboard_matrix")
    btns = board.get("buttons")
    if not (kb or btns):
        return

    lines.append("/* ----- input producer (kb_iomatrix/btn_gpio daemons) ----- */")

    if isinstance(kb, dict):
        lines.append("/* keyboard_matrix → apps/system/kb_iomatrix daemon */")
        row_pins = kb.get("row_select_pins", [])
        col_pins = kb.get("col_pins", [])
        # 74HC138-style: exactly 3 row select pins for 8 outputs (3-bit address).
        if len(row_pins) >= 3:
            lines.append(f"#define DUNEOS_KB_ROW_A0_PIN     {int(row_pins[0])}")
            lines.append(f"#define DUNEOS_KB_ROW_A1_PIN     {int(row_pins[1])}")
            lines.append(f"#define DUNEOS_KB_ROW_A2_PIN     {int(row_pins[2])}")
        lines.append(f"#define DUNEOS_KB_NUM_COLS       {len(col_pins)}")
        if col_pins:
            cols_init = "{ " + ", ".join(str(int(p)) for p in col_pins) + " }"
            lines.append(f"#define DUNEOS_KB_COL_PINS       {cols_init}")
        lines.append(f"#define DUNEOS_KB_MATRIX_ROWS    {int(kb.get('matrix_rows', 4))}")
        lines.append(f"#define DUNEOS_KB_MATRIX_COLS    {int(kb.get('matrix_cols', 14))}")

    if isinstance(btns, list) and btns:
        lines.append("/* buttons → apps/system/btn_gpio daemon */")
        lines.append(f"#define DUNEOS_BTN_GPIO_COUNT    {len(btns)}")
        pins_init  = "{ " + ", ".join(str(int(b["pin"])) for b in btns) + " }"
        # The daemon injects key codes, but the board declares intents: the code
        # is derived (INTENT_TO_KEY) so a button is described once. Emitted as
        # bare KEY_* identifiers for the preprocessor to substitute.
        codes_init = "{ " + ", ".join(button_codes(board)) + " }"
        lines.append(f"#define DUNEOS_BTN_GPIO_PINS     {pins_init}")
        lines.append(f"#define DUNEOS_BTN_GPIO_CODES    {codes_init}")
        try:
            pulls = button_pull_ups(board)
        except InputTopologyError as exc:
            raise SystemExit(f"ERROR: {exc}")
        # Only an input-only pad with an external pull-up asks for this; every
        # other board's header stays as it was.
        if not all(pulls):
            pulls_init = "{ " + ", ".join("1" if p else "0" for p in pulls) + " }"
            lines.append(f"#define DUNEOS_BTN_GPIO_PULLUP   {pulls_init}")

    lines.append("")


def _i2c_block(board: dict, lines: list[str]) -> None:
    i2c = board.get("i2c")
    if not i2c:
        return
    lines.append("/* ----- i2c ----- */")
    # board.yaml schema: i2c: [{id: 0, ...}, ...] OR i2c: {id: 0, ...}
    if isinstance(i2c, list):
        for bus in i2c:
            if isinstance(bus, dict) and "id" in bus:
                lines.append(f'#define DUNEOS_I2C{bus["id"]}_DEV         "/dev/i2c-{bus["id"]}"')
    elif isinstance(i2c, dict) and "id" in i2c:
        lines.append(f'#define DUNEOS_I2C{i2c["id"]}_DEV         "/dev/i2c-{i2c["id"]}"')
    # Convenience: alias I2C0 if a bus 0 exists (most common case).
    lines.append("")


# Battery chip types that the kernel serves directly as /sys/class/power_supply/battery
# (no userspace lib exists for them). Mirrored in capabilities.py
# CAPABILITY_MAP["battery"]["kernel_served"]. Keep both in sync.
KERNEL_SERVED_BATTERY = {"adc_simple"}


def _battery_block(board: dict, lines: list[str]) -> None:
    """Emit battery defines for the userspace battery_daemon + libbattery.

    Emitted for any I2C/SPI gauge chip declared in board.yaml `battery:`
    (bq27220, max17043, ip5306, …). ADC-backed batteries (CardPuter
    `adc_simple`) stay kernel-served through /sys/class/power_supply and need no
    userspace defines.

    Adding a new gauge chip = ship sdk/sensor/lib<chip>.c that exports
    `duneos_battery_ops`, declare it in board.yaml as
    `battery: {type: <chip>, i2c_id: N, gauge_addr: 0xNN}`, and the
    capability resolver pulls the right backend.
    """
    bat = board.get("battery")
    if not isinstance(bat, dict):
        return
    btype = bat.get("type")
    if not btype or btype in KERNEL_SERVED_BATTERY:
        return
    lines.append(f"/* ----- battery ({btype}, userspace daemon) ----- */")
    lines.append(f'#define DUNEOS_BATTERY_DRIVER        "{btype}"')
    lines.append(f'#define DUNEOS_BATTERY_I2C_DEV       "/dev/i2c-{int(bat.get("i2c_id", 0))}"')
    lines.append(f"#define DUNEOS_BATTERY_GAUGE_ADDR    {hex(int(bat.get('gauge_addr', 0x55)))}")
    # Optional: the pack's nominal capacity. A gauge that computes state of
    # charge from a design capacity it was never told is confidently wrong, and
    # the figure is a property of the cell soldered to the board, so it belongs
    # in board.yaml. Emitted only when declared — a backend guards on the macro
    # and does nothing without it, which is what keeps every other board's
    # behaviour unchanged.
    if bat.get("design_capacity_mah") is not None:
        cap = int(bat["design_capacity_mah"])
        if not 1 <= cap <= 32767:
            raise SystemExit(
                f"ERROR: battery.design_capacity_mah={cap} out of range; the "
                "gauge field is a signed 16-bit mAh value (1..32767)")
        lines.append(f"#define DUNEOS_BATTERY_DESIGN_CAPACITY_MAH  {cap}")
    # The current below which the gauge calls the charge finished. Must sit
    # above the charger's cutoff — see _check_taper_agrees_with_charger.
    if bat.get("taper_current_ma") is not None:
        taper = int(bat["taper_current_ma"])
        if not 1 <= taper <= 1000:
            raise SystemExit(
                f"ERROR: battery.taper_current_ma={taper} out of range; the "
                "gauge field accepts 1..1000 mA")
        lines.append(f"#define DUNEOS_BATTERY_TAPER_CURRENT_MA     {taper}")
    lines.append("")


def _companion_block(board: dict, lines: list[str]) -> None:
    """The companion chips the board declares (`companions:`), as facts for an app. Emitted
    only when there are some, so a board without one gets the header it always had."""
    entries = board_facts.companions(board)
    if not entries:
        return
    lines.append("/* ----- companion chips ----- */")
    lines.append("#define DUNEOS_HAS_COMPANIONS        1")
    lines.append(f"#define DUNEOS_COMPANION_COUNT       {len(entries)}")
    for i, c in enumerate(entries):
        lines.append(f'#define DUNEOS_COMPANION{i}_ID        "{c["id"]}"')
        lines.append(f'#define DUNEOS_COMPANION{i}_CHIP      "{c["chip"]}"')
        lines.append(f'#define DUNEOS_COMPANION{i}_BACKEND   "{c["update"]}"')
        lines.append(f'#define DUNEOS_COMPANION{i}_VERSION   "{c["version"]}"')
    lines.append("")


def _charger_block(board: dict, lines: list[str]) -> None:
    """Emit charger defines for libcharger + the chip backend.

    A charger left on its power-on defaults fills whatever cell is attached
    with whatever current the silicon guessed, and stops at whatever taper the
    silicon guessed. On the t-embed those defaults were a 3000 mAh assumption
    and a 256 mA cutoff against a 1300 mAh cell. All three numbers below are
    properties of the board, so they live in board.yaml.
    """
    chg = board.get("charger")
    if not isinstance(chg, dict):
        return
    ctype = chg.get("type")
    if not ctype:
        return

    lines.append(f"/* ----- charger ({ctype}) ----- */")
    lines.append(f'#define DUNEOS_CHARGER_DRIVER        "{ctype}"')
    lines.append(f'#define DUNEOS_CHARGER_I2C_DEV       "/dev/i2c-'
                 f'{int(chg.get("i2c_id", 0))}"')
    lines.append(f"#define DUNEOS_CHARGER_ADDR          "
                 f"{hex(int(chg.get('addr', 0x6B)))}")

    for key, macro, lo, hi, unit in (
        ("charge_voltage_mv",      "DUNEOS_CHARGER_VOLTAGE_MV",      3840, 4608, "mV"),
        ("charge_current_ma",      "DUNEOS_CHARGER_CURRENT_MA",        64, 8128, "mA"),
        ("termination_current_ma", "DUNEOS_CHARGER_TERM_CURRENT_MA",   64, 1024, "mA"),
    ):
        if chg.get(key) is None:
            continue
        v = int(chg[key])
        if not lo <= v <= hi:
            raise SystemExit(
                f"ERROR: charger.{key}={v} {unit} is outside the chip's "
                f"range {lo}..{hi} {unit}")
        lines.append(f"#define {macro:<28} {v}")
    lines.append("")


def _check_taper_agrees_with_charger(board: dict) -> None:
    """The gauge and the charger must agree on what "finished" means.

    The gauge declares charge termination only after seeing the current fall
    below its own taper threshold *while still charging* (SLUUBD4A 4.4.1: two
    40 s windows under Taper Current, with capacity still accumulating). If
    the charger cuts off ABOVE that threshold, the current jumps from the
    cutoff straight to zero, the crossing never happens, the gauge's FC flag
    never sets, and RemainingCapacity is never synced to FullChargeCapacity —
    so the indicator stops short of 100% forever on a battery the charger
    considers full. Measured on the t-embed: charger 256 mA, gauge 100 mA,
    stuck at 96%.

    Two numbers in two different chips, consistent only by agreement. So the
    agreement is checked here rather than left to whoever reads both
    datasheets next.
    """
    bat = board.get("battery") or {}
    chg = board.get("charger") or {}
    taper = bat.get("taper_current_ma")
    term  = chg.get("termination_current_ma")

    # The two absences are not symmetric. A board that declares neither is not
    # making a claim. A board that declares a charger cutoff and no gauge taper
    # leaves the gauge on its ROM default — 100 mA for the bq27220 — which is
    # below most useful cutoffs, and that is precisely the configuration that
    # produced the 96% ceiling. boardgen cannot know every gauge's default, so
    # it refuses the asymmetry rather than guess: once a charger states when it
    # stops, the gauge must state when it believes the charge is over.
    # Only when there is a USERSPACE GAUGE to disagree with. A board with no
    # battery section has nothing to keep consistent, and so does one whose
    # battery is kernel-served ADC (type: adc_simple) — that path emits no
    # taper register at all, so demanding one would force a number boardgen
    # then silently drops. Both over-reaches are caught by this guard's tests.
    gauge_type = bat.get("type")
    has_userspace_gauge = gauge_type and gauge_type not in KERNEL_SERVED_BATTERY
    if has_userspace_gauge and term is not None and taper is None:
        raise SystemExit(
            f"ERROR: charger.termination_current_ma={term} is declared but "
            "battery.taper_current_ma is not.\n"
            "  The gauge would keep its ROM default taper, and if that sits "
            "below the charger's cutoff\n"
            "  the current never crosses it while charging: the gauge never "
            "detects termination and\n"
            "  the reported charge stops short of 100%. Declare both, with "
            "the taper above the cutoff.")
    if taper is None or term is None:
        return
    if int(taper) <= int(term):
        raise SystemExit(
            f"ERROR: battery.taper_current_ma={taper} must be GREATER than "
            f"charger.termination_current_ma={term}.\n"
            f"  The charger stops at {term} mA, so the current never falls "
            f"below {taper} mA while charging;\n"
            f"  the gauge therefore never detects charge termination and the "
            f"reported charge stops short of 100%.")


RADIO_DEFAULT_XOSC_HZ = 26_000_000
RADIO_RF_SWITCH_BANDS = (315, 433, 868, 915)
# The kernel's sub-GHz capture node (drv_subghz_rx.c), present where the board
# wires the chip's GDO2 pin (ADR 071).
RADIO_CAPTURE_NODE = "/dev/lirc1"


def _radio_block(board: dict, lines: list[str]) -> None:
    """Emit the sub-GHz radio defines for sdk/radio/lib<chip>.c.

    The chip sits on a raw SPI bus the kernel exposes as /dev/spidev<B>.<C>
    and is driven entirely from userspace. The crystal and the antenna switch are
    board facts: the crystal sets the frequency-word maths, and the switch
    levels pick the matching network for a band.
    """
    radio = board.get("lora")
    if not isinstance(radio, dict) or not radio.get("type"):
        return
    rtype = radio["type"]
    lines.append(f"/* ----- radio ({rtype}, userspace) ----- */")
    lines.append(f'#define DUNEOS_RADIO_DRIVER          "{rtype}"')
    path = board_facts.spidev_path(board, "lora")
    if path is not None:
        lines.append(f'#define DUNEOS_RADIO_SPI_DEV         "{path}"')
    for key, macro in (("cs_pin", "CS_PIN"), ("gdo0_pin", "GDO0_PIN"),
                       ("gdo2_pin", "GDO2_PIN"), ("sw1_pin", "SW1_PIN"),
                       ("sw2_pin", "SW2_PIN")):
        if radio.get(key) is not None:
            lines.append(f"#define DUNEOS_RADIO_{macro:<16} {int(radio[key])}")
    if rtype == "cc1101" and radio.get("gdo2_pin") is not None:
        lines.append(f'#define DUNEOS_RADIO_RX_DEV     "{RADIO_CAPTURE_NODE}"')

    xosc = int(radio.get("xosc_hz", RADIO_DEFAULT_XOSC_HZ))
    if not 26_000_000 <= xosc <= 27_000_000:
        raise SystemExit(
            f"ERROR: lora.xosc_hz={xosc} is outside the CC1101's 26..27 MHz "
            "crystal range")
    lines.append(f"#define DUNEOS_RADIO_XOSC_HZ         {xosc}")

    rf = radio.get("rf_switch")
    if rf is None:
        lines.append("")
        return
    if not isinstance(rf, dict):
        raise SystemExit("ERROR: lora.rf_switch must map a band in MHz to "
                         "[sw1, sw2] levels, e.g. {433: [1, 1]}")
    for band, levels in rf.items():
        if band not in RADIO_RF_SWITCH_BANDS:
            raise SystemExit(
                f"ERROR: lora.rf_switch band {band!r} is not one of "
                f"{', '.join(str(b) for b in RADIO_RF_SWITCH_BANDS)}")
        if (not isinstance(levels, list) or len(levels) != 2
                or any(v not in (0, 1) or isinstance(v, bool) for v in levels)):
            raise SystemExit(
                f"ERROR: lora.rf_switch.{band} must be [sw1, sw2] with each "
                f"level 0 or 1, got {levels!r}")
    for band in RADIO_RF_SWITCH_BANDS:
        if band in rf:
            sw1, sw2 = rf[band]
            lines.append(f"#define DUNEOS_RADIO_RFSW_{band}_SW1    {sw1}")
            lines.append(f"#define DUNEOS_RADIO_RFSW_{band}_SW2    {sw2}")
    lines.append("")


def _nfc_block(board: dict, lines: list[str]) -> None:
    """Emit the NFC defines for sdk/nfc/lib<chip>.c.

    board.yaml names the section `rfid:`. The chip sits on a shared I2C bus
    the kernel exposes as /dev/i2c-N and is driven entirely from userspace;
    the IRQ pin is emitted for a later interrupt path and read by nothing yet.
    """
    rfid = board.get("rfid")
    if not isinstance(rfid, dict) or not rfid.get("type"):
        return
    rtype = rfid["type"]
    addr = rfid.get("addr")
    if isinstance(addr, bool) or not isinstance(addr, int) or not 0x08 <= addr <= 0x77:
        raise SystemExit(
            f"ERROR: rfid.addr={addr!r} is not a 7-bit I2C address in "
            "0x08..0x77")
    lines.append(f"/* ----- nfc ({rtype}, userspace) ----- */")
    lines.append(f'#define DUNEOS_NFC_DRIVER            "{rtype}"')
    lines.append(f'#define DUNEOS_NFC_I2C_DEV           "/dev/i2c-{int(rfid.get("i2c_id", 0))}"')
    lines.append(f"#define DUNEOS_NFC_ADDR              {addr:#04x}")
    for key, macro in (("irq_pin", "IRQ_PIN"), ("reset_pin", "RESET_PIN")):
        if rfid.get(key) is not None:
            lines.append(f"#define DUNEOS_NFC_{macro:<17} {int(rfid[key])}")
    lines.append("")


def _imu_block(board: dict, lines: list[str]) -> None:
    """The IMU's bus and address, for sdk/sensor/lib<type>.c, and the axis map when imu.axes is declared."""
    imu = board_facts.imu(board)
    if imu is None:
        return
    lines.append(f"/* ----- imu ({imu['type']}, userspace) ----- */")
    lines.append(f'#define DUNEOS_IMU_DRIVER            "{imu["type"]}"')
    lines.append(f'#define DUNEOS_IMU_I2C_DEV           "/dev/i2c-{imu["i2c_id"]}"')
    lines.append(f"#define DUNEOS_IMU_ADDR              {imu['addr']:#04x}")
    axes = board_facts.imu_axes(imu)
    if axes is not None:
        cells = ", ".join("{ %d, %d }" % cell for cell in axes.values())
        lines.append("#define DUNEOS_IMU_AXES_INIT         { %s }" % cells)
    lines.append("")


AUDIO_DSP_DEV = "/dev/dsp"


def _audio_block(board: dict, lines: list[str]) -> None:
    """Emit the playback node for an app on a board with a speaker.

    Playback is kernel-served (ADR 049): the pins stay in board_config.h and
    the app only needs the node. Rate, format and channels are negotiated at
    run time through the OSS ioctls, not compiled in.
    """
    audio = board.get("audio")
    spk = audio.get("speaker") if isinstance(audio, dict) else None
    if not isinstance(spk, dict) or not spk.get("type"):
        return
    lines.append(f"/* ----- audio ({spk['type']}, /dev/dsp) ----- */")
    lines.append(f'#define DUNEOS_AUDIO_DEV             "{AUDIO_DSP_DEV}"')
    lines.append("")


def _ir_block(board: dict, lines: list[str]) -> None:
    """The node the kernel registers when the board declares `ir:`."""
    if not isinstance(board.get("ir"), dict):
        return
    lines.append("/* ----- ir (kernel /dev/lirc0, LIRC mode2) ----- */")
    lines.append('#define DUNEOS_IR_DEV                "/dev/lirc0"')
    ir = board["ir"]
    lines.append(f"#define DUNEOS_IR_HAS_RX             {1 if 'rx_pin' in ir else 0}")
    lines.append(f"#define DUNEOS_IR_HAS_TX             {1 if 'tx_pin' in ir else 0}")
    lines.append("")


def _ledstrip_block(board: dict, lines: list[str]) -> None:
    """The node the kernel registers for the first addressable strip of `leds:`."""
    from .capabilities import board_get, board_has_ledstrip
    if not board_has_ledstrip(board):
        return
    lines.append("/* ----- ledstrip (kernel /dev/ledstrip0) ----- */")
    lines.append('#define DUNEOS_LEDSTRIP_DEV          "/dev/ledstrip0"')
    first = next(led for led in board_get(board, ["leds"])
                 if isinstance(led, dict) and led.get("type") in ("ws2812", "sk6812"))
    segments = first.get("segments") or []
    if segments:
        lines.append(f"#define DUNEOS_LEDSTRIP_SEGMENT_COUNT {len(segments)}")
        for seg in segments:
            tag = str(seg["name"]).upper()
            lines.append(f"#define DUNEOS_LEDSTRIP_SEG_{tag}_START {seg['start']}")
            lines.append(f"#define DUNEOS_LEDSTRIP_SEG_{tag}_LEN {seg['len']}")
            lines.append(f"#define DUNEOS_LEDSTRIP_SEG_{tag}_REVERSE {1 if seg.get('reverse') else 0}")
    lines.append("")


def _ledring_block(board: dict, lines: list[str]) -> None:
    """The strip that is a ring around the encoder (`ring:` of a `leds:` entry).

    Always on, not behind the ledstrip capability: the launcher and Settings apply
    the ring's policy without needing a strip on every board they run on, and a
    board with no ring gets no line at all.
    """
    leds = board.get("leds")
    if not isinstance(leds, list):
        return
    strips = [led for led in leds
              if isinstance(led, dict) and led.get("type") in ("ws2812", "sk6812")]
    for n, led in enumerate(strips):
        ring = led.get("ring")
        if not isinstance(ring, dict):
            continue
        lines.append("/* ----- ledring (kernel trigger on /dev/ledstrip%d) ----- */" % n)
        lines.append('#define DUNEOS_LEDRING_DEV           "/dev/ledstrip%d"' % n)
        lines.append("#define DUNEOS_LEDRING_SIZE          %d" % led.get("size", 1))
        lines.append("#define DUNEOS_LEDRING_OFFSET        %d" % ring.get("offset", 0))
        lines.append("#define DUNEOS_LEDRING_CCW           %d"
                     % (1 if ring.get("direction", "cw") == "ccw" else 0))
        lines.append("")
        return


def _storage_block(board: dict, lines: list[str]) -> None:
    has_sd = board_facts.has_sd(board)
    lines.append("/* ----- storage ----- */")
    lines.append(f"#define DUNEOS_HAS_SD            {1 if has_sd else 0}")
    lines.append('#define DUNEOS_FLASH_MOUNT       "/"')
    lines.append('#define DUNEOS_SD_MOUNT          "/sd"')
    lines.append("")
    lines.append("/* ----- memory ----- */")
    lines.append(f"#define DUNEOS_HAS_PSRAM         {1 if board_facts.has_psram(board) else 0}")
    lines.append("")


"""
Capability-gated blocks. An app that declares `capabilities: [X, Y, ...]`
in its duneos.yaml gets only the blocks listed here for X, Y, etc., plus
the always-on storage/INPUT_DEV/i2c paths. Apps without any `capabilities:`
field get every block emitted (legacy back-compat — keeps existing apps
building without manifest edits).
"""
CAPABILITY_TO_BLOCKS = {
    "display": (_display_block,),
    "input":   (_input_block,),
    "battery": (_battery_block,),
    "charger": (_charger_block,),
    "radio":   (_radio_block,),
    "nfc":     (_nfc_block,),
    "imu":     (_imu_block,),
    "audio":   (_audio_block,),
    "ir":      (_ir_block,),
    "ir_rx":   (_ir_block,),
    "ir_tx":   (_ir_block,),
    "ledstrip": (_ledstrip_block,),
}


def generate(board_cfg: dict, board_name: str, capabilities: list[str]) -> str:
    """Render the `_board.h` content for an app on `board_name`.

    Phase 24.8: apps that declare `capabilities:` in their manifest get a
    pruned header containing only the blocks they need. Apps without any
    capabilities get every block (legacy behavior, unchanged).
    """
    b = _flatten(board_cfg)
    lines: list[str] = [
        "/* DuneOS — auto-generated by dbt for app build. DO NOT EDIT. */",
        f"/* Board: {board_name} */",
        "",
        "#pragma once",
        "",
        f'#define DUNEOS_BOARD_NAME        "{board_name}"',
        "",
    ]
    # Always-on blocks: paths/identity that any app may legitimately need.
    _check_taper_agrees_with_charger(b)
    _storage_block(b, lines)
    _input_dev_block(b, lines)
    _i2c_block(b, lines)
    _companion_block(b, lines)
    _ledring_block(b, lines)

    # Capability-gated blocks.
    if capabilities:
        wanted = {fn for cap in capabilities
                     for fn in CAPABILITY_TO_BLOCKS.get(cap, ())}
    else:
        # Legacy: app declares no capabilities → emit everything.
        wanted = {fn for fns in CAPABILITY_TO_BLOCKS.values() for fn in fns}

    # Driven by CAPABILITY_TO_BLOCKS, not by a second hand-written list.
    # There used to be a literal tuple here, and it was already one entry
    # behind the map: adding "charger" to the map emitted nothing, silently,
    # because the loop still named three functions. A capability registered in
    # one place and forgotten in the other is the same half-finished pair this
    # repo keeps finding. Dict order is insertion order, so the emitted
    # sequence stays stable and reviewable.
    for fns in CAPABILITY_TO_BLOCKS.values():
        for fn in fns:
            if fn in wanted:
                fn(b, lines)

    return "\n".join(lines)


def write_to(build_dir: Path, board_cfg: dict, board_name: str,
             capabilities: list[str]) -> Path:
    build_dir.mkdir(parents=True, exist_ok=True)
    out = build_dir / "_board.h"
    # encoding="utf-8": the generated header carries non-ASCII glyphs (→) in
    # comments; Windows' default cp1252 codec can't encode them.
    out.write_text(generate(board_cfg, board_name, capabilities), encoding="utf-8")
    return out
