#!/usr/bin/env python3
"""The ordinary class's weights (dsched_class.c, nice_wmult): one step of nice is a factor 1.25, nice 0 is 1024,
rounded to an integer; the table holds 2^32 / weight, rounded. Prints the C initialiser; test_dsched_fair
recomputes the same rule in C and compares it with the table the library carries."""
from fractions import Fraction


def weight(nice):
    return round(Fraction(1024) * Fraction(4, 5) ** nice)


def wmult(nice):
    return round(Fraction(2 ** 32, weight(nice)))


if __name__ == "__main__":
    print("static const uint32_t nice_wmult[40] = {")
    for i in range(0, 40, 5):
        print("    " + ", ".join("%d" % wmult(n - 20) for n in range(i, i + 5)) + ",")
    print("};")
