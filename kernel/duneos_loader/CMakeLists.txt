get_filename_component(DUNEOS_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")

idf_component_register(
    SRCS ${DUNEOS_LOADER_SRCS}
    INCLUDE_DIRS ${DUNEOS_LOADER_INCLUDE_DIRS}
    PRIV_INCLUDE_DIRS ${DUNEOS_LOADER_PRIV_INCLUDE_DIRS}
    REQUIRES duneos_kernel heap esp_mm
)

# LEG-41, second line of defence only — the primary bound is the pre-parse scan
# in src/manifest_depth.c. Set here rather than in third_party/cjson/cJSON.h so
# a submodule update cannot drop it.
#
# 16 is two orders below cJSON's stock 1000, and is reached only if a call site
# ever parses a manifest without the gate. It is NOT a budgeted chain: at 16
# levels the descent is 416 + 64*16 = 1440 B, i.e. 768 B above the 672 B
# fixed-depth maximum of the load path, and manifest_depth.h says why nothing
# should be spent above that maximum at all — parse_string's callees, and
# cJSON's per-item allocations from inside the descent, are counted in neither
# figure. So this is a net against a bug, not a second budget; the acceptance
# criteria rest on the gate.
target_compile_definitions(${COMPONENT_LIB} PRIVATE CJSON_NESTING_LIMIT=16)

# NET-RAM-04: the plain ESP32 opens exec overflow ranges (several, one per app that cannot sit in
# its IRAM-only part). The ESP32-S3 opens at most two, each sized to one load its fixed pool cannot
# serve (CONFIG_DUNEOS_EXEC_OVERFLOW_KB); every other target compiles the overflow out and keeps the
# static RAM it had.
if(IDF_TARGET STREQUAL "esp32s3")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DUNEOS_EXEC_POOL_MAX_OVERFLOW=2)
elseif(NOT IDF_TARGET STREQUAL "esp32")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DUNEOS_EXEC_POOL_MAX_OVERFLOW=0)
endif()
