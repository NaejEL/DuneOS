#pragma once

/*
 * An Ethernet PHY behind MDIO: the registers of IEEE 802.3 clause 22 every 10/100 PHY has
 * (reset, abilities, auto-negotiation, link, power). Portable: a MAC driver gives it the
 * MDIO access and calls eth_phy_poll() from its own task; nothing here knows a chip or an SDK.
 * What one PHY needs beyond the standard is an eth_phy_chip_t in a file of its own.
 *
 * Returns: 0 on success, -errno on failure.
 */

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    DUNEOS_ETH_PHY_LAN8720,   /* LAN8710/20/40/41/42, eth_phy_lan8720.c */
    DUNEOS_ETH_PHY_KSZ8081,   /* this one and the next two: the standard part alone */
    DUNEOS_ETH_PHY_RTL8201,
    DUNEOS_ETH_PHY_IP101,
} duneos_eth_phy_type_t;

typedef struct {
    int  (*read)(uint8_t phy, uint8_t reg, uint16_t *val);
    int  (*write)(uint8_t phy, uint8_t reg, uint16_t val);
    void (*delay_ms)(uint32_t ms);
} eth_mdio_t;

typedef struct {
    bool     up;
    bool     full_duplex;
    uint16_t mbps;            /* 10 or 100, 0 while down */
} eth_phy_link_t;

typedef struct eth_phy eth_phy_t;

typedef struct {
    const char *name;
    uint32_t    id, id_mask;                /* registers 2 (high half) and 3 */
    int       (*before_reset)(eth_phy_t *phy);
} eth_phy_chip_t;

struct eth_phy {
    const eth_mdio_t     *mdio;
    const eth_phy_chip_t *chip;             /* NULL: standard registers only */
    uint8_t               addr;             /* 0-31 */
    uint8_t               silent;           /* polls in a row without an answer */
    uint16_t              advertised;
    eth_phy_link_t        link;
};

extern const eth_phy_chip_t eth_phy_lan8720;

/* Find the PHY, reset it and set what it advertises: every 10/100 mode it can do, no PAUSE.
 * Waits in delay_ms (600 ms at most). -ENODEV when nothing answers at `addr`. */
int eth_phy_init(eth_phy_t *phy, const eth_mdio_t *mdio, duneos_eth_phy_type_t type, uint8_t addr);

/* Power it up and negotiate. Returns at once: eth_phy_poll() reports the link. */
int eth_phy_start(eth_phy_t *phy);

/* Power it down: the peer loses the link. */
int eth_phy_stop(eth_phy_t *phy);

/* Read the link. True when phy->link changed. A drop between two polls is reported as a
 * link down, then as a new link by the next poll. */
bool eth_phy_poll(eth_phy_t *phy);
