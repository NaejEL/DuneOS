# The kernel's source list for a platform on DuneOS's own scheduler, which dbt compiles without a CMake project:
#   cmake -DDUNEOS_ROOT=... -DDUNEOS_ARCH=... -DCONFIG_FILE=... -DOUT=... -P kernel/dsched_kernel.cmake
# It reads the same sources.cmake files as the ESP-IDF build, so a file added there is built here too. CONFIG_FILE
# holds the board's CONFIG_x=y lines. OUT gets one `src <path>` or `inc <path>` line per item.
file(STRINGS "${CONFIG_FILE}" _lines REGEX "^CONFIG_[A-Z0-9_]+=")
foreach(_line ${_lines})
    string(REGEX MATCH "^(CONFIG_[A-Z0-9_]+)=(.*)$" _ "${_line}")
    set(${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
endforeach()

include("${DUNEOS_ROOT}/kernel/duneos_kernel/sources.cmake")
include("${DUNEOS_ROOT}/kernel/duneos_loader/sources.cmake")
include("${DUNEOS_ROOT}/kernel/duneos_posix/sources.cmake")

# FreeRTOS's side of the OSAL, the USB driver of the DWC2 chips, and FAT while no such board has a card driver.
list(FILTER DUNEOS_KERNEL_SRCS EXCLUDE REGEX "src/vfs/vfs_fat|src/vfs/fat/|third_party/fatfs/")
list(REMOVE_ITEM DUNEOS_KERNEL_SRCS "src/osal_freertos.c" "src/osal_freertos_esp.c" "src/drivers/usb/drv_usb.c" "src/drivers/usb/usb_desc.c"
     "src/drivers/usb/drv_usb_cdc.c")
list(APPEND DUNEOS_KERNEL_SRCS "src/osal_dsched.c")
if(CONFIG_DUNEOS_DRV_USB_CDC)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/cdc_tx.c")
endif()
foreach(_f dsched dsched_timer dsched_class dsched_sync dsched_service)
    list(APPEND DUNEOS_KERNEL_SRCS "${DUNEOS_ROOT}/lib/sched/${_f}.c")
endforeach()

set(_out "")
macro(emit KIND BASE)
    foreach(_item ${ARGN})
        if(NOT IS_ABSOLUTE "${_item}")
            set(_item "${DUNEOS_ROOT}/${BASE}/${_item}")
        endif()
        get_filename_component(_item "${_item}" ABSOLUTE)
        string(APPEND _out "${KIND} ${_item}\n")
    endforeach()
endmacro()
emit(src kernel/duneos_kernel ${DUNEOS_KERNEL_SRCS})
emit(src kernel/duneos_loader ${DUNEOS_LOADER_SRCS})
emit(src . ${DUNEOS_POSIX_SRCS} "kernel/duneos_boot/duneos_boot.c")
# backend/dsched first: it shadows the default osal_backend.h.
emit(inc kernel/duneos_kernel include/duneos/backend/dsched include src src/drivers src/drivers/usb)
emit(inc kernel/duneos_loader ${DUNEOS_LOADER_INCLUDE_DIRS} ${DUNEOS_LOADER_PRIV_INCLUDE_DIRS})
emit(inc . ${DUNEOS_POSIX_INCLUDE_DIRS} kernel/duneos_boot/include lib/sched/include lib/sched
     third_party/littlefs ${DUNEOS_ARCH_PRIV_INCLUDE_DIRS})
file(WRITE "${OUT}" "${_out}")
