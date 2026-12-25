# platform/pico_sdk/setup.cmake
#
# The pico-sdk plugin (tools/dbt/toolchain/pico_sdk.py) compiles the image itself, so no
# CMake project drives this chip. The root CMakeLists.txt includes this file for a board
# whose `sdk:` is pico-sdk, and stops with the way to build it.
message(FATAL_ERROR
    "boards with sdk: pico-sdk are built by dbt, not by CMake: "
    "python3 tools/dbt.py flash kernel --build-only")
