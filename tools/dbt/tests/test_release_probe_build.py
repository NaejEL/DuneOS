"""A release must not ship a kernel built with the SD probe or the liveness test hook."""

import pytest

from dbt import release


@pytest.mark.parametrize("value", ["ON", "1", "TRUE"])
def test_sd_probe_build_is_refused(value):
    error = release.probe_build_error(f"A:STRING=\nDUNEOS_SD_PROBE_BUILT:INTERNAL={value}\n")
    assert error is not None and "DUNEOS_SD_PROBE" in error


def test_liveness_hook_build_is_refused():
    error = release.probe_build_error("", "CONFIG_FOO=y\nCONFIG_DUNEOS_LIVENESS_TEST_HOOK=y\n")
    assert error is not None and "LIVENESS_TEST_HOOK" in error


@pytest.mark.parametrize("cache, sdkconfig", [
    ("", ""),
    ("DUNEOS_SD_PROBE_BUILT:INTERNAL=OFF\n", "# CONFIG_DUNEOS_LIVENESS_TEST_HOOK is not set\n"),
    ("DUNEOS_SD_PROBE_BUILT:INTERNAL=0\n", "CONFIG_DUNEOS_LIVENESS_TEST_HOOK_MS=5000\n"),
])
def test_clean_build_is_accepted(cache, sdkconfig):
    assert release.probe_build_error(cache, sdkconfig) is None


def test_run_release_asks_the_check():
    import inspect
    assert "probe_build_error(" in inspect.getsource(release.run_release)
