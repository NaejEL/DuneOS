"""PORT-INV-01: every ESP-IDF / FreeRTOS / Xtensa touchpoint, found by a scan.

Pure: the caller hands over tracked paths and a text reader (the git index in
`dbt port-inventory` and in the test, LEG-38). `project/port-inventory.md`
carries the file and its kinds, both checked against this scan, and the
judgement columns (interface, Phase 28 action), checked against a vocabulary.

Refinements made after the first scan: the FreeRTOS `port*` family is anchored
on a capital (`\\bport[A-Z]`), so DuneOS names such as `port_num` do not match;
every pattern carries a word boundary for the same reason.
"""

import fnmatch
import re

ROOTS = ("kernel/", "sdk/", "libdune/", "lib/", "arch/", "platform/", "tools/dbt/")
EXTRA_FILES = ("tools/duneos-bspgen.py", "CMakeLists.txt")
EXCLUDED = ("tools/dbt/tests/", "tools/dbt/port_inventory.py")

KINDS = ("api", "cfg", "inc", "isa", "rtos", "tool")
INTERFACES = ("OSAL", "HAL", "arch.cmake", "arch-ops", "toolchain-plugin",
              "abi", "none")
ACTIONS = ("keep", "port", "extract", "retarget", "defer-29")
NOTE_REQUIRED = ("port", "extract", "retarget")

DOC_PATH = "project/port-inventory.md"

_C_EXT = (".c", ".h")
_TOOL_EXT = (".py", ".cmake")

_INC = re.compile(
    r'^[ \t]*#[ \t]*include[ \t]*[<"][ \t]*(?:esp_|freertos/|driver/|hal/|soc/|rom/|xtensa/'
    r'|sdkconfig\.h|tusb|tinyusb|lwip/|nvs|spi_flash)', re.M)
_API = re.compile(
    r'\besp_\w+\s*\(|\(\s*\*\s*esp_\w+\s*\)|\bheap_caps_\w+|\besp_err_t\b|\bESP_OK\b|\bESP_FAIL\b'
    r'|\bESP_ERR_\w+|\bESP_ERROR_CHECK\b|\bIRAM_ATTR\b|\bDRAM_ATTR\b'
    r'|\bRTC_\w*_ATTR\b|\bEXT_RAM_\w*ATTR\b')
_RTOS = re.compile(
    r'\b(?:x|v|ux|pv|ul)(?:Task|Queue|Semaphore|Timer|EventGroup|StreamBuffer'
    r'|Ringbuffer|Port)[A-Z]\w*|\bport[A-Z]\w*'
    r'|\bpd(?:MS_TO_TICKS|TRUE|FALSE|PASS|FAIL)\b|\bconfig[A-Z][A-Z_]+\b'
    r'|\b\w+Handle_t\b|\bStatic\w+_t\b|\bTickType_t\b|\bBaseType_t\b')
_CFG = re.compile(
    r'\bCONFIG_(?:IDF|ESP|ESP32S3|FREERTOS|SPIRAM|SOC)\w*|\bESP_PLATFORM\b'
    r'|\bIDF_TARGET\w*|\bIDF_PATH\b|\bidf_component_register\b|sdkconfig')
_CMAKE_REQUIRES = re.compile(
    r'(?:\bPRIV_REQUIRES|\bREQUIRES|\bDUNEOS_KERNEL_REQUIRES)\b([^)]*)')
_COMPONENT = re.compile(
    r'(?:esp_\w+|espressif__\w+|driver|freertos|heap|spi_flash|nvs_flash'
    r'|tinyusb|lwip|soc|hal|xtensa|riscv|fatfs|vfs|pthread|bt)')
_ISA = re.compile(r'xtensa|\bxt_\w+|\bXtExcFrame\b|\bXCHAL_\w+|esp32s3',
                  re.I)
_TOOL = re.compile(
    r'idf\.py|esptool|espefuse|espsecure|esp-idf|\.duneos_idf|find_idf_root',
    re.I)


def _is_c(path):
    return path.endswith(_C_EXT)


def _is_tool_file(path):
    return path.endswith(_TOOL_EXT) or path.rsplit("/", 1)[-1] == "CMakeLists.txt"


def is_scanned(path):
    """In the scan set: tracked, under a root, of a scanned file type."""
    if path.startswith(EXCLUDED):
        return False
    if not (path.startswith(ROOTS) or path in EXTRA_FILES):
        return False
    name = path.rsplit("/", 1)[-1]
    return (_is_c(path) or _is_tool_file(path) or name.startswith("Kconfig")
            or name == "idf_component.yml")


def strip_c_comments(text):
    """Comments blanked, newlines and string literals kept, so line numbers
    survive."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        pair = text[i:i + 2]
        if pair == "/*":
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            out.append("".join("\n" if ch == "\n" else " "
                               for ch in text[i:end]))
            i = end
        elif pair == "//":
            end = text.find("\n", i)
            i = n if end < 0 else end
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def strip_hash_comments(text):
    return "\n".join("" if line.lstrip().startswith("#") else line
                     for line in text.split("\n"))


def _is_cmake(path):
    return path.endswith(".cmake") or path.rsplit("/", 1)[-1] == "CMakeLists.txt"


def strip_cmake_comments(text):
    return "\n".join(line.split("#", 1)[0] for line in text.split("\n"))


def _component_lines(text):
    """Lines naming an ESP-IDF component inside a REQUIRES list."""
    lines = set()
    for m in _CMAKE_REQUIRES.finditer(text):
        for tok in re.finditer(r"[\w.+-]+", m.group(1)):
            if _COMPONENT.fullmatch(tok.group()):
                lines.add(text.count("\n", 0, m.start(1) + tok.start()) + 1)
    return lines


def _lines_of(pattern, text):
    return sorted({text.count("\n", 0, m.start()) + 1
                   for m in pattern.finditer(text)})


def scan_text(path, text):
    """{kind: [line, ...]} for one file, comments ignored."""
    if _is_c(path):
        body = strip_c_comments(text)
    elif _is_cmake(path):
        body = strip_cmake_comments(text)
    else:
        body = strip_hash_comments(text)
    hits = {}
    if _is_c(path):
        hits["inc"] = _lines_of(_INC, body)
        hits["api"] = _lines_of(_API, body)
        hits["rtos"] = _lines_of(_RTOS, body)
    hits["cfg"] = _lines_of(_CFG, body)
    if _is_cmake(path):
        hits["cfg"] = sorted(set(hits["cfg"]) | _component_lines(body))
    hits["isa"] = _lines_of(_ISA, body)
    if _is_tool_file(path):
        hits["tool"] = _lines_of(_TOOL, body)
    if path.rsplit("/", 1)[-1] == "idf_component.yml":
        hits["cfg"] = sorted(set(hits["cfg"]) | {1})
    return {k: v for k, v in hits.items() if v}


def scan(paths, read):
    """{path: {kind: [lines]}} over the scanned subset of `paths`."""
    found = {}
    for path in sorted(paths):
        if is_scanned(path):
            hits = scan_text(path, read(path))
            if hits:
                found[path] = hits
    return found


def format_hits(found):
    return [f"{path}:{line}:{kind}"
            for path, hits in sorted(found.items())
            for kind, lines in sorted(hits.items())
            for line in lines]


_ROW = re.compile(r"^\|\s*`([^`]+)`\s*\|([^|]*)\|([^|]*)\|([^|]*)\|(.*)\|\s*$")


def parse_rows(doc):
    """[(path, kinds, interface, action, note)] from the doc's tables."""
    rows = []
    for line in doc.splitlines():
        m = _ROW.match(line)
        if m:
            path, kinds, iface, action, note = (g.strip() for g in m.groups())
            rows.append((path, tuple(k.strip() for k in kinds.split(",")
                                     if k.strip()), iface, action, note))
    return rows


def plan_section(doc):
    return doc.split("## Phase 28 plan", 1)[1] if "## Phase 28 plan" in doc else ""


def plan_paths(doc):
    return set(re.findall(r"`([^`]+)`", plan_section(doc)))


def expected_interface(path):
    if fnmatch.fnmatchcase(path, "arch/*/hal/*"):
        return "HAL"
    if (fnmatch.fnmatchcase(path, "kernel/duneos_kernel/src/osal_*.c")
            or path == "kernel/duneos_kernel/include/duneos/osal.h"):
        return "OSAL"
    if fnmatch.fnmatchcase(path, "tools/dbt/toolchain/*"):
        return "toolchain-plugin"
    if fnmatch.fnmatchcase(path, "arch/*/arch.cmake"):
        return "arch.cmake"
    return None


def vocabulary_problems(rows):
    problems = []
    for path, _kinds, iface, action, note in rows:
        if iface not in INTERFACES:
            problems.append(f"{path}: unknown interface '{iface}'")
        if action not in ACTIONS:
            problems.append(f"{path}: unknown action '{action}'")
        if action in NOTE_REQUIRED and not note:
            problems.append(f"{path}: action '{action}' needs a note")
        want = expected_interface(path)
        if want and iface != want:
            problems.append(f"{path}: interface must be '{want}', not '{iface}'")
    return problems


def check(doc, found):
    """Problems where the doc and the scan disagree; empty when they agree."""
    rows = parse_rows(doc)
    listed = {}
    problems = []
    for path, kinds, *_ in rows:
        if path in listed:
            problems.append(f"{path}: listed twice")
        listed[path] = tuple(sorted(kinds))
    for path in sorted(found.keys() - listed.keys()):
        problems.append(f"{path}: missing row (kinds {','.join(sorted(found[path]))})")
    for path in sorted(listed.keys() - found.keys()):
        problems.append(f"{path}: stale row (no hit, or not tracked)")
    for path in sorted(found.keys() & listed.keys()):
        want = tuple(sorted(found[path]))
        if want != listed[path]:
            extra = sorted(set(want) - set(listed[path]))
            gone = sorted(set(listed[path]) - set(want))
            problems.append(f"{path}: kinds differ, add {extra or '-'}, "
                            f"remove {gone or '-'}")
    problems += vocabulary_problems(rows)
    return problems
