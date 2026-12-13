idf_component_register(
    SRCS "main.c" "board.c" "hw_test.c"
    INCLUDE_DIRS "."
    REQUIRES driver esp_adc esp_timer
)
