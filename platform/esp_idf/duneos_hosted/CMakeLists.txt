# ESP-Hosted host + esp_wifi_remote, started by DuneOS (hal_wifi_hosted.c calls
# esp_hosted_init() at the first duneos_wifi_init()), not by a constructor at boot.
#
# esp_hosted starts its transport from a GCC constructor in port_esp_hosted_host_init.c,
# before app_main and before DuneOS owns the SDMMC controller, the heap budget or the
# boot stack. That file is the only one that calls esp_hosted_init() on its own: drop it
# from the component's sources and the bring-up is lazy and returns an errno instead of
# an ESP_ERROR_CHECK abort at boot.
idf_component_register(REQUIRES espressif__esp_hosted espressif__esp_wifi_remote)

idf_component_get_property(_hosted_lib espressif__esp_hosted COMPONENT_LIB)
get_target_property(_hosted_srcs ${_hosted_lib} SOURCES)
list(FILTER _hosted_srcs EXCLUDE REGEX "port_esp_hosted_host_init\\.c$")
set_target_properties(${_hosted_lib} PROPERTIES SOURCES "${_hosted_srcs}")
unset(_hosted_srcs)
unset(_hosted_lib)
