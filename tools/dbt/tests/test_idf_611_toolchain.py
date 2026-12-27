"""IDF-611-01 — the ESP-IDF version gate, activation, stale build dirs and full flash.

Every ESP-IDF tree here is built in tmp_path; nothing outside the repository is read or written.
"""
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt.toolchain import _esp_idf_env as ENV  # noqa: E402
from dbt.toolchain import esp_idf as ESP_IDF  # noqa: E402


def _tree(path: Path, version: str) -> Path:
    (path / "tools").mkdir(parents=True)
    (path / "tools" / "idf.py").write_text("")
    (path / "version.txt").write_text(f"v{version}\n")
    return path


@pytest.fixture
def isolated(monkeypatch, tmp_path):
    home = tmp_path / "home"
    home.mkdir()
    monkeypatch.setattr(Path, "home", classmethod(lambda cls: home))
    monkeypatch.delenv("IDF_PATH", raising=False)
    monkeypatch.delenv("IDF_TOOLS_PATH", raising=False)
    monkeypatch.setattr(ENV, "_IDF_FILE", tmp_path / ".duneos_idf")
    return home


@pytest.mark.parametrize("version, accepted", [
    ("6.1.1", True), ("6.1.0", True), ("6.1.9", True), ("6.0.1", False), ("6.2.0", False)])
def test_version_gate_accepts_only_6_1(isolated, tmp_path, monkeypatch, version, accepted):
    root = _tree(tmp_path / "idf", version)
    monkeypatch.setenv("IDF_PATH", str(root))
    assert (ENV.find_idf_root() == root) is accepted
    if not accepted:
        why = ENV.explain_missing()
        assert "v6.1.1" in why and f"v{version}" in why


def test_version_label_is_6_1_x():
    assert ESP_IDF.version() == "v6.1.x"


def test_git_clone_with_tools_dir(isolated, tmp_path, monkeypatch):
    root = _tree(tmp_path / "esp-idf-v6.0.1", "6.1.1")   # the name lies: the tree's own version counts
    tools = tmp_path / "tools-here"
    tools.mkdir()
    monkeypatch.setenv("IDF_PATH", str(root))
    monkeypatch.setenv("IDF_TOOLS_PATH", str(tools))
    assert ENV.idf_tools_path() == tools
    assert ENV.find_idf_activate_script(root) is None
    monkeypatch.delenv("IDF_TOOLS_PATH")
    assert ENV.idf_tools_path(root) == isolated / ".espressif"
    (isolated / ".espressif-6.1.1").mkdir()
    assert ENV.idf_tools_path(root) == isolated / ".espressif-6.1.1"


def test_git_clone_env_comes_from_idf_tools_export(isolated, tmp_path, monkeypatch):
    root = _tree(tmp_path / "clone", "6.1.1")
    (root / "tools" / "idf_tools.py").write_text(
        "print('PATH=/tool/bin:$PATH')\nprint('IDF_PYTHON_ENV_PATH=/py')\n")
    tools = tmp_path / "tools-here"
    tools.mkdir()
    monkeypatch.setenv("IDF_TOOLS_PATH", str(tools))
    env = ENV._activation_env(root)
    assert env["PATH"].startswith("/tool/bin:")
    assert env["IDF_PYTHON_ENV_PATH"] == "/py"
    assert env["IDF_PATH"] == str(root)
    assert not list(isolated.iterdir())


def test_installer_layout_uses_its_own_activation_script(isolated, tmp_path):
    base = tmp_path / "espressif"
    root = _tree(base / "v6.1.1" / "esp-idf", "6.1.1")
    (base / "tools").mkdir()
    own = base / "tools" / "activate_idf_v6.1.1.sh"
    own.write_text("echo PATH=/own/bin\necho IDF_PYTHON_ENV_PATH=/own/py\n")
    other = base / "tools" / "activate_idf_v6.0.1.sh"
    other.write_text("echo PATH=/other/bin\n")
    assert ENV.find_idf_activate_script(root) == own
    env = ENV._activation_env(root)
    assert env["PATH"].startswith("/own/bin:")
    assert env["IDF_PYTHON_ENV_PATH"] == "/own/py"


def test_activation_script_of_another_version_is_refused(isolated, tmp_path):
    base = tmp_path / "espressif"
    root = _tree(base / "v6.1.1" / "esp-idf", "6.1.1")
    (base / "tools").mkdir()
    (base / "tools" / "activate_idf_v6.0.1.sh").write_text("echo PATH=/other/bin\n")
    assert ENV.find_idf_activate_script(root) is None


def test_build_dir_of_another_idf_is_refused_with_one_message(tmp_path):
    root = tmp_path / "idf611"
    build = tmp_path / "build-x"
    build.mkdir()
    (build / "CMakeCache.txt").write_text("esp-idf_SOURCE_DIR:STATIC=/somewhere/v6.0.1/esp-idf\n")
    msg = ENV.stale_build_problem(build, root)
    assert str(build) in msg and "rm -rf" in msg
    (build / "CMakeCache.txt").write_text(f"esp-idf_SOURCE_DIR:STATIC={root}\n")
    assert ENV.stale_build_problem(build, root) == ""


def test_an_esp_idf_reached_through_a_symlink_is_the_same_one(tmp_path):
    """CMake writes the real path into its cache; .duneos_idf or IDF_PATH may name the link."""
    root = _tree(tmp_path / "esp-idf-v6.1.1", "6.1.1")
    link = tmp_path / "esp-idf"
    link.symlink_to(root, target_is_directory=True)
    build = tmp_path / "build-x"
    build.mkdir()
    (build / "CMakeCache.txt").write_text(f"esp-idf_SOURCE_DIR:STATIC={root}\n")
    assert ENV.stale_build_problem(build, link) == ""
    link.unlink()
    link.symlink_to(_tree(tmp_path / "other", "6.1.1"), target_is_directory=True)
    assert str(build) in ENV.stale_build_problem(build, link)


def test_sdkconfig_of_6_0_is_refused(tmp_path):
    build = tmp_path / "build-x"
    build.mkdir()
    cfg = build / "sdkconfig"
    cfg.write_text("# Espressif IoT Development Framework (ESP-IDF) 6.0.1 Project Configuration\n")
    assert str(build) in ENV.stale_build_problem(build, tmp_path / "idf")
    cfg.write_text("# Espressif IoT Development Framework (ESP-IDF) 6.1.1 Project Configuration\n")
    assert ENV.stale_build_problem(build, tmp_path / "idf") == ""


def test_apps_are_built_with_the_compiler_of_the_selected_esp_idf(isolated, monkeypatch):
    def compiler(tools, version):
        bin_dir = tools / "tools" / "xtensa-esp-elf" / version / "xtensa-esp-elf" / "bin"
        bin_dir.mkdir(parents=True)
        (bin_dir / "xtensa-esp32s3-elf-gcc").write_text("")
        return bin_dir / "xtensa-esp32s3-elf-gcc"

    monkeypatch.setattr(ESP_IDF.shutil, "which", lambda _name: None)
    root = _tree(isolated / "esp-idf", "6.1.1")
    monkeypatch.setattr(ESP_IDF, "find_toolchain_root", lambda: root)
    other = compiler(isolated / ".espressif", "esp-15.9.0_20990101")
    own = compiler(isolated / ".espressif-6.1.1", "esp-15.2.0_20251204")
    assert ESP_IDF.find_compiler("xtensa-esp32s3", "esp32s3")["cc"] == own
    monkeypatch.setenv("IDF_TOOLS_PATH", str(isolated / ".espressif"))
    assert ESP_IDF.find_compiler("xtensa-esp32s3", "esp32s3")["cc"] == other


def test_kernel_flash_always_writes_everything(tmp_path):
    args = ESP_IDF.flash_args(tmp_path / "build-x", "/dev/ttyX", tmp_path / "sdkconfig")
    assert args[-2:] == ["flash", "--all"]
    assert "-p" in args and "/dev/ttyX" in args


def test_every_container_and_the_qemu_pin_name_6_1_1():
    import re
    for rel in (".github/workflows/ci.yml", ".github/workflows/release.yml"):
        text = (REPO_ROOT / rel).read_text()
        images = re.findall(r"container:\s*(\S+)", text)
        assert images and all(i == "espressif/idf:v6.1.1" for i in images), rel
    dockerfile = (REPO_ROOT / ".devcontainer" / "Dockerfile").read_text()
    assert "DOCKER_TAG=v6.1.1" in dockerfile
    assert ESP_IDF.QEMU_TOOL_VERSION == "esp_develop_9.2.2_20260417"
    assert ESP_IDF.QEMU_TOOL_VERSION in (REPO_ROOT / "docs" / "qemu-test-bench.md").read_text()


def test_companion_recipe_names_its_own_idf_and_refuses_another(tmp_path):
    import yaml
    from dbt import companion

    recipe = yaml.safe_load(
        (REPO_ROOT / "firmware/esp_hosted_slave_c6/recipe.yaml").read_text())
    assert str(recipe["idf"]) == "6.0.1"
    old = _tree(tmp_path / "old", "6.0.1")
    new = _tree(tmp_path / "new", "6.1.1")
    assert companion.idf_problem("6.0.1", old) == ""
    problem = companion.idf_problem("6.0.1", new)
    assert "v6.0.1" in problem and "v6.1.1" in problem


def test_companion_build_stops_before_fetching_on_the_wrong_idf(tmp_path):
    from dbt import companion

    ran = []
    out = []
    new = _tree(tmp_path / "new", "6.1.1")
    rc = companion.build("esp_hosted_slave_c6_sdio", root=REPO_ROOT,
                         runner=lambda cmd, cwd: ran.append(cmd) or 0,
                         idf_cmd=["idf.py"], idf_root=new, out=out.append)
    assert rc != 0 and ran == []
    assert any("v6.0.1" in line for line in out)


def test_companion_catalogue_and_firmware_lock_still_record_6_0_1():
    assert "version: 6.0.1" in (REPO_ROOT / "firmware/esp_hosted_slave_c6/dependencies.lock").read_text()


def test_the_board_scripts_parse():
    from dbt import shell

    for name in ("idf-611-smoke", "idf-611-ram", "idf-611-console-log"):
        steps = shell.parse_script(REPO_ROOT / "tests" / "board" / f"{name}.yaml")
        assert steps, name


def _tracked(rel):
    return (REPO_ROOT / rel).read_text()


def test_dsi_display_registers_on_vsync_only():
    src = _tracked("arch/riscv32/hal/hal_dsi_display_idf.c")
    assert ".on_vsync = on_vsync" in src
    assert "on_refresh_done" not in src and "on_frame_buf_complete" not in src


def test_no_sdmmc_host_init_wrap_remains():
    assert "__wrap_sdmmc_host_init" not in _tracked("arch/xtensa_esp32s3/hal/hal_wifi_hosted.c")
    assert "sdmmc_host_init" not in _tracked("arch/riscv32/arch.cmake").replace(
        "sdmmc_host_init()", "")


def test_fatfs_buffers_stay_where_6_0_put_them(regenerated_root):
    """6.1's ff_memalloc() reads CONFIG_FATFS_ALLOC_PREFER_EXTRAM only with the aligned option
    on, so a PSRAM board needs it; off, the call is 6.0's plain malloc()."""
    from dbt.sdkconfig_check import declared_config
    seen = set()
    for fragment in sorted((regenerated_root / "boards").glob("*/sdkconfig.board")):
        got = declared_config([regenerated_root / "sdkconfig.defaults", fragment])
        if not (fragment.parent / "idf_target.txt").exists():
            continue    # not an ESP-IDF board
        psram = got["CONFIG_SPIRAM"]
        assert got["CONFIG_FATFS_ALLOC_PREFER_ALIGNED_WORK_BUFFERS"] == psram, fragment.parent.name
        seen.add(psram)
    assert seen == {"y", "n"}


def test_kconfig_defaults_for_6_1():
    text = _tracked("sdkconfig.defaults")
    assert "CONFIG_ESP_WIFI_ENABLE_WPA3_OWE_SOFTAP=n" in text
    bspgen = _tracked("tools/duneos-bspgen.py")
    assert '"CONFIG_ESP_SYSTEM_MEMPROT=n"' in bspgen
    assert "CONFIG_ESP_SYSTEM_MEMPROT_FEATURE" not in bspgen


def test_a_chip_without_a_radio_takes_the_radio_settings_of_sdkconfig_defaults(regenerated_root):
    """There CONFIG_ESP_WIFI_* derives from CONFIG_WIFI_RMT_*, so a value of
    sdkconfig.defaults that is not repeated under the second name never reaches the build:
    the host announces the feature, and dbt refuses the board's next build."""
    from dbt.sdkconfig_check import declared_config
    policy = {k: v for k, v in declared_config([REPO_ROOT / "sdkconfig.defaults"]).items()
              if k.startswith("CONFIG_ESP_WIFI_")}
    assert policy["CONFIG_ESP_WIFI_ENABLE_WPA3_OWE_SOFTAP"] == "n"
    p4 = []
    for fragment in sorted((regenerated_root / "boards").glob("*/sdkconfig.board")):
        got = declared_config([fragment])
        if not (fragment.parent / "idf_target.txt").exists():
            continue    # not an ESP-IDF board
        if (fragment.parent / "idf_target.txt").read_text().strip() != "esp32p4":
            assert not any(k.startswith("CONFIG_WIFI_RMT_") for k in got), fragment.parent.name
            continue
        p4.append(fragment.parent.name)
        for key, value in policy.items():
            if key in ("CONFIG_ESP_WIFI_CACHE_TX_BUFFER_NUM",  # offered only with SPIRAM_TRY_ALLOCATE_WIFI_LWIP
                       "CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER"):   # already the remote choice's default
                continue
            assert got.get(key.replace("ESP_WIFI", "WIFI_RMT")) == value, (fragment.parent.name, key)
    assert p4 == ["esp32p4-devkitm", "guition-jc4880p443c"]


def test_the_lock_file_is_on_6_1_1_and_keeps_its_target():
    lock = _tracked("dependencies.lock")
    assert "    version: 6.1.1\n" in lock and "version: 6.0.1" not in lock
    assert "target: esp32s3" in lock


def test_the_log_writer_is_installed_at_boot():
    platform = _tracked("platform/esp_idf/duneos_entry/platform.c")
    assert "esp_log_set_vprintf(console_log_vprintf)" in platform
    assert "console_log.c" in _tracked("platform/esp_idf/duneos_entry/CMakeLists.txt")


def test_build_kernel_itself_refuses_a_stale_build_dir(tmp_path, monkeypatch):
    root = tmp_path / "idf611"
    build = tmp_path / "build-x"
    build.mkdir()
    (build / "CMakeCache.txt").write_text("esp-idf_SOURCE_DIR:STATIC=/somewhere/v6.0.1/esp-idf\n")
    monkeypatch.setattr(ESP_IDF, "find_toolchain_root", lambda: root)
    monkeypatch.setattr(ESP_IDF, "_run_idf", lambda *a, **k: pytest.fail("idf.py must not run"))
    with pytest.raises(SystemExit) as exc:
        ESP_IDF.build_kernel(tmp_path / "boards", build, None)
    assert str(build) in str(exc.value) and "rm -rf" in str(exc.value)
