/*
 * The print port, 631. Passes HTTP between the network and the printer's
 * IPP-over-USB channels (see http_relay.h for the rules).
 */
#pragma once

void print_server_start(void);
