"""DEPLOY-01 — the SD target layer: MTP push semantics and target resolution.

Everything runs against a fake MTP backend and tmp_path; no libmtp, no /proc, no /sys.
"""
import json
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import sdtarget  # noqa: E402
from dbt.sdtarget import (DeviceBusy, DeviceGone, DirTarget, Inputs, Mount,  # noqa: E402
                          MtpDevice, MtpEntry, MtpTarget, SendError, UsbBlock)

TREE = {"apps/a.dap": b"app-a", "share/icons/dune/56/x.dr": b"icon-x"}


class FakeMtp:
    """An MTP storage in memory. `log` records the operations a push performs."""

    def __init__(self):
        self.nodes = {0: {"name": "", "parent": None, "folder": True}}
        self._next = 100
        self.log = []
        self.fail_send = set()
        self.gone_on = None
        self.closed = False

    def _path(self, handle):
        parts = []
        while handle:
            n = self.nodes[handle]
            parts.append(n["name"])
            handle = n["parent"]
        return "/".join(reversed(parts))

    def _new(self, parent, name, folder, data=b""):
        h = self._next
        self._next += 1
        self.nodes[h] = {"name": name, "parent": parent, "folder": folder, "data": data}
        return h

    def handle_of(self, path):
        return next(h for h in self.nodes if h and self._path(h) == path)

    def has(self, path):
        return any(h and self._path(h) == path for h in self.nodes)

    def content(self, path):
        return self.nodes[self.handle_of(path)]["data"]

    def preload(self, path, data):
        parent = 0
        parts = path.split("/")
        for seg in parts[:-1]:
            hit = [h for h, n in self.nodes.items() if h and n["parent"] == parent
                   and n["name"] == seg]
            parent = hit[0] if hit else self._new(parent, seg, True)
        self._new(parent, parts[-1], False, data)

    def list_folder(self, parent):
        return [MtpEntry(h, n["name"], len(n.get("data", b"")), n["folder"])
                for h, n in self.nodes.items() if h and n["parent"] == parent]

    def create_folder(self, parent, name):
        h = self._new(parent, name, True)
        self.log.append(("mkdir", self._path(h)))
        return h

    def send_file(self, parent, name, src):
        path = (self._path(parent) + "/" if parent else "") + name
        if name == self.gone_on:
            raise DeviceGone("USB layer error")
        if name in self.fail_send:
            raise SendError("General_Error")
        self.log.append(("send", path))
        return self._new(parent, name, False, Path(src).read_bytes())

    def delete(self, handle):
        self.log.append(("delete", handle))
        del self.nodes[handle]

    def read_file(self, handle):
        return self.nodes[handle]["data"]

    def close(self):
        self.closed = True


class FakeProvider:
    def __init__(self, devices=(), backend=None, busy=False):
        self.devices = list(devices)
        self.backend = backend
        self.busy = busy

    def detect(self):
        return self.devices

    def open(self, device):
        if self.busy:
            raise DeviceBusy(f"cannot open {device.label}")
        return self.backend


DEV = MtpDevice(3, 17, 0x303A, 0x4DAE, "000001")


def stage(root: Path, files: dict) -> Path:
    for rel, data in files.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
    return root


def push(target, root: Path):
    for src in sorted(p for p in root.rglob("*") if p.is_file()):
        target.put_file(src.relative_to(root).as_posix(), src)


def mtp(fake=None, force=False):
    fake = fake or FakeMtp()
    return fake, MtpTarget(fake, DEV, force)


# --- AC3 -----------------------------------------------------------------

def test_folders_are_created_once_parents_first(tmp_path):
    fake, target = mtp()
    push(target, stage(tmp_path, TREE))
    mkdirs = [p for op, p in fake.log if op == "mkdir"]
    assert mkdirs == ["apps", "share", "share/icons", "share/icons/dune",
                      "share/icons/dune/56"]
    assert [p for op, p in fake.log if op == "send"] == [
        "apps/a.dap", "share/icons/dune/56/x.dr"]
    assert fake.content("apps/a.dap") == b"app-a"


# --- AC4 -----------------------------------------------------------------

def test_a_changed_file_is_deleted_then_sent(tmp_path):
    fake = FakeMtp()
    fake.preload("apps/a.dap", b"old")
    old = fake.handle_of("apps/a.dap")
    _, target = mtp(fake)
    push(target, stage(tmp_path, {"apps/a.dap": b"new"}))
    assert fake.log == [("delete", old), ("send", "apps/a.dap")]
    assert fake.content("apps/a.dap") == b"new"


# --- AC5 -----------------------------------------------------------------

def test_a_second_push_skips_everything_and_a_change_sends_only_that_file(tmp_path):
    fake, first = mtp()
    root = stage(tmp_path, TREE)
    push(first, root)
    first.close()
    fake.log.clear()

    _, second = mtp(fake)
    push(second, root)
    second.close()
    sends = [p for op, p in fake.log if op == "send"]
    assert sends == [sdtarget.MANIFEST_NAME]
    assert len(second.skipped) == 2 and not second.sent

    (root / "apps/a.dap").write_bytes(b"app-a2")
    fake.log.clear()
    _, third = mtp(fake)
    push(third, root)
    assert third.sent == ["apps/a.dap"] and third.skipped == ["share/icons/dune/56/x.dr"]


def test_a_missing_or_resized_object_is_sent_again(tmp_path):
    fake, first = mtp()
    root = stage(tmp_path, TREE)
    push(first, root)
    first.close()

    fake.delete(fake.handle_of("apps/a.dap"))
    fake.nodes[fake.handle_of("share/icons/dune/56/x.dr")]["data"] = b"!"
    fake.log.clear()
    _, again = mtp(fake)
    push(again, root)
    assert sorted(again.sent) == sorted(TREE)
    assert not again.skipped


# --- AC6 -----------------------------------------------------------------

def test_the_manifest_holds_sent_and_skipped_files_and_not_failed_ones(tmp_path):
    fake = FakeMtp()
    fake.fail_send.add("x.dr")
    _, target = mtp(fake)
    push(target, stage(tmp_path, TREE))
    target.close()
    data = json.loads(fake.content(sdtarget.MANIFEST_NAME))
    assert set(data["files"]) == {"apps/a.dap"}
    assert set(data["files"]["apps/a.dap"]) == {"size", "sha256"}
    assert target.failed and target.failed[0][0] == "share/icons/dune/56/x.dr"


def test_an_unparseable_manifest_means_everything_is_sent(tmp_path):
    fake = FakeMtp()
    fake.preload(sdtarget.MANIFEST_NAME, b"{not json")
    fake.preload("apps/a.dap", b"app-a")
    _, target = mtp(fake)
    push(target, stage(tmp_path, {"apps/a.dap": b"app-a"}))
    assert target.sent == ["apps/a.dap"]


def test_force_ignores_the_manifest(tmp_path):
    fake, first = mtp()
    root = stage(tmp_path, TREE)
    push(first, root)
    first.close()
    _, forced = mtp(fake, force=True)
    push(forced, root)
    assert sorted(forced.sent) == sorted(TREE) and not forced.skipped


def test_init_yaml_is_rewritten_every_time_and_not_counted(tmp_path):
    fake, first = mtp()
    first.put_bytes("init.yaml", b"services:\n  []\n")
    fake.log.clear()
    _, second = mtp(fake)
    second.put_bytes("init.yaml", b"services:\n  - path: a\n")
    assert fake.content("init.yaml") == b"services:\n  - path: a\n"
    assert [op for op, _ in fake.log] == ["delete", "send"]
    assert not second.sent and "init.yaml" not in json.dumps(second._load_entries())


def test_a_name_over_the_responder_limit_fails_that_file_only(tmp_path):
    fake, target = mtp()
    long_name = "n" * 64 + ".dap"
    push(target, stage(tmp_path, {f"apps/{long_name}": b"x", "apps/ok.dap": b"y"}))
    assert [r for r, _ in target.failed] == [f"apps/{long_name}"]
    assert target.sent == ["apps/ok.dap"]


def test_a_device_that_goes_away_stops_the_push_naming_the_file(tmp_path):
    fake = FakeMtp()
    fake.gone_on = "a.dap"
    _, target = mtp(fake)
    with pytest.raises(sdtarget.DeployError, match=r"apps/a\.dap"):
        push(target, stage(tmp_path, TREE))


def test_a_directory_target_skips_unchanged_files_too(tmp_path):
    root = stage(tmp_path / "stage", TREE)
    card = tmp_path / "card"
    card.mkdir()
    first = DirTarget(card)
    push(first, root)
    first.close()
    assert (card / sdtarget.MANIFEST_NAME).is_file()
    second = DirTarget(card)
    push(second, root)
    assert len(second.skipped) == 2 and not second.sent


# --- AC8 -----------------------------------------------------------------

PHONE = MtpDevice(1, 5, 0x18D1, 0x4EE1, "PHONE1")


def test_one_duneos_device_is_selected_without_an_argument():
    choice = sdtarget.resolve_target(None, "", Inputs(mtp_devices=[PHONE, DEV]))
    assert choice.kind == "mtp" and choice.device == DEV


def test_two_duneos_devices_are_refused_and_listed():
    other = MtpDevice(3, 18, 0x303A, 0x4DAE, "000001")
    choice = sdtarget.resolve_target(None, "", Inputs(mtp_devices=[DEV, other]))
    assert choice.refusal and "3:17" in choice.refusal and "3:18" in choice.refusal
    assert "000001" in choice.refusal


def test_a_bus_devnum_selector_picks_that_device():
    other = MtpDevice(3, 18, 0x303A, 0x4DAE, "000001")
    choice = sdtarget.resolve_target(None, "3:18", Inputs(mtp_devices=[DEV, other]))
    assert choice.device == other


def test_a_serial_carried_by_two_devices_is_ambiguous():
    other = MtpDevice(3, 18, 0x303A, 0x4DAE, "000001")
    choice = sdtarget.resolve_target(None, "000001", Inputs(mtp_devices=[DEV, other]))
    assert choice.refusal and "ambiguous" in choice.refusal


def test_a_serial_selects_the_only_device_that_carries_it():
    other = MtpDevice(3, 18, 0x303A, 0x4DAE, "ABC")
    choice = sdtarget.resolve_target(None, "ABC", Inputs(mtp_devices=[DEV, other]))
    assert choice.device == other


def test_a_phone_is_never_selected():
    for selector in ("", "1:5", "PHONE1"):
        choice = sdtarget.resolve_target(None, selector, Inputs(mtp_devices=[PHONE]))
        assert choice.kind is None and choice.refusal


# --- AC9 -----------------------------------------------------------------

def _inputs(**kw):
    return Inputs(**kw)


def test_an_explicit_path_wins_and_nothing_is_probed():
    loaded = _inputs(mtp_devices=[DEV], msc_volumes=["/m"], sd_hint="/h")
    choice = sdtarget.resolve_target("/x/y", None, loaded)
    assert (choice.kind, choice.path) == ("dir", "/x/y")


def test_the_board_comes_before_every_directory_kind():
    loaded = _inputs(mtp_devices=[DEV], msc_volumes=["/m"], marker_volumes=["/k"],
                     sd_hint="/h")
    assert sdtarget.resolve_target(None, None, loaded).kind == "mtp"


def test_the_directory_kinds_follow_msc_then_marker_then_hint():
    isdir = lambda p: True  # noqa: E731
    both = _inputs(msc_volumes=["/m"], marker_volumes=["/k"], sd_hint="/h")
    assert sdtarget.resolve_target(None, None, both, isdir).path == "/m"
    two = _inputs(marker_volumes=["/k"], sd_hint="/h")
    assert sdtarget.resolve_target(None, None, two, isdir).path == "/k"
    assert sdtarget.resolve_target(None, None, _inputs(sd_hint="/h"), isdir).path == "/h"


def test_ambiguity_within_one_kind_is_refused():
    choice = sdtarget.resolve_target(None, None, _inputs(marker_volumes=["/k1", "/k2"]))
    assert choice.refusal and "/k1" in choice.refusal and "/k2" in choice.refusal


def test_nothing_found_lists_what_was_looked_for():
    choice = sdtarget.resolve_target(None, None, _inputs(sd_hint="/gone"),
                                     lambda p: False)
    assert choice.kind is None
    for needle in ("MTP", "MSC", sdtarget.MANIFEST_NAME, ".duneos_sd", "/gone"):
        assert needle in choice.refusal


def test_a_missing_libmtp_skips_the_mtp_kind_with_one_note():
    loaded = _inputs(mtp_error="no libmtp", msc_volumes=["/m"])
    choice = sdtarget.resolve_target(None, None, loaded)
    assert choice.path == "/m" and len(choice.notes) == 1 and "no libmtp" in choice.notes[0]


def test_msc_volumes_are_the_mounts_of_a_duneos_usb_block_device():
    blocks = [UsbBlock("/dev/sdb", 0x303A, 0x4DAE), UsbBlock("/dev/sdb1", 0x303A, 0x4DAE),
              UsbBlock("/dev/sdc1", 0x0781, 0x5567)]
    mounts = sdtarget.read_mounts(
        "/dev/sdb1 /run/media/me/DUNE vfat rw 0 0\n"
        "/dev/sdc1 /run/media/me/STICK vfat rw 0 0\n"
        "/dev/nvme0n1p2 / ext4 rw 0 0\n")
    assert sdtarget.msc_mountpoints(blocks, mounts) == ["/run/media/me/DUNE"]
    assert sdtarget.msc_mountpoints(blocks, [Mount("/dev/sdb2", "/x")]) == ["/x"]


def test_usb_blocks_are_read_from_a_sysfs_tree(tmp_path):
    usb = tmp_path / "devices" / "usb1" / "1-2"
    block = usb / "1-2:1.0" / "host6" / "block" / "sdb" / "sdb1"
    block.mkdir(parents=True)
    (usb / "idVendor").write_text("303a\n")
    (usb / "idProduct").write_text("4dae\n")
    (tmp_path / "class" / "block").mkdir(parents=True)
    (tmp_path / "class" / "block" / "sdb1").symlink_to(block)
    assert sdtarget.collect_usb_blocks(tmp_path / "class" / "block") == [
        UsbBlock("/dev/sdb1", 0x303A, 0x4DAE)]
