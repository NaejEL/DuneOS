"""One build of the RP2350 bare image per test session, shared by the image tests."""
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools"))

BOARD = "waveshare-rp2350-touch-lcd-28"


def tools_or_none(arch="arm"):
    from dbt.toolchain import pico_sdk
    sdk = pico_sdk.sdk_dir()
    folder = pico_sdk.tool_dir(pico_sdk.ARM_TOOL if arch == "arm" else pico_sdk.RISCV_TOOL)
    if sdk is None or folder is None:
        return None
    return pico_sdk.find_compiler("arm_cortex_m" if arch == "arm" else "riscv32", "rp2350"), sdk


@pytest.fixture(scope="session")
def neutral_tools(tmp_path_factory):
    """The compiler search without the developer's gitignored `.duneos_pico_sdk` marker."""
    from dbt.toolchain import pico_sdk
    patch = pytest.MonkeyPatch()
    patch.setattr(pico_sdk, "DUNEOS_ROOT", tmp_path_factory.mktemp("no-marker"))
    yield
    patch.undo()


@pytest.fixture(scope="session")
def built_image(neutral_tools, regenerated_root, tmp_path_factory):
    found = tools_or_none()
    if found is None:
        pytest.skip("the pinned arm compiler and pico-sdk are not fetched "
                    "(python3 tools/dbt.py setup); the arm-image CI job runs these")
    from dbt.toolchain import _pico_image
    tc, sdk = found
    out = tmp_path_factory.mktemp("rp2350-image")
    rc = _pico_image.build(regenerated_root / "boards" / BOARD, out, tc, sdk)
    assert rc == 0
    return out


@pytest.fixture(scope="session")
def built_riscv_image(neutral_tools, regenerated_root, tmp_path_factory):
    found = tools_or_none("riscv")
    if found is None:
        pytest.skip("the pinned riscv compiler and pico-sdk are not fetched; the arm-image CI job runs these")
    from dbt.toolchain import _pico_image
    tc, sdk = found
    out = tmp_path_factory.mktemp("rp2350-riscv-image")
    assert _pico_image.build(regenerated_root / "boards" / BOARD, out, tc, sdk, arch="riscv") == 0
    return out
