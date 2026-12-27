idf_component_register(SRCS main.c iron_parse.c setpoint.c ui.c menu.c screen.c cfg.c wifi.c web.c net_util.c
                       INCLUDE_DIRS .
                       PRIV_REQUIRES usb u8g2 esp_driver_i2c esp_driver_gpio esp_driver_usb_serial_jtag esp_timer
                                     esp_wifi esp_netif esp_event nvs_flash esp_http_server app_update
                                     esp_app_format bootloader_support json lwip spi_flash esp_partition
                       EMBED_TXTFILES index.html)
