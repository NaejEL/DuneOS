# The C library of the whole image: DuneOS's build of third_party/picolibc (tools/dbt/applibc.py), its headers for every
# component and its archive for the link, in the place of the compiler's. ESP-IDF reads this file before any component:
# the compiler's specs file is copied with our two directories first. The bootloader keeps ESP-IDF's own.
get_filename_component(_duneos_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

# The machine flags the image is built with, and the two options that change the code of every C file.
set(_libc_flags "")
file(STRINGS "${IDF_TOOLCHAIN_BUILD_DIR}/cflags" _lines)
foreach(_line ${_lines})
    if(_line MATCHES "^\"?-m" AND NOT _line MATCHES "mfix-esp32-psram|disable-hardware-atomics")
        string(REPLACE "\"" "" _line "${_line}")
        list(APPEND _libc_flags "${_line}")
    endif()
endforeach()
if(CONFIG_IDF_TARGET_ESP32 AND CONFIG_SPIRAM_CACHE_WORKAROUND)
    list(APPEND _libc_flags -mfix-esp32-psram-cache-issue)
    foreach(_how dupldst memw nops)
        string(TOUPPER ${_how} _name)
        if(CONFIG_SPIRAM_CACHE_WORKAROUND_STRATEGY_${_name})
            list(APPEND _libc_flags -mfix-esp32-psram-cache-strategy=${_how})
        endif()
    endforeach()
endif()
idf_toolchain_remove_flags(COMPILE_OPTIONS "-mdisable-hardware-atomics")
if(CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND)
    list(APPEND _libc_flags -mdisable-hardware-atomics)
    idf_toolchain_add_flags(COMPILE_OPTIONS "-mdisable-hardware-atomics")
endif()

idf_build_get_property(_python PYTHON)
execute_process(
    COMMAND ${CMAKE_COMMAND} -E env "PYTHONPATH=${_duneos_root}/tools"
            ${_python} -m dbt.applibc ${CMAKE_C_COMPILER} ${_libc_flags}
    WORKING_DIRECTORY "${_duneos_root}"
    OUTPUT_VARIABLE _out OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "The kernel's C library did not build (tools/dbt/applibc.py).")
endif()
string(REPLACE "\n" ";" _out "${_out}")
list(GET _out 0 DUNEOS_LIBC_ARCHIVE)
list(GET _out 1 DUNEOS_LIBC_INCLUDE)
list(GET _out 2 DUNEOS_PICOLIBC_SOURCES)

# One directory for the link: our archive as libc.a, and an empty libm.a, because PicoLibc's CMake build puts the
# mathematics in libc.a and the compiler would take its own for `-lm`.
set(_libc_dir "${CMAKE_BINARY_DIR}/duneos_libc")
file(MAKE_DIRECTORY "${_libc_dir}")
configure_file("${DUNEOS_LIBC_ARCHIVE}" "${_libc_dir}/libc.a" COPYONLY)
file(WRITE "${_libc_dir}/libm.a" "!<arch>\n")

execute_process(COMMAND ${CMAKE_C_COMPILER} --print-file-name=picolibc.specs
                OUTPUT_VARIABLE _specs OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT EXISTS "${_specs}")
    message(FATAL_ERROR "This compiler has no picolibc.specs: ${CMAKE_C_COMPILER}")
endif()
file(READ "${_specs}" _text)
# CMake's compiler checks lose data they need under --gc-sections; the project adds it to its own link.
string(REPLACE "--gc-sections" "" _text "${_text}")
string(REPLACE " " "\\ " _inc "${DUNEOS_LIBC_INCLUDE}")
string(REPLACE " " "\\ " _lib "${_libc_dir}")
foreach(_part "*cpp:\n|-isystem ${_inc} " "*cc1plus:\n|-isystem ${_inc} " "*link:\n|-L${_lib} ")
    string(REPLACE "|" ";" _part "${_part}")
    list(GET _part 0 _head)
    list(GET _part 1 _ours)
    string(FIND "${_text}" "${_head}" _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR "${_specs} has no ${_head}: update platform/esp_idf/esp_libc/project_include.cmake")
    endif()
    string(REPLACE "${_head}" "${_head}${_ours}" _text "${_text}")
endforeach()
# Named after the build of the library: another one compiles every file again.
string(SHA256 _id "${DUNEOS_LIBC_INCLUDE}")
string(SUBSTRING "${_id}" 0 8 _id)
set(_ours_specs "${CMAKE_BINARY_DIR}/specs/picolibc-${_id}.specs")
file(WRITE "${_ours_specs}.new" "${_text}")
configure_file("${_ours_specs}.new" "${_ours_specs}" COPYONLY)

idf_toolchain_remove_flags(COMPILE_OPTIONS "-specs=.*picolibc.*")
idf_toolchain_add_flags(COMPILE_OPTIONS "\"-specs=${_ours_specs}\"")
idf_toolchain_rerun_abi_detection()
