# The WiFi supplicant: ESP-IDF's component `wpa_supplicant` (hostap and Espressif's glue to the radio library, both
# unmodified, at the version the library is pinned to; ADR 078) with DuneOS's event loop and DuneOS's cryptography in
# place of mbedTLS: the SHA and AES engines (duneos/hal_crypto.h) and p256-m.
#
# Built: WPA, WPA2 and WPA3 personal, station and access point, SAE with hash to element, SAE-PK, OWE station, PMF.
# To take WPA-Enterprise back: hostap's src/eap_peer/*.c, esp_eap_client.c, and a tls.h back end on some TLS library;
# WPS: src/wps/*.c, src/eap_peer/eap*.c and esp_wps.c; 802.11r: src/rsn_supp/wpa_ft.c with CONFIG_IEEE80211R.
set(S "$ENV{IDF_PATH}/components/wpa_supplicant")
get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

if(NOT CONFIG_ESP_WIFI_ENABLED AND NOT CONFIG_ESP_HOST_WIFI_ENABLED AND NOT CMAKE_BUILD_EARLY_EXPANSION)
    idf_component_register(INCLUDE_DIRS "${S}/esp_supplicant/include")
    return()
endif()

foreach(option CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT CONFIG_ESP_WIFI_WPS_SOFTAP_REGISTRAR CONFIG_ESP_WIFI_11KV_SUPPORT
               CONFIG_ESP_WIFI_11R_SUPPORT CONFIG_ESP_WIFI_DPP_SUPPORT CONFIG_ESP_WIFI_MBO_SUPPORT
               CONFIG_ESP_WIFI_SUITE_B_192 CONFIG_ESP_WIFI_PASN_SUPPORT CONFIG_ESP_WIFI_ENABLE_WPA3_OWE_SOFTAP)
    if(${option})
        message(FATAL_ERROR "${option}: the files it needs are not in platform/esp_idf/wpa_supplicant/CMakeLists.txt.")
    endif()
endforeach()

set(hostap
    port/os_xtensa.c
    src/ap/ap_config.c src/ap/ieee802_1x.c src/ap/wpa_auth.c src/ap/wpa_auth_ie.c src/ap/pmksa_cache_auth.c
    src/ap/sta_info.c src/ap/ieee802_11.c src/ap/comeback_token.c
    src/common/sae.c src/common/sae_pk.c src/common/dragonfly.c src/common/wpa_common.c src/common/ieee802_11_common.c
    src/rsn_supp/pmksa_cache.c src/rsn_supp/wpa.c src/rsn_supp/wpa_ie.c
    src/utils/base64.c src/utils/bitfield.c src/utils/common.c src/utils/wpabuf.c src/utils/wpa_debug.c
    src/crypto/crypto_ops.c src/crypto/ccmp.c src/crypto/dh_groups.c src/crypto/rc4.c
    src/crypto/md5.c src/crypto/sha1.c src/crypto/sha1-prf.c src/crypto/sha256.c src/crypto/sha256-prf.c
    src/crypto/sha256-kdf.c
    src/crypto/aes-cbc.c src/crypto/aes-ccm.c src/crypto/aes-ctr.c src/crypto/aes-gcm.c src/crypto/aes-omac1.c
    src/crypto/aes-siv.c src/crypto/aes-unwrap.c src/crypto/aes-wrap.c
    esp_supplicant/src/esp_wpa_main.c esp_supplicant/src/esp_wpas_glue.c esp_supplicant/src/esp_common.c
    esp_supplicant/src/esp_wpa3.c esp_supplicant/src/esp_owe.c)
if(CONFIG_ESP_WIFI_SOFTAP_SUPPORT)
    list(APPEND hostap esp_supplicant/src/esp_hostap.c)
endif()

set(own absent.c crypto_aes.c crypto_hash.c crypto_md5_rom.c crypto_p256.c eloop.c
        "${ROOT}/arch/xtensa_esp32s3/hal/hal_crypto.c")
if(NOT CONFIG_SOC_SHA_SUPPORT_RESUME)
    list(APPEND own sha_soft.c "${ROOT}/lib/sha256/sha256.c")
    list(APPEND hostap src/crypto/sha1-internal.c)
endif()
list(TRANSFORM hostap PREPEND "${S}/")

idf_component_register(
    SRCS ${hostap} ${own}
    INCLUDE_DIRS "${S}/include" "${S}/port/include" "${S}/esp_supplicant/include"
    PRIV_INCLUDE_DIRS
        "${S}/src" "${S}/src/utils" "${S}/src/common" "${S}/src/crypto" "${S}/esp_supplicant/src"
        "${S}/esp_supplicant/include/esp_private"
        "$ENV{IDF_PATH}/components/esp_wifi/wifi_apps/roaming_app/include"
        "$ENV{IDF_PATH}/components/esp_wifi/wifi_apps/roaming_app/src"
        "$ENV{IDF_PATH}/components/esp_wifi/wifi_apps/include/apps_private"
        "${ROOT}/arch/xtensa_esp32s3/hal" "${ROOT}/lib/sha256/include" "${ROOT}/third_party/p256-m"
    LDFRAGMENTS "${S}/linker.lf"
    PRIV_REQUIRES mbedtls esp_timer esp_wifi duneos_kernel esp_hal_security esp_hw_support esp_hal_gpio esp_adc)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    __ets__ ESP_SUPPLICANT ESPRESSIF_USE IEEE8021X_EAPOL USE_WPA2_TASK CONFIG_ECC CONFIG_IEEE80211W CONFIG_SHA256
    CONFIG_NO_RADIUS)
foreach(pair ENABLE_WPA3_SAE:WPA3_SAE ENABLE_SAE_H2E:SAE_H2E ENABLE_SAE_PK:SAE_PK SOFTAP_SAE_SUPPORT:SAE
             WPA3_COMPATIBLE_SUPPORT:WPA3_COMPAT GCMP_SUPPORT:GCMP GMAC_SUPPORT:GMAC ENABLE_WPA3_OWE_STA:OWE_STA
             TESTING_OPTIONS:TESTING_OPTIONS)
    string(REPLACE ":" ";" pair "${pair}")
    list(GET pair 0 option)
    list(GET pair 1 define)
    if(CONFIG_ESP_WIFI_${option})
        target_compile_definitions(${COMPONENT_LIB} PRIVATE CONFIG_${define})
    endif()
endforeach()

# p256-m picks 32 x 32 -> 64 products and 64-bit sums only where it is told they take constant time. On the LX7 they do
# with -O2: MULL, MULUH and SALTU, no branch; at -Os the compiler branches on the carry. The LX6 has no SALTU, so
# there p256-m keeps to its 16-bit arithmetic, slower and constant time. The option of the file comes after the board's
# `optimize`, and check_constant_time.py looks at what came out.
set_source_files_properties(crypto_p256.c PROPERTIES COMPILE_OPTIONS "-O2")
if(CONFIG_IDF_TARGET_ESP32S3)
    set_source_files_properties(crypto_p256.c PROPERTIES
        COMPILE_DEFINITIONS "MUL64_IS_CONSTANT_TIME;P256M_USE_UINT64_ADDSUB=")
endif()
# hostap's SAE chooses between two values without a branch; at -O2 the compiler puts one back. Not so at -Os, whatever
# the board's `optimize` (tests/wifi_crypto/run.py count).
set_source_files_properties("${S}/src/common/sae.c" "${S}/src/common/dragonfly.c" PROPERTIES COMPILE_OPTIONS "-Os")
idf_build_get_property(python PYTHON)
add_custom_command(TARGET ${COMPONENT_LIB} POST_BUILD
    COMMAND ${python} "${CMAKE_CURRENT_LIST_DIR}/check_constant_time.py" "${CMAKE_OBJDUMP}" "$<TARGET_FILE:${COMPONENT_LIB}>"
    VERBATIM)
set_property(TARGET ${COMPONENT_LIB} APPEND PROPERTY LINK_INTERFACE_MULTIPLICITY 3)
