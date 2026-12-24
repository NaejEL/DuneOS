"""`dbt companion`: build a companion-chip image, list what a board runs, update it.

The device side is `companion` (apps/system/bin/companion); this is the PC half. `build` turns a
catalogue entry's recipe into an image; `list` and `update` drive `companion` through the board's
shell, so the PC never sends bytes to a chip itself and every refusal is the board's own.
Each side effect (running a build tool, a serial shell, the person's typed answer) is a
parameter, so the tests drive the whole flow with fakes.
"""

from __future__ import annotations

import os
import re
import shutil
import sys
from dataclasses import dataclass
from pathlib import Path

import yaml

from . import firmware

EXIT_OK = 0
EXIT_FAIL = 1
EXIT_USAGE = 2

ESP_IMAGE_MAGIC = 0xE9
APP_DESC_MAGIC = b"\x32\x54\xcd\xab"
CHIP_IDS = {"esp32c6": 0x0D, "esp32s3": 0x09, "esp32p4": 0x12, "esp32c3": 0x05}

_LIST_LINE = re.compile(r"^(?P<id>\S+) chip=(?P<chip>\S+) running=(?P<running>\S+) "
                        r"pinned=(?P<pinned>\S+) image=(?P<image>\S+) "
                        r"recovery=(?P<recovery>\S+) verdict=(?P<verdict>\S+)\s*$")


class CompanionError(Exception):
    pass


# ---------------------------------------------------------------------------
# build
# ---------------------------------------------------------------------------

def load_recipe(entry: dict, root: Path) -> dict:
    recipe_dir = root / entry["source"]["recipe"]
    path = recipe_dir / "recipe.yaml"
    if not path.is_file():
        raise CompanionError(f"{entry['id']}: no recipe.yaml in {recipe_dir}")
    data = yaml.safe_load(path.read_text(encoding="utf-8")) or {}
    for key in ("package", "version", "subdir", "chip", "lock"):
        if key not in data:
            raise CompanionError(f"{path}: missing '{key}'")
    data["dir"] = recipe_dir
    return data


def inspect_image(blob: bytes, chip: str, version: str, max_size: int) -> list:
    """What is wrong with a built image, as a list of messages (empty when it is fit to ship)."""
    problems = []
    if len(blob) < 80 or blob[0] != ESP_IMAGE_MAGIC:
        return ["not an ESP app image (magic 0xE9 missing)"]
    chip_id = blob[12] | (blob[13] << 8)
    want = CHIP_IDS.get(chip)
    if want is None:
        problems.append(f"no chip id known for {chip}")
    elif chip_id != want:
        problems.append(f"chip id is 0x{chip_id:02x}, a {chip} image carries 0x{want:02x}")
    if blob[32:36] != APP_DESC_MAGIC:
        problems.append("no application descriptor")
    else:
        got = blob[48:80].split(b"\0", 1)[0].decode("ascii", "replace")
        if got != version:
            problems.append(f"the image says version {got}, the catalogue says {version}")
    if len(blob) > max_size:
        problems.append(f"{len(blob)} bytes do not fit the {max_size}-byte slot")
    return problems


def _bootstrap_project(work: Path, recipe: dict) -> None:
    (work / "main").mkdir(parents=True, exist_ok=True)
    (work / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.16)\n"
        "include($ENV{IDF_PATH}/tools/cmake/project.cmake)\n"
        "project(fetch_slave)\n", encoding="utf-8")
    (work / "main" / "CMakeLists.txt").write_text(
        'idf_component_register(SRCS "fetch.c")\n', encoding="utf-8")
    (work / "main" / "fetch.c").write_text("void app_main(void) {}\n", encoding="utf-8")
    (work / "main" / "idf_component.yml").write_text(
        f"dependencies:\n  {recipe['package']}: \"=={recipe['version']}\"\n", encoding="utf-8")


def build(entry_id: str, root: Path | None = None, runner=None, idf_cmd=None, idf_root=None,
          out=print) -> int:
    """Build the catalogue image `entry_id`: fetch the pinned package, overlay the recipe,
    build, check what came out, and leave it where staging looks for it.

    `runner(cmd, cwd)` runs one build command and returns its exit code; `idf_cmd` is the
    idf.py prefix. Both default to the repo's ESP-IDF.
    """
    root = root or firmware.default_root()
    catalogue = firmware.load_catalogue(root)
    entry = catalogue.get(entry_id)
    if entry is None:
        out(f"ERROR: no image '{entry_id}' in {firmware.CATALOGUE_REL}")
        return EXIT_FAIL
    source = entry.get("source") or {}
    if entry.get("status") != firmware.STATUS_SHIPPED or source.get("kind") != firmware.KIND_BUILD:
        out(f"ERROR: '{entry_id}' is not built from source here (status {entry.get('status')}, "
            f"source {source.get('kind')})")
        return EXIT_FAIL
    try:
        recipe = load_recipe(entry, root)
    except CompanionError as exc:
        out(f"ERROR: {exc}")
        return EXIT_FAIL
    if str(recipe["version"]) != str(entry["version"]):
        out(f"ERROR: the recipe builds {recipe['version']}, the catalogue says {entry['version']}")
        return EXIT_FAIL

    needed = str(recipe.get("idf") or "")
    if not needed:
        out(f"ERROR: {recipe['dir'] / 'recipe.yaml'} names no ESP-IDF version ('idf:')")
        return EXIT_FAIL
    if runner is None:
        try:
            runner, idf_cmd, idf_root = _idf_runner(needed)
        except CompanionError as exc:
            out(f"ERROR: {exc}")
            return EXIT_FAIL
    elif idf_root is not None:
        problem = idf_problem(needed, idf_root)
        if problem:
            out(f"ERROR: {problem}")
            return EXIT_FAIL
    work = root / firmware.BUILD_REL / entry_id / "work"
    if work.exists():
        shutil.rmtree(work)
    boot = work / "fetch"
    _bootstrap_project(boot, recipe)
    chip = recipe["chip"]
    out(f"fetching {recipe['package']} {recipe['version']}")
    for args in (["set-target", chip], ["reconfigure"]):
        if runner(idf_cmd + args, boot) != 0:
            out(f"ERROR: `idf.py {' '.join(args)}` failed while fetching the package")
            return EXIT_FAIL

    slave = boot / "managed_components" / recipe["package"].replace("/", "__") / recipe["subdir"]
    if not slave.is_dir():
        out(f"ERROR: the package has no '{recipe['subdir']}' directory ({slave})")
        return EXIT_FAIL
    src = work / "src"
    shutil.copytree(slave, src, ignore=shutil.ignore_patterns("build", "managed_components"))
    lock = (recipe["dir"] / recipe["lock"]).read_text(encoding="utf-8")
    # The one local component the slave's manifest names lives in ESP-IDF's examples: the lock
    # records where, relative to the project, so it is written for this machine's install.
    here = os.path.relpath(idf_root, src) if idf_root else "@IDF_PATH@"
    (src / "dependencies.lock").write_text(lock.replace("@IDF_PATH@", here.replace(os.sep, "/")),
                                           encoding="utf-8")
    overlay = recipe.get("sdkconfig_overlay")
    defaults = ["sdkconfig.defaults", f"sdkconfig.defaults.{chip}"]
    if overlay:
        shutil.copy2(recipe["dir"] / overlay, src / overlay)
        defaults.append(overlay)
    defines = ["-D", "SDKCONFIG_DEFAULTS=" + ";".join(defaults)]

    out(f"building {entry_id} for {chip}")
    for args in (defines + ["set-target", chip], defines + ["build"]):
        if runner(idf_cmd + args, src) != 0:
            out(f"ERROR: `idf.py {' '.join(args[2:])}` failed")
            return EXIT_FAIL

    bins = sorted((src / "build").glob("*.bin"))
    app = next((b for b in bins if b.name == "network_adapter.bin"), None)
    if app is None:
        out(f"ERROR: no network_adapter.bin under {src / 'build'}")
        return EXIT_FAIL
    blob = app.read_bytes()
    problems = inspect_image(blob, chip, str(entry["version"]), int(entry["max_size"]))
    if problems:
        for p in problems:
            out(f"ERROR: {p}")
        return EXIT_FAIL

    target = firmware.built_image(entry, root)
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(blob)
    digest = firmware.sha256_hex(blob)
    out(f"built {target}")
    out(f"  sha256 {digest}")
    out(f"  {len(blob)} bytes of {entry['max_size']} ({100 * len(blob) // int(entry['max_size'])}%)")
    if digest == entry.get("sha256") and len(blob) == entry.get("size"):
        out("  matches firmware/catalogue.yaml")
    else:
        out("WARNING: differs from firmware/catalogue.yaml "
            f"(it says sha256 {entry.get('sha256')}, {entry.get('size')} bytes). A rebuild on "
            "another machine should be byte-identical; a different hash means the toolchain "
            "differs. Do not edit the catalogue to silence this without reading ADR 076.")
    return EXIT_OK


def idf_problem(needed: str, idf_root: Path) -> str:
    """Why the tree at idf_root is not the ESP-IDF `needed` (a "6.0.1"), or "" when it is."""
    from .toolchain import _esp_idf_env as env

    found = env.idf_version(Path(idf_root))
    if found is not None and "%d.%d.%d" % found == needed:
        return ""
    seen = "an unreadable version" if found is None else "v%d.%d.%d" % found
    return (f"this image is built with ESP-IDF v{needed} (recipe.yaml); {idf_root} is {seen}. "
            f"Point a tree of v{needed} at the build with IDF_PATH.")


def _idf_runner(needed: str):
    import subprocess
    from .toolchain import _esp_idf_env as env

    root = env.find_idf_root_of(needed)
    if root is None:
        raise CompanionError(
            f"this image is built with ESP-IDF v{needed} (recipe.yaml) and none was found. "
            f"Install v{needed} and set IDF_PATH to it; the repository's own ESP-IDF "
            f"({env.IDF_REQUIRED_LABEL}) is not used for it.")
    python = env.idf_python(root)
    idf_py = root / "tools" / "idf.py"
    if python is None or not idf_py.exists():
        raise CompanionError(f"no idf.py under {root}")
    build_env = env.build_idf_env(root)

    def run(cmd, cwd):
        return subprocess.run(cmd, cwd=cwd, env=build_env).returncode
    return run, [str(python), str(idf_py)], root


# ---------------------------------------------------------------------------
# list and update, through the board's shell
# ---------------------------------------------------------------------------

@dataclass
class Line:
    id: str
    chip: str
    running: str
    pinned: str
    image: str
    recovery: str
    verdict: str


def parse_list(text: str) -> list:
    return [Line(**m.groupdict()) for m in
            (_LIST_LINE.match(ln.strip()) for ln in text.splitlines()) if m]


def list_companions(session, out=print) -> int:
    result = session.run("companion list", 30)
    if result.outcome != "ok" or result.status != 0:
        out(result.output.strip() or "companion list failed")
        return result.status or EXIT_FAIL
    lines = parse_list(result.output)
    if not lines:
        out("no companion reported")
        return EXIT_FAIL
    for ln in lines:
        out(f"{ln.id}: {ln.chip} running {ln.running}, pinned {ln.pinned}, image {ln.image}, "
            f"recovery {ln.recovery}, {ln.verdict}")
    return EXIT_OK


def _quote_reason(reason: str) -> str:
    if '"' in reason or "\n" in reason or "\\" in reason:
        raise CompanionError("the reason cannot contain a quote, a backslash or a newline")
    return f'"{reason}"'


def update(session, comp_id: str, *, dry_run=False, force=False, reason=None, confirm=input,
           out=print, reboot_budget=90.0) -> int:
    """The PC half of an update: dry run on the board, a typed confirmation, the apply, the
    wait for the reboot, the check. Exit 0 only when the companion runs the pinned version."""
    if force and not reason:
        out("ERROR: --force needs --reason \"<why>\"")
        return EXIT_USAGE
    force_args = f" --force --reason {_quote_reason(reason)}" if force else ""

    listed = session.run("companion list", 30)
    lines = parse_list(listed.output) if listed.outcome == "ok" else []
    line = next((ln for ln in lines if ln.id == comp_id), None)
    if line is None:
        out(listed.output.strip() or f"no companion '{comp_id}' reported by the board")
        return EXIT_FAIL

    plan = session.run(f"companion update {comp_id} --dry-run{force_args}", 120)
    out(plan.output.strip())
    if plan.outcome != "ok" or plan.status != 0:
        return plan.status or EXIT_FAIL
    if dry_run:
        return EXIT_OK

    answer = confirm(f"Type the companion id ({comp_id}) to update it: ")
    if answer.strip() != comp_id:
        out("not confirmed: nothing was sent")
        return EXIT_FAIL

    applied = session.run(f"companion update {comp_id} --yes{force_args}", 300)
    if applied.outcome == "ok" and applied.status not in (None, 0):
        out(applied.output.strip())
        return applied.status
    out(applied.output.strip())
    out("waiting for the board to restart")
    try:
        session.wait_reboot(reboot_budget)
    except Exception as exc:  # the port vanishing is the expected path; a hang is not
        out(f"ERROR: the board did not come back: {exc}")
        return EXIT_FAIL

    after = session.run("companion list", 30)
    now = next((ln for ln in parse_list(after.output) if ln.id == comp_id), None)
    if now is None:
        out(after.output.strip() or "the board did not report the companion after the restart")
        return EXIT_FAIL
    if now.running != line.pinned:
        out(f"ERROR: {comp_id} runs {now.running} after the update, not {line.pinned}: the "
            "update did not take")
        return EXIT_FAIL
    out(f"{comp_id} now runs {now.running}")
    return EXIT_OK


class BoardSession:
    """A `shell.Session` with the one method `update` needs beyond `run`."""

    def __init__(self, session):
        self._s = session

    def run(self, command, timeout):
        from . import shell
        try:
            return self._s.run(command, timeout)
        except shell.PortLost:
            return shell.RunResult("", None, "timeout")

    def wait_reboot(self, budget):
        s = self._s
        s._close_port()
        s.seams.sleep(3.0)
        s.open(budget)
        s.wait_prompt(budget)


def open_board(args):
    from . import shell
    seams = shell.make_seams()
    session = shell._session(args, seams)
    session.open()
    return BoardSession(session), session


def cmd_companion(args) -> int:
    sub = args.companion_cmd
    if sub == "build":
        try:
            return build(args.id)
        except CompanionError as exc:
            print(f"ERROR: {exc}", file=sys.stderr)
            return EXIT_FAIL
    from . import shell
    try:
        board, session = open_board(args)
    except shell.ShellError as exc:
        print(str(exc), file=sys.stderr)
        return EXIT_FAIL
    try:
        if sub == "list":
            return list_companions(board)
        try:
            return update(board, args.id, dry_run=args.dry_run, force=args.force,
                          reason=args.reason)
        except CompanionError as exc:
            print(f"ERROR: {exc}", file=sys.stderr)
            return EXIT_USAGE
    finally:
        session.__exit__(None, None, None)
