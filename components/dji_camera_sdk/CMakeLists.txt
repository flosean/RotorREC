idf_component_register(
    SRCS "utils/crc/custom_crc16.c"
         "utils/crc/custom_crc32.c"
         "protocol/dji_protocol_parser.c"
         "ble/ble.c"
         "ble/dji_wake.c"
         "ble/camera_picker.c"
         "data/data.c"
         "logic/connect_logic.c"
         "logic/command_logic.c"
    INCLUDE_DIRS "utils/crc" "protocol" "ble" "data" "logic"
    REQUIRES bt nvs_flash
)

