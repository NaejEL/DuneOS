"""DBT-SDKCONFIG-02: every idf.py child runs with KCONFIG_DEFAULTS_POLICY=kconfig.

Without it a build tree configured before a Kconfig default changed kept the
cached `# default:` value (board run 4: TMPFS reserve stayed 8 instead of 32).
The runners are faked, so no IDF is needed; a value the developer already
exported must survive.
"""

import ast
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from dbt import qemu as QEMU                 # noqa: E402
from dbt.toolchain import _esp_idf_env as SETUP   # noqa: E402
from dbt.toolchain import esp_idf as ESP_IDF  # noqa: E402

VAR = "KCONFIG_DEFAULTS_POLICY"


class _Proc:
    returncode = 0
    stdout = iter(())

    def poll(self):
        return 0

    def wait(self, timeout=None):
        return 0


class _Fake:
    def __init__(self):
        self.calls = []

    def __call__(self, cmd, **kw):
        self.calls.append((cmd, kw))
        return _Proc()


@pytest.fixture
def idf(monkeypatch, tmp_path):
    """A fake IDF install whose env carries no policy, and fake runners."""
    monkeypatch.delenv(VAR, raising=False)
    (tmp_path / "tools").mkdir()
    (tmp_path / "tools" / "idf.py").write_text("")
    monkeypatch.setattr(ESP_IDF, "find_toolchain_root", lambda: tmp_path)
    monkeypatch.setattr(ESP_IDF, "_active_idf_target", lambda: "esp32s3")
    monkeypatch.setattr(ESP_IDF, "_hook_process_cleanup", lambda: None)
    monkeypatch.setattr(SETUP, "_activation_env",
                        lambda root: {"PATH": "/bin", "IDF_TARGET": "x"})
    monkeypatch.setattr(SETUP, "idf_python", lambda root: Path(sys.executable))
    run, popen = _Fake(), _Fake()
    monkeypatch.setattr(ESP_IDF.subprocess, "run", run)
    monkeypatch.setattr(ESP_IDF.subprocess, "Popen", popen)
    monkeypatch.setattr(ESP_IDF, "_LIVE_IDF_PROCS", set())
    return SimpleNamespace(root=tmp_path, run=run, popen=popen)


def _env(fake):
    assert len(fake.calls) == 1
    return fake.calls[0][1]["env"]


def test_kernel_build_runs_idf_with_the_kconfig_policy(idf, tmp_path):
    ESP_IDF.build_kernel(tmp_path / "b", tmp_path / "b", None)
    assert _env(idf.run)[VAR] == "kconfig"


def test_kernel_flash_through_idf_runs_with_the_kconfig_policy(idf, tmp_path):
    ESP_IDF.flash_kernel(tmp_path, "/dev/ttyACM1", 460800, [])
    assert _env(idf.run)[VAR] == "kconfig"


def test_monitor_runs_idf_with_the_kconfig_policy(idf):
    ESP_IDF.monitor("/dev/ttyACM1")
    assert _env(idf.run)[VAR] == "kconfig"


def test_qemu_build_runs_idf_with_the_kconfig_policy(idf, monkeypatch, tmp_path):
    monkeypatch.setattr(ESP_IDF, "find_qemu", lambda: tmp_path / "qemu" / "qemu-system-xtensa")
    monkeypatch.setattr(QEMU, "chunk_reader", lambda stream: iter(()))
    monkeypatch.setattr(QEMU, "run_loop", lambda reader, consume, timeout: "eof")
    ESP_IDF.run_qemu(tmp_path / "b", None, 1.0, lambda chunk: None)
    assert _env(idf.popen)[VAR] == "kconfig"


def test_the_idf_environment_keeps_its_own_variables(idf, tmp_path):
    ESP_IDF.build_kernel(tmp_path / "b", tmp_path / "b", None)
    env = _env(idf.run)
    assert env["PATH"] == "/bin" and env["IDF_TARGET"] == "esp32s3"


def test_the_bash_fallback_without_an_idf_python_also_carries_the_policy(
        idf, monkeypatch, tmp_path):
    monkeypatch.setattr(SETUP, "idf_python", lambda root: None)
    ESP_IDF.build_kernel(tmp_path / "b", tmp_path / "b", None)
    cmd, kw = idf.run.calls[0]
    assert cmd[0] == "bash"
    assert kw["env"][VAR] == "kconfig"


@pytest.mark.parametrize("value", ["sdkconfig", "interactive"])
def test_a_policy_the_developer_exported_is_preserved(idf, monkeypatch, tmp_path,
                                                      value):
    monkeypatch.setattr(SETUP, "_activation_env",
                        lambda root: {"PATH": "/bin", VAR: value})
    ESP_IDF.build_kernel(tmp_path / "b", tmp_path / "b", None)
    assert _env(idf.run)[VAR] == value


def test_a_policy_exported_in_the_shell_survives_the_bash_fallback(
        idf, monkeypatch, tmp_path):
    monkeypatch.setenv(VAR, "interactive")
    monkeypatch.setattr(SETUP, "idf_python", lambda root: None)
    ESP_IDF.build_kernel(tmp_path / "b", tmp_path / "b", None)
    assert _env(idf.run)[VAR] == "interactive"


def test_build_idf_env_carries_the_policy_for_the_tui_and_every_caller(
        monkeypatch, tmp_path):
    monkeypatch.delenv(VAR, raising=False)
    monkeypatch.setattr(SETUP, "_activation_env", lambda root: {"PATH": "/bin"})
    assert SETUP.build_idf_env(tmp_path)[VAR] == "kconfig"


def test_build_idf_env_carries_the_policy_without_an_activation_script(
        monkeypatch, tmp_path):
    monkeypatch.delenv(VAR, raising=False)
    monkeypatch.setattr(SETUP, "find_idf_activate_script", lambda root: None)
    assert SETUP.build_idf_env(tmp_path)[VAR] == "kconfig"


def test_build_idf_env_keeps_a_policy_exported_in_the_shell(monkeypatch, tmp_path):
    monkeypatch.setenv(VAR, "sdkconfig")
    monkeypatch.setattr(SETUP, "find_idf_activate_script", lambda root: None)
    assert SETUP.build_idf_env(tmp_path)[VAR] == "sdkconfig"


def test_the_tui_reaches_idf_only_through_the_plugin():
    text = (REPO_ROOT / "tools" / "dbt" / "tui.py").read_text(encoding="utf-8")
    assert "find_idf_root" not in text and "build_idf_env" not in text
    tree = ast.parse((REPO_ROOT / "tools" / "dbt" / "toolchain" / "_esp_idf_env.py").read_text())
    fn = next(n for n in ast.walk(tree)
              if isinstance(n, ast.FunctionDef) and n.name == "build_idf_env")
    called = {c.func.id for c in ast.walk(fn)
              if isinstance(c, ast.Call) and isinstance(c.func, ast.Name)}
    assert "with_kconfig_policy" in called
    assert "environ" not in ast.unparse(fn)


def test_the_windows_script_sets_the_policy_only_when_unset(idf, monkeypatch, tmp_path):
    seen = {}

    def fake_run(cmd, **kw):
        seen["bat"] = Path(cmd[-1]).read_text()
        return SimpleNamespace(returncode=0)

    monkeypatch.setattr(ESP_IDF.platform, "system", lambda: "Windows")
    monkeypatch.setattr(ESP_IDF.subprocess, "run", fake_run)
    ESP_IDF.build_kernel(tmp_path / "b", tmp_path / "b", None)
    bat = seen["bat"]
    line = f'if not defined {VAR} set "{VAR}=kconfig"'
    assert line in bat
    assert bat.index("export.bat") < bat.index(line) < bat.index("idf.py ")
