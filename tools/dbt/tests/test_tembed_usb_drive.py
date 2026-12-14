"""USB-03 — the T-Embed shows its SD card as a USB drive and runs usb_shell on CDC.

The Kconfig fragments are regenerated into tmp_path (`regenerated_root`), never
read from the gitignored boards/*/sdkconfig.board.
"""

TEMBED = "lilygo-t-embed-cc1101"
CARDPUTER = "m5stack-cardputer"

USB_SYMBOLS = (
    "CONFIG_DUNEOS_DRV_USB_MSC=y",
    "CONFIG_TINYUSB_MSC_ENABLED=y",
    "CONFIG_DUNEOS_DRV_USB_CDC=y",
    "CONFIG_TINYUSB_CDC_ENABLED=y",
)


def _lines(regenerated_root, board):
    path = regenerated_root / "boards" / board / "sdkconfig.board"
    return set(path.read_text().splitlines())


def test_t_embed_emits_tinyusb_msc_and_cdc(regenerated_root):
    assert set(USB_SYMBOLS) <= _lines(regenerated_root, TEMBED)


def test_t_embed_usb_kconfig_matches_the_cardputer(regenerated_root):
    def usb(board):
        return {l for l in _lines(regenerated_root, board)
                if "USB" in l or "TINYUSB" in l}
    assert usb(TEMBED) == usb(CARDPUTER)


def test_t_embed_console_is_none(regenerated_root):
    lines = _lines(regenerated_root, TEMBED)
    assert "CONFIG_ESP_CONSOLE_NONE=y" in lines
    assert not any(l.startswith("CONFIG_ESP_CONSOLE_USB") for l in lines)
