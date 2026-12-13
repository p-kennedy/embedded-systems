idf_component_register(
    SRCS "main.c" "board.c" "sensors.c" "control.c" "comms.c" "protocol.c"
    INCLUDE_DIRS "."
    REQUIRES driver esp_adc esp_timer
)
