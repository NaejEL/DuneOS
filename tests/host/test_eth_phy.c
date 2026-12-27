/*
 * The PHY half of the wired link (eth_phy.c and eth_phy_lan8720.c as shipped) against a fake PHY
 * behind MDIO: clause 22 registers with a self-clearing reset, a link bit latched low, a
 * negotiation that takes time, and the LAN8720A's register 18.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>

#include "duneos/eth_phy.h"
#include "tassert.h"

#define ADDR 1

static struct {
    uint16_t reg[32];
    uint16_t peer;             /* what the peer offers: ANLPAR once negotiated; 0: no cable */
    bool     fallen;           /* the link dropped since BMSR was read */
    bool     negotiated, silent, absent;
    int      reset_ms;         /* left; -1: never ends */
    uint32_t slept;
    int      resets, restarts;
} f;

static int s_errs, s_warns;

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)tag; (void)fmt;
    if (level == 'E') s_errs++;
    if (level == 'W') s_warns++;
}

static int fake_read(uint8_t phy, uint8_t reg, uint16_t *v)
{
    if (f.silent) return -ETIMEDOUT;
    *v = 0xffff;
    if (f.absent || phy != ADDR) return 0;
    *v = f.reg[reg];
    if (reg == 0 && f.reset_ms) *v |= 0x8000;
    if (reg == 1) {
        *v = 0x7809;
        if (f.negotiated) *v |= f.fallen ? 0x0020 : 0x0024;
        f.fallen = false;
    }
    if (reg == 5) *v = f.negotiated ? f.peer : 0;
    return 0;
}

static int fake_write(uint8_t phy, uint8_t reg, uint16_t v)
{
    if (f.silent) return -ETIMEDOUT;
    if (phy != ADDR) return 0;
    if (reg == 0 && v & 0x8000) {
        CHECK_INT(v, 0x8000);          /* the LAN8720A: no other bit with the reset */
        f.resets++;
        f.reg[0]  = 0x3000;
        f.reg[4]  = 0x01e1 | 0x0c00;   /* a PHY that offers PAUSE by itself */
        f.negotiated = false;
        return 0;
    }
    CHECK(!(reg == 0 && f.reset_ms));  /* nothing is written before the reset is over */
    if (reg == 0 && v & 0x0800) CHECK(!(v & 0x1000) && !(f.reg[0] & 0x1000));
    if (reg == 0 && v & 0x0200) {
        f.restarts++;
        f.negotiated = false;
        v &= (uint16_t)~0x0200;
    }
    f.reg[reg] = v;
    return 0;
}

static void fake_delay(uint32_t ms)
{
    f.slept += ms;
    if (f.reset_ms > 0) f.reset_ms = f.reset_ms > (int)ms ? f.reset_ms - (int)ms : 0;
}

static const eth_mdio_t s_mdio = { fake_read, fake_write, fake_delay };

static eth_phy_t s_phy;

static void fresh(void)
{
    memset(&f, 0, sizeof(f));
    f.reg[2]  = 0x0007;
    f.reg[3]  = 0xc0f1;
    f.reg[18] = 0x60e1;
    f.reset_ms = 30;
    s_errs = s_warns = 0;
}

static void started(void)
{
    fresh();
    CHECK_INT(eth_phy_init(&s_phy, &s_mdio, DUNEOS_ETH_PHY_LAN8720, ADDR), 0);
    CHECK_INT(eth_phy_start(&s_phy), 0);
}

static void plug(uint16_t peer)
{
    f.peer = peer;
    f.negotiated = true;
}

static void test_init_resets_and_offers_every_mode_without_pause(void)
{
    started();
    CHECK_INT(f.resets, 1);
    CHECK_INT(f.restarts, 1);
    CHECK_INT(f.reg[4], 0x01e1);
    CHECK_INT(f.reg[0], 0x1000);
    CHECK_INT(f.reg[18], 0x60e1);
    CHECK(f.slept <= 100);
    CHECK(!s_phy.link.up);
    CHECK(!eth_phy_poll(&s_phy));
    CHECK_INT(s_errs + s_warns, 0);
}

static void test_the_best_mode_both_ends_have_is_the_link(void)
{
    static const struct { uint16_t peer; int mbps; bool full; } want[] = {
        { 0x41e1, 100, true }, { 0x45e1, 100, true }, { 0x40a1, 100, false }, { 0x40e1, 100, false },
        { 0x4061, 10, true },  { 0x0080, 100, false }, { 0x0020, 10, false },
    };
    for (unsigned i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
        started();
        plug(want[i].peer);
        CHECK(eth_phy_poll(&s_phy));
        CHECK(s_phy.link.up);
        CHECK_INT(s_phy.link.mbps, want[i].mbps);
        CHECK_INT(s_phy.link.full_duplex, want[i].full);
        CHECK(!eth_phy_poll(&s_phy));
    }
    started();
    plug(0x4201);                       /* 100BASE-T4 alone: nothing in common */
    CHECK(!eth_phy_poll(&s_phy));
    CHECK(!s_phy.link.up);
}

static void test_a_drop_between_two_polls_is_a_down_then_a_new_link(void)
{
    started();
    plug(0x41e1);
    CHECK(eth_phy_poll(&s_phy));
    f.fallen = true;
    f.peer   = 0x0020;
    CHECK(eth_phy_poll(&s_phy));
    CHECK(!s_phy.link.up);
    CHECK_INT(s_phy.link.mbps, 0);
    CHECK(eth_phy_poll(&s_phy));
    CHECK(s_phy.link.up);
    CHECK_INT(s_phy.link.mbps, 10);
}

static void test_one_lost_answer_does_not_drop_the_link_and_three_do(void)
{
    started();
    plug(0x41e1);
    CHECK(eth_phy_poll(&s_phy));
    for (int round = 0; round < 2; round++) {
        f.silent = round == 0;
        f.absent = round == 1;
        CHECK(!eth_phy_poll(&s_phy));
        CHECK(!eth_phy_poll(&s_phy));
        f.silent = f.absent = false;
        CHECK(!eth_phy_poll(&s_phy));
        CHECK(s_phy.link.up);
    }
    f.absent = true;
    CHECK(!eth_phy_poll(&s_phy));
    CHECK(!eth_phy_poll(&s_phy));
    CHECK(eth_phy_poll(&s_phy));
    CHECK(!s_phy.link.up);
    CHECK(!eth_phy_poll(&s_phy));
    f.absent = false;
    CHECK(eth_phy_poll(&s_phy));
    CHECK(s_phy.link.up);
}

static void test_stop_powers_down_and_start_negotiates_again(void)
{
    started();
    plug(0x41e1);
    CHECK(eth_phy_poll(&s_phy));
    CHECK_INT(eth_phy_stop(&s_phy), 0);
    CHECK_INT(f.reg[0], 0x0800);
    CHECK(!s_phy.link.up);
    CHECK_INT(eth_phy_start(&s_phy), 0);
    CHECK_INT(f.resets, 2);
    CHECK_INT(f.reg[4], 0x01e1);
    CHECK_INT(f.reg[0], 0x1000);
    plug(0x41e1);
    CHECK(eth_phy_poll(&s_phy));
}

static void test_no_phy_or_a_reset_that_never_ends_is_an_error(void)
{
    fresh();
    f.absent = true;
    CHECK_INT(eth_phy_init(&s_phy, &s_mdio, DUNEOS_ETH_PHY_LAN8720, ADDR), -ENODEV);
    CHECK_INT(s_errs, 1);
    CHECK_INT(f.resets, 0);
    fresh();
    f.reset_ms = -1;
    CHECK_INT(eth_phy_init(&s_phy, &s_mdio, DUNEOS_ETH_PHY_LAN8720, ADDR), -ETIMEDOUT);
    CHECK_INT(s_errs, 1);
    CHECK(f.slept <= 600);
}

static void test_the_lan8720_strapped_to_power_down_is_woken(void)
{
    fresh();
    f.reg[18] = 0x60c1;
    CHECK_INT(eth_phy_init(&s_phy, &s_mdio, DUNEOS_ETH_PHY_LAN8720, ADDR), 0);
    CHECK_INT(f.reg[18], 0x60e1);
    CHECK_INT(f.resets, 1);
}

static void test_another_phy_uses_the_standard_registers_alone(void)
{
    fresh();
    f.reg[2]  = 0x0022;
    f.reg[3]  = 0x1561;
    f.reg[18] = 0x60c1;
    CHECK_INT(eth_phy_init(&s_phy, &s_mdio, DUNEOS_ETH_PHY_KSZ8081, ADDR), 0);
    CHECK_INT(s_warns, 0);
    CHECK_INT(f.reg[18], 0x60c1);
    CHECK_INT(eth_phy_start(&s_phy), 0);
    plug(0x41e1);
    CHECK(eth_phy_poll(&s_phy));
    CHECK_INT(s_phy.link.mbps, 100);

    /* A board file that names the wrong chip: said once, and the chip's own register left alone. */
    f.reset_ms = 0;
    CHECK_INT(eth_phy_init(&s_phy, &s_mdio, DUNEOS_ETH_PHY_LAN8720, ADDR), 0);
    CHECK_INT(s_warns, 1);
    CHECK_INT(f.reg[18], 0x60c1);
}

int main(void)
{
    test_init_resets_and_offers_every_mode_without_pause();
    test_the_best_mode_both_ends_have_is_the_link();
    test_a_drop_between_two_polls_is_a_down_then_a_new_link();
    test_one_lost_answer_does_not_drop_the_link_and_three_do();
    test_stop_powers_down_and_start_negotiates_again();
    test_no_phy_or_a_reset_that_never_ends_is_an_error();
    test_the_lan8720_strapped_to_power_down_is_woken();
    test_another_phy_uses_the_standard_registers_alone();
    return t_report("test_eth_phy");
}
