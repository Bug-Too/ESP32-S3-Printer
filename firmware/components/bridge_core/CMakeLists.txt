# Plain C with no ESP-IDF dependencies. Also built on a PC by firmware/test_host.
idf_component_register(SRCS "usb_desc.c" "bridge_status.c" "ring_log.c" "wifi_hint.c"
                            "http_framer.c" "http_relay.c" "update_rules.c"
                       INCLUDE_DIRS "include")
