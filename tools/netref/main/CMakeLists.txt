idf_component_register(SRCS "netref.c" REQUIRES esp_wifi esp_netif esp_event nvs_flash)

if("${NETREF_MODE}" STREQUAL "ap")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE NETREF_MODE_AP=1)
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE NETREF_MODE_STA=1)
endif()
