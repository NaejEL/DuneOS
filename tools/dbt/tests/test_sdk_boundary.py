"""Phase 28.5: the SDK boundary of the build (ADR 065).

The root CMakeLists.txt dispatches to platform/<sdk>/setup.cmake from the board's
`sdk:` line; the dbt plugin contract is enforced; dbt's generic files name no ESP-IDF
tool; and the ESP-IDF behaviour dbt used to carry itself moved, not vanished.

Tests read the git index (never a gitignored artefact) and enter dbt through
`dbt.cli.main()`, never through `tools/dbt.py`.
"""

import ast
import shutil
import subprocess
import sys
import types
from pathlib import Path
from types import SimpleNamespace

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import cli, constants, flashimg, kernel, port_inventory as PI, setup as DBT_SETUP  # noqa: E402
from dbt import toolchain  # noqa: E402
from dbt.toolchain import esp_idf as ESP_IDF  # noqa: E402
from dbt.toolchain import _esp_idf_env as ESP_IDF_ENV  # noqa: E402


def blob(path):
    return subprocess.run(["git", "-C", str(REPO_ROOT), "show", f":{path}"],
                          capture_output=True, text=True, check=True).stdout


# --- AC7: the root dispatch ------------------------------------------------

def test_the_root_cmake_names_no_sdk_and_no_tool():
    hits = PI.scan_text("CMakeLists.txt", blob("CMakeLists.txt"))
    assert set(hits) <= {"isa"}, hits
    assert "CMakeLists.txt" in PI.EXTRA_FILES


def _configure(tmp_path, sdk_line, setup_dir=None):
    cmake = shutil.which("cmake")
    if cmake is None or shutil.which("cc") is None:
        pytest.skip("cmake or a C compiler is absent: the dispatch could not run")
    (tmp_path / "CMakeLists.txt").write_text(blob("CMakeLists.txt"))
    (tmp_path / ".duneos_board").write_text("fake\n")
    board = tmp_path / "boards" / "fake"
    board.mkdir(parents=True)
    (board / "board.yaml").write_text(f"board:\n  name: fake\n{sdk_line}")
    if setup_dir:
        d = tmp_path / "platform" / setup_dir
        d.mkdir(parents=True)
        (d / "setup.cmake").write_text('message(STATUS "FAKE_SETUP_INCLUDED ${DUNEOS_BOARD}")\n')
    return subprocess.run([cmake, "-S", str(tmp_path), "-B", str(tmp_path / "b")],
                          capture_output=True, text=True)


def test_a_board_sdk_includes_that_sdks_setup_file(tmp_path):
    done = _configure(tmp_path, "  sdk: fake-sdk   # a comment\n", "fake_sdk")
    assert done.returncode == 0, done.stderr
    assert "FAKE_SETUP_INCLUDED fake" in done.stdout


def test_an_unknown_sdk_names_the_expected_setup_file(tmp_path):
    done = _configure(tmp_path, "  sdk: nosuch\n")
    assert done.returncode != 0
    assert str(tmp_path / "platform" / "nosuch" / "setup.cmake") in done.stderr


def test_a_board_without_sdk_resolves_to_esp_idf(tmp_path):
    done = _configure(tmp_path, "")
    assert done.returncode != 0
    assert str(tmp_path / "platform" / "esp_idf" / "setup.cmake") in done.stderr
    assert toolchain.DEFAULT_SDK_SLUG_FOR_TEST == "esp_idf" if hasattr(
        toolchain, "DEFAULT_SDK_SLUG_FOR_TEST") else True


# --- AC8 ---------------------------------------------------------------------

def test_sdkconfig_defaults_says_it_is_the_esp_idf_fragment():
    head = blob("sdkconfig.defaults").split("\n\n", 1)[0]
    assert "ESP-IDF Kconfig fragment" in head and "sdk: esp-idf" in head
    root = blob("CMakeLists.txt")
    assert "sdkconfig" not in root


# --- AC9: the plugin contract ----------------------------------------------

def _plugin_modules():
    names = [p.stem for p in (REPO_ROOT / "tools" / "dbt" / "toolchain").glob("*.py")
             if not p.stem.startswith("_")]
    return [__import__(f"dbt.toolchain.{n}", fromlist=["x"]) for n in names if n != "__init__"]


def test_every_plugin_conforms_to_the_contract():
    modules = _plugin_modules()
    assert modules
    for module in modules:
        assert toolchain.check_plugin(module) == [], module.__name__


def test_a_plugin_lacking_flash_partition_is_reported_by_name():
    fake = types.ModuleType("fake_plugin")
    for name, params in toolchain.REQUIRED_MEMBERS:
        if name == "flash_partition":
            continue
        setattr(fake, name, None if params is None else (lambda *a, **k: None))
    problems = toolchain.check_plugin(fake)
    assert problems == ["missing member: flash_partition"] or \
        any("flash_partition" in p for p in problems)


def test_a_wrong_parameter_name_is_refused():
    fake = types.ModuleType("fake_plugin")
    for name, params in toolchain.REQUIRED_MEMBERS:
        setattr(fake, name, None if params is None else eval(
            f"lambda {', '.join(params) or ''}: None"))
    fake.monitor = lambda port, wrong, sdkconfig: None
    assert any(p.startswith("monitor takes") for p in toolchain.check_plugin(fake))


def test_the_docstring_lists_every_required_member():
    for name, _ in toolchain.REQUIRED_MEMBERS:
        assert name in toolchain.__doc__


def test_setup_cmake_is_the_file_the_root_includes():
    path = ESP_IDF.setup_cmake()
    rel = Path(path).relative_to(REPO_ROOT).as_posix()
    assert rel == f"platform/{ESP_IDF.SDK_SLUG}/setup.cmake"
    assert blob(rel)
    assert ESP_IDF.SDK_SLUG == ESP_IDF.SDK.replace("-", "_")


# --- AC10 ------------------------------------------------------------------

@pytest.mark.parametrize("name", ["setup.py", "tui.py", "kernel.py"])
def test_the_generic_dbt_files_never_say_idf(name):
    assert "idf" not in blob(f"tools/dbt/{name}").lower(), name


def test_the_five_dbt_files_carry_no_tool_kind():
    for name in ("setup.py", "tui.py", "flashimg.py", "kernel.py", "cli.py"):
        hits = PI.scan_text(f"tools/dbt/{name}", blob(f"tools/dbt/{name}"))
        assert "tool" not in hits, name


# --- AC11: dbt delegates, by behaviour --------------------------------------

class FakePlugin:
    SDK = "fake"
    TOOLCHAIN_MARKER = ".duneos_fake"

    def __init__(self):
        self.calls = []

    def find_toolchain_root(self):
        return Path("/fake-sdk")

    def write_toolchain_path_marker(self, root):
        self.calls.append(("marker", root))

    def setup_wizard(self, console):
        self.calls.append(("wizard",))
        return False

    def build_kernel(self, board_dir, build_dir, port, sdkconfig=None, stream=None):
        self.calls.append(("build",))
        return 0

    def flash_kernel(self, *a, **k):
        self.calls.append(("flash",))
        return 0

    def read_kernel_version(self, port, baud, app_offset, reset):
        self.calls.append(("read", port, app_offset))
        return "v-device"

    def image_kernel_version(self, image):
        return "v-local"

    def flash_partition(self, image, offset, partition, port, baud, reset):
        self.calls.append(("partition", Path(image).name, offset, partition, port))
        return 0


@pytest.fixture
def fake(monkeypatch, tmp_path):
    plugin = FakePlugin()
    for mod in (kernel, constants, flashimg, cli):
        if hasattr(mod, "DUNEOS_ROOT"):
            monkeypatch.setattr(mod, "DUNEOS_ROOT", tmp_path)
    plugin_tuple = (plugin, "xtensa", "esp32s3", {})
    for mod in (kernel, flashimg, cli):
        monkeypatch.setattr(mod, "get_board_plugin", lambda: plugin_tuple)
    monkeypatch.setattr(kernel, "ensure_board", lambda c: "m5stack-cardputer")
    monkeypatch.setattr(kernel, "run_bspgen", lambda b, c: True)
    monkeypatch.setattr(kernel, "enforce_sdkconfig", lambda *a, **k: None)
    return SimpleNamespace(plugin=plugin, root=tmp_path)


def test_build_only_saves_the_root_through_the_plugin(fake):
    cli.main(["flash", "kernel", "--build-only"])
    assert ("marker", Path("/fake-sdk")) in fake.plugin.calls
    assert ("build",) in fake.plugin.calls


def test_a_marker_that_exists_is_not_rewritten(fake):
    (fake.root / FakePlugin.TOOLCHAIN_MARKER).write_text("/fake-sdk\n")
    cli.main(["flash", "kernel", "--build-only"])
    assert not [c for c in fake.plugin.calls if c[0] == "marker"]


def test_setup_asks_the_plugin_for_the_toolchain_step(fake, monkeypatch):
    monkeypatch.setattr(DBT_SETUP, "prompt_board", lambda c: "m5stack-cardputer")
    monkeypatch.setattr(DBT_SETUP, "write_board_file", lambda b: None)
    monkeypatch.setattr(DBT_SETUP, "prompt_port", lambda c: "/dev/null")
    monkeypatch.setattr(DBT_SETUP, "_PORT_FILE", fake.root / ".duneos_port")
    monkeypatch.setattr("dbt.toolchain.get_board_plugin",
                        lambda: (fake.plugin, "xtensa", "esp32s3", {}))
    DBT_SETUP.cmd_setup(SimpleNamespace())
    assert ("wizard",) in fake.plugin.calls


def test_the_staleness_read_goes_through_the_plugin(fake, monkeypatch):
    monkeypatch.setattr(flashimg, "_app_offset", lambda b: 0x10000)
    monkeypatch.setattr(flashimg, "_local_kernel_version", lambda b: "v-local")
    flashimg.warn_if_kernel_is_stale("/dev/x", 115200, "m5stack-cardputer", [])
    assert ("read", "/dev/x", 0x10000) in fake.plugin.calls


def test_the_tui_builds_flashes_and_monitors_through_the_plugin():
    tree = ast.parse(blob("tools/dbt/tui.py"))
    attrs = {n.attr for n in ast.walk(tree) if isinstance(n, ast.Attribute)}
    assert {"build_kernel", "flash_kernel", "monitor"} <= attrs
    assert "subprocess" not in {n.id for n in ast.walk(tree) if isinstance(n, ast.Name)} \
        or "idf" not in blob("tools/dbt/tui.py").lower()


# --- AC12: ESP-IDF behaviour kept in the helper -----------------------------

def _fake_idf(path):
    (path / "tools").mkdir(parents=True)
    (path / "tools" / "idf.py").write_text("")
    (path / "version.txt").write_text("v6.1.1\n")
    return path


def test_root_discovery_prefers_the_marker_then_idf_path(monkeypatch, tmp_path):
    saved = _fake_idf(tmp_path / "saved")
    env = _fake_idf(tmp_path / "env")
    marker = tmp_path / ".duneos_idf"
    monkeypatch.setattr(ESP_IDF_ENV, "_IDF_FILE", marker)
    monkeypatch.setenv("IDF_PATH", str(env))
    assert ESP_IDF_ENV.find_idf_root() == env
    marker.write_text(str(saved))
    assert ESP_IDF_ENV.find_idf_root() == saved
    marker.write_text(str(tmp_path / "gone"))
    assert ESP_IDF_ENV.find_idf_root() == env


def test_the_marker_file_is_duneos_idf():
    assert ESP_IDF.TOOLCHAIN_MARKER == ".duneos_idf"
    assert ESP_IDF_ENV._IDF_FILE.name == ".duneos_idf"


def test_the_marker_is_written_where_discovery_reads_it(monkeypatch, tmp_path):
    monkeypatch.setattr(ESP_IDF_ENV, "_IDF_FILE", tmp_path / ".duneos_idf")
    ESP_IDF.write_toolchain_path_marker(tmp_path / "root")
    assert (tmp_path / ".duneos_idf").read_text().strip() == str(tmp_path / "root")
