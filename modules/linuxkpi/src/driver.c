// SPDX-License-Identifier: GPL-2.0
/*
 * The driver core, as much as buses other than PCI need (phylib's mdio_bus,
 * later USB): devices added to a bus and drivers registered on it are matched
 * with the bus's match function and probed through the bus's probe or the
 * driver's, in both orders, as Linux's drivers/base/dd.c does. Everything runs
 * under the big kernel lock with interrupts off, so there is no locking and
 * no deferred or asynchronous probing; -EPROBE_DEFER is treated as no match.
 */
#include <lkpi/lkpi.h>

#define LKPI_MAX_BUS_DEVICES 128
#define LKPI_MAX_BUS_DRIVERS 64
static struct device* bus_devices[LKPI_MAX_BUS_DEVICES];
static struct device_driver* bus_drivers[LKPI_MAX_BUS_DRIVERS];

static int match(struct device* dev, struct device_driver* drv) {
    if (dev->bus != drv->bus) return 0;
    if (!dev->bus->match) return 1;
    int r = dev->bus->match(dev, drv);
    return r > 0;
}

static int really_probe(struct device* dev, struct device_driver* drv) {
    dev->driver = drv;
    int r = 0;
    if (dev->bus && dev->bus->probe) r = dev->bus->probe(dev);
    else if (drv->probe) r = drv->probe(dev);
    if (r) {
        dev->driver = NULL;
        dev_set_drvdata(dev, NULL);
        if (r != -ENODEV && r != -ENXIO && r != -EPROBE_DEFER)
            printk(KERN_WARNING "%s: probe of %s failed with error %d\n", drv->name, dev_name(dev), r);
    }
    return r;
}

int device_attach(struct device* dev) {
    if (dev->driver) return 1;
    for (int i = 0; i < LKPI_MAX_BUS_DRIVERS; ++i) {
        struct device_driver* drv = bus_drivers[i];
        if (drv && match(dev, drv) && really_probe(dev, drv) == 0) return 1;
    }
    return 0;
}

int device_add(struct device* dev) {
    if (!dev->bus || dev->lkpi_added) return 0;
    int slot = -1;
    for (int i = 0; i < LKPI_MAX_BUS_DEVICES; ++i) {
        if (!bus_devices[i]) { slot = i; break; }
    }
    if (slot < 0) return -ENOMEM;
    bus_devices[slot] = dev;
    dev->lkpi_added = true;
    device_attach(dev);
    return 0;
}

void device_release_driver(struct device* dev) {
    struct device_driver* drv = dev->driver;
    if (!drv) return;
    if (dev->bus && dev->bus->remove) dev->bus->remove(dev);
    else if (drv->remove) drv->remove(dev);
    dev->driver = NULL;
    dev_set_drvdata(dev, NULL);
}

void device_del(struct device* dev) {
    if (!dev->lkpi_added) return;
    device_release_driver(dev);
    for (int i = 0; i < LKPI_MAX_BUS_DEVICES; ++i) {
        if (bus_devices[i] == dev) bus_devices[i] = NULL;
    }
    dev->lkpi_added = false;
}

int driver_register(struct device_driver* drv) {
    int slot = -1;
    for (int i = 0; i < LKPI_MAX_BUS_DRIVERS; ++i) {
        if (bus_drivers[i] == drv) return -EBUSY;
        if (!bus_drivers[i] && slot < 0) slot = i;
    }
    if (slot < 0) return -ENOMEM;
    bus_drivers[slot] = drv;
    for (int i = 0; i < LKPI_MAX_BUS_DEVICES; ++i) {
        struct device* dev = bus_devices[i];
        if (dev && !dev->driver && match(dev, drv)) really_probe(dev, drv);
    }
    return 0;
}

void driver_unregister(struct device_driver* drv) {
    for (int i = 0; i < LKPI_MAX_BUS_DEVICES; ++i) {
        struct device* dev = bus_devices[i];
        if (dev && dev->driver == drv) device_release_driver(dev);
    }
    for (int i = 0; i < LKPI_MAX_BUS_DRIVERS; ++i) {
        if (bus_drivers[i] == drv) bus_drivers[i] = NULL;
    }
}

int bus_for_each_dev(const struct bus_type* bus, struct device* start, void* data, int (*fn)(struct device*, void*)) {
    bool started = start == NULL;
    for (int i = 0; i < LKPI_MAX_BUS_DEVICES; ++i) {
        struct device* dev = bus_devices[i];
        if (!dev || dev->bus != bus) continue;
        if (!started) { started = dev == start; continue; }
        int r = fn(dev, data);
        if (r) return r;
    }
    return 0;
}

int bus_for_each_drv(const struct bus_type* bus, struct device_driver* start, void* data,
                     int (*fn)(struct device_driver*, void*)) {
    bool started = start == NULL;
    for (int i = 0; i < LKPI_MAX_BUS_DRIVERS; ++i) {
        struct device_driver* drv = bus_drivers[i];
        if (!drv || drv->bus != bus) continue;
        if (!started) { started = drv == start; continue; }
        int r = fn(drv, data);
        if (r) return r;
    }
    return 0;
}

struct device* bus_find_device_by_name(const struct bus_type* bus, struct device* start, const char* name) {
    bool started = start == NULL;
    for (int i = 0; i < LKPI_MAX_BUS_DEVICES; ++i) {
        struct device* dev = bus_devices[i];
        if (!dev || dev->bus != bus) continue;
        if (!started) { started = dev == start; continue; }
        if (!strcmp(dev_name(dev), name)) return get_device(dev);
    }
    return NULL;
}
