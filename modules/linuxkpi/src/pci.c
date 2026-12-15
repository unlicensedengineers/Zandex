// SPDX-License-Identifier: GPL-2.0
/*
 * Devices: the module entry (init and probe from the Zandex loader), PCI
 * configuration and BARs, interrupts, DMA and firmware.
 */
#include <lkpi/lkpi.h>
#include <lkpi/glue.h>
#include <idrv/idrv.h>

/* ---- the module ------------------------------------------------------------ */
#define LKPI_MAX_DRIVERS 4
static struct pci_driver* lkpi_drivers[LKPI_MAX_DRIVERS];
static int lkpi_driver_count;
const char* lkpi_module_name = "linux";

void lkpi_tick(void* context);

int lkpi_idrv_init(const struct IdrvKernelApi* api, const char* name, int (*module_init_fn)(void)) {
    lkpi_api = api;
    lkpi_module_name = name;
    if (!IDRV_API_HAS(api, readFile)) {
        api->log("[linux] the kernel's driver API is too old for the Linux layer\n");
        return IDRV_EINVAL;
    }
    if (api->tickRegister(lkpi_tick, NULL) != IDRV_OK) {
        api->log("[linux] no tick slot left\n");
        return IDRV_ENOMEM;
    }
    lkpi_netif_register();
    lkpi_jiffies();   /* init code reads jiffies (timeouts, timers it arms) */
    int r = module_init_fn ? module_init_fn() : 0;
    if (r) {
        printk(KERN_ERR "%s: module init failed (%d)\n", name, r);
        return IDRV_EIO;
    }
    return IDRV_OK;
}

int pci_register_driver(struct pci_driver* drv) {
    if (lkpi_driver_count >= LKPI_MAX_DRIVERS) return -ENOMEM;
    lkpi_drivers[lkpi_driver_count++] = drv;
    drv->driver.name = drv->name;
    return 0;
}

void pci_unregister_driver(struct pci_driver* drv) {
    for (int i = 0; i < lkpi_driver_count; ++i) {
        if (lkpi_drivers[i] == drv) lkpi_drivers[i] = NULL;
    }
}

const struct pci_device_id* pci_match_id(const struct pci_device_id* ids, struct pci_dev* dev) {
    for (; ids && (ids->vendor || ids->subvendor || ids->class_mask); ++ids) {
        if ((ids->vendor == PCI_ANY_ID || ids->vendor == dev->vendor) &&
            (ids->device == PCI_ANY_ID || ids->device == dev->device) &&
            (ids->subvendor == PCI_ANY_ID || ids->subvendor == dev->subsystem_vendor) &&
            (ids->subdevice == PCI_ANY_ID || ids->subdevice == dev->subsystem_device) &&
            !((ids->class ^ dev->class) & ids->class_mask)) {
            return ids;
        }
    }
    return NULL;
}

static u32 cfg_read(const struct pci_dev* d, int where, int width) {
    return lkpi_api->pciRead((const IdrvPciDevice*)d->lkpi_dev, (uint16_t)where, (uint32_t)width);
}

static void cfg_write(const struct pci_dev* d, int where, int width, u32 v) {
    lkpi_api->pciWrite((const IdrvPciDevice*)d->lkpi_dev, (uint16_t)where, (uint32_t)width, v);
}

static void size_bars(struct pci_dev* d) {
    u16 cmd = (u16)cfg_read(d, PCI_COMMAND, 2);
    cfg_write(d, PCI_COMMAND, 2, cmd & ~(PCI_COMMAND_IO | PCI_COMMAND_MEMORY));
    for (int bar = 0; bar < PCI_STD_NUM_BARS; ++bar) {
        int reg = PCI_BASE_ADDRESS_0 + bar * 4;
        u32 orig = cfg_read(d, reg, 4);
        cfg_write(d, reg, 4, 0xffffffff);
        u32 mask = cfg_read(d, reg, 4);
        cfg_write(d, reg, 4, orig);
        struct resource* r = &d->resource[bar];
        r->name = pci_name(d);
        if (mask == 0 || mask == 0xffffffff) continue;
        if (orig & PCI_BASE_ADDRESS_SPACE_IO) {
            u32 size = ~(mask & ~3u) + 1;
            size &= 0xffff;
            r->start = orig & ~3u;
            r->end = r->start + size - 1;
            r->flags = IORESOURCE_IO;
        } else {
            u64 base = orig & ~0xfu;
            u64 m = mask & ~0xfu;
            r->flags = IORESOURCE_MEM;
            if (orig & PCI_BASE_ADDRESS_MEM_PREFETCH) r->flags |= IORESOURCE_PREFETCH;
            if ((orig & 0x6) == PCI_BASE_ADDRESS_MEM_TYPE_64 && bar + 1 < PCI_STD_NUM_BARS) {
                u32 hi = cfg_read(d, reg + 4, 4);
                cfg_write(d, reg + 4, 4, 0xffffffff);
                u32 mhi = cfg_read(d, reg + 4, 4);
                cfg_write(d, reg + 4, 4, hi);
                base |= (u64)hi << 32;
                m |= (u64)mhi << 32;
                r->flags |= IORESOURCE_MEM_64;
                r->start = base;
                r->end = base + (~m + 1) - 1;
                ++bar;
                continue;
            }
            m |= 0xffffffff00000000ULL;
            r->start = base;
            r->end = base + (~m + 1) - 1;
        }
    }
    cfg_write(d, PCI_COMMAND, 2, cmd);
}

static u8 find_cap(struct pci_dev* d, int cap) {
    if (!(cfg_read(d, PCI_STATUS, 2) & PCI_STATUS_CAP_LIST)) return 0;
    u8 pos = (u8)cfg_read(d, PCI_CAPABILITY_LIST, 1) & ~3;
    for (int guard = 0; pos && guard < 48; ++guard) {
        if (cfg_read(d, pos, 1) == (u32)cap) return pos;
        pos = (u8)cfg_read(d, pos + 1, 1) & ~3;
    }
    return 0;
}

int pci_find_capability(struct pci_dev* dev, int cap) { return find_cap(dev, cap); }

static unsigned int lkpi_next_irq = 32;

int lkpi_idrv_probe(const struct IdrvKernelApi* api, const struct IdrvPciDevice* device) {
    (void)api;
    struct lkpi_pci* lp = (struct lkpi_pci*)kzalloc(sizeof(*lp), GFP_KERNEL);
    if (!lp) return IDRV_ENOMEM;
    struct pci_dev* d = &lp->pdev;
    lp->id = *device;
    d->lkpi_dev = &lp->id;
    d->dev.lkpi_is_pci = true;
    d->error_state = pci_channel_io_normal;
    d->bus = &d->lkpi_bus;
    d->lkpi_bus.number = device->bus;
    INIT_LIST_HEAD(&d->lkpi_bus.devices);
    list_add(&d->bus_list, &d->lkpi_bus.devices);
    d->devfn = PCI_DEVFN(device->device, device->function);
    snprintf(d->dev.name, sizeof(d->dev.name), "%04x:%02x:%02x.%u", device->segment, device->bus, device->device,
             device->function);
    d->vendor = (unsigned short)cfg_read(d, PCI_VENDOR_ID, 2);
    d->device = (unsigned short)cfg_read(d, PCI_DEVICE_ID, 2);
    d->subsystem_vendor = (unsigned short)cfg_read(d, PCI_SUBSYSTEM_VENDOR_ID, 2);
    d->subsystem_device = (unsigned short)cfg_read(d, PCI_SUBSYSTEM_ID, 2);
    d->class = cfg_read(d, PCI_CLASS_REVISION, 4) >> 8;
    d->revision = (u8)cfg_read(d, PCI_REVISION_ID, 1);
    d->hdr_type = (u8)cfg_read(d, PCI_HEADER_TYPE, 1) & 0x7f;
    d->pin = device->interruptPin;
    d->pcie_cap = find_cap(d, PCI_CAP_ID_EXP);
    d->msi_cap = find_cap(d, PCI_CAP_ID_MSI);
    d->msix_cap = find_cap(d, PCI_CAP_ID_MSIX);
    d->pm_cap = find_cap(d, PCI_CAP_ID_PM);
    d->cfg_size = d->pcie_cap ? 4096 : 256;
    d->dma_mask = DMA_BIT_MASK(32);
    d->dev.dma_mask = &d->dma_mask;
    d->dev.coherent_dma_mask = DMA_BIT_MASK(32);
    d->irq = lkpi_next_irq++;
    d->current_state = PCI_D0;
    size_bars(d);

    for (int i = 0; i < lkpi_driver_count; ++i) {
        struct pci_driver* drv = lkpi_drivers[i];
        if (!drv) continue;
        const struct pci_device_id* id = pci_match_id(drv->id_table, d);
        if (!id) continue;
        d->dev.driver = &drv->driver;
        lp->driver = drv;
        lkpi_register_pci(lp);
        lkpi_probe_depth++;
        int r = drv->probe(d, id);
        lkpi_probe_depth--;
        if (r == 0) {
            lkpi_open_deferred_netdevs();
            printk(KERN_INFO "%s: %s took %04x:%04x at %s\n", lkpi_module_name, drv->name, d->vendor, d->device,
                   pci_name(d));
            return IDRV_OK;
        }
        printk(KERN_WARNING "%s: %s's probe of %s failed (%d)\n", lkpi_module_name, drv->name, pci_name(d), r);
        lkpi_unregister_pci(lp);
        d->dev.driver = NULL;
    }
    kfree(lp);
    return IDRV_ENODEV;
}

/* ---- configuration space ------------------------------------------------------- */
int pci_read_config_byte(const struct pci_dev* d, int w, u8* v) { *v = (u8)cfg_read(d, w, 1); return 0; }
int pci_read_config_word(const struct pci_dev* d, int w, u16* v) { *v = (u16)cfg_read(d, w, 2); return 0; }
int pci_read_config_dword(const struct pci_dev* d, int w, u32* v) { *v = cfg_read(d, w, 4); return 0; }
int pci_write_config_byte(const struct pci_dev* d, int w, u8 v) { cfg_write(d, w, 1, v); return 0; }
int pci_write_config_word(const struct pci_dev* d, int w, u16 v) { cfg_write(d, w, 2, v); return 0; }
int pci_write_config_dword(const struct pci_dev* d, int w, u32 v) { cfg_write(d, w, 4, v); return 0; }

int pcie_capability_read_word(struct pci_dev* d, int pos, u16* val) {
    *val = d->pcie_cap ? (u16)cfg_read(d, d->pcie_cap + pos, 2) : 0;
    return 0;
}
int pcie_capability_read_dword(struct pci_dev* d, int pos, u32* val) {
    *val = d->pcie_cap ? cfg_read(d, d->pcie_cap + pos, 4) : 0;
    return 0;
}
int pcie_capability_write_word(struct pci_dev* d, int pos, u16 val) {
    if (d->pcie_cap) cfg_write(d, d->pcie_cap + pos, 2, val);
    return 0;
}
int pcie_capability_clear_and_set_word(struct pci_dev* d, int pos, u16 clear, u16 set) {
    u16 v;
    pcie_capability_read_word(d, pos, &v);
    return pcie_capability_write_word(d, pos, (u16)((v & ~clear) | set));
}

int pci_enable_device(struct pci_dev* d) {
    u16 cmd = (u16)cfg_read(d, PCI_COMMAND, 2);
    for (int i = 0; i < PCI_STD_NUM_BARS; ++i) {
        if (d->resource[i].flags & IORESOURCE_IO) cmd |= PCI_COMMAND_IO;
        if (d->resource[i].flags & IORESOURCE_MEM) cmd |= PCI_COMMAND_MEMORY;
    }
    cmd &= ~PCI_COMMAND_INTX_DISABLE;
    cfg_write(d, PCI_COMMAND, 2, cmd);
    return 0;
}

void pci_disable_device(struct pci_dev* d) { pci_clear_master(d); }

void pci_set_master(struct pci_dev* d) {
    cfg_write(d, PCI_COMMAND, 2, cfg_read(d, PCI_COMMAND, 2) | PCI_COMMAND_MASTER);
    d->is_busmaster = 1;
}

void pci_clear_master(struct pci_dev* d) {
    cfg_write(d, PCI_COMMAND, 2, cfg_read(d, PCI_COMMAND, 2) & ~PCI_COMMAND_MASTER);
    d->is_busmaster = 0;
}

int pci_request_regions(struct pci_dev* d, const char* name) { (void)d; (void)name; return 0; }
void pci_release_regions(struct pci_dev* d) { (void)d; }

void __iomem* pci_iomap(struct pci_dev* d, int bar, unsigned long maxlen) {
    if (bar < 0 || bar >= PCI_STD_NUM_BARS) return NULL;
    struct resource* r = &d->resource[bar];
    if (!r->flags) return NULL;
    if (r->flags & IORESOURCE_IO) return (void __iomem*)(unsigned long)r->start;
    u64 len = resource_size(r);
    if (maxlen && maxlen < len) len = maxlen;
    struct lkpi_pci* lp = container_of(d, struct lkpi_pci, pdev);
    if (lp->iomap[bar]) return lp->iomap[bar];
    u64 va = lkpi_api->pciMapBar((const IdrvPciDevice*)d->lkpi_dev, (uint32_t)bar, len);
    lp->iomap[bar] = (void __iomem*)va;
    return lp->iomap[bar];
}

void __iomem* const* pcim_iomap_table(struct pci_dev* d) {
    struct lkpi_pci* lp = container_of(d, struct lkpi_pci, pdev);
    for (int i = 0; i < PCI_STD_NUM_BARS; ++i) {
        if (!lp->iomap[i] && d->resource[i].flags) pci_iomap(d, i, 0);
    }
    return (void __iomem* const*)lp->iomap;
}

void __iomem* ioport_map(unsigned long port, unsigned int nr) { (void)nr; return (void __iomem*)port; }

const char* dev_name(const struct device* dev) {
    if (!dev) return "(no device)";
    if (dev->init_name) return dev->init_name;
    return dev->name[0] ? dev->name : "(unnamed)";
}

int dev_set_name(struct device* dev, const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vsnprintf(dev->name, sizeof(dev->name), fmt, a);
    va_end(a);
    return 0;
}

void device_initialize(struct device* dev) {
    if (dev->lkpi_refs == 0) dev->lkpi_refs = 1;
}

struct device* get_device(struct device* dev) {
    if (dev && dev->lkpi_refs > 0) dev->lkpi_refs++;
    return dev;
}

void put_device(struct device* dev) {
    if (!dev || dev->lkpi_refs <= 0 || --dev->lkpi_refs > 0) return;
    /* Linux's order: the device's own release, its type's, its class's. */
    if (dev->release) dev->release(dev);
    else if (dev->type && dev->type->release) dev->type->release(dev);
    else if (dev->class && dev->class->dev_release) dev->class->dev_release(dev);
}

const struct kobj_ns_type_operations net_ns_type_operations;

static void platform_release(struct device* dev) { kfree(to_platform_device(dev)); }

struct platform_device* platform_device_alloc(const char* name, int id) {
    struct platform_device* p = (struct platform_device*)kzalloc(sizeof(*p), GFP_KERNEL);
    if (!p) return NULL;
    p->name = name;
    p->id = id;
    device_initialize(&p->dev);
    p->dev.release = platform_release;
    if (id >= 0) dev_set_name(&p->dev, "%s.%d", name, id);
    else dev_set_name(&p->dev, "%s", name);
    return p;
}

int platform_device_add(struct platform_device* pdev) { (void)pdev; return 0; }
void platform_device_put(struct platform_device* pdev) { if (pdev) put_device(&pdev->dev); }
void platform_device_unregister(struct platform_device* pdev) { platform_device_put(pdev); }

struct platform_device* platform_device_register_simple(const char* name, int id, const struct resource* res,
                                                        unsigned int num) {
    (void)res; (void)num;
    struct platform_device* p = platform_device_alloc(name, id);
    return p ? p : (struct platform_device*)ERR_PTR(-ENOMEM);
}

static struct new_utsname lkpi_uts = { "Linux", "zandex", "6.12.121-zandex", "#1", "x86_64", "(none)" };
struct new_utsname* init_utsname(void) { return &lkpi_uts; }

unsigned long lkpi_virt_to_phys(const volatile void* p) { return (unsigned long)lkpi_api->virtToPhys((const void*)p); }

/* ---- interrupts ------------------------------------------------------------------ */
#define LKPI_MAX_PCI 8
static struct lkpi_pci* lkpi_pcis[LKPI_MAX_PCI];

void lkpi_register_pci(struct lkpi_pci* lp) {
    for (int i = 0; i < LKPI_MAX_PCI; ++i) {
        if (!lkpi_pcis[i]) { lkpi_pcis[i] = lp; return; }
    }
}

/* A physical range inside a memory BAR of a device the module has: that BAR's
 * mapping (pciMapBar) plus the offset. Nothing else can be mapped. */
void __iomem* ioremap(phys_addr_t addr, size_t size) {
    for (int i = 0; i < LKPI_MAX_PCI; ++i) {
        struct lkpi_pci* lp = lkpi_pcis[i];
        if (!lp) continue;
        for (int bar = 0; bar < PCI_STD_NUM_BARS; ++bar) {
            struct resource* r = &lp->pdev.resource[bar];
            if (!r->flags || (r->flags & IORESOURCE_IO)) continue;
            if (addr < r->start || addr + size - 1 > r->end) continue;
            u8 __iomem* base = (u8 __iomem*)pci_iomap(&lp->pdev, bar, 0);
            return base ? (void __iomem*)(base + (addr - r->start)) : NULL;
        }
    }
    printk(KERN_ERR "%s: ioremap(%llx) outside a PCI BAR is not supported\n", lkpi_module_name, (unsigned long long)addr);
    return NULL;
}

void lkpi_unregister_pci(struct lkpi_pci* lp) {
    for (int i = 0; i < LKPI_MAX_PCI; ++i) {
        if (lkpi_pcis[i] == lp) lkpi_pcis[i] = NULL;
    }
}

static struct lkpi_pci* pci_by_irq(unsigned int irq) {
    for (int i = 0; i < LKPI_MAX_PCI; ++i) {
        if (lkpi_pcis[i] && lkpi_pcis[i]->pdev.irq == irq) return lkpi_pcis[i];
    }
    return NULL;
}

bool lkpi_any_rx_pending(void);   /* net.c */

static int run_handlers(struct lkpi_pci* lp) {
    int handled = 0;
    if (lp->irq_disabled) return 0;
    lkpi_in_irq++;
    for (int i = 0; i < LKPI_MAX_IRQ_HANDLERS; ++i) {
        struct lkpi_irq_handler* h = &lp->handlers[i];
        if (!h->handler) continue;
        irqreturn_t r = h->handler((int)lp->pdev.irq, h->dev_id);
        if (r == IRQ_WAKE_THREAD && h->thread_fn) {
            lkpi_in_irq--;
            h->thread_fn((int)lp->pdev.irq, h->dev_id);
            lkpi_in_irq++;
        }
        if (r != IRQ_NONE) handled = 1;
    }
    lkpi_in_irq--;
    return handled;
}

static int lkpi_irq_claim(void* context) {
    struct lkpi_pci* lp = (struct lkpi_pci*)context;
    int handled = run_handlers(lp);
    lp->claimed = true;
    return handled;
}

static uint32_t lkpi_irq_handle(void* context) {
    struct lkpi_pci* lp = (struct lkpi_pci*)context;
    if (!lp->claimed) run_handlers(lp);
    lp->claimed = false;
    lp->interrupts++;
    lkpi_run_napi();
    return lkpi_any_rx_pending() ? IDRV_IRQ_NET_RECEIVE : IDRV_IRQ_DONE;
}

static const IdrvIrqOps lkpi_irq_ops = { lkpi_irq_claim, lkpi_irq_handle };

/* Runs every device's interrupt handlers as if it had interrupted: the send
 * path uses it to reclaim a full transmit ring, since kernel code runs with
 * interrupts off and the completion interrupt cannot arrive meanwhile.
 * Handlers read their status registers, so a call with nothing to do is
 * harmless (as a shared line's is on Linux). */
void lkpi_poll_irqs(void) {
    for (int i = 0; i < LKPI_MAX_PCI; ++i) {
        if (lkpi_pcis[i]) run_handlers(lkpi_pcis[i]);
    }
    lkpi_run_napi();
}

int request_threaded_irq(unsigned int irq, irq_handler_t handler, irq_handler_t thread_fn, unsigned long flags,
                         const char* name, void* dev) {
    struct lkpi_pci* lp = pci_by_irq(irq);
    if (!lp) {
        printk(KERN_ERR "%s: request_irq(%u): no such interrupt\n", lkpi_module_name, irq);
        return -EINVAL;
    }
    if (!handler) handler = NULL;
    int slot = -1;
    for (int i = 0; i < LKPI_MAX_IRQ_HANDLERS; ++i) {
        if (!lp->handlers[i].handler && !lp->handlers[i].thread_fn) { slot = i; break; }
    }
    if (slot < 0) return -EBUSY;
    lp->handlers[slot].handler = handler;
    lp->handlers[slot].thread_fn = thread_fn;
    lp->handlers[slot].dev_id = dev;
    lp->handlers[slot].name = name;
    if (flags & IRQF_NO_AUTOEN) lp->irq_disabled = 1;
    if (!lp->irq_hooked) {
        /* Hooked once and kept: the kernel cannot unhook yet, and a driver
         * frees and requests its interrupt again on every down and up. */
        uint32_t allow = IDRV_IRQ_ALLOW_LEGACY;
        if (lp->pdev.msi_enabled) allow |= IDRV_IRQ_ALLOW_MSI;
        uint32_t mode = IDRV_IRQ_NONE;
        if (lp->pdev.msix_enabled && IDRV_API_HAS(lkpi_api, irqRegisterMsix)) {
            mode = lkpi_api->irqRegisterMsix((const IdrvPciDevice*)lp->pdev.lkpi_dev, 0, &lkpi_irq_ops, lp);
        }
        if (mode == IDRV_IRQ_NONE) {
            mode = lkpi_api->irqRegister((const IdrvPciDevice*)lp->pdev.lkpi_dev, allow, &lkpi_irq_ops, lp);
        }
        lp->pdev.lkpi_irq_mode = (int)mode;
        lp->irq_hooked = 1;
        if (mode == IDRV_IRQ_NONE) {
            printk(KERN_WARNING "%s: %s has no interrupt; it is polled\n", lkpi_module_name, pci_name(&lp->pdev));
        }
        if (mode != IDRV_IRQ_MSI) lp->pdev.msi_enabled = 0;
        if (mode != IDRV_IRQ_MSIX) lp->pdev.msix_enabled = 0;
    }
    return 0;
}

int request_irq(unsigned int irq, irq_handler_t handler, unsigned long flags, const char* name, void* dev) {
    return request_threaded_irq(irq, handler, NULL, flags, name, dev);
}

const void* free_irq(unsigned int irq, void* dev) {
    struct lkpi_pci* lp = pci_by_irq(irq);
    if (!lp) return NULL;
    for (int i = 0; i < LKPI_MAX_IRQ_HANDLERS; ++i) {
        if (lp->handlers[i].dev_id == dev && (lp->handlers[i].handler || lp->handlers[i].thread_fn)) {
            const char* name = lp->handlers[i].name;
            memset(&lp->handlers[i], 0, sizeof(lp->handlers[i]));
            return name;
        }
    }
    return NULL;
}

void disable_irq_nosync(unsigned int irq) { struct lkpi_pci* lp = pci_by_irq(irq); if (lp) lp->irq_disabled++; }
void disable_irq(unsigned int irq) { disable_irq_nosync(irq); }
void enable_irq(unsigned int irq) { struct lkpi_pci* lp = pci_by_irq(irq); if (lp && lp->irq_disabled) lp->irq_disabled--; }

int pci_enable_msi(struct pci_dev* d) {
    if (!d->msi_cap) return -EINVAL;
    d->msi_enabled = 1;
    return 0;
}

void pci_disable_msi(struct pci_dev* d) { d->msi_enabled = 0; }

int pci_alloc_irq_vectors(struct pci_dev* d, unsigned int min, unsigned int max, unsigned int flags) {
    (void)max;
    if (min > 1) return -ENOSPC;
    if ((flags & PCI_IRQ_MSI) && d->msi_cap) d->msi_enabled = 1;
    else if ((flags & PCI_IRQ_MSIX) && d->msix_cap) d->msix_enabled = 1;
    else if (!(flags & PCI_IRQ_INTX)) return -ENOSPC;
    return 1;
}

void pci_free_irq_vectors(struct pci_dev* d) { (void)d; }
int pci_irq_vector(struct pci_dev* d, unsigned int nr) { return nr == 0 ? (int)d->irq : -EINVAL; }

/* ---- DMA ------------------------------------------------------------------------------ */
int dma_set_mask(struct device* dev, u64 mask) {
    if (dev->dma_mask) *dev->dma_mask = mask;
    return 0;
}

int dma_set_coherent_mask(struct device* dev, u64 mask) { dev->coherent_dma_mask = mask; return 0; }
int dma_set_mask_and_coherent(struct device* dev, u64 mask) { dma_set_mask(dev, mask); return dma_set_coherent_mask(dev, mask); }

static u64 limit_for(u64 mask) { return mask == ~0ULL ? 0 : mask + 1; }

void* dma_alloc_coherent(struct device* dev, size_t size, dma_addr_t* handle, gfp_t gfp) {
    (void)gfp;
    u64 pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    void* virt = NULL;
    u64 mask = dev ? dev->coherent_dma_mask : DMA_BIT_MASK(32);
    u64 phys = lkpi_api->dmaAlloc(pages, limit_for(mask), &virt);
    if (!phys) return NULL;
    *handle = phys;
    return virt;
}

void dma_free_coherent(struct device* dev, size_t size, void* cpu, dma_addr_t handle) {
    (void)dev; (void)cpu;
    if (handle) lkpi_api->dmaFree(handle, (size + PAGE_SIZE - 1) / PAGE_SIZE);
}

/* Streaming mappings: the buffer itself when it is physically contiguous and
 * below the mask, else a bounce buffer copied at map, sync and unmap. */
struct lkpi_bounce { dma_addr_t dma; void* orig; void* virt; size_t size; u64 pages; bool used; };
#define LKPI_MAX_BOUNCE 256
static struct lkpi_bounce lkpi_bounces[LKPI_MAX_BOUNCE];

static struct lkpi_bounce* find_bounce(dma_addr_t dma) {
    for (int i = 0; i < LKPI_MAX_BOUNCE; ++i) {
        struct lkpi_bounce* b = &lkpi_bounces[i];
        if (b->used && dma >= b->dma && dma < b->dma + b->size) return b;
    }
    return NULL;
}

dma_addr_t dma_map_single_attrs(struct device* dev, void* ptr, size_t size, enum dma_data_direction dir,
                                unsigned long attrs) {
    (void)attrs;
    u64 mask = dev && dev->dma_mask ? *dev->dma_mask : DMA_BIT_MASK(32);
    u64 phys = lkpi_api->virtToPhys(ptr);
    bool ok = phys != 0;
    if (ok && size) {
        u8* p = (u8*)ptr;
        for (size_t off = PAGE_SIZE - ((unsigned long)p & (PAGE_SIZE - 1)); off < size; off += PAGE_SIZE) {
            if (lkpi_api->virtToPhys(p + off) != phys + off) { ok = false; break; }
        }
        if (phys + size - 1 > mask) ok = false;
    }
    if (ok) return phys;
    struct lkpi_bounce* b = NULL;
    for (int i = 0; i < LKPI_MAX_BOUNCE; ++i) {
        if (!lkpi_bounces[i].used) { b = &lkpi_bounces[i]; break; }
    }
    if (!b) return DMA_MAPPING_ERROR;
    b->pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    b->dma = lkpi_api->dmaAlloc(b->pages ? b->pages : 1, limit_for(mask), &b->virt);
    if (!b->dma) return DMA_MAPPING_ERROR;
    b->orig = ptr;
    b->size = size;
    b->used = true;
    if (dir == DMA_TO_DEVICE || dir == DMA_BIDIRECTIONAL) memcpy(b->virt, ptr, size);
    return b->dma;
}

void dma_unmap_single_attrs(struct device* dev, dma_addr_t addr, size_t size, enum dma_data_direction dir,
                            unsigned long attrs) {
    (void)dev; (void)size; (void)attrs;
    struct lkpi_bounce* b = find_bounce(addr);
    if (!b) return;
    if (dir == DMA_FROM_DEVICE || dir == DMA_BIDIRECTIONAL) memcpy(b->orig, b->virt, b->size);
    lkpi_api->dmaFree(b->dma, b->pages ? b->pages : 1);
    b->used = false;
}

void dma_sync_single_for_cpu(struct device* dev, dma_addr_t addr, size_t size, enum dma_data_direction dir) {
    (void)dev;
    struct lkpi_bounce* b = find_bounce(addr);
    if (b && dir != DMA_TO_DEVICE) {
        size_t off = addr - b->dma;
        memcpy((u8*)b->orig + off, (u8*)b->virt + off, min(size, b->size - off));
    }
    barrier();
}

void dma_sync_single_for_device(struct device* dev, dma_addr_t addr, size_t size, enum dma_data_direction dir) {
    (void)dev;
    struct lkpi_bounce* b = find_bounce(addr);
    if (b && dir != DMA_FROM_DEVICE) {
        size_t off = addr - b->dma;
        memcpy((u8*)b->virt + off, (u8*)b->orig + off, min(size, b->size - off));
    }
    barrier();
}

dma_addr_t dma_map_page_attrs(struct device* dev, struct page* page, size_t offset, size_t size,
                              enum dma_data_direction dir, unsigned long attrs) {
    /* struct page here is the page's own address (lkpi has no page array) */
    return dma_map_single_attrs(dev, (u8*)page + offset, size, dir, attrs);
}

struct dma_pool { struct device* dev; size_t size; size_t align; };

struct dma_pool* dma_pool_create(const char* name, struct device* dev, size_t size, size_t align, size_t boundary) {
    (void)name; (void)boundary;
    struct dma_pool* p = (struct dma_pool*)kzalloc(sizeof(*p), GFP_KERNEL);
    if (p) { p->dev = dev; p->size = size; p->align = align; }
    return p;
}

void dma_pool_destroy(struct dma_pool* pool) { kfree(pool); }

/* One page per block: simple, and every block is naturally aligned. */
void* dma_pool_alloc(struct dma_pool* pool, gfp_t flags, dma_addr_t* handle) {
    return dma_alloc_coherent(pool->dev, pool->size, handle, flags);
}

void* dma_pool_zalloc(struct dma_pool* pool, gfp_t flags, dma_addr_t* handle) {
    return dma_pool_alloc(pool, flags, handle);   /* dmaAlloc zeroes */
}

void dma_pool_free(struct dma_pool* pool, void* vaddr, dma_addr_t addr) {
    dma_free_coherent(pool->dev, pool->size, vaddr, addr);
}

/* ---- Vital Product Data (after drivers/pci/vpd.c) ----------------------------------------- */
#define VPD_CAP_ID 0x03
#define VPD_MAX_SIZE 0x8000
#define VPD_LRDT 0x80          /* large resource: tag, 16-bit length */
#define VPD_LRDT_RO_DATA 0x90  /* VPD-R */
#define VPD_STIN_END 0x0f      /* small resource tag: end */
#define VPD_INFO_FLD_HDR 3     /* keyword (2) and length (1) */

/* One dword of VPD at a dword-aligned address: write the address with the
 * flag clear, then wait (up to 125 ms, as Linux) until the device sets it. */
static int vpd_read_dword(struct pci_dev* d, u8 cap, unsigned int addr, u32* val) {
    cfg_write(d, cap + 2, 2, addr & 0x7ffc);
    for (int i = 0; i < 1250; ++i) {
        if (cfg_read(d, cap + 2, 2) & 0x8000) {
            *val = cfg_read(d, cap + 4, 4);
            return 0;
        }
        udelay(100);
    }
    return -ETIMEDOUT;
}

/* Writing a dword: the data, then the address with the flag set; the device
 * clears it once written. */
static int vpd_write_dword(struct pci_dev* d, u8 cap, unsigned int addr, u32 val) {
    cfg_write(d, cap + 4, 4, val);
    cfg_write(d, cap + 2, 2, (addr & 0x7ffc) | 0x8000);
    for (int i = 0; i < 1250; ++i) {
        if (!(cfg_read(d, cap + 2, 2) & 0x8000)) return 0;
        udelay(100);
    }
    return -ETIMEDOUT;
}

ssize_t pci_read_vpd_any(struct pci_dev* dev, loff_t pos, size_t count, void* buf) {
    u8 cap = find_cap(dev, VPD_CAP_ID);
    if (!cap) return -ENODEV;
    if (pos < 0 || pos >= VPD_MAX_SIZE) return -EINVAL;
    if (count > VPD_MAX_SIZE - pos) count = VPD_MAX_SIZE - pos;
    u8* out = (u8*)buf;
    for (size_t done = 0; done < count;) {
        unsigned int at = (unsigned int)(pos + done);
        u32 w;
        if (vpd_read_dword(dev, cap, at & ~3u, &w)) return done ? (ssize_t)done : -ETIMEDOUT;
        u8 b[4];
        memcpy(b, &w, 4);
        for (unsigned int i = at & 3; i < 4 && done < count; ++i) out[done++] = b[i];
    }
    return (ssize_t)count;
}

ssize_t pci_write_vpd_any(struct pci_dev* dev, loff_t pos, size_t count, const void* buf) {
    u8 cap = find_cap(dev, VPD_CAP_ID);
    if (!cap) return -ENODEV;
    if (pos < 0 || (pos & 3) || (count & 3) || pos + count > VPD_MAX_SIZE) return -EINVAL;   /* as Linux */
    const u8* in = (const u8*)buf;
    for (size_t done = 0; done < count; done += 4) {
        u32 w;
        memcpy(&w, in + done, 4);
        if (vpd_write_dword(dev, cap, (unsigned int)(pos + done), w)) return done ? (ssize_t)done : -ETIMEDOUT;
    }
    return (ssize_t)count;
}

void* pci_vpd_alloc(struct pci_dev* dev, unsigned int* size) {
    u8 cap = find_cap(dev, VPD_CAP_ID);
    if (!cap) return ERR_PTR(-ENODEV);
    u8* buf = (u8*)kzalloc(VPD_MAX_SIZE, GFP_KERNEL);
    if (!buf) return ERR_PTR(-ENOMEM);
    /* read dword by dword, following the resource tags to the end tag */
    unsigned int have = 0, off = 0;
    for (;;) {
        unsigned int need;
        if (off >= VPD_MAX_SIZE) break;
        while (have < off + 3 && have < VPD_MAX_SIZE) {
            u32 w;
            if (vpd_read_dword(dev, cap, have, &w)) { kfree(buf); return ERR_PTR(-EIO); }
            memcpy(buf + have, &w, 4);
            have += 4;
        }
        u8 tag = buf[off];
        if (tag & VPD_LRDT) {
            need = off + 3 + (buf[off + 1] | (unsigned)buf[off + 2] << 8);
        } else {
            if ((tag >> 3) == VPD_STIN_END) { off += 1; break; }
            need = off + 1 + (tag & 7);
        }
        if (tag == 0 || tag == 0xff || need > VPD_MAX_SIZE) break;   /* no VPD there */
        while (have < need) {
            u32 w;
            if (vpd_read_dword(dev, cap, have, &w)) { kfree(buf); return ERR_PTR(-EIO); }
            memcpy(buf + have, &w, 4);
            have += 4;
        }
        off = need;
    }
    if (off == 0) { kfree(buf); return ERR_PTR(-ENODEV); }
    *size = off;
    return buf;
}

/* The VPD-R section: its offset and size, or -ENOENT */
static int vpd_find_ro(const u8* buf, unsigned int len, unsigned int* size) {
    unsigned int off = 0;
    while (off + 3 <= len) {
        u8 tag = buf[off];
        if (!(tag & VPD_LRDT)) {
            if ((tag >> 3) == VPD_STIN_END) break;
            off += 1 + (tag & 7);
            continue;
        }
        unsigned int l = buf[off + 1] | (unsigned)buf[off + 2] << 8;
        if (off + 3 + l > len) break;
        if (tag == VPD_LRDT_RO_DATA) { *size = l; return (int)(off + 3); }
        off += 3 + l;
    }
    return -ENOENT;
}

int pci_vpd_find_ro_info_keyword(const void* data, unsigned int len, const char* kw, unsigned int* size) {
    const u8* buf = (const u8*)data;
    unsigned int ro_len;
    int ro = vpd_find_ro(buf, len, &ro_len);
    if (ro < 0) return ro;
    for (unsigned int i = (unsigned)ro; i + VPD_INFO_FLD_HDR <= (unsigned)ro + ro_len;) {
        unsigned int l = buf[i + 2];
        if (i + VPD_INFO_FLD_HDR + l > (unsigned)ro + ro_len) break;
        if (buf[i] == (u8)kw[0] && buf[i + 1] == (u8)kw[1]) {
            *size = l;
            return (int)(i + VPD_INFO_FLD_HDR);
        }
        i += VPD_INFO_FLD_HDR + l;
    }
    return -ENOENT;
}

int pci_vpd_check_csum(const void* data, unsigned int len) {
    const u8* buf = (const u8*)data;
    unsigned int size;
    int rv = pci_vpd_find_ro_info_keyword(data, len, PCI_VPD_RO_KEYWORD_CHKSUM, &size);
    if (rv == -ENOENT) return 1;   /* no checksum: Linux's "nothing to check" */
    if (rv < 0) return rv;
    if (!size) return -EINVAL;
    u8 sum = 0;
    for (int i = 0; i <= rv; ++i) sum += buf[i];
    return sum ? -EILSEQ : 0;
}

/* ---- firmware ---------------------------------------------------------------------------- */
int request_firmware(const struct firmware** fw, const char* name, struct device* device) {
    static const char* const dirs[] = { "/lib/firmware/", "/System/Firmware/" };
    *fw = NULL;
    for (size_t i = 0; i < ARRAY_SIZE(dirs); ++i) {
        char path[256];
        snprintf(path, sizeof(path), "%s%s", dirs[i], name);
        size_t size = 0;
        void* data = lkpi_api->readFile(path, &size);
        if (!data) continue;
        struct firmware* f = (struct firmware*)kzalloc(sizeof(*f), GFP_KERNEL);
        if (!f) { lkpi_api->free(data); return -ENOMEM; }
        f->data = (const u8*)data;
        f->size = size;
        f->priv = data;
        *fw = f;
        printk(KERN_INFO "%s: firmware %s (%zu bytes)\n", dev_name(device), path, size);
        return 0;
    }
    printk(KERN_WARNING "%s: firmware %s not found\n", dev_name(device), name);
    return -ENOENT;
}

int request_firmware_nowait(struct module* module, bool uevent, const char* name, struct device* device, gfp_t gfp,
                            void* context, void (*cont)(const struct firmware* fw, void* context)) {
    (void)module; (void)uevent; (void)gfp;
    const struct firmware* fw = NULL;
    request_firmware(&fw, name, device);
    cont(fw, context);
    return 0;
}

void release_firmware(const struct firmware* fw) {
    if (!fw) return;
    lkpi_api->free(fw->priv);
    kfree(fw);
}
