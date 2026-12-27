idf_component_register(
    SRCS
        "main.c"
        "bridge_state.c"
        "log_capture.c"
        "print_server.c"
        "status_server.c"
        "updater.c"
        "usb_channel.c"
        "usb_printer.c"
        "wifi_sta.c"
    INCLUDE_DIRS "."
    EMBED_FILES "index.html")

# The public half of the key that signs updates over Wi-Fi. Made by firmware/update.sh key.
set(update_key_file "${CMAKE_CURRENT_LIST_DIR}/../update_public_key.txt")
if(EXISTS "${update_key_file}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${update_key_file}")
    file(STRINGS "${update_key_file}" update_key LIMIT_COUNT 1)
    set_source_files_properties("updater.c" PROPERTIES
        COMPILE_DEFINITIONS "BRIDGE_UPDATE_KEY=\"${update_key}\"")
endif()
