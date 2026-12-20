"""The "backward" colour of the M5Bala LED bars: each system theme's accent turned half a
turn round the OKLCh hue circle (OKLab (L, a, b) -> (L, -a, -b)), in linear 16-bit light.

The app keeps the result as a table (apps/user/bala/bala_led.c) instead of carrying OKLab code;
test_bala_led_back.py recomputes it with this module. Regenerate the table with
`PYTHONPATH=tools python3 -m dbt.tests.bala_led_back`.
"""

import sys

from dbt import icons

FALLBACK_ACCENT = 0x3B82F6  # BALA_LED_FALLBACK_ACCENT in apps/user/bala/bala_led_board.h

_M1 = ((0.4122214708, 0.5363325363, 0.0514459929),
       (0.2119034982, 0.6806995451, 0.1073969566),
       (0.0883024619, 0.2817188376, 0.6299787005))
_M2 = ((0.2104542553, 0.7936177850, -0.0040720468),
       (1.9779984951, -2.4285922050, 0.4505937099),
       (0.0259040371, 0.7827717662, -0.8086757660))
_M3 = ((4.0767416621, -3.3077115913, 0.2309699292),
       (-1.2684380046, 2.6097574011, -0.3413193965),
       (-0.0041960863, -0.7034186147, 1.7076147010))
_M4 = ((1.0, 0.3963377774, 0.2158037573),
       (1.0, -0.1055613458, -0.0638541728),
       (1.0, -0.0894841775, -1.2914855480))


def _lin(v8: int) -> float:
    v = v8 / 255.0
    return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4


def _mul(m, v):
    return [sum(m[i][j] * v[j] for j in range(3)) for i in range(3)]


def _cbrt(x: float) -> float:
    return x ** (1.0 / 3.0) if x > 0 else -((-x) ** (1.0 / 3.0))


def oklab_of(rgb24: int) -> list:
    lin = [_lin((rgb24 >> s) & 0xFF) for s in (16, 8, 0)]
    return _mul(_M2, [_cbrt(c) for c in _mul(_M1, lin)])


def _linear_of(lightness: float, a: float, b: float) -> list:
    cone = _mul(_M4, [lightness, a, b])
    return _mul(_M3, [c ** 3 for c in cone])


def _in_gamut(lin: list) -> bool:
    return all(-1e-9 <= c <= 1.0 + 1e-9 for c in lin)


def backward_rgb16(rgb24: int) -> tuple:
    """The half turn, gamut-mapped by lowering chroma at fixed lightness and hue."""
    lab = oklab_of(rgb24)
    lo, hi = 0.0, 1.0
    if _in_gamut(_linear_of(lab[0], -lab[1], -lab[2])):
        lo = 1.0
    else:
        for _ in range(60):
            mid = (lo + hi) / 2.0
            if _in_gamut(_linear_of(lab[0], -lab[1] * mid, -lab[2] * mid)):
                lo = mid
            else:
                hi = mid
    out = _linear_of(lab[0], -lab[1] * lo, -lab[2] * lo)
    return tuple(int(min(max(c, 0.0), 1.0) * 65535.0 + 0.5) for c in out)


def accents() -> list:
    """Every system theme's accent, then the fallback, each once, in table order."""
    seen = []
    for t in icons.load_themes():
        if t.accent not in seen:
            seen.append(t.accent)
    if FALLBACK_ACCENT not in seen:
        seen.append(FALLBACK_ACCENT)
    return seen


def table_rows() -> list:
    return [(a, *backward_rgb16(a)) for a in accents()]


if __name__ == "__main__":
    for a, r, g, b in table_rows():
        sys.stdout.write(f"    {{ 0x{a:06x}, {{ {r}, {g}, {b} }} }},\n")
