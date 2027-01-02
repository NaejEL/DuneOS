# ESP-IDF's timer API over the timers of DuneOS's scheduler: no task, no interrupt and no alarm of its own. It takes the
# place of ESP-IDF's component of the same name in the images of `dbt flash kernel --sched dsched`. Only the calls that
# are made are there; a missing one is a link error.
idf_build_get_property(non_os_build NON_OS_BUILD)
get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
set(IDF_TIMER "$ENV{IDF_PATH}/components/esp_timer")
if(non_os_build)
    idf_component_register(INCLUDE_DIRS "${IDF_TIMER}/include")
    return()
endif()

idf_component_register(
    SRCS "esp_timer_dsched.c" "${IDF_TIMER}/src/system_time.c"
    INCLUDE_DIRS "${IDF_TIMER}/include"
    PRIV_INCLUDE_DIRS "${IDF_TIMER}/private_include"
    PRIV_REQUIRES esp_hal_systimer freertos
)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u esp_timer_init_include_func")
