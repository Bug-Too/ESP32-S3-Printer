idf_component_register(
    SRCS
        "main.c"
        "bridge_state.c"
        "log_capture.c"
        "status_server.c"
        "usb_printer.c"
        "wifi_sta.c"
    INCLUDE_DIRS "."
    EMBED_FILES "index.html")
