// SPDX-License-Identifier: GPL-2.0
/*
 * phylib's check (plans/linux-ethernet.md, step 2): a fake MDIO bus whose one
 * PHY, at address 1, is a model of a Broadcom BCM5461 answered from a table.
 * Linux's own phylib (phy_device.c, phy.c, mdio_bus.c ...) finds it, binds
 * Linux's broadcom.c to it, and its state machine (on the layer's delayed
 * work) autonegotiates, reports the link up at 1000/full, then down and up
 * again when the model's cable is pulled and put back. A test of the module
 * itself, run from a delayed work so the boot does not wait for it; it logs
 * "[phytest] ok|FAIL ..." lines and "[phytest] SCORE pass=N total=M".
 */
#include <lkpi/glue.h>
#include <linux/phy.h>
#include <linux/brcmphy.h>
#include <linux/etherdevice.h>

static const IdrvPciMatch matches[] = {
    { IDRV_PCI_ANY, IDRV_PCI_ANY, 0, 0 },
};

/* ---- the PHY model ------------------------------------------------------------ */
#define FAKE_ADDR 1
static u16 regs[32];
static u16 shadow1c[32];   /* 0x1c: the selector in bits 14:10, data below */
static u16 auxctl[8];      /* 0x18: shadows selected by bits 2:0 */
static int aux_read_sel;   /* a write of selector 7 without WREN picks the one read (bits 14:12) */
static u16 exp_regs[256];  /* expansion registers through 0x17/0x15 */
static bool cable = true;
static int aneg_reads;     /* BMSR reads left until autonegotiation completes */
static bool link_latched_low;
static int mdio_reads, mdio_writes;

static void model_reset(void) {
    memset(regs, 0, sizeof(regs));
    regs[MII_BMCR] = BMCR_ANENABLE | BMCR_SPEED1000 | BMCR_FULLDPLX;
    regs[MII_PHYSID1] = PHY_ID_BCM5461 >> 16;
    regs[MII_PHYSID2] = PHY_ID_BCM5461 & 0xffff;
    regs[MII_ADVERTISE] = ADVERTISE_ALL | ADVERTISE_CSMA | ADVERTISE_PAUSE_CAP;
    regs[MII_CTRL1000] = ADVERTISE_1000FULL | ADVERTISE_1000HALF;
    regs[MII_ESTATUS] = ESTATUS_1000_TFULL | ESTATUS_1000_THALF;
    aneg_reads = 3;
}

static bool link_now(void) { return cable && aneg_reads == 0; }

static int fake_read(struct mii_bus* bus, int addr, int reg) {
    (void)bus;
    if (addr != FAKE_ADDR) return 0xffff;   /* nothing there */
    mdio_reads++;
    switch (reg) {
    case MII_BMSR: {
        u16 v = BMSR_100FULL | BMSR_100HALF | BMSR_10FULL | BMSR_10HALF | BMSR_ESTATEN | BMSR_ANEGCAPABLE |
                BMSR_ERCAP;
        if (cable && (regs[MII_BMCR] & BMCR_ANENABLE) && aneg_reads > 0) aneg_reads--;
        if (link_now()) v |= BMSR_ANEGCOMPLETE;
        /* the link bit latches low: a drop reads once as down */
        if (link_now() && !link_latched_low) v |= BMSR_LSTATUS;
        link_latched_low = false;
        return v;
    }
    case MII_LPA:
        return link_now() ? (LPA_LPACK | LPA_100FULL | LPA_100HALF | LPA_10FULL | LPA_10HALF | ADVERTISE_CSMA) : 0;
    case MII_STAT1000:
        return link_now() ? (LPA_1000MSRES | LPA_1000LOCALRXOK | LPA_1000REMRXOK | LPA_1000FULL) : 0;
    case MII_BCM54XX_AUX_CTL:
        return auxctl[aux_read_sel];
    case MII_BCM54XX_SHD:
        return shadow1c[(regs[reg] >> 10) & 0x1f] & 0x3ff;
    case MII_BCM54XX_EXP_DATA:
        return exp_regs[regs[MII_BCM54XX_EXP_SEL] & 0xff];
    case MII_BCM54XX_ISR:
        return 0;
    default:
        return regs[reg & 31];
    }
}

static int fake_write(struct mii_bus* bus, int addr, int reg, u16 val) {
    (void)bus;
    if (addr != FAKE_ADDR) return 0;
    mdio_writes++;
    switch (reg) {
    case MII_BMCR:
        if (val & BMCR_RESET) { model_reset(); return 0; }   /* self-clearing */
        regs[reg] = val & ~BMCR_ANRESTART;
        if (val & BMCR_ANRESTART) aneg_reads = 3;
        return 0;
    case MII_BCM54XX_AUX_CTL:
        if ((val & 7) == MII_BCM54XX_AUXCTL_SHDWSEL_MASK && !(val & 0x8000)) aux_read_sel = (val >> 12) & 7;
        else auxctl[val & 7] = val;
        return 0;
    case MII_BCM54XX_SHD:
        regs[reg] = val;
        if (val & MII_BCM54XX_SHD_WRITE) shadow1c[(val >> 10) & 0x1f] = val & 0x3ff;
        return 0;
    case MII_BCM54XX_EXP_DATA:
        exp_regs[regs[MII_BCM54XX_EXP_SEL] & 0xff] = val;
        return 0;
    default:
        regs[reg & 31] = val;
        return 0;
    }
}

/* ---- the test ---------------------------------------------------------------- */
static int pass, total;
static void check(bool ok, const char* what) {
    total++;
    if (ok) pass++;
    printk(KERN_INFO "[phytest] %s %s\n", ok ? "ok" : "FAIL", what);
}

static struct mii_bus* bus;
static struct net_device* ndev;
static struct phy_device* phydev;
static int adjust_calls, carrier_changes;
static bool last_carrier;

static void adjust_link(struct net_device* dev) {
    adjust_calls++;
    bool c = netif_carrier_ok(dev);
    if (c != last_carrier) carrier_changes++;
    last_carrier = c;
    printk(KERN_INFO "[phytest] adjust_link: link %d, %d Mb/s, %s duplex\n", phydev->link, phydev->speed,
           phydev->duplex == DUPLEX_FULL ? "full" : "half");
}

enum { WAIT_UP, WAIT_DOWN, WAIT_UP_AGAIN, DONE };
static int stage;
static unsigned long stage_start;
static bool stage_started;
static void step(struct work_struct* w);
static DECLARE_DELAYED_WORK(step_work, step);

static void finish(void) {
    phy_stop(phydev);
    check(!netif_carrier_ok(ndev), "phy_stop takes the carrier down");
    phy_disconnect(phydev);
    check(ndev->phydev == NULL, "phy_disconnect detaches it");
    printk(KERN_INFO "[phytest] mdio: %d reads, %d writes\n", mdio_reads, mdio_writes);
    printk(KERN_INFO "[phytest] SCORE pass=%d total=%d fail=%d\n", pass, total, total - pass);
    stage = DONE;
}

static void step(struct work_struct* w) {
    (void)w;
    /* The first tick comes once boot is over: time the stages from there. */
    if (!stage_started) { stage_started = true; stage_start = jiffies; }
    bool timeout = time_after(jiffies, stage_start + 10 * HZ);
    switch (stage) {
    case WAIT_UP:
        if (phydev->link && netif_carrier_ok(ndev)) {
            check(true, "autonegotiation brings the link up");
            check(phydev->speed == SPEED_1000, "at 1000 Mb/s");
            check(phydev->duplex == DUPLEX_FULL, "full duplex");
            check(phydev->state == PHY_RUNNING, "the state machine is in PHY_RUNNING");
            check(adjust_calls >= 1, "adjust_link was called");
            cable = false;
            link_latched_low = true;
            stage = WAIT_DOWN;
            stage_start = jiffies;
        } else if (timeout) {
            check(false, "autonegotiation brings the link up (10 s)");
            printk(KERN_INFO "[phytest] state %d irq %d link %d aneg_reads %d timer %d work %d\n", phydev->state,
                   phydev->irq, phydev->link, aneg_reads, phydev->state_queue.timer.pending,
                   phydev->state_queue.work.pending);
            finish();
            return;
        }
        break;
    case WAIT_DOWN:
        if (!phydev->link && !netif_carrier_ok(ndev)) {
            check(true, "pulling the cable takes the carrier down");
            check(phydev->state == PHY_NOLINK, "the state machine is in PHY_NOLINK");
            cable = true;
            aneg_reads = 3;
            stage = WAIT_UP_AGAIN;
            stage_start = jiffies;
        } else if (timeout) {
            check(false, "pulling the cable takes the carrier down (10 s)");
            finish();
            return;
        }
        break;
    case WAIT_UP_AGAIN:
        if (phydev->link && netif_carrier_ok(ndev)) {
            check(true, "the cable back brings the carrier up again");
            check(carrier_changes >= 3, "adjust_link saw up, down, up");
            finish();
            return;
        } else if (timeout) {
            check(false, "the cable back brings the carrier up again (10 s)");
            finish();
            return;
        }
        break;
    default:
        return;
    }
    schedule_delayed_work(&step_work, HZ / 10);
}

static int __init phytest_init(void) {
    model_reset();
    bus = mdiobus_alloc();
    check(bus != NULL, "mdiobus_alloc");
    if (!bus) goto out;
    bus->name = "phytest";
    bus->read = fake_read;
    bus->write = fake_write;
    bus->phy_mask = 0;
    snprintf(bus->id, MII_BUS_ID_SIZE, "phytest-0");
    int r = mdiobus_register(bus);
    check(r == 0, "mdiobus_register scans the bus");
    if (r) goto out;
    phydev = mdiobus_get_phy(bus, FAKE_ADDR);
    check(phydev != NULL, "the PHY at address 1 is found");
    check(mdiobus_get_phy(bus, 2) == NULL, "nothing at address 2");
    if (!phydev) goto out;
    check(phydev->phy_id == PHY_ID_BCM5461, "its id is the BCM5461's");
    ndev = alloc_etherdev(0);
    check(ndev != NULL, "alloc_etherdev");
    if (!ndev) goto out;
    eth_hw_addr_random(ndev);
    r = phy_connect_direct(ndev, phydev, adjust_link, PHY_INTERFACE_MODE_GMII);
    check(r == 0, "phy_connect_direct");
    if (r) goto out;
    check(phydev->drv && !strcmp(phydev->drv->name, "Broadcom BCM5461"), "Linux's broadcom.c drives it");
    if (phydev->drv) printk(KERN_INFO "[phytest] driver: %s\n", phydev->drv->name);
    check(linkmode_test_bit(ETHTOOL_LINK_MODE_1000baseT_Full_BIT, phydev->supported), "it supports 1000baseT/Full");
    netif_carrier_off(ndev);
    phy_start(phydev);
    stage = WAIT_UP;
    stage_start = jiffies;
    schedule_delayed_work(&step_work, HZ / 10);
    return 0;
out:
    printk(KERN_INFO "[phytest] SCORE pass=%d total=%d fail=%d\n", pass, total, total - pass);
    return 0;
}
late_initcall(phytest_init);

int lkpi_libinit_broadcom(void);   /* broadcom.c, built as a LIBRARY */

LKPI_IDRV_MODULE_INITCALLS("linux-phytest", "Linux phylib over a modelled Broadcom PHY (test)", matches,
                           lkpi_initcall_subsys, lkpi_libinit_broadcom, lkpi_initcall_late);
