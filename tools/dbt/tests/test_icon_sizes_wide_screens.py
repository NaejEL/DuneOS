"""PORT-P4-03 AC11: the icon sizes of the boards that exist did not move, and the
800x480 screen gets the larger set its text scale asks for."""

import importlib

from dbt import board_facts


def _merge_base_rule(screen_h):
    area_h = screen_h - 2 * (8 + 2 * board_facts.ICON_THEME_PAD)
    big = min(max(area_h * 52 // 100, 40), board_facts.ICON_SIZE_MAX)
    big = (big + 4) & ~7
    return [big, (big * 5 // 8 + 2) & ~3, (big // 2 + 2) & ~3]


def test_every_screen_under_480_px_keeps_the_sizes_it_always_had():
    importlib.reload(board_facts)
    for h in range(40, 480):
        assert board_facts.icon_sizes_for_height(h) == _merge_base_rule(h), h
    assert board_facts.icon_sizes_for_height(135) == _merge_base_rule(135)
    assert board_facts.icon_sizes_for_height(170) == _merge_base_rule(170)


def test_the_800x480_screen_gets_the_scale_2_sizes():
    assert board_facts.text_scale(480) == 2
    assert board_facts.icon_sizes_for_height(480) == [128, 80, 64]


def test_the_scale_never_leaves_its_range():
    assert [board_facts.text_scale(h) for h in (0, 135, 170, 239, 240, 480, 960, 5000)] \
        == [1, 1, 1, 1, 1, 2, 4, 4]
