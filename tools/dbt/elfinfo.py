"""Pure parsing of binutils output for `dbt info`."""

_CATEGORIES = (
    ("text", (".text", ".literal")),
    ("data", (".data",)),
    ("rodata", (".rodata",)),
    ("bss", (".bss",)),
)


def section_footprint(readelf_sections: str) -> dict:
    """Sum the Size column of `readelf -S --wide` per footprint category.

    readelf prints the index as `[%2u]`, so `[ 1]` splits into two tokens while
    `[10]` is one; splitting after the closing bracket keeps the columns aligned
    whatever the index width.
    """
    totals = {name: 0 for name, _ in _CATEGORIES}
    for line in readelf_sections.splitlines():
        row = line.lstrip()
        if not row.startswith("["):
            continue
        close = row.find("]")
        if close < 0:
            continue
        cols = row[close + 1:].split()
        if len(cols) < 5:
            continue
        name = cols[0]
        try:
            size = int(cols[4], 16)
        except ValueError:
            continue
        if size == 0:
            continue
        for category, prefixes in _CATEGORIES:
            if name.startswith(prefixes):
                totals[category] += size
                break
    return totals
