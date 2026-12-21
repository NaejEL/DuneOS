"""IR-03 S5 — `dbt ir library fetch`: tarball built in tmp_path behind the
download seam, no network, and no call to tools/dbt.py (it enters through
dbt.cli.main, as the CLAUDE.md lesson on bootstrap says).
"""

import hashlib
import io
import re
import subprocess
import sys
import tarfile
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, irlibrary  # noqa: E402

REF = "ab" * 20


def _tar(members: dict[str, bytes], top: str = "Flipper-IRDB-x") -> bytes:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tf:
        for name, data in members.items():
            info = tarfile.TarInfo(f"{top}/{name}")
            info.size = len(data)
            tf.addfile(info, io.BytesIO(data))
    return buf.getvalue()


def _digest(b: bytes) -> str:
    return hashlib.sha256(b).hexdigest()


ARCHIVE = _tar({
    "TVs/Acme/Acme_tv.ir": b"Filetype: IR signals file\nVersion: 1\n",
    "ACs/Cool/Cool.ir": b"Filetype: IR signals file\nVersion: 1\n#\n",
    "LICENSE": b"CC0\n",
    "scripts/tool.py": b"print(1)\n",
    "README.md": b"hi\n",
})
UNIVERSAL = {n: f"Filetype: IR library file\nVersion: 1\n# {n}\n".encode()
             for n in irlibrary.UNIVERSAL_NAMES}


@pytest.fixture
def pins(tmp_path, monkeypatch):
    pin_file = tmp_path / "pins.yaml"
    pin_file.write_text(yaml.safe_dump({
        "irdb": {"repo": "o/irdb", "ref": REF, "sha256": _digest(ARCHIVE)},
        "flipper_universal": {"repo": "o/fw", "tag": "9.9", "path": "assets",
                              "files": {n: _digest(d) for n, d in UNIVERSAL.items()}},
    }), encoding="utf-8")
    monkeypatch.setattr(irlibrary, "PIN_FILE", pin_file)
    monkeypatch.setattr(irlibrary, "load_pins", lambda path=pin_file: yaml.safe_load(
        pin_file.read_text(encoding="utf-8")))
    return pin_file


@pytest.fixture
def seam(monkeypatch):
    calls = []

    def fake(url):
        calls.append(url)
        if url.endswith(".tar.gz"):
            return ARCHIVE
        return UNIVERSAL[url.rsplit("/", 1)[1]]

    monkeypatch.setattr(irlibrary, "fetch_bytes", fake)
    return calls


def _run(tmp_path, *extra):
    sd = tmp_path / "sd"
    sd.mkdir(exist_ok=True)
    cli.main(["ir", "library", "fetch", "--sd", str(sd), *extra])
    return sd


def test_fetch_lays_out_the_upstream_tree_under_infrared_irdb(tmp_path, pins, seam, capsys):
    sd = _run(tmp_path)
    base = sd / "infrared" / "irdb"
    assert (base / "TVs/Acme/Acme_tv.ir").read_bytes().startswith(b"Filetype: IR signals")
    assert (base / "ACs/Cool/Cool.ir").is_file()
    assert (base / "LICENSE").read_bytes() == b"CC0\n"
    assert not (base / "scripts").exists()
    assert not (sd / "infrared" / "assets").exists()
    assert len(seam) == 1 and REF in seam[0]
    assert "CC0" in capsys.readouterr().out


def test_universal_assets_need_the_opt_in_flag_and_print_the_licence(tmp_path, pins, seam, capsys):
    sd = _run(tmp_path, "--with-flipper-universal")
    for name, data in UNIVERSAL.items():
        assert (sd / "infrared" / "assets" / name).read_bytes() == data
    out = capsys.readouterr().out
    assert "GPL-3.0" in out and "your own SD card" in out
    assert out.index("GPL-3.0") < out.index("under infrared/assets/")


def test_a_wrong_archive_digest_writes_nothing(tmp_path, pins, monkeypatch):
    monkeypatch.setattr(irlibrary, "fetch_bytes", lambda url: ARCHIVE + b"x")
    sd = tmp_path / "sd"
    sd.mkdir()
    with pytest.raises(SystemExit) as exc:
        cli.main(["ir", "library", "fetch", "--sd", str(sd)])
    assert "digest mismatch" in str(exc.value)
    assert list(sd.iterdir()) == []


def test_a_wrong_universal_digest_writes_nothing(tmp_path, pins, monkeypatch):
    def fake(url):
        if url.endswith(".tar.gz"):
            return ARCHIVE
        return b"tampered"

    monkeypatch.setattr(irlibrary, "fetch_bytes", fake)
    sd = tmp_path / "sd"
    sd.mkdir()
    with pytest.raises(SystemExit) as exc:
        cli.main(["ir", "library", "fetch", "--sd", str(sd), "--with-flipper-universal"])
    assert "digest mismatch" in str(exc.value)
    assert list(sd.iterdir()) == []


def test_ref_overrides_the_pin_and_skips_the_digest(tmp_path, pins, monkeypatch, capsys):
    other = _tar({"TVs/New/n.ir": b"x"})
    asked = []
    monkeypatch.setattr(irlibrary, "fetch_bytes", lambda url: asked.append(url) or other)
    sd = _run(tmp_path, "--ref", "main")
    assert asked == ["https://github.com/o/irdb/archive/main.tar.gz"]
    assert (sd / "infrared/irdb/TVs/New/n.ir").is_file()
    assert "not the pinned commit" in capsys.readouterr().out


def test_a_second_run_skips_what_the_card_already_has(tmp_path, pins, seam, capsys):
    _run(tmp_path)
    capsys.readouterr()
    _run(tmp_path)
    assert "0 sent" in capsys.readouterr().out


def test_an_archive_member_leaving_its_folder_is_refused():
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tf:
        info = tarfile.TarInfo("top/../../evil.ir")
        info.size = 1
        tf.addfile(info, io.BytesIO(b"x"))
    with pytest.raises(irlibrary.LibraryError):
        list(irlibrary.irdb_members(buf.getvalue()))


def test_the_tracked_pins_name_a_commit_and_both_licences():
    pins = yaml.safe_load((REPO_ROOT / "tools/dbt/ir_library.yaml").read_text(encoding="utf-8"))
    assert re.fullmatch(r"[0-9a-f]{40}", pins["irdb"]["ref"])
    assert re.fullmatch(r"[0-9a-f]{64}", pins["irdb"]["sha256"])
    assert pins["irdb"]["license"] == "CC0-1.0"
    assert pins["flipper_universal"]["license"] == "GPL-3.0"
    assert set(pins["flipper_universal"]["files"]) == set(irlibrary.UNIVERSAL_NAMES)


def test_nothing_that_builds_an_image_reaches_the_library_fetch():
    for name in ("release.py", "system.py", "flashimg.py", "release_ci.py", "release_pages.py"):
        text = (REPO_ROOT / "tools/dbt" / name).read_text(encoding="utf-8")
        assert "irlibrary" not in text and "ir_library" not in text, name


def test_no_flipper_library_file_is_tracked():
    files = subprocess.run(["git", "-C", str(REPO_ROOT), "ls-files"], capture_output=True,
                           text=True, check=True).stdout.splitlines()
    assert not [f for f in files
                if re.search(r"(^|/)(Flipper-IRDB|assets)/.*\.ir$", f, re.I)
                or f.endswith(("/tv.ir", "/ac.ir", "/audio.ir", "/projector.ir"))]
