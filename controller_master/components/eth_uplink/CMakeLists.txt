idf_component_register(SRCS "eth_uplink.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES link_proto esp_eth esp_netif esp_event esp_http_client esp_driver_gpio mbedtls)
