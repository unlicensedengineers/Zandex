/* SPDX-License-Identifier: GPL-2.0 */
/* Devices, PCI, port and memory I/O, DMA, interrupts and firmware. */
#ifndef _LKPI_DEVICE_H
#define _LKPI_DEVICE_H

#include <lkpi/kernel.h>
#include <linux/pci.h>

/* ---- devices -------------------------------------------------------------- */
struct dev_pm_ops;
struct bus_type;
struct of_device_id;
struct acpi_device_id;
enum probe_type { PROBE_DEFAULT_STRATEGY, PROBE_PREFER_ASYNCHRONOUS, PROBE_FORCE_SYNCHRONOUS };
/* A driver binds to devices of its bus through the layer's driver core
 * (src/driver.c): driver_register and device_add match and probe as Linux's
 * do. PCI functions do not go through it (pci.c probes them itself). */
struct device_driver {
    const char* name;
    const struct bus_type* bus;
    struct module* owner;
    const char* mod_name;
    bool suppress_bind_attrs;
    enum probe_type probe_type;
    const struct of_device_id* of_match_table;
    const struct acpi_device_id* acpi_match_table;
    int (*probe)(struct device* dev);
    void (*sync_state)(struct device* dev);
    int (*remove)(struct device* dev);
    void (*shutdown)(struct device* dev);
    const struct attribute_group** groups;
    const struct attribute_group** dev_groups;
    const struct dev_pm_ops* pm;
};
struct attribute_group;
struct device_type {
    const char* name;
    const struct attribute_group** groups;
    void (*release)(struct device* dev);
    const struct dev_pm_ops* pm;
};
struct class {
    const char* name;
    const struct attribute_group** class_groups;
    const struct attribute_group** dev_groups;
    void (*dev_release)(struct device* dev);
    void (*class_release)(const struct class* class);
    const void* ns_type;
    const void* (*namespace)(const struct device* dev);
    const struct dev_pm_ops* pm;
};
static inline int class_register(const struct class* class) { (void)class; return 0; }
static inline void class_unregister(const struct class* class) { (void)class; }
struct kobj_uevent_env;
struct bus_type {
    const char* name;
    const char* dev_name;
    const struct attribute_group** bus_groups;
    const struct attribute_group** dev_groups;
    const struct attribute_group** drv_groups;
    int (*match)(struct device* dev, const struct device_driver* drv);
    int (*uevent)(const struct device* dev, struct kobj_uevent_env* env);
    int (*probe)(struct device* dev);
    void (*sync_state)(struct device* dev);
    void (*remove)(struct device* dev);
    void (*shutdown)(struct device* dev);
    const struct dev_pm_ops* pm;
};
static inline int bus_register(const struct bus_type* bus) { (void)bus; return 0; }
static inline void bus_unregister(const struct bus_type* bus) { (void)bus; }
int driver_register(struct device_driver* drv);
void driver_unregister(struct device_driver* drv);
struct dev_pm_ops {
    int (*suspend)(struct device* dev);
    int (*resume)(struct device* dev);
    int (*freeze)(struct device* dev);
    int (*thaw)(struct device* dev);
    int (*poweroff)(struct device* dev);
    int (*restore)(struct device* dev);
    int (*runtime_suspend)(struct device* dev);
    int (*runtime_resume)(struct device* dev);
    int (*runtime_idle)(struct device* dev);
};
#define SIMPLE_DEV_PM_OPS(name, suspend_fn, resume_fn) \
    const struct dev_pm_ops __maybe_unused name = { .suspend = suspend_fn, .resume = resume_fn }
#define DEFINE_SIMPLE_DEV_PM_OPS SIMPLE_DEV_PM_OPS
#define pm_sleep_ptr(p) (p)
#define pm_ptr(p) (p)
#define SET_SYSTEM_SLEEP_PM_OPS(s, r) .suspend = s, .resume = r,
#define SET_RUNTIME_PM_OPS(s, r, i)
#define pm_runtime_get_sync(d) 0
#define pm_runtime_put(d) 0
#define pm_runtime_put_sync(d) 0
#define pm_runtime_enable(d) do { } while (0)
#define pm_runtime_disable(d) do { } while (0)
#define pm_runtime_allow(d) do { } while (0)
#define pm_runtime_forbid(d) do { } while (0)
#define pm_runtime_put_noidle(d) do { } while (0)
#define pm_runtime_get_noresume(d) do { } while (0)
#define pm_runtime_active(d) true
#define pm_runtime_resume(d) 0
#define pm_runtime_mark_last_busy(d) do { } while (0)
#define device_set_wakeup_enable(d, e) 0
#define device_set_wakeup_capable(d, e) do { } while (0)
#define device_can_wakeup(d) false
#define device_may_wakeup(d) false
#define device_init_wakeup(d, e) 0
#define device_wakeup_enable(d) 0
#define device_wakeup_disable(d) 0
struct kobject { const char* name; struct kobject* parent; };
/* Firmware nodes exist as types only: no device has one (of_node, fwnode
 * stay NULL), so the code that would walk them never runs. */
struct fwnode_handle { const void* ops; u8 flags; };
#define FWNODE_FLAG_NEEDS_CHILD_BOUND_ON_ADD (1 << 3)
#define fwnode_set_flag(fw, f) ((fw)->flags |= (f))
struct device_node { const char* name; const char* full_name; struct fwnode_handle fwnode; };
struct device {
    struct device* parent;
    struct kobject kobj;
    const char* init_name;
    char name[32];
    const struct device_type* type;
    const struct bus_type* bus;
    struct device_driver* driver;
    void* platform_data;
    void* driver_data;
    u64* dma_mask;
    u64 coherent_dma_mask;
    u64 bus_dma_limit;
    struct class* class;
    void (*release)(struct device* dev);
    int numa_node;
    bool lkpi_is_pci;
    /* References once device_initialize ran (0: a device nobody counts, such
     * as a PCI function); the last put_device calls the release function. */
    int lkpi_refs;
    const struct attribute_group** groups;
    struct device_node* of_node;
    struct fwnode_handle* fwnode;
    bool lkpi_added;   /* in the driver core's list (device_add) */
};
static inline void* dev_get_drvdata(const struct device* dev) { return dev->driver_data; }
static inline void dev_set_drvdata(struct device* dev, void* data) { dev->driver_data = data; }
const char* dev_name(const struct device* dev);
int dev_set_name(struct device* dev, const char* fmt, ...);
#define dev_driver_string(d) "lkpi"
struct device* get_device(struct device* dev);
void put_device(struct device* dev);
void device_initialize(struct device* dev);
int device_add(struct device* dev);
void device_del(struct device* dev);
static inline int device_register(struct device* dev) { device_initialize(dev); return device_add(dev); }
static inline void device_unregister(struct device* dev) { device_del(dev); put_device(dev); }
static inline int device_rename(struct device* dev, const char* name) { return dev_set_name(dev, "%s", name); }
static inline bool device_is_registered(struct device* dev) { (void)dev; return true; }
int device_attach(struct device* dev);
struct device* bus_find_device_by_name(const struct bus_type* bus, struct device* start, const char* name);
int bus_for_each_dev(const struct bus_type* bus, struct device* start, void* data, int (*fn)(struct device*, void*));
int bus_for_each_drv(const struct bus_type* bus, struct device_driver* start, void* data,
                     int (*fn)(struct device_driver*, void*));
static inline void device_enable_async_suspend(struct device* dev) { (void)dev; }

static inline void dev_set_uevent_suppress(struct device* dev, int val) { (void)dev; (void)val; }
static inline int kobject_uevent(struct kobject* kobj, int action) { (void)kobj; (void)action; return 0; }
extern const struct kobj_ns_type_operations net_ns_type_operations;
struct kobj_ns_type_operations { int type; };

/* Platform devices: a device with a name and nothing behind it. */
struct resource;
struct platform_device {
    const char* name;
    int id;
    struct device dev;
};
#define to_platform_device(d) container_of((d), struct platform_device, dev)
struct platform_device* platform_device_register_simple(const char* name, int id, const struct resource* res,
                                                        unsigned int num);
struct platform_device* platform_device_alloc(const char* name, int id);
int platform_device_add(struct platform_device* pdev);
void platform_device_put(struct platform_device* pdev);
void platform_device_unregister(struct platform_device* pdev);
#define platform_device_del(p) ((void)(p))
#define platform_get_drvdata(p) dev_get_drvdata(&(p)->dev)
#define platform_set_drvdata(p, d) dev_set_drvdata(&(p)->dev, d)
struct platform_driver {
    int (*probe)(struct platform_device*);
    int (*remove)(struct platform_device*);
    void (*remove_new)(struct platform_device*);
    struct device_driver driver;
};
static inline int platform_driver_register(struct platform_driver* d) { (void)d; return 0; }
static inline void platform_driver_unregister(struct platform_driver* d) { (void)d; }

/* sysfs attributes: kept as data, never shown (there is no sysfs for them). */
struct attribute { const char* name; umode_t mode; };
struct bin_attribute;
struct attribute_group {
    const char* name;
    umode_t (*is_visible)(struct kobject* kobj, struct attribute* attr, int n);
    struct attribute** attrs;
    struct bin_attribute** bin_attrs;
};
struct device_attribute {
    struct attribute attr;
    ssize_t (*show)(struct device* dev, struct device_attribute* attr, char* buf);
    ssize_t (*store)(struct device* dev, struct device_attribute* attr, const char* buf, size_t count);
};
struct dev_ext_attribute { struct device_attribute attr; void* var; };
#define __ATTR(_name, _mode, _show, _store)     { .attr = { .name = __stringify(_name), .mode = (_mode) }, .show = (_show), .store = (_store) }
#define __ATTR_RO(_name) __ATTR(_name, 0444, _name##_show, NULL)
#define __ATTR_WO(_name) __ATTR(_name, 0200, NULL, _name##_store)
#define __ATTR_RW(_name) __ATTR(_name, 0644, _name##_show, _name##_store)
#define DEVICE_ATTR(_name, _mode, _show, _store) struct device_attribute dev_attr_##_name = __ATTR(_name, _mode, _show, _store)
#define DEVICE_ATTR_RO(_name) struct device_attribute dev_attr_##_name = __ATTR_RO(_name)
#define DEVICE_ATTR_WO(_name) struct device_attribute dev_attr_##_name = __ATTR_WO(_name)
#define DEVICE_ATTR_RW(_name) struct device_attribute dev_attr_##_name = __ATTR_RW(_name)
#define ATTRIBUTE_GROUPS(_name) \
    static const struct attribute_group _name##_group = { .attrs = _name##_attrs }; \
    static const struct attribute_group* _name##_groups[] = { &_name##_group, NULL }
#define sysfs_emit(buf, fmt, ...) sprintf(buf, fmt, ##__VA_ARGS__)
static inline int sysfs_create_group(struct kobject* k, const struct attribute_group* g) { (void)k; (void)g; return 0; }
static inline void sysfs_remove_group(struct kobject* k, const struct attribute_group* g) { (void)k; (void)g; }
static inline int sysfs_create_link(struct kobject* k, struct kobject* t, const char* n) { (void)k; (void)t; (void)n; return 0; }
static inline void sysfs_remove_link(struct kobject* k, const char* n) { (void)k; (void)n; }
#define sysfs_create_link_nowarn sysfs_create_link
#define sysfs_create_file(k, a) 0
#define sysfs_remove_file(k, a) do { } while (0)
static inline const char* kobject_name(const struct kobject* k) { return k->name; }
/* firmware nodes (device tree, ACPI): none */
struct fwnode_handle;
#define is_acpi_node(fw) false
#define is_of_node(fw) false
#define fwnode_handle_put(fw) do { (void)(fw); } while (0)
#define fwnode_handle_get(fw) (fw)
#define fwnode_property_read_string(fw, name, s) (-EINVAL)
#define fwnode_property_read_u32(fw, name, v) (-EINVAL)
#define fwnode_property_present(fw, name) false
#define fwnode_property_read_bool(fw, name) false
#define fwnode_property_read_u32_array(fw, name, v, n) (-EINVAL)
#define fwnode_get_named_child_node(fw, name) ((struct fwnode_handle*)NULL)
#define fwnode_find_reference(fw, name, i) ((struct fwnode_handle*)ERR_PTR(-ENOENT))
#define bus_find_device_by_fwnode(bus, fw) ((struct device*)NULL)
#define class_find_device_by_name(cls, name) ((struct device*)NULL)
#define for_each_available_child_of_node_scoped(parent, child) for (struct device_node* child = NULL; child; )
/* device links (supplier/consumer ordering): not kept */
#define DL_FLAG_STATELESS (1 << 0)
#define DL_FLAG_AUTOREMOVE_CONSUMER (1 << 1)
#define DL_FLAG_PM_RUNTIME (1 << 2)
struct device_link;
#define device_link_add(consumer, supplier, flags) ((struct device_link*)NULL)
#define device_link_del(link) do { (void)(link); } while (0)
/* managed resources (devres): drivers that use them free them by hand here
 * only when the layer frees the device; plain allocations meanwhile */
static inline void* devres_alloc(void (*release)(struct device*, void*), size_t size, gfp_t gfp) {
    (void)release; return kzalloc(size, gfp);
}
#define devres_alloc_node(release, size, gfp, nid) devres_alloc(release, size, gfp)
static inline void devres_add(struct device* dev, void* res) { (void)dev; (void)res; }
static inline void devres_free(void* res) { kfree(res); }
/* no list of a device's resources is kept, so none is ever found */
#define devres_find(dev, release, match, data) ((void*)NULL)
#define devres_release(dev, release, match, data) (-ENOENT)
static inline int device_create_file(struct device* d, const struct device_attribute* a) { (void)d; (void)a; return 0; }
static inline void device_remove_file(struct device* d, const struct device_attribute* a) { (void)d; (void)a; }
#define dev_of_node(d) NULL
#define dev_fwnode(d) NULL
#define device_property_read_u32(d, n, v) (-EINVAL)
#define device_property_present(d, n) false
#define device_get_mac_address(d, a) (-ENOENT)
#define device_set_node(d, n) do { } while (0)
#define dev_printk(level, dev, fmt, ...) printk(level "%s: " fmt, dev_name(dev), ##__VA_ARGS__)
#define dev_emerg(dev, fmt, ...) dev_printk(KERN_EMERG, dev, fmt, ##__VA_ARGS__)
#define dev_crit(dev, fmt, ...) dev_printk(KERN_CRIT, dev, fmt, ##__VA_ARGS__)
#define dev_alert(dev, fmt, ...) dev_printk(KERN_ALERT, dev, fmt, ##__VA_ARGS__)
#define dev_err(dev, fmt, ...) dev_printk(KERN_ERR, dev, fmt, ##__VA_ARGS__)
#define dev_warn(dev, fmt, ...) dev_printk(KERN_WARNING, dev, fmt, ##__VA_ARGS__)
#define dev_notice(dev, fmt, ...) dev_printk(KERN_NOTICE, dev, fmt, ##__VA_ARGS__)
#define dev_info(dev, fmt, ...) dev_printk(KERN_INFO, dev, fmt, ##__VA_ARGS__)
#define dev_dbg(dev, fmt, ...) ({ if (0) dev_printk(KERN_DEBUG, dev, fmt, ##__VA_ARGS__); })
#define dev_vdbg dev_dbg
#define dev_err_once dev_err
#define dev_warn_once dev_warn
#define dev_info_once dev_info
#define dev_dbg_once dev_dbg
#define dev_err_ratelimited dev_err
#define dev_warn_ratelimited dev_warn
#define dev_info_ratelimited dev_info
#define dev_dbg_ratelimited dev_dbg
#define dev_WARN(dev, fmt, ...) WARN(1, fmt, ##__VA_ARGS__)
#define dev_WARN_ONCE(dev, c, fmt, ...) WARN(c, fmt, ##__VA_ARGS__)
#define dev_err_probe(dev, err, fmt, ...) ({ dev_err(dev, fmt, ##__VA_ARGS__); (err); })
#define dev_warn_probe(dev, err, fmt, ...) ({ dev_warn(dev, fmt, ##__VA_ARGS__); (err); })

/* ---- port and memory I/O ---------------------------------------------------- */
/* An iomap cookie below this is an I/O port (as Linux's lib/iomap.c). */
#define LKPI_PIO_LIMIT 0x10000UL
static inline u8 inb(unsigned long port) { u8 v; __asm__ volatile("inb %w1, %0" : "=a"(v) : "Nd"((u16)port)); return v; }
static inline u16 inw(unsigned long port) { u16 v; __asm__ volatile("inw %w1, %0" : "=a"(v) : "Nd"((u16)port)); return v; }
static inline u32 inl(unsigned long port) { u32 v; __asm__ volatile("inl %w1, %0" : "=a"(v) : "Nd"((u16)port)); return v; }
static inline void outb(u8 v, unsigned long port) { __asm__ volatile("outb %0, %w1" : : "a"(v), "Nd"((u16)port)); }
static inline void outw(u16 v, unsigned long port) { __asm__ volatile("outw %0, %w1" : : "a"(v), "Nd"((u16)port)); }
static inline void outl(u32 v, unsigned long port) { __asm__ volatile("outl %0, %w1" : : "a"(v), "Nd"((u16)port)); }
/* String port I/O (ne2k-pci moves its frames through a data port). */
static inline void insb(unsigned long port, void* buf, unsigned long n) { __asm__ volatile("rep insb" : "+D"(buf), "+c"(n) : "d"((u16)port) : "memory"); }
static inline void insw(unsigned long port, void* buf, unsigned long n) { __asm__ volatile("rep insw" : "+D"(buf), "+c"(n) : "d"((u16)port) : "memory"); }
static inline void insl(unsigned long port, void* buf, unsigned long n) { __asm__ volatile("rep insl" : "+D"(buf), "+c"(n) : "d"((u16)port) : "memory"); }
static inline void outsb(unsigned long port, const void* buf, unsigned long n) { __asm__ volatile("rep outsb" : "+S"(buf), "+c"(n) : "d"((u16)port) : "memory"); }
static inline void outsw(unsigned long port, const void* buf, unsigned long n) { __asm__ volatile("rep outsw" : "+S"(buf), "+c"(n) : "d"((u16)port) : "memory"); }
static inline void outsl(unsigned long port, const void* buf, unsigned long n) { __asm__ volatile("rep outsl" : "+S"(buf), "+c"(n) : "d"((u16)port) : "memory"); }
#define inb_p inb
#define inw_p inw
#define inl_p inl
#define outb_p outb
#define outw_p outw
#define outl_p outl
static inline u8 readb(const volatile void* a) { return *(const volatile u8*)a; }
static inline u16 readw(const volatile void* a) { return *(const volatile u16*)a; }
static inline u32 readl(const volatile void* a) { return *(const volatile u32*)a; }
static inline u64 readq(const volatile void* a) { return *(const volatile u64*)a; }
#define readq readq
static inline void writeb(u8 v, volatile void* a) { *(volatile u8*)a = v; }
static inline void writew(u16 v, volatile void* a) { *(volatile u16*)a = v; }
static inline void writel(u32 v, volatile void* a) { *(volatile u32*)a = v; }
static inline void writeq(u64 v, volatile void* a) { *(volatile u64*)a = v; }
#define writeq writeq   /* so drivers' "#ifndef writeq" fallbacks stay out */
#define readb_relaxed readb
#define readw_relaxed readw
#define readl_relaxed readl
#define readq_relaxed readq
#define writeb_relaxed writeb
#define writew_relaxed writew
#define writel_relaxed writel
#define writeq_relaxed writeq
#define __raw_readl readl
#define __raw_writel writel
#define __raw_readw readw
#define __raw_writew writew
#define __raw_readb readb
#define __raw_writeb writeb
#define lo_hi_readq readq
#define lo_hi_writeq writeq
#define hi_lo_readq readq
#define hi_lo_writeq writeq
#define mmiowb() do { } while (0)
#define __lkpi_io(addr, pio, mmio) (((unsigned long)(addr) < LKPI_PIO_LIMIT) ? (pio) : (mmio))
static inline unsigned int ioread8(const void __iomem* a) { return __lkpi_io(a, inb((unsigned long)a), readb(a)); }
static inline unsigned int ioread16(const void __iomem* a) { return __lkpi_io(a, inw((unsigned long)a), readw(a)); }
static inline unsigned int ioread32(const void __iomem* a) { return __lkpi_io(a, inl((unsigned long)a), readl(a)); }
static inline u64 ioread64(const void __iomem* a) { return readq(a); }
static inline void iowrite8(u8 v, void __iomem* a) { if ((unsigned long)a < LKPI_PIO_LIMIT) outb(v, (unsigned long)a); else writeb(v, a); }
static inline void iowrite16(u16 v, void __iomem* a) { if ((unsigned long)a < LKPI_PIO_LIMIT) outw(v, (unsigned long)a); else writew(v, a); }
static inline void iowrite32(u32 v, void __iomem* a) { if ((unsigned long)a < LKPI_PIO_LIMIT) outl(v, (unsigned long)a); else writel(v, a); }
static inline void iowrite64(u64 v, void __iomem* a) { writeq(v, a); }
#define ioread16be(a) swab16(ioread16(a))
#define ioread32be(a) swab32(ioread32(a))
#define iowrite16be(v, a) iowrite16(swab16(v), a)
#define iowrite32be(v, a) iowrite32(swab32(v), a)
static inline void memcpy_fromio(void* dst, const volatile void __iomem* src, size_t n) {
    for (size_t i = 0; i < n; ++i) ((u8*)dst)[i] = ((const volatile u8*)src)[i];
}
static inline void memcpy_toio(volatile void __iomem* dst, const void* src, size_t n) {
    for (size_t i = 0; i < n; ++i) ((volatile u8*)dst)[i] = ((const u8*)src)[i];
}
static inline void memset_io(volatile void __iomem* dst, int c, size_t n) {
    for (size_t i = 0; i < n; ++i) ((volatile u8*)dst)[i] = (u8)c;
}
static inline void ioread32_rep(const void __iomem* a, void* buf, unsigned long n) { u32* b = (u32*)buf; while (n--) *b++ = ioread32(a); }
static inline void iowrite32_rep(void __iomem* a, const void* buf, unsigned long n) { const u32* b = (const u32*)buf; while (n--) iowrite32(*b++, a); }
static inline void ioread16_rep(const void __iomem* a, void* buf, unsigned long n) { u16* b = (u16*)buf; while (n--) *b++ = ioread16(a); }
static inline void iowrite16_rep(void __iomem* a, const void* buf, unsigned long n) { const u16* b = (const u16*)buf; while (n--) iowrite16(*b++, a); }
static inline void ioread8_rep(const void __iomem* a, void* buf, unsigned long n) { u8* b = (u8*)buf; while (n--) *b++ = ioread8(a); }
static inline void iowrite8_rep(void __iomem* a, const void* buf, unsigned long n) { const u8* b = (const u8*)buf; while (n--) iowrite8(*b++, a); }
void __iomem* ioremap(phys_addr_t addr, size_t size);
#define ioremap_nocache ioremap
#define ioremap_uc ioremap
#define ioremap_wc ioremap
#define ioremap_cache ioremap
#define devm_ioremap(dev, a, s) ioremap(a, s)
static inline void iounmap(volatile void __iomem* a) { (void)a; }
void __iomem* ioport_map(unsigned long port, unsigned int nr);
static inline void ioport_unmap(void __iomem* a) { (void)a; }
/* Nothing else claims I/O or memory ranges here: a request always succeeds. */
#define request_region(start, n, name) ((struct resource*)1)
#define release_region(start, n) do { } while (0)
#define request_mem_region(start, n, name) ((struct resource*)1)
#define release_mem_region(start, n) do { } while (0)
unsigned long lkpi_virt_to_phys(const volatile void* p);
#define virt_to_phys(p) ((phys_addr_t)lkpi_virt_to_phys(p))
#define __pa(p) virt_to_phys((void*)(p))
/* Low physical memory is identity-mapped in every address space. */
#define phys_to_virt(p) ((void*)(unsigned long)(p))
#define __va(p) phys_to_virt(p)

/* ---- PCI ------------------------------------------------------------------------ */
#define PCI_ANY_ID (~0U)
#define PCI_NUM_RESOURCES 7
#define PCI_STD_NUM_BARS 6
#define DEVICE_COUNT_RESOURCE PCI_NUM_RESOURCES
#define IORESOURCE_IO 0x00000100
#define IORESOURCE_MEM 0x00000200
#define IORESOURCE_PREFETCH 0x00002000
#define IORESOURCE_MEM_64 0x00100000
#define IORESOURCE_UNSET 0x20000000
#define IORESOURCE_TYPE_BITS 0x00001f00
struct resource {
    resource_size_t start;
    resource_size_t end;
    const char* name;
    unsigned long flags;
};
static inline resource_size_t resource_size(const struct resource* r) { return r->end - r->start + 1; }
#define resource_type(r) ((r)->flags & IORESOURCE_TYPE_BITS)
/* MDIO (phylib) device ids: the PHY id and its significant bits. */
struct mdio_device_id { __u32 phy_id; __u32 phy_id_mask; };
#define MDIO_NAME_SIZE 32
#define MDIO_MODULE_PREFIX "mdio:"
#define pm_wakeup_event(dev, msec) do { (void)(dev); } while (0)
#define pm_wakeup_dev_event(dev, msec, hard) do { (void)(dev); } while (0)
#define pm_system_wakeup() do { } while (0)
struct pci_device_id {
    u32 vendor, device;
    u32 subvendor, subdevice;
    u32 class, class_mask;
    unsigned long driver_data;
    u32 override_only;
};
#define PCI_DEVICE(vend, dev) .vendor = (vend), .device = (dev), .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID
#define PCI_VDEVICE(vend, dev) .vendor = PCI_VENDOR_ID_##vend, .device = (dev), .subvendor = PCI_ANY_ID, \
    .subdevice = PCI_ANY_ID, 0, 0
#define PCI_DEVICE_SUB(vend, dev, subvend, subdev) .vendor = (vend), .device = (dev), .subvendor = (subvend), .subdevice = (subdev)
#define PCI_DEVICE_CLASS(dev_class, dev_class_mask) .class = (dev_class), .class_mask = (dev_class_mask), \
    .vendor = PCI_ANY_ID, .device = PCI_ANY_ID, .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID
#define PCI_DEVICE_DATA(vend, dev, data) .vendor = PCI_VENDOR_ID_##vend, .device = PCI_DEVICE_ID_##vend##_##dev, \
    .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID, 0, 0, .driver_data = (unsigned long)(data)
#define PCI_VENDOR_ID_REALTEK 0x10ec
#define PCI_DEVICE_ID_TTTECH_MC322 0x000a
#define PCI_VENDOR_ID_INTEL 0x8086
#define PCI_VENDOR_ID_AMD 0x1022
#define PCI_VENDOR_ID_BROADCOM 0x14e4
#define PCI_VENDOR_ID_ATHEROS 0x168c
#define PCI_VENDOR_ID_MEDIATEK 0x14c3
#define PCI_VENDOR_ID_QCOM 0x17cb
#define PCI_VENDOR_ID_DLINK 0x1186
#define PCI_VENDOR_ID_ACCTON 0x1113
#define PCI_VENDOR_ID_SMC 0x10b8
#define PCI_VENDOR_ID_SMC2 0x1113
#define PCI_VENDOR_ID_TTTECH 0x0357
#define PCI_VENDOR_ID_LINKSYS 0x1737
#define PCI_VENDOR_ID_REDHAT_QUMRANET 0x1af4
#define PCI_DEVICE_ID_REALTEK_8139 0x8139
#define PCI_DEVICE_ID_REALTEK_8129 0x8129
#define PCI_CLASS_NETWORK_ETHERNET 0x0200
#define PCI_CLASS_NETWORK_OTHER 0x0280
#define PCIE_LINK_STATE_L0S 1
#define PCIE_LINK_STATE_L1 2
#define PCIE_LINK_STATE_CLKPM 4
#define PCI_D0 0
#define PCI_D1 1
#define PCI_D2 2
#define PCI_D3hot 3
#define PCI_D3cold 4
#define PCI_UNKNOWN 5
typedef int pci_power_t;
typedef unsigned int pci_channel_state_t;
typedef unsigned int pci_ers_result_t;
#define PCI_ERS_RESULT_NONE 1
#define PCI_ERS_RESULT_CAN_RECOVER 2
#define PCI_ERS_RESULT_NEED_RESET 3
#define PCI_ERS_RESULT_DISCONNECT 4
#define PCI_ERS_RESULT_RECOVERED 5
#define pci_channel_io_normal 1
#define pci_channel_io_frozen 2
#define pci_channel_io_perm_failure 3
#define PCI_IRQ_INTX (1 << 0)
#define PCI_IRQ_LEGACY PCI_IRQ_INTX
#define PCI_IRQ_MSI (1 << 1)
#define PCI_IRQ_MSIX (1 << 2)
#define PCI_IRQ_ALL_TYPES (PCI_IRQ_INTX | PCI_IRQ_MSI | PCI_IRQ_MSIX)
#define PCI_IRQ_AFFINITY (1 << 3)
/* Each device has a bus of its own whose list holds only itself: a driver
 * that counts its sibling functions sees one. */
struct pci_bus { unsigned char number; struct pci_dev* self; struct pci_bus* parent; struct list_head devices; struct resource busn_res; };
#define pcie_print_link_status(dev) do { (void)(dev); } while (0)
struct pci_dev {
    struct device dev;
    unsigned int dev_flags;   /* PCI_DEV_FLAGS_*: quirks a driver notes */
    unsigned int error_state; /* pci_channel_io_*; normal from probe */
    struct pci_bus* bus;
    struct pci_bus* subordinate;   /* a bridge's bus below; never set (no bridges are seen) */
    struct pci_bus lkpi_bus;
    struct list_head bus_list;
    unsigned int is_virtfn : 1;
    unsigned int devfn;
    unsigned short vendor, device;
    unsigned short subsystem_vendor, subsystem_device;
    unsigned int class;
    u8 revision;
    u8 hdr_type;
    u8 pin;
    u8 pcie_cap;
    u8 msi_cap;
    u8 msix_cap;
    u8 pm_cap;
    u64 dma_mask;
    unsigned int irq;
    struct resource resource[DEVICE_COUNT_RESOURCE];
    unsigned int msi_enabled : 1;
    unsigned int msix_enabled : 1;
    unsigned int is_busmaster : 1;
    unsigned int no_msi : 1;
    unsigned int current_state_d0 : 1;
    pci_power_t current_state;
    int cfg_size;
    unsigned int d3hot_delay;   /* ms after D3hot -> D0; drivers may shorten it */
    const void* lkpi_dev;   /* the kernel's IdrvPciDevice */
    int lkpi_irq_mode;      /* IDRV_IRQ_* once hooked */
};
#define to_pci_dev(d) container_of(d, struct pci_dev, dev)
#define dev_is_pci(d) ((d)->lkpi_is_pci)
struct pci_error_handlers {
    pci_ers_result_t (*error_detected)(struct pci_dev* dev, pci_channel_state_t error);
    pci_ers_result_t (*mmio_enabled)(struct pci_dev* dev);
    pci_ers_result_t (*slot_reset)(struct pci_dev* dev);
    void (*reset_prepare)(struct pci_dev* dev);
    void (*reset_done)(struct pci_dev* dev);
    void (*resume)(struct pci_dev* dev);
};
struct pci_driver {
    const char* name;
    const struct pci_device_id* id_table;
    int (*probe)(struct pci_dev* dev, const struct pci_device_id* id);
    void (*remove)(struct pci_dev* dev);
    int (*suspend)(struct pci_dev* dev, int state);
    int (*resume)(struct pci_dev* dev);
    void (*shutdown)(struct pci_dev* dev);
    int (*sriov_configure)(struct pci_dev* dev, int num_vfs);   /* never called: no SR-IOV */
    const struct pci_error_handlers* err_handler;
    struct device_driver driver;
};
int pci_register_driver(struct pci_driver* drv);
#define __pci_register_driver(d, o, n) pci_register_driver(d)
void pci_unregister_driver(struct pci_driver* drv);
/* Linux's module_driver (linux/device/driver.h). */
#define module_driver(__driver, __register, __unregister, ...) \
    static int __init __driver##_init(void) { return __register(&(__driver), ##__VA_ARGS__); } \
    module_init(__driver##_init); \
    static void __exit __driver##_exit(void) { __unregister(&(__driver), ##__VA_ARGS__); } \
    module_exit(__driver##_exit);
#define module_pci_driver(drv) \
    static int __init drv##_init(void) { return pci_register_driver(&(drv)); } module_init(drv##_init)
static inline void* pci_get_drvdata(struct pci_dev* p) { return dev_get_drvdata(&p->dev); }
static inline void pci_set_drvdata(struct pci_dev* p, void* data) { dev_set_drvdata(&p->dev, data); }
static inline const char* pci_name(const struct pci_dev* p) { return dev_name(&p->dev); }
int pci_read_config_byte(const struct pci_dev* dev, int where, u8* val);
int pci_read_config_word(const struct pci_dev* dev, int where, u16* val);
int pci_read_config_dword(const struct pci_dev* dev, int where, u32* val);
int pci_write_config_byte(const struct pci_dev* dev, int where, u8 val);
int pci_write_config_word(const struct pci_dev* dev, int where, u16 val);
int pci_write_config_dword(const struct pci_dev* dev, int where, u32 val);
int pci_enable_device(struct pci_dev* dev);
#define pci_enable_device_mem pci_enable_device
#define pci_is_enabled(d) true   /* a probed device was enabled */
#define pcim_enable_device pci_enable_device
void pci_disable_device(struct pci_dev* dev);
void pci_set_master(struct pci_dev* dev);
void pci_clear_master(struct pci_dev* dev);
#define pci_try_set_mwi(d) 0
#define pci_set_mwi(d) 0
#define pci_clear_mwi(d) do { } while (0)
int pci_request_regions(struct pci_dev* dev, const char* name);
#define pci_request_selected_regions(d, b, n) 0
#define pci_release_selected_regions(d, b) do { } while (0)
#define pci_request_region(d, b, n) 0
#define pci_request_mem_regions(d, n) 0
#define pci_release_mem_regions(d) do { } while (0)
#define PCI_DEV_FLAGS_MSI_INTX_DISABLE_BUG (1 << 0)
#define pci_release_region(d, b) do { } while (0)
#define pcim_request_all_regions(d, n) 0
#define pcim_iomap_regions(d, m, n) 0
#define pci_select_bars(d, f) 0x3f
void pci_release_regions(struct pci_dev* dev);
void __iomem* pci_iomap(struct pci_dev* dev, int bar, unsigned long maxlen);
#define pci_iomap_range(d, b, o, l) ((void __iomem*)((u8 __iomem*)pci_iomap(d, b, 0) + (o)))
#define pci_ioremap_bar(d, b) pci_iomap(d, b, 0)
#define pcim_iomap(d, b, l) pci_iomap(d, b, l)
void __iomem* const* pcim_iomap_table(struct pci_dev* dev);
static inline void pci_iounmap(struct pci_dev* dev, void __iomem* p) { (void)dev; (void)p; }
#define pci_resource_start(dev, bar) ((dev)->resource[(bar)].start)
#define pci_resource_end(dev, bar) ((dev)->resource[(bar)].end)
#define pci_resource_flags(dev, bar) ((dev)->resource[(bar)].flags)
#define pci_resource_len(dev, bar) ((dev)->resource[(bar)].end ? resource_size(&(dev)->resource[(bar)]) : 0)
int pci_enable_msi(struct pci_dev* dev);
void pci_disable_msi(struct pci_dev* dev);
int pci_alloc_irq_vectors(struct pci_dev* dev, unsigned int min, unsigned int max, unsigned int flags);
void pci_free_irq_vectors(struct pci_dev* dev);
int pci_irq_vector(struct pci_dev* dev, unsigned int nr);
/* MSI-X by the old interface: the layer gives one vector (MSI), so asking for
 * a range fails and drivers fall back to MSI or INTx, as on a board without it. */
struct msix_entry { u32 vector; u16 entry; };
static inline int pci_enable_msix_range(struct pci_dev* dev, struct msix_entry* entries, int minvec, int maxvec) {
    (void)dev; (void)entries; (void)minvec; (void)maxvec; return -ENOSPC;
}
#define pci_enable_msix_exact(d, e, n) pci_enable_msix_range(d, e, n, n)
#define pci_disable_msix(d) do { } while (0)
/* PCI error recovery: the channel is always normal (error_state, pci_channel_io_*) */
#define pci_dev_msi_enabled(d) ((d)->msi_enabled || (d)->msix_enabled)
#define pci_intx(d, e) do { } while (0)
int pci_find_capability(struct pci_dev* dev, int cap);
#define pci_find_ext_capability(d, c) 0
#define pci_is_pcie(d) ((d)->pcie_cap != 0)
#define pci_pcie_cap(d) ((d)->pcie_cap)
int pcie_capability_read_word(struct pci_dev* dev, int pos, u16* val);
int pcie_capability_write_word(struct pci_dev* dev, int pos, u16 val);
int pcie_capability_clear_and_set_word(struct pci_dev* dev, int pos, u16 clear, u16 set);
#define pcie_capability_set_word(d, p, s) pcie_capability_clear_and_set_word(d, p, 0, s)
#define pcie_capability_clear_word(d, p, c) pcie_capability_clear_and_set_word(d, p, c, 0)
int pcie_capability_read_dword(struct pci_dev* dev, int pos, u32* val);
#define pci_disable_link_state(d, s) 0
#define pci_disable_link_state_locked(d, s) 0
#define pci_enable_link_state(d, s) 0
#define pcie_aspm_enabled(d) false
#define pcie_set_readrq(d, r) 0
#define pcie_get_readrq(d) 512
#define pcie_flr(d) 0
#define pci_reset_function(d) 0
#define pci_set_power_state(d, s) 0
#define pci_choose_state(d, s) PCI_D3hot
#define pci_save_state(d) 0
#define pci_restore_state(d) do { } while (0)
#define pci_enable_wake(d, s, e) 0
#define pci_wake_from_d3(d, e) 0
#define pci_pme_active(d, e) do { } while (0)
#define pci_pme_capable(d, s) false
#define pci_prepare_to_sleep(d) 0
#define pci_back_from_sleep(d) 0
#define pci_device_is_present(d) true
#define pci_dev_run_wake(d) false
#define pci_set_dma_mask(d, m) dma_set_mask(&(d)->dev, m)
#define pci_set_consistent_dma_mask(d, m) dma_set_coherent_mask(&(d)->dev, m)
#define pci_domain_nr(b) 0
#define pci_dev_put(d) do { } while (0)
#define pci_dev_get(d) (d)
#define pci_get_device(v, d, f) ((struct pci_dev*)NULL)
/* Other devices are not looked at (tulip asks for old buggy host bridges). */
#define pci_dev_present(ids) 0
#define pci_channel_offline(d) false
/* PCI-X: the maximum memory read byte count is left as the firmware set it. */
#define pcix_get_mmrbc(d) 512
#define pcix_set_mmrbc(d, v) 0
#define page_to_phys(p) virt_to_phys(page_address(p))
#define pci_get_slot(b, d) ((struct pci_dev*)NULL)
#define pci_get_domain_bus_and_slot(d, b, s) ((struct pci_dev*)NULL)
#define pci_upstream_bridge(d) ((struct pci_dev*)NULL)
#define pci_is_root_bus(b) true
#define pci_ignore_hotplug(d) do { } while (0)
#define pci_dev_id(d) ((u16)((d)->bus->number << 8 | (d)->devfn))
#define pcim_pin_device(d) do { } while (0)
/* Vital Product Data (drivers/pci/vpd.c): read through the VPD capability */
#define PCI_VPD_RO_KEYWORD_PARTNO "PN"
#define PCI_VPD_RO_KEYWORD_SERIALNO "SN"
#define PCI_VPD_RO_KEYWORD_MFR_ID "MN"
#define PCI_VPD_RO_KEYWORD_VENDOR0 "V0"
#define PCI_VPD_RO_KEYWORD_CHKSUM "RV"
void* pci_vpd_alloc(struct pci_dev* dev, unsigned int* size);
ssize_t pci_read_vpd_any(struct pci_dev* dev, loff_t pos, size_t count, void* buf);
ssize_t pci_write_vpd_any(struct pci_dev* dev, loff_t pos, size_t count, const void* buf);
#define pci_read_vpd pci_read_vpd_any
#define PCI_STATUS_ERROR_BITS (PCI_STATUS_DETECTED_PARITY | PCI_STATUS_SIG_SYSTEM_ERROR | PCI_STATUS_REC_MASTER_ABORT | \
                               PCI_STATUS_REC_TARGET_ABORT | PCI_STATUS_SIG_TARGET_ABORT | PCI_STATUS_PARITY)
#define pci_write_vpd pci_write_vpd_any
int pci_vpd_find_ro_info_keyword(const void* buf, unsigned int len, const char* kw, unsigned int* size);
int pci_vpd_check_csum(const void* buf, unsigned int len);
#define pci_enable_pcie_error_reporting(d) 0
#define pci_disable_pcie_error_reporting(d) 0
#define pci_aer_clear_nonfatal_status(d) 0
const struct pci_device_id* pci_match_id(const struct pci_device_id* ids, struct pci_dev* dev);

/* ---- DMA ------------------------------------------------------------------------ */
enum dma_data_direction { DMA_BIDIRECTIONAL = 0, DMA_TO_DEVICE = 1, DMA_FROM_DEVICE = 2, DMA_NONE = 3 };
#define DMA_BIT_MASK(n) (((n) == 64) ? ~0ULL : ((1ULL << (n)) - 1))
#define DMA_MAPPING_ERROR (~(dma_addr_t)0)
#define DMA_ATTR_NO_WARN (1UL << 8)
#define DMA_ATTR_SKIP_CPU_SYNC (1UL << 5)
#define DMA_ATTR_WEAK_ORDERING (1UL << 1)
#define DEFINE_DMA_UNMAP_ADDR(name) dma_addr_t name
#define DEFINE_DMA_UNMAP_LEN(name) u32 name
#define dma_unmap_addr(p, n) ((p)->n)
#define dma_unmap_addr_set(p, n, v) ((p)->n = (v))
#define dma_unmap_len(p, n) ((p)->n)
#define dma_unmap_len_set(p, n, v) ((p)->n = (v))
int dma_set_mask(struct device* dev, u64 mask);
int dma_set_coherent_mask(struct device* dev, u64 mask);
int dma_set_mask_and_coherent(struct device* dev, u64 mask);
#define dma_get_mask(d) (*(d)->dma_mask)
#define dma_addressing_limited(d) false
void* dma_alloc_coherent(struct device* dev, size_t size, dma_addr_t* handle, gfp_t gfp);
#define dma_zalloc_coherent dma_alloc_coherent
#define dmam_alloc_coherent dma_alloc_coherent
void dma_free_coherent(struct device* dev, size_t size, void* cpu, dma_addr_t handle);
#define dmam_free_coherent dma_free_coherent
dma_addr_t dma_map_single_attrs(struct device* dev, void* ptr, size_t size, enum dma_data_direction dir, unsigned long attrs);
void dma_unmap_single_attrs(struct device* dev, dma_addr_t addr, size_t size, enum dma_data_direction dir, unsigned long attrs);
#define dma_map_single(d, p, s, r) dma_map_single_attrs(d, p, s, r, 0)
#define dma_unmap_single(d, a, s, r) dma_unmap_single_attrs(d, a, s, r, 0)
void dma_sync_single_for_cpu(struct device* dev, dma_addr_t addr, size_t size, enum dma_data_direction dir);
void dma_sync_single_for_device(struct device* dev, dma_addr_t addr, size_t size, enum dma_data_direction dir);
#define dma_sync_single_range_for_cpu(d, a, o, s, r) dma_sync_single_for_cpu(d, (a) + (o), s, r)
#define dma_sync_single_range_for_device(d, a, o, s, r) dma_sync_single_for_device(d, (a) + (o), s, r)
static inline int dma_mapping_error(struct device* dev, dma_addr_t addr) { (void)dev; return addr == DMA_MAPPING_ERROR ? -ENOMEM : 0; }
struct page;
dma_addr_t dma_map_page_attrs(struct device* dev, struct page* page, size_t offset, size_t size,
                              enum dma_data_direction dir, unsigned long attrs);
#define dma_map_page(d, p, o, s, r) dma_map_page_attrs(d, p, o, s, r, 0)
#define dma_unmap_page(d, a, s, r) dma_unmap_single_attrs(d, a, s, r, 0)
#define dma_unmap_page_attrs dma_unmap_single_attrs
struct dma_pool;
struct dma_pool* dma_pool_create(const char* name, struct device* dev, size_t size, size_t align, size_t boundary);
#define dmam_pool_create dma_pool_create
void dma_pool_destroy(struct dma_pool* pool);
void* dma_pool_alloc(struct dma_pool* pool, gfp_t flags, dma_addr_t* handle);
void* dma_pool_zalloc(struct dma_pool* pool, gfp_t flags, dma_addr_t* handle);
void dma_pool_free(struct dma_pool* pool, void* vaddr, dma_addr_t addr);

/* ---- interrupts --------------------------------------------------------------- */
typedef enum irqreturn { IRQ_NONE = 0, IRQ_HANDLED = 1, IRQ_WAKE_THREAD = 2 } irqreturn_t;
#define IRQ_RETVAL(x) ((x) ? IRQ_HANDLED : IRQ_NONE)
typedef irqreturn_t (*irq_handler_t)(int irq, void* dev_id);
#define IRQF_SHARED 0x00000080
#define IRQF_ONESHOT 0x00002000
#define IRQF_NO_SUSPEND 0x00004000
#define IRQF_NO_AUTOEN 0x00080000
#define IRQF_TRIGGER_NONE 0
#define IRQF_TRIGGER_RISING 0x00000001
#define IRQF_TRIGGER_FALLING 0x00000002
#define IRQF_TRIGGER_HIGH 0x00000004
#define IRQF_TRIGGER_LOW 0x00000008
#define irq_wake_thread(irq, dev_id) do { (void)(irq); } while (0)
#define IRQF_PROBE_SHARED 0x00000100
int request_irq(unsigned int irq, irq_handler_t handler, unsigned long flags, const char* name, void* dev);
int request_threaded_irq(unsigned int irq, irq_handler_t handler, irq_handler_t thread_fn, unsigned long flags,
                         const char* name, void* dev);
#define devm_request_irq(d, i, h, f, n, dev) request_irq(i, h, f, n, dev)
#define devm_request_threaded_irq(d, i, h, t, f, n, dev) request_threaded_irq(i, h, t, f, n, dev)
#define pci_request_irq(d, nr, h, t, dev, fmt, ...) request_threaded_irq(pci_irq_vector(d, nr), h, t, IRQF_SHARED, fmt, dev)
#define pci_free_irq(d, nr, dev) free_irq(pci_irq_vector(d, nr), dev)
const void* free_irq(unsigned int irq, void* dev);
#define devm_free_irq(d, i, dev) ((void)free_irq(i, dev))
void disable_irq(unsigned int irq);
void disable_irq_nosync(unsigned int irq);
void enable_irq(unsigned int irq);
/* Without lockdep, Linux's _lockdep variants are the plain ones. */
#define disable_irq_nosync_lockdep(irq) disable_irq_nosync(irq)
#define disable_irq_nosync_lockdep_irqsave(irq, flags) do { local_irq_save(*(flags)); disable_irq_nosync(irq); } while (0)
#define disable_irq_lockdep(irq) disable_irq(irq)
#define enable_irq_lockdep(irq) enable_irq(irq)
#define enable_irq_lockdep_irqrestore(irq, flags) do { enable_irq(irq); local_irq_restore(*(flags)); } while (0)
#define irq_set_affinity_hint(i, m) 0
#define irq_update_affinity_hint(i, m) 0
#define irq_set_irq_wake(i, o) 0
#define enable_irq_wake(i) 0
#define disable_irq_wake(i) 0

/* ---- firmware --------------------------------------------------------------------- */
struct firmware { size_t size; const u8* data; void* priv; };
int request_firmware(const struct firmware** fw, const char* name, struct device* device);
#define request_firmware_direct request_firmware
#define firmware_request_nowarn request_firmware
int request_firmware_nowait(struct module* module, bool uevent, const char* name, struct device* device, gfp_t gfp,
                            void* context, void (*cont)(const struct firmware* fw, void* context));
void release_firmware(const struct firmware* fw);

#endif
