/* The clause 22 half of every Ethernet PHY — see duneos/eth_phy.h. */

#include "duneos/eth_phy.h"

#include "duneos/klog.h"

#include <errno.h>
#include <string.h>

#define TAG "duneos/eth_phy"

/* Clause 22 registers by number, then their bits: control (22.2.4.1), status (22.2.4.2),
 * identifier (22.2.4.3.1), advertisement and peer ability (28.2.4.1). */
#define R_BMCR   0
#define R_BMSR   1
#define R_ID1    2
#define R_ID2    3
#define R_ANAR   4
#define R_ANLPAR 5

#define BMCR_RESET      0x8000u
#define BMCR_AN_ENABLE  0x1000u
#define BMCR_POWER_DOWN 0x0800u
#define BMCR_AN_RESTART 0x0200u

#define BMSR_AN_DONE    0x0020u
#define BMSR_LINK       0x0004u   /* latched low: a drop stays readable once */

#define AN_100_FULL     0x0100u
#define AN_100_HALF     0x0080u
#define AN_10_FULL      0x0040u
#define AN_10_HALF      0x0020u
#define AN_MODES        (AN_100_FULL | AN_100_HALF | AN_10_FULL | AN_10_HALF)
#define AN_IEEE_802_3   0x0001u
#define ABLE_TO_AN      6         /* the status register's abilities, bits 14-11, to AN bits 8-5 */

#define NO_ANSWER       0xffffu   /* MDIO idles high */

#define STEP_MS         10u
#define PRESENT_MS      100u
#define RESET_MS        500u      /* 22.2.4.1.1: a reset ends within 0.5 s */
#define SILENT_POLLS    3u        /* lost answers in a row that drop the link */

static int rd(const eth_phy_t *p, uint8_t reg, uint16_t *v)
{
    return p->mdio->read(p->addr, reg, v);
}

static int wr(const eth_phy_t *p, uint8_t reg, uint16_t v)
{
    return p->mdio->write(p->addr, reg, v);
}

static int find(const eth_phy_t *p, uint32_t *id)
{
    for (uint32_t ms = 0; ms < PRESENT_MS; ms += STEP_MS) {
        uint16_t hi, lo;
        if (rd(p, R_ID1, &hi) == 0 && rd(p, R_ID2, &lo) == 0 && hi != NO_ANSWER && (hi | lo) != 0) {
            *id = (uint32_t)hi << 16 | lo;
            return 0;
        }
        p->mdio->delay_ms(STEP_MS);
    }
    return -ENODEV;
}

static int reset(const eth_phy_t *p)
{
    int rc = wr(p, R_BMCR, BMCR_RESET);
    if (rc != 0) return rc;
    for (uint32_t ms = 0; ms < RESET_MS; ms += STEP_MS) {
        uint16_t v;
        p->mdio->delay_ms(STEP_MS);
        if (rd(p, R_BMCR, &v) == 0 && !(v & BMCR_RESET)) return 0;
    }
    return -ETIMEDOUT;
}

int eth_phy_init(eth_phy_t *p, const eth_mdio_t *mdio, duneos_eth_phy_type_t type, uint8_t addr)
{
    memset(p, 0, sizeof(*p));
    p->mdio = mdio;
    p->addr = addr;
    p->chip = type == DUNEOS_ETH_PHY_LAN8720 ? &eth_phy_lan8720 : NULL;

    uint32_t id;
    int rc = find(p, &id);
    if (rc != 0) {
        klog_e(TAG, "no PHY answers at MDIO address %u", (unsigned)addr);
        return rc;
    }
    if (p->chip && (id & p->chip->id_mask) != p->chip->id) {
        klog_w(TAG, "PHY id %08lx is not a %s: standard registers only", (unsigned long)id, p->chip->name);
        p->chip = NULL;
    }
    if (p->chip && p->chip->before_reset) rc = p->chip->before_reset(p);
    if (rc == 0) rc = reset(p);

    uint16_t able = 0;
    if (rc == 0) rc = rd(p, R_BMSR, &able);
    if (rc != 0) {
        klog_e(TAG, "PHY reset failed (%d)", rc);
        return rc;
    }
    p->advertised = (uint16_t)(((able >> ABLE_TO_AN) & AN_MODES) | AN_IEEE_802_3);
    klog_i(TAG, "%s at MDIO address %u, id %08lx", p->chip ? p->chip->name : "PHY", (unsigned)addr,
           (unsigned long)id);
    return 0;
}

int eth_phy_start(eth_phy_t *p)
{
    memset(&p->link, 0, sizeof(p->link));
    p->silent = 0;

    uint16_t v;
    int rc = rd(p, R_BMCR, &v);
    /* A PHY that leaves power down resets itself (LAN8720A 3.8.3.1), so the advertisement
     * is written after it. */
    if (rc == 0 && (v & BMCR_POWER_DOWN)) rc = reset(p);
    if (rc == 0) rc = wr(p, R_ANAR, p->advertised);
    if (rc == 0) rc = wr(p, R_BMCR, BMCR_AN_ENABLE | BMCR_AN_RESTART);
    return rc;
}

int eth_phy_stop(eth_phy_t *p)
{
    memset(&p->link, 0, sizeof(p->link));
    /* Two writes: the LAN8720A wants negotiation off before the power-down bit (4.2.1). */
    int rc = wr(p, R_BMCR, 0);
    return rc == 0 ? wr(p, R_BMCR, BMCR_POWER_DOWN) : rc;
}

static bool resolve(const eth_phy_t *p, eth_phy_link_t *l)
{
    uint16_t peer;
    if (rd(p, R_ANLPAR, &peer) != 0) return false;
    /* A peer that does not negotiate is in this register too, with the one mode parallel
     * detection found. */
    const uint16_t both = p->advertised & peer & AN_MODES;
    if (both == 0) return false;
    l->up          = true;
    l->mbps        = both & (AN_100_FULL | AN_100_HALF) ? 100 : 10;
    l->full_duplex = both & AN_100_FULL || (!(both & AN_100_HALF) && both & AN_10_FULL);
    return true;
}

bool eth_phy_poll(eth_phy_t *p)
{
    uint16_t st;
    eth_phy_link_t now = { 0 };
    if (rd(p, R_BMSR, &st) != 0 || st == NO_ANSWER || st == 0) {
        if (p->silent < SILENT_POLLS && ++p->silent < SILENT_POLLS) return false;
    } else {
        p->silent = 0;
        if ((st & (BMSR_LINK | BMSR_AN_DONE)) == (BMSR_LINK | BMSR_AN_DONE)) {
            if (p->link.up) return false;
            if (!resolve(p, &now)) return false;
        }
    }
    if (now.up == p->link.up) return false;
    p->link = now;
    return true;
}
