"""NET-LWIP-01 P4 (AC4): duneos/socket.h is frozen against the compiled lwIP.

`kernel/duneos_kernel/src/drivers/net/socket_abi_freeze.c` asserts, at compile
time and against the lwIP headers the kernel sees, the value of every constant,
the size of every typedef and the layout of every struct that `duneos/socket.h`
declares. This test closes the loop from the other side: the literals in those
assertions must be the ones socket.h declares, and nothing socket.h declares may
escape the file, so a new constant or field cannot be added without a check.

socket.h's MSG_* flags are lwIP's values (ABI 9 corrected them), so no constant
is exempt from the equality.

Reads the git index, never the working tree (the repo's test-hygiene rules).
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

SOCKET_H = "kernel/duneos_kernel/include/duneos/socket.h"
FREEZE_C = "kernel/duneos_kernel/src/drivers/net/socket_abi_freeze.c"
KERNEL_CMAKE = "kernel/duneos_kernel/sources.cmake"

# Object-like macros that are not constants of the ABI.
NOT_ABI = {"_DUNEOS_SOCKET_NEED_SELECT", "FD_SET", "FD_CLR", "FD_ISSET", "FD_ZERO"}

# ILP32 (Xtensa): the size and alignment of the types socket.h uses.
SCALAR = {"uint8_t": 1, "char": 1, "size_t": 4, "int": 4, "sa_family_t": 1, "uint16_t": 2, "in_port_t": 2,
          "uint32_t": 4, "in_addr_t": 4, "socklen_t": 4, "fd_mask": 4}
TYPEDEF_SIZES = {"in_addr_t": 4, "in_port_t": 2, "sa_family_t": 1, "socklen_t": 4}


def _git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True, check=True).stdout


def _strip(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def _header() -> str:
    return _strip(_git("show", f":{SOCKET_H}"))


def _freeze() -> str:
    """The freeze translation unit without its comments (the assertion messages stay)."""
    return _strip(_git("show", f":{FREEZE_C}"))


def header_constants(header: str) -> dict[str, int | None]:
    """name -> value for each object-like #define; None when it is not a plain
    number (it must then still be named by an assertion)."""
    out: dict[str, int | None] = {}
    for m in re.finditer(r"^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)(?![\w(])[ \t]*(.*)$",
                         header, re.M):
        name, value = m.group(1), m.group(2).strip()
        if name in NOT_ABI or not value or name == "SOCKET_H":
            continue
        num = re.fullmatch(r"\(?\(?(?:uint32_t\))?\s*(0[xX][0-9a-fA-F]+|\d+)(?:UL)?\)?\)?",
                           value)
        out[name] = int(num.group(1), 0) if num else None
    return out


def freeze_constants(freeze: str) -> dict[str, int]:
    """name -> value of each `_Static_assert(NAME == VALUE` line."""
    return {m.group(1): int(m.group(2), 0) for m in re.finditer(
        r"_Static_assert\(\s*(?:\(unsigned long\)\s*)?([A-Z_][A-Z_0-9]*)\s*==\s*"
        r"(0[xX][0-9a-fA-F]+|\d+)U?L?\s*,", freeze)}


def header_structs(header: str) -> dict[str, list[tuple[str, str, int]]]:
    """struct name -> [(field, type, array length)] in declaration order."""
    structs = {}
    for m in re.finditer(r"struct\s+(\w+)\s*\{(.*?)\}\s*;", header, re.S):
        fields = []
        for decl in m.group(2).split(";"):
            decl = decl.strip()
            if not decl:
                continue
            f = re.fullmatch(r"(struct\s+\w+\s*\*?|[\w ]+?)\s*(\*?)\s*(\w+)(?:\[(\d+)\])?",
                             decl)
            assert f, f"socket.h field not understood: {decl!r}"
            ctype = re.sub(r"\s+", " ", f.group(1)).strip() + f.group(2)
            fields.append((f.group(3), ctype, int(f.group(4) or 1)))
        structs[m.group(1)] = fields
    return structs


def layout(name: str, structs) -> tuple[dict[str, int], int]:
    """(field offsets, size) of a struct, ILP32 natural alignment."""
    offsets, pos, align = {}, 0, 1
    for field, ctype, count in structs[name]:
        if ctype.startswith("struct ") and not ctype.endswith("*"):
            _, size = layout(ctype.split()[1], structs)
            a = min(size, 4)
        elif ctype.endswith("*"):
            size = a = 4
        else:
            size = a = SCALAR[ctype]
        pos = (pos + a - 1) // a * a
        offsets[field] = pos
        pos += size * count
        align = max(align, a)
    return offsets, (pos + align - 1) // align * align


def test_the_header_is_scanned_not_skipped():
    """LEG-38: a scan of nothing would pass on any file."""
    consts = header_constants(_header())
    assert len(consts) >= 45 and consts["AF_INET"] == 2 and consts["SOL_SOCKET"] == 0xfff
    assert consts["INADDR_LOOPBACK"] == 0x7f000001
    structs = header_structs(_header())
    assert {"sockaddr", "sockaddr_in", "addrinfo", "in_addr"} <= set(structs)
    assert layout("sockaddr_in", structs)[0]["sin_family"] == 1


def test_every_constant_of_socket_h_is_named_by_an_assertion():
    freeze = _freeze()
    asserts = " ".join(re.findall(r"_Static_assert\(.*?\);", freeze, re.S))
    for name in header_constants(_header()):
        assert re.search(rf"\b{name}\b", asserts), \
            f"{name} of socket.h is in no _Static_assert of {FREEZE_C}"


def test_each_constant_literal_is_the_value_socket_h_declares():
    header = header_constants(_header())
    frozen = freeze_constants(_freeze())
    for name, want in header.items():
        if want is None:
            continue
        assert name in frozen, f"{name} has no `== value` assertion"
        assert frozen[name] == want, \
            f"{name}: socket.h says {want:#x}, the assertion says {frozen[name]:#x}"
    for name in frozen:
        assert name in header, f"{name} is asserted but socket.h does not define it"


def test_every_struct_layout_matches_socket_h():
    header, freeze = _header(), _freeze()
    structs = header_structs(header)
    for name in structs:
        offsets, size = layout(name, structs)
        m = re.search(rf"sizeof\(struct {name}\)\s*(==|<=)\s*(\d+)", freeze)
        assert m, f"struct {name}: no sizeof assertion"
        assert int(m.group(2)) == size, \
            f"struct {name}: socket.h is {size} bytes, the assertion says {m.group(2)}"
        for field, _, _ in structs[name]:
            m = re.search(rf"offsetof\(struct {name},\s*{field}\)\s*==\s*(\d+)", freeze)
            if m:
                assert int(m.group(1)) == offsets[field], \
                    f"struct {name}.{field}: socket.h puts it at {offsets[field]}, " \
                    f"the assertion says {m.group(1)}"
            else:
                # A field lwIP names differently is covered by the size bound, and
                # must be named in its message.
                assert re.search(rf"_Static_assert\([^;]*\b{field}\b[^;]*\);", freeze), \
                    f"struct {name}.{field} is in no assertion"


def test_every_typedef_size_and_the_fd_set_are_frozen():
    header, freeze = _header(), _freeze()
    for name, size in TYPEDEF_SIZES.items():
        assert re.search(rf"typedef\s+\w+\s+{name}\s*;", header), f"{name} is not in socket.h"
        assert re.search(rf"sizeof\({name}\)\s*==\s*{size}\b", freeze), f"{name}: no size assertion"
    assert re.search(r"typedef\s+unsigned long\s+fd_mask\s*;", header)
    assert re.search(r"sizeof\(unsigned long\)\s*==\s*4", freeze)
    assert re.search(r"sizeof\(fd_set\)\s*==\s*8", freeze)
    assert re.search(r"\bfds_bits\b", freeze)
    # FD_SETSIZE 64 and fd_mask 4 bytes make the fd_set of socket.h 8 bytes.
    assert header_constants(header)["FD_SETSIZE"] == 64


def test_the_freeze_is_compiled_where_the_sockets_are():
    cmake = re.sub(r"#[^\n]*", "", _git("show", f":{KERNEL_CMAKE}"))
    block = re.search(r"if\(CONFIG_DUNEOS_DRV_WIFI\)(.*?)endif\(\)", cmake, re.S)
    assert block and "src/drivers/net/socket_abi_freeze.c" in block.group(1)


def test_a_crafted_header_is_caught():
    """The checks above are not vacuous: a header with a new constant and a field the
    freeze does not know trips the scan."""
    header = _header() + "\n#define AF_NEW 99\n"
    assert "AF_NEW" in header_constants(header)
    assert "AF_NEW" not in freeze_constants(_freeze())
    structs = header_structs("struct sockaddr_in { uint8_t sin_len; uint8_t extra; };")
    assert layout("sockaddr_in", structs)[0]["extra"] == 1


# ---- POSIX-06: the constants and structs it added -------------------------------

POSIX_06_CONSTANTS = {"EAI_NONAME": 200, "EAI_SERVICE": 201, "EAI_FAIL": 202,
                      "EAI_MEMORY": 203, "EAI_FAMILY": 204,
                      "FIONREAD": 0x4004667F, "FIONBIO": 0x8004667E,
                      "MSG_TRUNC": 0x04, "MSG_CTRUNC": 0x08}


def test_the_posix_06_constants_are_the_values_lwip_has():
    header, frozen = header_constants(_header()), freeze_constants(_freeze())
    for name, value in POSIX_06_CONSTANTS.items():
        assert header[name] == value, name
        assert frozen[name] == value, name


def test_a_perturbed_recorded_value_is_caught():
    """AC5's negative: each recorded literal is compared with the header's."""
    header = header_constants(_header())
    for name in POSIX_06_CONSTANTS:
        wrong = re.sub(rf"(\(unsigned long\))?{name}\s*==\s*(0[xX][0-9a-fA-F]+|\d+)",
                       lambda m: f"{m.group(1) or ''}{name} == 0x7777", _freeze(), count=1)
        assert freeze_constants(wrong)[name] != header[name], name


def test_the_message_structs_are_frozen_with_lwips_layout():
    freeze = _freeze()
    structs = header_structs(_header())
    assert {"iovec", "msghdr"} <= set(structs)
    assert layout("iovec", structs)[1] == 8
    offsets, size = layout("msghdr", structs)
    assert size == 28 and offsets["msg_iovlen"] == 12 and offsets["msg_flags"] == 24
    assert re.search(r"sizeof\(\(\(struct msghdr \*\)0\)->msg_iovlen\)\s*==\s*sizeof\(int\)",
                     freeze), "msg_iovlen must stay an int, lwIP's msg_iovlen_t"


def test_lwips_o_nonblock_is_the_libc_one():
    freeze = _freeze()
    assert re.search(r"#include <fcntl.h>", freeze)
    assert re.search(r"_Static_assert\(\(O_NONBLOCK\)\s*==\s*0x4000\s*,", freeze)
