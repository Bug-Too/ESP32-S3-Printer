idf_component_register(
    SRCS
        "main.c"
        "bridge_state.c"
        "log_capture.c"
        "print_server.c"
        "status_server.c"
        "usb_channel.c"
        "usb_printer.c"
        "wifi_sta.c"
    INCLUDE_DIRS "."
    EMBED_FILES "index.html")
