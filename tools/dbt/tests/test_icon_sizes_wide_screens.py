"""PORT-P4-03 AC11: the icon sizes of the boards that exist did not move, and a 480 px
short-side screen gets the larger set its text scale asks for, held either way."""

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
        assert board_facts.icon_sizes_for_screen(2 * h, h) == _merge_base_rule(h), h
    assert board_facts.icon_sizes_for_screen(240, 135) == _merge_base_rule(135)
    assert board_facts.icon_sizes_for_screen(320, 170) == _merge_base_rule(170)


def test_the_480_short_side_screen_gets_the_scale_2_sizes_held_either_way():
    assert board_facts.text_scale(480) == 2
    assert board_facts.icon_sizes_for_screen(800, 480) == [128, 80, 64]
    assert board_facts.icon_sizes_for_screen(480, 800) == [128, 80, 64]


def test_a_portrait_board_scales_by_its_short_side_not_its_height():
    assert board_facts.text_scale(min(480, 800)) == 2
    assert board_facts.text_scale(800) == 3      # what the height rule would have said
    assert board_facts.icon_sizes_for_screen(170, 320) == board_facts.icon_sizes_for_screen(320, 170)
    board = {"display": {"width": 480, "height": 800}}
    assert board_facts.icon_sizes(board) == [128, 80, 64]


def test_the_scale_never_leaves_its_range():
    assert [board_facts.text_scale(h) for h in (0, 135, 170, 239, 240, 480, 960, 5000)] \
        == [1, 1, 1, 1, 1, 2, 4, 4]
