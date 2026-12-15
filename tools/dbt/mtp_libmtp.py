"""libmtp through ctypes: the PC side of `dbt ... --mtp` (DEPLOY-01).

No pip dependency: the shared library is loaded on first use, so importing this
module never fails when libmtp is missing. The structure layouts below must match
libmtp's `libmtp.h`; a test compares their `_fields_`.
"""
import ctypes
import ctypes.util
import os
import sys
from ctypes import (POINTER, Structure, byref, c_char_p, c_int, c_long, c_uint8,
                    c_uint16, c_uint32, c_uint64, c_void_p)
from pathlib import Path

from .sdtarget import (ROOT_HANDLE, DEVICE_ID_PID, DEVICE_ID_VID, DeviceBusy,
                       DeviceGone, LibmtpMissing, MtpDevice, MtpEntry, SendError)

STORAGE_ID = 0x00010001
ROOT_LISTING = 0xFFFFFFFF
FILETYPE_FOLDER = 0
FILETYPE_UNKNOWN = 44
ERROR_USB_LAYER = 3
ERROR_NO_DEVICE_ATTACHED = 5

INSTALL_HINT = ("install it with your package manager (Debian/Ubuntu: apt install libmtp9; "
                "Fedora: dnf install libmtp; Arch: pacman -S libmtp; macOS: brew install libmtp)")


class Entry(Structure):  # LIBMTP_device_entry_t
    _fields_ = [("vendor", c_char_p), ("vendor_id", c_uint16), ("product", c_char_p),
                ("product_id", c_uint16), ("device_flags", c_uint32)]


class Raw(Structure):  # LIBMTP_raw_device_t
    _fields_ = [("device_entry", Entry), ("bus_location", c_uint32), ("devnum", c_uint8)]


class F(Structure):  # LIBMTP_file_t
    pass


F._fields_ = [("item_id", c_uint32), ("parent_id", c_uint32), ("storage_id", c_uint32),
              ("filename", c_char_p), ("filesize", c_uint64), ("modificationdate", c_long),
              ("filetype", c_int), ("next", POINTER(F))]


class Err(Structure):  # LIBMTP_error_t
    pass


Err._fields_ = [("errornumber", c_int), ("error_text", c_char_p), ("next", POINTER(Err))]


def load_library():
    """The loaded libmtp, or LibmtpMissing carrying the install hint."""
    if sys.platform == "win32":
        raise LibmtpMissing(
            "--mtp needs libmtp, which Windows does not have; use a card reader "
            "(dbt system deploy <drive letter>) or the usb.msc build instead")
    name = ctypes.util.find_library("mtp") or "libmtp.so.9"
    try:
        lib = ctypes.CDLL(name)
    except OSError as exc:
        raise LibmtpMissing(f"--mtp needs libmtp, which could not be loaded ({exc}); "
                            f"{INSTALL_HINT}") from exc
    _declare(lib)
    return lib


def _declare(lib) -> None:
    lib.LIBMTP_Detect_Raw_Devices.argtypes = [POINTER(POINTER(Raw)), POINTER(c_int)]
    lib.LIBMTP_Detect_Raw_Devices.restype = c_int
    lib.LIBMTP_Open_Raw_Device_Uncached.argtypes = [POINTER(Raw)]
    lib.LIBMTP_Open_Raw_Device_Uncached.restype = c_void_p
    lib.LIBMTP_Get_Files_And_Folders.argtypes = [c_void_p, c_uint32, c_uint32]
    lib.LIBMTP_Get_Files_And_Folders.restype = POINTER(F)
    lib.LIBMTP_destroy_file_t.argtypes = [POINTER(F)]
    lib.LIBMTP_destroy_file_t.restype = None
    lib.LIBMTP_Create_Folder.argtypes = [c_void_p, c_char_p, c_uint32, c_uint32]
    lib.LIBMTP_Create_Folder.restype = c_uint32
    lib.LIBMTP_Send_File_From_File.argtypes = [c_void_p, c_char_p, POINTER(F),
                                               c_void_p, c_void_p]
    lib.LIBMTP_Send_File_From_File.restype = c_int
    lib.LIBMTP_Get_File_To_File.argtypes = [c_void_p, c_uint32, c_char_p, c_void_p, c_void_p]
    lib.LIBMTP_Get_File_To_File.restype = c_int
    lib.LIBMTP_Delete_Object.argtypes = [c_void_p, c_uint32]
    lib.LIBMTP_Delete_Object.restype = c_int
    lib.LIBMTP_Get_Serialnumber.argtypes = [c_void_p]
    lib.LIBMTP_Get_Serialnumber.restype = c_void_p
    lib.LIBMTP_Get_Errorstack.argtypes = [c_void_p]
    lib.LIBMTP_Get_Errorstack.restype = POINTER(Err)
    lib.LIBMTP_Clear_Errorstack.argtypes = [c_void_p]
    lib.LIBMTP_Clear_Errorstack.restype = None
    lib.LIBMTP_Release_Device.argtypes = [c_void_p]
    lib.LIBMTP_Release_Device.restype = None
    lib.LIBMTP_Init.argtypes = []
    lib.LIBMTP_Init.restype = None


def _libc_free(ptr) -> None:
    if ptr:
        ctypes.CDLL(None).free(ctypes.c_void_p(ptr))


def _detect_raw(lib):
    """(array pointer, count); the caller frees the array."""
    arr = POINTER(Raw)()
    n = c_int(0)
    rc = lib.LIBMTP_Detect_Raw_Devices(byref(arr), byref(n))
    if rc == ERROR_NO_DEVICE_ATTACHED:
        return None, 0
    if rc != 0:
        raise DeviceGone(f"libmtp could not enumerate devices (error {rc})")
    return arr, n.value


class LibmtpBackend:
    def __init__(self, lib, dev):
        self._lib = lib
        self._dev = dev

    def _errors(self) -> tuple[str, bool]:
        """The libmtp error stack as text, and whether it says the device is gone."""
        lines, gone = [], False
        node = self._lib.LIBMTP_Get_Errorstack(self._dev)
        while node:
            e = node.contents
            lines.append((e.error_text or b"").decode("utf-8", "replace"))
            gone = gone or e.errornumber in (ERROR_USB_LAYER, ERROR_NO_DEVICE_ATTACHED)
            node = e.next
        self._lib.LIBMTP_Clear_Errorstack(self._dev)
        return "; ".join(t for t in lines if t) or "unknown libmtp error", gone

    def _fail(self, what: str):
        text, gone = self._errors()
        if gone:
            raise DeviceGone(f"{what}: {text}")
        raise SendError(f"{what}: {text}")

    def list_folder(self, parent: int) -> list[MtpEntry]:
        head = self._lib.LIBMTP_Get_Files_And_Folders(
            self._dev, STORAGE_ID, ROOT_LISTING if parent == ROOT_HANDLE else parent)
        out, node = [], head
        while node:
            f = node.contents
            out.append(MtpEntry(f.item_id, (f.filename or b"").decode("utf-8", "replace"),
                                int(f.filesize), f.filetype == FILETYPE_FOLDER))
            node = f.next
        if head:
            self._lib.LIBMTP_destroy_file_t(head)
        return out

    def create_folder(self, parent: int, name: str) -> int:
        handle = self._lib.LIBMTP_Create_Folder(
            self._dev, name.encode("utf-8"), parent, STORAGE_ID)
        if handle == 0:
            self._fail(f"cannot create folder {name}")
        return handle

    def send_file(self, parent: int, name: str, src: Path) -> int:
        meta = F()
        meta.parent_id = parent
        meta.storage_id = STORAGE_ID
        meta.filename = name.encode("utf-8")
        meta.filesize = src.stat().st_size
        meta.filetype = FILETYPE_UNKNOWN
        rc = self._lib.LIBMTP_Send_File_From_File(
            self._dev, os.fsencode(src), byref(meta), None, None)
        if rc != 0:
            self._fail(f"cannot send {name}")
        return meta.item_id

    def delete(self, handle: int) -> None:
        if self._lib.LIBMTP_Delete_Object(self._dev, handle) != 0:
            self._fail(f"cannot delete object {handle}")

    def read_file(self, handle: int) -> bytes:
        import tempfile
        with tempfile.TemporaryDirectory(prefix="dbt-mtp-") as tmp:
            dest = Path(tmp) / "obj"
            if self._lib.LIBMTP_Get_File_To_File(
                    self._dev, handle, os.fsencode(dest), None, None) != 0:
                self._fail(f"cannot read object {handle}")
            return dest.read_bytes()

    def close(self) -> None:
        if self._dev:
            self._lib.LIBMTP_Release_Device(self._dev)
            self._dev = None


def _serial_of(lib, dev) -> str | None:
    ptr = lib.LIBMTP_Get_Serialnumber(dev)
    if not ptr:
        return None
    text = ctypes.string_at(ptr).decode("utf-8", "replace")
    _libc_free(ptr)
    return text


class LibmtpProvider:
    """detect() lists the MTP devices; open() claims one."""

    def __init__(self):
        self._lib = None

    def _load(self):
        if self._lib is None:
            self._lib = load_library()
            self._lib.LIBMTP_Init()
        return self._lib

    def detect(self) -> list[MtpDevice]:
        lib = self._load()
        arr, n = _detect_raw(lib)
        out = []
        try:
            for i in range(n):
                raw = arr[i]
                vid, pid = raw.device_entry.vendor_id, raw.device_entry.product_id
                serial = None
                if (vid, pid) == (DEVICE_ID_VID, DEVICE_ID_PID):
                    dev = lib.LIBMTP_Open_Raw_Device_Uncached(byref(arr[i]))
                    if dev:
                        serial = _serial_of(lib, dev)
                        lib.LIBMTP_Release_Device(dev)
                out.append(MtpDevice(raw.bus_location, raw.devnum, vid, pid, serial))
        finally:
            _libc_free(ctypes.cast(arr, c_void_p).value if arr else None)
        return out

    def open(self, device: MtpDevice) -> LibmtpBackend:
        lib = self._load()
        arr, n = _detect_raw(lib)
        try:
            for i in range(n):
                raw = arr[i]
                if (raw.bus_location, raw.devnum) != (device.bus, device.devnum):
                    continue
                dev = lib.LIBMTP_Open_Raw_Device_Uncached(byref(arr[i]))
                if not dev:
                    raise DeviceBusy(f"cannot open {device.label}")
                return LibmtpBackend(lib, dev)
        finally:
            _libc_free(ctypes.cast(arr, c_void_p).value if arr else None)
        raise DeviceGone(f"{device.label} is no longer attached")
