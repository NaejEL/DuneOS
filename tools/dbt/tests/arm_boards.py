"""Boards of an Arm chip: bspgen writes only their board_config.h, no Kconfig fragment, no partition
table and no IDF target, so tests of those ESP-IDF files leave them out by this one name."""
ARM_BOARDS = frozenset({"waveshare-rp2350-touch-lcd-28", "waveshare-rp2350-lcd-147"})
