#pragma once

/* The option identifiers and offer bits of ESP-IDF's dhcpserver, as hal_lwip_dhcps.c uses them. */

enum {
    SUBNET_MASK = 1,
    REQUESTED_IP_ADDRESS = 50,
    ROUTER_SOLICITATION_ADDRESS = 32,
    DOMAIN_NAME_SERVER = 6,
};

enum {
    OFFER_ROUTER = 0x01,
    OFFER_DNS    = 0x02,
};
