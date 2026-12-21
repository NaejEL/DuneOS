"""A release must not ship a build configured for the WiFi blob tracing wrappers."""

import pytest

from dbt import release


@pytest.mark.parametrize("value", ["ON", "1", "TRUE"])
def test_trace_build_is_refused(tmp_path, value):
    cache = tmp_path / "CMakeCache.txt"
    cache.write_text(f"CMAKE_BUILD_TYPE:STRING=\nDUNEOS_WIFI_BLOB_TRACE_BUILT:BOOL={value}\n")
    error = release.trace_build_error(cache.read_text())
    assert error is not None and "reconfigure" in error


@pytest.mark.parametrize("text", ["", "A:BOOL=ON\n",
                                  "DUNEOS_WIFI_BLOB_TRACE_BUILT:BOOL=OFF\n",
                                  "DUNEOS_WIFI_BLOB_TRACE_BUILT:BOOL=0\n"])
def test_release_cache_is_accepted(tmp_path, text):
    cache = tmp_path / "CMakeCache.txt"
    cache.write_text(text)
    assert release.trace_build_error(cache.read_text()) is None
