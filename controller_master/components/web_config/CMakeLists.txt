idf_component_register(SRCS "web_config.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES eth_uplink esp_http_server mbedtls)
