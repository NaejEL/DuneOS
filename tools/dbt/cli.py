"""
dbt — DuneBuild Tool
====================
Build tool for DuneOS applications.

Run without arguments → full-screen TUI (textual).

Direct CLI commands:
    dbt setup                   Wizard: board, port, toolchain
    dbt flash kernel            Build + flash the DuneOS kernel
    dbt system flash            Build + flash the sysbin image from a profile
    dbt flash sd <path>         Build all apps + deploy to SD card
    dbt build                   Build the app in the current directory
    dbt deploy <path>           Copy built app to SD card mount point
    dbt info                    Show ELF sections, symbols, relocations
    dbt new <name>              Create a new app from template
    dbt buildall [path]         Build all system apps (+ deploy if path given)
    dbt screenshot              Capture the board's screen as a PNG (--app NAME)
    dbt qemu                    Boot under QEMU and assert boot + .dap load
    dbt test                    Run the test gates (see docs/testing.md)
    dbt posix                   Regenerate the POSIX conformance page (--check, --probe, --record)
    dbt libc-layout             Compare the app libc and the kernel libc layouts (--probe)
    dbt port-inventory          List every port touchpoint (--check: gate the doc)
    dbt companion               build / list / update the firmware of a companion chip
    dbt clean / cleanall        Remove build artefacts
"""

import argparse
import sys
from pathlib import Path

from .constants import (APP_BUILD_DIR, APP_ELF_NAME, MANIFEST_YAML_FILE, DUNEOS_ROOT,
                        EXIT_SKIPPED, write_board_file)
from .manifest import load_manifest, find_apps, _is_bin_app
from .toolchain import get_board_plugin
from .builder import build_single, clean_single, run
from .elfinfo import section_footprint
from .deploy import deploy_single
from . import board_record, profile_groups, requires
from .sdtarget import DeployError, add_target_args, finish_target, open_target
from .setup import cmd_setup
from .board_reset import cmd_reboot
from . import shell as shell_cmds
from .screenshot import cmd_screenshot, DEFAULT_DELAY_S
from .kernel import cmd_flash_kernel
from .bspgen import cmd_bspgen
from .qemu import (cmd_qemu, DEFAULT_TIMEOUT_S as DEFAULT_QEMU_TIMEOUT_S,
                   PAYLOADS as QEMU_PAYLOADS)
from .img import cmd_img_convert, cmd_img_splash
from .irlibrary import cmd_ir_library_fetch
from .testing import cmd_test
from .release import cmd_release
from .libclayout import cmd_libc_layout
from .posix_inventory import cmd_posix


def _add_board_selection(parser) -> None:
    group = parser.add_mutually_exclusive_group()
    group.add_argument(
        "--port", help="Serial port of the board (overrides .duneos_port)")
    group.add_argument(
        "--usb", metavar="PATH",
        help="USB port the board is plugged into (for example 3-2): the one "
             "stable selector between two attached DuneOS boards")


def _add_shell_port_args(parser) -> None:
    _add_board_selection(parser)
    parser.add_argument(
        "--prompt-timeout", type=float, default=shell_cmds.DEFAULT_PROMPT_S,
        help="Seconds to wait for the shell prompt before sending "
             f"(default {shell_cmds.DEFAULT_PROMPT_S:g})")


def _add_no_reset_arg(parser) -> None:
    parser.add_argument(
        "--no-reset", action="store_true",
        help="Do not pulse EN (DTR/RTS) before the session on a USB-UART bridge board")


def _print_skipped(skip_list) -> None:
    if skip_list:
        print("\n  Skipped apps (not applicable to this board):")
        for p, reason in skip_list:
            print(f"    -  {p}: {reason}")


# ---------------------------------------------------------------------------
# App template
# ---------------------------------------------------------------------------

_APP_TEMPLATE_C = """\
#include <unistd.h>
#include <string.h>

/* DuneOS app entry point. The kernel calls this after loading the ELF. */
void app_main(void)
{{
    const char msg[] = "Hello from {name}!\\n";
    write(STDOUT_FILENO, msg, strlen(msg));

    extern void duneos_exit(int code);
    duneos_exit(0);
}}
"""

_APP_TEMPLATE_YAML = """\
name: {name}
version: "0.1.0"
required_abi_version: 1
permissions: 0
stack_size: 4096
"""


# ---------------------------------------------------------------------------
# Existing commands (unchanged)
# ---------------------------------------------------------------------------

def cmd_new(args) -> None:
    name    = args.name
    app_dir = Path(name)

    if app_dir.exists():
        sys.exit(f"ERROR: directory '{name}' already exists")

    app_dir.mkdir()
    (app_dir / f"{name}.c").write_text(_APP_TEMPLATE_C.format(name=name))
    (app_dir / MANIFEST_YAML_FILE).write_text(_APP_TEMPLATE_YAML.format(name=name))

    print(f"Created app '{name}' in ./{name}/")
    print(f"  {name}/{name}.c")
    print(f"  {name}/{MANIFEST_YAML_FILE}")
    print(f"\nBuild with:")
    print(f"  cd {name} && python {Path(__file__).parent.parent / 'dbt.py'} build")


def cmd_build(args) -> None:
    app_dir  = Path(".").resolve()
    plugin, arch, cpu, board_cfg = get_board_plugin()
    tc = plugin.find_compiler(arch, cpu)
    print(f"  [arch] {arch} / {cpu}")

    result = build_single(app_dir, plugin, arch, cpu, board_cfg, tc)
    if result.built:
        elf = app_dir / APP_BUILD_DIR / APP_ELF_NAME
        print(f"\nBuild OK → {elf}")
        print(f"Deploy:  python dbt.py deploy <sd_mount_point>")
        print(f"Inspect: python dbt.py info")
    elif result.skipped:
        print(f"\nSKIPPED — no app.elf produced: {result.reason}")
        sys.exit(EXIT_SKIPPED)
    else:
        sys.exit(1)


def cmd_info(args) -> None:
    app_dir  = Path(".").resolve()
    elf      = app_dir / APP_BUILD_DIR / APP_ELF_NAME
    if not elf.exists():
        sys.exit("ERROR: app.elf not found — run 'dbt build' first")

    manifest = load_manifest(app_dir)
    plugin, arch, cpu, board_cfg = get_board_plugin()
    tc = plugin.find_compiler(arch, cpu)

    print("=== Manifest ===")
    for k, v in manifest.items():
        print(f"  {k}: {v}")

    print("\n=== Memory footprint ===")
    re_out = run([str(tc["readelf"]), "-S", "--wide", str(elf)], capture=True)
    footprint = section_footprint(re_out)
    text_sz, data_sz = footprint["text"], footprint["data"]
    rodata_sz, bss_sz = footprint["rodata"], footprint["bss"]

    total_flash = text_sz + data_sz + rodata_sz
    total_ram   = data_sz + bss_sz
    print(f"  .text + .literal : {text_sz:>8} bytes  (IRAM/flash)")
    print(f"  .rodata          : {rodata_sz:>8} bytes  (flash)")
    print(f"  .data            : {data_sz:>8} bytes  (RAM, init from flash)")
    print(f"  .bss             : {bss_sz:>8} bytes  (RAM, zero-init)")
    print(f"  {'─'*37}")
    print(f"  Total flash      : {total_flash:>8} bytes")
    print(f"  Total RAM        : {total_ram:>8} bytes")
    print(f"  ELF file size    : {elf.stat().st_size:>8} bytes")

    print("\n=== Undefined symbols (kernel must export these) ===")
    nm_out = run([str(tc["nm"]), "-u", str(elf)], capture=True)
    for line in nm_out.splitlines():
        if line.strip():
            print(" ", line.strip())

    print("\n=== Relocations ===")
    run([str(tc["readelf"]), "-r", "--wide", str(elf)], capture=False)


def cmd_deploy(args) -> None:
    app_dir = Path(".").resolve()
    is_bin  = getattr(args, "bin", False) or _is_bin_app(app_dir)

    elf = app_dir / APP_BUILD_DIR / APP_ELF_NAME
    if not elf.exists():
        sys.exit("ERROR: app.elf not found — run 'dbt build' first")

    active = requires.active_board(DUNEOS_ROOT)
    if active:
        found = board_record.mismatches([(app_dir.name, app_dir)], active)
        if found:
            sys.exit(board_record.refusal(found, active,
                                          f"dbt build, from {app_dir}"))

    target = open_target(args, auto=True, must_exist=False)
    try:
        # Raw .elf debug copy stays inline; the normal path goes through
        # deploy_single so it ships the manifest's data: files too.
        if getattr(args, "elf", False):
            manifest = load_manifest(app_dir)
            subdir   = "bin" if is_bin else "apps"
            target.ensure_dir(subdir)
            rel = f"{subdir}/{manifest['name']}.elf"
            if target.put_file(rel, elf) != "failed":
                print(f"Deployed → {target.display(rel)}")
            ok = not target.failed
        else:
            ok = deploy_single(app_dir, target, is_bin)
        failed = finish_target(target)
    except DeployError as exc:
        sys.exit(f"ERROR: {exc}")
    if not ok or failed:
        sys.exit(1)


def cmd_clean(args) -> None:
    build_dir = Path(".") / APP_BUILD_DIR
    import shutil
    if build_dir.exists():
        shutil.rmtree(build_dir)
        print(f"Removed {build_dir}")
    else:
        print("Nothing to clean")


def cmd_buildall(args) -> None:
    target   = open_target(args, auto=False, must_exist=False)
    do_clean = getattr(args, "clean", False)

    apps = find_apps()
    if not apps:
        sys.exit("ERROR: no apps found under apps/system or apps/user")

    plugin, arch, cpu, board_cfg = get_board_plugin()
    tc = plugin.find_compiler(arch, cpu)
    print(f"Board: {arch} / {cpu}  |  {len(apps)} apps found\n")

    ok_list   = []
    skip_list = []
    fail_list = []

    for app_dir, is_bin in apps:
        rel = app_dir.relative_to(DUNEOS_ROOT)
        print(f"{'='*60}")
        print(f"  {rel}")
        print(f"{'='*60}")

        if do_clean:
            clean_single(app_dir)

        result = build_single(app_dir, plugin, arch, cpu, board_cfg, tc)
        if result.skipped:
            skip_list.append((rel, result.reason))
            print()
            continue
        if result.failed:
            fail_list.append(rel)
            print()
            continue

        if target:
            try:
                deployed = deploy_single(app_dir, target, is_bin)
            except DeployError as exc:
                sys.exit(f"ERROR: {exc}")
            if not deployed:
                fail_list.append(rel)
                print()
                continue

        ok_list.append(rel)
        print()

    total  = len(apps)
    n_ok   = len(ok_list)
    n_skip = len(skip_list)
    n_fail = len(fail_list)
    print(f"{'='*60}")
    print(f"  Results: {n_ok}/{total} OK"
          + (f"  {n_skip} SKIPPED" if n_skip else "")
          + (f"  {n_fail} FAILED" if n_fail else ""))
    _print_skipped(skip_list)
    if fail_list:
        print("\n  Failed apps:")
        for p in fail_list:
            print(f"    ✗  {p}")
    send_failed = False
    if target:
        try:
            send_failed = finish_target(target)
        except DeployError as exc:
            sys.exit(f"ERROR: {exc}")
        if ok_list:
            print(f"\n  Deployed {n_ok} app(s) to {target.describe()}")
    print(f"{'='*60}")

    if fail_list or send_failed:
        sys.exit(1)


def cmd_cleanall(args) -> None:
    apps = find_apps()
    if not apps:
        print("No apps found.")
        return
    for app_dir, _ in apps:
        clean_single(app_dir)
    print(f"Cleaned {len(apps)} app(s).")


# ---------------------------------------------------------------------------
# flash sd — build all + deploy to SD card
# ---------------------------------------------------------------------------

def cmd_flash_sd(args) -> None:
    """Build all system apps and deploy them to an SD card mount point."""
    target = open_target(args, auto=True)

    apps = find_apps()
    if not apps:
        sys.exit("ERROR: no apps found under apps/system or apps/user")

    plugin, arch, cpu, board_cfg = get_board_plugin()
    tc = plugin.find_compiler(arch, cpu)
    print(f"Building {len(apps)} apps for {arch}/{cpu}…\n")

    ok_list   = []
    skip_list = []
    fail_list = []

    for app_dir, is_bin in apps:
        rel = app_dir.relative_to(DUNEOS_ROOT)
        result = build_single(app_dir, plugin, arch, cpu, board_cfg, tc)
        if result.skipped:
            skip_list.append((rel, result.reason))
            continue
        if result.failed:
            fail_list.append(rel)
            continue
        try:
            deployed = deploy_single(app_dir, target, is_bin)
        except DeployError as exc:
            sys.exit(f"ERROR: {exc}")
        if not deployed:
            fail_list.append(rel)
            continue
        ok_list.append(rel)

    try:
        send_failed = finish_target(target)
    except DeployError as exc:
        sys.exit(f"ERROR: {exc}")
    print(f"\n{len(ok_list)}/{len(apps)} deployed to {target.describe()}"
          + (f"  {len(skip_list)} SKIPPED" if skip_list else "")
          + (f"  {len(fail_list)} FAILED" if fail_list else ""))
    _print_skipped(skip_list)
    if fail_list:
        for p in fail_list:
            print(f"  ✗  {p}")
    if fail_list or send_failed:
        sys.exit(1)


# ---------------------------------------------------------------------------
# Phase 25 — `dbt system <verb>` (image recipes)
# ---------------------------------------------------------------------------

def cmd_system_list(args) -> None:
    from .system import list_profiles, load_profile, active_profile_name
    active = active_profile_name()
    profiles = list_profiles()
    if not profiles:
        print("No profiles found. Create profiles/<name>/profile.yaml to get started.")
        return
    print(f"Profiles in {Path('profiles').as_posix()}/:")
    for p in profiles:
        name = p.parent.name
        try:
            cfg  = load_profile(name)
        except SystemExit as e:
            print(f"  ✗ {name:<30}  {e}")
            continue
        marker = "*" if active == name else " "
        desc   = cfg.get("description", "")
        board  = cfg.get("board", "?")
        print(f"  {marker} {name:<30}  board={board:<24}  {desc}")
    if active:
        print(f"\nActive profile: {active}  (`.duneos_profile`)")
    else:
        print("\nNo active profile set. Run `dbt system use <name>` or pass `--profile`.")


def cmd_system_use(args) -> None:
    from .system import load_profile, ACTIVE_PROFILE_FILE
    # Validate the profile exists before pinning it.
    load_profile(args.name)
    ACTIVE_PROFILE_FILE.write_text(args.name + "\n")
    # Also align .duneos_board so the rest of dbt sees the right board.
    cfg = load_profile(args.name)
    board_file = DUNEOS_ROOT / ".duneos_board"
    if not board_file.exists() or board_file.read_text().strip() != cfg["board"]:
        write_board_file(cfg["board"])
        print(f"  .duneos_board updated to '{cfg['board']}'")
    print(f"Active profile: {args.name}  (board: {cfg['board']})")


def cmd_system_check(args) -> None:
    from .system import resolve_profile, check_profile
    _, profile = resolve_profile(getattr(args, "profile", None))
    rc = check_profile(profile)
    sys.exit(rc)


def _refuse_unrecoverable(profile: dict) -> None:
    from .system import recovery_path_error
    why = recovery_path_error(profile)
    if why:
        sys.exit(f"ERROR: {why}")


def cmd_system_build(args) -> None:
    from .system import resolve_profile, build_profile, board_union_profile
    if getattr(args, "board", None):
        name, profile = args.board, board_union_profile(args.board)
    else:
        name, profile = resolve_profile(getattr(args, "profile", None))
        _refuse_unrecoverable(profile)
    # Sync .duneos_board with the profile so existing build helpers pick up
    # the right toolchain.
    board_file = DUNEOS_ROOT / ".duneos_board"
    if not board_file.exists() or board_file.read_text().strip() != profile["board"]:
        sys.exit(
            f"ERROR: profile '{name}' targets board '{profile['board']}' but "
            f".duneos_board is '{board_file.read_text().strip() if board_file.exists() else '(unset)'}'.\n"
            f"  Run `dbt system use {name}` first."
        )
    plugin, arch, cpu, board_cfg = get_board_plugin()
    tc = plugin.find_compiler(arch, cpu)
    rc = build_profile(profile, plugin, arch, cpu, board_cfg, tc)
    sys.exit(rc)


def cmd_system_flash(args) -> None:
    """Stage profile.apps_flash + profile.init_flash and flash the sysbin partition."""
    from .system import resolve_profile, build_profile
    from .flashimg import cmd_flashimg
    name, profile = resolve_profile(getattr(args, "profile", None))
    _refuse_unrecoverable(profile)
    board_file = DUNEOS_ROOT / ".duneos_board"
    if not board_file.exists() or board_file.read_text().strip() != profile["board"]:
        sys.exit(
            f"ERROR: profile '{name}' targets '{profile['board']}' but "
            f".duneos_board is '{board_file.read_text().strip() if board_file.exists() else '(unset)'}'.\n"
            f"  Run `dbt system use {name}` first."
        )
    print(f"`dbt system flash` — profile '{name}' (board: {profile['board']})\n")
    # build_profile prints this report itself.
    if getattr(args, "no_build", False):
        profile_groups.report(profile)

    # A stale --port is refused before the minutes of building, not after.
    if getattr(args, "port", None):
        from . import serial_ports
        refusal = serial_ports.resolve(args.port).refusal
        if refusal:
            sys.exit(refusal)

    # Rebuild the profile's apps first, unless --no-build. cmd_flashimg's own
    # --build only rebuilds bin/ apps, so user apps (splash, launcher, …) would
    # otherwise ship stale — the classic "I flashed but still see the old one".
    if not getattr(args, "no_build", False):
        plugin, arch, cpu, board_cfg = get_board_plugin()
        tc = plugin.find_compiler(arch, cpu)
        if build_profile(profile, plugin, arch, cpu, board_cfg, tc) != 0:
            sys.exit("build failed — not flashing")

    # Delegate to cmd_flashimg with the profile attached.
    class _A: pass
    a = _A()
    a.build   = False
    a.port    = getattr(args, "port", None)
    a.usb     = getattr(args, "usb", None)
    a.baud    = getattr(args, "baud", 460800)
    a.profile = profile
    cmd_flashimg(a)


def cmd_system_size(args) -> None:
    from .system import resolve_profile, report_sizes
    _, profile = resolve_profile(getattr(args, "profile", None))
    rc = report_sizes(profile)
    sys.exit(1 if rc > 0 else 0)


def cmd_system_diff(args) -> None:
    from .system import resolve_profile, load_profile, report_diff
    _, active = resolve_profile(getattr(args, "profile", None))
    other = load_profile(args.other)
    report_diff(active, other)


def sd_init_yaml_text(name: str, profile: dict) -> str:
    from .system import init_service_lines
    init_sd = profile.get("init_sd", [])
    lines = [
        f"# DuneOS /sd/init.yaml — generated by `dbt system deploy` from",
        f"# profile '{name}' (board: {profile['board']}).",
        f"# Edit profiles/{name}/profile.yaml and re-run.",
        "services:",
    ]
    lines += init_service_lines(init_sd)
    if not init_sd:
        lines.append("  []")
    return "\n".join(lines) + "\n"


def cmd_system_deploy(args) -> None:
    """Build (if needed) and deploy the profile.apps_sd onto an SD mount."""
    import tempfile
    from .system import (resolve_profile, _app_map, copy_tree_to_card, sweep_stale_data,
                         sweep_stale_programs)
    from .flashimg import stage_sd_tree
    name, profile = resolve_profile(getattr(args, "profile", None))
    target = open_target(args, auto=True, board=profile.get("board") or "")
    app_map = _app_map()
    found = board_record.mismatches(
        [(n, app_map[n]) for n in profile_groups.apps_sd(profile) if n in app_map],
        profile["board"])
    if found:
        sys.exit(board_record.refusal(
            found, profile["board"], f"dbt system build --profile {name}"))

    def abort(msg: str) -> None:
        # Record what was already sent, so a rerun resends only the rest.
        try:
            finish_target(target)
        except DeployError:
            pass
        sys.exit(f"ERROR: {msg}")

    targets = profile_groups.apps_sd(profile)
    print(f"Deploying {len(targets)} app(s) from profile '{name}' → {target.describe()}\n")
    counts = {"ok": 0, "fail": 0}
    not_deployed: set[str] = set()

    def stage_apps(stage: Path) -> None:
        for app_name in targets:
            if app_name not in app_map:
                print(f"  ✗ '{app_name}' missing — skipping")
                counts["fail"] += 1
                not_deployed.add(app_name)
                continue
            app_dir = app_map[app_name]
            if deploy_single(app_dir, stage, _is_bin_app(app_dir),
                             board=profile["board"]):
                counts["ok"] += 1
            else:
                counts["fail"] += 1
                not_deployed.add(app_name)

    # The tree is built on the PC (icons rendered, PNGs converted there) and
    # copied as it is: flash keeps no image beyond the generic application icon,
    # so the icon cache and the board's etc/ art (splash logo) travel with the
    # apps, even when the profile has no apps_sd.
    with tempfile.TemporaryDirectory(prefix="dbt-sd-") as tmp:
        stage = Path(tmp)
        n_assets = stage_sd_tree(profile, stage, stage_apps)
        print(f"  {n_assets} asset(s) staged for {target.display('share/icons')} and /etc")
        failure = copy_tree_to_card(stage, target)
        if not failure:
            try:
                sweep_stale_data(stage, target, profile, skip=not_deployed)
                if not (counts["fail"] or target.failed):
                    sweep_stale_programs(stage, target)
            except DeployError as exc:
                failure = str(exc)
    if failure:
        abort(failure)
    n_ok, n_fail = counts["ok"], counts["fail"]

    # ALWAYS write /sd/init.yaml, even with an empty init_sd: skipping the
    # write leaves a previous profile's file in place, and its stale services
    # relaunch at every boot (observed: an old g_shell entry burning 20 KiB of
    # allocations mid-boot while the new profile's launcher was starting).
    init_sd = profile.get("init_sd", [])
    try:
        init_status = target.put_bytes("init.yaml",
                                       sd_init_yaml_text(name, profile).encode("utf-8"))
        if init_status == "failed":
            abort(f"cannot write init.yaml to {target.describe()}")
        print(f"  staged → {target.display('init.yaml')}  ({len(init_sd)} service(s))")
        send_failed = finish_target(target)
    except DeployError as exc:
        sys.exit(f"ERROR: {exc}")

    print(f"\n{n_ok}/{len(targets)} deployed" + (f"  {n_fail} FAILED" if n_fail else ""))
    sys.exit(1 if n_fail or send_failed else 0)


def cmd_companion(args) -> None:
    from . import companion
    sys.exit(companion.cmd_companion(args))


def _deps_entries(deps) -> list[dict]:
    path = DUNEOS_ROOT / deps.MANIFEST_PATH
    if not path.is_file():
        sys.exit(f"ERROR: {deps.MANIFEST_PATH} is missing")
    return deps.parse_manifest(path.read_text(encoding="utf-8"))


def cmd_deps(args) -> None:
    from . import deps
    entries = _deps_entries(deps)
    if getattr(args, "deps_cmd", None) == "report":
        sys.exit(deps.run_report(DUNEOS_ROOT, args.board, args.idf))
    if not args.check:
        sys.exit("ERROR: dbt deps needs --check or the `report` subcommand")
    sys.exit(deps.run_check(entries, args.idf, DUNEOS_ROOT))


def cmd_ram_ledger(args) -> None:
    from . import netledger
    if args.ledger_cmd == "table":
        sys.exit(netledger.run_table())
    sys.exit(netledger.run_static(args.board, check=args.check))


def cmd_port_inventory(args) -> None:
    import subprocess
    from . import port_inventory

    def git(*a: str) -> str:
        proc = subprocess.run(["git", "-C", str(DUNEOS_ROOT), *a],
                              capture_output=True, check=True)
        return proc.stdout.decode(errors="replace")

    def blob(path: str) -> str:
        entry = git("ls-files", "-s", "--", path).split()
        if not entry:
            sys.exit(f"ERROR: {path} is not tracked by git (git add it first)")
        return git("cat-file", "blob", entry[1])

    found = port_inventory.scan(git("ls-files").split("\n"), blob)
    if not args.check:
        print("\n".join(port_inventory.format_hits(found)))
        return
    problems = port_inventory.check(blob(port_inventory.DOC_PATH), found)
    for problem in problems:
        print(f"  {problem}", file=sys.stderr)
    if problems:
        sys.exit(f"ERROR: {port_inventory.DOC_PATH} disagrees with the scan "
                 f"({len(problems)} problem(s))")
    print(f"{port_inventory.DOC_PATH}: {len(found)} file(s), in agreement")


# ---------------------------------------------------------------------------
# main entry point
# ---------------------------------------------------------------------------

# LEG-36: both staged every built app, ignoring the profile, and overflowed the
# sysbin partition. Refused by name rather than by argparse's "invalid choice",
# which would not say what to type instead.
_DELETED_VERBS = {
    ("flash", "sysbin"): "dbt system flash",
    ("flashimg",):       "dbt system flash",
}


def _refuse_deleted_verb(argv: list[str]) -> None:
    for verb, replacement in _DELETED_VERBS.items():
        if tuple(argv[:len(verb)]) == verb:
            sys.exit(
                f"ERROR: `dbt {' '.join(verb)}` is gone — it staged every built "
                f"app instead of the active profile's.\n"
                f"  Use `{replacement}` (pick the profile with `dbt system use "
                f"<name>` or pass --profile).\n"
                f"  Recovery images are profiles too: "
                f"`dbt system flash --profile <board>-recovery`."
            )


def main(argv=None) -> None:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")

    if argv is None:
        argv = sys.argv[1:]

    # No arguments → full-screen TUI
    if not argv:
        from .tui import DbtApp
        DbtApp().run()
        return

    _refuse_deleted_verb(argv)

    parser = argparse.ArgumentParser(
        prog="dbt",
        description="DuneBuild Tool — build and flash DuneOS",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    # --- setup ---
    p_setup = sub.add_parser("setup", help="Interactive setup wizard (board, port, toolchain)")
    p_setup.set_defaults(func=cmd_setup)

    # --- bspgen ---
    p_bspgen = sub.add_parser(
        "bspgen",
        help="Generate BSP files (board_config.h, sdkconfig.board, partitions.csv, idf_target.txt)",
    )
    p_bspgen.add_argument(
        "board", nargs="?", default=None,
        help="Board name (default: active board from .duneos_board)",
    )
    p_bspgen.add_argument(
        "--all", action="store_true",
        help="Generate BSP for every board that has a board.yaml",
    )
    p_bspgen.add_argument(
        "--list", action="store_true",
        help="List all boards with a board.yaml (active board marked with *)",
    )
    p_bspgen.add_argument(
        "--dry-run", action="store_true",
        help="Print generated files to stdout without writing them",
    )
    p_bspgen.set_defaults(func=cmd_bspgen)

    # --- flash (nested subcommands) ---
    p_flash = sub.add_parser("flash", help="Flash firmware to the device")
    flash_sub = p_flash.add_subparsers(dest="flash_target", required=True)

    p_flash_kernel = flash_sub.add_parser(
        "kernel", help="Build + flash the DuneOS kernel (through the board's SDK plugin)")
    p_flash_kernel.add_argument(
        "--build-only", dest="build_only", action="store_true",
        help="Build only, do not flash")
    p_flash_kernel.add_argument(
        "--flash-only", dest="flash_only", action="store_true",
        help="Flash the image as it was built; never builds")
    p_flash_kernel.add_argument(
        "--monitor", action="store_true",
        help="Open serial monitor after flashing")
    _add_board_selection(p_flash_kernel)
    p_flash_kernel.add_argument(
        "--no-psram-exec", dest="no_psram_exec", action="store_true",
        help="PSRAM-EXEC-01 A/B build: app code back in the IRAM exec pool on a "
             "board whose board.yaml sets psram_app_exec (build-<board>.no-psram-exec/)")
    p_flash_kernel.add_argument(
        "--net-tune", dest="net_tune", metavar="VARIANT", default=None,
        help="NET-RAM-01 variant build in build-<board>.net-<VARIANT>/: `probe` (lwIP and memp "
             "statistics) or a tests/board/net_tune/<VARIANT>.defaults knob set; the default "
             "build directory and sdkconfig are untouched")
    p_flash_kernel.add_argument(
        "--conformance", nargs="?", const=True, default=False, metavar="IMAGE",
        help="OSAL conformance build in build-<board>.conformance/: the host's conformance suite "
             "runs at boot on this board's cores and prints one line per test and a last line with "
             "the totals; never a shipped configuration, the default build is untouched. On the "
             "RP2350 and, with --ram, on the ESP32-S3, IMAGE is bringup, contract or clauses (the bare flag is clauses); "
             "each has its own build directory")
    p_flash_kernel.add_argument(
        "--measure", action="store_true",
        help="MEASURE-01 measurement kernel (interrupt-off sampler, latency probes, run-time "
             "statistics) in build-<board>.measure/; never a shipped configuration")
    p_flash_kernel.add_argument(
        "--measure-gpio", dest="measure_gpio", type=int, metavar="PIN", default=None,
        help="with --measure: the free GPIO the GPIO-interrupt latency probe drives (none by default)")
    p_flash_kernel.add_argument(
        "--cpu-trial", dest="cpu_trial", choices=("240", "240dfs"), default=None,
        help="MEASURE-01 trial kernel at 240 MHz (240dfs: esp_pm dynamic frequency) in "
             "build-<board>.cpu240/ or .cpu240dfs/; combines with --measure")
    p_flash_kernel.add_argument(
        "--sd-probe", dest="sd_probe", action="store_true",
        help="SD lost-write probe kernel in build-<board>.sd-probe/ (one CMD25 refused on purpose, "
             "tests/board/sd-lost-write.yaml); never a shipped configuration")
    p_flash_kernel.add_argument(
        "--sched", choices=["freertos", "dsched"], default=None,
        help="The scheduler of the kernel: freertos (the default) or dsched, DuneOS's own, on the ESP32-S3 "
             "only, in build-<board>.dsched/; combines with --conformance and --measure")
    p_flash_kernel.add_argument(
        "--ram", action="store_true",
        help="Load the RAM-only image (nothing is written to flash); only on a board whose chip "
             "can run from SRAM (the RP2350, the ESP32-S3)")
    p_flash_kernel.add_argument(
        "--arch", choices=("arm", "riscv"), default="arm",
        help="Which of the RP2350's two kinds of cores the image is for (riscv needs --ram); a power "
             "cycle is back on Arm")
    p_flash_kernel.set_defaults(func=cmd_flash_kernel)

    p_flash_sd = flash_sub.add_parser(
        "sd", help="Build all apps + deploy to SD card mount point")
    add_target_args(p_flash_sd, "path", "SD card mount point (e.g. /mnt/sd or E:\\)")
    p_flash_sd.set_defaults(func=cmd_flash_sd)

    # --- reboot ---
    p_reboot = sub.add_parser(
        "reboot",
        help="Reboot a running DuneOS board over USB (shell, then 1200-baud touch)")
    p_reboot.add_argument(
        "--download", action="store_true",
        help="Reboot into ROM download mode so it can be flashed")
    _add_board_selection(p_reboot)
    p_reboot.add_argument(
        "--wait-prompt", action="store_true",
        help="After a plain reboot, wait until the shell prompt answers again "
             "(exit 124 when it does not)")
    p_reboot.set_defaults(func=cmd_reboot)

    # --- shell ---
    p_shell = sub.add_parser(
        "shell", help="Drive a running board's serial shell without a person")
    shell_sub = p_shell.add_subparsers(dest="shell_command", required=True)

    p_srun = shell_sub.add_parser(
        "run", help="Run one command on the board, print its output, exit with its status")
    p_srun.add_argument("command", help="One shell line (no newline)")
    p_srun.add_argument("--timeout", type=float, default=shell_cmds.DEFAULT_TIMEOUT_S,
                        help="Seconds before Ctrl-C and exit 124 "
                             f"(default {shell_cmds.DEFAULT_TIMEOUT_S:g})")
    p_srun.add_argument("--interrupt-after", type=float, default=None, metavar="S",
                        help="Send Ctrl-C after S seconds, then report the status "
                             "the shell gives")
    _add_shell_port_args(p_srun)
    _add_no_reset_arg(p_srun)
    p_srun.set_defaults(func=shell_cmds.cmd_run)

    p_swait = shell_sub.add_parser("wait", help="Block until the shell prompt answers")
    p_swait.add_argument("--timeout", type=float, default=shell_cmds.DEFAULT_PROMPT_S,
                         help="Seconds to wait for the port and the prompt "
                              f"(default {shell_cmds.DEFAULT_PROMPT_S:g})")
    _add_board_selection(p_swait)
    p_swait.set_defaults(func=shell_cmds.cmd_wait)

    p_sklog = shell_sub.add_parser("klog", help="Print the board's kernel log (its `dmesg`)")
    p_sklog.add_argument("--this-boot", action="store_true",
                         help="Leave out the previous boot's lines, which an older "
                              "image prints first")
    p_sklog.add_argument("--previous", action="store_true",
                         help="The log of the boot before this one, when the board kept it")
    p_sklog.add_argument("--out", metavar="FILE",
                         help="Write the text to FILE instead of stdout")
    p_sklog.add_argument("--timeout", type=float, default=shell_cmds.DEFAULT_TIMEOUT_S)
    _add_shell_port_args(p_sklog)
    p_sklog.set_defaults(func=shell_cmds.cmd_klog)

    p_sscript = shell_sub.add_parser(
        "script", help="Run a checked-in board-run script (tests/board/*.yaml)")
    p_sscript.add_argument("file", help="Script file")
    p_sscript.add_argument("--check", action="store_true",
                           help="Validate the script only; no port is opened")
    p_sscript.add_argument("--log", metavar="FILE",
                           help="Write the full transcript to FILE (saved klogs go next to it)")
    p_sscript.add_argument("--fail-fast", action="store_true",
                           help="Stop at the first failed step")
    _add_shell_port_args(p_sscript)
    _add_no_reset_arg(p_sscript)
    p_sscript.set_defaults(func=shell_cmds.cmd_script)

    # --- screenshot ---
    p_shot = sub.add_parser(
        "screenshot",
        help="Capture the board's screen as a PNG (arm, optionally launch an app, pull)")
    p_shot.add_argument("--app", help="Start this app as a background job (APP &) before the capture")
    p_shot.add_argument("--out", metavar="PNG",
                        help="Output file (default ./<stem>-<n>.png)")
    p_shot.add_argument("--scale", type=int, choices=(1, 2), default=1,
                        help="Nearest-neighbour enlargement (default 1)")
    p_shot.add_argument("--crop", metavar="X,Y,W,H",
                        help="Keep only this region of the (rotated) image")
    p_shot.add_argument("--delay", type=float, default=DEFAULT_DELAY_S,
                        help="Seconds to let the app draw before the capture "
                             f"(default {DEFAULT_DELAY_S:g})")
    p_shot.add_argument("--port", help="Serial port of the board (overrides .duneos_port)")
    p_shot.add_argument("--from", dest="from_file", metavar="FILE",
                        help="Convert a local .shot file; no board needed")
    shot_card = p_shot.add_mutually_exclusive_group()
    shot_card.add_argument("--to", metavar="DIR", default=None,
                           help="Read the SD card from this mounted directory")
    shot_card.add_argument("--mtp", nargs="?", const="", default=None,
                           metavar="BUS:DEVNUM|SERIAL",
                           help="Read the SD card over MTP")
    p_shot.set_defaults(func=cmd_screenshot)

    # --- new ---
    p_new = sub.add_parser("new", help="Create a new app from template")
    p_new.add_argument("name", help="App name (also used as directory name)")
    p_new.set_defaults(func=cmd_new)

    # --- build ---
    p_build = sub.add_parser("build", help="Build the app in the current directory")
    p_build.set_defaults(func=cmd_build)

    # --- info ---
    p_info = sub.add_parser("info", help="Show ELF sections, symbols and relocations")
    p_info.set_defaults(func=cmd_info)

    # --- deploy ---
    p_deploy = sub.add_parser("deploy", help="Copy built app to SD card mount point")
    add_target_args(p_deploy, "path", "SD card mount point")
    p_deploy.add_argument("--elf", action="store_true",
                          help="Use .elf extension instead of .dap")
    p_deploy.add_argument("--bin", action="store_true",
                          help="Deploy to <sd>/bin/ instead of <sd>/apps/")
    p_deploy.set_defaults(func=cmd_deploy)

    # --- clean ---
    p_clean = sub.add_parser("clean", help="Remove build artefacts for current app")
    p_clean.set_defaults(func=cmd_clean)

    # --- buildall ---
    p_buildall = sub.add_parser("buildall",
                                help="Build all system apps (optionally deploy)")
    add_target_args(p_buildall, "path", "SD card mount point — deploy after build if given")
    p_buildall.add_argument("--clean", action="store_true",
                            help="Clean each app before building")
    p_buildall.set_defaults(func=cmd_buildall)

    # --- cleanall ---
    p_cleanall = sub.add_parser("cleanall", help="Remove build artefacts for all apps")
    p_cleanall.set_defaults(func=cmd_cleanall)

    # --- qemu (LEG-27 — hardware-free boot + loader smoke test) ---
    p_qemu = sub.add_parser(
        "qemu",
        help="Boot the image under QEMU and assert the boot + .dap load sequence",
    )
    p_qemu.add_argument("--board", default=None,
                        help="Board to run (must match .duneos_board)")
    p_qemu.add_argument("--build-dir", dest="build_dir", default=None,
                        help="Build directory (default: build-<board>)")
    p_qemu.add_argument("--timeout", type=float, default=DEFAULT_QEMU_TIMEOUT_S,
                        help=f"Seconds before the run is declared a timeout "
                             f"(default: {DEFAULT_QEMU_TIMEOUT_S:g})")
    p_qemu.add_argument("--no-build", dest="no_build", action="store_true",
                        help="Skip dbt's own kernel and app build steps. The "
                             "app is then genuinely not rebuilt; the kernel "
                             "still is, because the emulator target "
                             "depends on a full build")
    p_qemu.add_argument("--payload", default=None,
                        choices=[pl.app for pl in QEMU_PAYLOADS],
                        help="Run a single payload instead of all of them. "
                             "Each payload is a separate boot: autoboot "
                             "launches the one app staged into /bin")
    p_qemu.add_argument("--conformance", action="store_true",
                        help="Run the OSAL conformance suite on the emulated cores instead of "
                             "the payload apps: the kernel is the conformance build, in "
                             "build-<board>.conformance/, and the run ends on its totals line "
                             "(timeout 900 s unless --timeout is given)")
    p_qemu.add_argument("--sched", choices=["freertos", "dsched"], default=None,
                        help="The scheduler of the kernel, as for `dbt flash kernel`")
    p_qemu.add_argument("--quiet", action="store_true",
                        help="Do not echo the captured serial output")
    p_qemu.add_argument("--gdb-port", dest="gdb_port", type=int, default=None,
                        help="TCP port for QEMU's GDB server, used for the "
                             "post-mortem report on a failed run (default: a "
                             "free ephemeral port chosen at launch, so a "
                             "leftover emulator cannot make the run look like "
                             "a firmware failure)")
    p_qemu.add_argument("--no-gdb-diag", dest="no_gdb_diag", action="store_true",
                        help="Skip the post-mortem backtrace + klog ring dump "
                             "taken when a run does not pass")
    p_qemu.set_defaults(func=cmd_qemu)

    # --- test ---
    p_test = sub.add_parser(
        "test",
        help="Run the test gates; exits non-zero when one merely could not run",
    )
    p_test.add_argument("--fuzz", action="store_true",
                        help="Also run the time-bounded libFuzzer gate (needs clang)")
    p_test.add_argument("--qemu", action="store_true",
                        help="Also run the QEMU bench. Opt-in because it needs "
                             ".duneos_board to name a QEMU board, which is a "
                             "one-line switch away; this never rewrites that file")
    p_test.add_argument("--allow-missing", dest="allow_missing", action="store_true",
                        help="Downgrade an unavailable gate to a warning and exit 0")
    p_test.set_defaults(func=cmd_test)

    # --- posix ---
    p_posix = sub.add_parser(
        "posix",
        help="Regenerate docs/dev/posix-conformance.md (the POSIX inventory)",
    )
    p_posix.add_argument("--check", action="store_true",
                         help="Exit non-zero when the page is stale instead of writing it")
    p_posix.add_argument("--probe", action="store_true",
                         help="Rebuild tools/dbt/posix_probe.json first (needs "
                              "xtensa-esp32s3-elf-gcc)")
    p_posix.add_argument("--record", default=None, metavar="TRANSCRIPT",
                         help="Record the suite transcript of `dbt shell script "
                              "tests/board/posix-suite.yaml --log` into the results file")
    p_posix.add_argument("--board", default=None,
                         help="Board the transcript was taken on (with --record)")
    p_posix.add_argument("--results", default=None, metavar="PATH",
                         help="Results file (default: tools/dbt/posix_results.json)")
    p_posix.add_argument("--kernel", default=None, metavar="COMMIT",
                         help="Kernel commit to store with the run; never shown on the page")
    p_posix.add_argument("--out", default=None, metavar="PATH",
                         help="Page to write or check (default: docs/dev/posix-conformance.md)")
    p_posix.set_defaults(func=cmd_posix)

    # --- libc-layout ---
    p_layout = sub.add_parser(
        "libc-layout",
        help="Check the app libc headers against the kernel's (tools/dbt/libc_layout.json)",
    )
    p_layout.add_argument("--probe", action="store_true",
                          help="Rebuild tools/dbt/libc_layout.json (needs the "
                               "toolchain and the SDK)")
    p_layout.set_defaults(func=cmd_libc_layout)

    # --- port-inventory (PORT-INV-01) ---
    p_port_inv = sub.add_parser(
        "port-inventory",
        help="Print path:line:kind for every port touchpoint (SDK, RTOS, ISA)",
    )
    p_port_inv.add_argument("--check", action="store_true",
                            help="Exit non-zero when project/port-inventory.md "
                                 "and the scan disagree")
    p_port_inv.set_defaults(func=cmd_port_inventory)

    # --- deps (ADR 078) ---
    p_deps = sub.add_parser(
        "deps", help="Third-party dependency manifest: --check, or `report --board B`")
    p_deps.add_argument("--check", action="store_true",
                        help="Exit non-zero when the manifest and the SDK tree disagree")
    p_deps.add_argument("--idf", default=None, help="SDK tree (default: the one dbt setup recorded)")
    deps_sub = p_deps.add_subparsers(dest="deps_cmd")
    p_deps_report = deps_sub.add_parser(
        "report", help="Blob imports and per-archive static sizes from a board's linker map")
    p_deps_report.add_argument("--board", required=True)
    p_deps_report.add_argument("--idf", default=argparse.SUPPRESS, help="SDK tree (default: the one dbt setup recorded)")
    p_deps.set_defaults(func=cmd_deps)

    # --- ram-ledger (NET-RAM-01) ---
    p_ledger = sub.add_parser(
        "ram-ledger", help="Network RAM ledger: static cost from a board's linker map, and the table")
    ledger_sub = p_ledger.add_subparsers(dest="ledger_cmd", required=True)
    p_ledger_static = ledger_sub.add_parser(
        "static", help="Attribute build-<board>/duneos.map to the network components")
    p_ledger_static.add_argument("--board", required=True)
    p_ledger_static.add_argument("--check", action="store_true",
                                 help="Exit non-zero when a component exceeds network.static by "
                                      "more than the tolerance, a blob input is unattributed, or "
                                      "the board has no record")
    ledger_sub.add_parser(
        "table", help="Print the ledger table from the tracked ram_budget.yaml files")
    p_ledger.set_defaults(func=cmd_ram_ledger)

    # --- companion (PORT-P4-10) ---
    p_comp = sub.add_parser(
        "companion", help="Build, list and update the firmware of a companion chip")
    comp_sub = p_comp.add_subparsers(dest="companion_cmd", required=True)
    p_cbuild = comp_sub.add_parser(
        "build", help="Build a catalogue image from its recipe (firmware/catalogue.yaml)")
    p_cbuild.add_argument("id", help="Catalogue image id, e.g. esp_hosted_slave_c6_sdio")
    p_clist = comp_sub.add_parser(
        "list", help="Show each companion's running and pinned version (through companion)")
    _add_shell_port_args(p_clist)
    p_cupd = comp_sub.add_parser(
        "update", help="Update a companion on the attached board (typed confirmation)")
    p_cupd.add_argument("id", help="Companion id on the board, e.g. c6")
    p_cupd.add_argument("--dry-run", action="store_true",
                        help="Check and describe the update, send nothing")
    p_cupd.add_argument("--force", action="store_true",
                        help="Allow a downgrade or a chip with no way back (needs --reason)")
    p_cupd.add_argument("--reason", help="Why a forced update is taken; it is logged")
    _add_shell_port_args(p_cupd)
    p_comp.set_defaults(func=cmd_companion)

    # --- system <verb> (Phase 25 — declarative image recipes) ---
    p_system = sub.add_parser(
        "system",
        help="Compose, validate and flash an image from a profile recipe",
    )
    sys_sub = p_system.add_subparsers(dest="system_cmd", required=True)

    p_sys_list = sys_sub.add_parser("list", help="List available profiles in profiles/")
    p_sys_list.set_defaults(func=cmd_system_list)

    p_sys_use = sys_sub.add_parser("use", help="Set the active profile (writes .duneos_profile)")
    p_sys_use.add_argument("name", help="Profile name (directory under profiles/)")
    p_sys_use.set_defaults(func=cmd_system_use)

    p_sys_check = sys_sub.add_parser("check", help="Validate profile vs board + app permissions")
    p_sys_check.add_argument("--profile", help="Profile name (default: active from .duneos_profile)")
    p_sys_check.set_defaults(func=cmd_system_check)

    p_sys_build = sys_sub.add_parser("build", help="Build every app declared in the profile")
    p_sys_build.add_argument("--profile", help="Profile name (default: active)")
    p_sys_build.add_argument("--board", help="Build the union of the apps of every "
                             "profile targeting this board, each compiled once")
    p_sys_build.set_defaults(func=cmd_system_build)

    p_sys_flash = sys_sub.add_parser(
        "flash",
        help="Stage the profile's apps_flash + init_flash and flash the sysbin partition",
    )
    p_sys_flash.add_argument("--profile", help="Profile name (default: active)")
    _add_board_selection(p_sys_flash)
    p_sys_flash.add_argument("--baud", type=int, default=460800)
    p_sys_flash.add_argument("--no-build", action="store_true",
                             help="Skip rebuilding the profile's apps before flashing")
    p_sys_flash.set_defaults(func=cmd_system_flash)

    p_sys_deploy = sys_sub.add_parser(
        "deploy",
        help="Copy the profile's apps_sd, plus the images flash leaves out "
             "(app icons, board etc/ art), onto the SD card mount point",
    )
    add_target_args(p_sys_deploy, "sd_path", "SD card mount point (e.g. /run/media/.../SD)")
    p_sys_deploy.add_argument("--profile", help="Profile name (default: active)")
    p_sys_deploy.set_defaults(func=cmd_system_deploy)

    p_sys_size = sys_sub.add_parser(
        "size",
        help="Report kernel + sysbin + SD size vs partition limits; the sysbin "
             "is packed as LittleFS blocks; fails on overflow, warns below its free-space margin",
    )
    p_sys_size.add_argument("--profile", help="Profile name (default: active)")
    p_sys_size.set_defaults(func=cmd_system_size)

    p_sys_diff = sys_sub.add_parser(
        "diff",
        help="Compare the active profile against another profile",
    )
    p_sys_diff.add_argument("other", help="Other profile name to compare against")
    p_sys_diff.add_argument("--profile", help="Active profile to compare from (default: active)")
    p_sys_diff.set_defaults(func=cmd_system_diff)

    # --- release ---
    p_release = sub.add_parser(
        "release",
        help="Build a release profile: merged flash image, Web Tools manifest, .dap catalogue",
    )
    p_release.add_argument("--profile", required=True,
                           help="Release profile (e.g. cardputer-release)")
    p_release.add_argument("--out", default=None,
                           help="Output directory (default: build/release); "
                                "files go under <out>/<board>/")
    p_release.add_argument("--tag", default=None,
                           help="Expected tag vX.Y.Z; refused unless it equals "
                                "v<DUNEOS_VERSION_STRING>")
    p_release.add_argument("--check-only", action="store_true",
                           help="Check the tag, the version rule and the CHANGELOG "
                                "heading, then stop: nothing is built")
    p_release.set_defaults(func=cmd_release)

    # --- img <verb> (Phase 25.5 — image asset converter) ---
    p_ir = sub.add_parser("ir", help="Infrared helpers")
    ir_sub = p_ir.add_subparsers(dest="ir_cmd", required=True)
    p_ir_lib = ir_sub.add_parser("library", help="Flipper infrared libraries for the SD card")
    ir_lib_sub = p_ir_lib.add_subparsers(dest="ir_lib_cmd", required=True)
    p_ir_fetch = ir_lib_sub.add_parser(
        "fetch",
        help="Download Flipper-IRDB (CC0) onto the SD card; never part of a release image",
    )
    p_ir_fetch.add_argument(
        "--ref", default=None, metavar="R",
        help="Flipper-IRDB commit or branch (default: the commit pinned in "
             "tools/dbt/ir_library.yaml, whose archive digest is checked)")
    p_ir_fetch.add_argument(
        "--with-flipper-universal", action="store_true",
        help="Also fetch Flipper's universal remote files (GPL-3.0) for the "
             "Universal Remotes menu")
    sd_group = p_ir_fetch.add_mutually_exclusive_group()
    sd_group.add_argument("--sd", "--to", dest="to", metavar="TARGET", default=None,
                          help="SD card directory (default: auto-detected)")
    sd_group.add_argument("--mtp", nargs="?", const="", default=None,
                          metavar="BUS:DEVNUM|SERIAL",
                          help="Write the board over MTP (libmtp)")
    p_ir_fetch.add_argument("--force", action="store_true",
                            help="Send every file, ignoring the deploy manifest on the card")
    p_ir_fetch.set_defaults(func=cmd_ir_library_fetch)

    p_img = sub.add_parser(
        "img",
        help="Image asset utilities (PNG/JPEG → .dr RGB565 raster)",
    )
    img_sub = p_img.add_subparsers(dest="img_cmd", required=True)

    p_img_convert = img_sub.add_parser(
        "convert",
        help="Convert PNG/JPEG/etc. to DuneOS .dr (RGB565) format",
    )
    p_img_convert.add_argument("input",  help="Input image path (PNG, JPEG, …)")
    p_img_convert.add_argument("output", help="Output .dr path")
    p_img_convert.add_argument(
        "--resize", metavar="WxH",
        help="Resize before encoding, e.g. 120x120 (Lanczos)",
    )
    p_img_convert.add_argument(
        "--background", metavar="R,G,B",
        help="Flatten alpha over this colour (default: 0,0,0)",
    )
    p_img_convert.add_argument(
        "--alpha", choices=("flatten", "keep"), default="flatten",
        help="keep: write a .dr with a 4-bit alpha plane (format 1) when the picture "
             "has transparency, for a reader that blends it (libimage, the launcher "
             "icons); flatten (default): lay it over --background, as every reader "
             "of format 0 expects, the wallpaper among them",
    )
    p_img_convert.set_defaults(func=cmd_img_convert)

    p_img_splash = img_sub.add_parser(
        "splash",
        help="Render the procedural DuneOS splash art (gradient + dunes + wordmark)",
    )
    p_img_splash.add_argument(
        "output",
        help="Output path. Extension decides format: .png/.jpg/... → image, .dr → raster",
    )
    p_img_splash.add_argument(
        "--size", metavar="WxH", default=None,
        help="Render at this resolution (default: 240x135, CardPuter)",
    )
    p_img_splash.add_argument(
        "--scale", type=int, default=1,
        help="Pixel-nearest upscale for the PNG output (default: 1, no upscale)",
    )
    p_img_splash.add_argument(
        "--also-dr", action="store_true",
        help="Also emit a .dr file alongside the PNG (sibling path)",
    )
    p_img_splash.set_defaults(func=cmd_img_splash)

    args = parser.parse_args(argv)
    args.func(args)
