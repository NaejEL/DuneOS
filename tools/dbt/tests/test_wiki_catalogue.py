"""The wiki generator (tools/wiki/catalogue.py), on fake trees under tmp_path.

It runs without MkDocs: the hook is a thin layer over these functions.
"""

from pathlib import Path

import pytest

from wiki import catalogue
from wiki.catalogue import WikiError

REPO_ROOT = Path(__file__).resolve().parents[3]
GROUPS = catalogue.load_groups(REPO_ROOT / "tools" / "wiki" / "categories.yaml")


def make_app(root, rel, name, sentence="Does a thing for you.", category=None, body=""):
    folder = root / rel
    folder.mkdir(parents=True, exist_ok=True)
    manifest = f"name: {name}\n" + (f"category: {category}\n" if category else "")
    (folder / "duneos.yaml").write_text(manifest)
    (folder / "README.md").write_text(f"# {name}\n\n{sentence}\n\n## Example\n\n{body}\n")
    return folder


def make_lib(root, name, sentence="A library that does a thing."):
    folder = root / "sdk" / name
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "README.md").write_text(f"# {name}\n\n{sentence}\n")


@pytest.fixture
def tree(tmp_path):
    make_app(tmp_path, "apps/system/bin/ls", "ls", "Lists a folder.")
    make_app(tmp_path, "apps/user/snake", "snake", "The classic snake game.", "games")
    make_app(tmp_path, "apps/user/bqinfo", "bqinfo", "Shows the fuel gauge.")
    make_lib(tmp_path, "display")
    return tmp_path


def by_name(entries):
    return {e.name: e for e in entries}


def test_first_sentence_is_the_first_of_the_first_paragraph():
    text = "# Title\n\nShows the fuel\ngauge. It also does more.\n\nSecond paragraph.\n"
    assert catalogue.first_sentence(text) == "Shows the fuel gauge."


def test_first_sentence_drops_link_syntax_and_keeps_code():
    text = "# T\n\nOpens [the editor](x.md) on `FILE`.\n"
    assert catalogue.first_sentence(text) == "Opens the editor on `FILE`."


@pytest.mark.parametrize("text", [
    "",
    "# Title\n",
    "# Title\n\n## Next\n",
    "# Title\n\n```text\n$ ls\n```\n",
    "# Title\n\n| a | b |\n",
    "no title\n\nA sentence.\n",
])
def test_a_page_without_a_first_sentence_has_none(text):
    assert catalogue.first_sentence(text) is None


def test_group_is_commands_then_the_manifest_category_then_other(tree):
    entries = by_name(catalogue.discover(tree, GROUPS))
    assert entries["ls"].group == "commands" and entries["ls"].kind == "command"
    assert entries["snake"].group == "games"
    assert entries["bqinfo"].group == "other"
    assert entries["display"].kind == "library"


def test_an_unknown_category_falls_to_other(tree):
    make_app(tree, "apps/user/odd", "odd", category="nonsense")
    assert by_name(catalogue.discover(tree, GROUPS))["odd"].group == "other"


def test_the_description_is_read_from_the_page_not_the_manifest(tree):
    manifest = tree / "apps/user/snake/duneos.yaml"
    manifest.write_text(manifest.read_text() + 'description: "Declared elsewhere."\n')
    assert by_name(catalogue.discover(tree, GROUPS))["snake"].sentence == "The classic snake game."


def test_changing_the_sentence_changes_the_line_and_the_category_moves_the_app(tree):
    page = tree / "apps/user/snake/README.md"
    page.write_text(page.read_text().replace("The classic snake game.", "Eat and grow."))
    manifest = tree / "apps/user/snake/duneos.yaml"
    manifest.write_text("name: snake\ncategory: tools\n")
    entries = catalogue.discover(tree, GROUPS)
    assert "- [snake](../apps/snake/index.md) — Eat and grow." in \
        catalogue.category_page("tools", entries, GROUPS)
    assert "snake" not in catalogue.category_page("commands", entries, GROUPS)


def test_adding_one_app_adds_a_page_a_line_and_a_count(tree):
    before = catalogue.discover(tree, GROUPS)
    make_app(tree, "apps/user/zz_demo", "zz_demo", "A demo.", "games")
    after = catalogue.discover(tree, GROUPS)
    assert [e.name for e in after if e.name not in {b.name for b in before}] == ["zz_demo"]
    assert "(1 app)" in catalogue.landing_page(before, GROUPS)
    assert "(2 apps)" in catalogue.landing_page(after, GROUPS)
    assert "[zz_demo](../apps/zz_demo/index.md) — A demo." in \
        catalogue.category_page("games", after, GROUPS)
    assert "apps/zz_demo/index.md" in catalogue.site_map(after).values()
    assert not [p for p in catalogue.generated_pages(after, GROUPS)
                if p != catalogue.category_uri("games") and p not in
                catalogue.generated_pages(before, GROUPS)]


def test_the_landing_page_lists_groups_with_a_count_and_no_app(tree):
    landing = catalogue.landing_page(catalogue.discover(tree, GROUPS), GROUPS)
    assert "Commands" in landing and "(1 command)" in landing
    assert "snake" not in landing and "Utilities" not in landing


def test_a_readme_without_a_first_sentence_fails_and_names_the_file(tree):
    (tree / "apps/user/snake/README.md").write_text("# snake\n\n## Example\n")
    with pytest.raises(WikiError, match="apps/user/snake/README.md"):
        catalogue.discover(tree, GROUPS)


def test_two_pages_with_one_name_fail_and_name_both_files(tree):
    make_app(tree, "apps/user/ls", "ls")
    with pytest.raises(WikiError) as error:
        catalogue.discover(tree, GROUPS)
    assert "apps/system/bin/ls/README.md" in str(error.value)
    assert "apps/user/ls/README.md" in str(error.value)


def test_an_app_without_a_readme_is_not_listed(tree):
    folder = tree / "apps/user/test_thing"
    folder.mkdir()
    (folder / "duneos.yaml").write_text("name: test_thing\n")
    assert "test_thing" not in by_name(catalogue.discover(tree, GROUPS))


@pytest.mark.parametrize("count,lettered", [(60, False), (61, True)])
def test_a_category_above_sixty_has_letter_groups(tmp_path, count, lettered):
    for i in range(count):
        make_app(tmp_path, f"apps/user/{'ab'[i % 2]}app{i:02}", f"{'ab'[i % 2]}app{i:02}",
                 category="tools")
    entries = catalogue.discover(tmp_path, GROUPS)
    page = catalogue.category_page("tools", entries, GROUPS)
    assert (("## A" in page and "## B" in page) == lettered)
    assert ("[A](#a) [B](#b)" in page) == lettered
    assert page.count("- [") == count


def test_a_dead_link_fails_and_names_the_page(tmp_path):
    (tmp_path / "apps").mkdir()
    with pytest.raises(WikiError, match=r"apps/x/README.md.*dead link"):
        catalogue.rewrite_links("See [it](gone.c).", "apps/x/README.md", "apps/x/index.md",
                                {}, tmp_path)


def test_links_become_pages_or_github_addresses(tmp_path):
    (tmp_path / "apps/x").mkdir(parents=True)
    (tmp_path / "apps/x/main.c").write_text("")
    (tmp_path / "apps/x/pic.png").write_text("")
    mapping = {"docs/user/shell.md": "user/shell.md", "apps/x/pic.png": "apps/x/pic.png",
               "apps/x/README.md": "apps/x/index.md"}
    text = ("[shell](../../docs/user/shell.md#jobs) [src](main.c) ![p](pic.png)\n"
            "`[code](nothing.md)`\n```\n[fenced](nothing.md)\n```\n[dir](.)")
    out = catalogue.rewrite_links(text, "apps/x/README.md", "apps/x/index.md", mapping, tmp_path)
    assert "[shell](../../user/shell.md#jobs)" in out
    assert f"[src]({catalogue.REPO_URL}/blob/main/apps/x/main.c)" in out
    assert "![p](pic.png)" in out
    assert "`[code](nothing.md)`" in out and "[fenced](nothing.md)" in out
    assert f"[dir]({catalogue.REPO_URL}/tree/main/apps/x)" in out


def test_a_guide_link_to_a_missing_file_is_left_to_mkdocs(tmp_path):
    out = catalogue.rewrite_links("[a](nothing.md)", "docs/g.md", "g.md", {}, tmp_path,
                                  strict=False)
    assert out == "[a](nothing.md)"


def test_a_guide_without_a_menu_entry_is_reported():
    assert catalogue.missing_from_menu(["a.md", "b.md", "apps/x/index.md"], {"a.md"},
                                       {"apps/x/index.md"}) == ["b.md"]


def test_the_real_tree_builds_without_error():
    entries = catalogue.discover(REPO_ROOT, GROUPS)
    mapping = catalogue.site_map(entries)
    assert entries
    for entry in entries:
        text = catalogue.entry_markdown(entry, REPO_ROOT)
        catalogue.rewrite_links(text, entry.readme, entry.uri, mapping, REPO_ROOT)


def test_a_link_to_an_excluded_guide_goes_to_github(tmp_path):
    (tmp_path / "docs/adr").mkdir(parents=True)
    (tmp_path / "docs/adr/058-x.md").write_text("")
    (tmp_path / "sdk/ui").mkdir(parents=True)
    mapping = catalogue.guide_mapping([("user/shell.md", False), ("adr/058-x.md", True)])
    assert mapping == {"docs/user/shell.md": "user/shell.md"}
    out = catalogue.rewrite_links("[adr](../../docs/adr/058-x.md)", "sdk/ui/README.md",
                                  "sdk-libraries/ui/index.md", mapping, tmp_path)
    assert out == f"[adr]({catalogue.REPO_URL}/blob/main/docs/adr/058-x.md)"


def test_the_page_of_an_entry_is_titled_by_its_heading(tree):
    entry = by_name(catalogue.discover(tree, GROUPS))["snake"]
    page = catalogue.with_breadcrumb(entry, GROUPS, "# snake\n\nThe classic snake game.\n")
    assert page.startswith("# snake\n")
    assert page.index("# snake") < page.index("[Apps and commands]") < page.index("The classic")


def test_only_the_images_a_page_shows_are_published(tree):
    folder = tree / "apps/user/snake"
    (folder / "shown.png").write_bytes(b"x")
    (folder / "icon.png").write_bytes(b"x")
    page = folder / "README.md"
    page.write_text(page.read_text() + "\n![a snake](shown.png)\n")
    snake = by_name(catalogue.discover(tree, GROUPS))["snake"]
    assert snake.assets == ["apps/user/snake/shown.png"]
    assert catalogue.site_map([snake])["apps/user/snake/shown.png"] == "apps/snake/shown.png"
