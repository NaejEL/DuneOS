"""
Capability resolver — maps app-declared capabilities to concrete source files.

An app declares its capabilities in duneos.yaml:

    capabilities:
      - display

dbt looks up the capability in CAPABILITY_MAP, queries the active board's
board.yaml for the chip variant, and substitutes the chip name into the
template source paths.

For "display":
  - capability_map["display"] points at board.yaml's display.driver
  - sources template expands to:
      $SDK/display/libdisp.c        — chip-agnostic dispatch layer
      $SDK/display/lib{driver}.c    — chip-specific backend (libst7789.c, …)

This keeps app manifests portable: they declare INTENT ("I need a display"),
the build system resolves IMPLEMENTATION at compile time based on the
active board. Moving an app from a CardPuter (ST7789) to a board with an
ILI9341 requires zero edit to the app's manifest — the board's yaml does
the work.

ADR 014 documents this design. Extending the system to a new capability =
adding one entry to CAPABILITY_MAP and shipping the corresponding
$SDK/<capability>/lib*.c files.
"""

from __future__ import annotations

import sys
from pathlib import Path


CapabilitySpec = dict
"""
Each capability is described by a dict with these keys:

  board_key: list[str]   (optional — omit for marker-only capabilities)
      Path into board.yaml to find the chip/driver name.
      e.g. ["display", "driver"] reads board_cfg["display"]["driver"].
      When absent (or empty), the capability acts as a pure marker:
      no driver dispatch happens, no sources are pulled. Used by
      Phase 24.8 to gate <duneos/board.h> emission in boardgen.py
      for capabilities that don't need a chip-specific backend
      (today: "input" — the daemons ARE the implementation).

  sources: list[str]
      Source path templates relative to the repo root. Tokens:
        {sdk}     — replaced by str(DUNEOS_ROOT/"sdk")
        {driver}  — replaced by the board.yaml driver value
      May be empty for marker-only capabilities.

  driver_units: dict[str, list[str]]   (optional)
      Shared pure units (ADR 043, lib/<name>/) compiled into the app when the
      board's driver value is a key here. Templates take {root}, the repo root.

  kernel_served: set[str]   (optional)
      Driver values that the kernel already serves directly (no userspace
      lib exists for them). When the board declares such a driver,
      resolve() raises CapabilityNotApplicable so the caller can skip
      building this app instead of failing — typical for daemons that are
      only relevant on boards whose chip needs userspace dispatch.

  board_check: callable(board_cfg) -> bool   (optional)
      For a transport the board either has or has not, with no chip to
      dispatch on. False makes the capability missing, exactly like an absent
      board_key; no sources are pulled either way. `requires` names the
      board.yaml fact in the error message.

  description: str
      One-line human-readable, shown in error messages.
"""


class CapabilityNotApplicable(Exception):
    """Raised when a capability is technically declared by the active board
    but is served by the kernel (no userspace backend file exists). The caller
    (typically dbt builder) should treat this as a benign skip rather than a
    build failure.
    """


class CapabilityMissing(CapabilityNotApplicable):
    """Raised when the active board simply does not have the hardware required
    by a capability (e.g. no battery section for 'battery'). Extends
    CapabilityNotApplicable so builder.py's existing except clause skips it.
    """


def _nested_get(d: dict, keys: list[str]):
    """Walk a nested dict via key list. Returns None if any link is missing."""
    cur = d
    for k in keys:
        if not isinstance(cur, dict):
            return None
        cur = cur.get(k)
    return cur


def board_get(board_cfg: dict, keys: list[str]):
    """A board.yaml value, top-level first, then under `board:`.

    The toolchain plugin hands over the whole YAML, whose sections sit under
    `board:`; synthetic configs in tests often put them at the top level.
    """
    v = _nested_get(board_cfg, keys)
    if v is not None:
        return v
    return _nested_get(board_cfg.get("board", {}), keys)


def board_has_usb_cdc(board_cfg: dict) -> bool:
    """drv_usb_cdc creates /dev/ttyGS0 only when the board enables CDC."""
    return bool(board_get(board_cfg, ["usb", "cdc", "enabled"]))


def board_has_ir_rx(board_cfg: dict) -> bool:
    """/dev/lirc0 reads only on a board whose ir: declares rx_pin (pin 0 counts)."""
    return board_get(board_cfg, ["ir", "rx_pin"]) is not None


def board_has_ir_tx(board_cfg: dict) -> bool:
    """/dev/lirc0 writes only on a board whose ir: declares tx_pin."""
    return board_get(board_cfg, ["ir", "tx_pin"]) is not None


def board_has_ledstrip(board_cfg: dict) -> bool:
    """/dev/ledstrip0 exists only on a board whose leds: lists a ws2812 or sk6812 entry."""
    leds = board_get(board_cfg, ["leds"])
    return isinstance(leds, list) and any(
        isinstance(led, dict) and led.get("type") in ("ws2812", "sk6812") for led in leds)


def board_has_companion(board_cfg: dict) -> bool:
    """`companion` talks to /dev/companion<N>, which exists only for a board that declares one."""
    from . import board_facts
    return board_facts.has_companions(board_cfg)


def board_usb_mode(board_cfg: dict) -> str:
    """usb.mode, lowercased; "" when the board declares none. `device` is the
    legacy spelling of `otg` and is returned as written."""
    return str(board_get(board_cfg, ["usb", "mode"]) or "").lower()


def board_owns_usb_with_tinyusb(board_cfg: dict) -> bool:
    """TinyUSB owns the PHY, so esptool cannot reset the chip into ROM download
    mode in hardware (BRICK-01)."""
    return board_usb_mode(board_cfg) in ("otg", "device")


def board_console(board_cfg: dict) -> str:
    """The ESP-IDF console bspgen selects — the same rule as duneos-bspgen.py.

    usb.mode: jtag forces usb_jtag; with TinyUSB owning the PHY (otg/device)
    the default is none; otherwise it is uart.
    """
    usb = board_get(board_cfg, ["usb"])
    mode = str(usb.get("mode", "") if isinstance(usb, dict) else "").lower()
    explicit = board_get(board_cfg, ["console"])
    if mode == "jtag":
        return "usb_jtag"
    if mode in ("otg", "device"):
        return str(explicit or "none").lower()
    return str(explicit or "uart").lower()


def board_has_usb_serial_jtag(board_cfg: dict) -> bool:
    """The ESP-IDF entry (platform.c) installs the USB-Serial-JTAG driver and VFS (/dev/usbserjtag)
    only under CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG, i.e. console usb_jtag. A board whose one
    connector is shared with TinyUSB (`usb.otg_port`) has it too, in mode B: the kernel installs
    the driver there (drv_usb.c) and the shell uses the secondary console."""
    return (board_console(board_cfg) == "usb_jtag"
            or bool(board_get(board_cfg, ["usb", "otg_port"])))


def board_declares_uart_console(board_cfg: dict) -> bool:
    """Only an explicit `console: uart` says the UART is the operator's wire;
    the implicit default also covers boards where UART0 has no header."""
    explicit = board_get(board_cfg, ["console"])
    return isinstance(explicit, str) and explicit.lower() == "uart"


def board_has_psram(board_cfg: dict) -> bool:
    """`psram_size_mb` above zero: the fact the shell build and `sh` (ADR 074) follow."""
    return int(board_get(board_cfg, ["psram_size_mb"]) or 0) > 0


def board_has_i2c(board_cfg: dict) -> bool:
    """/dev/i2c-<N> exists only for a board that declares an `i2c:` bus."""
    return bool(board_get(board_cfg, ["i2c"]))


def board_has_power_supply(board_cfg: dict) -> bool:
    """/sys/class/power_supply/battery is served (by the kernel or by battery_daemon)
    only for a board with a `battery:` section."""
    return bool(board_get(board_cfg, ["battery"]))


def board_has_input_events(board_cfg: dict) -> bool:
    """/dev/input/event0 exists only for a board with a keyboard matrix, buttons or an encoder."""
    return any(board_get(board_cfg, [key])
               for key in ("keyboard_matrix", "buttons", "encoder"))


def board_has_sd_card(board_cfg: dict) -> bool:
    """The kernel mounts /sd unless the board says `has_sd: false` (default true)."""
    declared = board_get(board_cfg, ["has_sd"])
    return True if declared is None else bool(declared)


def board_has_screen(board_cfg: dict) -> bool:
    """A board.yaml `display:` section: there is a panel whose frame `shot` can capture."""
    return bool(board_get(board_cfg, ["display"]))


def board_has_network(board_cfg: dict) -> bool:
    """Some link drives the kernel's network-interface layer: a WiFi radio (`wifi: true`, or the
    section a hosted radio declares) or a wired port (a non-empty `network:` list)."""
    return bool(board_get(board_cfg, ["wifi"])) or bool(board_get(board_cfg, ["network"]))


def board_has_wake_pin(board_cfg: dict) -> bool:
    """`power sleep` needs the button that wakes the board: board.yaml power.wake_pin (ADR 067)."""
    return board_get(board_cfg, ["power", "wake_pin"]) is not None


CAPABILITY_MAP: dict[str, CapabilitySpec] = {
    "display": {
        "board_key": ["display", "driver"],
        # libdisp.c is the chip-agnostic dispatcher; it forwards every call
        # to `duneos_disp_ops`, defined by the chip backend (libst7789.c,
        # libssd1306.c, …). Adding a new display chip = ship lib<chip>.c
        # exporting duneos_disp_ops, and the board.yaml's display.driver
        # field selects which one this app links against.
        "sources": [
            "{sdk}/display/libdisp.c",
            "{sdk}/display/lib{driver}.c",
        ],
        # ADR 043: a chip whose command layer is shared with the kernel names
        # the unit here; it is compiled into the app beside lib<driver>.c and
        # its include/ sibling reaches the compile line like any other source.
        "driver_units": {
            "st7789": ["{root}/lib/st7789/st7789_seq.c"],
        },
        "description": "Graphical display via chip-specific userspace backend",
    },
    "input": {
        # Marker-only: no driver dispatch, no SDK lib to pull. The daemon
        # (apps/system/kb_iomatrix.dap) IS the implementation; this
        # capability exists so boardgen.py can gate the kb pin defines in
        # <duneos/board.h> to apps that ask for them. Apps that only READ from /dev/input/event0 (g_shell,
        # …) get DUNEOS_INPUT_DEV unconditionally — declaring this
        # capability is for the producer side.
        "sources": [],
        "description": "Hardware input source (keyboard matrix) — producer side",
    },
    "battery": {
        "board_key": ["battery", "type"],
        # libbattery.c forwards every battery_open/_read/_close call through
        # `duneos_battery_ops`, defined by the chip backend (libbq27220.c,
        # libmax17043.c, libip5306.c, …). Adding a new gauge chip = ship
        # sdk/sensor/lib<chip>.c that exports duneos_battery_ops, and the
        # board.yaml's battery.type field selects which one is linked here.
        "sources": [
            "{sdk}/sensor/libbattery.c",
            "{sdk}/sensor/lib{driver}.c",
            # The gauge backends speak SMBus through one copy of the I2C_RDWR
            # message shapes instead of hand-building them.
            "{sdk}/i2c/smbus.c",
        ],
        # ADC voltage-divider batteries are served by the kernel directly
        # (/sys/class/power_supply via drv_battery_adc_simple.c) — there is no
        # userspace backend to pull in. Apps that declare `capabilities:
        # [battery]` and end up on such a board are skipped gracefully.
        "kernel_served": {"adc_simple"},
        "description": "Battery monitor — userspace backend for I2C/SPI gas gauges",
    },
    "charger": {
        "board_key": ["charger", "type"],
        # libcharger.c forwards charger_open/_read/_close through
        # `duneos_charger_ops`, defined by the chip backend (libbq25896.c, …).
        # Same shape as `battery` above, and deliberately a separate
        # capability: the gauge measures the cell, the charger decides when to
        # stop filling it, and an app that wants one rarely wants both.
        "sources": [
            "{sdk}/sensor/libcharger.c",
            "{sdk}/sensor/lib{driver}.c",
        ],
        "description": "Battery charger — userspace backend for I2C chargers",
    },
    "companion": {
        "board_check": board_has_companion,
        "requires": "board.yaml companions",
        "sources": [],
        "description": "A companion chip beside the main one: /dev/companion<N>, firmware update",
    },
    "psram": {
        "board_check": board_has_psram,
        "requires": "board.yaml psram_size_mb above 0",
        "sources": [],
        "description": "External PSRAM: the interpreter `sh` and the shell's hand-off to it (ADR 074)",
    },
    "i2c": {
        "board_check": board_has_i2c,
        "requires": "board.yaml i2c",
        "sources": [],
        "description": "An I2C bus node, /dev/i2c-<N>",
    },
    "power_supply": {
        "board_check": board_has_power_supply,
        "requires": "board.yaml battery",
        "sources": [],
        "description": "The /sys/class/power_supply/battery attributes, whoever serves them",
    },
    "input_events": {
        "board_check": board_has_input_events,
        "requires": "board.yaml keyboard_matrix, buttons or encoder",
        "sources": [],
        "description": "The input event node /dev/input/event0",
    },
    "sd_card": {
        "board_check": board_has_sd_card,
        "requires": "board.yaml has_sd not false",
        "sources": [],
        "description": "An SD card slot: /sd and /dev/sdctl",
    },
    "screen": {
        "board_check": board_has_screen,
        "requires": "board.yaml display",
        "sources": [],
        "description": "A display panel whose frame can be captured",
    },
    "wake_pin": {
        "board_check": board_has_wake_pin,
        "requires": "board.yaml power.wake_pin",
        "sources": [],
        "description": "A button that wakes the board from deep sleep (/dev/power, ADR 067)",
    },
    "usb_cdc": {
        "board_check": board_has_usb_cdc,
        "requires": "board.yaml usb.cdc.enabled",
        "sources": [],
        "description": "TinyUSB CDC-ACM serial port, /dev/ttyGS0",
    },
    "usb_serial_jtag": {
        "board_check": board_has_usb_serial_jtag,
        "requires": "board.yaml console: usb_jtag or usb.mode: jtag",
        "sources": [],
        "description": "USB-Serial-JTAG console, /dev/usbserjtag",
    },
    "radio": {
        # board.yaml names the section `lora:` for historical reasons; the
        # chip it declares is what selects sdk/radio/lib<chip>.c.
        "board_key": ["lora", "type"],
        "sources": [
            "{sdk}/radio/lib{driver}.c",
        ],
        "description": "Sub-GHz radio transceiver — userspace backend on a raw SPI bus",
    },
    "wifi": {
        # Marker: the radio is kernel-driven and wpa_supplicant owns it (ADR 044),
        # so nothing is linked — the token only makes a board without
        # `wifi: true` skip the app and lets `requires` check it.
        "board_key": ["wifi"],
        "sources": [],
        "description": "WiFi STA radio, driven through wpa_supplicant",
    },
    "net": {
        # Marker, link-agnostic: the board has any network interface (ADR 079), so an app that
        # needs a link (a network daemon) is skipped on a board with none. ifconfig does not
        # declare it: it loads everywhere and lists no interface there.
        "board_check": board_has_network,
        "requires": "board.yaml wifi: true or a network: list",
        "sources": [],
        "description": "A network interface: WiFi, Ethernet or another link behind the netdev layer",
    },
    "eth": {
        # Marker: the board declares a wired port (`network:`), kernel-driven.
        "board_key": ["network"],
        "sources": [],
        "description": "A wired Ethernet port (board.yaml network:)",
    },
    "ir": {
        # Marker, on the `wifi` precedent: /dev/lirc0 is kernel-driven, and an
        # app links the decoders it wants ($SDK/ir/ir_decode.c) itself.
        "board_key": ["ir"],
        "sources": [],
        "description": "Infrared node /dev/lirc0 (receiver, emitter or both)",
    },
    "ir_rx": {
        # Receive side of `ir`: a board whose ir: declares only tx_pin lacks it.
        "board_check": board_has_ir_rx,
        "requires": "board.yaml ir.rx_pin",
        "sources": [],
        "description": "Infrared receiver, LIRC mode2 samples read from /dev/lirc0",
    },
    "ir_tx": {
        # Transmit side of `ir`: keyed on ir.tx_pin.
        "board_check": board_has_ir_tx,
        "requires": "board.yaml ir.tx_pin",
        "sources": [],
        "description": "Infrared emitter, LIRC mode2 words written to /dev/lirc0",
    },
    "ledstrip": {
        # Marker: /dev/ledstrip<N> is kernel-driven; the app links the sdk/led
        # files it uses itself.
        "board_check": board_has_ledstrip,
        "requires": "board.yaml leds: with a ws2812 or sk6812 entry",
        "sources": [],
        "description": "Addressable LED strip node /dev/ledstrip0",
    },
    "nfc": {
        # board.yaml names the section `rfid:`; its chip selects
        # sdk/nfc/lib<chip>.c.
        "board_key": ["rfid", "type"],
        "sources": [
            "{sdk}/nfc/lib{driver}.c",
        ],
        "description": "NFC controller — userspace backend on a shared I2C bus",
    },
    "imu": {
        # imu.c is the generic <duneos/imu.h> (axis map, bias calibration), and
        # the chip backend (libmpu9250.c, ...) is selected by imu.type. The backend
        # speaks SMBus: the app lists $SDK/i2c/smbus.c itself.
        "board_key": ["imu", "type"],
        "sources": [
            "{sdk}/sensor/imu.c",
            "{sdk}/sensor/lib{driver}.c",
        ],
        "description": "Inertial sensor on a shared I2C bus",
    },
    "audio": {
        # Marker: playback is the kernel's /dev/dsp (ADR 049), so nothing is
        # linked. Keyed on the speaker's bus, so `requires: {audio: i2s}` is
        # checked and a board without a speaker skips the app.
        "board_key": ["audio", "speaker", "type"],
        "sources": [],
        "description": "PCM speaker output through /dev/dsp",
    },
}

# sdk/input/libinput.c is deliberately NOT resolved by a capability. "input"
# above is already taken, with producer-side meaning (the kb/btn pin defines the
# scanning daemons need), and a consumer capability reusing the name would hand
# those defines to every app that wants to read intents. More importantly, the
# vkbd must cost nothing in an app that does not want it (64 KiB shared exec
# pool), and that is only verifiable when each app lists what it links. Consumers
# therefore name $SDK/input/libinput.c and libinput_fd.c in their own `sources:`.


def _absence(cap: str, spec: CapabilitySpec,
             board_cfg: dict) -> CapabilityNotApplicable | None:
    """Why `cap` cannot be served on this board, or None when it can."""
    check = spec.get("board_check")
    if check is not None:
        if check(board_cfg):
            return None
        return CapabilityMissing(
            f"capability '{cap}' not available on this board "
            f"(needs {spec.get('requires', 'a board.yaml fact it lacks')})")
    if not spec.get("board_key"):
        return None
    driver = board_get(board_cfg, spec["board_key"])
    if not driver:
        return CapabilityMissing(
            f"capability '{cap}' not available on this board "
            f"(board.yaml missing {'.'.join(spec['board_key'])})")
    # A marker keyed on a whole section (`ir: {rx_pin: 1}`) yields a dict,
    # which names no driver and cannot be looked up in a set.
    if isinstance(driver, str) and driver in spec.get("kernel_served", set()):
        return CapabilityNotApplicable(
            f"capability '{cap}' is kernel-served on this board "
            f"(driver={driver}); no userspace backend to link")
    return None


def unavailable(capabilities: list[str] | None, board_cfg: dict,
                optional: list[str] | tuple[str, ...] | None = ()) -> str | None:
    """The reason an app with these capabilities cannot run on the board, or
    None. The same verdict resolve() turns into a build skip, without touching
    the filesystem — so `dbt system check` can refuse before anything builds."""
    optional = set(optional or ())
    for cap in capabilities or []:
        name = cap.strip()
        spec = CAPABILITY_MAP.get(name)
        if spec is None:
            return f"unknown capability '{cap}'"
        if name in optional:
            continue
        absent = _absence(name, spec, board_cfg)
        if absent is not None:
            return str(absent)
    return None


def load_board_yaml(root: Path, board: str) -> dict:
    """boards/<board>/board.yaml under `root`, parsed; exits when absent."""
    import yaml
    path = root / "boards" / board / "board.yaml"
    if not path.exists():
        sys.exit(f"ERROR: board '{board}' has no board.yaml ({path}).")
    return yaml.safe_load(path.read_text(encoding="utf-8")) or {}


def resolve(capabilities: list[str],
            board_cfg: dict,
            sdk_dir: Path,
            optional: list[str] | tuple[str, ...] = ()) -> list[Path]:
    """
    Translate an app's declared capabilities into concrete source file paths.

    On unknown capability or missing board.yaml field: prints a clear error
    and exits non-zero (per ADR 014 — build-time, not runtime, failure).

    Resolution is otherwise all-or-nothing: one absent capability raises, and
    builder.py turns that into a skip of the WHOLE app. That is right for an
    app that cannot work without the hardware, and wrong for one written to
    work with or without it — `battery_daemon` guards its charger code with
    `#ifdef DUNEOS_CHARGER_DRIVER` and a comment saying a missing charger must
    not cost the samples, yet declaring `charger` made the entire daemon
    disappear from the image on a gauge-only board. Silently: a SKIP line, no
    power_supply attributes, no indicator, no error.

    Hence `optional`: a capability listed there contributes its sources when
    the board has the hardware and is passed over when it does not, instead of
    taking the app down with it. It is per-app and not a property of the
    capability, because the same capability is genuinely mandatory for some
    apps — an app that only talks to the charger must still be skipped.

    Args:
        capabilities: list of capability names from app's duneos.yaml.
        board_cfg:    the parsed board.yaml dict (NB: nested under "board").
        sdk_dir:      absolute path to the repo's sdk/ directory.
        optional:     capability names that may be absent without failing.

    Returns: list of resolved source file paths (Path objects, absolute).
    """
    if not capabilities:
        return []
    optional = set(optional)
    unknown_optional = optional - set(c.strip() for c in capabilities)
    if unknown_optional:
        sys.exit(
            "ERROR: optional_capabilities names something the app does not "
            f"declare: {', '.join(sorted(unknown_optional))}\n"
            "  Every optional capability must also appear in capabilities:."
        )

    resolved: list[Path] = []
    for cap in capabilities:
        # Future: parse "display:secondary" → name="display", param="secondary"
        name = cap.strip()
        spec = CAPABILITY_MAP.get(name)
        if spec is None:
            sys.exit(
                f"ERROR: unknown capability '{cap}' in app manifest.\n"
                f"  Known capabilities: {', '.join(sorted(CAPABILITY_MAP))}\n"
                f"  See docs/adr/014-capability-resolution.md for how to add one."
            )

        absent = _absence(cap, spec, board_cfg)
        if absent is not None:
            if name in optional:
                continue        # the app is built without it, by its own request
            raise absent

        # Marker-only and board_check capabilities dispatch no chip-specific
        # source; the former only gate boardgen.py block emission.
        if not spec.get("board_key"):
            continue

        driver = board_get(board_cfg, spec["board_key"])
        for tmpl in spec["sources"]:
            path = Path(tmpl.format(sdk=str(sdk_dir), driver=driver))
            if not path.exists():
                sys.exit(
                    f"ERROR: capability '{cap}' wants source {path}\n"
                    f"  but the file does not exist. Either the board declares\n"
                    f"  an unsupported driver ('{driver}') or the SDK is missing\n"
                    f"  the matching lib{driver}.c — add it to {path.parent}/."
                )
            resolved.append(path)
        for tmpl in spec.get("driver_units", {}).get(str(driver), []):
            path = Path(tmpl.format(root=str(Path(sdk_dir).parent)))
            if not path.exists():
                sys.exit(f"ERROR: capability '{cap}' wants shared unit {path}\n"
                         f"  but the file does not exist.")
            resolved.append(path)

    return resolved
