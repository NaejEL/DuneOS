/*
 * The LAN8720A and its family (LAN8710A, 8740A, 8741A, 8742A: one identifier, one register 18).
 * Registers from the LAN8720A data sheet, revision 1.4.
 */

#include "duneos/eth_phy.h"

/* Registers 2 and 3: SMSC's identifier, whatever the model and the revision (4.2.3, 4.2.4). */
#define ID_SMSC            0x0007c000u
#define ID_SMSC_MASK       0xfffffc00u

#define R_SPECIAL_MODES    18         /* 4.2.9 */
#define MODE_MASK          0x00e0u
#define MODE_POWER_DOWN    0x00c0u
#define MODE_ALL_CAPABLE   0x00e0u
#define WRITE_AS_ONE       0x4000u    /* the reserved bit 14 */

/* The mode is read at power-up from three pins that are the MAC's RXD0, RXD1 and CRS_DV. Every
 * other mode is overridden by the standard registers, but one powers the PHY down, and only this
 * register followed by a reset leaves it (section 3.7.2). */
static int before_reset(eth_phy_t *p)
{
    uint16_t v;
    int rc = p->mdio->read(p->addr, R_SPECIAL_MODES, &v);
    if (rc != 0 || (v & MODE_MASK) != MODE_POWER_DOWN) return rc;
    return p->mdio->write(p->addr, R_SPECIAL_MODES, (uint16_t)(v | MODE_ALL_CAPABLE | WRITE_AS_ONE));
}

const eth_phy_chip_t eth_phy_lan8720 = {
    .name         = "LAN87xx",
    .id           = ID_SMSC,
    .id_mask      = ID_SMSC_MASK,
    .before_reset = before_reset,
};
