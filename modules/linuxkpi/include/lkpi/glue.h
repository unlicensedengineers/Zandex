/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The layer's own glue: how a Linux PCI driver becomes a Zandex .idrv module.
 * Each modules/linux-<name>/glue.c says which devices it takes:
 *
 *     static const IdrvPciMatch matches[] = { { 0x10ec, 0x8139, 0, 0 } };
 *     LKPI_IDRV_MODULE("linux-8139too", "Realtek 8139 (Linux 8139too)", matches);
 *
 * and the Linux source's own module_init() registers its pci_driver.
 */
#ifndef _LKPI_GLUE_H
#define _LKPI_GLUE_H

#include <lkpi/lkpi.h>
#include <idrv/idrv.h>

#define LKPI_MAX_IRQ_HANDLERS 4
struct lkpi_irq_handler {
    irq_handler_t handler;
    irq_handler_t thread_fn;
    void* dev_id;
    const char* name;
};

struct lkpi_pci {
    struct pci_dev pdev;
    IdrvPciDevice id;
    struct pci_driver* driver;
    void __iomem* iomap[PCI_STD_NUM_BARS];
    struct lkpi_irq_handler handlers[LKPI_MAX_IRQ_HANDLERS];
    int irq_disabled;
    int irq_hooked;
    bool claimed;
    u64 interrupts;
};

extern const char* lkpi_module_name;
void lkpi_register_pci(struct lkpi_pci* lp);
void lkpi_unregister_pci(struct lkpi_pci* lp);
bool lkpi_run_napi(void);
bool lkpi_any_rx_pending(void);
int lkpi_idrv_init(const struct IdrvKernelApi* api, const char* name, int (*module_init_fn)(void));
int lkpi_idrv_probe(const struct IdrvKernelApi* api, const struct IdrvPciDevice* device);

extern const struct IdrvKernelApi* idrv_runtime_api;
int lkpi_module_init_fn(void);

#define LKPI_IDRV_MODULE(NAME, DESCRIPTION, MATCHES)                                  \
    static int lkpi_glue_init(const struct IdrvKernelApi* api) {                     \
        return lkpi_idrv_init(api, NAME, lkpi_module_init_fn);                       \
    }                                                                                \
    __declspec(dllexport) const IdrvModule idrv_module = {                           \
        IDRV_MODULE_MAGIC, IDRV_API_VERSION, NAME, "6.12", DESCRIPTION, "GPL-2.0",    \
        MATCHES, sizeof(MATCHES) / sizeof((MATCHES)[0]), 0,                          \
        lkpi_glue_init, lkpi_idrv_probe, NULL, &idrv_runtime_api,                    \
    }

/* A module whose Linux sources use several initcall levels: INITCALLS lists
 * them in order, as lkpi_initcall_subsys, lkpi_initcall_fs,
 * lkpi_module_init_fn and lkpi_initcall_late. */
#define LKPI_IDRV_MODULE_INITCALLS(NAME, DESCRIPTION, MATCHES, ...) \
    static int lkpi_glue_initcalls(void) { \
    int (*const calls[])(void) = { __VA_ARGS__ }; \
    for (unsigned i = 0; i < sizeof(calls) / sizeof(calls[0]); ++i) { \
    int r = calls[i](); \
    if (r) return r; \
    } \
    return 0; \
    } \
    static int lkpi_glue_init(const struct IdrvKernelApi* api) { \
    return lkpi_idrv_init(api, NAME, lkpi_glue_initcalls); \
    } \
    __declspec(dllexport) const IdrvModule idrv_module = { \
    IDRV_MODULE_MAGIC, IDRV_API_VERSION, NAME, "6.12", DESCRIPTION, "GPL-2.0", \
    MATCHES, sizeof(MATCHES) / sizeof((MATCHES)[0]), 0, \
    lkpi_glue_init, lkpi_idrv_probe, NULL, &idrv_runtime_api, \
    }
/* A module of USB drivers (add_linux_module(... USB ...)): no PCI devices;
 * the kernel offers it USB devices once its initcalls have registered its
 * usb_drivers (lkpi_usb_start, run last). */
int lkpi_usb_start(void);
static const IdrvPciMatch lkpi_no_pci[1] = {{0, 0, 0, 0}};
#define LKPI_IDRV_USB_MODULE(NAME, DESCRIPTION, ...) \
    static int lkpi_glue_initcalls(void) { \
    int (*const calls[])(void) = { __VA_ARGS__, lkpi_usb_start }; \
    for (unsigned i = 0; i < sizeof(calls) / sizeof(calls[0]); ++i) { \
    int r = calls[i](); \
    if (r) return r; \
    } \
    return 0; \
    } \
    static int lkpi_glue_init(const struct IdrvKernelApi* api) { \
    return lkpi_idrv_init(api, NAME, lkpi_glue_initcalls); \
    } \
    __declspec(dllexport) const IdrvModule idrv_module = { \
    IDRV_MODULE_MAGIC, IDRV_API_VERSION, NAME, "6.12", DESCRIPTION, "GPL-2.0", \
    lkpi_no_pci, 0, IDRV_MODULE_USB, \
    lkpi_glue_init, NULL, NULL, &idrv_runtime_api, \
    }
int lkpi_initcall_subsys(void);
int lkpi_initcall_fs(void);
int lkpi_initcall_late(void);

#endif
