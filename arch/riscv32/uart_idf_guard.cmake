# The previous UART backend (DUNEOS_HAL_UART_BACKEND=idf) configures its pads with ESP-IDF's
# gpio_ll_func_sel(), which on the ESP32-P4 also writes the pad-enable bit of a USB controller from
# the pin number. A board that keeps the OTG controller on the connector's pads (usb.otg_port) and
# puts a UART on GPIO24 to 27 would cut its own USB at the first open: the board cannot be reached
# again without a button. Refuse that build. Run as `cmake -DBOARD_CONFIG=<board_config.h> -P`, or
# included with BOARD_CONFIG set.
if(NOT EXISTS "${BOARD_CONFIG}")
    return()
endif()
file(STRINGS "${BOARD_CONFIG}" _uart_connector_pins REGEX "^#define DUNEOS_UART[0-9]+_(TX|RX)_PIN[ \t]+(24|25|26|27)[ \t]*$")
file(STRINGS "${BOARD_CONFIG}" _otg_phy REGEX "^#define DUNEOS_USB_OTG_PHY[ \t]")
if(_uart_connector_pins AND _otg_phy)
    message(FATAL_ERROR
        "DUNEOS_HAL_UART_BACKEND=idf is refused on this board: it declares usb.otg_port and a UART on "
        "GPIO24 to 27 (${_uart_connector_pins}). ESP-IDF's pad functions would switch off the OTG "
        "controller's pad, and the board could not be reached again without a button. Build the "
        "shipped backend, or compare on a board without a UART on the connector's pads.")
endif()
