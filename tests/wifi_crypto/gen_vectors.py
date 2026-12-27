"""Writes cases.h: big number and P-256 cases computed with Python's integers, and the ones of Project Wycheproof
(wycheproof.txt). A case is one line of text: an operation, its operands in hexadecimal, the expected result.
"""
import random
import sys
from pathlib import Path

P = 0xFFFFFFFF00000001000000000000000000000000FFFFFFFFFFFFFFFFFFFFFFFF
N = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
B = 0x5AC635D8AA3A93E7B3EBBD55769886BC651D06B0CC53B0F63BCE3C3E27D2604B
G = (0x6B17D1F2E12C4247F8BCE6E563A440F277037D812DEB33A0F4A13945D898C296,
     0x4FE342E2FE1A7F9B8EE7EB4A7C0F9E162BCE33576B315ECECBB6406837BF51F5)
BIG = 1 << 384


def add(a, b):
    if a is None or b is None:
        return b if a is None else a
    (x1, y1), (x2, y2) = a, b
    if x1 == x2 and (y1 + y2) % P == 0:
        return None
    s = (3 * x1 * x1 - 3) * pow(2 * y1, -1, P) if a == b else (y2 - y1) * pow(x2 - x1, -1, P)
    x3 = (s * s - x1 - x2) % P
    return x3, (s * (x1 - x3) - y1) % P


def mul(k, a):
    r = None
    while k:
        if k & 1:
            r = add(r, a)
        a, k = add(a, a), k >> 1
    return r


def h(v, size=32):
    return v.to_bytes(size, "big").hex()


def pt(p):
    return "00" * 64 if p is None else h(p[0]) + h(p[1])


def cases(rounds, seed=6):
    rng = random.Random(seed)
    edges = [0, 1, 2, 3, 0xFFFFFFFF, 1 << 32, 1 << 255, P - 1, P, P + 1, N - 1, N, N + 1, (1 << 256) - 1]
    values = edges + [rng.getrandbits(256) for _ in range(rounds)]
    wide = [1 << 256, BIG - 1, N << 128, P << 127] + [rng.getrandbits(384) for _ in range(rounds)]
    for a in values + wide:
        for m in (P, N, N - 1):
            yield "mod", h(a, 48), h(m), h(a % m)
        for m in (P, N):
            yield "inv", h(a, 48), h(m), h(pow(a, -1, m)) if a % m else "-"
        yield "leg", h(a, 48), str(0 if a % P == 0 else 1 if pow(a, (P - 1) // 2, P) == 1 else -1)
        yield "ysq", h(a, 48), h((a ** 3 - 3 * a + B) % P)
        for e in (0, 1, 3, P - 2, (P - 1) // 2, (P + 1) // 4):
            yield "exp", h(a, 48), h(e), h(P), h(pow(a, e, P))
        b = rng.choice(values + wide)
        for m in (P, N):
            yield "mul", h(a, 48), h(b, 48), h(m), h(a * b % m)
            yield "adm", h(a, 48), h(b, 48), h(m), h((a + b) % m)
        yield "add", h(a, 48), h(b, 48), h(a + b, 48) if a + b < BIG else "-"
        yield "sub", h(a, 48), h(b, 48), h(a - b, 48) if a >= b else "-"
        yield "cmp", h(a, 48), h(b, 48), str((a > b) - (a < b))
        s = rng.randrange(0, 384)
        yield "shr", h(a, 48), str(s), h(a >> s, 48)
    points = [G, (G[0], P - G[1])] + [mul(rng.randrange(1, N), G) for _ in range(rounds // 2)]
    for q in points:
        for k in [1, 2, 3, N - 1, N - 2, N - 3, 1 << 255] + [rng.randrange(1, N) for _ in range(3)]:
            yield "smul", pt(q), h(k), pt(mul(k, q))
        for k in (0, N, N + 1, (1 << 256) - 1):
            yield "smul", pt(q), h(k), "-"
        for r in (q, (q[0], P - q[1]), rng.choice(points), None):
            yield "padd", pt(q), pt(r), pt(add(q, r))
            yield "padd", pt(r), pt(q), pt(add(q, r))
        yield "pbin", pt(q), "1"
        yield "pbin", h(q[0]) + h((q[1] + 1) % P), "0"
        yield "pbin", h(q[1]) + h(q[0]), "0"
    small = next(x for x in range(P) if pow(x ** 3 - 3 * x + B, (P - 1) // 2, P) == 1)
    y = pow(small ** 3 - 3 * small + B, (P + 1) // 4, P)
    yield "pbin", h(small) + h(y), "1"
    yield "pbin", h(small + P) + h(y), "0"    # the same point with a coordinate above p
    yield "pbin", h(0) + h(0), "0"            # what stands for infinity inside
    yield "pbin", h(P) + h(P), "0"


def main():
    out, rounds = Path(sys.argv[1]), int(sys.argv[2])
    lines = [" ".join(c) for c in cases(rounds)]
    for extra in sys.argv[3:]:
        lines += [line for line in Path(extra).read_text().splitlines() if line and not line.startswith("#")]
    body = "".join(f'"{line}",\n' for line in lines)
    out.write_text(f"static const char *const k_cases[] = {{\n{body}}};\n")
    print(f"{len(lines)} cases")


if __name__ == "__main__":
    main()
