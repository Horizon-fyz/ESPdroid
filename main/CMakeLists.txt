idf_component_register(
    SRCS "main.c" "ed_wifi.c" "ed_hw.c" "ed_camera.c"
    INCLUDE_DIRS "."
    REQUIRES espdroid
    PRIV_REQUIRES esp-mosaico-bsp mosaico_nand_storage esp_wifi esp_netif esp_http_server esp_http_client nvs_flash espressif__esp_lcd_touch espressif__esp_lcd_co5300 espressif__esp_codec_dev esp_driver_ppa esp_mm
    EMBED_TXTFILES "web/index.html"
    EMBED_FILES "assets/local_book.txt"
)

target_compile_options(${COMPONENT_LIB} PRIVATE -O3)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error=format-truncation -Wno-error=format-overflow)
