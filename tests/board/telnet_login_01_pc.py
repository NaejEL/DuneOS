#!/usr/bin/env python3
"""TELNET-LOGIN-01, the half that runs on the bench PC: logs in to a board's telnetd over the network.

    python3 tests/board/telnet_login_01_pc.py BOARD_ADDRESS [--port 2323] [--slow]

The board must have been prepared by tests/board/telnet-login-01.yaml, which gives root the invented
test password `bench-pass-01` (it protects nothing). Another password can be given in the
environment variable TELNET_LOGIN_BENCH_PASSWORD. Nothing typed is ever printed. --slow adds the
silent client, which takes about 75 seconds. Exit status 0 when every check passed.

The telnet bytes are handled here, with no telnetlib (gone from Python 3.13).
"""

import argparse
import os
import socket
import sys
import time

TEST_PASSWORD = "bench-pass-01"
NEW_PASSWORD = "bench-pass-02"
IAC, DONT, DO, WONT, WILL, SB, SE = 255, 254, 253, 252, 251, 250, 240

results = []


def check(name, ok, detail=""):
    results.append(ok)
    print(("PASS " if ok else "FAIL ") + name + (f"  ({detail})" if detail and not ok else ""), flush=True)


class Session:
    """One telnet connection: answers option negotiation by refusing, hands back plain text."""

    def __init__(self, host, port, timeout=15.0):
        self.s = socket.create_connection((host, port), timeout=timeout)
        self.s.settimeout(0.5)
        self.buf = b""
        self.closed = False
        self.state = 0
        self.verb = 0

    def _fill(self):
        try:
            data = self.s.recv(4096)
        except socket.timeout:
            return
        except OSError:
            self.closed = True
            return
        if not data:
            self.closed = True
            return
        for b in data:
            if self.state == 0:
                if b == IAC:
                    self.state = 1
                else:
                    self.buf += bytes([b])
            elif self.state == 1:
                if b in (DO, DONT, WILL, WONT):
                    self.verb = b
                    self.state = 2
                elif b == SB:
                    self.state = 3
                else:
                    self.state = 0
            elif self.state == 2:
                reply = WONT if self.verb in (DO, DONT) else DONT
                try:
                    self.s.sendall(bytes([IAC, reply, b]))
                except OSError:
                    self.closed = True
                self.state = 0
            elif self.state == 3:
                if b == IAC:
                    self.state = 4
            elif self.state == 4:
                self.state = 0 if b == SE else 3

    def expect(self, text, timeout=15.0):
        """The output up to and including `text`, or None on a timeout or a close."""
        end = time.monotonic() + timeout
        needle = text.encode()
        while time.monotonic() < end:
            i = self.buf.find(needle)
            if i >= 0:
                out = self.buf[:i + len(needle)]
                self.buf = self.buf[i + len(needle):]
                return out.decode("latin-1")
            if self.closed:
                return None
            self._fill()
        return None

    def send(self, text):
        self.s.sendall(text.encode() + b"\r\0")

    def until_closed(self, timeout):
        end = time.monotonic() + timeout
        while time.monotonic() < end and not self.closed:
            self._fill()
        return self.closed

    def text(self):
        return self.buf.decode("latin-1")

    def close(self):
        try:
            self.s.close()
        except OSError:
            pass


def open_login(host, port, wait_s=90.0):
    """A connection that reached `login: `, waiting out the delay after failures."""
    end = time.monotonic() + wait_s
    while time.monotonic() < end:
        s = Session(host, port)
        if s.expect("login: ", 10) is not None:
            return s
        s.close()
        time.sleep(2)
    return None


def login(host, port, user, password):
    s = open_login(host, port)
    if s is None:
        return None, "no login prompt"
    s.send(user)
    if s.expect("Password: ", 10) is None:
        return s, "no password prompt"
    s.send(password)
    return s, ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("host")
    ap.add_argument("--port", type=int, default=2323, help="where telnet-login-01.yaml starts telnetd")
    ap.add_argument("--slow", action="store_true")
    args = ap.parse_args()
    host, port = args.host, args.port
    good = os.environ.get("TELNET_LOGIN_BENCH_PASSWORD", TEST_PASSWORD)

    # 1. The right password opens the shell, and nothing of the shell is offered before it.
    s = open_login(host, port)
    check("a connection is offered a login first", s is not None)
    if s is None:
        sys.exit(1)
    early = s.text()
    check("no shell prompt before the login", "$ " not in early and "DuneOS telnet" not in early, early)
    s.send("root")
    check("the password is asked", s.expect("Password: ", 10) is not None)
    s.send(good)
    banner = s.expect("$ ", 20)
    check("the right password opens the shell", banner is not None)
    s.send("echo bench-ok")
    check("the shell answers", s.expect("bench-ok", 10) is not None)
    s.close()

    # 2. A wrong password: 'Login incorrect', three tries, then the connection closes.
    s = open_login(host, port)
    seen_echo = ""
    ok_three = s is not None
    if s is not None:
        for _ in range(3):
            s.send("root")
            s.expect("Password: ", 10)
            s.send("wrong-guess-" + str(_))
            out = s.expect("Login incorrect", 15)
            ok_three = ok_three and out is not None
            seen_echo += out or ""
        check("three wrong passwords are refused", ok_three)
        check("the guesses were not echoed", "wrong-guess" not in seen_echo + s.text(), "")
        check("the connection closes after the third", s.until_closed(15))
        s.close()

    # 3. The failures are counted across connections: an immediate reconnection is turned away.
    s = Session(host, port)
    out = s.expect("Try again later", 10)
    check("a reconnection after three failures is told to wait", out is not None)
    check("and is closed", s.until_closed(10))
    s.close()

    # 4. After the delay the login is offered again, and a right password resets the count.
    s, why = login(host, port, "root", good)
    check("the login is offered again after the delay", s is not None and why == "", why)
    if s is not None:
        check("the right password works again", s.expect("$ ", 20) is not None)
        s.close()

    # 5. An unknown user is refused with the same words, and in about the same time.
    def timed(user, password):
        sess = open_login(host, port)
        t0 = time.monotonic()
        sess.send(user)
        sess.expect("Password: ", 10)
        sess.send(password)
        out = sess.expect("Login incorrect", 15)
        dt = time.monotonic() - t0
        sess.close()
        return out is not None, dt

    ok_known, t_known = timed("root", "not-the-password")
    ok_unknown, t_unknown = timed("nobody", "not-the-password")
    check("a wrong password and an unknown user get the same answer", ok_known and ok_unknown)
    check("in the same time (within one second)", abs(t_known - t_unknown) < 1.0,
          f"{t_known:.2f}s vs {t_unknown:.2f}s")

    # 6. A very long line is refused, and the board stays up.
    s = open_login(host, port)
    if s is not None:
        s.send("root")
        s.expect("Password: ", 10)
        s.s.sendall(b"x" * 5000 + b"\r\0")
        check("a 5000-byte password is refused", s.expect("Login incorrect", 15) is not None)
        s.close()
    s = open_login(host, port)
    check("the board still serves after it", s is not None)
    if s is not None:
        s.close()

    # 7. passwd from a telnet session asks the current password first, then changes it.
    s, why = login(host, port, "root", good)
    if s is not None and s.expect("$ ", 20) is not None:
        s.send("passwd")
        check("passwd asks the current password", s.expect("Current password: ", 15) is not None)
        s.send(good)
        check("then the new one", s.expect("New password: ", 20) is not None)
        s.send(NEW_PASSWORD)
        check("twice", s.expect("Retype new password: ", 10) is not None)
        s.send(NEW_PASSWORD)
        done = s.expect("password updated", 20)
        check("and says it is done", done is not None)
        check("the new password was not echoed", NEW_PASSWORD not in (done or "") + s.text())
        check("the shell comes back", s.expect("$ ", 10) is not None)
        s.close()
    else:
        check("a session to run passwd in", False, why)

    s, why = login(host, port, "root", NEW_PASSWORD)
    check("the new password logs in", s is not None and s.expect("$ ", 20) is not None, why)
    if s is not None:
        s.close()
    s, why = login(host, port, "root", good)
    check("the old password no longer does", s is not None and s.expect("Login incorrect", 15) is not None, why)
    if s is not None:
        s.close()

    # 8. A silent client is dropped (about 60 s) and the slot is free again.
    if args.slow:
        s = open_login(host, port)
        check("a silent client is dropped by the login timeout", s is not None and s.until_closed(80))
        if s is not None:
            s.close()
        s = open_login(host, port)
        check("and the slot is free afterwards", s is not None)
        if s is not None:
            s.close()

    failed = results.count(False)
    print(f"{len(results) - failed} passed, {failed} failed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
