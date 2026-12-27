# ESP-IDF's component `mbedtls` reduced to its headers: ESP-IDF's components that DuneOS builds but never calls (esp-tls,
# the HTTP client and server) include them. No mbedTLS code is in the image: the WiFi supplicant has its own
# cryptography (platform/esp_idf/wpa_supplicant), and a live call to mbedTLS is a link error.
set(M "$ENV{IDF_PATH}/components/mbedtls")
idf_component_register(
    INCLUDE_DIRS
        "${M}/port/include"
        "${M}/port/psa_driver/include"
        "${M}/port/psa_crypto_storage/include"
        "${M}/esp_crt_bundle/include"
        "${M}/mbedtls/include"
        "${M}/mbedtls/library"
        "${M}/mbedtls/tf-psa-crypto/include"
        "${M}/mbedtls/tf-psa-crypto/core"
        "${M}/mbedtls/tf-psa-crypto/extras"
        "${M}/mbedtls/tf-psa-crypto/drivers/builtin/include"
        "${M}/mbedtls/tf-psa-crypto/drivers/builtin/src"
    REQUIRES esp_security esp_hal_security)
target_compile_definitions(${COMPONENT_LIB} INTERFACE
    MBEDTLS_CONFIG_FILE="mbedtls/esp_config.h" TF_PSA_CRYPTO_USER_CONFIG_FILE="mbedtls/esp_config.h" MBEDTLS_MAJOR_VERSION=4
    __STDC_WANT_LIB_EXT1__=0)
