"""APP-DATA-01 — what `data:` in duneos.yaml means, and what dbt refuses.

Fixture trees live under tmp_path; `$SDK/` and `$ROOT/` are pointed at them, so no
tracked or generated repo file is read.
"""
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import builder, cli, manifest, system  # noqa: E402
from dbt.manifest import DataError, resolve_data  # noqa: E402


@pytest.fixture
def tree(tmp_path, monkeypatch):
    sdk, root = tmp_path / "sdk", tmp_path / "root"
    for rel, data in {"x/y.html": b"<html>", "x/other.html": b"o"}.items():
        (sdk / rel).parent.mkdir(parents=True, exist_ok=True)
        (sdk / rel).write_bytes(data)
    (root / "lib").mkdir(parents=True)
    (root / "lib" / "z.bin").write_bytes(b"zz")
    monkeypatch.setattr(builder, "SDK_DIR", sdk)
    monkeypatch.setattr(builder, "DUNEOS_ROOT", root)

    app = tmp_path / "apps" / "alpha"
    for rel in ("greeting.txt", "scenarios/a.scn", "scenarios/deep/b.scn", "notes/one.md",
                "notes/two.md", "notes/skip.txt"):
        (app / rel).parent.mkdir(parents=True, exist_ok=True)
        (app / rel).write_text(rel)
    return app


def test_a_file_lands_at_the_root_of_the_app_directory(tree):
    pairs = resolve_data(tree, {"name": "alpha", "data": [{"src": "greeting.txt"}]})
    assert [(src, rel) for src, rel in pairs] == [(tree / "greeting.txt", "greeting.txt")]


def test_a_directory_keeps_its_nested_layout(tree):
    pairs = resolve_data(tree, {"name": "alpha", "data": [{"src": "scenarios"}]})
    assert [rel for _, rel in pairs] == ["a.scn", "deep/b.scn"]
    assert all(src.read_text() == f"scenarios/{rel}" for src, rel in pairs)


def test_a_glob_takes_its_matching_files(tree):
    pairs = resolve_data(tree, {"name": "alpha", "data": [{"src": "notes/*.md"}]})
    assert [rel for _, rel in pairs] == ["one.md", "two.md"]


def test_sdk_and_root_prefixes_resolve_like_sources(tree, tmp_path):
    pairs = resolve_data(tree, {"name": "alpha", "data": [
        {"src": "$SDK/x/y.html"}, {"src": "$ROOT/lib/z.bin"}]})
    assert [(src, rel) for src, rel in pairs] == [
        (tmp_path / "sdk" / "x" / "y.html", "y.html"),
        (tmp_path / "root" / "lib" / "z.bin", "z.bin")]


def test_dst_is_a_sub_directory_of_the_app_directory(tree):
    pairs = resolve_data(tree, {"name": "alpha", "data": [
        {"src": "greeting.txt", "dst": "sub/dir"},
        {"src": "scenarios", "dst": "s/"}]})
    assert [rel for _, rel in pairs] == ["s/a.scn", "s/deep/b.scn", "sub/dir/greeting.txt"]


def test_no_data_is_no_files(tree):
    assert resolve_data(tree, {"name": "alpha"}) == []


@pytest.mark.parametrize("entry, words", [
    ({"src": "greeting.txt", "dst": "/sd/alpha"}, ("absolute", "share/alpha/")),
    ({"src": "greeting.txt", "dst": "/alpha"}, ("absolute",)),
    ({"src": "greeting.txt", "dst": "sd/alpha"}, ("'sd/'", "share/alpha/")),
    ({"src": "greeting.txt", "dst": "a/../b"}, ("'..'",)),
    ({"src": "greeting.txt", "dst": ".."}, ("'..'",)),
    ({"src": "greeting.txt", "dst": "alpha"}, ("own name", "share/alpha/")),
    ({"src": "greeting.txt", "dst": "alpha/"}, ("own name",)),
    ({"src": "nothing.txt"}, ("matches nothing",)),
    ({"src": "nothing/*.txt"}, ("matches nothing",)),
    ({"src": "$SDK/../x"}, ("outside",)),
    ({"src": "$ROOT/../x"}, ("outside",)),
])
def test_refusals_name_the_new_meaning(tree, entry, words):
    with pytest.raises(DataError) as exc:
        resolve_data(tree, {"name": "alpha", "data": [entry]})
    for word in words:
        assert word in str(exc.value), (word, str(exc.value))


def test_two_entries_on_one_destination_are_refused(tree):
    with pytest.raises(DataError) as exc:
        resolve_data(tree, {"name": "alpha", "data": [
            {"src": "greeting.txt"}, {"src": "notes/*.md", "dst": ""},
            {"src": "scenarios/a.scn", "dst": "x"}, {"src": "scenarios/a.scn", "dst": "x"}]})
    assert "share/alpha/x/a.scn" in str(exc.value)


def test_a_malformed_declaration_is_refused(tree):
    for data in ("greeting.txt", [{"dst": "x"}], ["greeting.txt"],
                 [{"src": "greeting.txt", "to": "x"}]):
        with pytest.raises(DataError):
            resolve_data(tree, {"name": "alpha", "data": data})


def test_data_is_not_embedded_in_the_binary_manifest():
    assert "data" in builder.DBT_ONLY_FIELDS
    out = builder.embedded_manifest({"name": "a", "data": [{"src": "x"}]}, "xtensa")
    assert "data" not in out


# --- the profile check ---------------------------------------------------------

@pytest.fixture
def repo(tmp_path, monkeypatch):
    """A stand-in repo root: one board, apps with manifests, profiles to write."""
    root = tmp_path / "root"
    monkeypatch.setattr(system, "DUNEOS_ROOT", root)
    monkeypatch.setattr(system, "PROFILES_DIR", root / "profiles")
    monkeypatch.setattr(builder, "DUNEOS_ROOT", root)
    monkeypatch.setattr(builder, "SDK_DIR", root / "sdk")
    apps = {}

    def board(name="b", has_sd=True):
        d = root / "boards" / name
        d.mkdir(parents=True, exist_ok=True)
        text = f"board:\n  name: {name}\n" + ("" if has_sd else "  has_sd: false\n")
        (d / "board.yaml").write_text(text)
        (d / "sdkconfig.board").write_text("")

    def app(name, data=None):
        d = root / "apps" / name
        d.mkdir(parents=True, exist_ok=True)
        (d / "g.txt").write_text("hello")
        m = {"name": name, "version": "0.1.0", "required_abi_version": 1, "permissions": 32}
        if data is not None:
            m["data"] = data
        (d / "duneos.yaml").write_text(yaml.safe_dump(m))
        apps[name] = d

    def profile(name="p", **keys):
        d = root / "profiles" / name
        d.mkdir(parents=True, exist_ok=True)
        cfg = {"name": name, "board": "b", "apps_flash": [], "apps_sd": [],
               "init_flash": [], "init_sd": []}
        cfg.update(keys)
        (d / "profile.yaml").write_text(yaml.safe_dump(cfg))

    monkeypatch.setattr(system, "_app_map", lambda: dict(apps))
    return type("Repo", (), {"board": staticmethod(board), "app": staticmethod(app),
                             "profile": staticmethod(profile), "root": root})


def _check(profile="p") -> int:
    with pytest.raises(SystemExit) as exc:
        cli.main(["system", "check", "--profile", profile])
    return exc.value.code


def test_check_passes_a_valid_data_on_sd_profile(repo):
    repo.board()
    repo.app("alpha", [{"src": "g.txt"}])
    repo.profile(apps_flash=["alpha"], data_on_sd=["alpha"])
    assert _check() == 0


def test_check_refuses_a_data_on_sd_name_that_is_not_a_flash_app(repo):
    repo.board()
    repo.app("alpha", [{"src": "g.txt"}])
    repo.app("beta")
    repo.profile(apps_flash=["beta"], apps_sd=["alpha"], data_on_sd=["alpha"])
    assert _check() == 1
    repo.profile(apps_flash=["beta"], data_on_sd=["ghost"])
    assert _check() == 1


def test_check_refuses_data_on_sd_on_a_board_with_no_sd(repo):
    repo.board(has_sd=False)
    repo.app("alpha", [{"src": "g.txt"}])
    repo.profile(apps_flash=["alpha"], data_on_sd=["alpha"])
    assert _check() == 1


def test_check_refuses_a_data_on_sd_that_is_not_a_list(repo):
    repo.board()
    repo.app("alpha")
    repo.profile(apps_flash=["alpha"], data_on_sd="alpha")
    assert _check() not in (0, None)


def test_check_accepts_a_profile_without_the_key(repo):
    repo.board()
    repo.app("alpha", [{"src": "g.txt"}])
    repo.profile(apps_flash=["alpha"])
    assert _check() == 0
    assert "data_on_sd" in system.OPTIONAL_KEYS
    assert system.load_profile("p")["data_on_sd"] == []


@pytest.mark.parametrize("name", sorted(manifest.RESERVED_SHARE_NAMES))
def test_check_refuses_an_app_named_like_a_shared_entry(repo, name):
    repo.board()
    repo.app(name)
    repo.profile(apps_flash=[name])
    assert _check() == 1


def test_check_reports_a_bad_data_declaration(repo, capsys):
    repo.board()
    repo.app("alpha", [{"src": "g.txt", "dst": "sd/alpha"}])
    repo.profile(apps_flash=["alpha"])
    assert _check() == 1
    assert "share/alpha/" in capsys.readouterr().out


def test_check_reports_a_data_src_that_matches_nothing(repo, capsys):
    repo.board()
    repo.app("alpha", [{"src": "missing/*.bin"}])
    repo.profile(apps_sd=["alpha"])
    assert _check() == 1
    assert "matches nothing" in capsys.readouterr().out
