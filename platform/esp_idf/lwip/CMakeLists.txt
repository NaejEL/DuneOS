get_filename_component(DUNEOS_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

# lwIP as its authors publish it (third_party/lwip), with DuneOS's configuration. This component has
# the name of ESP-IDF's and takes its place. What DuneOS adds is in the kernel: kernel/duneos_kernel/lwip.cmake.
include("${DUNEOS_ROOT}/kernel/duneos_kernel/lwip.cmake")

idf_component_register(
    SRCS ${DUNEOS_LWIP_SRCS}
    INCLUDE_DIRS
        ${DUNEOS_LWIP_INCLUDE_DIRS}
        # <sys/socket.h> and its relatives, for the parts of ESP-IDF that include them; ours first.
        "include"
        "${DUNEOS_ROOT}/third_party/lwip/src/include/compat/posix"
)

# The OSAL's headers, for arch/sys_arch.h: the kernel requires lwip, so its include directories are
# taken from the target when the build is generated, not from a requirement that would turn in a circle.
idf_build_get_property(_prefix __PREFIX)
target_include_directories(${COMPONENT_LIB} PUBLIC
    "$<TARGET_PROPERTY:__${_prefix}_duneos_kernel,INTERFACE_INCLUDE_DIRECTORIES>")
