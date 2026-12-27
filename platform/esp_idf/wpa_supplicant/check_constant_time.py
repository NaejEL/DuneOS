"""Refuses a build whose elliptic curve code takes a time that depends on a secret (run after libwpa_supplicant.a).

    check_constant_time.py OBJDUMP libwpa_supplicant.a

Below -O2 the compiler turns the carry of a 64-bit sum into a comparison and a branch, and a number modulo p then takes
more or fewer instructions with its value. The functions below work on secrets and have no other reason to compare two
registers and branch: such a branch in one of them stops the build. tests/wifi_crypto/run.py count is the full proof.
"""
import re
import subprocess
import sys

OBJECT = "crypto_p256.c.obj"
SECRET = re.compile(r"(u256_(add|sub|cmov|diff0?)|u288_\w+|u32_\w+|m256_(add|sub|mul|prep|done|inv|set32)(_p)?|point_(double|add|to_affine)"
                    r"|scalar_mult|reduce|load|store|power|curve_rhs|bn_sub_words|or_words|is_zero_word"
                    r"|crypto_bignum_(add|sub|mod|mulmod|sqrmod|addmod|exptmod|inverse|cmp|legendre|is_\w+)"
                    r"|crypto_ec_point_(mul|invert|compute_y_sqr))(\$.*)?")
BRANCH = re.compile(r"^\s+[0-9a-f]+:\s+[0-9a-f]+\s+(b(?:ge|lt)u?)\s")


def branches(listing):
    """(function, instruction) of each comparison that branches in a function on secrets, and how many of those exist."""
    found, seen, name = [], set(), None
    for line in listing.splitlines():
        head = re.match(r"^[0-9a-f]+ <(.+)>:", line)
        if head:
            name = head[1] if SECRET.fullmatch(head[1]) else None
            seen |= {name} - {None}
        elif name and (m := BRANCH.match(line)):
            found.append((name, m[1]))
    return found, len(seen)


def main():
    objdump, archive = sys.argv[1:]
    out = subprocess.run([objdump, "-d", archive], capture_output=True, text=True, check=True).stdout
    members = dict(zip(re.findall(r"^(\S+):\s+file format", out, re.M), re.split(r"^\S+:\s+file format.*$", out, flags=re.M)[1:]))
    if OBJECT not in members:
        sys.exit(f"{archive}: no {OBJECT} to check")
    found, seen = branches(members[OBJECT])
    if seen == 0:
        sys.exit(f"{OBJECT}: none of the functions on secrets is there under its name; check_constant_time.py checks nothing")
    if found:
        sys.exit(f"{OBJECT}: the time depends on a secret: " + ", ".join(sorted({f"{b} in {f}" for f, b in found})) +
                 ". It is compiled with -O2 in platform/esp_idf/wpa_supplicant/CMakeLists.txt: something took that away.")


if __name__ == "__main__":
    main()
