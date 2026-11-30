idf_component_register(SRCS "spi_link_master.c"
                       INCLUDE_DIRS "include"
                       REQUIRES link_proto esp_driver_spi
                       PRIV_REQUIRES esp_driver_gpio esp_hw_support)
