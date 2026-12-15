#!/usr/bin/env python3
"""ICONS-03 prototype driver: host harness, host tests, xtensa size.

    python3 tools/iconproto/build.py png  <output-dir>   render the PNG set
    python3 tools/iconproto/build.py test                build and run the host suites
    python3 tools/iconproto/build.py size [<work-dir>]   xtensa -Os object size + undefined symbols

The PNGs go to <output-dir>, outside the tree: they are never committed.
"""

import glob
import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
THEME_TABLE = ROOT / "sdk" / "ui" / "include" / "duneos" / "ui_themes_table.h"
INCLUDES = [f"-I{HERE}", f"-I{ROOT / 'third_party' / 'nanosvg'}", f"-I{ROOT / 'tests' / 'host'}",
            f"-I{ROOT / 'sdk' / 'ui' / 'include'}"]
LIB_SRC = ["icon_svg.c", "icon_render.c", "icon_raster.c"]
WARN = ["-Wall", "-Wextra", "-Werror", "-Wdouble-promotion"]
DOUBLE_HELPERS = ("__muldf3", "__adddf3", "__divdf3", "__subdf3", "__extendsfdf2", "__truncdfsf2")


def run(cmd, **kw):
    print("+ " + " ".join(str(c) for c in cmd), flush=True)
    return subprocess.run([str(c) for c in cmd], **kw)


def theme_names():
    """The eleven system themes, read from the table the SDK and dbt share."""
    import re
    return re.findall(r'UI_THEME_ROW\(\s*"([^"]+)"', THEME_TABLE.read_text(encoding="utf-8"))


def host_cc():
    cc = os.environ.get("CC") or "gcc"
    if not shutil.which(cc):
        sys.exit(f"iconproto: host compiler '{cc}' not found")
    return cc


def cmd_png(out_dir):
    out = Path(out_dir).resolve()
    if (ROOT in out.parents or out == ROOT) and ROOT / ".harness" not in out.parents:
        sys.exit("iconproto: the output directory must be outside the tree (or under the git-ignored .harness/)")
    for theme in theme_names():
        (out / "icons" / theme).mkdir(parents=True, exist_ok=True)
    exe = out / "iconproto"
    srcs = [HERE / s for s in LIB_SRC + ["harness.c", "png_out.c"]]
    rc = run([host_cc(), "-std=c17", "-O2", *WARN, *INCLUDES, *srcs, "-o", exe]).returncode
    if rc:
        return rc
    rc = run([exe, out]).returncode
    if rc == 0:
        print(f"PNGs written under {out}")
    return rc


def cmd_test():
    out = ROOT / ".harness" / "tmp" / "iconproto-test"
    out.mkdir(parents=True, exist_ok=True)
    rc = 0
    for name in ("test_icon_svg", "test_icon_render"):
        exe = out / name
        srcs = [HERE / f"{name}.c"] + [HERE / s for s in LIB_SRC]
        r = run([host_cc(), "-std=c17", "-O1", "-g", *WARN, *INCLUDES, *srcs, "-o", exe]).returncode
        if r == 0:
            r = run([exe]).returncode
        rc |= r
    return rc


def find_xtensa():
    sys.path.insert(0, str(ROOT / "tools"))
    try:
        from dbt.toolchain.esp_idf import find_compiler
        return find_compiler("xtensa-esp32s3", "esp32s3")
    except (Exception, SystemExit):
        pass
    for gcc in sorted(glob.glob(str(Path.home() / ".espressif/tools/xtensa-esp-elf/*/xtensa-esp-elf/bin/xtensa-esp32s3-elf-gcc")), reverse=True):
        bin_dir = Path(gcc).parent
        return {"cc": Path(gcc), "nm": bin_dir / "xtensa-esp32s3-elf-nm"}
    sys.exit("iconproto: xtensa-esp32s3-elf-gcc not found (see tools/dbt/toolchain/esp_idf.py)")


def cmd_size(work):
    tools = find_xtensa()
    cc = Path(tools["cc"])
    nm = Path(tools["nm"])
    size = cc.with_name(cc.name.replace("gcc", "size"))
    work = Path(work).resolve() if work else ROOT / ".harness" / "tmp" / "iconproto-size"
    work.mkdir(parents=True, exist_ok=True)
    objs = []
    for s in LIB_SRC:
        obj = work / (Path(s).stem + ".o")
        r = run([cc, "-std=c17", "-Os", "-mlongcalls", "-ffunction-sections", "-fdata-sections",
                 "-Wall", "-Wextra", "-Wdouble-promotion", *INCLUDES, "-c", HERE / s, "-o", obj])
        if r.returncode:
            return r.returncode
        objs.append(obj)
    run([size, *objs])
    defined, undefined = set(), set()
    for obj in objs:
        txt = subprocess.run([str(nm), str(obj)], capture_output=True, text=True, check=True).stdout
        for line in txt.splitlines():
            parts = line.split()
            if len(parts) == 2 and parts[0] == "U":
                undefined.add(parts[1])
                print(f"  {obj.name}: needs {parts[1]}")
            elif len(parts) == 3 and parts[1] in "TtDdBbRr":
                defined.add(parts[2])
    external = sorted(undefined - defined)
    print("undefined symbols:", " ".join(external) if external else "(none)")
    doubles = [s for s in external if s in DOUBLE_HELPERS]
    print("double-precision helpers:", " ".join(doubles) if doubles else "none")
    return 1 if doubles else 0


def main(argv):
    if len(argv) >= 2 and argv[1] == "png" and len(argv) == 3:
        return cmd_png(argv[2])
    if len(argv) == 2 and argv[1] == "test":
        return cmd_test()
    if len(argv) >= 2 and argv[1] == "size" and len(argv) <= 3:
        return cmd_size(argv[2] if len(argv) == 3 else None)
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
