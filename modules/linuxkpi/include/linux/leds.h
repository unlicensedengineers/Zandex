/* SPDX-License-Identifier: GPL-2.0 */
/* LEDs: phylib's PHY LEDs (struct phy_led embeds a led_classdev). There is no
 * LED class: registering one succeeds and nothing drives it. */
#ifndef _LKPI_WRAP_LEDS_H
#define _LKPI_WRAP_LEDS_H
#include <lkpi/lkpi.h>

enum led_brightness { LED_OFF = 0, LED_ON = 1, LED_HALF = 127, LED_FULL = 255 };
enum led_default_state { LEDS_DEFSTATE_OFF = 0, LEDS_DEFSTATE_ON = 1, LEDS_DEFSTATE_KEEP = 2 };
struct led_pattern;
struct led_trigger;
struct fwnode_handle;
struct led_classdev {
    const char* name;
    unsigned int brightness;
    unsigned int max_brightness;
    unsigned int color;
    int flags;
    void (*brightness_set)(struct led_classdev* led_cdev, enum led_brightness brightness);
    int (*brightness_set_blocking)(struct led_classdev* led_cdev, enum led_brightness brightness);
    enum led_brightness (*brightness_get)(struct led_classdev* led_cdev);
    int (*blink_set)(struct led_classdev* led_cdev, unsigned long* delay_on, unsigned long* delay_off);
    int (*pattern_set)(struct led_classdev* led_cdev, struct led_pattern* pattern, u32 len, int repeat);
    int (*pattern_clear)(struct led_classdev* led_cdev);
    struct device* dev;
    const char* default_trigger;
    const char* hw_control_trigger;
    int (*hw_control_is_supported)(struct led_classdev* led_cdev, unsigned long flags);
    int (*hw_control_set)(struct led_classdev* led_cdev, unsigned long flags);
    int (*hw_control_get)(struct led_classdev* led_cdev, unsigned long* flags);
    struct device* (*hw_control_get_device)(struct led_classdev* led_cdev);
};
struct led_init_data {
    struct fwnode_handle* fwnode;
    const char* default_label;
    const char* devicename;
    bool devname_mandatory;
};
#define LED_CORE_SUSPENDRESUME (1 << 16)
static inline int led_classdev_register_ext(struct device* parent, struct led_classdev* led_cdev,
                                            struct led_init_data* init_data) {
    (void)parent; (void)led_cdev; (void)init_data; return 0;
}
#define led_classdev_register(parent, cdev) led_classdev_register_ext(parent, cdev, NULL)
#define devm_led_classdev_register_ext led_classdev_register_ext
#define devm_led_classdev_register led_classdev_register
static inline void led_classdev_unregister(struct led_classdev* led_cdev) { (void)led_cdev; }
#define devm_led_classdev_unregister(dev, cdev) led_classdev_unregister(cdev)
/* hardware-control modes of the netdev trigger, which PHY drivers name */
enum led_trigger_netdev_modes {
    TRIGGER_NETDEV_LINK = 0, TRIGGER_NETDEV_LINK_10, TRIGGER_NETDEV_LINK_100, TRIGGER_NETDEV_LINK_1000,
    TRIGGER_NETDEV_LINK_2500, TRIGGER_NETDEV_LINK_5000, TRIGGER_NETDEV_LINK_10000, TRIGGER_NETDEV_HALF_DUPLEX,
    TRIGGER_NETDEV_FULL_DUPLEX, TRIGGER_NETDEV_TX, TRIGGER_NETDEV_RX, TRIGGER_NETDEV_TX_ERR,
    TRIGGER_NETDEV_RX_ERR, __TRIGGER_NETDEV_MAX,
};
#endif
