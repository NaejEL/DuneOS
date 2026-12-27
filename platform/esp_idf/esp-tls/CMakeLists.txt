# Takes the place of ESP-IDF's component. The hosted WiFi's packages (wifi_remote_over_eppp, esp_http_client)
# list it for code that DuneOS does not build; it calls the BSD socket names, which lwIP does not give here.
idf_component_register()
