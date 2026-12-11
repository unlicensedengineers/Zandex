// SPDX-License-Identifier: GPL-2.0
/*
 * Linux's Wi-Fi stack as one module: cfg80211 (net/wireless, nl80211 among
 * it) and mac80211 (net/mac80211), with the drivers on top. One module, since
 * modules share no code and nl80211 can be registered once.
 *
 * mac80211_hwsim (simulated radios, for tests) is built in but starts only
 * when the root disk has /drivers/mac80211_hwsim.conf: two radios then.
 */
#include <lkpi/glue.h>
#include <net/cfg80211.h>

#define HWSIM_CONF "/drivers/mac80211_hwsim.conf"

/* Matches every device and takes none for now: cfg80211 registers nl80211 at
 * load. The drivers' own PCI ids come here as they are added. */
static const IdrvPciMatch matches[] = {
    { IDRV_PCI_ANY, IDRV_PCI_ANY, 0, 0 },
};

/* Stations and access points carry IPv4 (each an interface of the stack); a
 * monitor or mesh point does not. */
static bool wireless_for_kernel(struct net_device* dev) {
    if (!dev->ieee80211_ptr) return false;
    switch (dev->ieee80211_ptr->iftype) {
    case NL80211_IFTYPE_STATION: case NL80211_IFTYPE_AP:
    case NL80211_IFTYPE_P2P_CLIENT: case NL80211_IFTYPE_P2P_GO: return true;
    default: return false;
    }
}

static int wireless_init(void) {
    lkpi_kernel_stack_filter = wireless_for_kernel;
    int r = lkpi_initcall_subsys(); /* mac80211 */
    if (r) return r;
    r = lkpi_initcall_fs(); /* cfg80211, nl80211 */
    if (r) return r;
    size_t size = 0;
    void* conf = lkpi_api->readFile(HWSIM_CONF, &size);
    if (!conf) return 0;
    lkpi_api->free(conf);
    printk(KERN_INFO "mac80211_hwsim: %s found, making the simulated radios\n", HWSIM_CONF);
    return lkpi_module_init_fn(); /* mac80211_hwsim */
}

static int lkpi_glue_init(const struct IdrvKernelApi* api) {
    return lkpi_idrv_init(api, "linux-wireless", wireless_init);
}

__declspec(dllexport) const IdrvModule idrv_module = {
    IDRV_MODULE_MAGIC, IDRV_API_VERSION, "linux-wireless", "6.12", "Linux 6.12 cfg80211, mac80211, mac80211_hwsim",
    "GPL-2.0", matches, sizeof(matches) / sizeof(matches[0]), 0,
    lkpi_glue_init, lkpi_idrv_probe, NULL, &idrv_runtime_api,
};
