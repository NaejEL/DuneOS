"""OSAL-03: an app carries no thread-local storage.

The loader gives an app no TLS block, so a `.tbss`/`.tdata` section or a TLS
relocation would be skipped silently and the code would read garbage. The app
libc is built without TLS; this gate catches the app's own `__thread` and any
stray archive member before the image is shipped.
"""

import re
import subprocess

from .constants import TLS_RELOC_PREFIXES, TLS_SECTIONS

_SECTION = re.compile(r"^\s*\[\s*\d+\]\s+(\S+)\s+\S+")
_RELOC = re.compile(r"^\s*[0-9a-fA-F]+\s+[0-9a-fA-F]+\s+(R_\w+)\b(.*)$")


def tls_violations(sections_text: str, relocs_text: str) -> list:
    """`readelf -S -W` and `readelf -r -W` output -> one line per offence."""
    found = []
    for line in sections_text.splitlines():
        m = _SECTION.match(line)
        if m and m.group(1).startswith(TLS_SECTIONS):
            found.append(f"section {m.group(1)}")
    for line in relocs_text.splitlines():
        m = _RELOC.match(line)
        if m and m.group(1).startswith(TLS_RELOC_PREFIXES):
            tail = m.group(2).split()
            symbol = tail[1] if len(tail) > 1 else "?"
            found.append(f"relocation {m.group(1)} against {symbol}")
    return found


def app_tls_violations(readelf, elf) -> list:
    def dump(flag):
        return subprocess.run([str(readelf), flag, "-W", str(elf)],
                              capture_output=True, text=True,
                              check=True).stdout
    return tls_violations(dump("-S"), dump("-r"))
