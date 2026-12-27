idf_component_register(SRCS "main.cc" INCLUDE_DIRS "." EMBED_FILES "setup.bin"
    REQUIRES zectrix_epd nvs_flash esp_wifi esp_event esp_netif esp_http_client esp_http_server lwip mbedtls esp_driver_gpio esp_driver_i2c esp_driver_i2s esp_codec_dev esp_adc esp_driver_usb_serial_jtag esp_timer)
