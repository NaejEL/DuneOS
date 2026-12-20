"""WIFI-BLOB-01 AC3 — `dbt deps --check` against a fake ESP-IDF tree in tmp_path."""

import os
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, deps  # noqa: E402

SDK_PATHS = {
    "components/esp_wifi/lib": "a" * 40,
    "components/esp_phy/lib": "b" * 40,
    "components/esp_coex/lib": "c" * 40,
    "components/lwip/lwip": "d" * 40,
    "components/mbedtls/mbedtls": "e" * 40,
}
HEADER = "#define ESP_WIFI_OS_ADAPTER_VERSION  0x00000008\n"


def git(root, *args):
    env = dict(os.environ, GIT_AUTHOR_NAME="t", GIT_AUTHOR_EMAIL="t@t",
               GIT_COMMITTER_NAME="t", GIT_COMMITTER_EMAIL="t@t")
    subprocess.run(["git", "-C", str(root), *args], check=True, capture_output=True, env=env)


def head(root):
    out = subprocess.run(["git", "-C", str(root), "rev-parse", "HEAD"],
                         check=True, capture_output=True)
    return out.stdout.decode().strip()


def make_idf(root: Path, header: str = HEADER, links=None) -> str:
    root.mkdir()
    git(root, "init", "-q")
    (root / deps.ADAPTER_HEADER).parent.mkdir(parents=True)
    (root / deps.ADAPTER_HEADER).write_text(header)
    git(root, "add", "-A")
    for path, sha in (links or SDK_PATHS).items():
        git(root, "update-index", "--add", "--cacheinfo", f"160000,{sha},{path}")
    git(root, "commit", "-q", "-m", "fake idf")
    return head(root)


def manifest_for(commit: str, links=None) -> str:
    links = links or SDK_PATHS
    lines = ["dependencies:", "  - name: esp-idf", "    class: D", f"    commit: {commit}"]
    for i, (path, sha) in enumerate(links.items()):
        lines += [f"  - name: blob{i}", "    class: B", f"    commit: {sha}",
                  f"    sdk_path: {path}"]
        if i == 0:
            lines.append('    adapter_version: "0x00000008"')
    return "\n".join(lines) + "\n"


@pytest.fixture()
def repo(tmp_path, monkeypatch):
    root = tmp_path / "repo"
    (root / "third_party").mkdir(parents=True)
    monkeypatch.setattr(cli, "DUNEOS_ROOT", root)
    return root


def run_ok(repo, idf):
    try:
        cli.main(["deps", "--check", "--idf", str(idf)])
    except SystemExit as raised:
        return raised.code
    return 0


def test_clean_tree_exits_zero(repo, tmp_path, capsys):
    idf = tmp_path / "idf"
    commit = make_idf(idf)
    (repo / deps.MANIFEST_PATH).write_text(manifest_for(commit))
    assert run_ok(repo, idf) in (None, 0)
    assert "in agreement" in capsys.readouterr().out


def test_blob_commit_difference_is_named(repo, tmp_path, capsys):
    idf = tmp_path / "idf"
    commit = make_idf(idf)
    links = dict(SDK_PATHS)
    links["components/esp_phy/lib"] = "f" * 40
    (repo / deps.MANIFEST_PATH).write_text(manifest_for(commit, links))
    code = run_ok(repo, idf)
    assert code not in (None, 0)
    assert "components/esp_phy/lib" in capsys.readouterr().err


def test_adapter_version_difference_is_named(repo, tmp_path, capsys):
    idf = tmp_path / "idf"
    commit = make_idf(idf, header="#define ESP_WIFI_OS_ADAPTER_VERSION  0x00000009\n")
    (repo / deps.MANIFEST_PATH).write_text(manifest_for(commit))
    code = run_ok(repo, idf)
    assert code not in (None, 0)
    assert "ESP_WIFI_OS_ADAPTER_VERSION" in capsys.readouterr().err


def test_sdk_commit_difference_is_named(repo, tmp_path, capsys):
    idf = tmp_path / "idf"
    make_idf(idf)
    (repo / deps.MANIFEST_PATH).write_text(manifest_for("9" * 40))
    code = run_ok(repo, idf)
    assert code not in (None, 0)
    assert "esp-idf" in capsys.readouterr().err


def make_repo_with_submodule(root: Path, tmp_path: Path) -> None:
    sub = tmp_path / "subsrc"
    sub.mkdir()
    git(sub, "init", "-q")
    (sub / "f.txt").write_text("one\n")
    git(sub, "add", "-A")
    git(sub, "commit", "-q", "-m", "sub")
    root.mkdir(exist_ok=True)
    git(root, "init", "-q")
    git(root, "-c", "protocol.file.allow=always", "submodule", "add", "-q",
        str(sub), "third_party/sub")
    git(root, "add", "-A")
    git(root, "commit", "-q", "-m", "parent")


def test_clean_submodule_exits_zero(repo, tmp_path, capsys):
    idf = tmp_path / "idf"
    commit = make_idf(idf)
    make_repo_with_submodule(repo, tmp_path)
    (repo / deps.MANIFEST_PATH).write_text(manifest_for(commit))
    assert run_ok(repo, idf) in (None, 0)


def test_dirty_submodule_is_named(repo, tmp_path, capsys):
    idf = tmp_path / "idf"
    commit = make_idf(idf)
    make_repo_with_submodule(repo, tmp_path)
    (repo / "third_party/sub/f.txt").write_text("changed\n")
    (repo / deps.MANIFEST_PATH).write_text(manifest_for(commit))
    code = run_ok(repo, idf)
    assert code not in (None, 0)
    assert "third_party/sub" in capsys.readouterr().err


def test_uninitialised_submodule_is_reported(repo, tmp_path, capsys):
    idf = tmp_path / "idf"
    commit = make_idf(idf)
    repo.mkdir(exist_ok=True)
    (repo / ".gitmodules").write_text('[submodule "x"]\n\tpath = third_party/x\n\turl = u\n')
    (repo / deps.MANIFEST_PATH).write_text(manifest_for(commit))
    code = run_ok(repo, idf)
    assert code not in (None, 0)
    err = capsys.readouterr().err
    assert "third_party/x" in err and "not initialised" in err


def test_idf_given_before_report_is_honoured(repo, tmp_path, monkeypatch):
    seen = {}

    def fake_report(root, board, idf):
        seen["idf"] = idf
        return 0

    monkeypatch.setattr(deps, "run_report", fake_report)
    (repo / deps.MANIFEST_PATH).write_text(manifest_for("1" * 40))
    missing = str(tmp_path / "nonexistent")
    with pytest.raises(SystemExit):
        cli.main(["deps", "--idf", missing, "report", "--board", "m5stack-cardputer"])
    assert seen["idf"] == missing
    with pytest.raises(SystemExit):
        cli.main(["deps", "report", "--board", "m5stack-cardputer", "--idf", missing + "2"])
    assert seen["idf"] == missing + "2"
