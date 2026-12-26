import enum
import functools
import hashlib
import json
import os
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

from .constants import (APP_BUILD_DIR, APP_ELF_NAME, DUNEOS_ROOT, MANIFEST_SECTION,
                        SDK_INCLUDE, SDK_DIR, LIBDUNE_DIR, APP_STD_INCLUDE,
                        RISCV_FLOAT_ABI_EFLAGS, fpu_save_bytes, riscv_float_abi)
from . import board_facts, board_record
from .manifest import load_manifest, validate_manifest
from .relocprune import (FLOAT_ABI_NAMES, prune_noop_relocs, riscv_float_abi_flags,
                         unsupported_relocs)


def run(cmd: list, capture: bool = False) -> str:
    cmd = [str(c) for c in cmd]
    try:
        result = subprocess.run(cmd, check=True, capture_output=capture, text=True)
        return result.stdout if capture else ""
    except subprocess.CalledProcessError as e:
        if capture and e.stderr:
            print(e.stderr, file=sys.stderr)
        sys.exit(f"ERROR: command failed: {' '.join(cmd)}")
    except FileNotFoundError:
        sys.exit(f"ERROR: executable not found: {cmd[0]}")


def libdune_build_dir(arch: str, cflags: list) -> Path:
    key = hashlib.sha1("\0".join(cflags).encode()).hexdigest()[:8]
    return LIBDUNE_DIR / "build" / f"{arch}-{key}"


def build_libdune(plugin, arch: str, board_cfg: dict, tc: dict) -> Path:
    """Build libdune.a for the given arch, returning the path to the archive.

    Uses mtime-based caching: rebuilds only when a source or kernel header is
    newer than the cached archive.  Cache: libdune/build/{arch}-{flags}/libdune.a,
    the directory named after the compile flags so an archive built with other
    flags (e.g. without per-function sections) is never reused.
    """
    cflags = plugin.cflags(board_cfg, tc)
    lib_dir = libdune_build_dir(arch, cflags)
    lib_dir.mkdir(parents=True, exist_ok=True)
    lib_path = lib_dir / "libdune.a"

    sources = sorted((LIBDUNE_DIR / "src").glob("*.c"))
    if not sources:
        sys.exit("ERROR: libdune/src/ has no .c files")

    # Cache: skip rebuild if archive is newer than all sources, duneos/ headers
    # and the app libc it was compiled against.
    if lib_path.exists():
        archive_mtime = lib_path.stat().st_mtime
        from . import applibc
        candidates = (list(sources) + sorted((SDK_INCLUDE / "duneos").glob("*.h"))
                      + [applibc.ensure(tc, cflags).archive])
        if all(f.stat().st_mtime <= archive_mtime for f in candidates):
            return lib_path

    cc = tc["cc"]
    ar = tc.get("ar") or Path(str(cc)).parent / Path(str(cc)).name.replace("gcc", "ar")

    includes = [f"-I{SDK_INCLUDE}"]

    objects = []
    for src in sources:
        obj = lib_dir / (src.stem + ".o")
        compile_cmd = [str(cc)] + cflags + includes + ["-c", str(src), "-o", str(obj)]
        print(f"  CC [libdune]  {src.name}")
        run(compile_cmd)
        objects.append(obj)

    if lib_path.exists():
        lib_path.unlink()
    ar_cmd = [str(ar), "rcs", str(lib_path)] + [str(o) for o in objects]
    print(f"  AR [libdune]  libdune.a")
    run(ar_cmd)

    return lib_path


#: The loader and libappmeta both refuse a manifest section over this many bytes
#: (the NUL included), so an `icon_svg` that fits its own 2 KB can still be one
#: too many once the rest of the manifest is added.
MANIFEST_MAX_BYTES = 4096


def source_include_dir(path: Path):
    """The `include/` sibling of a source file, when it has one.

    sdk/display/gfx.c -> sdk/display/include; lib/elf/elf_parse.c ->
    lib/elf/include. Returns None otherwise.
    """
    inc = Path(path).parent / "include"
    return inc if inc.is_dir() else None


def _resolve_under(base: Path, rest: str, prefix: str) -> Path:
    """Join `rest` under `base`, refusing anything that leaves `base`.

    A prefix names a tree, so `$ROOT/../x.c` or `$ROOT//etc/x.c` is an
    authoring error, not a source outside the repository to be compiled in:
    normalised here rather than left for the compiler to open. Lexical on
    purpose — the entry need not exist yet, and the caller reports a missing
    file separately.
    """
    path = Path(os.path.normpath(base / rest))
    if path != base and not path.is_relative_to(base):
        sys.exit(f"ERROR: source entry '{prefix}{rest}' resolves to {path}, "
                 f"outside {base}")
    return path


def resolve_source(entry, app_dir: Path) -> Path:
    """Resolve one duneos.yaml `sources:` entry to a path.

    `$SDK/` is sdk/, `$ROOT/` is the repository root, anything else is
    app-relative. `$ROOT/` exists for the shared pure units under lib/, which
    belong to neither the kernel tree nor the SDK tree (ADR 043) and are
    therefore reachable through no other prefix. Both prefixes are bounded to
    the tree they name.
    """
    entry = str(entry)
    if entry.startswith("$SDK/"):
        return _resolve_under(SDK_DIR, entry[len("$SDK/"):], "$SDK/")
    if entry.startswith("$ROOT/"):
        return _resolve_under(DUNEOS_ROOT, entry[len("$ROOT/"):], "$ROOT/")
    return Path(app_dir) / entry


def resolve_sources(entries, app_dir: Path):
    """(paths, include_dirs) for a list of `sources:` entries, in order."""
    paths, includes = [], []
    for entry in entries:
        path = resolve_source(entry, app_dir)
        paths.append(path)
        inc = source_include_dir(path)
        if inc is not None and inc not in includes:
            includes.append(inc)
    return paths, includes


class BuildStatus(enum.Enum):
    BUILT   = "built"
    SKIPPED = "skipped"
    FAILED  = "failed"


@dataclass(frozen=True)
class BuildResult:
    status: BuildStatus
    reason: str = ""

    @property
    def built(self) -> bool:
        return self.status is BuildStatus.BUILT

    @property
    def skipped(self) -> bool:
        return self.status is BuildStatus.SKIPPED

    @property
    def failed(self) -> bool:
        return self.status is BuildStatus.FAILED

    def __bool__(self):
        # A skip is neither success nor failure; truth-testing a result is how
        # a skip used to be reported as "Build OK", so it is refused outright.
        raise TypeError("BuildResult has three outcomes; test .built, "
                        ".skipped or .failed")


BUILT  = BuildResult(BuildStatus.BUILT)
FAILED = BuildResult(BuildStatus.FAILED)


def skip_reason(exc: Exception, board_cfg: dict) -> str:
    board_name = board_cfg.get("board", {}).get("name")
    if board_name:
        return f"{exc} [board '{board_name}']"
    return f"{exc} [no board selected — see the .duneos_board warning]"


DBT_ONLY_FIELDS = ("optional_capabilities", "description", "heap_size_psram", "stack_size_psram",
                   "data")


def embedded_manifest(manifest: dict, arch: str, board_cfg: dict | None = None) -> dict:
    """The manifest as the kernel sees it: dbt-only build hints dropped (the
    kernel has no use for them), plus the arch so it can reject cross-arch
    binaries. On a board with room the `heap_size_psram` hint is the heap pool (board_facts.large_pool)."""
    out = {k: v for k, v in manifest.items() if k not in DBT_ONLY_FIELDS}
    if "heap_size_psram" in manifest:
        pool = board_facts.large_pool((board_cfg or {}).get("board", {}), manifest["heap_size_psram"])
        if pool:
            out["heap_size"] = pool
    out["arch"] = arch
    return out


def link_pure_libc(elf: Path, build_dir: Path, plugin, tc: dict, cflags: list,
                   board_cfg: dict, libdune: Path | None = None,
                   relink_first=None) -> list:
    """POSIX-02: relink `elf` with the libc/libgcc members it imports and the
    kernel does not export. Returns the member names linked in. `libdune` is
    the archive of pass 1: a libc member that needs the app's `getenv` or lock
    layer takes it from there (POSIX-03 slice B). `relink_first(names)` redoes
    pass 1 keeping those names: the section collection of pass 1 dropped the
    libdune functions the app did not name (`getenv` beside `setenv`), and a
    libc member that needs one cannot take the object again."""
    from . import purelibc
    from .symcheck import (SYMBOLS_C, board_configs, defined_symbols,
                           exported_names, undefined_symbols)
    if not all(k in tc for k in ("cc", "nm", "ar", "readelf")):
        return []
    libc_a, libgcc_a = purelibc.archives_for(tc, cflags)
    if libc_a is None and libgcc_a is None:
        return []
    exported = exported_names((DUNEOS_ROOT / SYMBOLS_C).read_text(),
                              board_configs(board_cfg.get("board", {})))
    libc = purelibc.index_archive(tc, libc_a) if libc_a else None
    libgcc = purelibc.index_archive(tc, libgcc_a) if libgcc_a else None
    dune = (purelibc.index_archive(tc, libdune)
            if libdune and libdune.is_file() else None)
    policy = purelibc.load_policy()
    conflicts: set = set()
    data = elf.read_bytes()
    chosen = purelibc.select_members(undefined_symbols(data),
                                     defined_symbols(data), exported,
                                     policy, libc, libgcc, dune, conflicts)
    if conflicts and relink_first is not None:
        relink_first(sorted(conflicts))
        data = elf.read_bytes()
        chosen = purelibc.select_members(undefined_symbols(data),
                                         defined_symbols(data), exported,
                                         policy, libc, libgcc, dune)
    if not chosen:
        return []
    objs = purelibc.extract(tc, chosen, build_dir / "purelibc")
    first = build_dir / "app.pass1.elf"
    elf.replace(first)
    print(f"  LD  {elf.name}  (+ libc: {', '.join(sorted(chosen))})")
    # No gc here: pass 1 already dropped what nothing reaches, and its merged
    # `.data` (which holds __duneos_api_ptr) has no relocation pointing at it.
    relink = [f for f in plugin.ldflags(board_cfg) if f != "-Wl,--gc-sections"]
    run([str(tc["cc"])] + cflags + relink
        + [str(first)] + [str(o) for o in objs] + ["-o", str(elf)])
    first.unlink()
    return sorted(chosen)


def check_app_tls(elf: Path, tc: dict) -> bool:
    """OSAL-03 post-link gate; deletes the ELF when it carries TLS, which the
    loader would skip silently (an app has no TLS block)."""
    from .tlsgate import app_tls_violations
    bad = app_tls_violations(tc["readelf"], elf)
    for what in bad:
        print(f"  ERROR: {what}: an app has no thread-local storage "
              f"(no `__thread`, no TLS member of a libc archive)",
              file=sys.stderr)
    if bad:
        elf.unlink()
    return not bad


def imports_need_absent_driver(elf: Path, board_cfg: dict) -> list:
    """The imports of `elf` the kernel exports only behind a driver this board lacks:
    an app for a WiFi board built on a board with no radio is not applicable there, it
    is not a gap in the export table."""
    from .symcheck import (SYMBOLS_C, ElfFormatError, board_configs,
                           missing_for_absent_driver)
    try:
        return missing_for_absent_driver(
            elf.read_bytes(), (DUNEOS_ROOT / SYMBOLS_C).read_text(),
            board_configs(board_cfg.get("board", {})))
    except ElfFormatError:
        return []


def check_app_imports(elf: Path, board_cfg: dict, permissions: int = 0) -> bool:
    """LOADER-01 post-link gate; deletes the ELF when it imports an unexported
    name or one whose permission bit the manifest lacks."""
    from .symcheck import (ABI_H, SYMBOLS_C, ElfFormatError, board_configs,
                           check_elf, check_elf_permissions)
    configs = board_configs(board_cfg.get("board", {}))
    try:
        missing = check_elf(elf, DUNEOS_ROOT / SYMBOLS_C, configs)
        denied = check_elf_permissions(elf, DUNEOS_ROOT / SYMBOLS_C,
                                       DUNEOS_ROOT / ABI_H, permissions, configs)
    except ElfFormatError as e:
        print(f"  ERROR: cannot read the imports of {elf.name}: {e}",
              file=sys.stderr)
        return False
    if missing or denied:
        for name in missing:
            print(f"  ERROR: imports '{name}', which the kernel does not "
                  f"export (symbols.c) - the loader would refuse this app",
                  file=sys.stderr)
        for name, token in denied:
            print(f"  ERROR: imports '{name}', which needs {token}, missing "
                  f"from `permissions` in duneos.yaml - the loader would "
                  f"refuse this app", file=sys.stderr)
        elf.unlink()
        return False
    return True


# Sections the loader never reads: classify_section ignores everything that is
# not SHF_ALLOC .text/.literal/.rodata/.data/.bss, and relocation targets are
# checked against that. .xt.prop and its .rela alone were a third of a .dap.
STRIP_SECTIONS = (".comment", ".xtensa.info", ".xt.lit", ".xt.prop",
                  ".rela.xt.lit", ".rela.xt.prop")


def strip_cmd(objcopy, elf: Path) -> list[str]:
    """--strip-unneeded keeps every global and every local a relocation names,
    so the symbols the loader resolves (imports, exports, app_main) survive."""
    cmd = [str(objcopy), "--strip-unneeded"]
    for name in STRIP_SECTIONS:
        cmd += ["-R", name]
    return cmd + [str(elf)]


def strip_app_elf(elf: Path, objcopy) -> bool:
    # Before objcopy: a symbol only a dropped entry named is then "unneeded".
    pruned, dropped = prune_noop_relocs(elf.read_bytes())
    elf.write_bytes(pruned)
    if dropped:
        print(f"  [relocs] {dropped} entries dropped (proved unchanged)")
    try:
        run(strip_cmd(objcopy, elf))
    except SystemExit:
        return False
    return True


def check_app_float_abi(elf: Path, cpu: str) -> bool:
    """The kernel and every app of a RISC-V cpu share one float ABI: an image built for another
    reads its float arguments from registers the kernel does not fill. Deletes the ELF."""
    got = riscv_float_abi_flags(elf.read_bytes())
    want = RISCV_FLOAT_ABI_EFLAGS[riscv_float_abi(cpu)]
    if got is None or got == want:
        return True
    print(f"  ERROR: float ABI '{FLOAT_ABI_NAMES[got]}' in {elf.name}, but {cpu} apps are "
          f"'{FLOAT_ABI_NAMES[want]}' (-mabi={riscv_float_abi(cpu)}): the loader would refuse it",
          file=sys.stderr)
    elf.unlink()
    return False


def check_app_relocs(elf: Path) -> bool:
    """LOADER-02 post-strip gate: deletes the ELF when it carries a relocation
    type the loader would refuse (it never applies one it does not know)."""
    bad = unsupported_relocs(elf.read_bytes())
    for rtype, section, offset in bad:
        print(f"  ERROR: relocation type {rtype} in {section} at offset "
              f"0x{offset:x} is not one the loader applies - it would refuse "
              f"this app", file=sys.stderr)
    if bad:
        elf.unlink()
    return not bad


@functools.lru_cache(maxsize=1)
def build_id() -> str:
    """The git short hash of the tree an app is built from, `+dirty` when it has uncommitted changes.
    A recording header carries it, so a run file says which code balanced the robot."""
    def git(*args):
        return subprocess.run(["git", "-C", str(DUNEOS_ROOT), *args], capture_output=True, text=True)
    try:
        head = git("rev-parse", "--short", "HEAD")
        if head.returncode != 0:
            return "unknown"
        dirty = git("status", "--porcelain", "--untracked-files=no")
        return head.stdout.strip() + ("+dirty" if dirty.returncode == 0 and dirty.stdout.strip() else "")
    except OSError:
        return "unknown"


def build_single(app_dir: Path, plugin, arch: str, cpu: str, board_cfg: dict,
                 tc: dict) -> BuildResult:
    build_dir = app_dir / APP_BUILD_DIR
    build_dir.mkdir(exist_ok=True)

    try:
        manifest = load_manifest(app_dir)
        validate_manifest(manifest)
    except SystemExit as e:
        print(f"  ERROR: {e}", file=sys.stderr)
        return FAILED

    cc     = tc["cc"]
    cflags = plugin.cflags(board_cfg, tc)

    sources = sorted(app_dir.glob("*.c")) + sorted(app_dir.glob("src/*.c"))

    # Board-aware header generation (ADR 015 Pattern 2). Generates
    # <build_dir>/_board.h from the active board.yaml + this app's
    # capabilities, and exposes it via `-I<build_dir>` so apps can
    # `#include <duneos/board.h>` (which alias-includes _board.h).
    from .boardgen import write_to as _boardgen_write
    _boardgen_write(build_dir, board_cfg,
                    board_cfg.get("board", {}).get("name", "unknown"),
                    manifest.get("capabilities", []))

    # Capability resolution (ADR 014): apps declare needs, dbt picks the
    # board-specific source files. Resolved sources are treated identically
    # to manually-declared `sources:` entries below — they auto-pick up the
    # adjacent include/ directory.
    extra_includes = set()
    from .capabilities import resolve as _resolve_caps, CapabilityNotApplicable
    try:
        resolved = _resolve_caps(manifest.get("capabilities", []), board_cfg,
                                 SDK_DIR,
                                 manifest.get("optional_capabilities", []))
    except CapabilityNotApplicable as e:
        # The board lacks the capability or serves it from the kernel: nothing
        # to build. A skip, not a success — there is no ELF (clear any stale
        # one so flashimg won't ship it).
        stale = build_dir / "app.elf"
        if stale.exists():
            stale.unlink()
        reason = skip_reason(e, board_cfg)
        print(f"  SKIPPED {reason}")
        return BuildResult(BuildStatus.SKIPPED, reason)
    for p in resolved:
        sources.append(p)
        sdk_inc = source_include_dir(p)
        if sdk_inc is not None:
            extra_includes.add(sdk_inc)

    # Extra sources declared in duneos.yaml — $SDK/ and $ROOT/ prefixes, each
    # auto-picking up its include/ sibling.
    try:
        extra_paths, extra_incs = resolve_sources(manifest.get("sources", []), app_dir)
    except SystemExit as e:
        print(f"  {e}", file=sys.stderr)
        return FAILED
    for p in extra_paths:
        if not p.exists():
            print(f"  ERROR: source not found: {p}", file=sys.stderr)
            return FAILED
        sources.append(p)
    extra_includes.update(extra_incs)

    if not sources:
        print(f"  ERROR: no .c files in {app_dir}", file=sys.stderr)
        return FAILED

    includes = [f"-I{SDK_INCLUDE}", f"-I{APP_STD_INCLUDE}", f"-I{build_dir}", f"-I{app_dir}"]
    for inc in sorted(extra_includes):
        includes.append(f"-I{inc}")

    # Static stack-usage instrumentation (.su frame sizes + .ci call graph) so
    # dbt can COMPUTE the app's stack instead of trusting the manifest. Cheap,
    # compile-time only, no effect on the emitted code.
    stack_flags = ["-fstack-usage", "-fcallgraph-info=su"]

    # Compile the app + SDK sources first — this produces the .ci files the
    # stack analysis needs. The manifest (which carries the computed stack) is
    # generated and compiled afterwards, once we know the size.
    # The app's own name, for DUNEOS_SHARE_PATH. Never reaches the libdune archive,
    # whose cache key is the flag set alone.
    name_define = f"-DDUNEOS_APP_NAME={json.dumps(str(manifest['name']))}"
    id_define = f"-DDUNEOS_BUILD_ID={json.dumps(build_id())}"
    objects = []
    for src in sources:
        obj = build_dir / (src.stem + ".o")
        compile_cmd = ([str(cc)] + cflags + [name_define, id_define] + includes + stack_flags
                       + ["-c", str(src), "-o", str(obj)])
        print(f"  CC  {src.name}")
        try:
            run(compile_cmd)
        except SystemExit:
            return FAILED
        objects.append(obj)

    # --- Stack auto-sizing (ADR 029): dbt owns the stack, not the manifest ---
    from .stackusage import analyze as _stack_analyze, recommend as _stack_recommend
    analysis = _stack_analyze(build_dir)
    auto, reason = _stack_recommend(analysis, fpu_save_bytes(cpu))
    manual = int(manifest.get("stack_size", 0))   # optional override / fallback
    if "stack_size_psram" in manifest and int(
            ((board_cfg or {}).get("board", {}).get("psram_size_mb", 0)) or 0) > 0:
        manual = int(manifest["stack_size_psram"])
    if auto is not None:
        final_stack = max(auto, manual)
        if manual and manual > auto:
            print(f"  [stack] computed {auto} B (worst-case {analysis['worst']}+reserve); "
                  f"manifest overrides to {manual} B ({100*auto//manual}% needed)")
        else:
            print(f"  [stack] computed {final_stack} B "
                  f"(own-code worst-case {analysis['worst']} B + reserve)")
    else:
        # Could not size safely (recursion / no entry): keep the manual value,
        # or a safe default if none was given.
        final_stack = manual if manual else 8192
        print(f"  [stack] could not auto-size ({reason}) — using {final_stack} B")
    manifest["stack_size"] = final_stack

    # Embed the (now stack-resolved) manifest as a JSON string in its ELF section.
    # dbt-only fields (DBT_ONLY_FIELDS) do not travel in the binary.
    manifest_json = json.dumps(embedded_manifest(manifest, arch, board_cfg),
                               separators=(",", ":"))
    if len(manifest_json) + 1 > MANIFEST_MAX_BYTES:
        print(f"  ERROR: the embedded manifest is {len(manifest_json) + 1} bytes, over "
              f"the loader's {MANIFEST_MAX_BYTES} byte bound (a long icon_svg?)",
              file=sys.stderr)
        return FAILED
    manifest_c = build_dir / "_manifest.c"
    manifest_c.write_text(
        f'__attribute__((section("{MANIFEST_SECTION}"), used))\n'
        f'const char _duneos_manifest[] = {json.dumps(manifest_json)};\n'
    )
    manifest_obj = build_dir / "_manifest.o"
    print("  CC  _manifest.c")
    try:
        run([str(cc)] + cflags + includes + ["-c", str(manifest_c), "-o", str(manifest_obj)])
    except SystemExit:
        return FAILED
    objects.append(manifest_obj)

    libdune = build_libdune(plugin, arch, board_cfg, tc)

    elf = build_dir / APP_ELF_NAME

    def link_first(keep=()):
        run([str(cc)] + cflags + plugin.ldflags(board_cfg)
            + [f"-Wl,--undefined={n}" for n in keep]
            + [str(o) for o in objects] + [str(libdune)] + ["-o", str(elf)])

    print(f"  LD  {elf.name}")
    try:
        link_first()
        link_pure_libc(elf, build_dir, plugin, tc, cflags, board_cfg,
                       libdune, link_first)
    except SystemExit:
        return FAILED

    if not check_app_tls(elf, tc):
        return FAILED

    needs_driver = imports_need_absent_driver(elf, board_cfg)
    if needs_driver:
        elf.unlink()
        reason = skip_reason(
            CapabilityNotApplicable(
                f"imports {', '.join(needs_driver)}, which the kernel exports only "
                f"when the board enables the WiFi or USB CDC driver"), board_cfg)
        print(f"  SKIPPED {reason}")
        return BuildResult(BuildStatus.SKIPPED, reason)

    if not check_app_imports(elf, board_cfg,
                             int(manifest.get("permissions", 0))):
        return FAILED

    if not strip_app_elf(elf, tc["objcopy"]):
        return FAILED

    if arch == "riscv32" and not check_app_float_abi(elf, cpu):
        return FAILED

    if not check_app_relocs(elf):
        return FAILED

    board_record.write(build_dir, board_cfg.get("board", {}).get("name", "unknown"))
    print(f"  OK  {elf.stat().st_size} bytes")
    return BUILT


def clean_single(app_dir: Path) -> None:
    import shutil
    from .constants import DUNEOS_ROOT
    build_dir = app_dir / APP_BUILD_DIR
    if build_dir.exists():
        shutil.rmtree(build_dir)
        print(f"  cleaned  {app_dir.relative_to(DUNEOS_ROOT)}")
