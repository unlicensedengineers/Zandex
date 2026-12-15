// SPDX-License-Identifier: GPL-2.0
/*
 * The layer's USB core (plans/linux-ethernet.md step 5): Linux's USB driver
 * API (include/linux/usb.h, unchanged) over the kernel's xHCI, which hands a
 * module whole devices (IdrvKernelApi usb*). Built into modules made with
 * add_linux_module(... USB ...).
 *
 * A device the kernel offers is parsed into Linux's structures (usb_device,
 * usb_host_config, usb_interface and their altsettings and endpoints, extra
 * descriptors as Linux keeps them), a configuration chosen as Linux's
 * usb_choose_configuration does, and kept only if one of the module's
 * usb_drivers matches an interface of it; then it is configured and each
 * interface offered to the drivers in order (a driver may claim others, as
 * usbnet does a CDC data interface).
 *
 * URBs: bulk and interrupt ones go to the kernel's endpoint queues; control
 * ones are done at once and handed back later. Completions are reaped one at
 * a time from the layer's pump (lkpi_usb_poll), never inside usb_submit_urb,
 * and a device the kernel reports gone is disconnected there. usb_kill_urb
 * cancels and reaps until the URB is back.
 *
 * Parts follow Linux's drivers/usb/core (message.c's cdc_parse_cdc_header,
 * driver.c's matching, generic.c's choice of configuration): GPL-2.0 as
 * they are.
 */
#include <lkpi/glue.h>
#include <linux/usb.h>
#include <linux/usb/cdc.h>

extern const struct IdrvKernelApi* lkpi_api;
extern bool (*lkpi_usb_poll_hook)(void);
bool lkpi_usb_poll(void);

#define LKPI_USB_MAX_DRIVERS 8
#define LKPI_USB_MAX_CONFIGS IDRV_USB_MAX_CONFIGS

struct lkpi_usb_dev {
    struct usb_device udev;
    struct usb_bus bus;
    void* handle;                       /* the kernel's */
    struct usb_host_config configs[LKPI_USB_MAX_CONFIGS];
    u8* raw[LKPI_USB_MAX_CONFIGS];
    struct list_head inflight;          /* URBs with the kernel, by urb_list */
    struct list_head local_done;        /* control URBs done, to hand back */
    bool gone;
    bool disconnected;
    struct lkpi_usb_dev* next;
};

static struct usb_driver* lkpi_usb_drivers[LKPI_USB_MAX_DRIVERS];
static int lkpi_usb_driver_count;
static struct lkpi_usb_dev* lkpi_usb_devices;
static bool lkpi_usb_registered;

static struct lkpi_usb_dev* ldev_of(struct usb_device* udev) {
    return container_of(udev, struct lkpi_usb_dev, udev);
}

/* ---- descriptors ------------------------------------------------------------------------- */

/* The end of the run of descriptors at off that are neither interfaces nor
 * endpoints: what Linux keeps as the extra of what came before. */
static int extra_end(const u8* buf, int len, int off) {
    while (off + 2 <= len && buf[off] >= 2 && off + buf[off] <= len && buf[off + 1] != USB_DT_INTERFACE &&
           buf[off + 1] != USB_DT_ENDPOINT)
        off += buf[off];
    return off > len ? len : off;
}

/* Splits a configuration's descriptors as Linux's config.c does: what comes
 * between the configuration and the first interface is the configuration's
 * extra, what follows an interface (before its first endpoint) the
 * interface's, what follows an endpoint the endpoint's. An interface is made
 * per interface number, its altsettings in the order they appear. */
static int parse_config(struct usb_host_config* c, u8* buf, int len) {
    if (len < USB_DT_CONFIG_SIZE) return -EINVAL;
    memcpy(&c->desc, buf, USB_DT_CONFIG_SIZE);
    int nif = 0;
    u8 numbers[USB_MAXINTERFACES];
    int alts[USB_MAXINTERFACES] = {0};
    int eps[USB_MAXINTERFACES] = {0};
    int cur = -1;
    for (int off = buf[0]; off + 2 <= len && buf[off] >= 2 && off + buf[off] <= len; off += buf[off]) {
        if (buf[off + 1] == USB_DT_INTERFACE && buf[off] >= USB_DT_INTERFACE_SIZE) {
            int k;
            for (k = 0; k < nif && numbers[k] != buf[off + 2]; ++k) { }
            if (k == nif) {
                if (nif == USB_MAXINTERFACES) { cur = -1; continue; }
                numbers[nif++] = buf[off + 2];
            }
            alts[k]++;
            cur = k;
        } else if (buf[off + 1] == USB_DT_ENDPOINT && buf[off] >= USB_DT_ENDPOINT_SIZE && cur >= 0) {
            eps[cur]++;
        }
    }
    struct usb_host_endpoint* epbase[USB_MAXINTERFACES];
    for (int k = 0; k < nif; ++k) {
        struct usb_interface* intf = kzalloc(sizeof(*intf), GFP_KERNEL);
        if (!intf) return -ENOMEM;
        intf->altsetting = kcalloc(alts[k], sizeof(struct usb_host_interface), GFP_KERNEL);
        epbase[k] = eps[k] ? kcalloc(eps[k], sizeof(struct usb_host_endpoint), GFP_KERNEL) : NULL;
        if (!intf->altsetting || (eps[k] && !epbase[k])) return -ENOMEM;
        c->interface[k] = intf;
    }
    c->desc.bNumInterfaces = nif;
    int filled_alts[USB_MAXINTERFACES] = {0};
    int filled_eps[USB_MAXINTERFACES] = {0};
    struct usb_host_interface* alt = NULL;
    cur = -1;
    int first = extra_end(buf, len, buf[0]);
    if (first > buf[0]) {
        c->extra = buf + buf[0];
        c->extralen = first - buf[0];
    }
    for (int off = buf[0]; off + 2 <= len && buf[off] >= 2 && off + buf[off] <= len; off += buf[off]) {
        u8 dl = buf[off], dt = buf[off + 1];
        if (dt == USB_DT_INTERFACE && dl >= USB_DT_INTERFACE_SIZE) {
            int k;
            for (k = 0; k < nif && numbers[k] != buf[off + 2]; ++k) { }
            if (k == nif) { alt = NULL; continue; }
            cur = k;
            alt = &c->interface[k]->altsetting[filled_alts[k]++];
            c->interface[k]->num_altsetting = filled_alts[k];
            memcpy(&alt->desc, buf + off, USB_DT_INTERFACE_SIZE);
            alt->desc.bNumEndpoints = 0;
            alt->endpoint = epbase[k] ? epbase[k] + filled_eps[k] : NULL;
            int e = extra_end(buf, len, off + dl);
            if (e > off + dl) {
                alt->extra = buf + off + dl;
                alt->extralen = e - (off + dl);
            }
        } else if (dt == USB_DT_ENDPOINT && dl >= USB_DT_ENDPOINT_SIZE && alt && cur >= 0) {
            struct usb_host_endpoint* ep = &epbase[cur][filled_eps[cur]++];
            memcpy(&ep->desc, buf + off, USB_DT_ENDPOINT_SIZE);
            INIT_LIST_HEAD(&ep->urb_list);
            alt->desc.bNumEndpoints++;
            int e = off + dl;
            if (e + 2 <= len && buf[e + 1] == USB_DT_SS_ENDPOINT_COMP && buf[e] >= USB_DT_SS_EP_COMP_SIZE)
                memcpy(&ep->ss_ep_comp, buf + e, USB_DT_SS_EP_COMP_SIZE);
            int x = extra_end(buf, len, e);
            if (x > e) {
                ep->extra = buf + e;
                ep->extralen = x - e;
            }
        }
    }
    /* Linux keeps every configuration's interfaces in intf_cache too (what a
     * device driver's choose_configuration reads, as r8152's): copies. */
    for (int k = 0; k < c->desc.bNumInterfaces && k < USB_MAXINTERFACES; ++k) {
        struct usb_interface* intf = c->interface[k];
        if (!intf) continue;
        struct usb_interface_cache* ic =
            kzalloc(sizeof(*ic) + intf->num_altsetting * sizeof(struct usb_host_interface), GFP_KERNEL);
        if (!ic) return -ENOMEM;
        ic->num_altsetting = intf->num_altsetting;
        memcpy(ic->altsetting, intf->altsetting, intf->num_altsetting * sizeof(struct usb_host_interface));
        c->intf_cache[k] = ic;
    }
    return 0;
}

static struct usb_host_interface* alt_zero(struct usb_interface* intf) {
    for (unsigned a = 0; a < intf->num_altsetting; ++a)
        if (intf->altsetting[a].desc.bAlternateSetting == 0) return &intf->altsetting[a];
    return intf->num_altsetting ? &intf->altsetting[0] : NULL;
}

static void update_endpoints(struct usb_device* udev) {
    for (int i = 1; i < 16; ++i) udev->ep_in[i] = udev->ep_out[i] = NULL;
    struct usb_host_config* c = udev->actconfig;
    if (!c) return;
    for (int k = 0; k < c->desc.bNumInterfaces; ++k) {
        struct usb_host_interface* alt = c->interface[k] ? c->interface[k]->cur_altsetting : NULL;
        if (!alt) continue;
        for (int e = 0; e < alt->desc.bNumEndpoints; ++e) {
            struct usb_host_endpoint* ep = &alt->endpoint[e];
            int n = usb_endpoint_num(&ep->desc);
            ep->enabled = 1;
            if (usb_endpoint_dir_in(&ep->desc)) udev->ep_in[n] = ep;
            else udev->ep_out[n] = ep;
        }
    }
}

/* ---- matching (Linux's driver.c) ------------------------------------------------------------ */

int usb_match_device(struct usb_device* dev, const struct usb_device_id* id) {
    if ((id->match_flags & USB_DEVICE_ID_MATCH_VENDOR) && id->idVendor != le16_to_cpu(dev->descriptor.idVendor)) return 0;
    if ((id->match_flags & USB_DEVICE_ID_MATCH_PRODUCT) && id->idProduct != le16_to_cpu(dev->descriptor.idProduct))
        return 0;
    if ((id->match_flags & USB_DEVICE_ID_MATCH_DEV_LO) && id->bcdDevice_lo > le16_to_cpu(dev->descriptor.bcdDevice))
        return 0;
    if ((id->match_flags & USB_DEVICE_ID_MATCH_DEV_HI) && id->bcdDevice_hi < le16_to_cpu(dev->descriptor.bcdDevice))
        return 0;
    if ((id->match_flags & USB_DEVICE_ID_MATCH_DEV_CLASS) && id->bDeviceClass != dev->descriptor.bDeviceClass) return 0;
    if ((id->match_flags & USB_DEVICE_ID_MATCH_DEV_SUBCLASS) && id->bDeviceSubClass != dev->descriptor.bDeviceSubClass)
        return 0;
    if ((id->match_flags & USB_DEVICE_ID_MATCH_DEV_PROTOCOL) &&
        id->bDeviceProtocol != dev->descriptor.bDeviceProtocol)
        return 0;
    return 1;
}

int usb_match_one_id_intf(struct usb_device* dev, struct usb_host_interface* intf, const struct usb_device_id* id) {
    if (dev->descriptor.bDeviceClass == USB_CLASS_VENDOR_SPEC && !(id->match_flags & USB_DEVICE_ID_MATCH_VENDOR) &&
        (id->match_flags & (USB_DEVICE_ID_MATCH_INT_CLASS | USB_DEVICE_ID_MATCH_INT_SUBCLASS |
                            USB_DEVICE_ID_MATCH_INT_PROTOCOL | USB_DEVICE_ID_MATCH_INT_NUMBER)))
        return 0;
    if ((id->match_flags & USB_DEVICE_ID_MATCH_INT_CLASS) && id->bInterfaceClass != intf->desc.bInterfaceClass) return 0;
    if ((id->match_flags & USB_DEVICE_ID_MATCH_INT_SUBCLASS) && id->bInterfaceSubClass != intf->desc.bInterfaceSubClass)
        return 0;
    if ((id->match_flags & USB_DEVICE_ID_MATCH_INT_PROTOCOL) &&
        id->bInterfaceProtocol != intf->desc.bInterfaceProtocol)
        return 0;
    if ((id->match_flags & USB_DEVICE_ID_MATCH_INT_NUMBER) && id->bInterfaceNumber != intf->desc.bInterfaceNumber)
        return 0;
    return 1;
}

static int match_alt(struct usb_device* dev, struct usb_host_interface* alt, const struct usb_device_id* id) {
    if (!id || !alt) return 0;
    return usb_match_device(dev, id) && usb_match_one_id_intf(dev, alt, id);
}

static bool id_end(const struct usb_device_id* id) {
    return !(id->idVendor || id->idProduct || id->bDeviceClass || id->bInterfaceClass || id->driver_info);
}

int usb_match_one_id(struct usb_interface* interface, const struct usb_device_id* id) {
    if (!id) return 0;
    return match_alt(interface_to_usbdev(interface), interface->cur_altsetting, id);
}

const struct usb_device_id* usb_match_id(struct usb_interface* interface, const struct usb_device_id* id) {
    if (!id) return NULL;
    for (; !id_end(id); ++id)
        if (usb_match_one_id(interface, id)) return id;
    return NULL;
}

static const struct usb_device_id* match_driver(struct usb_driver* drv, struct usb_device* udev,
                                                struct usb_host_interface* alt) {
    const struct usb_device_id* id = drv->id_table;
    if (!id) return NULL;
    for (; !id_end(id); ++id)
        if (match_alt(udev, alt, id)) return id;
    return NULL;
}

/* Linux's generic.c, without power budgets and UAC3's preference. RNDIS is
 * passed over as in a kernel without rndis_host. */
static bool is_rndis(struct usb_interface_descriptor* d) {
    return d->bInterfaceClass == USB_CLASS_COMM && d->bInterfaceSubClass == 2 && d->bInterfaceProtocol == 0xff;
}
static bool is_activesync(struct usb_interface_descriptor* d) {
    return d->bInterfaceClass == USB_CLASS_MISC && d->bInterfaceSubClass == 1 && d->bInterfaceProtocol == 1;
}

/* Device drivers: whole-device drivers; here only their choice of configuration
 * (r8152's selector switches RTL8153s from CDC-ECM to their vendor mode). */
#define LKPI_USB_MAX_DEVICE_DRIVERS 4
static struct usb_device_driver* lkpi_usb_device_drivers[LKPI_USB_MAX_DEVICE_DRIVERS];

static bool device_id_matches(struct usb_device* udev, const struct usb_device_id* id) {
    for (; id && (id->idVendor || id->idProduct || id->bDeviceClass || id->bInterfaceClass || id->driver_info);
         ++id) {
        /* interface fields are checked against the device's first interface
         * of any configuration, as Linux's usb_device_match_id does not: a
         * device driver's table is an interface driver's (r8152's), so match
         * on the device fields alone */
        if (usb_match_device(udev, id)) return true;
    }
    return false;
}

int usb_register_device_driver(struct usb_device_driver* drv, struct module* owner) {
    (void)owner;
    for (int i = 0; i < LKPI_USB_MAX_DEVICE_DRIVERS; ++i)
        if (!lkpi_usb_device_drivers[i]) {
            lkpi_usb_device_drivers[i] = drv;
            return 0;
        }
    return -ENOMEM;
}

void usb_deregister_device_driver(struct usb_device_driver* drv) {
    for (int i = 0; i < LKPI_USB_MAX_DEVICE_DRIVERS; ++i)
        if (lkpi_usb_device_drivers[i] == drv) lkpi_usb_device_drivers[i] = NULL;
}

static struct usb_host_config* choose_configuration(struct lkpi_usb_dev* ld) {
    struct usb_device* udev = &ld->udev;
    struct usb_host_config* best = NULL;
    int n = udev->descriptor.bNumConfigurations;
    if (n > LKPI_USB_MAX_CONFIGS) n = LKPI_USB_MAX_CONFIGS;
    for (int i = 0; i < LKPI_USB_MAX_DEVICE_DRIVERS; ++i) {
        struct usb_device_driver* dd = lkpi_usb_device_drivers[i];
        if (!dd || !dd->choose_configuration) continue;
        if (dd->match ? !dd->match(udev) : !device_id_matches(udev, dd->id_table)) continue;
        int value = dd->choose_configuration(udev);
        if (value < 0) continue;
        for (int k = 0; k < n; ++k)
            if (ld->raw[k] && ld->configs[k].desc.bConfigurationValue == value) {
                dev_info(&udev->dev, "configuration %d chosen by %s\n", value, dd->name);
                return &ld->configs[k];
            }
    }
    for (int i = 0; i < n; ++i) {
        struct usb_host_config* c = &ld->configs[i];
        if (!ld->raw[i]) continue;
        struct usb_interface_descriptor* desc = NULL;
        if (c->desc.bNumInterfaces > 0 && c->interface[0] && c->interface[0]->num_altsetting)
            desc = &c->interface[0]->altsetting[0].desc;
        if (desc && desc->bInterfaceClass == USB_CLASS_AUDIO) {
            if (i == 0) best = c;
            continue;
        }
        if (i == 0 && n > 1 && desc && (is_rndis(desc) || is_activesync(desc))) {
            continue;
        } else if (udev->descriptor.bDeviceClass != USB_CLASS_VENDOR_SPEC && desc &&
                   desc->bInterfaceClass != USB_CLASS_VENDOR_SPEC) {
            best = c;
            break;
        } else if (!best) {
            best = c;
        }
    }
    return best;
}

/* ---- the device ---------------------------------------------------------------------------- */

static int bind_interfaces(struct lkpi_usb_dev* ld);
static void unbind_all(struct lkpi_usb_dev* ld);

static void free_parse(struct lkpi_usb_dev* ld) {
    for (int i = 0; i < LKPI_USB_MAX_CONFIGS; ++i) {
        struct usb_host_config* c = &ld->configs[i];
        for (int k = 0; k < USB_MAXINTERFACES; ++k) {
            struct usb_interface* intf = c->interface[k];
            if (!intf) continue;
            if (intf->altsetting) kfree(intf->altsetting[0].endpoint ? intf->altsetting[0].endpoint : NULL);
            kfree(intf->altsetting);
            kfree(intf);
            kfree(c->intf_cache[k]);
        }
        kfree(ld->raw[i]);
    }
    kfree(ld);
}

static int lkpi_usb_probe(void* context, void* device, const IdrvUsbDeviceInfo* info) {
    (void)context;
    if (!info || info->size < sizeof(IdrvUsbDeviceInfo)) return -EINVAL;
    struct lkpi_usb_dev* ld = kzalloc(sizeof(*ld), GFP_KERNEL);
    if (!ld) return -ENOMEM;
    struct usb_device* udev = &ld->udev;
    ld->handle = device;
    INIT_LIST_HEAD(&ld->inflight);
    INIT_LIST_HEAD(&ld->local_done);
    memcpy(&udev->descriptor, info->descriptor, sizeof(udev->descriptor));
    udev->descriptor.bNumConfigurations = info->configCount;
    for (int i = 0; i < info->configCount && i < LKPI_USB_MAX_CONFIGS; ++i) {
        ld->raw[i] = kmalloc(info->configLengths[i], GFP_KERNEL);
        if (!ld->raw[i]) goto fail;
        memcpy(ld->raw[i], info->configs[i], info->configLengths[i]);
        if (parse_config(&ld->configs[i], ld->raw[i], info->configLengths[i]) < 0) goto fail;
    }
    udev->config = ld->configs;
    udev->devnum = info->address;
    udev->speed = (enum usb_device_speed)info->speed;
    udev->route = info->route;
    udev->portnum = info->port;
    udev->slot_id = info->address;
    udev->bus = &ld->bus;
    udev->state = USB_STATE_ADDRESS;
    udev->bus_mA = 900;
    udev->can_submit = 1;
    udev->authorized = 1;
    ld->bus.busnum = info->bus;
    ld->bus.bus_name = "xhci";
    /* devpath: the root port, then each hub port below it */
    int at = snprintf(udev->devpath, sizeof(udev->devpath), "%u", info->port);
    for (u32 r = info->route; r && at < (int)sizeof(udev->devpath) - 3; r >>= 4) {
        at += snprintf(udev->devpath + at, sizeof(udev->devpath) - at, ".%u", r & 0xf);
        udev->level++;
    }
    udev->level++;
    dev_set_name(&udev->dev, "%d-%s", info->bus, udev->devpath);
    udev->ep0.desc.bLength = USB_DT_ENDPOINT_SIZE;
    udev->ep0.desc.bDescriptorType = USB_DT_ENDPOINT;
    udev->ep0.desc.bmAttributes = USB_ENDPOINT_XFER_CONTROL;
    udev->ep0.desc.wMaxPacketSize = cpu_to_le16(udev->descriptor.bMaxPacketSize0 ? udev->descriptor.bMaxPacketSize0 : 8);
    INIT_LIST_HEAD(&udev->ep0.urb_list);
    udev->ep_in[0] = udev->ep_out[0] = &udev->ep0;

    struct usb_host_config* c = choose_configuration(ld);
    if (!c) goto fail;
    /* Ours only if a driver of this module knows an interface of it. */
    bool wanted = false;
    for (int k = 0; k < c->desc.bNumInterfaces && !wanted; ++k) {
        struct usb_host_interface* alt = alt_zero(c->interface[k]);
        for (int d = 0; d < lkpi_usb_driver_count && !wanted; ++d)
            if (lkpi_usb_drivers[d] && match_driver(lkpi_usb_drivers[d], udev, alt)) wanted = true;
    }
    if (!wanted) goto fail;

    int r = lkpi_api->usbSetConfiguration(device, c->desc.bConfigurationValue);
    if (r < 0) {
        printk(KERN_ERR "usb %s: SET_CONFIGURATION %d failed (%d)\n", dev_name(&udev->dev), c->desc.bConfigurationValue, r);
        goto fail;
    }
    udev->actconfig = c;
    udev->state = USB_STATE_CONFIGURED;
    for (int k = 0; k < c->desc.bNumInterfaces; ++k) {
        struct usb_interface* intf = c->interface[k];
        intf->cur_altsetting = alt_zero(intf);
        intf->dev.parent = &udev->dev;
        intf->usb_dev = &udev->dev;
        intf->condition = USB_INTERFACE_UNBOUND;
        intf->minor = -1;
        intf->authorized = 1;
        dev_set_name(&intf->dev, "%d-%s:%d.%d", info->bus, udev->devpath, c->desc.bConfigurationValue,
                     intf->cur_altsetting->desc.bInterfaceNumber);
    }
    update_endpoints(udev);
    if (udev->descriptor.iProduct) udev->product = usb_cache_string(udev, udev->descriptor.iProduct);
    if (udev->descriptor.iManufacturer) udev->manufacturer = usb_cache_string(udev, udev->descriptor.iManufacturer);
    if (udev->descriptor.iSerialNumber) udev->serial = usb_cache_string(udev, udev->descriptor.iSerialNumber);

    ld->next = lkpi_usb_devices;
    lkpi_usb_devices = ld;
    if (bind_interfaces(ld) == 0) {
        unbind_all(ld);
        lkpi_usb_devices = ld->next;
        lkpi_api->usbSetConfiguration(device, 0);
        free_parse(ld);
        return -ENODEV;
    }
    printk(KERN_INFO "usb %s: %04x:%04x %s, configuration %d\n", dev_name(&udev->dev),
           le16_to_cpu(udev->descriptor.idVendor), le16_to_cpu(udev->descriptor.idProduct),
           udev->product ? udev->product : "", c->desc.bConfigurationValue);
    return 0;
fail:
    free_parse(ld);
    return -ENODEV;
}

/* Offers each interface nobody has to the drivers: how many are bound. */
static int bind_interfaces(struct lkpi_usb_dev* ld) {
    struct usb_device* udev = &ld->udev;
    struct usb_host_config* c = udev->actconfig;
    int bound = 0;
    for (int k = 0; c && k < c->desc.bNumInterfaces; ++k) {
        struct usb_interface* intf = c->interface[k];
        for (int d = 0; d < lkpi_usb_driver_count && intf->condition != USB_INTERFACE_BOUND; ++d) {
            struct usb_driver* drv = lkpi_usb_drivers[d];
            if (!drv) continue;
            const struct usb_device_id* id = match_driver(drv, udev, intf->cur_altsetting);
            if (!id) continue;
            intf->condition = USB_INTERFACE_BINDING;
            intf->dev.driver = &drv->driver;
            int r = drv->probe(intf, id);
            if (r == 0) {
                intf->condition = USB_INTERFACE_BOUND;
            } else {
                intf->condition = USB_INTERFACE_UNBOUND;
                intf->dev.driver = NULL;
                usb_set_intfdata(intf, NULL);
                if (r != -ENODEV) printk(KERN_WARNING "%s: probe of %s failed (%d)\n", drv->name, dev_name(&intf->dev), r);
            }
        }
    }
    for (int k = 0; c && k < c->desc.bNumInterfaces; ++k)
        if (c->interface[k]->condition == USB_INTERFACE_BOUND) ++bound;
    return bound;
}

static void unbind_interface(struct usb_interface* intf) {
    if (intf->condition != USB_INTERFACE_BOUND || !intf->dev.driver) return;
    struct usb_driver* drv = container_of(intf->dev.driver, struct usb_driver, driver);
    intf->condition = USB_INTERFACE_UNBINDING;
    if (drv->disconnect) drv->disconnect(intf);
    usb_set_intfdata(intf, NULL);
    intf->dev.driver = NULL;
    intf->condition = USB_INTERFACE_UNBOUND;
}

static void unbind_all(struct lkpi_usb_dev* ld) {
    struct usb_host_config* c = ld->udev.actconfig;
    for (int k = 0; c && k < c->desc.bNumInterfaces; ++k) unbind_interface(c->interface[k]);
}

/* The kernel's word that transfers finished: run the completions (and the
 * work they queue, as usbnet's resubmission of its receive buffers) now
 * rather than at the next tick. */
void lkpi_tick(void* context);
static int lkpi_usb_event(void* context) {
    lkpi_tick(NULL);
    return 0;
}

static const IdrvUsbDriverOps lkpi_usb_ops = {sizeof(IdrvUsbDriverOps), lkpi_usb_probe, lkpi_usb_event};

/* The last initcall of a USB module (LKPI_IDRV_USB_MODULE): its drivers are
 * registered, so the kernel may offer devices now. */
int lkpi_usb_start(void) {
    if (lkpi_usb_registered) return 0;
    if (!IDRV_API_HAS(lkpi_api, usbRelease)) {
        printk(KERN_ERR "%s: the kernel offers modules no USB devices\n", lkpi_module_name);
        return -ENODEV;
    }
    lkpi_usb_poll_hook = lkpi_usb_poll;
    lkpi_usb_registered = true;
    return lkpi_api->usbRegister(&lkpi_usb_ops, NULL);
}

int usb_register_driver(struct usb_driver* drv, struct module* owner, const char* mod_name) {
    if (lkpi_usb_driver_count >= LKPI_USB_MAX_DRIVERS) return -ENOMEM;
    drv->driver.name = drv->name;
    drv->driver.mod_name = mod_name;
    lkpi_usb_drivers[lkpi_usb_driver_count++] = drv;
    /* devices already ours: the interfaces nobody took */
    for (struct lkpi_usb_dev* ld = lkpi_usb_devices; ld; ld = ld->next)
        if (!ld->gone) bind_interfaces(ld);
    return 0;
}

void usb_deregister(struct usb_driver* drv) {
    for (struct lkpi_usb_dev* ld = lkpi_usb_devices; ld; ld = ld->next) {
        struct usb_host_config* c = ld->udev.actconfig;
        for (int k = 0; c && k < c->desc.bNumInterfaces; ++k)
            if (c->interface[k]->dev.driver == &drv->driver) unbind_interface(c->interface[k]);
    }
    for (int i = 0; i < lkpi_usb_driver_count; ++i)
        if (lkpi_usb_drivers[i] == drv) lkpi_usb_drivers[i] = NULL;
}


int usb_driver_claim_interface(struct usb_driver* driver, struct usb_interface* iface, void* data) {
    if (iface->dev.driver) return -EBUSY;
    iface->dev.driver = &driver->driver;
    usb_set_intfdata(iface, data);
    iface->condition = USB_INTERFACE_BOUND;
    return 0;
}

void usb_driver_release_interface(struct usb_driver* driver, struct usb_interface* iface) {
    if (!iface->dev.driver || iface->dev.driver != &driver->driver) return;
    unbind_interface(iface);
}

struct usb_interface* usb_ifnum_to_if(const struct usb_device* dev, unsigned ifnum) {
    struct usb_host_config* c = dev->actconfig;
    for (int k = 0; c && k < c->desc.bNumInterfaces; ++k)
        if (c->interface[k]->altsetting[0].desc.bInterfaceNumber == ifnum) return c->interface[k];
    return NULL;
}

struct usb_host_interface* usb_altnum_to_altsetting(const struct usb_interface* intf, unsigned int altnum) {
    for (unsigned i = 0; i < intf->num_altsetting; ++i)
        if (intf->altsetting[i].desc.bAlternateSetting == altnum) return &intf->altsetting[i];
    return NULL;
}

struct usb_host_interface* usb_find_alt_setting(struct usb_host_config* config, unsigned int iface_num,
                                                unsigned int alt_num) {
    for (int k = 0; config && k < config->desc.bNumInterfaces; ++k)
        if (config->interface[k]->altsetting[0].desc.bInterfaceNumber == iface_num)
            return usb_altnum_to_altsetting(config->interface[k], alt_num);
    return NULL;
}

struct usb_device* usb_get_dev(struct usb_device* dev) { return dev; }
void usb_put_dev(struct usb_device* dev) { }
struct usb_interface* usb_get_intf(struct usb_interface* intf) { return intf; }
void usb_put_intf(struct usb_interface* intf) { }

/* Power management: devices stay awake. */
int usb_autopm_get_interface(struct usb_interface* intf) { return 0; }
void usb_autopm_put_interface(struct usb_interface* intf) { }
int usb_autopm_get_interface_async(struct usb_interface* intf) { return 0; }
void usb_autopm_put_interface_async(struct usb_interface* intf) { }
void usb_autopm_get_interface_no_resume(struct usb_interface* intf) { }
void usb_autopm_put_interface_no_suspend(struct usb_interface* intf) { }
void usb_enable_autosuspend(struct usb_device* udev) { }
void usb_disable_autosuspend(struct usb_device* udev) { }
void usb_enable_lpm(struct usb_device* udev) { }
int usb_disable_lpm(struct usb_device* udev) { return 0; }

int usb_lock_device_for_reset(struct usb_device* udev, const struct usb_interface* iface) { return 0; }
int usb_reset_device(struct usb_device* dev) { return -EOPNOTSUPP; }
void usb_queue_reset_device(struct usb_interface* dev) { }

/* ---- memory and URBs ----------------------------------------------------------------------- */

void* usb_alloc_coherent(struct usb_device* dev, size_t size, gfp_t mem_flags, dma_addr_t* dma) {
    void* p = kmalloc(size, mem_flags);
    if (p && dma) *dma = (dma_addr_t)lkpi_api->virtToPhys(p);
    return p;
}

void usb_free_coherent(struct usb_device* dev, size_t size, void* addr, dma_addr_t dma) { kfree(addr); }

void usb_init_urb(struct urb* urb) {
    if (!urb) return;
    memset(urb, 0, sizeof(*urb));
    kref_init(&urb->kref);
    INIT_LIST_HEAD(&urb->urb_list);
    INIT_LIST_HEAD(&urb->anchor_list);
}

struct urb* usb_alloc_urb(int iso_packets, gfp_t mem_flags) {
    struct urb* urb = kmalloc(sizeof(*urb) + iso_packets * sizeof(struct usb_iso_packet_descriptor), mem_flags);
    if (!urb) return NULL;
    usb_init_urb(urb);
    return urb;
}

static void urb_destroy(struct kref* kref) {
    struct urb* urb = container_of(kref, struct urb, kref);
    if (urb->transfer_flags & URB_FREE_BUFFER) kfree(urb->transfer_buffer);
    kfree(urb);
}

void usb_free_urb(struct urb* urb) {
    if (urb) kref_put(&urb->kref, urb_destroy);
}

struct urb* usb_get_urb(struct urb* urb) {
    if (urb) kref_get(&urb->kref);
    return urb;
}

static u8 urb_endpoint(struct urb* urb) {
    return (u8)(usb_pipeendpoint(urb->pipe) | (usb_pipein(urb->pipe) ? USB_DIR_IN : 0));
}

int usb_submit_urb(struct urb* urb, gfp_t mem_flags) {
    if (!urb || !urb->complete) return -EINVAL;
    if (!urb->dev) return -ENODEV;
    struct lkpi_usb_dev* ld = ldev_of(urb->dev);
    if (atomic_read(&urb->reject)) return -EPERM;
    if (atomic_read(&urb->use_count) > 0) return -EBUSY;
    if (ld->gone) return -ENODEV;
    int type = usb_pipetype(urb->pipe);
    if (type == PIPE_ISOCHRONOUS) return -ENOEXEC;
    urb->ep = usb_pipe_endpoint(urb->dev, urb->pipe);
    if (!urb->ep) return -ENOENT;
    urb->status = -EINPROGRESS;
    urb->actual_length = 0;
    urb->unlinked = 0;
    usb_get_urb(urb);
    atomic_inc(&urb->use_count);
    if (type == PIPE_CONTROL) {
        struct usb_ctrlrequest* s = (struct usb_ctrlrequest*)urb->setup_packet;
        if (!s) {
            atomic_dec(&urb->use_count);
            usb_put_urb(urb);
            return -EINVAL;
        }
        int r = lkpi_api->usbControl(ld->handle, s->bRequestType, s->bRequest, le16_to_cpu(s->wValue),
                                     le16_to_cpu(s->wIndex), urb->transfer_buffer, le16_to_cpu(s->wLength), 5000);
        urb->actual_length = r > 0 ? r : 0;
        urb->status = r >= 0 ? 0 : (r == -108 ? -ESHUTDOWN : r);
        list_add_tail(&urb->urb_list, &ld->local_done);
        return 0;
    }
    u32 flags = (urb->transfer_flags & URB_ZERO_PACKET) ? IDRV_USB_ZERO_PACKET : 0;
    list_add_tail(&urb->urb_list, &ld->inflight);
    int r = lkpi_api->usbSubmit(ld->handle, urb_endpoint(urb), urb->transfer_buffer, urb->transfer_buffer_length, flags,
                                urb);
    if (r < 0) {
        list_del_init(&urb->urb_list);
        urb->status = 0;
        atomic_dec(&urb->use_count);
        usb_put_urb(urb);
        return r == -16 ? -ENOMEM : r == -108 ? -ENODEV : r;
    }
    return 0;
}

/* Hands an URB back to its driver: Linux's __usb_hcd_giveback_urb. */
static void giveback(struct urb* urb, int status, u32 actual) {
    list_del_init(&urb->urb_list);
    if (status == -ECONNRESET && urb->unlinked) status = urb->unlinked;
    if (status == 0 && usb_urb_dir_in(urb) && (urb->transfer_flags & URB_SHORT_NOT_OK) &&
        actual < urb->transfer_buffer_length)
        status = -EREMOTEIO;
    urb->status = status;
    urb->actual_length = actual;
    usb_unanchor_urb(urb);
    atomic_dec(&urb->use_count);
    urb->complete(urb);
    usb_put_urb(urb);
}

/* One completion of a device, if there is one: true when it handed one back
 * (or found the device gone). */
static bool poll_one(struct lkpi_usb_dev* ld) {
    if (!list_empty(&ld->local_done)) {
        struct urb* urb = list_first_entry(&ld->local_done, struct urb, urb_list);
        giveback(urb, urb->status, urb->actual_length);
        return true;
    }
    if (ld->gone || !ld->handle) return false;
    IdrvUsbCompletion done;
    int n = lkpi_api->usbReap(ld->handle, &done, 1);
    if (n == 1) {
        giveback((struct urb*)done.cookie, done.status, done.actual);
        return true;
    }
    if (n == -108) {
        ld->gone = true;   /* every transfer has come back */
        return true;
    }
    return false;
}

static void disconnect_device(struct lkpi_usb_dev* ld) {
    if (ld->disconnected) return;
    ld->disconnected = true;
    ld->udev.state = USB_STATE_NOTATTACHED;
    printk(KERN_INFO "usb %s: disconnected\n", dev_name(&ld->udev.dev));
    unbind_all(ld);
    while (!list_empty(&ld->local_done)) poll_one(ld);
    lkpi_api->usbRelease(ld->handle);
    ld->handle = NULL;
    /* the structures stay: a driver may still hold the usb_device */
}

static int lkpi_usb_poll_depth;

bool lkpi_usb_poll(void) {
    bool ran = false;
    lkpi_usb_poll_depth++;
    for (struct lkpi_usb_dev* ld = lkpi_usb_devices; ld; ld = ld->next) {
        if (ld->disconnected) continue;
        for (int i = 0; i < 64 && poll_one(ld); ++i) ran = true;
        if (ld->gone && lkpi_usb_poll_depth == 1) disconnect_device(ld);
    }
    lkpi_usb_poll_depth--;
    return ran;
}

/* Reaps the device's completions until the URB is back, at most ms. */
static bool wait_urb(struct urb* urb, unsigned int ms) {
    struct lkpi_usb_dev* ld = ldev_of(urb->dev);
    u64 end = lkpi_api->uptimeNs() + (u64)ms * 1000000ull;
    while (atomic_read(&urb->use_count) > 0) {
        if (!poll_one(ld)) {
            if (ld->gone) return false;   /* the kernel has given everything back */
            if (lkpi_api->uptimeNs() > end) return false;
            lkpi_api->delayUs(20);
        }
    }
    return true;
}

int usb_unlink_urb(struct urb* urb) {
    if (!urb || !urb->dev) return -EINVAL;
    if (atomic_read(&urb->use_count) == 0) return -EIDRM;
    struct lkpi_usb_dev* ld = ldev_of(urb->dev);
    if (usb_pipetype(urb->pipe) == PIPE_CONTROL) return -EINPROGRESS;   /* done already */
    urb->unlinked = -ECONNRESET;
    if (!ld->gone && ld->handle) lkpi_api->usbCancel(ld->handle, urb_endpoint(urb), urb);
    return -EINPROGRESS;
}

void usb_kill_urb(struct urb* urb) {
    if (!urb || !urb->dev) return;
    atomic_inc(&urb->reject);
    if (atomic_read(&urb->use_count) > 0) {
        struct lkpi_usb_dev* ld = ldev_of(urb->dev);
        urb->unlinked = -ENOENT;
        if (usb_pipetype(urb->pipe) != PIPE_CONTROL && !ld->gone && ld->handle)
            lkpi_api->usbCancel(ld->handle, urb_endpoint(urb), urb);
        if (!wait_urb(urb, 2000) && atomic_read(&urb->use_count) > 0)
            printk(KERN_WARNING "usb: an URB did not come back after usb_kill_urb\n");
    }
    atomic_dec(&urb->reject);
}

void usb_poison_urb(struct urb* urb) {
    if (!urb) return;
    usb_kill_urb(urb);
    atomic_inc(&urb->reject);
}

void usb_unpoison_urb(struct urb* urb) {
    if (urb) atomic_dec(&urb->reject);
}

void usb_block_urb(struct urb* urb) {
    if (urb) atomic_inc(&urb->reject);
}

/* ---- anchors --------------------------------------------------------------------------------- */

void usb_anchor_urb(struct urb* urb, struct usb_anchor* anchor) {
    usb_get_urb(urb);
    list_add_tail(&urb->anchor_list, &anchor->urb_list);
    urb->anchor = anchor;
    if (anchor->poisoned) atomic_inc(&urb->reject);
}

void usb_unanchor_urb(struct urb* urb) {
    struct usb_anchor* anchor = urb ? urb->anchor : NULL;
    if (!anchor) return;
    urb->anchor = NULL;
    list_del_init(&urb->anchor_list);
    usb_put_urb(urb);
}

void usb_kill_anchored_urbs(struct usb_anchor* anchor) {
    while (!list_empty(&anchor->urb_list)) {
        struct urb* urb = list_last_entry(&anchor->urb_list, struct urb, anchor_list);
        usb_get_urb(urb);
        usb_kill_urb(urb);
        if (urb->anchor == anchor) usb_unanchor_urb(urb);   /* it never went out */
        usb_put_urb(urb);
    }
}

void usb_poison_anchored_urbs(struct usb_anchor* anchor) {
    anchor->poisoned = 1;
    while (!list_empty(&anchor->urb_list)) {
        struct urb* urb = list_last_entry(&anchor->urb_list, struct urb, anchor_list);
        usb_get_urb(urb);
        usb_poison_urb(urb);
        if (urb->anchor == anchor) usb_unanchor_urb(urb);
        usb_put_urb(urb);
    }
}

void usb_unpoison_anchored_urbs(struct usb_anchor* anchor) {
    struct urb* urb;
    list_for_each_entry(urb, &anchor->urb_list, anchor_list) usb_unpoison_urb(urb);
    anchor->poisoned = 0;
}

void usb_unlink_anchored_urbs(struct usb_anchor* anchor) {
    struct urb* urb;
    list_for_each_entry(urb, &anchor->urb_list, anchor_list) usb_unlink_urb(urb);
}

struct urb* usb_get_from_anchor(struct usb_anchor* anchor) {
    if (list_empty(&anchor->urb_list)) return NULL;
    struct urb* urb = list_first_entry(&anchor->urb_list, struct urb, anchor_list);
    usb_get_urb(urb);
    usb_unanchor_urb(urb);
    return urb;
}

void usb_scuttle_anchored_urbs(struct usb_anchor* anchor) {
    while (!list_empty(&anchor->urb_list))
        usb_unanchor_urb(list_first_entry(&anchor->urb_list, struct urb, anchor_list));
}

int usb_wait_anchor_empty_timeout(struct usb_anchor* anchor, unsigned int timeout) {
    u64 end = lkpi_api->uptimeNs() + (u64)timeout * 1000000ull;
    while (!list_empty(&anchor->urb_list)) {
        if (!lkpi_usb_poll()) {
            if (lkpi_api->uptimeNs() > end) return 0;
            lkpi_api->delayUs(20);
        }
    }
    return 1;
}

int usb_anchor_check_wakeup(struct usb_anchor* anchor) { return 1; }
void usb_anchor_suspend_wakeups(struct usb_anchor* anchor) { }
void usb_anchor_resume_wakeups(struct usb_anchor* anchor) { }

/* ---- synchronous messages ---------------------------------------------------------------------- */

int usb_control_msg(struct usb_device* dev, unsigned int pipe, __u8 request, __u8 requesttype, __u16 value,
                    __u16 index, void* data, __u16 size, int timeout) {
    struct lkpi_usb_dev* ld = ldev_of(dev);
    if (ld->gone || !ld->handle) return -ENODEV;
    int r = lkpi_api->usbControl(ld->handle, requesttype, request, value, index, data, size,
                                 timeout > 0 ? (u32)timeout : 5000);
    return r == -108 ? -ENODEV : r;
}

int usb_control_msg_send(struct usb_device* dev, __u8 endpoint, __u8 request, __u8 requesttype, __u16 value,
                         __u16 index, const void* driver_data, __u16 size, int timeout, gfp_t memflags) {
    int r = usb_control_msg(dev, usb_sndctrlpipe(dev, endpoint), request, requesttype, value, index,
                            (void*)driver_data, size, timeout);
    return r < 0 ? r : 0;
}

int usb_control_msg_recv(struct usb_device* dev, __u8 endpoint, __u8 request, __u8 requesttype, __u16 value,
                         __u16 index, void* driver_data, __u16 size, int timeout, gfp_t memflags) {
    int r = usb_control_msg(dev, usb_rcvctrlpipe(dev, endpoint), request, requesttype, value, index, driver_data, size,
                            timeout);
    if (r < 0) return r;
    return r == size ? 0 : -EREMOTEIO;
}

static void sync_complete(struct urb* urb) { }

static int sync_transfer(struct usb_device* dev, unsigned int pipe, void* data, int len, int* actual, int timeout) {
    struct urb* urb = usb_alloc_urb(0, GFP_KERNEL);
    if (!urb) return -ENOMEM;
    usb_fill_bulk_urb(urb, dev, pipe, data, len, sync_complete, NULL);
    int r = usb_submit_urb(urb, GFP_KERNEL);
    if (r == 0) {
        if (!wait_urb(urb, timeout > 0 ? (unsigned)timeout : 60000)) {
            usb_kill_urb(urb);
            r = urb->status == -ENOENT ? -ETIMEDOUT : urb->status;
        } else {
            r = urb->status;
        }
        if (actual) *actual = urb->actual_length;
    } else if (actual) {
        *actual = 0;
    }
    usb_free_urb(urb);
    return r;
}

int usb_bulk_msg(struct usb_device* usb_dev, unsigned int pipe, void* data, int len, int* actual_length, int timeout) {
    return sync_transfer(usb_dev, pipe, data, len, actual_length, timeout);
}

int usb_interrupt_msg(struct usb_device* usb_dev, unsigned int pipe, void* data, int len, int* actual_length,
                      int timeout) {
    return sync_transfer(usb_dev, pipe, data, len, actual_length, timeout);
}

int usb_get_descriptor(struct usb_device* dev, unsigned char desctype, unsigned char descindex, void* buf, int size) {
    return usb_control_msg(dev, usb_rcvctrlpipe(dev, 0), USB_REQ_GET_DESCRIPTOR, USB_DIR_IN,
                           (desctype << 8) + descindex, 0, buf, size, USB_CTRL_GET_TIMEOUT);
}

/* SET_INTERFACE: the kernel changes the endpoints (ending what was queued on
 * the old ones) and sends the request. */
int usb_set_interface(struct usb_device* dev, int ifnum, int alternate) {
    struct lkpi_usb_dev* ld = ldev_of(dev);
    struct usb_interface* intf = usb_ifnum_to_if(dev, ifnum);
    if (!intf) return -EINVAL;
    struct usb_host_interface* alt = usb_altnum_to_altsetting(intf, alternate);
    if (!alt) return -EINVAL;
    if (ld->gone || !ld->handle) return -ENODEV;
    int r = lkpi_api->usbSetInterface(ld->handle, (u8)ifnum, (u8)alternate);
    if (r < 0) return r == -108 ? -ENODEV : r;
    intf->cur_altsetting = alt;
    update_endpoints(dev);
    return 0;
}

int usb_clear_halt(struct usb_device* dev, int pipe) {
    struct lkpi_usb_dev* ld = ldev_of(dev);
    if (ld->gone || !ld->handle) return -ENODEV;
    u8 ep = (u8)(usb_pipeendpoint(pipe) | (usb_pipein(pipe) ? USB_DIR_IN : 0));
    int r = lkpi_api->usbClearHalt(ld->handle, ep);
    return r == -108 ? -ENODEV : r;
}

void usb_reset_endpoint(struct usb_device* dev, unsigned int epaddr) { }
int usb_reset_configuration(struct usb_device* dev) { return 0; }

/* ---- strings ------------------------------------------------------------------------------------ */

int usb_string(struct usb_device* dev, int index, char* buf, size_t size) {
    if (size == 0 || !buf) return -EINVAL;
    buf[0] = 0;
    if (index <= 0) return -EINVAL;
    u8* tbuf = kmalloc(256, GFP_KERNEL);
    if (!tbuf) return -ENOMEM;
    if (!dev->have_langid) {
        int r = usb_get_descriptor(dev, USB_DT_STRING, 0, tbuf, 255);
        dev->string_langid = (r >= 4) ? (tbuf[2] | (tbuf[3] << 8)) : 0x0409;
        dev->have_langid = 1;
    }
    int r = usb_control_msg(dev, usb_rcvctrlpipe(dev, 0), USB_REQ_GET_DESCRIPTOR, USB_DIR_IN,
                            (USB_DT_STRING << 8) + index, dev->string_langid, tbuf, 255, USB_CTRL_GET_TIMEOUT);
    if (r < 2 || tbuf[1] != USB_DT_STRING) {
        kfree(tbuf);
        return r < 0 ? r : -EINVAL;
    }
    if (tbuf[0] < r) r = tbuf[0];
    size_t out = 0;
    for (int i = 2; i + 1 < r; i += 2) {
        u16 ch = tbuf[i] | (tbuf[i + 1] << 8);
        if (ch < 0x80) {
            if (out + 1 >= size) break;
            buf[out++] = (char)ch;
        } else if (ch < 0x800) {
            if (out + 2 >= size) break;
            buf[out++] = (char)(0xc0 | (ch >> 6));
            buf[out++] = (char)(0x80 | (ch & 0x3f));
        } else {
            if (out + 3 >= size) break;
            buf[out++] = (char)(0xe0 | (ch >> 12));
            buf[out++] = (char)(0x80 | ((ch >> 6) & 0x3f));
            buf[out++] = (char)(0x80 | (ch & 0x3f));
        }
    }
    buf[out] = 0;
    kfree(tbuf);
    return (int)out;
}

char* usb_cache_string(struct usb_device* udev, int index) {
    if (index <= 0) return NULL;
    char* buf = kmalloc(128, GFP_KERNEL);
    if (!buf) return NULL;
    if (usb_string(udev, index, buf, 128) <= 0) {
        kfree(buf);
        return NULL;
    }
    return buf;
}

const char* usb_speed_string(enum usb_device_speed speed) {
    static const char* const names[] = {"UNKNOWN", "low-speed", "full-speed", "high-speed",
                                        "wireless", "super-speed", "super-speed-plus"};
    return (unsigned)speed < ARRAY_SIZE(names) ? names[speed] : names[0];
}

/* ---- endpoints ------------------------------------------------------------------------------------ */

static bool match_endpoint(struct usb_endpoint_descriptor* epd, struct usb_endpoint_descriptor** bulk_in,
                           struct usb_endpoint_descriptor** bulk_out, struct usb_endpoint_descriptor** int_in,
                           struct usb_endpoint_descriptor** int_out) {
    switch (usb_endpoint_type(epd)) {
    case USB_ENDPOINT_XFER_BULK:
        if (usb_endpoint_dir_in(epd)) {
            if (bulk_in && !*bulk_in) { *bulk_in = epd; break; }
        } else {
            if (bulk_out && !*bulk_out) { *bulk_out = epd; break; }
        }
        return false;
    case USB_ENDPOINT_XFER_INT:
        if (usb_endpoint_dir_in(epd)) {
            if (int_in && !*int_in) { *int_in = epd; break; }
        } else {
            if (int_out && !*int_out) { *int_out = epd; break; }
        }
        return false;
    default:
        return false;
    }
    return (!bulk_in || *bulk_in) && (!bulk_out || *bulk_out) && (!int_in || *int_in) && (!int_out || *int_out);
}

static void clear_eps(struct usb_endpoint_descriptor** a, struct usb_endpoint_descriptor** b,
                      struct usb_endpoint_descriptor** c, struct usb_endpoint_descriptor** d) {
    if (a) *a = NULL;
    if (b) *b = NULL;
    if (c) *c = NULL;
    if (d) *d = NULL;
}

int usb_find_common_endpoints(struct usb_host_interface* alt, struct usb_endpoint_descriptor** bulk_in,
                                struct usb_endpoint_descriptor** bulk_out, struct usb_endpoint_descriptor** int_in,
                                struct usb_endpoint_descriptor** int_out) {
    clear_eps(bulk_in, bulk_out, int_in, int_out);
    for (int i = 0; i < alt->desc.bNumEndpoints; ++i)
        if (match_endpoint(&alt->endpoint[i].desc, bulk_in, bulk_out, int_in, int_out)) return 0;
    return -ENXIO;
}

int usb_find_common_endpoints_reverse(struct usb_host_interface* alt, struct usb_endpoint_descriptor** bulk_in,
                                        struct usb_endpoint_descriptor** bulk_out,
                                        struct usb_endpoint_descriptor** int_in,
                                        struct usb_endpoint_descriptor** int_out) {
    clear_eps(bulk_in, bulk_out, int_in, int_out);
    for (int i = alt->desc.bNumEndpoints - 1; i >= 0; --i)
        if (match_endpoint(&alt->endpoint[i].desc, bulk_in, bulk_out, int_in, int_out)) return 0;
    return -ENXIO;
}

static bool check_endpoints(const struct usb_interface* intf, const u8* ep_addrs, int type) {
    for (; ep_addrs && *ep_addrs; ++ep_addrs) {
        const struct usb_host_interface* alt = intf->cur_altsetting;
        bool found = false;
        for (int i = 0; i < alt->desc.bNumEndpoints; ++i)
            if (alt->endpoint[i].desc.bEndpointAddress == *ep_addrs &&
                usb_endpoint_type(&alt->endpoint[i].desc) == type)
                found = true;
        if (!found) return false;
    }
    return true;
}

bool usb_check_bulk_endpoints(const struct usb_interface* intf, const u8* ep_addrs) {
    return check_endpoints(intf, ep_addrs, USB_ENDPOINT_XFER_BULK);
}

bool usb_check_int_endpoints(const struct usb_interface* intf, const u8* ep_addrs) {
    return check_endpoints(intf, ep_addrs, USB_ENDPOINT_XFER_INT);
}

/* ---- CDC (Linux's message.c) ---------------------------------------------------------------- */

int cdc_parse_cdc_header(struct usb_cdc_parsed_header* hdr, struct usb_interface* intf, u8* buffer, int buflen) {
    struct usb_cdc_union_desc* union_header = NULL;
    struct usb_cdc_header_desc* header = NULL;
    struct usb_cdc_ether_desc* ether = NULL;
    struct usb_cdc_mdlm_detail_desc* detail = NULL;
    struct usb_cdc_mdlm_desc* desc = NULL;
    unsigned int elength;
    int cnt = 0;

    memset(hdr, 0x00, sizeof(struct usb_cdc_parsed_header));
    hdr->phonet_magic_present = false;
    while (buflen > 0) {
        elength = buffer[0];
        if (!elength) {
            dev_err(&intf->dev, "skipping garbage byte\n");
            elength = 1;
            goto next_desc;
        }
        if ((buflen < elength) || (elength < 3)) {
            dev_err(&intf->dev, "invalid descriptor buffer length\n");
            break;
        }
        if (buffer[1] != USB_DT_CS_INTERFACE) {
            dev_err(&intf->dev, "skipping garbage\n");
            goto next_desc;
        }
        switch (buffer[2]) {
        case USB_CDC_UNION_TYPE:
            if (elength < sizeof(struct usb_cdc_union_desc)) goto next_desc;
            if (union_header) {
                dev_err(&intf->dev, "More than one union descriptor, skipping ...\n");
                goto next_desc;
            }
            union_header = (struct usb_cdc_union_desc*)buffer;
            break;
        case USB_CDC_COUNTRY_TYPE:
            if (elength < sizeof(struct usb_cdc_country_functional_desc)) goto next_desc;
            hdr->usb_cdc_country_functional_desc = (struct usb_cdc_country_functional_desc*)buffer;
            break;
        case USB_CDC_HEADER_TYPE:
            if (elength != sizeof(struct usb_cdc_header_desc)) goto next_desc;
            if (header) return -EINVAL;
            header = (struct usb_cdc_header_desc*)buffer;
            break;
        case USB_CDC_ACM_TYPE:
            if (elength < sizeof(struct usb_cdc_acm_descriptor)) goto next_desc;
            hdr->usb_cdc_acm_descriptor = (struct usb_cdc_acm_descriptor*)buffer;
            break;
        case USB_CDC_ETHERNET_TYPE:
            if (elength != sizeof(struct usb_cdc_ether_desc)) goto next_desc;
            if (ether) return -EINVAL;
            ether = (struct usb_cdc_ether_desc*)buffer;
            break;
        case USB_CDC_CALL_MANAGEMENT_TYPE:
            if (elength < sizeof(struct usb_cdc_call_mgmt_descriptor)) goto next_desc;
            hdr->usb_cdc_call_mgmt_descriptor = (struct usb_cdc_call_mgmt_descriptor*)buffer;
            break;
        case USB_CDC_DMM_TYPE:
            if (elength < sizeof(struct usb_cdc_dmm_desc)) goto next_desc;
            hdr->usb_cdc_dmm_desc = (struct usb_cdc_dmm_desc*)buffer;
            break;
        case USB_CDC_MDLM_TYPE:
            if (elength < sizeof(struct usb_cdc_mdlm_desc)) goto next_desc;
            if (desc) return -EINVAL;
            desc = (struct usb_cdc_mdlm_desc*)buffer;
            break;
        case USB_CDC_MDLM_DETAIL_TYPE:
            if (elength < sizeof(struct usb_cdc_mdlm_detail_desc)) goto next_desc;
            if (detail) return -EINVAL;
            detail = (struct usb_cdc_mdlm_detail_desc*)buffer;
            break;
        case USB_CDC_NCM_TYPE:
            if (elength < sizeof(struct usb_cdc_ncm_desc)) goto next_desc;
            hdr->usb_cdc_ncm_desc = (struct usb_cdc_ncm_desc*)buffer;
            break;
        case USB_CDC_MBIM_TYPE:
            if (elength < sizeof(struct usb_cdc_mbim_desc)) goto next_desc;
            hdr->usb_cdc_mbim_desc = (struct usb_cdc_mbim_desc*)buffer;
            break;
        case USB_CDC_MBIM_EXTENDED_TYPE:
            if (elength < sizeof(struct usb_cdc_mbim_extended_desc)) goto next_desc;
            hdr->usb_cdc_mbim_extended_desc = (struct usb_cdc_mbim_extended_desc*)buffer;
            break;
        case CDC_PHONET_MAGIC_NUMBER:
            hdr->phonet_magic_present = true;
            break;
        default:
            goto next_desc;
        }
        cnt++;
    next_desc:
        buflen -= elength;
        buffer += elength;
    }
    hdr->usb_cdc_union_desc = union_header;
    hdr->usb_cdc_header_desc = header;
    hdr->usb_cdc_mdlm_detail_desc = detail;
    hdr->usb_cdc_mdlm_desc = desc;
    hdr->usb_cdc_ether_desc = ether;
    return cnt;
}
