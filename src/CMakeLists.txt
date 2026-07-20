# Application ("main") component. Public headers live in ../include.
# The browser control page (index.html) is embedded into the firmware image.
idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "." "../include"
    REQUIRES esp32-camera esp_wifi esp_netif esp_event nvs_flash esp_http_server driver
    EMBED_TXTFILES "index.html"
)
