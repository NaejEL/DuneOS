cmake_minimum_required(VERSION 3.16)

# The generic part of the build root (ADR 064): which board, which SDK. Everything an
# SDK needs before project() — its configuration files, its component directories, its
# own project.cmake — is in platform/<sdk>/setup.cmake.
set(DUNEOS_ROOT "${CMAKE_CURRENT_LIST_DIR}")

# Always read .duneos_board — cmake args (-DDUNEOS_BOARD=) are intentionally
# ignored so the VS Code extension cannot silently override the per-developer
# board choice stored in .duneos_board (which is gitignored).
if(EXISTS "${DUNEOS_ROOT}/.duneos_board")
    file(READ "${DUNEOS_ROOT}/.duneos_board" DUNEOS_BOARD)
    string(STRIP "${DUNEOS_BOARD}" DUNEOS_BOARD)
    # Make CMake re-run configure whenever .duneos_board changes.
    configure_file(
        "${DUNEOS_ROOT}/.duneos_board"
        "${CMAKE_CURRENT_BINARY_DIR}/.duneos_board.stamp"
        COPYONLY
    )
else()
    set(DUNEOS_BOARD "esp32s3-devkitc")
endif()

# Detect a board switch in this build tree: its cached configuration was made for
# another board's settings. The SDK's setup file words the remedy for its own tooling;
# the check after it is the backstop for an SDK that does not.
set(_BOARD_STAMP "${CMAKE_CURRENT_BINARY_DIR}/duneos_last_board.stamp")
set(DUNEOS_LAST_BOARD "")
if(EXISTS "${_BOARD_STAMP}")
    file(READ "${_BOARD_STAMP}" DUNEOS_LAST_BOARD)
    string(STRIP "${DUNEOS_LAST_BOARD}" DUNEOS_LAST_BOARD)
endif()
set(DUNEOS_BOARD_SWITCHED FALSE)
if(NOT "${DUNEOS_LAST_BOARD}" STREQUAL "" AND NOT "${DUNEOS_LAST_BOARD}" STREQUAL "${DUNEOS_BOARD}")
    set(DUNEOS_BOARD_SWITCHED TRUE)
endif()
file(WRITE "${_BOARD_STAMP}" "${DUNEOS_BOARD}")

# The board's SDK is the `sdk:` line of its board.yaml; a board without one builds
# with the default SDK, as dbt's plugin lookup does. The slug names the directory.
set(DUNEOS_SDK_SLUG "esp_idf")
file(STRINGS "${DUNEOS_ROOT}/boards/${DUNEOS_BOARD}/board.yaml" _SDK_LINE
     REGEX "^[ \t]*sdk:" LIMIT_COUNT 1)
if(_SDK_LINE)
    string(REGEX REPLACE "^[ \t]*sdk:[ \t]*" "" _SDK_NAME "${_SDK_LINE}")
    string(REGEX REPLACE "[ \t]*#.*$" "" _SDK_NAME "${_SDK_NAME}")
    string(REGEX REPLACE "[\"' \t\r]" "" _SDK_NAME "${_SDK_NAME}")
    if(NOT "${_SDK_NAME}" STREQUAL "")
        string(REPLACE "-" "_" DUNEOS_SDK_SLUG "${_SDK_NAME}")
    endif()
endif()

set(_SDK_SETUP "${DUNEOS_ROOT}/platform/${DUNEOS_SDK_SLUG}/setup.cmake")
if(NOT EXISTS "${_SDK_SETUP}")
    message(FATAL_ERROR
        "\nBoard '${DUNEOS_BOARD}' builds with SDK '${DUNEOS_SDK_SLUG}', which has no setup file.\n"
        "Expected: ${_SDK_SETUP}\n"
        "A new SDK adds platform/<sdk>/setup.cmake (docs/dev/adding-an-architecture.md).\n"
    )
endif()
include("${_SDK_SETUP}")

if(DUNEOS_BOARD_SWITCHED)
    message(FATAL_ERROR
        "\nBoard changed: '${DUNEOS_LAST_BOARD}' → '${DUNEOS_BOARD}'.\n"
        "This build tree holds the other board's configuration. Start from a clean build\n"
        "tree, or let `python tools/dbt.py flash kernel` build each board in its own.\n"
    )
endif()

project(duneos)
