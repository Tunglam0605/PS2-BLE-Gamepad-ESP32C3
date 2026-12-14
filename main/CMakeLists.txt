idf_component_register(
  SRCS "main.c" "esp_hid_gap.c" "status_led.c"
  INCLUDE_DIRS "."
  REQUIRES esp_hid
  PRIV_REQUIRES bt nvs_flash esp_driver_gpio esp_timer
)
