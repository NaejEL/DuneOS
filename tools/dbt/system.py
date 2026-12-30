"""
dbt system — image recipe orchestration (Phase 25).

A *profile* is a declarative image recipe living in profiles/<name>/profile.yaml.
It picks one board and lists which apps go to /bin/ (sysbin LittleFS image,
mounted at root "/") vs /sd/ (deploy-time copy), plus the contents of
/init.yaml and /sd/init.yaml.

The active profile is selected by `.duneos_profile` at repo root (gitignored,
like .duneos_board). `dbt system use <name>` writes that file; explicit
`--profile <name>` overrides for one command.

Schema (validated by `dbt system check`):

    name: cardputer-default            # informational, must match dir name
    board: m5stack-cardputer           # boards/<this> must exist
    description: "..."                 # one-line summary for `dbt system list`

    apps_flash:                        # apps staged into the sysbin image
      - usb_shell
      - kb_iomatrix

    init_flash:                        # /init.yaml content
      - { path: /bin/usb_shell.dap, restart: always }

    apps_sd:                           # apps deployed to /sd/apps/ or /sd/bin/
      - snake

    init_sd: []                        # /sd/init.yaml content (often empty)

    data_on_sd:                        # optional: apps_flash apps whose `data:` goes to
      - i2cscope                       # /sd/share/<app>/ instead of the sysbin image
"""

from __future__ import annotations

import sys
from pathlib import Path

from .builddir import kernel_build_dir
from .constants import DUNEOS_ROOT
from .capabilities import load_board_yaml, unavailable
from .capability_map import check_app, decode_perms, required_configs
from .manifest import (DataError, app_name_error, data_bytes, data_placement,
                       find_apps, load_manifest, resolve_data, validate_manifest)
from . import profile_groups, requires

try:
    import yaml as _yaml
except ImportError:
    sys.exit("ERROR: PyYAML required for `dbt system`. `pip install pyyaml`.")


PROFILES_DIR        = DUNEOS_ROOT / "profiles"
ACTIVE_PROFILE_FILE = DUNEOS_ROOT / ".duneos_profile"

REQUIRED_KEYS = {"name", "board"}
OPTIONAL_KEYS = {"description", "apps_flash", "init_flash", "apps_sd", "init_sd",
                 "data_on_sd"}


# ---------------------------------------------------------------------------
# Discovery
# ---------------------------------------------------------------------------

def list_profiles() -> list[Path]:
    """Return paths to every profiles/<name>/profile.yaml, sorted by name."""
    if not PROFILES_DIR.exists():
        return []
    return sorted(PROFILES_DIR.glob("*/profile.yaml"))


def active_profile_name() -> str | None:
    """Read .duneos_profile if present, return the name (or None)."""
    if ACTIVE_PROFILE_FILE.exists():
        name = ACTIVE_PROFILE_FILE.read_text().strip()
        if name:
            return name
    return None


def load_profile(name: str) -> dict:
    """Load profiles/<name>/profile.yaml. Validates required fields, returns dict."""
    p = PROFILES_DIR / name / "profile.yaml"
    if not p.exists():
        sys.exit(
            f"ERROR: profile '{name}' not found.\n"
            f"  Expected: {p}\n"
            f"  `dbt system list` to see available profiles."
        )
    cfg = _yaml.safe_load(p.read_text()) or {}
    missing = REQUIRED_KEYS - cfg.keys()
    if missing:
        sys.exit(f"ERROR: profile '{name}' missing required keys: {', '.join(sorted(missing))}")
    if cfg["name"] != name:
        print(f"  [warn] profile '{name}': field 'name' is '{cfg['name']}' "
              f"(directory name wins)", file=sys.stderr)
    for k in ("init_flash", "init_sd"):
        for entry in cfg.get(k) or []:
            if isinstance(entry, dict) and entry.get("restart") is False:
                entry["restart"] = "no"
    # Normalise list fields
    for k in ("apps_flash", "apps_sd", "data_on_sd"):
        cfg.setdefault(k, [])
        if not isinstance(cfg[k], list):
            sys.exit(f"ERROR: profile '{name}': '{k}' must be a list")
    for k in ("init_flash", "init_sd"):
        cfg.setdefault(k, [])
        if not isinstance(cfg[k], list):
            sys.exit(f"ERROR: profile '{name}': '{k}' must be a list")
    if "network" in cfg:
        from . import rambudget
        try:
            rambudget.network_decl({"name": name, "network": cfg["network"]})
        except ValueError as exc:
            sys.exit(f"ERROR: {exc}")
    return cfg


def resolve_profile(explicit: str | None) -> tuple[str, dict]:
    """Return (name, parsed_profile) using explicit > active > error."""
    name = explicit or active_profile_name()
    if not name:
        avail = [p.parent.name for p in list_profiles()]
        sys.exit(
            "ERROR: no active profile. Either:\n"
            "  - pass `--profile <name>`\n"
            "  - run `dbt system use <name>` to set .duneos_profile\n"
            f"  Available: {', '.join(avail) if avail else '(none — create profiles/<name>/profile.yaml)'}"
        )
    return name, load_profile(name)


def board_union_profile(board: str) -> dict:
    """A synthetic profile holding the union of every profile of `board`: building
    it compiles each app those profiles use exactly once (CI packs per board)."""
    flash: list[str] = []
    sd: list[str] = []
    for path in list_profiles():
        prof = load_profile(path.parent.name)
        if prof["board"] != board:
            continue
        flash += profile_groups.apps_flash(prof)
        sd += profile_groups.apps_sd(prof)
    if not flash and not sd:
        sys.exit(f"ERROR: no profile targets board '{board}'")
    return {"name": f"{board} (all profiles)", "board": board,
            "apps_flash": dedup(flash), "apps_sd": dedup(sd)}


# ---------------------------------------------------------------------------
# App discovery — map name → directory
# ---------------------------------------------------------------------------

def _app_map() -> dict[str, Path]:
    """Build name → app_dir from all apps in apps/system + apps/user."""
    out: dict[str, Path] = {}
    for app_dir, _is_bin in find_apps():
        try:
            m = load_manifest(app_dir)
        except SystemExit:
            continue
        name = m.get("name")
        if name:
            out[name] = app_dir
    return out


# ---------------------------------------------------------------------------
# check — validate profile against board + app perms
# ---------------------------------------------------------------------------

def _read_sdkconfig(board: str) -> list[str]:
    sdk = DUNEOS_ROOT / "boards" / board / "sdkconfig.board"
    if not sdk.exists():
        sys.exit(
            f"ERROR: boards/{board}/sdkconfig.board not found.\n"
            f"  Run `python tools/duneos-bspgen.py boards/{board}/board.yaml`."
        )
    return sdk.read_text().splitlines()


def _check_safe_init(profile_name: str, board: str, board_cfg: dict,
                     app_map: dict[str, Path]) -> int:
    """Errors in the /init.yaml.safe `dbt system flash` would stage. The shell
    need not be in apps_flash — staging adds it — but it must exist and be
    able to run on the board."""
    from .flashimg import (board_has_recovery_pin, no_transport_message,
                           safe_init_app)
    app = safe_init_app(board_cfg)
    if app is None:
        if board_has_recovery_pin(board_cfg):
            print("  ✗ " + no_transport_message(board).removeprefix("ERROR: "))
            return 1
        print(f"  · no /init.yaml.safe: board '{board}' has no recovery_pin "
              f"and no console transport")
        return 0
    if app not in app_map:
        print(f"  ✗ init.yaml.safe needs '{app}' for board '{board}', but no "
              f"manifest of that name exists in apps/")
        return 1
    m = load_manifest(app_map[app])
    why = unavailable(m.get("capabilities"), board_cfg,
                      m.get("optional_capabilities"))
    if why:
        print(f"  ✗ profile '{profile_name}': init.yaml.safe app '{app}' "
              f"cannot run on board '{board}': {why}")
        return 1
    print(f"  · /init.yaml.safe starts {app}")
    return 0


def _check_data(profile: dict, board_cfg: dict, app_map: dict[str, Path]) -> int:
    """Errors in the `data:` declarations of the profile's apps and in `data_on_sd`.
    Needs no built app."""
    from . import board_facts
    errors = 0
    for app in dedup(profile_groups.apps_flash(profile) + profile_groups.apps_sd(profile)):
        why = app_name_error(app)
        if why:
            print(f"  ✗ profile '{profile['name']}': {why}")
            errors += 1
        if app not in app_map:
            continue
        try:
            m = load_manifest(app_map[app])
            resolve_data(app_map[app], m)
        except DataError as exc:
            print(f"  ✗ {exc}")
            errors += 1
        except SystemExit:
            continue
    on_sd = profile.get("data_on_sd", [])
    if on_sd and not board_facts.has_sd(board_cfg.get("board", board_cfg)):
        print(f"  ✗ profile '{profile['name']}': data_on_sd needs an SD card, but board "
              f"'{profile['board']}' declares has_sd: false")
        errors += 1
    for app in on_sd:
        if app not in profile_groups.apps_flash(profile):
            print(f"  ✗ data_on_sd names '{app}', which is not in apps_flash "
                  f"(an apps_sd app's data is on the SD already)")
            errors += 1
    return errors


def recovery_path_error(profile: dict, board_cfg: dict | None = None) -> str | None:
    """BRICK-01: why this image would leave a board with no software way into
    ROM download mode, or None when it has one (or the hardware gives one).

    A TinyUSB board cannot be reset into download mode by esptool; the only
    software path is `reboot download` from the CDC shell, so the image must
    start that shell and stage the command. Called by `check_profile`,
    `system build` and `system flash` — a single copy of the rule.
    """
    from .capabilities import board_has_usb_cdc, board_owns_usb_with_tinyusb
    name = profile["name"]
    board = profile["board"]
    if board_cfg is None:
        board_cfg = load_board_yaml(DUNEOS_ROOT, board)
    if not board_owns_usb_with_tinyusb(board_cfg):
        return None
    head = (f"profile '{name}' on board '{board}' leaves no software path to ROM "
            f"download mode (a battery board cannot be power-cycled)")
    if not board_has_usb_cdc(board_cfg):
        return (f"{head}: the board runs TinyUSB without usb.cdc, so no shell can "
                f"run `reboot download` — enable usb.cdc in board.yaml")
    shell = next((e for e in profile.get("init_flash", [])
                  if e.get("path") == "/bin/usb_shell.dap"), None)
    if shell is None or shell.get("restart") != "always":
        return (f"{head}: init_flash must start /bin/usb_shell.dap with "
                f"`restart: always` so `reboot download` is reachable")
    if "reboot" not in profile_groups.apps_flash(profile):
        return (f"{head}: add `reboot` to apps_flash so `reboot download` "
                f"exists without an SD card")
    return None


SYSTEM_SHELLS = ("usb_shell", "uart_shell", "jtag_shell", "telnetd")


PROCESS_TOOLS = ("ps", "kill", "service")


def process_tools_error(profile: dict) -> str | None:
    """PROC-01: why this image has a shell but no way to list and stop apps, or
    None when it has the tools (or no shell to run them from)."""
    apps = profile_groups.apps_flash(profile)
    if not any(sh in apps for sh in SYSTEM_SHELLS):
        return None
    missing = [c for c in PROCESS_TOOLS if c not in apps]
    if not missing:
        return None
    return (f"profile '{profile['name']}' ships a shell but lacks the process "
            f"commands: add {', '.join(f'`{c}`' for c in missing)} to apps_flash")


def shell_interpreter_error(profile: dict, board_cfg: dict) -> str | None:
    """Why this image's shell would answer `sh: command not found`, or None.

    On a board with PSRAM the resident shell hands every line that needs more than a
    simple command (a `for`, a pipe) to /bin/sh (ADR 074), so an image that starts a
    shell without `sh` in apps_flash cannot run them."""
    from .capabilities import board_has_psram
    apps = profile_groups.apps_flash(profile)
    shell = next((s for s in SYSTEM_SHELLS if s in apps), None)
    if shell is None or "sh" in apps or not board_has_psram(board_cfg):
        return None
    return (f"profile '{profile['name']}' ships the shell '{shell}' on board "
            f"'{profile['board']}', which has PSRAM, so the shell hands a `for` or a "
            f"pipe to /bin/sh: add `sh` to apps_flash (the base group carries it)")


def _left_out(profile: dict, expansion, app: str) -> str:
    """Why a group member the profile expected is not in its list."""
    for lst in (expansion.flash, expansion.sd):
        group = lst.excluded.get(app)
        if group:
            return (f" (profile '{profile['name']}' leaves '{app}' out of "
                    f"group '{group}')")
    return ""


def check_profile(profile: dict) -> int:
    """Validate the profile. Returns 0 if all good, 1 on errors. Prints diagnostics."""
    name  = profile["name"]
    board = profile["board"]
    print(f"Profile '{name}' → board '{board}'")

    board_dir = DUNEOS_ROOT / "boards" / board
    if not board_dir.exists():
        print(f"  ✗ board directory missing: {board_dir}")
        return 1

    sdk_lines = _read_sdkconfig(board)
    board_cfg = load_board_yaml(DUNEOS_ROOT, board)
    app_map = _app_map()
    flash_apps = profile_groups.apps_flash(profile)
    sd_apps = profile_groups.apps_sd(profile)
    all_apps_in_profile = dedup(flash_apps + sd_apps)
    expansion = profile_groups.expand_profile(profile)

    errors   = 0   # hard errors (block build): missing apps, broken init refs
    warnings = 0   # soft mismatches: app over-grants perms, or kernel under-equips

    for key in ("apps_flash", "apps_sd"):
        for dup in duplicates(profile_groups.explicit_apps(profile, key)):
            print(f"  ⚠ '{dup}' is listed more than once in {key} — "
                  f"staged once; remove the repeat")
            warnings += 1

    for message in expansion.errors:
        print(f"  ✗ {message}")
        errors += 1
    profile_groups.report(profile)

    # Hard error: apps listed in profile that don't exist
    from_group = expansion.groups
    for a in all_apps_in_profile:
        if a in app_map:
            continue
        if a in from_group:
            print(f"  ✗ profile '{name}': group '{from_group[a]}' member '{a}' "
                  f"has no manifest in apps/")
        else:
            print(f"  ✗ app '{a}' listed in profile but no manifest found in apps/")
        errors += 1

    # Hard error: init_flash references must be in apps_flash; same for init_sd.
    for entry in profile.get("init_flash", []):
        path = entry.get("path", "")
        if path.startswith("/bin/") and path.endswith(".dap"):
            app = path[len("/bin/"):-len(".dap")]
            if app not in flash_apps:
                print(f"  ✗ init_flash references '{app}' but it's not in apps_flash"
                      + _left_out(profile, expansion, app))
                errors += 1
    for entry in profile.get("init_sd", []):
        path = entry.get("path", "")
        if path.startswith("/sd/") and path.endswith(".dap"):
            base = path.rsplit("/", 1)[-1][:-len(".dap")]
            if base not in sd_apps:
                print(f"  ✗ init_sd references '{base}' but it's not in apps_sd"
                      + _left_out(profile, expansion, base))
                errors += 1

    # Soft warning: app declares a permission whose kernel driver isn't enabled
    # on this board. Most apps over-grant permissions (`permissions: 255` is a
    # common "all bits set" pattern); the kernel just declines symbol lookup
    # for unauthorised exports. Useful diagnostic, not a build blocker.
    for app_name in all_apps_in_profile:
        if app_name not in app_map:
            continue
        try:
            m = load_manifest(app_map[app_name])
            validate_manifest(m)
        except SystemExit as e:
            print(f"  ✗ app '{app_name}': {e}")
            errors += 1
            continue
        why = unavailable(m.get("capabilities"), board_cfg,
                          m.get("optional_capabilities"))
        if why:
            print(f"  ✗ profile '{profile['name']}': app '{app_name}' cannot run "
                  f"on board '{board}': {why}")
            errors += 1
        mask = int(m.get("permissions", 0))
        problems = check_app(app_name, mask, sdk_lines)
        for prob in problems:
            print(f"  ⚠ {prob}")
            warnings += 1
        warnings += requires.warn_unmet(m, board, board_cfg)

    errors += _check_data(profile, board_cfg, app_map)

    errors += _check_safe_init(profile["name"], board, board_cfg, app_map)

    why = recovery_path_error(profile, board_cfg)
    if why:
        print(f"  ✗ {why}")
        errors += 1

    why = process_tools_error(profile)
    if why:
        print(f"  ✗ {why}")
        errors += 1

    why = shell_interpreter_error(profile, board_cfg)
    if why:
        print(f"  ✗ {why}")
        errors += 1

    n_flash = len(flash_apps)
    n_sd    = len(sd_apps)
    if errors == 0:
        suffix = f", {warnings} warning(s) — see above" if warnings else ""
        print(f"  ✓ profile OK ({n_flash} apps in /bin, {n_sd} on /sd){suffix}")
        return 0
    print(f"  {errors} error(s), {warnings} warning(s) — fix the errors before build")
    return 1


# ---------------------------------------------------------------------------
# build — buildall (only the apps in the profile)
# ---------------------------------------------------------------------------

def build_profile(profile: dict, plugin, arch, cpu, board_cfg, tc) -> int:
    """Compile every app listed in apps_flash + apps_sd. Returns 0/1."""
    from .builder import build_single, clean_single
    from .flashimg import safe_init_app
    app_map = _app_map()
    # The /init.yaml.safe shell is staged even when the profile omits it, so it
    # must be built with the rest or staging refuses it as unbuilt.
    safe_app = safe_init_app(board_cfg)
    profile_groups.report(profile)
    targets = dedup(profile_groups.apps_flash(profile)
                    + profile_groups.apps_sd(profile)
                    + ([safe_app] if safe_app else []))
    if not targets:
        print("  (profile lists no apps — nothing to build)")
        return 0

    n_ok, n_skip, n_fail = 0, 0, 0
    for name in targets:
        if name not in app_map:
            print(f"  ✗ app '{name}' missing — skipping")
            n_fail += 1
            continue
        rel = app_map[name].relative_to(DUNEOS_ROOT)
        print(f"{'='*60}\n  {rel}\n{'='*60}")
        result = build_single(app_map[name], plugin, arch, cpu, board_cfg, tc)
        if result.built:
            n_ok += 1
        elif result.skipped:
            n_skip += 1
        else:
            n_fail += 1
        print()
    print(f"  Build: {n_ok}/{len(targets)} OK"
          + (f"  {n_skip} SKIPPED" if n_skip else "")
          + (f"  {n_fail} FAILED" if n_fail else ""))
    return 0 if n_fail == 0 else 1


# ---------------------------------------------------------------------------
# flash — kernel + sysbin (with profile's apps_flash subset)
# ---------------------------------------------------------------------------

# ---------------------------------------------------------------------------
# Size accounting (Phase 25.3)
# ---------------------------------------------------------------------------

def parse_partition_sizes(board: str) -> dict[str, int]:
    """Parse boards/<board>/partitions.csv → {name: size_bytes}."""
    p = DUNEOS_ROOT / "boards" / board / "partitions.csv"
    out: dict[str, int] = {}
    if not p.exists():
        return out
    for line in p.read_text().splitlines():
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        cols = [c.strip() for c in s.split(",")]
        if len(cols) < 5:
            continue
        name, _typ, _sub, _off, size = cols[:5]
        value = parse_csv_int(size)
        if value is not None:
            out[name] = value
    return out


def copy_tree_to_card(stage: Path, sd) -> str | None:
    """Put every staged file on the card (a directory or a Target), replacing what
    is there. Returns None, or one line naming the file that stopped the push (a
    card that dropped off mid-copy is a DeployError, never a traceback). A file that
    merely failed to send is counted by the target and the push goes on."""
    from .sdtarget import DeployError, DirTarget, Target
    target = sd if isinstance(sd, Target) else DirTarget(Path(sd))
    for src in sorted(p for p in stage.rglob("*") if p.is_file()):
        try:
            target.put_file(src.relative_to(stage).as_posix(), src)
        except DeployError as exc:
            return str(exc)
    return None


def sweep_stale_data(stage: Path, sd, profile: dict, skip=()) -> list[str]:
    """After the staged tree is on the card: remove the data files the deploy manifest
    recorded for a profile app that the tree no longer carries. An app whose data this
    profile puts in the sysbin loses its SD copy, which would shadow the flash one
    (the SD is searched first). An app in `skip` (not deployed in this run) keeps its
    recorded files. Returns the paths removed."""
    from .sdtarget import DirTarget, Target
    target = sd if isinstance(sd, Target) else DirTarget(Path(sd))
    removed: list[str] = []
    apps = dedup(profile_groups.apps_flash(profile) + profile_groups.apps_sd(profile))
    for app in apps:
        if app in skip:
            continue
        keep = {p.relative_to(stage).as_posix()
                for p in (stage / "share" / app).rglob("*") if p.is_file()}
        removed += target.sweep_app(app, keep)
    return removed


def sweep_stale_programs(stage: Path, sd) -> list[str]:
    """After a deploy that sent everything: remove the programs an earlier deploy recorded
    in /sd/bin and /sd/apps that the staged tree no longer carries. The shell searches the
    card too, so a renamed command would keep answering under its old name. Returns the
    paths removed."""
    from .sdtarget import DirTarget, Target
    target = sd if isinstance(sd, Target) else DirTarget(Path(sd))
    return target.sweep_programs(
        {p.relative_to(stage).as_posix() for p in stage.glob("*/*.dap")})


def parse_csv_int(text: str) -> int | None:
    """A partitions.csv integer, or None. Hex, decimal, or ESP-IDF's 1M/256K.

    Shared so the offset and the size of one row cannot be read by two parsers
    that disagree on what they accept.
    """
    try:
        return int(text, 0)
    except ValueError:
        pass
    sz = text.strip().upper().rstrip("B")
    mult = 1
    if sz.endswith("K"):
        mult, sz = 1024, sz[:-1]
    elif sz.endswith("M"):
        mult, sz = 1024 * 1024, sz[:-1]
    try:
        return int(sz) * mult
    except ValueError:
        return None


def _app_entry(app_name: str):
    for app_dir, _ in find_apps():
        try:
            m = load_manifest(app_dir)
        except SystemExit:
            continue
        if m.get("name") == app_name:
            return app_dir, m
    return None


def app_elf_size(app_name: str) -> int:
    """Return size in bytes of an app's built ELF, or 0 if not built / not found."""
    entry = _app_entry(app_name)
    if entry is None:
        return 0
    elf = entry[0] / "build" / "app.elf"
    return elf.stat().st_size if elf.exists() else 0


# Free sysbin space the fit gate demands, as a share of the partition's blocks:
# the image is rewritten by `dbt system flash` and grows with every app, so a
# profile that packs with nothing to spare is one commit from not fitting.
SYSBIN_MARGIN_PERCENT = 10


def margin_blocks(total_blocks: int) -> int:
    return -(-total_blocks * SYSBIN_MARGIN_PERCENT // 100)


def check_sysbin_fit(staging_dir: Path, capacity: int, board: str | None = None,
                     profile_name: str = "") -> int:
    """Pack staging_dir as `dbt system flash` would and report block usage.
    Returns 0 when it fits (a warning when less than the margin stays free), 1 on overflow."""
    from .flashimg import _LFS_BLOCK_SIZE as block, no_fit_message, pack_usage
    usage = pack_usage(staging_dir, capacity)
    total = capacity // block
    if usage is None:
        if board:
            msg = no_fit_message(board, profile_name, staging_dir, capacity)
            print("  sysbin /  ✗ " + msg.removeprefix("ERROR: ").replace("\n", "\n            "))
        else:
            print(f"  sysbin /  ✗ OVERFLOW — the staged tree does not fit {total} "
                  f"blocks ({capacity // 1024} KiB)")
        return 1
    used, total = usage
    free, need = total - used, margin_blocks(total)
    print("  sysbin /  " + _bar(used * block, total * block)
          + f"  {used}/{total} blocks")
    if free < need:
        print(f"            ⚠ {free} block(s) free, below the {need}-block margin "
              f"({SYSBIN_MARGIN_PERCENT}% of {total}): the next app may not fit")
        return 0
    print(f"            {free} block(s) free, margin {need} "
          f"({SYSBIN_MARGIN_PERCENT}% of {total})")
    return 0


def check_profile_sysbin(profile: dict) -> int:
    """check_sysbin_fit over the tree `_stage` produces for the profile."""
    import contextlib
    import io
    import tempfile
    from . import flashimg
    capacity = parse_partition_sizes(profile["board"]).get("sysbin", 0)
    if capacity <= 0:
        print(f"  sysbin /  ✗ board '{profile['board']}' has no sysbin partition "
              f"in partitions.csv — run bspgen")
        return 1
    with tempfile.TemporaryDirectory() as td:
        staging = Path(td)
        log = io.StringIO()
        try:
            with contextlib.redirect_stdout(log):
                flashimg._stage(staging, profile["board"], profile)
        except SystemExit as exc:
            print(f"  sysbin /  ✗ staging failed: {exc}")
            return 1
        unbuilt = [line.strip() for line in log.getvalue().splitlines()
                   if "[skip]" in line]
        for line in unbuilt:
            print(f"  sysbin /  ✗ {line} — an unbuilt app is not in the size; "
                  f"build it (dbt system build --profile {profile['name']})")
        rc = check_sysbin_fit(staging, capacity, profile["board"], profile["name"])
        if rc:
            hint = flashimg.group_fit_hint(profile, staging)
            if hint:
                print(hint.replace("  group:     ", "            group "))
        return rc or (1 if unbuilt else 0)


def kernel_image_size(board: str) -> int:
    """Return the built kernel ELF/binary size in bytes (0 if missing)."""
    build = kernel_build_dir(board)
    for candidate in (build / "duneos.bin", build / "duneos.elf"):
        if candidate.exists():
            return candidate.stat().st_size
    return 0


def dedup(names: list[str]) -> list[str]:
    """Profile app lists are name lists; a repeat is a typo, not two payloads.
    Order preserved so listings stay in the author's order."""
    return list(dict.fromkeys(names))


def duplicates(names: list[str]) -> list[str]:
    seen, dup = set(), []
    for n in names:
        if n in seen and n not in dup:
            dup.append(n)
        seen.add(n)
    return dup


def compute_image_sizes(profile: dict) -> dict:
    """Aggregate the projected image size from a profile.

    Returns a dict with:
      flash_total:      sum of apps_flash ELF sizes (bytes)
      flash_max:       sysbin partition size (bytes, from partitions.csv)
      sd_total:         sum of apps_sd ELF sizes (informational)
      kernel_size:      built kernel image size (or 0 if not built)
      kernel_max:       factory partition size
      per_app_flash:    [(name, size), …] sorted desc — for detail listings
      per_app_sd:       [(name, size), …] sorted desc
    """
    parts = parse_partition_sizes(profile["board"])
    flash_apps = profile_groups.apps_flash(profile)
    sd_apps    = profile_groups.apps_sd(profile)

    per_app_flash = sorted(((n, app_elf_size(n)) for n in flash_apps),
                           key=lambda t: -t[1])
    per_app_sd    = sorted(((n, app_elf_size(n)) for n in sd_apps),
                           key=lambda t: -t[1])

    return {
        "flash_total":   sum(s for _, s in per_app_flash),
        "flash_max":     parts.get("sysbin", 0),
        "sd_total":      sum(s for _, s in per_app_sd),
        "kernel_size":   kernel_image_size(profile["board"]),
        "kernel_max":    parts.get("factory", 0),
        "per_app_flash": per_app_flash,
        "per_app_sd":    per_app_sd,
    }


def _fmt_kb(n: int) -> str:
    """Format byte count as 'NN.N KB' (matches kernel's klog convention)."""
    return f"{n/1024:6.1f} KB"


def _bar(used: int, total: int, width: int = 32) -> str:
    """Render a progress bar string `[████░░░] used/total KB (pp%)`."""
    if total <= 0:
        return _fmt_kb(used)
    frac = max(0.0, min(1.0, used / total))
    filled = int(frac * width)
    bar = "█" * filled + "░" * (width - filled)
    pct = int(frac * 100)
    return f"[{bar}] {_fmt_kb(used)} / {_fmt_kb(total)} ({pct}%)"


def data_sizes(profile: dict) -> list[tuple[str, int, str]]:
    """[(app, data bytes, placement)] for every profile app that ships `data:`."""
    app_map = _app_map()
    out = []
    for name in dedup(profile_groups.apps_flash(profile) + profile_groups.apps_sd(profile)):
        if name not in app_map:
            continue
        try:
            manifest = load_manifest(app_map[name])
            size = data_bytes(app_map[name], manifest)
        except (DataError, SystemExit):
            continue
        place = data_placement(profile, name)
        if size or manifest.get("data"):
            out.append((name, size, place))
    return out


def report_data_sizes(profile: dict) -> None:
    rows = data_sizes(profile)
    if not rows:
        return
    print()
    print("  data      per-app files under share/<app>/ (counted in the sysbin fit above "
          "when placed there)")
    for name, size, place in sorted(rows, key=lambda r: -r[1]):
        print(f"              {name:<24}  {_fmt_kb(size)}  -> {place}")


def report_sizes(profile: dict) -> int:
    """Print the size report for a profile. Returns non-zero if overflow detected."""
    info = compute_image_sizes(profile)
    name = profile["name"]
    print(f"Image size — profile '{name}' (board: {profile['board']})\n")
    profile_groups.report(profile)

    over = 0

    # Kernel (factory partition)
    print("  Kernel    " + _bar(info["kernel_size"], info["kernel_max"]))
    if info["kernel_size"] == 0:
        print("            [hint] kernel not built — `dbt flash kernel --build-only`")
    elif info["kernel_max"] and info["kernel_size"] > info["kernel_max"]:
        print("            ✗ OVERFLOW — kernel binary exceeds factory partition")
        over += 1

    # Sysbin (apps_flash)
    print()
    over += check_profile_sysbin(profile)
    if info["per_app_flash"]:
        print("            top apps:")
        for n, s in info["per_app_flash"][:5]:
            print(f"              {n:<24}  {_fmt_kb(s)}")

    report_data_sizes(profile)

    # SD (informational only — depends on the actual SD card)
    print()
    print(f"  /sd       {_fmt_kb(info['sd_total'])} total ({len(info['per_app_sd'])} apps, informational)")
    if info["per_app_sd"]:
        for n, s in info["per_app_sd"][:5]:
            print(f"              {n:<24}  {_fmt_kb(s)}")

    from . import rambudget
    over += rambudget.check_profile(profile)

    return over


# ---------------------------------------------------------------------------
# Diff (Phase 25.3)
# ---------------------------------------------------------------------------

def report_diff(active: dict, other: dict) -> None:
    """Print a unified-diff-style listing of two profiles' apps lists + init."""
    print(f"Diff: '{active['name']}' (active)  vs  '{other['name']}'\n")

    if active["board"] != other["board"]:
        print(f"  ⚠ different boards: {active['board']}  vs  {other['board']}\n")

    for key in ("apps_flash", "apps_sd"):
        a = set(profile_groups.apps_flash(active) if key == "apps_flash"
                else profile_groups.apps_sd(active))
        b = set(profile_groups.apps_flash(other) if key == "apps_flash"
                else profile_groups.apps_sd(other))
        only_a = sorted(a - b)
        only_b = sorted(b - a)
        if only_a or only_b:
            print(f"  {key}:")
            for n in only_a:
                print(f"    - {n}    (in {active['name']} only)")
            for n in only_b:
                print(f"    + {n}    (in {other['name']} only)")
        else:
            print(f"  {key}: identical ({len(a)} apps)")

    for key in ("init_flash", "init_sd"):
        # Normalise to (path, restart) tuples for set comparison
        a = {(e.get("path",""), restart_text(e.get("restart",""))) for e in active.get(key, [])}
        b = {(e.get("path",""), restart_text(e.get("restart",""))) for e in other.get(key, [])}
        if a != b:
            print(f"  {key}:")
            for p, r in sorted(a - b):
                print(f"    - {p}  restart: {r}    (in {active['name']} only)")
            for p, r in sorted(b - a):
                print(f"    + {p}  restart: {r}    (in {other['name']} only)")
        else:
            print(f"  {key}: identical ({len(a)} entries)")


def restart_text(value) -> str:
    """The `restart:` text to write for a profile value. YAML 1.1 reads an
    unquoted `no` as False, and `str(False)` is not a policy init.c knows."""
    return "no" if value is False else str(value)


def init_service_lines(entries: list[dict], with_after: bool = True) -> list[str]:
    """The `  - path:` items of an init.yaml `services:` list."""
    lines: list[str] = []
    for entry in entries:
        lines.append(f"  - path: {entry.get('path', '')}")
        lines.append(f"    restart: {restart_text(entry.get('restart', 'no'))}")
        after = entry.get("after")
        if with_after and after:
            lines.append(f"    after: {after}")
    return lines


def write_flash_init_yaml(profile: dict, out: Path) -> None:
    """Render profile['init_flash'] to a YAML file readable by init.c parser."""
    lines = ["# DuneOS /init.yaml — generated by `dbt system flash` from",
             f"# profile '{profile['name']}' (board: {profile['board']}).",
             "# Do not hand-edit — re-run dbt system flash after editing the profile.",
             "services:"]
    lines += init_service_lines(profile.get("init_flash", []), with_after=False)
    out.write_text("\n".join(lines) + "\n")
